#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the test VM from the GLtron OPK, run it three times and check what a FunKey S would show. Every OPK goes
# through this before it goes on the console. The checks follow what the OPK promises: its launcher (gltron.sh) and
# the game's console layer (src/funkey).
#
#  1. play: (a) start: the opkrun stand-in mounts the OPK at /opk and runs its desktop entry's Exec as opkrun.c does;
#     the launcher starts the game and records its PID; the title menu is on the framebuffer (a 240x240 screen dump
#     that is not blank). (b) buttons, the FunKey's, from the button daemon's stand-in: Down and Up move the menu's
#     highlight down and back up, A opens the highlighted menu (Game: other items over the same background), A
#     starts a round (Start Game: most of the screen changes; the round waits, paused), Start sets it running (the
#     picture keeps changing). The screen dumps are kept as PNGs, also under the names of what they should show.
#     (e) SIGTERM, in the round: the game quits with status 0 and its settings file exists, complete. (f) the log:
#     logs/launch.log exists and has the console layer's "[funkey]" lines (one every 5 s).
#  2. tone: (c) sound. The game's music is replaced by sound.py's test tone (a square wave on the left channel
#     only), which the game plays in its title menu: the amplifier is switched on (`audio_amp on`), and what reaches
#     the speaker through FunKey-OS's asound.conf is silent on the left channel and not on the right, at the level of
#     (L+R)/2 (half the tone's level at the game's music volume), not L+R. The music volume is read from the
#     settings file the game writes when it quits.
#  3. power-off: (d) the power button (`powerdown schedule 0.1`) during a round, at the console's timing (the console
#     layer's own 2 s watchdog) and in about the console's free memory (46 MB, FKVM_CAP): the signal reaches the
#     game, the game takes the power-off over (FunKey-OS's own power-off is cancelled, `powerdown handle` runs),
#     writes its settings, and `powerdown now` is reached within the lid's 3 s with no file left open for writing on
#     the card.
#
# usage: scripts/vm/test.sh [opk] [.gltronrc]
#   opk         default: out/gltron_funkey-s.opk in the repository (scripts/funkey/make-opk.sh)
#   .gltronrc   settings for the game to start with (default: none, as after a fresh install)
#   GFK_VM_DELAY: seconds added to every time in the runs, for a slow or busy PC (default 0: the title menu is up
#                 about 15 s after the launcher starts, and the first button is pressed at 25 s)
# Logs, screen dumps and sound go to $GFK_WORK/vm/runs/gltron-<run>.*, the summary of each run to
# $GFK_WORK/vm/runs/gltron-<run>.txt. Takes about 3 minutes; exits with 1 if a check failed.
#
# Adapted from my other FunKey S projects.
set -uo pipefail
source "$(dirname "$0")/../env.sh"

here="$(cd "$(dirname "$0")" && pwd)"
opk="$(realpath "${1:-$GFK_REPO/out/gltron_funkey-s.opk}")"
settings="${2:+$(realpath "$2")}"
runs="$GFK_WORK/vm/runs"
delay="${GFK_VM_DELAY:-0}"
failures=0
started=$SECONDS

