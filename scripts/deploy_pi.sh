#!/usr/bin/env bash
# Cross-builds PolyPI for the Raspberry Pi and installs it over ssh.
#
#   scripts/deploy_pi.sh [--host pi@IP] [--arch armhf|arm64] [--sd DIR | --no-sd] [--no-build]
#                      [--service] [--start] [--console] [--no-setup] [--tests]
#     --host      ssh target, e.g. pi@192.168.1.20 (default: $PI_HOST or PI_HOST in local.env); key login
#     --arch      armhf (32-bit Raspberry Pi OS, Pi 2 and later; default) or arm64 (64-bit OS, Pi 3+)
#     --sd DIR    card contents to copy into ~/PolyPI on the Pi (default build/stock-sd if it exists,
#                 else build/sd-card from scripts/fill_sd.sh). Only adds and updates: projects made on
#                 the Pi are never deleted. --no-sd skips it.
#     --no-build  copy what is already built
#     --service   install polypi.service: the tracker on tty1 at every boot (packaging/pi/setup_pi.sh)
#     --start     (re)start the service now
#     --console   Raspberry Pi OS with a desktop: boot to the console instead (the desktop holds the
#                 screen); with --start the running desktop is stopped now (setup_pi.sh --console)
#     --no-setup  only copy files (no sudo): binary, libSDL3, tools, card
#     --tests     also copy the test programs (polypi_*_test, ft81x_bench)
#
# On the Pi:  ~/polypi/polypi, ~/polypi/lib/libSDL3.so.0, ~/polypi/polypi_uinput, ~/polypi/pi/ (setup,
# service); the card in ~/PolyPI; settings in ~/.config/polypi/polypi.ini. Nothing from the stock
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
SETUP=1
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
    --no-setup) SETUP=0; shift ;;
    --tests) TESTS=1; shift ;;
    -h|--help) sed -n '2,22p' "$0"; exit 0 ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done
case "$ARCH" in armhf|arm64) ;; *) echo "--arch armhf or arm64" >&2; exit 2 ;; esac
B="$ROOT/build/rpi-$ARCH/bin"
[ -n "$HOST" ] || { echo "no Pi address: --host pi@IP, PI_HOST=pi@IP, or PI_HOST in local.env" >&2; exit 2; }
SSH=(ssh -o BatchMode=yes -o ConnectTimeout=10 "$HOST")

if [ "$BUILD" = 1 ]; then
  [ -f "$ROOT/build/deps/sdl3/$ARCH/lib/libSDL3.so.0" ] || "$ROOT/scripts/build_sdl3.sh" "$ARCH"
  [ -f "$ROOT/build/rpi-$ARCH/build.ninja" ] || cmake --preset "rpi-$ARCH" -S "$ROOT" >/dev/null
  targets=(polypi polypi_uinput)
  [ "$TESTS" = 1 ] && targets+=(polypi_platform_tests polypi_input_tests polypi_fs_tests polypi_audio_test ft81x_bench)
  cmake --build "$ROOT/build/rpi-$ARCH" --target "${targets[@]}"
fi

remote_arch="$("${SSH[@]}" dpkg --print-architecture)"
[ "$remote_arch" = "$ARCH" ] || { echo "the Pi runs $remote_arch, not $ARCH (--arch $remote_arch)" >&2; exit 1; }

echo "== files -> $HOST:polypi/"
"${SSH[@]}" 'mkdir -p ~/polypi/lib ~/polypi/pi'
rsync -az "$B/polypi" "$B/polypi_uinput" "$HOST:polypi/"
rsync -az "$ROOT/build/deps/sdl3/$ARCH/lib/libSDL3.so.0" "$ROOT/build/deps/sdl3/$ARCH/lib/libSDL3.so.0".* "$HOST:polypi/lib/"
rsync -az "$ROOT/packaging/pi/setup_pi.sh" "$ROOT/packaging/pi/governor.sh" "$ROOT/packaging/pi/stopped.sh" \
  "$ROOT/packaging/pi/polypi.service" "$ROOT/packaging/pi/polypi.default" "$ROOT/packaging/polypi.ini.example" "$HOST:polypi/pi/"
if [ "$TESTS" = 1 ]; then
  rsync -az "$B"/polypi_platform_tests "$B"/polypi_input_tests "$B"/polypi_fs_tests "$B"/polypi_audio_test \
    "$B"/ft81x_bench "$HOST:polypi/"
fi

if [ "$NO_SD" = 0 ]; then
  if [ -z "$SD" ]; then
    if [ -d "$ROOT/build/stock-sd/Projects" ]; then SD="$ROOT/build/stock-sd"
    else SD="$ROOT/build/sd-card"; [ -d "$SD/Projects" ] || "$ROOT/scripts/fill_sd.sh" "$SD" >/dev/null; fi
  fi
  echo "== card $SD -> $HOST:PolyPI/"
  rsync -a --update --exclude .DS_Store --exclude '._*' "$SD/" "$HOST:PolyPI/"
fi

if [ "$SETUP" = 1 ]; then
  echo "== system setup (sudo)"
  opts=""
  [ "$SERVICE" = 1 ] && opts="$opts --service"
  [ "$START" = 1 ] && opts="$opts --start"
  [ "$CONSOLE" = 1 ] && opts="$opts --console"
  "${SSH[@]}" "sudo -n ~/polypi/pi/setup_pi.sh --user \$(id -un) --dir \$HOME/polypi $opts"
fi
echo "done: ssh $HOST '~/polypi/polypi'   (or: sudo systemctl start polypi)"
