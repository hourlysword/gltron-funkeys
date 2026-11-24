#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Make the launcher icons (opk/gltron.png, opk/gltron_funkey-s.png) from the game itself: one frame of GLtron's own
# demo, drawn by this port's renderer on this PC, then cut and reduced by opk/make-icons.py.
#
# usage: opk/make-icons.sh [--preview DIR]
#   --preview DIR  also write DIR/sheet.png: both icons enlarged and at 1:1 on backgrounds (make-icons.py)
#
# The frame is drawn three times, far larger than the icons: as the game shows it, and twice with no sky, floor or
# walls, cleared to black and to white, from which make-icons.py works out what is transparent. For that the game
# is built once more (host-soft, in $GFK_WORK/build-icon) to read its data from $GFK_WORK/icon/data, which is
# pointed in turn at the work tree and at two copies of the game's data whose art pack script has the sky, the
# floor's texture and the walls switched off. The demo plays the same game on every run, so the three pictures
# differ in nothing else. The pictures stay in $GFK_WORK/icon.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
source "$here/../scripts/env.sh"

frame=81       # the demo's frame: the first cycle seen from its front, the camera circling it
size=1440      # the frame's width and height in pixels

icon="$GFK_WORK/icon"
mkdir -p "$icon"

# the two copies of the game's data for the cut-out
for variant in on-black on-white; do
    rm -rf "${icon:?}/$variant"
    mkdir -p "$icon/$variant"
    for dir in art data music scripts; do
        cp -a "$GFK_UPSTREAM/$dir" "$icon/$variant/$dir"
    done
    sed -i -e 's/^video.settings.show_floor_texture = 1/video.settings.show_floor_texture = 0/' \
        -e 's/^video.settings.show_wall = 1/video.settings.show_wall = 0/' \
        -e 's/^video.settings.show_skybox = 1/video.settings.show_skybox = 0/' "$icon/$variant/scripts/artpack.lua"
    grep -q '^video.settings.show_skybox = 0' "$icon/$variant/scripts/artpack.lua" ||
        { echo "make-icons: the art pack script has changed: nothing was switched off" >&2; exit 1; }
done
sed -i -e 's/^clear_color = { 0, 0, 0, 0 }/clear_color = { 1, 1, 1, 0 }/' "$icon/on-white/scripts/artpack.lua"
grep -q '^clear_color = { 1, 1, 1, 0 }' "$icon/on-white/scripts/artpack.lua" ||
    { echo "make-icons: the art pack script has changed: no clear colour to set" >&2; exit 1; }
ln -sfn "$GFK_UPSTREAM" "$icon/full"

GFK_BUILD_DIR="$GFK_WORK/build-icon" bash "$here/../scripts/build.sh" host-soft "-DGLTRON_DATA_DIR=$icon/data" \
    > "$icon/build.log" 2>&1 < /dev/null || { tail -n 30 "$icon/build.log" >&2; exit 1; }

for variant in full on-black on-white; do
    ln -sfn "$icon/$variant" "$icon/data"
    home="$icon/home-$variant"
    rm -rf "$home"
    mkdir -p "$home"
    {
        echo "settings.version = 0.7"
        echo "settings.width = $size"
        echo "settings.height = $size"
        echo "settings.windowMode = 1"
        # nothing over the scene: no map, score, messages or frame counter, and no recognizer overhead
        echo "settings.map_ratio_w = 0"
        echo "settings.map_ratio_h = 0"
        echo "settings.show_scores = 0"
        echo "settings.show_ai_status = 0"
        echo "settings.show_fps = 0"
        echo "settings.show_console = 0"
        echo "settings.show_recognizer = 0"
        # without its texture the floor is a grid of lines: so far apart that none crosses the picture
        [ "$variant" = full ] || echo "settings.line_spacing = 100000"
        echo "save_completed = 1"
    } > "$home/.gltronrc"
    env HOME="$home" SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy GLTRON_TIMEDEMO=1 \
        GLTRON_TIMEDEMO_FRAMES="$(( frame + 1 ))" GLTRON_TIMEDEMO_SHOTS="$frame" \
        timeout 600 "$GFK_WORK/build-icon/gltron" > "$icon/log-$variant.txt" 2>&1 < /dev/null || true
    [ -f "$home/gltron-0.70-1.png" ] ||
        { echo "make-icons: no picture from the $variant run; see $icon/log-$variant.txt" >&2; exit 1; }
    mv "$home/gltron-0.70-1.png" "$icon/$variant.png"
done

python3 "$here/make-icons.py" "$icon/full.png" "$icon/on-black.png" "$icon/on-white.png" "$here" "$@"
echo "made: $here/gltron.png, $here/gltron_funkey-s.png (from frame $frame at ${size}x$size; pictures in $icon)"
