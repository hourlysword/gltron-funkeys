#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# A kit for testers, out/gltron-kit.zip (scripts/funkey/make-opk.sh first): the OPK with the picture RetroFE shows
# for it in Native games, named like it (opk/gltron_funkey-s.png), the licence notices (licenses/,
# scripts/funkey/licenses.sh), and the notes in docs-private/ when there are any (that folder stays on this
# computer; the kit is built without them).
#
# usage: scripts/funkey/make-kit.sh
#
# Adapted from my other FunKey S projects.
set -euo pipefail
source "$(dirname "$0")/../env.sh"
out="$GFK_REPO/out"
opk="$out/gltron_funkey-s.opk"
[ -f "$opk" ] || { echo "no $opk: scripts/funkey/make-opk.sh" >&2; exit 1; }
stage="$(mktemp -d)"
trap 'rm -rf "$stage"' EXIT
mkdir -p "$stage/Native games"
cp "$opk" "$stage/Native games/"
cp "$GFK_REPO/opk/gltron_funkey-s.png" "$stage/Native games/gltron_funkey-s.png"
for note in "$GFK_REPO"/docs-private/*.txt; do
    if [ -f "$note" ]; then cp "$note" "$stage/"; fi
done
bash "$GFK_REPO/scripts/funkey/licenses.sh" "$stage/licenses"
rm -f "$out/gltron-kit.zip"
(cd "$stage" && zip -q -r "$out/gltron-kit.zip" .)
echo "$out/gltron-kit.zip: $(du -h "$out/gltron-kit.zip" | cut -f1)"
unzip -l "$out/gltron-kit.zip"
