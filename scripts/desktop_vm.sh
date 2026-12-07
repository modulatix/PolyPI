#!/usr/bin/env bash
# A Debian 13 virtual machine with a desktop (Wayland and X11) on this Mac, for checking PolyPI's desktop mode
# without a Raspberry Pi (arm64: QEMU with hvf acceleration) and the Linux PC build (amd64: emulated by QEMU's
# TCG, several times slower), with virtio-gpu and no window of its own.
#
#   scripts/desktop_vm.sh [--arch arm64|amd64] <command> [args]
#     --arch             arm64 (default; build/vm, SSH port 2222) or amd64 (build/vm-amd64, SSH port 2223, an
#                        Intel HDA sound card as a PC has); also $POLYPI_VM_ARCH
#     create             download the Debian cloud image (once), make the VM's disk and a cloud-init seed:
#                        user pi with this script's SSH key, lightdm, labwc (Wayland), openbox (X11), PipeWire
#     start [--audio wav|coreaudio|none] [--vnc]
#                        boot in the background. The first boot installs the desktop (~5-10 min) and reboots.
#                        --audio: where the VM's sound card goes (none: discarded, default; wav: written to
#                        build/vm/audio.wav; coreaudio: the Mac's speakers). --vnc: a VNC screen on
#                        127.0.0.1:5901 to look and type by hand.
#     wait               until SSH answers and the desktop session is up (after start)
#     stop               shut the VM down (ACPI power button, then kill after 60 s)
#     ssh [cmd...]       ssh into the VM as pi
#     session wayland|x11  log the desktop in again with that session (labwc or openbox)
#     shot FILE.png      a frame of the VM's screen (QEMU monitor screendump)
#     key KEY...         press keys on the VM's USB keyboard (QEMU sendkey names: caps_lock, a, ctrl-q, ...)
#     deploy [args]      scripts/deploy_pi.sh to the VM (--arch arm64; extra args pass through; arm64 only)
#     run [args]         (re)start ~/polypi/polypi in the running desktop session (log: journalctl -t polypi)
#     check              after deploy --desktop: in a Wayland and an X11 session each - the window (driver from the
#                        log, a frame in build/vm/check), Caps Lock on the VM's keyboard turning the pads layer on,
#                        scripts/keys_scenario.sh, and the sound reaching PipeWire (a demo, its monitor recorded)
#     check-run X86_64.RUN [I686.RUN]
#                        amd64: the Linux PC installers (scripts/make_linux_run.sh) - install, the menu entry
#                        started in a Wayland and an X11 session (frame, Caps Lock, keys_scenario.sh, sound), an
#                        update that keeps the card and settings, --run, --uninstall, a system-wide install as
#                        root; with the i686 .run also the 32-bit build on the VM's i386 libraries (multiarch)
#     destroy            delete the VM's disk (the downloaded image stays)
#
# Everything lives in build/vm or build/vm-amd64 (git-ignored): the image, disk.qcow2, the SSH key, monitor.sock,
# ssh_config. SSH: ssh -F build/vm/ssh_config polypi-vm. The console password of pi is "polypi".
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VM_ARCH="${POLYPI_VM_ARCH:-arm64}"
if [ "${1:-}" = --arch ]; then VM_ARCH="${2:-}"; shift 2; fi
case "$VM_ARCH" in
  arm64) VM="${POLYPI_VM_DIR:-$ROOT/build/vm}"; SSH_PORT="${POLYPI_VM_SSH_PORT:-2222}"; SLOW=1 ;;
  amd64) VM="${POLYPI_VM_DIR:-$ROOT/build/vm-amd64}"; SSH_PORT="${POLYPI_VM_SSH_PORT:-2223}"; SLOW=4 ;; # TCG
  *) echo "desktop_vm: --arch arm64|amd64" >&2; exit 2 ;;
esac
IMAGE_NAME="debian-13-generic-$VM_ARCH.qcow2"
IMAGE_URL="https://cloud.debian.org/images/cloud/trixie/latest/$IMAGE_NAME"
DISK_SIZE=16G
QEMU_SHARE="$(brew --prefix qemu 2>/dev/null || echo /opt/homebrew)/share/qemu"
PKGS="lightdm labwc openbox xserver-xorg-core xserver-xorg-input-libinput xterm foot dbus-user-session \
pipewire pipewire-pulse pipewire-alsa wireplumber pulseaudio-utils alsa-utils libgl1-mesa-dri libegl1 \
libgles2 libgbm1 libdecor-0-0 libdecor-0-plugin-1-gtk rsync dex python3-xdg desktop-file-utils"

