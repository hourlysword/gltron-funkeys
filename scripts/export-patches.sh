#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Write the commits on the "funkey" branch of the GLtron work tree as the patch series patches/gltron.
#
# usage: scripts/export-patches.sh
#
# Every patch must be written under the project's author; the export refuses a series with any other.
#
# Adapted from my other FunKey S projects.
set -euo pipefail
source "$(dirname "$0")/env.sh"

series="$GFK_REPO/patches/gltron"
range="$GFK_UPSTREAM_TAG..funkey"
others="$(git -C "$GFK_UPSTREAM" log --format='%an <%ae>%n%cn <%ce>' "$range" | sort -u | grep -vxF "$GFK_GIT_NAME <$GFK_GIT_EMAIL>" || true)"
if [ -n "$others" ]; then
    echo "export-patches: commits in $range are not all by $GFK_GIT_NAME <$GFK_GIT_EMAIL>:" >&2
    echo "$others" >&2
    exit 1
fi
rm -rf "$series"
mkdir -p "$series"
git -C "$GFK_UPSTREAM" format-patch -q --no-numbered --no-signature --zero-commit -o "$series" "$range"
echo "$series: $(ls "$series" | wc -l) patches"
