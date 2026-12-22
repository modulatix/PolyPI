#!/usr/bin/env bash
# Cross-builds PolyPI for the Raspberry Pi and installs it over ssh.
#
#   scripts/deploy_pi.sh [--host pi@IP] [--arch armhf|arm64] [--sd DIR | --no-sd] [--no-build]
#                      [--service] [--start] [--console | --desktop] [--no-setup] [--tests] [--ssh-config FILE]
#     --host      ssh target, e.g. pi@192.168.1.20 (default: $PI_HOST or PI_HOST in local.env); key login
#     --arch      armhf (32-bit Raspberry Pi OS, Pi 2 and later; default) or arm64 (64-bit OS, Pi 3+)
#     --sd DIR    card contents to copy into ~/PolyPI on the Pi (default build/stock-sd if it exists,
#                 else build/sd-card from scripts/fill_sd.sh). Only adds and updates: projects made on
#                 the Pi are never deleted. Then the firmware's own card content (tracker-ce/sd-card,
#                 System/...) is laid over it as scripts/fill_sd.sh does, so the System/ content always
#                 matches the binary even when DIR is an older snapshot. --no-sd skips both.
#     --no-build  copy what is already built
#     --service   install polypi.service: the tracker on tty1 at every boot (packaging/pi/setup_pi.sh)
#     --start     (re)start the service now
#     --console   Raspberry Pi OS with a desktop: boot to the console instead (the desktop holds the
#                 screen); with --start the running desktop is stopped now (setup_pi.sh --console)
#     --desktop   PolyPI as a window of the desktop instead, started at login; with --start it is (re)started
#                 in the running desktop session now (setup_pi.sh --desktop). Not with --service/--console.
#                 The application menu entry is installed either way.
#     --no-setup  only copy files (no sudo): binary, libSDL3, tools, card
#     --tests     also copy the test programs (polypi_*_test(s), ft81x_bench)
#     --ssh-config  an ssh config file for the host (scripts/desktop_vm.sh deploy: the QEMU VM)
#
# On the Pi:  ~/polypi/polypi, ~/polypi/lib/libSDL3.so.0, ~/polypi/polypi_uinput, ~/polypi/plugins (PolyPI's synths
# and effects, which the program copies to the card), ~/polypi/sdk (build_plugin.sh), ~/polypi/pi/ (setup, service); the card in ~/PolyPI; settings in ~/.config/polypi/polypi.ini. Nothing from the stock
# Polyend card goes into git: build/stock-sd is local (docs/audio.md).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# The Pi's address: --host, else $PI_HOST, else PI_HOST in local.env at the repository root (git-ignored).
[ -z "${PI_HOST:-}" ] && [ -f "$ROOT/local.env" ] && . "$ROOT/local.env"
HOST="${PI_HOST:-}"
ARCH=armhf
SD=""
NO_SD=0
BUILD=1
SERVICE=0
START=0
CONSOLE=0
DESKTOP=0
SETUP=1
SSH_CONFIG=""
TESTS=0
while [ $# -gt 0 ]; do
  case "$1" in
    --host) HOST="$2"; shift 2 ;;
    --arch) ARCH="$2"; shift 2 ;;
    --sd) SD="$2"; shift 2 ;;
    --no-sd) NO_SD=1; shift ;;
    --no-build) BUILD=0; shift ;;
    --service) SERVICE=1; shift ;;
    --start) START=1; shift ;;
    --console) CONSOLE=1; shift ;;
    --desktop) DESKTOP=1; shift ;;
    --ssh-config) SSH_CONFIG="$2"; shift 2 ;;
    --no-setup) SETUP=0; shift ;;
    --tests) TESTS=1; shift ;;
    -h|--help) sed -n '2,26p' "$0"; exit 0 ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done
case "$ARCH" in armhf|arm64) ;; *) echo "--arch armhf or arm64" >&2; exit 2 ;; esac
B="$ROOT/build/rpi-$ARCH/bin"
[ -n "$HOST" ] || { echo "no Pi address: --host pi@IP, PI_HOST=pi@IP, or PI_HOST in local.env" >&2; exit 2; }
if [ "$DESKTOP" = 1 ] && { [ "$SERVICE" = 1 ] || [ "$CONSOLE" = 1 ]; }; then
  echo "--desktop (a window on the desktop) or --service/--console (the console): pick one" >&2; exit 2
fi
SSH_OPTS=(-o BatchMode=yes -o ConnectTimeout=10)
[ -n "$SSH_CONFIG" ] && SSH_OPTS=(-F "$SSH_CONFIG" "${SSH_OPTS[@]}")
SSH=(ssh "${SSH_OPTS[@]}" "$HOST")
export RSYNC_RSH="ssh ${SSH_OPTS[*]}"

