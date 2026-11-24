#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# The licence notices that go with the program wherever it goes (into the OPK and the kit):
#   LICENSE.txt                 the GNU General Public License, version 2: GLtron's, and this port's
#   GLtron-README.txt           upstream's README, with its copyright lines and the soundtrack's
#   LGPL-2.1.txt                the GNU Lesser General Public License, for SDL_sound and libmikmod
#   THIRD-PARTY-LICENSES.txt    every piece of other people's code built into the FunKey S program, with its notice
#
# The notices of Lua, libpng, zlib, stb_truetype and font8x8 are taken from the very headers the program was built
# with, and musl's from the release its maths functions were built from (scripts/funkey/build-libm.sh), so they follow
# the versions.
#
# usage: scripts/funkey/licenses.sh <folder>
#
# Adapted from my other FunKey S projects.
set -euo pipefail
source "$(dirname "$0")/../env.sh"
dir="${1:?usage: licenses.sh <folder>}"
mkdir -p "$dir"
install -m 644 "$GFK_REPO/LICENSE" "$dir/LICENSE.txt"
install -m 644 "$GFK_UPSTREAM/README" "$dir/GLtron-README.txt"
install -m 644 "$GFK_REPO/opk/licenses/LGPL-2.1.txt" "$dir/LGPL-2.1.txt"

include="$GFK_FUNKEY_SYSROOT/usr/include"
pkgconfig="$GFK_FUNKEY_SYSROOT/usr/lib/pkgconfig"
third="$GFK_REPO/src/third_party"
version() { sed -n 's/^Version: *//p' "$pkgconfig/$1.pc"; }
# A comment block of a header between two lines, without its comment marks
block() { sed -n "/$2/,/$3/p" "$1" | sed -e 's/^ *\/\?\*\+\/\? \?//' -e 's/^/  /'; }

# musl's release, as build-libm.sh finds it
tarball=""
for candidate in "$GFK_WORK/funkey/musl-cross-make/sources/musl-1.2.1.tar.gz" \
        "$GFK_SHARED/funkey/musl-cross-make/sources/musl-1.2.1.tar.gz" \
        "$(dirname "$GFK_FUNKEY_LIBM")/musl-1.2.1.tar.gz"; do
    [ -f "$candidate" ] && { tarball="$candidate"; break; }
done
[ -n "$tarball" ] || { echo "licenses.sh: no musl-1.2.1.tar.gz (scripts/funkey/build-libm.sh downloads it)" >&2; exit 1; }

