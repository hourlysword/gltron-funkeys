#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Prepare what scripts/device/timedemo.sh copies to the console, in $GFK_WORK/device: the FunKey build stripped (the
# unstripped one stays in build-funkey for symbols), cpuclock, timedemo-run.sh, and the game's data as one archive
# (the card is FAT: many small files copy slowly, and the game wants its data next to the program). Runs in WSL, after
# scripts/build.sh funkey.
#
# usage: scripts/device/bundle.sh
set -euo pipefail
source "$(dirname "$0")/../env.sh"

build="$GFK_WORK/build-funkey"
[ -x "$build/gltron" ] || { echo "bundle: no $build/gltron: scripts/build.sh funkey" >&2; exit 1; }
dev="$GFK_WORK/device"
rm -rf "$dev"
mkdir -p "$dev"
"$GFK_FUNKEY_BIN-strip" -o "$dev/gltron" "$build/gltron"
"$GFK_FUNKEY_BIN-gcc" -O2 -Wall -o "$dev/cpuclock" "$GFK_REPO/scripts/funkey/cpuclock.c"
cp "$GFK_REPO/scripts/device/timedemo-run.sh" "$dev/"
# The data as the game reads it: no build files, none of upstream's unused sound formats.
tar -C "$GFK_UPSTREAM" -cf "$dev/data.tar" --exclude='Makefile*' --exclude='*.ogg' art data music scripts
ls -la "$dev"
