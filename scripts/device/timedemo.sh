#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run the game's timedemo on the FunKey and bring the results back. Runs on Windows (Git Bash: WSL can't reach the
# console's USB network), after scripts/device/bundle.sh in WSL.
#
# usage: scripts/device/timedemo.sh <label> <MHz, 0 = leave the clock> <run>...
#   each <run> is "name:sound:NAME=value,NAME=value,..." (see timedemo-run.sh)
#   e.g. scripts/device/timedemo.sh m1-1008 1008 logic:none:GLTRON_TIMEDEMO_NODRAW=1
#
# Copies the bundle into /mnt/FunKey/gltron-dev on the console (the data only when it changed), runs timedemo-run.sh
# there, and copies its out/<label> into testing/<the label up to its first dash>/<label> (testing/m1/m1-1008). Only
# gltron-dev is ever touched: the menu keeps running, and the player's own games and saves are left alone.
#
# Adapted from my other FunKey S projects.
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
usage="usage: timedemo.sh <label> <MHz> <run>..."
label="${1:?$usage}"
mhz="${2:?$usage}"
shift 2
[ $# -ge 1 ] || { echo "$usage" >&2; exit 1; }
fk="$repo/scripts/device/fk.sh"
dev="${GFK_DEVICE_BUNDLE:-//wsl.localhost/Debian/root/gltron-funkeys-work/device}"
dir=/mnt/FunKey/gltron-dev

[ -f "$dev/gltron" ] || { echo "timedemo.sh: no bundle in $dev (scripts/device/bundle.sh in WSL)" >&2; exit 1; }
# Another program on the console (another test, or a game being played) would share the CPU and memory: stop and say
# so rather than measure next to it. Anything but the menu holding more than 4 MB counts, and so does a menu that isn't
# running or is paused.
busy=$("$fk" 'for p in /proc/[0-9]*; do r=$(awk "/^VmRSS/ {print \$2}" $p/status 2> /dev/null); a=$(tr "\0" " " < $p/cmdline 2> /dev/null | cut -c1-120); [ -n "$r" ] && [ "$r" -gt 4096 ] && case "$a" in *gmenu2x*|*retrofe*) ;; *) echo "$r kB: $a" ;; esac; done
menu=$(pidof gmenu2x retrofe); if [ -z "$menu" ]; then echo "the menu is not running"; else for m in $menu; do [ "$(awk "{print \$3}" /proc/$m/stat)" = T ] && echo "the menu is paused (pid $m)"; done; fi; true')
if [ -n "$busy" ]; then
    echo "timedemo.sh: the console is busy:" >&2
    echo "$busy" >&2
    exit 2
fi

"$fk" --push "$dev/gltron" "$dev/cpuclock" "$dev/timedemo-run.sh" "$dir"
"$fk" "chmod +x $dir/gltron $dir/cpuclock $dir/timedemo-run.sh"
# The data: unpacked on the console, once per version of the archive (the console's BusyBox stat has no -c: wc counts
# the bytes).
size=$(wc -c < "$dev/data.tar" | tr -d ' ')
if [ "$("$fk" "cat $dir/data.size 2> /dev/null || echo 0")" != "$size" ]; then
    echo "copying the game's data ($size bytes) to the console"
    "$fk" --push "$dev/data.tar" "$dir"
    "$fk" "cd $dir && rm -rf art data music scripts && tar -xf data.tar && rm data.tar && echo $size > data.size"
fi
"$fk" "sh $dir/timedemo-run.sh $label $mhz $*"
group="${label%%-*}"
mkdir -p "$repo/testing/$group"
rm -rf "$repo/testing/$group/$label"
"$fk" --pull "$dir/out/$label" "$repo/testing/$group"
echo "results: testing/$group/$label"
