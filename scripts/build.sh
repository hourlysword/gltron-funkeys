#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build GLtron from the patched upstream work tree, for this PC or for the FunKey S.
#
# usage: scripts/build.sh [target] [extra cmake args...]
#   target:  host-gl (default) - upstream's game on this machine's own OpenGL: the reference every other build's
#                                pictures are compared against. Needs the development files of SDL 1.2, SDL_sound,
#                                libpng, zlib and OpenGL (Debian: libsdl1.2-dev libsdl-sound1.2-dev libpng-dev
#                                zlib1g-dev libgl-dev)
#            host-soft         - the same game on src/softgl, our own OpenGL subset, with no OpenGL library linked;
#                                runs without a display (SDL_VIDEODRIVER=dummy)
#            host-ref          - host-soft with musl 1.2.1's maths functions in place of glibc's (the FunKey
#                                build's; scripts/measure/build-host-libm.sh, which this runs): it plays the same
#                                game as the console, digit for digit
#            funkey            - the FunKey S: host-soft cross-compiled with GCC 14 for arm-linux-musleabihf and the
#                                FunKey SDK's sysroot, correct maths functions linked in (build-libm.sh, which this
#                                runs), SDL 1.2 from the console and everything else static. The game looks for its
#                                data next to the program, so the build folder gets links to the work tree's art,
#                                data, music and scripts: the program runs from there under qemu-arm
#                                (scripts/measure/timedemo.sh -t funkey)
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
    host-gl) args+=(-DGFK_VIDEO=gl) ;;
    host-soft) args+=(-DGFK_VIDEO=soft) ;;
    host-ref)
        bash "$GFK_REPO/scripts/measure/build-host-libm.sh"
        # (-lm: musl's maths take the floating-point environment functions from the C library's own.)
        args+=(-DGFK_VIDEO=soft
            "-DCMAKE_EXE_LINKER_FLAGS=-Wl,--whole-archive $GFK_WORK/host-libm/libmuslm.a -Wl,--no-whole-archive -lm") ;;
    funkey)
        [ -x "$GFK_FUNKEY_GCC/bin/arm-linux-musleabihf-gcc" ] ||
            { echo "no GCC 14 for the FunKey in $GFK_FUNKEY_GCC (arm-linux-musleabihf, built with musl-cross-make: GFK_SHARED or GFK_FUNKEY_GCC)" >&2; exit 1; }
        [ -d "$GFK_FUNKEY_SYSROOT" ] ||
            { echo "no FunKey SDK in $GFK_FUNKEY_SDK (FunKey-sdk-2.3.0: GFK_SHARED or GFK_FUNKEY_SDK)" >&2; exit 1; }
        "$GFK_REPO/scripts/funkey/build-libm.sh"
        # The settings go to their own folder of the console's home (the card's FunKey folder).
        args+=(-DGFK_VIDEO=soft -DCMAKE_TOOLCHAIN_FILE="$GFK_REPO/cmake/funkey.cmake" -DFUNKEY_SDK="$GFK_FUNKEY_SDK"
            -DFUNKEY_GCC="$GFK_FUNKEY_GCC" -DFUNKEY_LIBM="$GFK_FUNKEY_LIBM" -DGLTRON_DATA_DIR= "-DGLTRON_PREF_DIR=~/gltron") ;;
    *) echo "unknown target: $target" >&2; exit 1 ;;
esac

cmake -S "$GFK_REPO" -B "$build" -G Ninja "${args[@]}" "$@"
# The maths archive is only named in the link flags, so the build doesn't know to link again when it changes.
if [ "$target" = funkey ] && [ "$GFK_FUNKEY_LIBM" -nt "$build/gltron" ]; then
    rm -f "$build/gltron"
fi
# -k 0: keep going past failures so one pass reports every broken file.
cmake --build "$build" --target gltron -j"${GFK_JOBS:-4}" -- -k 0

echo "built: $build/gltron"
if [ "$target" = funkey ]; then
    for dir in art data music scripts; do
        ln -sfn "$GFK_UPSTREAM/$dir" "$build/$dir"
    done
    "$GFK_REPO/scripts/funkey/check-elf.sh" "$build/gltron"
else
    size "$build/gltron"
fi
