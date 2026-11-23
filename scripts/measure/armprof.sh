#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Count the ARM instructions the FunKey build executes in the timedemo, per frame and per function: the timedemo
# under QEMU's user-mode emulation with the armprof plugin, then armprof.py on what it wrote. Both come from the
# measuring tools of my other FunKey S projects and are looked for in $GFK_SHARED/tools, with the QEMU built with
# plugin support that they need.
#
# usage: scripts/measure/armprof.sh [-o outdir] [-n top] [timedemo.sh options...]
#   -o outdir   where the profile and the run's log go (default: $GFK_WORK/run/armprof)
#   -n top      how many functions to list (default: 30)
#   the rest goes to timedemo.sh as it is (-s, -f, -c); GLTRON_TIMEDEMO_* in the environment work as there
#
# Instruction counts compare one version of the code with another; they are not times. On this CPU a third of the
# instructions saved has often been a tenth of the time saved, and the other way round.
set -euo pipefail
source "$(dirname "$0")/../env.sh"

out="$GFK_WORK/run/armprof"; top=30
while [ $# -gt 0 ]; do
    case "$1" in
        -o) out="$2"; shift 2 ;;
        -n) top="$2"; shift 2 ;;
        *) break ;;
    esac
done
plugin="$GFK_SHARED/tools/libarmprof.so"
report="$GFK_SHARED/tools/armprof.py"
[ -f "$plugin" ] && [ -f "$report" ] || { echo "armprof: no $plugin or $report" >&2; exit 1; }

mkdir -p "$(dirname "$out")"
result="$(GFK_QEMU_PLUGIN="$plugin,out=$out.prof" GFK_TIMEOUT="${GFK_TIMEOUT:-900}" \
    "$GFK_REPO/scripts/measure/timedemo.sh" -t funkey -o "$out" "$@")"
echo "$result"
frames="$(echo "$result" | sed -n 's/^timedemo: \([0-9]*\) frames.*/\1/p')"
python3 "$report" "$out.prof" "$GFK_WORK/build-funkey/gltron" --top "$top" --frames "${frames:-0}"
