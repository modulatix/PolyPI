#!/bin/sh
# One-time system setup of a Raspberry Pi for PolyPI. scripts/deploy_pi.sh copies this next to
# polypi and runs it with sudo; it can also be run by hand on the Pi:
#   sudo ~/polypi/pi/setup_pi.sh [--user pi] [--dir ~pi/polypi] [--service] [--start] [--console | --desktop]
#                                 [--uninstall]
# The Debian package installs it as /usr/lib/polypi/pi/setup_pi.sh, run as "sudo polypi-setup [options]"
# (scripts/make_deb.sh). Installed like that, the package owns the menu entry, the icon, the real-time limit
# and /etc/default/polypi, so this script leaves them alone; its own state is in /var/lib/polypi.
#     (no option)   packages, groups, real-time limit, Pi defaults in polypi.ini, the PolyPI entry in the
#                   desktop's application menu (where there is a desktop)
#     --user NAME   whose PolyPI it is (default: the user who ran sudo; for the package's --uninstall: the
#                   user it was set up for)
#     --service     also install and enable polypi.service: the tracker on tty1 at every boot
#     --start       start the service now (stops the login prompt on tty1); with --desktop: start PolyPI
#                   in the running desktop session (or start the desktop)
#     --console     Raspberry Pi OS with a desktop: boot to the console instead (default target
#                   multi-user.target), and with --start stop the running desktop now. A desktop holds
#                   the screen (DRM master), so PolyPI on tty1 cannot open it.
#     --desktop     the other way round: PolyPI as a window of the desktop, started at login (XDG autostart).
#                   Removes polypi.service and undoes --console. Not with --service or --console.
#     --uninstall   remove the service, the menu entry and the autostart, give tty1 its login prompt back
#                   (files stay); after --console, the desktop comes back at the next boot
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
PACKAGED=0
[ "$HERE" = /usr/lib/polypi/pi ] && PACKAGED=1
USER_NAME="${SUDO_USER:-}"
[ "$USER_NAME" = root ] && USER_NAME=""
DIR=""
SERVICE=0
START=0
CONSOLE=0
DESKTOP=0
UNINSTALL=0
while [ $# -gt 0 ]; do
  case "$1" in
    --user) USER_NAME="$2"; shift 2 ;;
    --dir) DIR="$2"; shift 2 ;;
    --service) SERVICE=1; shift ;;
    --start) START=1; shift ;;
    --console) CONSOLE=1; shift ;;
    --desktop) DESKTOP=1; shift ;;
    --uninstall) UNINSTALL=1; shift ;;
    -h|--help) sed -n '2,24p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option $1 (--help)" >&2; exit 2 ;;
  esac
done
[ "$(id -u)" = 0 ] || { echo "run as root (sudo)" >&2; exit 1; }
if [ "$DESKTOP" = 1 ] && { [ "$SERVICE" = 1 ] || [ "$CONSOLE" = 1 ]; }; then
  echo "--desktop is the window on a desktop; --service / --console the console: pick one" >&2
  exit 2
fi
if [ "$PACKAGED" = 1 ]; then
  # The package: the program in /usr/lib/polypi, the service's helpers next to this script, the state in
  # /var/lib/polypi (the user that was set up, for --uninstall when the package is removed).
  STATE=/var/lib/polypi
  [ -n "$DIR" ] || DIR=/usr/lib/polypi
  [ -n "$USER_NAME" ] || USER_NAME="$(cat "$STATE/user" 2>/dev/null || true)"
  LIB="$HERE"
else
  # scripts/deploy_pi.sh: the program in ~/polypi, the service's helpers copied to /usr/local/lib/polypi.
  STATE=/usr/local/lib/polypi
  LIB=/usr/local/lib/polypi
fi
[ -n "$USER_NAME" ] || USER_NAME=pi
HOME_DIR="$(getent passwd "$USER_NAME" | cut -d: -f6 || true)"
[ -n "$HOME_DIR" ] || { echo "no user $USER_NAME (--user NAME)" >&2; exit 1; }
[ -n "$DIR" ] || DIR="$HOME_DIR/polypi"
# The default target before --console, to give the desktop back on --uninstall / --desktop.
SAVED_TARGET="$STATE/default-target"
MENU_ENTRY=/usr/share/applications/polypi.desktop
ICON=/usr/share/icons/hicolor/scalable/apps/polypi.svg
AUTOSTART="$HOME_DIR/.config/autostart/polypi.desktop"
UNIT=/etc/systemd/system/polypi.service

