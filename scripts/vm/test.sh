#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the test VM from the GLtron OPK, run it six times and check what a FunKey S would show. Every OPK goes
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
#     writes its settings, hands over to Instant Play (`instant_play save /opk/gltron.sh`, which records the
#     launcher's relaunch for the next boot), and `powerdown now` is reached within the lid's 3 s with no file left
#     open for writing on the card.
#  4. menu: (g) the FunKey menu in a round. Menu pauses the round and opens the menu over its pause screen: its box
#     on the screen, the picture still while nothing is pressed. Right on VOLUME runs `volume set 60`, Down then Left
#     on BRIGHTNESS `brightness set 40` (FunKey-OS's commands, whose stand-ins start at 50), and the menu shows it; the
#     amplifier is off while the menu is open and on again when it closes, and the game's sound is silent meanwhile
#     (a silence in the recording as long as the menu was open). Menu closes it: the round waits on its pause screen,
#     its clock where it stopped, not moving. A switches SHOW FPS on: the setting, the menu, and the pause screen
#     (the frames-a-second counter). EXIT GAME asks "Are you sure ?", B takes the question back, B again closes the
#     menu; Start resumes the round. Then Menu in the round, EXIT GAME, A twice: the game quits with status 0, its
#     settings written with show_fps = 1.
#  5. menu power-off: (h) the power button with the FunKey menu open in a round: the game takes the power-off over,
#     writes its settings and hands over to Instant Play, which records '/opk/gltron.sh' & for the next boot, then
#     runs `powerdown now`. Then the next boot: the VM boots a second time on the same card (FKVM_REBOOT) and runs
#     `instant_play load` as FunKey-OS's boot does: it mounts the OPK again and sources the relaunch, from / with
#     HOME=/; the launcher keeps the game's folder in FunKey/gltron, the game's PID is the one recorded last, the game
#     comes back at its title, and SIGTERM ends it with status 0.
#  6. loading: (i) the power button while the game is still loading (made long with FKVM_LOADING): the game powers
#     off at once from its signal thread, without waiting for its watchdog, through Instant Play, with nothing
#     written and nothing open for writing on the card.
# The runs count their times from a point in the game's start (run.sh's FKVM_SYNC): run 6 from its PID being
# recorded, the others from its main loop turning, when the title menu is up. So their timelines hold however long
# the VM takes to boot and the game to load, which on a busy PC can be several times the 15 s of a quiet one.
#
# usage: scripts/vm/test.sh [opk] [.gltronrc]
#   opk         default: out/gltron_funkey-s.opk in the repository (scripts/funkey/make-opk.sh)
#   .gltronrc   settings for the game to start with (default: none, as after a fresh install)
#   GFK_VM_DELAY: seconds added to every time in the runs and to their time limits, for a slow or busy PC (default
#                 0: the first button is pressed 3 s after the title menu is up)
#   FKVM_MENU_FONTS: a folder with FunKey-OS's menu font, OpenSans-Bold.ttf, to put in the VM as the console has it
#                 (make-vm.sh); without it the FunKey menu draws with the font built into the program
# Logs, screen dumps and sound go to $GFK_WORK/vm/runs/gltron-<run>.*, the summary of each run to
# $GFK_WORK/vm/runs/gltron-<run>.txt. Takes about 8 minutes on a quiet PC, much longer on a busy one; exits with 1 if
# a check failed.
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
checks=0
started=$SECONDS