pass() { echo "PASS  $*"; }
fail() { echo "FAIL  $*"; failures=$((failures + 1)); }
# check <description> <command...>
check() {
	local what="$1"
	shift
	if "$@" > /dev/null 2>&1; then pass "$what"; else fail "$what"; fi
}
has() { [[ "$1" == *"$2"* ]]; }
ends_with() { [[ "$1" == *"$2" ]]; }
above() { awk -v a="$1" -v b="$2" 'BEGIN { exit !(a + 0 > b + 0) }'; }
below() { awk -v a="$1" -v b="$2" 'BEGIN { exit !(a + 0 < b + 0) }'; }
# at <seconds>: a time of the runs, moved by GFK_VM_DELAY
at() { awk -v t="$1" -v d="$delay" 'BEGIN { print t + d }'; }
# section <log> <file>: the lines of a file the VM printed at its end (FKVM file <file>), without their prefix
section() {
	{ sed -n "\\|^FKVM file $2\$|,/^FKVM [a-z]/p" "$1" | sed -n 's/^FKLOG //p'; } 2> /dev/null || true
}
# first <file> <text>: the first line of a file that holds the text
first() { grep -a -m1 -F -- "$2" "$1" 2> /dev/null || true; }
# compare <dump folder> <time before> <time after>: fb-dumps.py's comparison: "changed N%, highlight ..., text N"
compare() {
	if [ -f "$1/fb-$2s.png" ] && [ -f "$1/fb-$3s.png" ]; then
		python3 "$here/fb-dumps.py" --compare "$1/fb-$2s.png" "$1/fb-$3s.png" | sed 's/.*: changed/changed/' || true
	else
		echo "no screen dump at $2 s or $3 s"
	fi
}
changed() { echo "$1" | sed -n 's/^changed \([0-9.]*\)%.*/\1/p'; }
text_changed() { echo "$1" | sed -n 's/.*, text \([0-9]*\)$/\1/p'; }
other_menu() { [ "${1:-0}" -ge 100 ] && below "${2:-100}" 40; }
# run <tag> <keys> [VAR=value...]: one VM run, its summary printed and kept in gltron-<tag>.txt, the stand-ins' log
# in gltron-<tag>.standins.txt
run() {
	local tag="$1" keys="$2" t=$SECONDS
	shift 2
	env "$@" bash "$here/run.sh" gltron "$keys" "$tag" > "$runs/gltron-$tag.txt" 2>&1
	cat "$runs/gltron-$tag.txt"
	echo "(run $tag: $((SECONDS - t)) s)"
	section "$runs/gltron-$tag.log" /tmp/funkey-os.log > "$runs/gltron-$tag.standins.txt"
	check "the VM ran to its end" grep -aq "^FKVM end" "$runs/gltron-$tag.log"
}

mkdir -p "$runs"
t=$SECONDS
bash "$here/make-vm.sh" "$opk" gltron ${settings:+"$settings"} || { echo "vm-test: the VM was not built" >&2; exit 1; }
echo "(VM built in $((SECONDS - t)) s)"

echo
echo "=== run 1: start, buttons, SIGTERM, the log"
# Time 0 is the launcher's start.
title=$(at 24) down=$(at 27) up=$(at 30) menu=$(at 33.5) round=$(at 38) play1=$(at 42) play2=$(at 44)
keys="$(at 25):down,$(at 28):up,$(at 31):a,$(at 35):a,$(at 39):start"
run play "$keys" FKVM_SHOTS="$title,$down,$up,$menu,$round,$play1,$play2" FKVM_TERM="$(at 47)" \
	FKVM_TIMEOUT="$(at 100)"
log="$runs/gltron-play.log"
standins="$runs/gltron-play.standins.txt"
fb="$runs/gltron-play-fb"
n=1
for shot in "$title:title" "$down:down" "$up:up" "$menu:menu" "$round:round" "$play1:play-1" "$play2:play-2"; do
	[ ! -f "$fb/fb-${shot%%:*}s.png" ] || cp "$fb/fb-${shot%%:*}s.png" "$fb/$n-${shot#*:}.png"
	n=$((n + 1))
done

echo "--- (a) start"
check "the opkrun stand-in mounted the OPK at /opk" has "$(first "$standins" "opkrun: mounted ")" " at /opk"
exec_line="$(first "$standins" ".funkey-s.desktop: " | sed 's/^[0-9.]* opkrun: //')"
check "it ran the desktop entry's Exec from /opk (${exec_line:-not run})" has "$exec_line" "/opk/"
game="$(grep -a "pid record [0-9]*: [^ ]*/gltron " "$standins" 2> /dev/null | tail -n 1)"
check "the launcher started the game and recorded its PID (${game#* pid record })" test -n "$game"
line="$(first "$runs/gltron-play.txt" "/fb-${title}s.png:")"
check "the title menu is on the framebuffer at $title s: 240x240, not blank (${line##*; })" \
	bash -c "[[ \"\$1\" == *': 240x240, '* && \"\$1\" != *'; blank'* ]]" - "$line"
if has "$line" "; blank"; then
	echo "      (if the game only starts slowly here, the runs can wait longer: GFK_VM_DELAY=10 $0)"
