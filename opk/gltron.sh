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
# writes its settings and powers off within FunKey-OS's time budget, through Instant Play, which runs this launcher
# again at the next boot (src/funkey/fkos.h).
#
# Started from the menu, by opkrun, the launcher has the menu's environment. Relaunched at boot by Instant Play
# (`instant_play load` sources '/opk/gltron.sh' &), it has FunKey-OS's boot environment instead: HOME may be unset
# or /, the working folder is not the OPK. So the game's folder is FunKey/gltron on the card whatever HOME says,
# unless HOME already has a gltron folder of its own (the device scripts' test home), and the game starts from the
# OPK's folder.
#
# Adapted from my other FunKey S projects.

opk="$(cd "$(dirname "$0")" && pwd)"
given_home="${HOME-(unset)}"
if [ -z "${HOME:-}" ] || [ ! -d "$HOME/gltron" ]; then
    HOME=/mnt/FunKey
fi
export HOME
export PATH="${PATH:-/usr/sbin:/usr/bin:/sbin:/bin}:/usr/local/sbin"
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
    echo "HOME: $HOME (given: $given_home), working folder: $(pwd)"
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

# A power-off signals the PID FunKey-OS recorded last. Whoever started the launcher records the launcher's own PID
# right after starting it (opkrun; Instant Play's relaunch, `pid record $!`): the game's must be recorded after that,
# so the launcher waits for its own first (2 s at most).
waited=0
if command -v pid > /dev/null; then
    while [ "$(pid print 2> /dev/null)" != "$$" ] && [ "$waited" -lt 40 ]; do
        sleep 0.05
        waited=$((waited + 1))
    done
fi
note "game started (the launcher's PID $$ $([ "$(pid print 2> /dev/null)" = "$$" ] && echo "recorded" || echo "NOT recorded") after $((waited * 50)) ms of waiting)"
sync
# The game looks for its data next to the program.
cd "$opk" || exit 1
"$opk/gltron" >> "$log" 2>&1 &
game=$!
# `pid record` also keeps the folder of the program it records, which Instant Play relaunches from: the game's PID is
# recorded once the process runs the game, no longer the shell that starts it (1 s at most).
n=0
while [ "$n" -lt 50 ] && kill -0 "$game" 2> /dev/null; do
    case "$(readlink "/proc/$game/exe" 2> /dev/null)" in
        */gltron) break ;;
    esac
    sleep 0.02
    n=$((n + 1))
done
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