pass() { echo "PASS  $*"; checks=$((checks + 1)); }
fail() { echo "FAIL  $*"; checks=$((checks + 1)); failures=$((failures + 1)); }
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
# later <time>[:...][,...]: a list of times (or of key presses <time>:<button>[:<hold>]), each moved by GFK_VM_DELAY
later() { echo "$1" | tr ',' '\n' | awk -F: -v d="$delay" 'BEGIN { OFS = ":" } { $1 = $1 + d; print }' | paste -sd,; }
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
# box <png>: how much of the FunKey menu's box is on the picture, in percent
box() { python3 "$here/fb-dumps.py" --menu "$1" 2> /dev/null | sed -n 's/.*: menu box \([0-9]*\)%.*/\1/p'; }
# number <text> <sed expression>: the number the expression takes out of the text
number() { echo "$1" | sed -n "$2"; }
same_numbers() { [[ "$1" =~ ^[0-9.]+$ ]] && [ "$1" = "$2" ]; }
# keep <dump folder> <time or name:new name>...: the screen dumps also under the names of what they should show,
# numbered
keep() {
	local dir="$1" n=1 s f
	shift
	for s in "$@"; do
		for f in "$dir/fb-${s%%:*}s.png" "$dir/fb-${s%%:*}.png"; do
			[ ! -f "$f" ] || cp "$f" "$dir/$(printf %02d $n)-${s#*:}.png"
		done
		n=$((n + 1))
	done
}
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
# The relaunch Instant Play should record: the OPK's launcher, then FunKey-OS's own lines (`|` for the line ends)
relaunch="'/opk/gltron.sh' &|pid record \$!|wait \$!|pid erase|"

mkdir -p "$runs"
t=$SECONDS
bash "$here/make-vm.sh" "$opk" gltron ${settings:+"$settings"} || { echo "vm-test: the VM was not built" >&2; exit 1; }
echo "(VM built in $((SECONDS - t)) s)"

echo
echo "=== run 1: start, buttons, SIGTERM, the log (times from the game's main loop turning)"
title=$(at 2) down=$(at 5) up=$(at 8) menu=$(at 11.5) round=$(at 16) play1=$(at 20) play2=$(at 22)
keys="$(later 3:down,6:up,9:a,13:a,17:start)"
run play "$keys" FKVM_SYNC=main FKVM_SHOTS="$title,$down,$up,$menu,$round,$play1,$play2" FKVM_TERM="$(at 25)" \
	FKVM_TIMEOUT="$(at 600)"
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
check "the title menu is on the framebuffer $title s after the main loop turned: 240x240, not blank (${line##*; })" \
	bash -c "[[ \"\$1\" == *': 240x240, '* && \"\$1\" != *'; blank'* ]]" - "$line"
if has "$line" "; blank"; then
	echo "      (if the game only draws slowly here, the runs can wait longer: GFK_VM_DELAY=10 $0)"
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
echo "--- (f) the game's priority"
nice_line="$(first "$runs/gltron-play.launch.log" "the game's threads ")"
check "the game set its nice value on start (${nice_line#\[funkey\] })" has "$nice_line" "the game's threads at nice -10"
nices="$(echo "$term" | sed -n 's/.*its threads at nice \(.*\)$/\1/p')"
check "every one of its threads ran at nice -10 when SIGTERM came (${nices:-?})" \
	bash -c '[ -n "$1" ] && for n in $1; do [ "$n" = -10 ] || exit 1; done' - "$nices"

echo
echo "=== run 2: sound, with the test tone as the game's music (times from the main loop)"
run tone "" FKVM_TONE=1 FKVM_SYNC=main FKVM_SHOTS="$(at 2)" FKVM_TERM="$(at 8)" FKVM_TIMEOUT="$(at 600)"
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

