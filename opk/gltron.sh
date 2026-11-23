#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# GLtron on the FunKey S: the OPK's launcher.
#
# The game and its data (art, models, music, scripts) are inside the OPK. What the game keeps is in FunKey/gltron
# ($HOME/gltron on the console's USB share): its settings (.gltronrc) and logs/. logs/launch.log is this launcher's:
# what it found, the game's own output (a speed line every 5 s, "[funkey]"), how the game ended. The two logs before
# it are kept as launch.log.1 and launch.log.2.
#
# The game runs with its PID recorded, as FunKey-OS's own launchers do, so that powering off signals it: it then
# writes its settings and powers off within FunKey-OS's time budget.
#
# Adapted from my other FunKey S projects.

opk="$(cd "$(dirname "$0")" && pwd)"
export HOME="${HOME:-/mnt/FunKey}"
export PATH="$PATH:/usr/local/sbin"
data="$HOME/gltron"
logs="$data/logs"
log="$logs/launch.log"
mkdir -p "$logs"
[ -f "$log.1" ] && mv -f "$log.1" "$log.2"
[ -f "$log" ] && mv -f "$log" "$log.1"

note() {
    echo "--- $(cut -d' ' -f1 /proc/uptime) s: $*" >> "$log"
}
# A message on the screen for a while ('^' starts a new line)
tell() {
    command -v notif > /dev/null && notif set "$1" "$2"
}

{
    echo "GLtron launcher, uptime $(cut -d' ' -f1 /proc/uptime) s"
    echo "OPK: $opk, started by: $(tr '\0' ' ' < "/proc/$PPID/cmdline" 2> /dev/null)"
    cat "$opk/version.txt" 2> /dev/null
    uname -a
    echo "--- memory"
    grep -E '^(MemTotal|MemFree|MemAvailable|SwapTotal|SwapFree):' /proc/meminfo
    echo "--- storage"
    df -k /mnt | tail -n 1
    ls -la "$data" 2> /dev/null
    echo "--- display"
    for f in name virtual_size bits_per_pixel stride; do
        echo "fb0 $f: $(cat "/sys/class/graphics/fb0/$f" 2> /dev/null)"
    done
    echo "--- input"
    grep -E '^(N: Name|H: Handlers)' /proc/bus/input/devices
    echo "--- clock"
    cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq 2> /dev/null
} >> "$log" 2>&1

if [ ! -x "$opk/gltron" ] || [ ! -d "$opk/data" ]; then
    note "the OPK is incomplete: no program or no data in $opk"
    tell 6 "GLtron's OPK is^incomplete: copy it again"
    sleep 4
    exit 1
fi

note "game started"
sync
# The game looks for its data next to the program.
cd "$opk" || exit 1
"$opk/gltron" >> "$log" 2>&1 &
game=$!
command -v pid > /dev/null && pid record "$game"
wait "$game"
status=$?
command -v pid > /dev/null && pid erase

# Once FunKey-OS is powering off (powerdown now): nothing more, not even the log.
[ -f /run/rebooting ] && exit 0

reason=""
case "$status" in
    0) ;;
    1) reason="ended with an error" ;;
    126) reason="couldn't be run" ;;
    127) reason="couldn't start: a system library is missing" ;;
    132) reason="crashed (illegal instruction)" ;;
    134) reason="crashed (abort)" ;;
    135) reason="crashed (bus error)" ;;
    137) reason="was killed (out of memory?)" ;;
    138 | 143) ;; # SIGUSR1 (power-off), SIGTERM
    139) reason="crashed (segmentation fault)" ;;
    *) [ "$status" -gt 128 ] && reason="was killed (signal $((status - 128)))" || reason="ended with status $status" ;;
esac
note "game ended with status $status${reason:+: $reason}"
[ -n "$reason" ] && tell 6 "GLtron $reason^See FunKey/gltron/logs"
sync
exit "$status"