fi

echo "--- (b) buttons"
c="$(compare "$fb" "$title" "$down")"
check "Down moved the menu's highlight down ($c)" has "$c" "highlight down "
c="$(compare "$fb" "$down" "$up")"
check "Up moved it back up ($c)" has "$c" "highlight up "
c="$(compare "$fb" "$up" "$menu")"
check "A opened the highlighted menu: other items over the same background ($c)" \
	other_menu "$(text_changed "$c")" "$(changed "$c")"
c="$(compare "$fb" "$menu" "$round")"
check "A started a round: most of the screen changed ($c)" above "$(changed "$c")" 40
c="$(compare "$fb" "$play1" "$play2")"
check "Start set it running: the picture keeps changing ($c)" above "$(changed "$c")" 5
echo "      (screen dumps: $fb/[1-7]-*.png)"

echo "--- (e) SIGTERM"
term="$(first "$log" "FKVM SIGTERM")"
check "SIGTERM went to the game (${term#FKVM })" has "$term" "/gltron "
status_line="$(first "$standins" "opkrun: status ")"
check "the game quit with status 0 (${status_line#* opkrun: })" ends_with "$status_line" "opkrun: status 0"
if [ -n "$term" ] && [ -n "$status_line" ]; then
	term_at="$(echo "$term" | sed -n 's/^FKVM SIGTERM at \([0-9.]*\) s.*/\1/p')"
	echo "      (it ended $(awk -v a="$term_at" -v b="${status_line%% *}" 'BEGIN { printf "%.2f", b - a }') s after" \
		"the signal)"
fi
section "$log" /mnt/FunKey/gltron/.gltronrc > "$runs/gltron-play.gltronrc"
check "the settings file exists and is complete (save_completed = 1)" \
	grep -aq "^save_completed = 1" "$runs/gltron-play.gltronrc"
if [ -n "$settings" ]; then
	check "the game wrote it (it differs from the one the VM started with)" \
		bash -c "! tr -d '\r' < \"\$1\" | cmp -s - \"\$2\"" - "$settings" "$runs/gltron-play.gltronrc"
fi

echo "--- (f) the log"
section "$log" /mnt/FunKey/gltron/logs/launch.log > "$runs/gltron-play.launch.log"
check "logs/launch.log exists" grep -aq "^FKVM file /mnt/FunKey/gltron/logs/launch.log$" "$log"
lines="$(grep -ac "\[funkey\]" "$runs/gltron-play.launch.log")"
check "it has the console layer's [funkey] lines (${lines:-0} of them)" test "${lines:-0}" -ge 1

echo
echo "=== run 2: sound, with the test tone as the game's music"
run tone "" FKVM_TONE=1 FKVM_SHOTS="$(at 24)" FKVM_TERM="$(at 30)" FKVM_TIMEOUT="$(at 80)"
log="$runs/gltron-tone.log"
standins="$runs/gltron-tone.standins.txt"
summary="$runs/gltron-tone.txt"
echo "--- (c) sound"
check "the test tone played as the game's music" grep -aq "opkrun: test tone in place of the OPK's music" "$standins"
amp="$(first "$standins" " audio_amp on")"
check "the amplifier was switched on (${amp:+audio_amp ${amp#* audio_amp }})" test -n "$amp"
peaks="$(first "$summary" "sound: peaks: ")"
left_peak="$(echo "$peaks" | sed -n 's/.*left \([0-9]*\),.*/\1/p')"
right_peak="$(echo "$peaks" | sed -n 's/.*right \([0-9]*\)$/\1/p')"
check "the left channel is silent (peak ${left_peak:-?})" test "${left_peak:-x}" = 0
check "the right channel, the speaker's, is not (peak ${right_peak:-?})" test "${right_peak:-0}" -gt 0
# The tone as the game mixes it: SDL_MixAudio scales a sample by int(volume * 128) / 128 (sound.py).
volume="$(section "$log" /mnt/FunKey/gltron/.gltronrc | sed -n 's/^settings\.musicVolume = \([0-9.]*\)$/\1/p')"
volume_from="the game's settings"
[ -n "$volume" ] || { volume=0.5; volume_from="upstream's default, the game wrote no settings"; }
amplitude="$(sed -n 's/^TONE_AMPLITUDE = \([0-9]*\)$/\1/p' "$here/sound.py")"
mixed="$(awk -v a="$amplitude" -v v="$volume" 'BEGIN { print int(a * int(v * 128) / 128) }')"
expected=$((mixed / 2))
level="$(first "$summary" "sound: right level: " | sed -n 's/^sound: right level: \([0-9]*\) .*/\1/p')"
check "at the level of (L+R)/2: $expected, not L+R: $mixed (the tone's $amplitude at music volume $volume, from\
 $volume_from; measured: ${level:-none})" \
	awk -v l="${level:-0}" -v e="$expected" 'BEGIN { exit !(l >= 0.9 * e && l <= 1.1 * e) }'