# A file this installation wrote (it starts $DIR/polypi). A package and a deploy_pi.sh copy on the same Pi
# leave each other's service, autostart and menu entry alone.
ours() { [ -f "$1" ] && grep -q "$DIR/polypi" "$1"; }
# A file that belongs to an installed package (the menu entry and the icon of the Debian package).
packaged_file() { dpkg-query -S "$1" >/dev/null 2>&1; }

remove_service() {
  ours "$UNIT" || return 0
  systemctl disable --now polypi.service 2>/dev/null || true
  rm -f "$UNIT"
  systemctl daemon-reload
  systemctl enable getty@tty1.service
  systemctl start getty@tty1.service
  echo "polypi.service removed, login prompt back on tty1"
}
restore_target() {
  [ -f "$SAVED_TARGET" ] || return 0
  systemctl set-default "$(cat "$SAVED_TARGET")"
  rm -f "$SAVED_TARGET"
  echo "boot target $(systemctl get-default) again (the desktop comes back at the next boot)"
}

if [ "$UNINSTALL" = 1 ]; then
  remove_service
  if ours "$AUTOSTART"; then
    rm -f "$AUTOSTART"
    echo "autostart on the desktop removed"
  fi
  if [ "$PACKAGED" = 0 ] && ours "$MENU_ENTRY" && ! packaged_file "$MENU_ENTRY"; then
    rm -f "$MENU_ENTRY" "$ICON"
    command -v update-desktop-database >/dev/null && update-desktop-database -q /usr/share/applications || true
  fi
  restore_target
  [ "$PACKAGED" = 0 ] || rm -f "$STATE/user"
  exit 0
fi
if [ "$PACKAGED" = 1 ]; then
  install -d "$STATE"
  echo "$USER_NAME" > "$STATE/user"
fi

# ---- packages polypi loads at run time (SDL3 comes with polypi; KMSDRM needs Mesa's GBM/EGL/GLES).
# The package depends on them, so with it this finds everything installed.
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
# LimitRTPRIO itself). Takes effect at the next login. The package ships this file itself.
if [ "$PACKAGED" = 0 ]; then
  cat > /etc/security/limits.d/95-polypi.conf <<'EOF'
# PolyPI: SCHED_FIFO for the audio render and MIDI output threads (polypi.ini [audio] rt_priority)
@audio - rtprio 95
EOF
fi

# ---- Pi defaults in the user's polypi.ini (only keys not set yet: the user's choices stay).
# Measured on a Pi 2 through HDMI (docs/raspberry-pi.md): a 256-frame buffer gave occasional ALSA xruns, 512 none
# (the 3.5 mm output needs 1152, which polypi sees to itself); the
# screen renders in 11 ms with 4 threads instead of 21 ms with one. On a Pi 400 (Pi 4 family) 128 frames
# played a demo song through HDMI for 4 minutes with screens and menus switching without an underrun or
# xrun (11.6 ms queued instead of 14.5 ms; the stock demos load the audio thread under 12 %), and 4 threads
# are still the fastest. Other boards (Pi 3, 5: not measured yet) keep 256.
model="$(tr -d '\0' 2>/dev/null < /proc/device-tree/model || true)"
case "$model" in
  *"Pi 2"*|*"Pi Zero 2"*) buffer=512 ;;
  *"Pi 4"*|*"Pi 400"*|*"Compute Module 4"*) buffer=128 ;;
  *) buffer=256 ;;
esac
if [ -x "$DIR/polypi" ]; then
  ini="$(su - "$USER_NAME" -c "'$DIR/polypi' --set-default audio.device=hdmi --set-default audio.buffer=$buffer \
    --set-default video.render_threads=4" 2>/dev/null | tail -1)"
  echo "${model:-unknown board}: Pi defaults (buffer $buffer, 4 render threads) in $ini"
fi

# ---- the service's helpers (the package has them in /usr/lib/polypi/pi and /etc/default/polypi already)
if [ "$PACKAGED" = 0 ]; then
  install -d "$LIB"
  install -m 755 "$HERE/governor.sh" "$HERE/stopped.sh" "$LIB/"
fi
[ -f /etc/default/polypi ] || install -m 644 "$HERE/polypi.default" /etc/default/polypi
# ---- the application menu entry (any desktop: labwc, GNOME, KDE, Xfce, ...): a window on the desktop.
# The package has its own; a deploy_pi.sh copy next to the package does not overwrite it.
if [ "$PACKAGED" = 0 ] && [ -d /usr/share/applications ] && ! packaged_file "$MENU_ENTRY"; then
  sed -e "s|@DIR@|$DIR|g" "$HERE/polypi.desktop" > "$MENU_ENTRY"
  chmod 644 "$MENU_ENTRY"
  install -D -m 644 "$HERE/polypi.svg" "$ICON"
  command -v gtk-update-icon-cache >/dev/null && gtk-update-icon-cache -q -t /usr/share/icons/hicolor 2>/dev/null || true
  command -v update-desktop-database >/dev/null && update-desktop-database -q /usr/share/applications || true
