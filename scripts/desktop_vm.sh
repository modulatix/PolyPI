#!/usr/bin/env bash
# A Debian 13 arm64 virtual machine with a desktop (Wayland and X11) on this Mac, for checking PolyPI's
# desktop mode without a Raspberry Pi: QEMU with hvf acceleration and virtio-gpu, no window of its own.
#
#   scripts/desktop_vm.sh <command> [args]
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
#     deploy [args]      scripts/deploy_pi.sh to the VM (--arch arm64; extra args pass through)
#     run [args]         (re)start ~/polypi/polypi in the running desktop session (log: journalctl -t polypi)
#     check              after deploy --desktop: in a Wayland and an X11 session each - the window (driver from the
#                        log, a frame in build/vm/check), Caps Lock on the VM's keyboard turning the pads layer on,
#                        scripts/keys_scenario.sh, and the sound reaching PipeWire (a demo, its monitor recorded)
#     destroy            delete the VM's disk (the downloaded image stays)
#
# Everything lives in build/vm (git-ignored): the image, disk.qcow2, the SSH key, monitor.sock, ssh_config.
# SSH: 127.0.0.1:2222 (ssh -F build/vm/ssh_config polypi-vm). The console password of pi is "polypi".
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VM="${POLYPI_VM_DIR:-$ROOT/build/vm}"
IMAGE_NAME=debian-13-generic-arm64.qcow2
IMAGE_URL="https://cloud.debian.org/images/cloud/trixie/latest/$IMAGE_NAME"
SSH_PORT="${POLYPI_VM_SSH_PORT:-2222}"
DISK_SIZE=16G
QEMU_SHARE="$(brew --prefix qemu 2>/dev/null || echo /opt/homebrew)/share/qemu"
PKGS="lightdm labwc openbox xserver-xorg-core xserver-xorg-input-libinput xterm foot dbus-user-session \
pipewire pipewire-pulse pipewire-alsa wireplumber pulseaudio-utils alsa-utils libgl1-mesa-dri libegl1 \
libgles2 libgbm1 libdecor-0-0 libdecor-0-plugin-1-gtk rsync dex python3-xdg"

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
  echo "created $VM/disk.qcow2; next: scripts/desktop_vm.sh start && scripts/desktop_vm.sh wait"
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
  qemu-system-aarch64 -name polypi-vm -machine virt -accel hvf -cpu host -smp 4 -m 4096 \
    -bios "$QEMU_SHARE/edk2-aarch64-code.fd" \
    -drive "file=$VM/disk.qcow2,format=qcow2,if=virtio,discard=unmap" "${seed[@]}" \
    -nic "user,model=virtio-net-pci,hostfwd=tcp:127.0.0.1:$SSH_PORT-:22" \
    -device virtio-gpu-pci,xres=1920,yres=1080 \
    -device qemu-xhci -device usb-kbd -device usb-tablet \
    -audiodev "$audiodev" -device virtio-sound-pci,audiodev=snd0 \
    "${display[@]}" -monitor "unix:$VM/monitor.sock,server,nowait" \
    -serial "file:$VM/serial.log" -pidfile "$VM/qemu.pid" -daemonize
  echo "started (pid $(cat "$VM/qemu.pid")); serial console: $VM/serial.log"
}

cmd_wait() {
  running || die "not running"
  local t=0
  until ssh_vm true 2>/dev/null; do
    t=$((t + 5)); [ $t -gt 1200 ] && die "no SSH after 20 min (see $VM/serial.log)"
    sleep 5
  done
  # The first boot installs the desktop and reboots: wait until cloud-init is done and lightdm runs.
  until ssh_vm 'cloud-init status 2>/dev/null | grep -q "status: done" && systemctl is-active -q lightdm &&
                ls /run/user/$(id -u)/wayland-* /tmp/.X11-unix/X0 >/dev/null 2>&1' 2>/dev/null; do
    t=$((t + 5)); [ $t -gt 1800 ] && die "the desktop did not come up (ssh in and check cloud-init / lightdm)"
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
      t=$((t + 1)); [ $t -gt 60 ] && die "labwc did not start"; sleep 1; done
  else
    until ssh_vm 'pgrep -u pi -x openbox >/dev/null'; do
      t=$((t + 1)); [ $t -gt 60 ] && die "openbox did not start"; sleep 1; done
  fi
  sleep 3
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

cmd_check() {
  local out="$VM/check" fails=0
  rm -rf "$out" && mkdir -p "$out"
  # keys_scenario.sh needs its scripts, the keys scripts and the firmware's card files.
  ssh_vm 'mkdir -p ~/polypi-src/external/tracker-ce ~/polypi-src/tests'
  RSYNC_RSH="ssh -F $VM/ssh_config" rsync -a --delete "$ROOT/scripts" "$ROOT/tests/keys" "$ROOT/external/tracker-ce/sd-card" \
    polypi-vm:polypi-src/stage/
  ssh_vm 'cd ~/polypi-src && rm -rf scripts tests/keys external/tracker-ce/sd-card &&
          mv stage/scripts . && mv stage/keys tests/ && mv stage/sd-card external/tracker-ce/ && rmdir stage'
  sed 's/^wait 60000/wait 15000/' "$ROOT/tests/keys/pi-demo-play.keys" > "$out/demo.keys"
  RSYNC_RSH="ssh -F $VM/ssh_config" rsync -a "$out/demo.keys" polypi-vm:polypi-src/demo.keys
  local ok
  for s in wayland x11; do
    echo "== $s"
    cmd_session "$s" >/dev/null
    local env='export XDG_RUNTIME_DIR=/run/user/$(id -u); '
    [ "$s" = wayland ] && env+='export WAYLAND_DISPLAY=wayland-0;' || env+='export DISPLAY=:0;'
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
    local rms; rms="$(ssh_vm "$env rm -rf ~/demo-$s; mkdir ~/demo-$s
      (sleep 18; timeout 8 parecord --device=@DEFAULT_MONITOR@ --file-format=wav ~/demo-$s/monitor.wav) &
      ~/polypi/polypi --keys-script ~/polypi-src/demo.keys --script-out ~/demo-$s > ~/demo-$s/log.txt 2>&1; wait
      python3 -c 'import wave, array, math, sys
w = wave.open(sys.argv[1]); d = array.array(chr(104), w.readframes(w.getnframes()))
print(round(math.sqrt(sum(x * x for x in d) / max(1, len(d)))))' ~/demo-$s/monitor.wav")"
    local server; server="$(ssh_vm "sed -n 's/.*output: SDL \([a-z]*\),.*/\1/p' ~/demo-$s/log.txt")"
    ok=fail; [ "${rms:-0}" -gt 100 ] && ok=ok; [ $ok = ok ] || fails=$((fails + 1))
    echo "$ok   sound through SDL $server reaches PipeWire (monitor RMS ${rms:-?})"
  done
  cmd_session wayland >/dev/null
  [ $fails = 0 ] && echo PASS || { echo "FAIL ($fails)"; return 1; }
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
  deploy) shift; exec "$ROOT/scripts/deploy_pi.sh" --ssh-config "$VM/ssh_config" --host polypi-vm --arch arm64 "$@" ;;
  run) shift; cmd_run "$@" ;;
  check) shift; cmd_check ;;
  destroy) shift; running && die "stop it first"; rm -f "$VM/disk.qcow2" "$VM/seed.iso" "$VM/serial.log"; echo "disk deleted" ;;
  *) sed -n '2,26p' "$0"; exit 2 ;;
esac
