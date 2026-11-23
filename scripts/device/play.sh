#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run the OPK on the FunKey's own screen, started as the menu starts it, and bring the results back. Runs on Windows
# (Git Bash: WSL can't reach the console's USB network), after scripts/funkey/make-opk.sh in WSL.
#
# usage: scripts/device/play.sh <label> <seconds, 0 = until the game ends> [NAME=value ...] [SET:<settings line> ...]
#   e.g. scripts/device/play.sh m3-demo 0 GLTRON_TIMEDEMO=1                       the timedemo, to its end
#        scripts/device/play.sh m3-title 20                                       20 s of the title menu, then SIGTERM
#        scripts/device/play.sh m3-near 0 GLTRON_TIMEDEMO=1 SET:settings.softwareRendering=1
#   GFK_OPK: another OPK (default out/gltron_funkey-s.opk); GFK_SCRIPT: a key script (scripts/measure/tour-menus.txt
#   and the like), copied over and given to the game as GLTRON_SCRIPT.
#
# Copies the OPK and play-run.sh into /mnt/FunKey/gltron-dev on the console, stops the menu for the run (play-run.sh
# puts it back), and copies out/<label> into testing/<the label up to its first dash>/<label>, with the screen at the
# end as a PNG. Only gltron-dev is touched: the player's own FunKey/gltron and games are left alone.
#
# Adapted from my other FunKey S projects.
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
usage="usage: play.sh <label> <seconds> [NAME=value ...] [SET:<settings line> ...]"
label="${1:?$usage}"
limit="${2:?$usage}"
shift 2
fk="$repo/scripts/device/fk.sh"
opk="${GFK_OPK:-$repo/out/gltron_funkey-s.opk}"
dir=/mnt/FunKey/gltron-dev
group="${label%%-*}"
res="$repo/testing/$group"

[ -f "$opk" ] || { echo "play.sh: no $opk (scripts/funkey/make-opk.sh in WSL)" >&2; exit 1; }
# Another program on the console (another test, or a game being played) would share the CPU, the memory and the
# screen: stop and say so. Anything but the menu holding more than 4 MB counts, and so does a menu that isn't running
# or is paused.
busy=$("$fk" 'for p in /proc/[0-9]*; do r=$(awk "/^VmRSS/ {print \$2}" $p/status 2> /dev/null); a=$(tr "\0" " " < $p/cmdline 2> /dev/null | cut -c1-120); [ -n "$r" ] && [ "$r" -gt 4096 ] && case "$a" in *gmenu2x*|*retrofe*) ;; *) echo "$r kB: $a" ;; esac; done
menu=$(pidof gmenu2x retrofe); if [ -z "$menu" ]; then echo "the menu is not running"; else for m in $menu; do [ "$(awk "{print \$3}" /proc/$m/stat)" = T ] && echo "the menu is paused (pid $m)"; done; fi; true')
if [ -n "$busy" ]; then
    echo "play.sh: the console is busy:" >&2
    echo "$busy" >&2
    exit 2
fi

"$fk" --push "$opk" "$repo/scripts/device/play-run.sh" "$dir"
extra=()
if [ -n "${GFK_SCRIPT:-}" ]; then
    "$fk" --push "$GFK_SCRIPT" "$dir"
    extra+=("GLTRON_SCRIPT=$dir/$(basename "$GFK_SCRIPT")")
fi
[ "$(basename "$opk")" = gltron_funkey-s.opk ] || "$fk" "mv -f $dir/$(basename "$opk") $dir/gltron_funkey-s.opk"
"$fk" "sh $dir/play-run.sh $label $limit ${extra[*]} $*"
mkdir -p "$res"
rm -rf "${res:?}/$label"
"$fk" --pull "$dir/out/$label" "$res"
# the screen at the end (RGB565, 240x240) as a PNG
"${PYTHON:-python}" - "$res/$label/fb.raw" "$res/$label/fb.png" << 'EOF' || true
import struct, sys, zlib
raw = open(sys.argv[1], "rb").read()
w = h = 240
if len(raw) >= w * h * 2:
    rows = []
    for y in range(h):
        row = bytearray(b"\0")
        for x in range(w):
            v = raw[(y * w + x) * 2] | raw[(y * w + x) * 2 + 1] << 8
            row += bytes(((v >> 11) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31))
        rows.append(bytes(row))
    def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    open(sys.argv[2], "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))
EOF
echo "results: ${res#"$repo"/}/$label"