fi

if [ "$SERVICE" = 1 ]; then
  sed -e "s|@USER@|$USER_NAME|g" -e "s|@HOME@|$HOME_DIR|g" -e "s|@DIR@|$DIR|g" -e "s|@LIB@|$LIB|g" \
    "$HERE/polypi.service" > "$UNIT"
  systemctl daemon-reload
  # tty1 belongs to PolyPI at boot; the login prompt comes back when PolyPI is quit (stopped.sh).
  systemctl disable getty@tty1.service 2>/dev/null || true
  systemctl enable polypi.service
  echo "polypi.service enabled: PolyPI starts on tty1 at boot"
fi

# ---- a desktop (Raspberry Pi OS with desktop: lightdm + labwc on VT7) keeps DRM master on the screen,
# so KMSDRM on tty1 fails with "No available video device". PolyPI needs the console to itself.
desktop=0
systemctl is-enabled display-manager.service >/dev/null 2>&1 &&
  [ "$(systemctl get-default)" = graphical.target ] && desktop=1
if [ "$DESKTOP" = 1 ]; then
  # PolyPI as a window: no tracker on tty1 (it would fight the desktop for the screen), the desktop at
  # boot again, and PolyPI started at login by the desktop (XDG autostart: labwc, GNOME, KDE, Xfce...).
  remove_service
  restore_target
  [ "$(systemctl get-default)" = graphical.target ] ||
    echo "note: this system boots to $(systemctl get-default), not a desktop (raspi-config > Boot > Desktop)"
  install -d -o "$USER_NAME" -g "$(id -gn "$USER_NAME")" "$HOME_DIR/.config" "$HOME_DIR/.config/autostart"
  sed -e "s|@DIR@|$DIR|g" "$HERE/polypi.desktop" > "$AUTOSTART"
  chown "$USER_NAME:$(id -gn "$USER_NAME")" "$AUTOSTART"
  echo "desktop mode: PolyPI starts at login ($AUTOSTART) and is in the application menu"
  if [ "$START" = 1 ]; then
    if systemctl is-active -q display-manager.service 2>/dev/null; then
      su - "$USER_NAME" -c "'$HERE/desktop_start.sh'" || echo "start PolyPI from the application menu" >&2
    elif systemctl is-enabled -q display-manager.service 2>/dev/null; then
      systemctl start display-manager.service
      echo "desktop started: PolyPI comes up after the login"
    fi
  fi
  exit 0
elif ours "$AUTOSTART" && { [ "$SERVICE" = 1 ] || [ "$CONSOLE" = 1 ]; }; then
  rm -f "$AUTOSTART"
  echo "autostart on the desktop removed (console mode)"
fi
if [ "$CONSOLE" = 1 ]; then
  if [ "$desktop" = 1 ]; then
    install -d "$STATE"
    systemctl get-default > "$SAVED_TARGET"
    systemctl set-default multi-user.target
    echo "boot to the console (multi-user.target): the desktop no longer starts; --uninstall brings it back"
  fi
  if [ "$START" = 1 ] && systemctl is-active display-manager.service >/dev/null 2>&1; then
    systemctl stop display-manager.service
    echo "desktop stopped"
  fi
elif [ "$desktop" = 1 ] && { [ "$SERVICE" = 1 ] || [ "$START" = 1 ]; }; then
  echo "WARNING: this system boots to a desktop ($(systemctl show -p Id --value display-manager.service))." >&2
  echo "  The desktop holds the screen, so PolyPI on tty1 gets \"No available video device\"." >&2
  echo "  Boot to the console: run this script again with --console (or install Raspberry Pi OS Lite)," >&2
  echo "  or run PolyPI as a window of the desktop: --desktop instead of --service." >&2
fi

if [ "$START" = 1 ]; then
  if [ -f "$UNIT" ]; then
    # The service conflicts with tty1's getty: stopped inside the start job, the getty hangs up tty1 and the
    # SIGHUP killed the service's ExecStartPre once (systemd restarted it 2 s later). Stop it first.
    systemctl stop getty@tty1.service 2>/dev/null || true
    systemctl restart polypi.service
    echo "polypi.service started"
  else
    echo "--start: no polypi.service (add --service, or --desktop for a window)" >&2
  fi
fi