die() { echo "desktop_vm: $*" >&2; exit 1; }
ssh_vm() { ssh -F "$VM/ssh_config" polypi-vm "$@"; }
running() { [ -f "$VM/qemu.pid" ] && kill -0 "$(cat "$VM/qemu.pid")" 2>/dev/null; }
monitor() { # monitor <HMP command>: the QEMU human monitor on build/vm/monitor.sock
  python3 -I -c '
import socket, sys, time
s = socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); s.settimeout(5)
def read_prompt():
    buf = b""
    while not buf.endswith(b"(qemu) "):
        chunk = s.recv(4096)
        if not chunk: break
        buf += chunk
    return buf
read_prompt()
s.sendall(sys.argv[2].encode() + b"\n")
out = read_prompt().decode(errors="replace").replace("\r", "")
lines = [l for l in out.split("\n")[1:] if l and not l.startswith("(qemu)") and "\x1b" not in l]
print("\n".join(lines))
' "$VM/monitor.sock" "$1"
}

cmd_create() {
  command -v qemu-system-aarch64 >/dev/null || die "brew install qemu"
  command -v hdiutil >/dev/null || die "the cloud-init seed is made with hdiutil (macOS)"
  mkdir -p "$VM"
  if [ ! -f "$VM/$IMAGE_NAME" ]; then
    echo "== download $IMAGE_URL"
    curl -fL -o "$VM/$IMAGE_NAME.part" "$IMAGE_URL"
    curl -fsL -o "$VM/SHA512SUMS" "$(dirname "$IMAGE_URL")/SHA512SUMS"
    mv "$VM/$IMAGE_NAME.part" "$VM/$IMAGE_NAME"
    (cd "$VM" && grep " $IMAGE_NAME\$" SHA512SUMS | shasum -a 512 -c >/dev/null) ||
      { rm -f "$VM/$IMAGE_NAME"; die "checksum mismatch for $IMAGE_NAME"; }
  fi
  [ -f "$VM/disk.qcow2" ] && die "build/vm/disk.qcow2 exists (destroy first)"
  [ -f "$VM/id_ed25519" ] || ssh-keygen -q -t ed25519 -N "" -C polypi-vm -f "$VM/id_ed25519"
  qemu-img create -q -f qcow2 -F qcow2 -b "$IMAGE_NAME" "$VM/disk.qcow2" "$DISK_SIZE"
  cat > "$VM/ssh_config" <<EOF
Host polypi-vm
  HostName 127.0.0.1
  Port $SSH_PORT
  User pi
  IdentityFile $VM/id_ed25519
  IdentitiesOnly yes
  StrictHostKeyChecking no
  UserKnownHostsFile /dev/null
  LogLevel ERROR
  BatchMode yes
  ConnectTimeout 5
EOF
  # cloud-init NoCloud seed: an ISO labelled "cidata" with user-data and meta-data.
  local seed="$VM/seed"
  rm -rf "$seed" && mkdir -p "$seed"
  printf 'instance-id: polypi-vm-%s\nlocal-hostname: polypi-vm\n' "$(date +%s)" > "$seed/meta-data"
  {
    echo "#cloud-config"
    echo "hostname: polypi-vm"
    echo "users:"
    echo "  - name: pi"
    echo "    groups: [sudo, audio, video, render, input]"
    echo "    shell: /bin/bash"
    echo "    sudo: ALL=(ALL) NOPASSWD:ALL"
    echo "    lock_passwd: false"
    echo "    plain_text_passwd: polypi"
    echo "    ssh_authorized_keys: [\"$(cat "$VM/id_ed25519.pub")\"]"
    echo "package_update: true"
    echo "packages: [$(echo $PKGS | sed 's/ /, /g')]"
    echo "write_files:"
    echo "  - path: /etc/lightdm/lightdm.conf.d/50-polypi-vm.conf"
    echo "    content: |"
    echo "      [Seat:*]"
    echo "      autologin-user=pi"
    echo "      autologin-session=labwc"
    # XDG autostart (~/.config/autostart, setup_pi.sh --desktop) as on Raspberry Pi OS: Debian's labwc has no
    # system autostart; openbox runs it itself with python3-xdg.
    echo "  - path: /etc/xdg/labwc/autostart"
    echo "    content: |"
    echo "      dex --autostart --environment labwc &"
    echo "runcmd:"
    # virtio-gpu has no 3D here (no virgl on macOS): wlroots draws with pixman, SDL uses Mesa's llvmpipe.
    echo "  - [sh, -c, 'echo WLR_RENDERER=pixman >> /etc/environment; echo WLR_NO_HARDWARE_CURSORS=1 >> /etc/environment']"
    echo "  - [systemctl, set-default, graphical.target]"
    echo "power_state:"
    echo "  mode: reboot"
    echo "  message: desktop installed"
  } > "$seed/user-data"
  rm -f "$VM/seed.iso"
  hdiutil makehybrid -quiet -iso -joliet -default-volume-name cidata -o "$VM/seed.iso" "$seed"
  echo "created $VM/disk.qcow2; next: scripts/desktop_vm.sh --arch $VM_ARCH start && scripts/desktop_vm.sh --arch $VM_ARCH wait"
}

