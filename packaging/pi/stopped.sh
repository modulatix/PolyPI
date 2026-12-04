#!/bin/sh
# ExecStopPost of polypi.service (as root). PolyPI ended on its own terms (quit key, the firmware's
# power-off, systemctl stop): give tty1 its login prompt back. Not when the tracker is coming straight
# back: a crash or the firmware's reset (exit 3) is restarted by systemd, and "systemctl restart" has a
# restart job queued for polypi.service - getty@tty1 conflicts with the service, so starting it here
# would cancel that job and leave both the tracker and the restart dead. Not while the system shuts down.
[ "$SERVICE_RESULT" = success ] || exit 0
systemctl is-system-running 2>/dev/null | grep -q stopping && exit 0
systemctl list-jobs --no-legend 2>/dev/null | grep -qE '[[:space:]]polypi\.service[[:space:]]+(restart|start|try-restart|reload-or-start)[[:space:]]' && exit 0
systemctl --no-block start getty@tty1.service
exit 0
