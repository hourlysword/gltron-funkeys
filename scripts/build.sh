#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build GLtron from the patched upstream work tree, for this PC.
#
# usage: scripts/build.sh [target] [extra cmake args...]
#   target:  host-gl (default) - upstream's game on this machine's own OpenGL: the reference every other build's
#                                pictures are compared against. Needs the development files of SDL 1.2, SDL_sound,
#                                libpng, zlib and OpenGL (Debian: libsdl1.2-dev libsdl-sound1.2-dev libpng-dev
#                                zlib1g-dev libgl-dev)
#
# The work tree is $GFK_UPSTREAM (scripts/fetch-upstream.sh); the build goes to $GFK_WORK/build-<target>, or to
# GFK_BUILD_DIR. GFK_JOBS sets the number of parallel compiles (default: 4; WSL is shared with other builds).
#
# Adapted from my other FunKey S projects.
set -euo pipefail
source "$(dirname "$0")/env.sh"

target="${1:-host-gl}"
shift $(( $# < 1 ? $# : 1 ))
build="${GFK_BUILD_DIR:-$GFK_WORK/build-$target}"

[ -f "$GFK_UPSTREAM/src/gltron.c" ] || { echo "no GLtron work tree in $GFK_UPSTREAM: scripts/fetch-upstream.sh" >&2; exit 1; }

args=(-DCMAKE_BUILD_TYPE=Release -DGLTRON_SRC="$GFK_UPSTREAM")
case "$target" in
    host-gl) ;;
    *) echo "unknown target: $target" >&2; exit 1 ;;
esac

cmake -S "$GFK_REPO" -B "$build" -G Ninja "${args[@]}" "$@"
# -k 0: keep going past failures so one pass reports every broken file.
cmake --build "$build" --target gltron -j"${GFK_JOBS:-4}" -- -k 0

echo "built: $build/gltron"
size "$build/gltron"