cmd_start() {
  local audio=none vnc=0
  while [ $# -gt 0 ]; do
    case "$1" in
      --audio) audio="$2"; shift 2 ;;
      --vnc) vnc=1; shift ;;
      *) die "start: unknown option $1" ;;
    esac
  done
  [ -f "$VM/disk.qcow2" ] || die "no VM yet: scripts/desktop_vm.sh create"
  running && die "already running (pid $(cat "$VM/qemu.pid"))"
  local audiodev
  case "$audio" in
    none) audiodev="none,id=snd0" ;;
    wav) audiodev="wav,id=snd0,path=$VM/audio.wav" ;;
    coreaudio) audiodev="coreaudio,id=snd0" ;;
    *) die "--audio none|wav|coreaudio" ;;
  esac
  local display=(-display none)
  [ "$vnc" = 1 ] && display=(-display none -vnc 127.0.0.1:1)
  local seed=()
  [ -f "$VM/seed.iso" ] && seed=(-drive "file=$VM/seed.iso,format=raw,if=virtio,readonly=on")
  rm -f "$VM/monitor.sock"
  local machine
  if [ "$VM_ARCH" = arm64 ]; then
    machine=(qemu-system-aarch64 -name polypi-vm -machine virt -accel hvf -cpu host
             -bios "$QEMU_SHARE/edk2-aarch64-code.fd" -device virtio-gpu-pci,xres=1920,yres=1080
             -device virtio-sound-pci,audiodev=snd0)
  else
    # A PC emulated instruction by instruction (no x86 virtualization on Apple Silicon): -cpu max has SSE4/AVX2.
    machine=(qemu-system-x86_64 -name polypi-vm-amd64 -machine q35 -accel tcg,thread=multi,tb-size=1024 -cpu max
             -device virtio-vga,xres=1920,yres=1080 -device intel-hda -device hda-duplex,audiodev=snd0)
  fi
  "${machine[@]}" -smp 4 -m 4096 \
    -drive "file=$VM/disk.qcow2,format=qcow2,if=virtio,discard=unmap" "${seed[@]}" \
    -nic "user,model=virtio-net-pci,hostfwd=tcp:127.0.0.1:$SSH_PORT-:22" \
    -device qemu-xhci -device usb-kbd -device usb-tablet -audiodev "$audiodev" \
    "${display[@]}" -monitor "unix:$VM/monitor.sock,server,nowait" \
    -serial "file:$VM/serial.log" -pidfile "$VM/qemu.pid" -daemonize
  echo "started (pid $(cat "$VM/qemu.pid")); serial console: $VM/serial.log"
}

cmd_wait() {
  running || die "not running"
  local t=0
  until ssh_vm true 2>/dev/null; do
    t=$((t + 5)); [ $t -gt $((1200 * SLOW)) ] && die "no SSH after $((20 * SLOW)) min (see $VM/serial.log)"
    sleep 5
  done
  # The first boot installs the desktop and reboots: wait until cloud-init is done and lightdm runs.
  until ssh_vm 'cloud-init status 2>/dev/null | grep -q "status: done" && systemctl is-active -q lightdm &&
                ls /run/user/$(id -u)/wayland-* /tmp/.X11-unix/X0 >/dev/null 2>&1' 2>/dev/null; do
    t=$((t + 5)); [ $t -gt $((1800 * SLOW)) ] && die "the desktop did not come up (ssh in and check cloud-init / lightdm)"
    sleep 5
  done
  sleep 3
  echo "ready: $(ssh_vm 'echo $(. /etc/os-release; echo $PRETTY_NAME), session $(cat /etc/lightdm/lightdm.conf.d/50-polypi-vm.conf | sed -n s/autologin-session=//p)')"
}

