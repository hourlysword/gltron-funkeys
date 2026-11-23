#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Package the FunKey build as an OPK (a squashfs image the FunKey launcher mounts at /opk and runs from): the game
# program (stripped), its launcher script, the game's data from the work tree (art, data, music, scripts), the icon,
# the desktop entry, the licence notices (licenses/, scripts/funkey/licenses.sh) and a version line.
#
# Everything the game needs is inside: GLtron's data is free and ships with it. The player copies the OPK and, for
# RetroFE, its picture (opk/gltron_funkey-s.png) and plays.
#
# usage: scripts/funkey/make-opk.sh [build directory] [output.opk]
#   build directory: default $GFK_WORK/build-funkey (scripts/build.sh funkey)
#   output:          default $GFK_REPO/out/gltron_funkey-s.opk
#
# Adapted from my other FunKey S projects.
set -euo pipefail
source "$(dirname "$0")/../env.sh"

build="${1:-$GFK_WORK/build-funkey}"
out="${2:-$GFK_REPO/out/gltron_funkey-s.opk}"
elf="$build/gltron"
[ -f "$elf" ] || { echo "no FunKey build in $build: scripts/build.sh funkey" >&2; exit 1; }

"$GFK_REPO/scripts/funkey/check-elf.sh" "$elf"

stage="$(mktemp -d)"
trap 'rm -rf "$stage"' EXIT
chmod 755 "$stage"
"$GFK_FUNKEY_BIN-strip" -o "$stage/gltron" "$elf"
install -m 755 "$GFK_REPO/opk/gltron.sh" "$stage/gltron.sh"
install -m 644 "$GFK_REPO/opk/gltron.funkey-s.desktop" "$stage/"
install -m 644 "$GFK_REPO/opk/gltron.png" "$stage/gltron.png"
# The game's data, as the work tree has it, without upstream's build files. Lua scripts of ours that belong next to
# upstream's (opk/scripts, when there are any) go in with them.
for folder in art data music scripts; do
    mkdir "$stage/$folder"
    (cd "$GFK_UPSTREAM/$folder" && find . -type f ! -name 'Makefile*' ! -name '.*' -print0 | sort -z |
        xargs -0 cp --parents -t "$stage/$folder")
done
if [ -d "$GFK_REPO/opk/scripts" ]; then
    cp -r "$GFK_REPO/opk/scripts/." "$stage/scripts/"
fi
find "$stage" -type d -exec chmod 755 {} +
find "$stage/art" "$stage/data" "$stage/music" "$stage/scripts" -type f -exec chmod 644 {} +
bash "$GFK_REPO/scripts/funkey/licenses.sh" "$stage/licenses"
# (a version line: which upstream release and patches the program was built from)
{
    echo "GLtron $GFK_UPSTREAM_VERSION + $(git -C "$GFK_UPSTREAM" rev-list --count "$GFK_UPSTREAM_TAG"..HEAD) patches ($(git -C "$GFK_UPSTREAM" rev-parse --short HEAD)$(git -C "$GFK_UPSTREAM" diff --quiet HEAD || echo ", changed"))"
    echo "gltron-funkeys $(git -C "$GFK_REPO" rev-parse --short HEAD 2> /dev/null || echo '?')$(git -C "$GFK_REPO" diff --quiet HEAD 2> /dev/null || echo ', changed')"
    date -u '+built %Y-%m-%d %H:%M UTC'
} > "$stage/version.txt"

mkdir -p "$(dirname "$out")"
rm -f "$out"
"$GFK_FUNKEY_SDK/bin/mksquashfs" "$stage" "$out" -all-root -noappend -no-exports -no-xattrs -quiet
echo "$out: $(du -h "$out" | cut -f1)"
ls -l "$stage"
du -sh "$stage"/art "$stage"/data "$stage"/music "$stage"/scripts "$stage"/licenses
cat "$stage/version.txt"