xiph() {
    cat <<EOF
  Copyright (c) $1, Xiph.org Foundation

  Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
  following conditions are met:

  - Redistributions of source code must retain the above copyright notice, this list of conditions and the following
    disclaimer.

  - Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
    following disclaimer in the documentation and/or other materials provided with the distribution.

  - Neither the name of the Xiph.org Foundation nor the names of its contributors may be used to endorse or promote
    products derived from this software without specific prior written permission.

  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS \`\`AS IS'' AND ANY EXPRESS OR IMPLIED
  WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
  PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT,
  INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE
  GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
  LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT
  OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
EOF
}

{
    cat <<EOF
GLtron for the FunKey S: what the program is made of

The program is GLtron $GFK_UPSTREAM_VERSION (Copyright (C) 1999-2003 Andreas Umbach and the GLtron team; see GLtron-README.txt)
with this port's changes and its own code for drawing without a graphics chip and for the console. All of that is
free software under the GNU General Public License, version 2 or (at your option) any later version: LICENSE.txt.
It comes with no warranty. The art, the models, the sounds and the music are GLtron's own and ship with it.

The program also contains the following code by others. Each piece keeps its own terms, all of which allow it to be
part of a program under the GNU General Public License.

----------------------------------------------------------------------------------------------------------------
Lua 4.0, the scripting language GLtron's menus and settings are written in (it ships inside GLtron's source):

EOF
    block "$GFK_UPSTREAM/lua/include/lua.h" '^\* Copyright (C) 1994-2000 TeCGraf' 'contains no third-party code'
    cat <<EOF

----------------------------------------------------------------------------------------------------------------
SDL_sound 1.0 (https://icculus.org/SDL_sound/), which decodes the sound effects and hands the music to MikMod:

  Copyright (C) 2001 Ryan C. Gordon and others. GNU Lesser General Public License, version 2.1 or later:
  LGPL-2.1.txt.

----------------------------------------------------------------------------------------------------------------
libmikmod $(version libmikmod) (http://mikmod.sourceforge.net/), which plays the music, a tracker module:

  Copyright (C) 1998-2016 Miodrag Vallat and others. GNU Library General Public License, version 2 or later; its
  current version is LGPL-2.1.txt.

----------------------------------------------------------------------------------------------------------------
libvorbis $(version vorbis) (https://xiph.org/vorbis/), built into SDL_sound:

EOF
    xiph "2002-2020"
    cat <<EOF

----------------------------------------------------------------------------------------------------------------
libogg $(version ogg) (https://xiph.org/ogg/), built into SDL_sound:

EOF
    xiph "2002"
    cat <<EOF

----------------------------------------------------------------------------------------------------------------
libpng $(version libpng16) (http://www.libpng.org/pub/png/libpng.html), which reads the game's pictures:

EOF
    block "$include/libpng16/png.h" 'COPYRIGHT NOTICE, DISCLAIMER, and LICENSE' 'END OF COPYRIGHT NOTICE, DISCLAIMER, and LICENSE'
    cat <<EOF

----------------------------------------------------------------------------------------------------------------
zlib $(version zlib) (https://zlib.net):

EOF
    sed -n '/Copyright (C) 1995-/,/madler@alumni.caltech.edu/p' "$include/zlib.h"
    cat <<EOF

----------------------------------------------------------------------------------------------------------------
musl 1.2.1 (https://musl.libc.org), its maths functions only (src/math, built into the program: the console's own
copy computes some of them wrong). MIT licence and the notices of the code it comes from. musl's COPYRIGHT file:

EOF
    tar -xzOf "$tarball" musl-1.2.1/COPYRIGHT | sed 's/^/  /'
    cat <<EOF

----------------------------------------------------------------------------------------------------------------
stb_truetype $(sed -n 's|^// stb_truetype.h - \(v[0-9.]*\) .*|\1|p' "$third/stb_truetype.h") (https://github.com/nothings/stb), which draws the FunKey menu's text with the console's own font.
Public domain or, at your choice, the MIT licence; the MIT licence as the file gives it:

EOF
    sed -n '/^ALTERNATIVE A - MIT License$/,/^SOFTWARE\.$/p' "$third/stb_truetype.h" | sed -e '1d' -e 's/^/  /'
    cat <<EOF

----------------------------------------------------------------------------------------------------------------
font8x8 (https://github.com/dhepper/font8x8), the FunKey menu's font where the console's is missing. Public domain,
as the file says:

EOF
    sed -n '/^\/\*\*$/,/^ \*\*\/$/p' "$third/font8x8_basic.h" | sed -e '1d' -e '$d' |
        sed -e 's/^ *\* \{0,1\}//' -e 's/^\/\/ \{0,1\}//' -e 's/^/  /'
    cat <<EOF

----------------------------------------------------------------------------------------------------------------
The GCC runtime libraries (libgcc and libstdc++, https://gcc.gnu.org): Copyright (C) Free Software Foundation, Inc.
GNU General Public License, version 3 or later, with the GCC Runtime Library Exception, version 3.1, which lets
compiled programs carry them under the programs' own terms.

----------------------------------------------------------------------------------------------------------------
Not inside the program: SDL 1.2 (https://www.libsdl.org, GNU Lesser General Public License) and the C library are
the console's own and are used from there, and so is the font of the FunKey menu, Open Sans (Apache License 2.0),
which the program reads from the console's firmware (/usr/games/menu_resources).
EOF
} > "$dir/THIRD-PARTY-LICENSES.txt"
chmod 644 "$dir/THIRD-PARTY-LICENSES.txt"
# (a notice that came out empty means a header or a release has changed shape: better no OPK than one without it)
for notice in 'Permission is hereby granted, without written agreement' 'PNG Reference Library License' \
        'Jean-loup Gailly' 'musl as a whole is licensed' 'Copyright (c) 2017 Sean Barrett' \
        'THE SOFTWARE IS PROVIDED "AS IS"' 'Author: Daniel Hepper' 'International Business Machines'; do
    grep -q "$notice" "$dir/THIRD-PARTY-LICENSES.txt" ||
        { echo "licenses.sh: the notice with \"$notice\" is missing from THIRD-PARTY-LICENSES.txt" >&2; exit 1; }
done