# power_off_checks <run's stand-ins log> <run's log> <seconds>: the power button's signal and its takeover, the
# settings before and at `powerdown now`, Instant Play's relaunch, `powerdown now` within <seconds> of the button and
# nothing open for writing then. Sets signal, before and after.
power_off_checks() {
	local standins="$1" log="$2" limit="$3" fallback handle save start end open now_line game_pid
	signal="$(first "$standins" "powerdown schedule 0.1: kill -USR1 ")"
	check "the power button signalled the game (${signal#*: })" has "$signal" "/gltron "
	fallback="$(first "$standins" "NOT cancelled")"
	check "FunKey-OS's own power-off was cancelled: the game took it over${fallback:+ (${fallback#* })}" \
		bash -c "[ -n \"\$1\" ] && [ -z \"\$2\" ]" - "$signal" "$fallback"
	handle="$(first "$standins" "powerdown handle (PID")"
	check "powerdown handle ran" test -n "$handle"
	before="$(first "$standins" "powerdown schedule 0.1: settings: " | sed 's/.*settings: //')"
	after="$(first "$standins" "powerdown now: settings: " | sed 's/.*settings: //')"
	save="$(first "$standins" "instant_play save ")"
	check "the game handed over to Instant Play: 'instant_play save /opk/gltron.sh' (${save:+${save#* instant_play }})" \
		has "$save" "instant_play save /opk/gltron.sh (PID"
	check "which recorded the launcher's relaunch for the next boot (${save##*: /mnt/instant_play: })" \
		ends_with "$save" ": /mnt/instant_play: $relaunch"
	start="$(echo "$signal" | cut -d' ' -f1)"
	end="$(first "$standins" "powerdown now (PID" | cut -d' ' -f1)"
	if [ -n "$fallback" ]; then
		fail "powerdown now within $limit s of the power button: only FunKey-OS's own power-off reached it"
	elif [ -n "$start" ] && [ -n "$end" ] && below "$(awk -v a="$start" -v b="$end" 'BEGIN { print b - a }')" "$limit"
	then
		pass "powerdown now $(awk -v a="$start" -v b="$end" 'BEGIN { printf "%.2f", b - a }') s after the power" \
			"button, from Instant Play (within $limit s)"
	else
		fail "powerdown now within $limit s of the power button (${start:-?} -> ${end:-?})"
	fi
	open="$(first "$standins" "powerdown now: open for writing on the card:" | sed 's/.*on the card: *//')"
	check "nothing left open for writing on the card (${open:-?})" test "$open" = none
	now_line="$(first "$standins" "powerdown now (PID")"
	game_pid="$(echo "$signal" | sed -n 's/.*kill -USR1 \([0-9]*\) .*/\1/p')"
	[ -z "$now_line" ] || echo "      (${now_line#* }; the game's PID was ${game_pid:-?})"
}

echo
echo "=== run 3: the power button during a round, at the console's timing and in its free memory (from the main loop)"
run poweroff "$(later 9:a,13:a,17:start)" FKVM_SYNC=main FKVM_SHOTS="$(at 21)" FKVM_POWEROFF="$(at 22)" \
	FKVM_CAP=46M FKVM_TIMEOUT="$(at 600)"
log="$runs/gltron-poweroff.log"
standins="$runs/gltron-poweroff.standins.txt"
echo "--- (d) power button"
power_off_checks "$standins" "$log" 2.9
section "$log" /mnt/FunKey/gltron/.gltronrc > "$runs/gltron-poweroff.gltronrc"
check "the settings were written, completely, before powerdown now (${before:-?} -> ${after:-?})" \
	bash -c "[ -n \"\$2\" ] && [ \"\$2\" != none ] && [ \"\$2\" != \"\$1\" ] && grep -aq '^save_completed = 1' \"\$3\"" \
	- "$before" "$after" "$runs/gltron-poweroff.gltronrc"

echo
echo "=== run 4: the FunKey menu in a round (times from the game's main loop turning)"
keys="3:a,6:a,10:start,14:menu,19:right,22:down,25:left,28:menu,35:menu,36.5:down,39.5:a,42:down,45:a,48:b,51:b"
keys+=",55:start,60:menu,64:a,65.5:a"
names=(13:round 17:menu-volume 18:menu-volume-still 21:menu-volume-60 24:menu-brightness 27:menu-brightness-40
	31:pause-1 32:pause-2 33.5:pause-3 38.5:menu-show-fps-off 41:menu-show-fps-on 44:menu-exit-game
	47:menu-exit-game-question 50:menu-exit-game-taken-back 54:pause-show-fps 58:resumed-1 59:resumed-2
	63:menu-over-the-round)
# (the screen dumps' times, then the same moved by GFK_VM_DELAY: what they are named after in the run's folder)
for i in "${!names[@]}"; do names[$i]="$(at "${names[$i]%%:*}"):${names[$i]#*:}"; done
shots="$(printf '%s\n' "${names[@]}" | cut -d: -f1 | paste -sd,)"
shot() { at "$1"; }
run menu "$(later "$keys")" FKVM_SYNC=main FKVM_SHOTS="$shots" FKVM_TIMEOUT="$(at 700)"
log="$runs/gltron-menu.log"
standins="$runs/gltron-menu.standins.txt"
fb="$runs/gltron-menu-fb"
keep "$fb" "${names[@]}"
section "$log" /mnt/FunKey/gltron/logs/launch.log > "$runs/gltron-menu.launch.log"
game_log="$runs/gltron-menu.launch.log"
echo "--- (g) the FunKey menu"
sync_line="$(first "$log" "FKVM sync (main)")"
check "the clock started when the game's main loop turned (${sync_line#FKVM })" test -n "$sync_line"
press="$(first "$game_log" "menu: the Menu button in a round at game time ")"
opened="$(first "$game_log" "menu: opened over the round's pause screen")"
t_press="$(number "$press" 's/.* at game time \([0-9.]*\) s.*/\1/p')"
t_open="$(number "$opened" 's/.*paused at game time \([0-9.]*\) s.*/\1/p')"
check "Menu in a round paused it first (game time ${t_press:-?} s), then the menu opened over its pause screen\
 (${t_open:-?} s)" \
	bash -c '[[ "$1" =~ ^[0-9.]+$ && "$2" =~ ^[0-9.]+$ ]] && awk -v a="$1" -v b="$2" "BEGIN { exit !(b >= a && b - a < 0.1) }"' \
	- "$t_press" "$t_open"
b="$(box "$fb/fb-$(shot 17)s.png")"
check "the menu is on the screen: its box over the dimmed round (${b:-0}% of it its light grey)" test "${b:-0}" -ge 80
c="$(compare "$fb" "$(shot 17)" "$(shot 18)")"
check "nothing moves while it is open and nothing is pressed: a second later the same picture ($c)" \
	test "$(changed "$c")" = 0.0
check "Right on VOLUME: 'volume set 60' from the game" grep -aqE "volume set 60 \(from PID [0-9]+: /opk/gltron " "$standins"
check "'volume set' switched the amplifier on itself, as FunKey-OS's does" \
	grep -aqE "audio_amp on \(from PID [0-9]+: /bin/sh /usr/local/sbin/volume set 60 " "$standins"
c="$(compare "$fb" "$(shot 17)" "$(shot 21)")"
check "the menu shows it: VOLUME's bars changed ($c)" above "$(changed "$c")" 0
check "Down, then Left on BRIGHTNESS: 'brightness set 40' from the game" \
	grep -aqE "brightness set 40 \(from PID [0-9]+: /opk/gltron " "$standins"
c="$(compare "$fb" "$(shot 24)" "$(shot 27)")"
check "the menu shows it: BRIGHTNESS's bars changed ($c)" above "$(changed "$c")" 0
amp_lines="$(grep -anE "audio_amp (on|off) \(from PID [0-9]+: /opk/gltron " "$standins" | sed 's/^\([0-9]*\):[0-9.]* audio_amp \(o[nf]*\) .*/\2/' | paste -sd' ')"
check "the amplifier off while the menu was open: the game's 'audio_amp' calls: ${amp_lines:-none}" \
	has " $amp_lines " " on off on off on off "
closed="$(first "$game_log" "menu: closed (Menu) after ")"
open_for="$(number "$closed" 's/.*closed (Menu) after \([0-9.]*\) s.*/\1/p')"
silences="$(first "$runs/gltron-menu.txt" "sound: silences: ")"
check "the game's sound stopped while the menu was open (${open_for:-?} s) and came back after it (${silences:-no sound})" \
	bash -c 'for l in $(echo "$1" | grep -o "([0-9]* s)" | tr -d "( s)"); do
		awk -v l="$l" -v o="$2" "BEGIN { exit !(o != \"\" && l >= o - 3 && l <= o + 3) }" && exit 0
	done; exit 1' - "$silences" "$open_for"
t_close="$(number "$closed" 's/.*still at game time \([0-9.]*\) s.*/\1/p')"
check "Menu closed it: the round waits on its pause screen, its clock where it stopped (${t_open:-?} s, then\
 ${t_close:-?} s)" same_numbers "$t_close" "$t_open"
c="$(compare "$fb" "$(shot 31)" "$(shot 33.5)")"
check "the round does not move on its pause screen (2.5 s apart: $c)" below "$(changed "$c")" 5
check "SHOW FPS: A switched the game's setting on" grep -aqF "menu: SHOW FPS on (show_fps = 1)" "$game_log"
c="$(compare "$fb" "$(shot 38.5)" "$(shot 41)")"
check "the menu shows it, < OFF > to < ON > ($c)" above "$(changed "$c")" 0
c="$(python3 "$here/fb-dumps.py" --compare-outside "$fb/fb-$(shot 33.5)s.png" "$fb/fb-$(shot 54)s.png" \
	"$fb/fb-$(shot 31)s.png" "$fb/fb-$(shot 32)s.png" "$fb/fb-$(shot 33.5)s.png" 2> /dev/null |
	sed 's/.*: changed/changed/')"
check "and so does the pause screen: the frames-a-second counter (${c:-no screen dumps} where the paused screen\
 changes by itself)" test "$(number "$c" 's/^changed \([0-9]*\) pixels.*/\1/p')" -ge 200
check "EXIT GAME: A asks \"Are you sure ?\"" grep -aqF "menu: EXIT GAME: Are you sure ?" "$game_log"
c="$(compare "$fb" "$(shot 44)" "$(shot 47)")"
check "the question is on the screen ($c)" above "$(changed "$c")" 0
c="$(compare "$fb" "$(shot 44)" "$(shot 50)")"
check "B takes it back: the item as it was ($c)" \
	bash -c '[ "$1" = 0.0 ] && grep -aqF "menu: the question taken back" "$2"' - "$(changed "$c")" "$game_log"
check "B outside a question closes the menu" grep -aqF "menu: closed (B) after " "$game_log"
c="$(compare "$fb" "$(shot 58)" "$(shot 59)")"
check "Start resumes the round: the picture keeps changing ($c)" above "$(changed "$c")" 5
b="$(box "$fb/fb-$(shot 63)s.png")"
check "Menu in the round again: the menu over it (${b:-0}% of its box)" test "${b:-0}" -ge 80
check "EXIT GAME, A twice: the game quits" grep -aqF "quitting: EXIT GAME in the FunKey menu" "$game_log"
status_line="$(first "$standins" "opkrun: status ")"
check "with status 0 (${status_line#* opkrun: })" ends_with "$status_line" "opkrun: status 0"
section "$log" /mnt/FunKey/gltron/.gltronrc > "$runs/gltron-menu.gltronrc"
check "its settings written, complete, with show_fps = 1" \
	bash -c 'grep -aq "^save_completed = 1" "$1" && grep -aq "^settings.show_fps = 1" "$1"' - "$runs/gltron-menu.gltronrc"
echo "      (screen dumps: $fb/[0-9][0-9]-*.png)"

echo
echo "=== run 5: the power button with the FunKey menu open, Instant Play, the next boot (times from the main loop)"
run menu-poweroff "$(later 3:a,6:a,10:start,14:menu)" FKVM_SYNC=main FKVM_SHOTS="$(at 17)" \
	FKVM_POWEROFF="$(at 19)" FKVM_REBOOT=1 FKVM_TIMEOUT="$(at 700)"
log="$runs/gltron-menu-poweroff.log"
standins="$runs/gltron-menu-poweroff.standins.txt"
fb="$runs/gltron-menu-poweroff-fb"
boot_log="$runs/gltron-menu-poweroff-boot.log"
boot_standins="$runs/gltron-menu-poweroff-boot.standins.txt"
boot_fb="$runs/gltron-menu-poweroff-boot-fb"
keep "$fb" "$(at 17):menu"
keep "$boot_fb" boot:next-boot
section "$log" /mnt/FunKey/gltron/logs/launch.log > "$runs/gltron-menu-poweroff.launch.log"
section "$boot_log" /tmp/funkey-os.log > "$boot_standins"
section "$boot_log" /mnt/FunKey/gltron/logs/launch.log > "$runs/gltron-menu-poweroff-boot.launch.log"
echo "--- (h) the power button with the menu open"
b="$(box "$fb/fb-$(at 17)s.png")"
check "the menu was open over the round (${b:-0}% of its box)" test "${b:-0}" -ge 80
power_off_checks "$standins" "$log" 2.9
stops="$(first "$runs/gltron-menu-poweroff.launch.log" "power-off: the main loop stops")"
check "the main loop, the menu in front, served it (${stops#\[funkey\] })" test -n "$stops"
check "the settings were written before powerdown now (${before:-?} -> ${after:-?})" \
	bash -c '[ -n "$2" ] && [ "$2" != none ] && [ "$2" != "$1" ]' - "$before" "$after"
echo "--- (h) the next boot"
check "the VM booted again on the same card and ran to its end" grep -aq "^FKVM end" "$boot_log"
check "instant_play load mounted the OPK at /opk again" \
	grep -aqF "instant_play load: mounted /mnt/Emulators/gltron_funkey-s.opk at /opk" "$boot_standins"
check "and sourced the relaunch" grep -aqF "instant_play load: restarting with: $relaunch" "$boot_standins"
home="$(first "$runs/gltron-menu-poweroff-boot.launch.log" "HOME: ")"
check "the launcher, run from / with HOME=/, kept the game's folder in FunKey/gltron (${home:-no launcher log})" \
	has "$home" "HOME: /mnt/FunKey (given: /), working folder: /"
last_record="$(grep -a "pid record " "$boot_standins" | tail -n 1)"
check "the PID recorded last is the game's, after the launcher's (${last_record#* pid record })" \
	has "$last_record" ": /opk/gltron (folder /opk)"
c="$(python3 "$here/fb-dumps.py" --compare "$runs/gltron-play-fb/fb-${title}s.png" "$boot_fb/fb-boot.png" 2> /dev/null |
	sed 's/.*: changed/changed/')"
check "the game came back at its title: the title menu as in run 1 (${c:-no screen dump})" below "$(changed "$c")" 10
term="$(first "$boot_log" "FKVM boot SIGTERM")"
check "SIGTERM went to the relaunched game (${term#FKVM boot })" has "$term" "/opk/gltron "
ended="$(first "$runs/gltron-menu-poweroff-boot.launch.log" "game ended with status")"
check "which quit with status 0 (${ended#--- })" has "$ended" "game ended with status 0"
check "and instant_play load ended: the relaunch used up, the OPK unmounted" \
	bash -c 'grep -aqF "instant_play load: the relaunch ended" "$1" && ! grep -aq "^FKVM file /mnt/instant_play$" "$2" &&
		! grep -aq "^FKVM file /mnt/last_opk$" "$2"' - "$boot_standins" "$boot_log"

echo
echo "=== run 6: the power button during loading (times from the game's PID being recorded)"
run loading "" FKVM_SYNC=pid FKVM_LOADING=600 FKVM_POWEROFF="$(at 3)" FKVM_TIMEOUT="$(at 600)"
log="$runs/gltron-loading.log"
standins="$runs/gltron-loading.standins.txt"
section "$log" /mnt/FunKey/gltron/logs/launch.log > "$runs/gltron-loading.launch.log"
echo "--- (i) power-off during loading"
loading="$(first "$runs/gltron-loading.launch.log" "power-off during loading")"
check "the game powered off at once from its signal thread, not after its 2 s watchdog (${loading#\[funkey\] })" \
	bash -c '[[ "$1" == *"powering off at once, "* ]] && [ "$(echo "$1" | sed -n "s/.*at once, \([0-9]*\) ms after.*/\1/p")" -lt 500 ]' \
	- "$loading"
check "its main loop had not started" bash -c '! grep -aq "main loop: turning" "$1"' - "$runs/gltron-loading.launch.log"
power_off_checks "$standins" "$log" 2.9
check "nothing written: no settings before nor after (${before:-?} -> ${after:-?})" \
	bash -c '[ "$1" = none ] && [ "$2" = none ]' - "$before" "$after"

echo
if [ "$failures" -eq 0 ]; then
	echo "vm-test: all $checks checks passed in $((SECONDS - started)) s (logs, screen dumps and sound in $runs)"
else
	echo "vm-test: $failures of $checks checks failed in $((SECONDS - started)) s (logs, screen dumps and sound in $runs)"
	exit 1
fi
