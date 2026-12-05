#!/bin/sh
# Starts PolyPI in the desktop session of the user who runs this (from ssh too, without that session's
# environment): finds the live Wayland socket, else the X11 display, and starts polypi there detached,
# its log in the journal (journalctl -t polypi). A running polypi of this user is stopped first.
#   ~/polypi/pi/desktop_start.sh [polypi options...]        (setup_pi.sh --desktop --start runs it)
set -eu
POLYPI="${POLYPI:-$(cd "$(dirname "$0")/.." && pwd)/polypi}"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
listening() { ss -xlH 2>/dev/null | grep -qE "[[:space:]]@?$1[[:space:]]"; }
if [ -z "${WAYLAND_DISPLAY:-}" ] && [ -z "${DISPLAY:-}" ]; then
  # A compositor that quit can leave its socket file behind: only a socket someone listens on counts.
  for s in "$XDG_RUNTIME_DIR"/wayland-[0-9]*; do
    case "$s" in *.lock) continue ;; esac
    [ -S "$s" ] && listening "$s" && { export WAYLAND_DISPLAY="${s##*/}"; break; }
  done
  if [ -z "${WAYLAND_DISPLAY:-}" ]; then
    for s in /tmp/.X11-unix/X[0-9]*; do
      [ -S "$s" ] && listening "$s" && { export DISPLAY=":${s##*/X}"; break; }
    done
  fi
  [ -n "${WAYLAND_DISPLAY:-}${DISPLAY:-}" ] || { echo "no desktop session is running for $(id -un)" >&2; exit 1; }
fi
if [ -n "${DISPLAY:-}" ] && [ -z "${XAUTHORITY:-}" ] && [ -f "$HOME/.Xauthority" ]; then
  export XAUTHORITY="$HOME/.Xauthority"
fi
if pkill -x -u "$(id -u)" polypi 2>/dev/null; then sleep 1; fi
cd "$HOME"
setsid systemd-cat -t polypi "$POLYPI" "$@" </dev/null >/dev/null 2>&1 &
echo "PolyPI started on ${WAYLAND_DISPLAY:+Wayland $WAYLAND_DISPLAY}${DISPLAY:+X11 $DISPLAY} (log: journalctl -t polypi)"