echo
echo "=== run 3: the power button during a round, at the console's timing and in its free memory"
run poweroff "$(at 31):a,$(at 35):a,$(at 39):start" FKVM_SHOTS="$(at 43)" FKVM_POWEROFF="$(at 44)" FKVM_CAP=46M \
	FKVM_TIMEOUT="$(at 80)"
log="$runs/gltron-poweroff.log"
standins="$runs/gltron-poweroff.standins.txt"
echo "--- (d) power button"
signal="$(first "$standins" "powerdown schedule 0.1: kill -USR1 ")"
check "the power button signalled the game (${signal#*: })" has "$signal" "/gltron "
fallback="$(first "$standins" "NOT cancelled")"
check "FunKey-OS's own power-off was cancelled: the game took it over${fallback:+ (${fallback#* })}" \
	bash -c "[ -n \"\$1\" ] && [ -z \"\$2\" ]" - "$signal" "$fallback"
handle="$(first "$standins" "powerdown handle (PID")"
check "powerdown handle ran" test -n "$handle"
section "$log" /mnt/FunKey/gltron/.gltronrc > "$runs/gltron-poweroff.gltronrc"
before="$(first "$standins" "powerdown schedule 0.1: settings: " | sed 's/.*settings: //')"
after="$(first "$standins" "powerdown now: settings: " | sed 's/.*settings: //')"
check "the settings were written, completely, before powerdown now (${before:-?} -> ${after:-?})" \
	bash -c "[ -n \"\$2\" ] && [ \"\$2\" != none ] && [ \"\$2\" != \"\$1\" ] && grep -aq '^save_completed = 1' \"\$3\"" \
	- "$before" "$after" "$runs/gltron-poweroff.gltronrc"
start="$(echo "$signal" | cut -d' ' -f1)"
end="$(first "$standins" "powerdown now (PID" | cut -d' ' -f1)"
if [ -n "$fallback" ]; then
	fail "powerdown now within 3 s of the power button: only FunKey-OS's own power-off reached it"
elif [ -n "$start" ] && [ -n "$end" ] && below "$(awk -v a="$start" -v b="$end" 'BEGIN { print b - a }')" 2.9; then
	pass "powerdown now $(awk -v a="$start" -v b="$end" 'BEGIN { printf "%.2f", b - a }') s after the power button" \
		"(the lid cuts the power at 3 s)"
else
	fail "powerdown now within 3 s of the power button (${start:-?} -> ${end:-?})"
fi
open="$(first "$standins" "powerdown now: open for writing on the card:" | sed 's/.*on the card: *//')"
check "nothing left open for writing on the card (${open:-?})" test "$open" = none
now_line="$(first "$standins" "powerdown now (PID")"
game_pid="$(echo "$signal" | sed -n 's/.*kill -USR1 \([0-9]*\) .*/\1/p')"
[ -z "$now_line" ] || echo "      (${now_line#* }; the game's PID was ${game_pid:-?})"

echo
if [ "$failures" -eq 0 ]; then
	echo "vm-test: all checks passed in $((SECONDS - started)) s (logs, screen dumps and sound in $runs)"
else
	echo "vm-test: $failures check(s) failed in $((SECONDS - started)) s (logs, screen dumps and sound in $runs)"
	exit 1
fi
