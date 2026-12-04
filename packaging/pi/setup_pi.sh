#!/bin/sh
# One-time system setup of a Raspberry Pi for PolyPI. scripts/deploy_pi.sh copies this next to
# polypi and runs it with sudo; it can also be run by hand on the Pi:
#   sudo ~/polypi/pi/setup_pi.sh [--user pi] [--dir ~pi/polypi] [--service] [--start] [--uninstall]
#     (no option)   packages, groups, real-time limit, Pi defaults in polypi.ini
#     --service     also install and enable polypi.service: the tracker on tty1 at every boot
#     --start       start the service now (stops the login prompt on tty1)
#     --uninstall   remove the service and give tty1 its login prompt back (files stay)
set -eu
USER_NAME="${SUDO_USER:-pi}"
DIR=""
SERVICE=0
START=0
UNINSTALL=0
while [ $# -gt 0 ]; do
  case "$1" in
    --user) USER_NAME="$2"; shift 2 ;;
    --dir) DIR="$2"; shift 2 ;;
    --service) SERVICE=1; shift ;;
    --start) START=1; shift ;;
    --uninstall) UNINSTALL=1; shift ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done
[ "$(id -u)" = 0 ] || { echo "run as root (sudo)" >&2; exit 1; }
HOME_DIR="$(getent passwd "$USER_NAME" | cut -d: -f6)"
[ -n "$HOME_DIR" ] || { echo "no user $USER_NAME" >&2; exit 1; }
[ -n "$DIR" ] || DIR="$HOME_DIR/polypi"
HERE="$(cd "$(dirname "$0")" && pwd)"

if [ "$UNINSTALL" = 1 ]; then
  systemctl disable --now polypi.service 2>/dev/null || true
  rm -f /etc/systemd/system/polypi.service
  systemctl daemon-reload
  systemctl enable getty@tty1.service
  systemctl start getty@tty1.service
  echo "polypi.service removed, login prompt back on tty1"
  exit 0
fi

# ---- packages polypi loads at run time (SDL3 comes with polypi; KMSDRM needs Mesa's GBM/EGL/GLES)
need=""
for p in libgbm1 libegl1 libgles2 libgl1-mesa-dri libdrm2 libudev1; do
  dpkg-query -W -f='${Status}' "$p" 2>/dev/null | grep -q "ok installed" || need="$need $p"
done
# libasound2 is libasound2t64 since Debian 13 (trixie)
if ! dpkg-query -W -f='${Status}' libasound2t64 2>/dev/null | grep -q "ok installed" &&
   ! dpkg-query -W -f='${Status}' libasound2 2>/dev/null | grep -q "ok installed"; then
  if apt-cache show libasound2t64 >/dev/null 2>&1; then need="$need libasound2t64"; else need="$need libasound2"; fi
fi
if [ -n "$need" ]; then
  echo "installing:$need"
  apt-get update -qq
  # shellcheck disable=SC2086
  DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends $need
else
  echo "packages: all present"
fi

# ---- groups: display (video, render), keyboard (input), sound (audio)
for g in audio video render input; do
  getent group "$g" >/dev/null && usermod -aG "$g" "$USER_NAME"
done

# ---- real-time priority for the audio render / MIDI threads in any login (ssh too; the service sets
# LimitRTPRIO itself). Takes effect at the next login.
cat > /etc/security/limits.d/95-polypi.conf <<'EOF'
# PolyPI: SCHED_FIFO for the audio render and MIDI output threads (polypi.ini [audio] rt_priority)
@audio - rtprio 95
EOF

# ---- Pi defaults in the user's polypi.ini (only keys not set yet: the user's choices stay).
# Measured on a Pi 2 (docs/raspberry-pi.md): a 256-frame buffer gave occasional ALSA xruns, 512 none; the
# screen renders in 11 ms with 4 threads instead of 21 ms with one. Faster boards keep 256.
model="$(tr -d '\0' < /proc/device-tree/model 2>/dev/null || true)"
case "$model" in
  *"Pi 2"*|*"Pi Zero 2"*) buffer=512 ;;
  *) buffer=256 ;;
esac
if [ -x "$DIR/polypi" ]; then
  ini="$(su - "$USER_NAME" -c "'$DIR/polypi' --set-default audio.device=hdmi --set-default audio.buffer=$buffer \
    --set-default video.render_threads=4" 2>/dev/null | tail -1)"
  echo "${model:-unknown board}: Pi defaults (buffer $buffer, 4 render threads) in $ini"
fi

# ---- the service
install -d /usr/local/lib/polypi
install -m 755 "$HERE/governor.sh" "$HERE/stopped.sh" /usr/local/lib/polypi/
[ -f /etc/default/polypi ] || install -m 644 "$HERE/polypi.default" /etc/default/polypi
if [ "$SERVICE" = 1 ]; then
  sed -e "s|@USER@|$USER_NAME|g" -e "s|@HOME@|$HOME_DIR|g" -e "s|@DIR@|$DIR|g" "$HERE/polypi.service" \
    > /etc/systemd/system/polypi.service
  systemctl daemon-reload
  # tty1 belongs to PolyPI at boot; the login prompt comes back when PolyPI is quit (stopped.sh).
  systemctl disable getty@tty1.service 2>/dev/null || true
  systemctl enable polypi.service
  echo "polypi.service enabled: PolyPI starts on tty1 at boot"
fi
if [ "$START" = 1 ]; then
  systemctl restart polypi.service
  echo "polypi.service started"
fi
