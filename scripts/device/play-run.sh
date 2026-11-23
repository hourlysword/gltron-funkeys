#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Runs on the FunKey (scripts/device/play.sh pushes and starts it): the OPK started as the menu starts it (opkrun),
# on the screen, with the sound device, and whatever the environment asks of the game (GLTRON_TIMEDEMO, GLTRON_SCRIPT
# and the like). The menu is stopped for the run (the game owns the screen) and put back afterwards, also when the
# run is cut short.
#
# usage: play-run.sh <label> <seconds, 0 = until the game ends> [NAME=value ...] [SET:<settings line> ...]
#   results in out/<label>/ next to this script: launch.log (the launcher's and the game's), mem.txt, fb.raw (the
#   screen at the end), the game's screenshots, result.txt
#
# The game's home for the run is home/ next to this script, emptied first, so the player's own settings in
# FunKey/gltron are never touched. SET: lines go into its settings file (no spaces: SET:settings.softwareRendering=1);
# with none, there is no settings file and the game starts as a fresh install does.
#
# Adapted from my other FunKey S projects.

here="$(cd "$(dirname "$0")" && pwd)"
label="${1:?usage: play-run.sh <label> <seconds> [NAME=value ...] [SET:<settings line> ...]}"
limit="${2:?usage}"
shift 2
out="$here/out/$label"
home="$here/home"
export PATH="/usr/local/sbin:$PATH"
rm -rf "$out" "$home"
mkdir -p "$out" "$home/gltron"
cd "$here" || exit 1

vars=""
sets=""
for arg in "$@"; do
    case "$arg" in
        SET:*) sets="$sets ${arg#SET:}" ;;
        *) vars="$vars $arg" ;;
    esac
done
if [ -n "$sets" ]; then
    {
        echo "settings.version = 0.7"
        for line in $sets; do echo "$line"; done
        echo "save_completed = 1"
    } > "$home/gltron/.gltronrc"
fi

# The menu: its loop (FunKey-OS's `frontend`) paused in memory, then the menu itself ended; at the end the loop goes on
# and starts it again. (Not /mnt/disable_frontend: a file on the card would keep the menu off after a reboot if the
# console froze during the run.)
frontend=$(pgrep -x frontend | head -n 1)
# The speaker's amplifier (a GPIO, FunKey-OS's audio_amp): the game switches it on and nobody here switches it off
# afterwards as the menu would, so it is put back as it was.
amp=$(cat /sys/class/gpio/gpio166/value 2> /dev/null)
restore() {
    [ "$amp" = 1 ] || audio_amp off > /dev/null 2>&1
    [ -n "$frontend" ] && kill -CONT "$frontend" 2> /dev/null
}
trap restore EXIT INT TERM
[ -n "$frontend" ] && kill -STOP "$frontend"
pkill -x gmenu2x; pkill -x retrofe
sleep 1
{ date; uname -a; cat /proc/meminfo; ps; } > "$out/before.txt" 2>&1

# The game's memory every 2 s (one background job only: BusyBox 1.32's wait hangs with two)
( while :; do
      if pid=$(pidof gltron); then
          awk '/^(VmRSS|VmHWM|RssAnon|RssFile|VmSwap):/ {printf "%s %s ", $1, $2}' "/proc/$pid/status"
          awk '/^(MemAvailable|SwapFree):/ {printf "%s %s ", $1, $2}' /proc/meminfo
          echo
      fi
      sleep 2
  done ) > "$out/mem.txt" 2>&1 &
sampler=$!

t0=$(cut -d' ' -f1 /proc/uptime)
# SDL_NOMOUSE: the menu's launches have it from /etc/profile, a command over SSH does not.
# shellcheck disable=SC2086
env HOME="$home" SDL_NOMOUSE=1 $vars opkrun "$here/gltron_funkey-s.opk" > "$out/opkrun.txt" 2>&1 &
run=$!
ended="by itself"
if [ "$limit" -gt 0 ]; then
    n=0
    while [ "$n" -lt "$limit" ] && kill -0 "$run" 2> /dev/null; do
        sleep 1
        n=$((n + 1))
    done
    if kill -0 "$run" 2> /dev/null; then
        head -c $((240 * 240 * 2)) /dev/fb0 > "$out/fb.raw" 2> /dev/null
        ended="with SIGTERM after $limit s"
        pid=$(pidof gltron) && kill -TERM "$pid"
        for i in 1 2 3 4 5 6 7 8 9 10; do
            sleep 1
            pidof gltron > /dev/null || break
        done
        if pid=$(pidof gltron); then
            ended="with SIGKILL: still running 10 s after SIGTERM"
            kill -KILL "$pid"
        fi
    fi
fi
# (not `wait`: see above)
while kill -0 "$run" 2> /dev/null; do sleep 1; done
t1=$(cut -d' ' -f1 /proc/uptime)
kill "$sampler" 2> /dev/null
[ -f "$out/fb.raw" ] || head -c $((240 * 240 * 2)) /dev/fb0 > "$out/fb.raw" 2> /dev/null
cp "$home/gltron/logs/launch.log" "$out/" 2> /dev/null
cp "$home/gltron/.gltronrc" "$out/gltronrc.txt" 2> /dev/null
mv "$home"/gltron/*.png "$out/" 2> /dev/null
restore
trap - EXIT INT TERM
{
    echo "label $label, environment:$vars, settings:$sets"
    echo "ended $ended, $(awk -v a="$t0" -v b="$t1" 'BEGIN { printf "%.1f", b - a }') s"
    grep -E '^(timedemo:|--- .*game ended|\[funkey\])' "$out/launch.log" 2> /dev/null | tail -n 40
    grep -E '^(MemAvailable|SwapFree)' /proc/meminfo
} > "$out/result.txt"
cat "$out/result.txt"
