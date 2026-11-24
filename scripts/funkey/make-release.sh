#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# The release zip for players: only what goes on the FunKey's USB share, Native games/gltron_funkey-s.opk and the
# picture RetroFE shows for it (opk/gltron_funkey-s.png). Unzipped at the root of the share, both land in Native
# games. The game's data and the licence notices travel inside the OPK (make-opk.sh): the player needs nothing else.
#
# usage: scripts/funkey/make-release.sh <version> [opk]   (after scripts/funkey/make-opk.sh)
#   writes out/gltron-funkeys-<version>.zip, e.g. make-release.sh v1.0.0
#   opk: default out/gltron_funkey-s.opk
#
# The OPK must be a clean build of what is committed: one whose version line says "changed" (the work tree or the
# repository had changes that no commit holds) is refused.
#
# Adapted from my other FunKey S projects.
set -euo pipefail
source "$(dirname "$0")/../env.sh"
version="${1:?usage: make-release.sh <version, e.g. v1.0.0> [opk]}"
[[ "$version" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "the version is written v<major>.<minor>.<patch>: $version" >&2; exit 1; }
out="$GFK_REPO/out"
opk="${2:-$out/gltron_funkey-s.opk}"
[ -f "$opk" ] || { echo "no $opk: scripts/funkey/make-opk.sh" >&2; exit 1; }
unsquashfs="$GFK_FUNKEY_SDK/bin/unsquashfs"
[ -x "$unsquashfs" ] || unsquashfs="unsquashfs"

stage="$(mktemp -d)"
trap 'rm -rf "$stage"' EXIT
"$unsquashfs" -q -d "$stage/opk" "$opk" licenses version.txt > /dev/null
[ -f "$stage/opk/licenses/LICENSE.txt" ] || { echo "$opk carries no licenses/: make-opk.sh again" >&2; exit 1; }
[ -f "$stage/opk/version.txt" ] || { echo "$opk carries no version line: make-opk.sh again" >&2; exit 1; }
if grep -q "changed" "$stage/opk/version.txt"; then
    echo "$opk was built from changes that are not committed:" >&2
    cat "$stage/opk/version.txt" >&2
    exit 1
fi
rm -rf "$stage/opk"

mkdir -p "$stage/Native games"
cp "$opk" "$stage/Native games/gltron_funkey-s.opk"
cp "$GFK_REPO/opk/gltron_funkey-s.png" "$stage/Native games/gltron_funkey-s.png"
zip="$out/gltron-funkeys-$version.zip"
rm -f "$zip"
(cd "$stage" && zip -q -r "$zip" .)
echo "$zip: $(du -h "$zip" | cut -f1)"
unzip -l "$zip"
"$unsquashfs" -q -d "$stage/check" "$opk" version.txt > /dev/null && cat "$stage/check/version.txt"
