#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# List the OpenGL functions the game links against, from the object files of a build: one line per function with the
# source files that call it. This is the list src/softgl has to provide, no more and no less.
#
# usage: scripts/measure/gl-calls.sh [target]      (default: host-gl; see scripts/build.sh)
set -euo pipefail
source "$(dirname "$0")/../env.sh"

build="$GFK_WORK/build-${1:-host-gl}"
[ -d "$build/CMakeFiles/gltron.dir" ] || { echo "gl-calls: no build in $build" >&2; exit 1; }

find "$build/CMakeFiles/gltron.dir" -name '*.o' | sort | while read -r obj; do
    src="${obj#*"$GFK_UPSTREAM"/}"
    src="${src%.o}"
    nm --undefined-only "$obj" | awk -v src="$src" '$2 ~ /^gl[A-Z]/ || $2 ~ /^SDL_GL_/ { print $2, src }'
done | sort | awk '
    $1 != last { if (last != "") print line; last = $1; line = $1 ":" }
    { line = line " " $2 }
    END { if (last != "") print line }'