if [ "$BUILD" = 1 ]; then
  [ -f "$ROOT/build/deps/sdl3/$ARCH/lib/libSDL3.so.0" ] || "$ROOT/scripts/build_sdl3.sh" "$ARCH"
  [ -f "$ROOT/build/rpi-$ARCH/build.ninja" ] || cmake --preset "rpi-$ARCH" -S "$ROOT" >/dev/null
  targets=(polypi polypi_uinput)
  [ "$TESTS" = 1 ] && targets+=(polypi_platform_tests polypi_input_tests polypi_fs_tests polypi_audio_test \
    polypi_plugins_test polypi_plugin_file_tests polypi_synth_files_test polypi_midi_test ft81x_bench)
  cmake --build "$ROOT/build/rpi-$ARCH" --target "${targets[@]}"
fi

remote_arch="$("${SSH[@]}" dpkg --print-architecture)"
[ "$remote_arch" = "$ARCH" ] || { echo "the Pi runs $remote_arch, not $ARCH (--arch $remote_arch)" >&2; exit 1; }

echo "== files -> $HOST:polypi/"
"${SSH[@]}" 'mkdir -p ~/polypi/lib ~/polypi/pi'
rsync -az "$B/polypi" "$B/polypi_uinput" "$HOST:polypi/"
rsync -az --delete "$ROOT/build/rpi-$ARCH/plugins" "$ROOT/build/rpi-$ARCH/sdk" "$HOST:polypi/"
rsync -az "$ROOT/build/deps/sdl3/$ARCH/lib/libSDL3.so.0" "$ROOT/build/deps/sdl3/$ARCH/lib/libSDL3.so.0".* "$HOST:polypi/lib/"
rsync -az "$ROOT/packaging/pi/setup_pi.sh" "$ROOT/packaging/pi/governor.sh" "$ROOT/packaging/pi/stopped.sh" \
  "$ROOT/packaging/pi/polypi.service" "$ROOT/packaging/pi/polypi.default" "$ROOT/packaging/polypi.ini.example" \
  "$ROOT/packaging/pi/polypi.desktop" "$ROOT/packaging/pi/desktop_start.sh" "$HOST:polypi/pi/"
rsync -az "$ROOT/packaging/macos/PolyPI.svg" "$HOST:polypi/pi/polypi.svg"
if [ "$TESTS" = 1 ]; then
  rsync -az "$B"/polypi_platform_tests "$B"/polypi_input_tests "$B"/polypi_fs_tests "$B"/polypi_audio_test \
    "$B"/polypi_plugins_test "$B"/polypi_plugin_file_tests "$B"/polypi_synth_files_test "$B"/polypi_midi_test \
    "$B"/ft81x_bench "$ROOT/build/rpi-$ARCH/test-plugins" "$HOST:polypi/"
fi

if [ "$NO_SD" = 0 ]; then
  if [ -z "$SD" ]; then
    if [ -d "$ROOT/build/stock-sd/Projects" ]; then SD="$ROOT/build/stock-sd"
    else SD="$ROOT/build/sd-card"; [ -d "$SD/Projects" ] || "$ROOT/scripts/fill_sd.sh" "$SD" >/dev/null; fi
  fi
  echo "== card $SD -> $HOST:PolyPI/"
  rsync -a --update --exclude .DS_Store --exclude '._*' "$SD/" "$HOST:PolyPI/"
  # The firmware checks System/version.txt against its own version ("SD /System/ content outdated"): a
  # snapshot like build/stock-sd keeps the System/ of the release it was filled from. The program
  # deployed here has no sd-card/ next to it, so CardSeed cannot update the card on the Pi itself.
  echo "== firmware card content -> $HOST:PolyPI/ (System content version $(cat "$ROOT/external/tracker-ce/sd-card/System/version.txt"))"
  rsync -rt --exclude .gitkeep --exclude .DS_Store "$ROOT/external/tracker-ce/sd-card/" "$HOST:PolyPI/"
fi

if [ "$SETUP" = 1 ]; then
  echo "== system setup (sudo)"
  opts=""
  [ "$SERVICE" = 1 ] && opts="$opts --service"
  [ "$START" = 1 ] && opts="$opts --start"
  [ "$CONSOLE" = 1 ] && opts="$opts --console"
  [ "$DESKTOP" = 1 ] && opts="$opts --desktop"
  "${SSH[@]}" "sudo -n ~/polypi/pi/setup_pi.sh --user \$(id -un) --dir \$HOME/polypi $opts"
fi
if [ "$DESKTOP" = 1 ]; then
  echo "done: PolyPI is in the desktop's application menu; restart it in the session: ssh $HOST polypi/pi/desktop_start.sh"
else
  echo "done: ssh $HOST '~/polypi/polypi'   (or: sudo systemctl start polypi)"
fi
