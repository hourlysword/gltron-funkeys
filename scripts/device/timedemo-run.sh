#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Runs on the FunKey (scripts/device/timedemo.sh pushes and starts it): the game's timedemo with no screen (SDL's
# dummy video driver; the menu keeps the real one) and SDL's dummy sound driver, which calls the game's mixer at the
# rate a sound card would. The CPU clock is set for the runs and put back after them.
#
# usage: timedemo-run.sh <label> <MHz, 0 = leave the clock> <run>...
#   each <run> is "name:sound:NAME=value,NAME=value,...": a name for the result, the sound the game plays (none,
#   music, effects or all) and more environment for the game (GLTRON_TIMEDEMO_* and SOFTGL_*)
#   results in out/<label>/ next to this script: result.txt, and <name>.log for each run
#
# The menu is left running: the result lines give the CPU time of the game's own threads, which other programs don't
# change. Logs go to /tmp (RAM) while a run lasts, so that writing them doesn't slow it down.

here="$(cd "$(dirname "$0")" && pwd)"
label="${1:?usage: timedemo-run.sh <label> <MHz> <run>...}"
mhz="${2:?usage: timedemo-run.sh <label> <MHz> <run>...}"
shift 2
out="$here/out/$label"
export PATH="/usr/local/sbin:$PATH"

rm -rf "$out"
mkdir -p "$out"
cd "$here" || exit 1
old=$(./cpuclock)
# The speaker's amplifier (a GPIO, FunKey-OS's audio_amp): the game switches it on at start; it is put back as it was.
amp=$(cat /sys/class/gpio/gpio166/value 2> /dev/null)
[ "$mhz" -gt 0 ] && ./cpuclock "$mhz" > /dev/null
{ date; uname -a; echo "clock $(./cpuclock) MHz (was $old)"; cat /proc/meminfo; ps; } > "$out/before.txt" 2>&1
echo "label $label, clock $(./cpuclock) MHz (was $old)" > "$out/result.txt"

for run in "$@"; do
    name="${run%%:*}"
    rest="${run#*:}"
    sound="${rest%%:*}"
    vars="$(echo "${rest#*:}" | tr ',' ' ')"
    music=0
    effects=0
    case "$sound" in
        music) music=1 ;;
        effects) effects=1 ;;
        all) music=1; effects=1 ;;
    esac
    # A home of its own for each run, in RAM: the settings file the game reads, and nothing kept from run to run.
    home="/tmp/gltron-dev-home"
    rm -rf "$home"
    mkdir -p "$home/gltron"
    cat > "$home/gltron/.gltronrc" <<EOF
settings.version = 0.7
settings.width = 240
settings.height = 240
settings.windowMode = 1
settings.playMusic = $music
settings.playEffects = $effects
save_completed = 1
EOF
    log="/tmp/gltron-dev-$name.log"
    # shellcheck disable=SC2086
    env HOME="$home" SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy SDL_NOMOUSE=1 GLTRON_TIMEDEMO=1 $vars \
        ./gltron > "$log" 2>&1
    status=$?
    mv "$log" "$out/$name.log"
    echo "$name (sound $sound; $vars): exit $status; $(grep '^timedemo:' "$out/$name.log" || echo 'no result')" >> "$out/result.txt"
done
./cpuclock "$old" > /dev/null
[ "$amp" = 1 ] || audio_amp off > /dev/null 2>&1
echo "clock back to $(./cpuclock) MHz" >> "$out/result.txt"
rm -rf /tmp/gltron-dev-home
cat "$out/result.txt"
