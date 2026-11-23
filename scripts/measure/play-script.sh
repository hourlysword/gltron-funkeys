#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Start the game with scripted input (the game's GLTRON_SCRIPT: timed key presses, see nebu/base/system.c in the
# patched work tree) and keep the screenshots its script takes with the f12 key.
#
# usage: scripts/measure/play-script.sh [-t target] [-s WxH] [-o outdir] [-c setting]... SCRIPT
#   -t target   the build to run (default: host-gl; see scripts/build.sh)
#   -s WxH      window size (default: 240x240)
#   -o outdir   where the log and the screenshots go (default: $GFK_WORK/run/script-<target>; emptied first)
#   -c setting  one more line for the game's settings file, as the game writes them (Lua), any number of times
#   SCRIPT      lines of "<ms> key|down|up <key>" and "<ms> quit"; it should end with a quit
#
# The screenshots are numbered in the order they were taken: outdir/shot-01.png, shot-02.png... Each run gets a home
# folder of its own, as in timedemo.sh, and runs the same way (Xvfb for the PC builds, qemu-arm for the funkey build,
# SDL's dummy sound driver).
set -euo pipefail
source "$(dirname "$0")/../env.sh"

target="host-gl"; size="240x240"; out=""; settings=()
while getopts "t:s:o:c:" opt; do
    case "$opt" in
        t) target="$OPTARG" ;;
        s) size="$OPTARG" ;;
        o) out="$OPTARG" ;;
        c) settings+=("$OPTARG") ;;
        *) sed -n '2,/^set -euo/p' "$0" | sed '$d' >&2; exit 1 ;;
    esac
done
shift $(( OPTIND - 1 ))
script="${1:?play-script: no script given}"
[ -f "$script" ] || { echo "play-script: no $script" >&2; exit 1; }
script="$(cd "$(dirname "$script")" && pwd)/$(basename "$script")"
out="${out:-$GFK_WORK/run/script-$target}"
bin="$GFK_WORK/build-$target/gltron"
[ -x "$bin" ] || { echo "play-script: no $bin: scripts/build.sh $target" >&2; exit 1; }
[[ "$size" =~ ^[0-9]+x[0-9]+$ ]] || { echo "play-script: -s takes WIDTHxHEIGHT" >&2; exit 1; }

if [ "$target" = funkey ]; then
    prefs="$out/home/gltron"
    run=("$GFK_QEMU_ARM" -cpu cortex-a7 -L "$GFK_FUNKEY_SYSROOT" "$bin")
    export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-dummy}"
else
    prefs="$out/home"
    run=(xvfb-run -a -s "-screen 0 1280x1024x24" "$bin")
fi

rm -rf "$out"
mkdir -p "$prefs"
{
    echo "settings.version = 0.7"
    echo "settings.width = ${size%x*}"
    echo "settings.height = ${size#*x}"
    echo "settings.windowMode = 1"
    for setting in "${settings[@]}"; do
        echo "$setting"
    done
    echo "save_completed = 1"
} > "$prefs/.gltronrc"

status=0
env HOME="$out/home" SDL_AUDIODRIVER="${SDL_AUDIODRIVER:-dummy}" GLTRON_SCRIPT="$script" \
    timeout "${GFK_TIMEOUT:-120}" "${run[@]}" > "$out/log.txt" 2>&1 || status=$?

k=1
while [ -f "$prefs/gltron-0.70-$k.png" ]; do
    mv "$prefs/gltron-0.70-$k.png" "$out/$(printf 'shot-%02d.png' "$k")"
    k=$(( k + 1 ))
done
echo "play-script: exit status $status, $(( k - 1 )) screenshots in $out"