cmd_stop() {
  running || { echo "not running"; return 0; }
  monitor system_powerdown >/dev/null || true
  local t=0
  while running; do
    t=$((t + 1)); [ $t -gt 60 ] && { kill "$(cat "$VM/qemu.pid")"; break; }
    sleep 1
  done
  rm -f "$VM/qemu.pid" "$VM/monitor.sock"
  echo "stopped"
}

cmd_session() {
  local s
  case "${1:-}" in
    wayland) s=labwc ;;
    x11) s=openbox ;;
    *) die "session wayland|x11" ;;
  esac
  ssh_vm "sudo sed -i 's/^autologin-session=.*/autologin-session=$s/' /etc/lightdm/lightdm.conf.d/50-polypi-vm.conf &&
          sudo systemctl restart lightdm"
  local t=0
  if [ "$s" = labwc ]; then
    until ssh_vm 'pgrep -u pi -x labwc >/dev/null && ls /run/user/$(id -u)/wayland-0 >/dev/null 2>&1'; do
      t=$((t + 1)); [ $t -gt $((60 * SLOW)) ] && die "labwc did not start"; sleep 1; done
  else
    until ssh_vm 'pgrep -u pi -x openbox >/dev/null'; do
      t=$((t + 1)); [ $t -gt $((60 * SLOW)) ] && die "openbox did not start"; sleep 1; done
  fi
  sleep $((3 * SLOW))
  echo "session $1 ($s)"
}

cmd_shot() {
  [ -n "${1:-}" ] || die "shot FILE.png"
  local f; f="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
  local out; out="$(monitor "screendump $f -f png")"
  [ -s "$f" ] || die "screendump failed: $out"
  echo "$f"
}

