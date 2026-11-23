#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run GLtron's built-in timedemo (one round of four computer players, fixed time steps, a fixed seed) and report its
# frame count, its time and its state hash; optionally keep screenshots.
#
# usage: scripts/measure/timedemo.sh [-t target] [-s WxH] [-f frames] [-n every] [-o outdir] [-c setting]...
#   -t target   the build to run (default: host-gl; see scripts/build.sh)
#   -s WxH      window size (default: 240x240)
#   -f frames   stop after this many frames (default: the whole round)
#   -n every    keep a screenshot of every n-th frame, as outdir/shot-NNNN.png (NNNN: the frame's number)
#   -o outdir   where the log and the screenshots go (default: $GFK_WORK/run/timedemo-<target>; emptied first)
#   -c setting  one more line for the game's settings file, as the game writes them (Lua), any number of times:
#               -c 'settings.display_type = 1' for two views, -c 'settings.softwareRendering = 1' for nearest
#               texture filtering... (What the art pack's script sets after the settings file is read, such as
#               video.settings.show_floor_texture, can't be set this way.)
#
# The state hash covers every cycle's position, direction and speed at every frame: two builds that play the same
# game print the same hash, whatever they draw with. The time only means something without -n.
#
# Each run gets a home folder of its own inside outdir, so settings saved by one run never reach the next. The PC
# builds run under Xvfb (xvfb-run); the funkey build runs under QEMU's user-mode emulation ($GFK_QEMU_ARM) with the
# SDK's libraries and SDL's dummy video driver. Sound goes to SDL's dummy driver unless SDL_AUDIODRIVER says otherwise.
set -euo pipefail
source "$(dirname "$0")/../env.sh"

target="host-gl"; size="240x240"; frames=""; every=""; out=""; settings=()
while getopts "t:s:f:n:o:c:" opt; do
    case "$opt" in
        t) target="$OPTARG" ;;
        s) size="$OPTARG" ;;
        f) frames="$OPTARG" ;;
        n) every="$OPTARG" ;;
        o) out="$OPTARG" ;;
        c) settings+=("$OPTARG") ;;
        *) sed -n '2,/^set -euo/p' "$0" | sed '$d' >&2; exit 1 ;;
    esac
done
out="${out:-$GFK_WORK/run/timedemo-$target}"
bin="$GFK_WORK/build-$target/gltron"
[ -x "$bin" ] || { echo "timedemo: no $bin: scripts/build.sh $target" >&2; exit 1; }
[[ "$size" =~ ^[0-9]+x[0-9]+$ ]] || { echo "timedemo: -s takes WIDTHxHEIGHT" >&2; exit 1; }

if [ "$target" = funkey ]; then
    prefs="$out/home/gltron"    # the console build keeps its settings in a folder of its own (scripts/build.sh)
    # GFK_QEMU_PLUGIN: a QEMU plugin and its arguments, for counting instructions (scripts/measure/armprof.sh).
    run=("$GFK_QEMU_ARM" -cpu cortex-a7 -L "$GFK_FUNKEY_SYSROOT" ${GFK_QEMU_PLUGIN:+-plugin "$GFK_QEMU_PLUGIN"} "$bin")
    export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-dummy}"
else
    prefs="$out/home"
    run=(xvfb-run -a -s "-screen 0 1280x1024x24" "$bin")
fi

rm -rf "$out"
mkdir -p "$prefs"
# The settings file the game reads at start: just enough to pass its checks and set the window.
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
env HOME="$out/home" SDL_AUDIODRIVER="${SDL_AUDIODRIVER:-dummy}" GLTRON_TIMEDEMO=1 \
    ${frames:+GLTRON_TIMEDEMO_FRAMES="$frames"} ${every:+GLTRON_TIMEDEMO_SHOTS="$every"} \
    timeout "${GFK_TIMEOUT:-300}" "${run[@]}" > "$out/log.txt" 2>&1 || status=$?

if [ -n "$every" ]; then
    # The game numbers its screenshots 1, 2, 3...: the k-th is frame k * every.
    k=1
    while [ -f "$prefs/gltron-0.70-$k.png" ]; do
        mv "$prefs/gltron-0.70-$k.png" "$out/$(printf 'shot-%04d.png' $(( k * every )))"
        k=$(( k + 1 ))
    done
fi

if ! grep '^timedemo:' "$out/log.txt"; then
    echo "timedemo: the run printed no result (exit status $status); see $out/log.txt" >&2
    exit 1
fi
