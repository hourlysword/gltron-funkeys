#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Download the pinned GLtron release, check it, unpack it into a git work tree ($GFK_UPSTREAM) and apply this
# project's patch series on a "funkey" branch.
#
# usage: scripts/fetch-upstream.sh
#
# The tarball is kept in $GFK_WORK/dl and downloaded only once. The work tree gets one commit holding the release
# exactly as unpacked (tag $GFK_UPSTREAM_TAG, dated as the release so the commit is the same on every machine). Work on
# the funkey branch of that tree, then scripts/export-patches.sh refreshes patches/gltron. Running this again on an
# existing tree re-applies the series from scratch; it refuses to when the tree has uncommitted changes.
#
# Adapted from my other FunKey S projects (there upstream is a git repository; GLtron 0.70 is a tarball).
set -euo pipefail
source "$(dirname "$0")/env.sh"

dl="$GFK_WORK/dl"
tarball="$dl/$GFK_UPSTREAM_TARBALL"
mkdir -p "$dl"
if [ ! -f "$tarball" ]; then
    echo "downloading $GFK_UPSTREAM_URL"
    curl --fail --location --silent --show-error -o "$tarball.part" "$GFK_UPSTREAM_URL"
    mv "$tarball.part" "$tarball"
fi
got="$(sha256sum "$tarball" | cut -d' ' -f1)"
if [ "$got" != "$GFK_UPSTREAM_SHA256" ]; then
    echo "fetch-upstream: $tarball has SHA-256 $got, expected $GFK_UPSTREAM_SHA256" >&2
    exit 1
fi

git_up() { git -C "$GFK_UPSTREAM" "$@"; }

if [ ! -d "$GFK_UPSTREAM/.git" ]; then
    mkdir -p "$GFK_UPSTREAM"
    # One top-level folder in the tarball, dropped here; never the archive's owners or absolute paths.
    tar -xzf "$tarball" -C "$GFK_UPSTREAM" --strip-components=1 --no-same-owner --no-same-permissions
    git -C "$GFK_UPSTREAM" init -q -b upstream
    git_up config user.name "$GFK_GIT_NAME"
    git_up config user.email "$GFK_GIT_EMAIL"
    git_up config commit.gpgsign false
    git_up config core.autocrlf false
    git_up config core.fileMode true
    # The release as it is: no line-ending conversion, nothing left out by an ignore file of the tarball's own.
    echo '* -text' > "$GFK_UPSTREAM/.git/info/attributes"
    git_up add --all --force .
    GIT_AUTHOR_DATE="2003-12-14T00:00:00Z" GIT_COMMITTER_DATE="2003-12-14T00:00:00Z" \
        git_up commit -q -m "GLtron $GFK_UPSTREAM_VERSION ($GFK_UPSTREAM_TARBALL, SHA-256 $GFK_UPSTREAM_SHA256)"
    git_up tag "$GFK_UPSTREAM_TAG"
fi

if [ -n "$(git_up status --porcelain)" ]; then
    echo "fetch-upstream: $GFK_UPSTREAM has uncommitted changes; commit or stash them first" >&2
    exit 1
fi
git_up checkout -q -B funkey "$GFK_UPSTREAM_TAG"
if compgen -G "$GFK_REPO/patches/gltron/*.patch" > /dev/null; then
    git_up am -q --3way --keep-cr "$GFK_REPO"/patches/gltron/*.patch
fi
echo "upstream ready in $GFK_UPSTREAM (branch funkey, $(git_up rev-list --count "$GFK_UPSTREAM_TAG"..funkey) patches applied)"