cmd_key() {
  [ $# -gt 0 ] || die "key KEY..."
  for k in "$@"; do monitor "sendkey $k" >/dev/null; sleep 0.15; done
}

cmd_run() {
  # packaging/pi/desktop_start.sh: finds the session's Wayland socket or X11 display, log in the journal.
  ssh_vm "polypi/pi/desktop_start.sh $*"
}

# keys_scenario.sh needs its scripts, the keys scripts and the firmware's card files (~/polypi-src in the VM);
# the sound checks play a demo for 15 s (~/polypi-src/demo.keys).
sync_src() {
  local out="$1"
  ssh_vm 'mkdir -p ~/polypi-src/external/tracker-ce ~/polypi-src/tests'
  RSYNC_RSH="ssh -F $VM/ssh_config" rsync -a --delete "$ROOT/scripts" "$ROOT/tests/keys" "$ROOT/external/tracker-ce/sd-card" \
    polypi-vm:polypi-src/stage/
  ssh_vm 'cd ~/polypi-src && rm -rf scripts tests/keys external/tracker-ce/sd-card stage/demo.keys &&
          mv stage/scripts . && mv stage/keys tests/ && mv stage/sd-card external/tracker-ce/ && rmdir stage'
  # 15 s of playing instead of 60. In the emulated amd64 VM the screen runs at a few frames a second (llvmpipe), so the
  # waits and the taps are stretched (SLOW), the first wait most: the firmware's start animation counts frames, and
  # a key pressed during it is lost (then the demo never opens).
  { [ "$SLOW" -gt 1 ] && echo "taptime $((75 * SLOW)) $((75 * SLOW))"
    awk -v k="$SLOW" '$1 == "wait" { $2 = ($2 == 60000 ? 15000 : $2) * k * (first++ ? 1 : k) } { print }' \
      "$ROOT/tests/keys/pi-demo-play.keys"
  } > "$out/demo.keys"
  RSYNC_RSH="ssh -F $VM/ssh_config" rsync -a "$out/demo.keys" polypi-vm:polypi-src/demo.keys
}

# session_env wayland|x11: what a command over SSH needs to reach the desktop session.
session_env() {
  local env='export XDG_RUNTIME_DIR=/run/user/$(id -u); '
  [ "$1" = wayland ] && env+='export WAYLAND_DISPLAY=wayland-0;' || env+='export DISPLAY=:0;'
  echo "$env"
}

# demo_rms <polypi> <session> <dir>: a demo played for 15 s while the sound server's monitor is recorded (the whole
# run: in the slow amd64 VM the start takes long); prints the recording's RMS and, on a second line, the SDL audio
# driver from the log. The demo is the card's first project: the stock card's, not in git (see "The stock card").
demo_rms() {
  local bin="$1" s="$2" dir="$3"
  ssh_vm "$(session_env "$s") rm -rf $dir; mkdir -p $dir
    parecord --device=@DEFAULT_MONITOR@ --file-format=wav $dir/monitor.wav & rec=\$!
    $bin --keys-script ~/polypi-src/demo.keys --script-out $dir > $dir/log.txt 2>&1; kill \$rec; wait
    python3 -c 'import wave, array, math, sys
w = wave.open(sys.argv[1]); d = array.array(chr(104), w.readframes(w.getnframes()))
print(round(math.sqrt(sum(x * x for x in d) / max(1, len(d)))))' $dir/monitor.wav
    sed -n 's/.*output: SDL \([a-z]*\),.*/\1/p' $dir/log.txt | head -n 1"
}

cmd_check() {
  local out="$VM/check" fails=0
  rm -rf "$out" && mkdir -p "$out"
  sync_src "$out"
  local ok
  for s in wayland x11; do
    echo "== $s"
    cmd_session "$s" >/dev/null
    local env; env="$(session_env "$s")"
    cmd_run >/dev/null
    sleep 6
    local driver; driver="$(ssh_vm 'journalctl -t polypi -q --no-pager _PID=$(pgrep -nx polypi) | sed -n "s/.* video *\([a-z0-9]*\), renderer.*/\1/p"')"
    cmd_shot "$out/$s-window.png" >/dev/null
    cmd_key caps_lock; sleep 1; cmd_shot "$out/$s-pads.png" >/dev/null; cmd_key caps_lock
    ok=fail; [ "$driver" = "$s" ] && ok=ok; [ $ok = ok ] || fails=$((fails + 1))
    echo "$ok   video driver: ${driver:-none} (frame $out/$s-window.png)"
    ok=fail; cmp -s "$out/$s-window.png" "$out/$s-pads.png" || ok=ok; [ $ok = ok ] || fails=$((fails + 1))
    echo "$ok   Caps Lock turns the pads layer on ($out/$s-pads.png)"
    ssh_vm 'pkill -x polypi; sleep 1'
    if ssh_vm "$env cd ~/polypi-src && scripts/keys_scenario.sh --build ~/polypi --out ~/keys-$s > ~/keys-$s.log 2>&1"; then
      echo "ok   scripts/keys_scenario.sh"
    else
      fails=$((fails + 1)); ssh_vm "tail -15 ~/keys-$s.log"; echo "fail scripts/keys_scenario.sh"
    fi
    local res rms server; res="$(demo_rms '~/polypi/polypi' "$s" "~/demo-$s")"
    rms="$(sed -n 1p <<< "$res")"; server="$(sed -n 2p <<< "$res")"
    ok=fail; [ "${rms:-0}" -gt 100 ] && ok=ok; [ $ok = ok ] || fails=$((fails + 1))
    echo "$ok   sound through SDL $server reaches PipeWire (monitor RMS ${rms:-?})"
  done
  cmd_session wayland >/dev/null
  [ $fails = 0 ] && echo PASS || { echo "FAIL ($fails)"; return 1; }
}

# check-run X86_64.RUN [I686.RUN]: the Linux PC installers in the amd64 VM (see the header). Starts from no
# installation: the VM user's PolyPI files (~/.local/share/polypi, ~/PolyPI, ~/.config/polypi...) are deleted first.
cmd_check_run() {
  [ "$VM_ARCH" = amd64 ] || die "check-run is for the amd64 VM: scripts/desktop_vm.sh --arch amd64 check-run ..."
  local run64="${1:-}" run32="${2:-}"
  [ -f "$run64" ] || die "check-run PolyPI-<version>-x86_64.run [PolyPI-<version>-i686.run]"
  [ -z "$run32" ] || [ -f "$run32" ] || die "no $run32"
  local out="$VM/check-run" fails=0
  rm -rf "$out" && mkdir -p "$out"
  check() { # check <description> <remote shell command>
    if ssh_vm "$2" >> "$out/remote.log" 2>&1; then echo "ok   $1"; else echo "fail $1"; fails=$((fails + 1)); fi
  }
  sync_src "$out"
  # The sound checks play the stock card's first demo (build/stock-sd, not in git: "The stock card" in development.md).
  local stock="${POLYPI_STOCK_SD:-$ROOT/build/stock-sd}" demo=""
  [ -d "$stock/Projects" ] && demo="$(cd "$stock/Projects" && ls | head -n 1)"
  [ -n "$demo" ] || echo "(no stock card in $stock: the sound checks will hear silence; set POLYPI_STOCK_SD)"
  ssh_vm 'rm -rf ~/runs && mkdir ~/runs'
  RSYNC_RSH="ssh -F $VM/ssh_config" rsync -a "$run64" ${run32:+"$run32"} polypi-vm:runs/
  local r64 r32
  r64="~/runs/$(basename "$run64")"; r32="~/runs/$(basename "${run32:-none}")"
  local D='~/.local/share/polypi' APPS='~/.local/share/applications/polypi.desktop'
  ssh_vm "pkill -x polypi; rm -rf $D ~/.local/bin/polypi $APPS ~/PolyPI ~/.config/polypi ~/.polypi ~/.cache/polypi-run.* \
          ~/polypi32 ~/card32 ~/runcard; sudo rm -rf /opt/polypi /usr/local/bin/polypi /usr/local/share/applications/polypi.desktop" || true

  echo "== x86_64: install ($(basename "$run64"))"
  check "--check: file, system and libraries" "sh $r64 --check"
  check "a damaged copy is refused" "head -c -1000 $r64 > ~/runs/broken.run && ! sh ~/runs/broken.run --check 2>&1 | tee /dev/stderr | grep -q 'checksum correct'"
  check "installs for the user" "sh $r64 > ~/runs/install.log 2>&1 && grep -q installed ~/runs/install.log"
  check "the program, its SDL and the card files in $D" "test -x $D/polypi && test -f $D/libSDL3.so.0 && test -d $D/sd-card/System"
  check "~/.local/bin/polypi starts it" "test \"\$(readlink ~/.local/bin/polypi)\" = $D/polypi && ~/.local/bin/polypi --help >/dev/null"
  check "the menu entry is valid" "desktop-file-validate $APPS && grep -q '^Exec=\"/home/pi/.local/share/polypi/polypi\"' $APPS"
  if [ -n "$run32" ] && ! ssh_vm 'test -e /lib/ld-linux.so.2'; then
    check "the 32-bit build on a 64-bit system without i386 libraries: a clear message" \
      "sh $r32 --check 2>&1 | grep -q 'no 32-bit x86 libraries'"
  fi

  local s
  for s in wayland x11; do
    echo "== x86_64: $s"
    cmd_session "$s" >/dev/null
    local env; env="$(session_env "$s")"
    # Started as the application menu starts it: the .desktop entry through dex
    ssh_vm "$env setsid -f dex $APPS > ~/menu-$s.log 2>&1 < /dev/null"
    sleep $((8 * SLOW))
    local driver; driver="$(ssh_vm "sed -n 's/.* video *\([a-z0-9]*\), renderer.*/\1/p' ~/menu-$s.log | head -n 1")"
    cmd_shot "$out/$s-window.png" >/dev/null
    cmd_key caps_lock; sleep $((2 * SLOW)); cmd_shot "$out/$s-pads.png" >/dev/null; cmd_key caps_lock
    if [ "$driver" = "$s" ]; then echo "ok   the menu entry opens a $s window ($out/$s-window.png)"
    else echo "fail the menu entry: video driver '${driver:-none}' ($out/$s-window.png, ~/menu-$s.log)"; fails=$((fails + 1)); fi
    if cmp -s "$out/$s-window.png" "$out/$s-pads.png"; then echo "fail Caps Lock turns the pads layer on"; fails=$((fails + 1))
    else echo "ok   Caps Lock turns the pads layer on ($out/$s-pads.png)"; fi
    check "a new card ~/PolyPI is filled" "test -f ~/PolyPI/System/version.txt"
    ssh_vm 'pkill -x polypi; sleep 1' || true
    [ -n "$demo" ] && RSYNC_RSH="ssh -F $VM/ssh_config" rsync -a "$stock/Projects/$demo" polypi-vm:PolyPI/Projects/
    check "scripts/keys_scenario.sh" "$env cd ~/polypi-src && scripts/keys_scenario.sh --build $D --out ~/keys-$s > ~/keys-$s.log 2>&1 || { tail -15 ~/keys-$s.log; false; }"
    local res rms server; res="$(demo_rms "$D/polypi" "$s" "~/demo-$s")"
    rms="$(sed -n 1p <<< "$res")"; server="$(sed -n 2p <<< "$res")"
    if [ "${rms:-0}" -gt 100 ]; then echo "ok   sound through SDL $server reaches the sound server (monitor RMS $rms)"
    else echo "fail sound through SDL ${server:-?} (monitor RMS ${rms:-?})"; fails=$((fails + 1)); fi
  done
  cmd_session wayland >/dev/null

  echo "== x86_64: update, run without installing, uninstall"
  ssh_vm "echo mine > ~/PolyPI/mine.txt; $D/polypi --set video.fit=integer" >/dev/null
  check "running it again updates the installation" "sh $r64 > ~/runs/update.log 2>&1 && grep -q updated ~/runs/update.log"
  check "the card and the settings are kept" "test -f ~/PolyPI/mine.txt && grep -q '^fit = integer' ~/.config/polypi/polypi.ini"
  check "--run starts it from a temporary folder and cleans up" \
    "sh $r64 --run --display null --audio null --midi none --seconds 3 --sd ~/runcard && test -f ~/runcard/System/version.txt &&
     ! ls -d ~/.cache/polypi-run.* 2>/dev/null"
  check "--uninstall removes the program, the command and the menu entry" \
    "sh $r64 --uninstall && ! test -e $D && ! test -e ~/.local/bin/polypi && ! test -e $APPS"
  check "... and keeps the card and the settings" "test -f ~/PolyPI/mine.txt && test -f ~/.config/polypi/polypi.ini"
  check "uninstall.sh of an installation (--install-dir) removes it" \
    "sh $r64 --install-dir ~/pp > /dev/null && test -x ~/pp/polypi && test \"\$(readlink ~/.local/bin/polypi)\" = /home/pi/pp/polypi &&
     sh ~/pp/uninstall.sh && ! test -e ~/pp && ! test -e ~/.local/bin/polypi"
  check "refuses to install into a folder that is not PolyPI's" "! sh $r64 --install-dir ~/polypi-src 2>/dev/null && test -d ~/polypi-src/scripts"
  check "as root: /opt/polypi, /usr/local/bin/polypi, a menu entry for everyone" \
    "sudo sh $r64 > /dev/null && test -x /opt/polypi/polypi && test -L /usr/local/bin/polypi &&
     desktop-file-validate /usr/local/share/applications/polypi.desktop"
  check "... and removed again" "sudo sh /opt/polypi/uninstall.sh > /dev/null && ! test -e /opt/polypi && ! test -e /usr/local/bin/polypi &&
     ! test -e /usr/local/share/applications/polypi.desktop"

  if [ -n "$run32" ]; then
    echo "== i686 ($(basename "$run32")) on the VM's 32-bit libraries"
    local L32="libc6:i386 libgcc-s1:i386 libasound2t64:i386 libx11-6:i386 libxext6:i386 libxcursor1:i386 libxi6:i386
      libxfixes3:i386 libxrandr2:i386 libxss1:i386 libxkbcommon0:i386 libwayland-client0:i386 libwayland-cursor0:i386
      libwayland-egl1:i386 libdecor-0-0:i386 libegl1:i386 libgl1:i386 libgles2:i386 libgl1-mesa-dri:i386
      libpipewire-0.3-0t64:i386 libpulse0:i386 libudev1:i386 libdbus-1-3:i386"
    check "32-bit libraries installed (multiarch)" "dpkg --print-foreign-architectures | grep -q i386 ||
      sudo dpkg --add-architecture i386; sudo apt-get update -qq && sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -qq $(echo $L32) > /dev/null"
    check "--check" "sh $r32 --check"
    check "installs into ~/polypi32 (--no-menu)" "sh $r32 --install-dir ~/polypi32 --no-menu > /dev/null && test -x ~/polypi32/polypi && ! test -e ~/.local/bin/polypi"
    check "the program is 32-bit x86" "file -L ~/polypi32/polypi ~/polypi32/libSDL3.so.0 | grep -Ec 'ELF 32-bit LSB.*Intel (80386|i386)' | grep -qx 2"
    # The unit tests of the i686 build (ctest's programs; ft81x_tests reads one picture from the source tree's path)
    RSYNC_RSH="ssh -F $VM/ssh_config" rsync -a "$ROOT/build/linux-i686/bin/"{polypi_platform_tests,polypi_input_tests,polypi_fs_tests,polypi_midi_test,ft81x_tests} \
      polypi-vm:polypi32-tests/
    ssh_vm "sudo mkdir -p '$ROOT/tests/ft81x/data' && sudo chown pi '$ROOT/tests/ft81x/data'"
    RSYNC_RSH="ssh -F $VM/ssh_config" rsync -a "$ROOT/tests/ft81x/data/photo.jpg" "polypi-vm:$ROOT/tests/ft81x/data/"
    local t
    for t in polypi_platform_tests polypi_input_tests polypi_fs_tests "polypi_midi_test --unit" "ft81x_tests /tmp/ft81x-out"; do
      check "unit tests: $t" "cd ~/polypi32-tests && ./$t > ~/polypi32-tests/${t%% *}.log 2>&1 || { tail -5 ~/polypi32-tests/${t%% *}.log; false; }"
    done
    check "--display null: a new card is filled, the firmware runs" \
      "~/polypi32/polypi --display null --audio null --midi none --seconds 3 --sd ~/card32 && test -f ~/card32/System/version.txt"
    cmd_session x11 >/dev/null
    # The demo through the 32-bit audio engine into a WAV at the card's pace (no sound server involved)
    check "x11: a demo rendered to WAV (--audio wav) is not silent" \
      "$(session_env x11) rm -rf ~/wav-i686; mkdir ~/wav-i686; ~/polypi32/polypi --audio wav --audio-file ~/wav-i686/demo.wav \
       --keys-script ~/polypi-src/demo.keys --script-out ~/wav-i686 > ~/wav-i686/log.txt 2>&1;
       python3 -c 'import wave, array, math, sys
w = wave.open(sys.argv[1]); d = array.array(chr(104), w.readframes(w.getnframes()))
sys.exit(math.sqrt(sum(x * x for x in d) / max(1, len(d))) < 100)' ~/wav-i686/demo.wav"
    check "x11: scripts/keys_scenario.sh with the 32-bit build" \
      "$(session_env x11) cd ~/polypi-src && scripts/keys_scenario.sh --build ~/polypi32 --out ~/keys-i686 > ~/keys-i686.log 2>&1 || { tail -15 ~/keys-i686.log; false; }"
    local res rms; res="$(demo_rms '~/polypi32/polypi' x11 '~/demo-i686')"; rms="$(sed -n 1p <<< "$res")"
    if [ "${rms:-0}" -gt 100 ]; then echo "ok   x11: sound through SDL $(sed -n 2p <<< "$res") (monitor RMS $rms)"
    else echo "fail x11: sound (monitor RMS ${rms:-?})"; fails=$((fails + 1)); fi
    cmd_session wayland >/dev/null
    check "wayland: a 32-bit window" "$(session_env wayland) ~/polypi32/polypi --seconds $((5 * SLOW)) --sd ~/card32 --audio null 2>&1 | grep -Eq ' video +wayland,'"
    check "uninstall.sh" "sh ~/polypi32/uninstall.sh > /dev/null && ! test -e ~/polypi32"
  fi
  [ $fails = 0 ] && echo PASS || { echo "FAIL ($fails), remote output in $out/remote.log"; return 1; }
}

case "${1:-}" in
  create) shift; cmd_create "$@" ;;
  start) shift; cmd_start "$@" ;;
  wait) shift; cmd_wait ;;
  stop) shift; cmd_stop ;;
  ssh) shift; ssh_vm "$@" ;;
  session) shift; cmd_session "$@" ;;
  shot) shift; cmd_shot "$@" ;;
  key) shift; cmd_key "$@" ;;
  deploy) shift; [ "$VM_ARCH" = arm64 ] || die "deploy is for the arm64 VM (a Pi build); amd64: check-run"; exec "$ROOT/scripts/deploy_pi.sh" --ssh-config "$VM/ssh_config" --host polypi-vm --arch arm64 "$@" ;;
  run) shift; cmd_run "$@" ;;
  check) shift; cmd_check ;;
  check-run) shift; cmd_check_run "$@" ;;
  destroy) shift; running && die "stop it first"; rm -f "$VM/disk.qcow2" "$VM/seed.iso" "$VM/serial.log"; echo "disk deleted" ;;
  *) sed -n '2,35p' "$0"; exit 2 ;;
esac
