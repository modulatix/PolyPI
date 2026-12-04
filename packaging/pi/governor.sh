#!/bin/sh
# ExecStartPre of polypi.service (as root): CPU frequency governor for the tracker.
# POLYPI_GOVERNOR in /etc/default/polypi: performance (default: no frequency ramps under the audio
# thread's bursts), ondemand/schedutil/powersave, or keep (leave the system's choice).
g="${POLYPI_GOVERNOR:-performance}"
[ "$g" = keep ] && exit 0
for f in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do
  [ -w "$f" ] && echo "$g" > "$f" 2>/dev/null
done
exit 0
