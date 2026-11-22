# SPDX-License-Identifier: GPL-2.0-or-later
# Common settings for the gltron-funkeys scripts. Source this file from bash, on Linux (in WSL: as root).
#
# The repository (this checkout, GFK_REPO) holds our own code (src/), our changes to GLtron as a patch series
# (patches/gltron), the build files, scripts and docs; it may sit on Windows (/mnt/c). The GLtron work tree and every
# build live in GFK_WORK, which must be on a Linux filesystem (in WSL: under $HOME, not /mnt/c): building through
# /mnt/c is many times slower, and git there does not keep file modes.
#
# Adapted from my other FunKey S projects.

GFK_REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
GFK_WORK="${GFK_WORK:-$HOME/gltron-funkeys-work}"

# Upstream GLtron: the 0.70 release tarball from SourceForge (2003-12-14), pinned by its SHA-256. It is unpacked into
# a git work tree of its own (GFK_UPSTREAM) with one commit, tagged GFK_UPSTREAM_TAG; our changes are the commits on
# its "funkey" branch, kept here as patches/gltron (scripts/fetch-upstream.sh, scripts/export-patches.sh).
GFK_UPSTREAM_VERSION="0.70"
GFK_UPSTREAM_TARBALL="gltron-0.70-source.tar.gz"
GFK_UPSTREAM_URL="https://downloads.sourceforge.net/project/gltron/gltron-source/0.70/$GFK_UPSTREAM_TARBALL"
GFK_UPSTREAM_SHA256="e0c8ebb41a18a1f8d7302a9c2cb466f5b1dd63e9a9966c769075e6b6bdad8bb0"
GFK_UPSTREAM_TAG="gltron-$GFK_UPSTREAM_VERSION"
GFK_UPSTREAM="$GFK_WORK/gltron"

# The author the work tree's commits, and so the patches, are written under.
GFK_GIT_NAME="HourlySword"
GFK_GIT_EMAIL="hourlysword.dev@gmail.com"

# Tools shared with my other FunKey S projects, used when they are there: GFK_SHARED (default ~/funkey-shared) holds
# funkey/FunKey-sdk-2.3.0, funkey/gcc14 and tools/qemu-10.0.3; otherwise each is looked for under GFK_WORK.
GFK_SHARED="${GFK_SHARED:-$HOME/funkey-shared}"

# FunKey SDK (FunKey-OS 2.3.0: GCC 10.2, musl 1.2.1 and the console's libraries in its sysroot) and GCC 14 for the
# same target.
if [ -z "${GFK_FUNKEY_SDK:-}" ]; then
    if [ -d "$GFK_SHARED/funkey/FunKey-sdk-2.3.0" ]; then
        GFK_FUNKEY_SDK="$GFK_SHARED/funkey/FunKey-sdk-2.3.0"
    else
        GFK_FUNKEY_SDK="$GFK_WORK/funkey/FunKey-sdk-2.3.0"
    fi
fi
if [ -z "${GFK_FUNKEY_GCC:-}" ]; then
    if [ -x "$GFK_SHARED/funkey/gcc14/bin/arm-linux-musleabihf-gcc" ]; then
        GFK_FUNKEY_GCC="$GFK_SHARED/funkey/gcc14"
    else
        GFK_FUNKEY_GCC="$GFK_WORK/funkey/gcc14"
    fi
fi
GFK_FUNKEY_SYSROOT="$GFK_FUNKEY_SDK/arm-funkey-linux-musleabihf/sysroot"
GFK_FUNKEY_BIN="$GFK_FUNKEY_SDK/bin/arm-funkey-linux-musleabihf"
# Correct maths functions, linked into every FunKey program in place of the console's (FunKey-OS builds its C library
# with -Ofast and floor, round and others are wrong there). Built by scripts/funkey/build-libm.sh.
GFK_FUNKEY_LIBM="${GFK_FUNKEY_LIBM:-$GFK_WORK/funkey/libfkm/libfkm.a}"

# QEMU's user-mode emulator, to run FunKey programs on this PC with the SDK's libraries: the one built with plugin
# support in the shared tools when it is there, otherwise the system's.
if [ -z "${GFK_QEMU_ARM:-}" ]; then
    if [ -x "$GFK_SHARED/tools/qemu-10.0.3/build/qemu-arm" ]; then
        GFK_QEMU_ARM="$GFK_SHARED/tools/qemu-10.0.3/build/qemu-arm"
    else
        GFK_QEMU_ARM="qemu-arm"
    fi
fi
