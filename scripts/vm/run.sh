#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Run the test VM built by make-vm.sh: the GLtron OPK as FunKey-OS runs it, with buttons pressed at given times.
#
# usage: scripts/vm/run.sh <name> [keys] [tag]
#   keys: <seconds>:<button>[:<hold seconds>][,...], button being a FunKey button (up down left right a b x y l r
#         start fn menu fn+l fn+r fn+down fn+left fn+right) or a Linux key code; see fakekeys.c. E.g.
#         25:down,28:up,31:a,35:a,39:start moves the menu's highlight down and up again, opens the first item
#         (Game), starts a round (Start Game) and sets it running. Linux key codes reach a game without the console
#         layer's buttons too: 108 is the PC's Down arrow, 103 Up, 28 Return, 57 Space
#   FKVM_SHOTS: screen dumps at these times, e.g. 28,32
#   FKVM_FBDUMP: and/or a screen dump every this many seconds (default 0: none)
#   FKVM_POWEROFF: press the power button (`powerdown schedule 0.1`) at this time
#   FKVM_TERM: send SIGTERM to the game (the PID recorded with `pid record`) at this time
#   FKVM_TONE: 1 plays sound.py's test tone in place of the OPK's music (the opkrun stand-in binds it over
#              /opk/music)
#   FKVM_TIMEOUT: stop whatever still runs after this long (default 300 s)
#   FKVM_LAUNCHER: opkrun (default: the stand-in, which mounts the OPK and runs its desktop entry) or a test script
#                  given to make-vm.sh
#   FKVM_WATCHDOG: the console layer's power-off watchdog in seconds (FUNKEY_TEST_WATCHDOG_SECONDS; default: the
#                  console's 2 s; the VM can be slower than the console)
#   FKVM_HANG: FUNKEY_TEST_HANG_ON_POWEROFF for the console layer: it then hangs on power-off, to test its watchdog
#   FKVM_LOADING: FUNKEY_TEST_LOADING_SECONDS for the console layer: the game's loading takes this many seconds longer,
#                 to test a power-off during loading
#   FKVM_REBOOT: 1 boots the VM a second time when the first boot ends, on the same card (a copy of the disk that both
#                boots write to), as FunKey-OS's next boot after a power-off: `instant_play load` runs what Instant
#                Play recorded (init.sh's fkvm.launcher=boot); once the relaunched game's main loop turns, the VM takes
#                a screen dump of it (fb-boot) and sends it SIGTERM. Its log, screen dumps and sound go to
#                <name>[-tag]-boot.log, -boot-fb/ and -boot.wav
#   FKVM_SYNC: main or pid: the times count from the game's main loop turning (the title is up) or from its PID being
#              recorded, rather than from the launcher's start: the run's timeline then holds on a slow or busy PC
#   FKVM_RAM: the VM's RAM in MB (default 256); FKVM_CAP: memory.max of the launcher's cgroup (default max; the
#             console has about 46M free)
# Times count from the launcher's start (or the sync point), in seconds (decimals allowed). FKVM_TIMEOUT counts from
# the launcher's start.
#
# The serial console log goes to $GFK_WORK/vm/runs/<name>[-tag].log, the screen dumps to PNGs in
# $GFK_WORK/vm/runs/<name>[-tag]-fb/, the sound to $GFK_WORK/vm/runs/<name>[-tag].wav.
#
# Adapted from my other FunKey S projects.
set -euo pipefail
source "$(dirname "$0")/../env.sh"

name="${1:?usage: run.sh <name> [keys] [tag]}"
keys="${2:-}"
tag="${3:+-$3}"
here="$(cd "$(dirname "$0")" && pwd)"
vm="$GFK_WORK/vm"
[ -f "$vm/disk-$name.img" ] || { echo "run.sh: no $vm/disk-$name.img (make-vm.sh)" >&2; exit 1; }
command -v qemu-system-arm > /dev/null || { echo "run.sh: qemu-system-arm is missing" >&2; exit 1; }
mkdir -p "$vm/runs"
log="$vm/runs/$name$tag.log"

common="console=ttyAMA0 rdinit=/init quiet loglevel=3 vt.global_cursor_default=0"
common+=" fkvm.timeout=${FKVM_TIMEOUT:-300} fkvm.cap=${FKVM_CAP:-max}"
append="$common fkvm.keys=$keys fkvm.fbdump=${FKVM_FBDUMP:-0}${FKVM_SHOTS:+ fkvm.shots=$FKVM_SHOTS}"
append+="${FKVM_POWEROFF:+ fkvm.poweroff=$FKVM_POWEROFF}${FKVM_TERM:+ fkvm.term=$FKVM_TERM}"
append+="${FKVM_TONE:+ fkvm.tone=$FKVM_TONE}"
append+="${FKVM_LAUNCHER:+ fkvm.launcher=$FKVM_LAUNCHER}${FKVM_WATCHDOG:+ fkvm.watchdog=$FKVM_WATCHDOG}"
append+="${FKVM_HANG:+ fkvm.hang=$FKVM_HANG}${FKVM_LOADING:+ fkvm.loading=$FKVM_LOADING}"
append+="${FKVM_SYNC:+ fkvm.sync=$FKVM_SYNC}"

# The card: the VM's disk, left as it is (-snapshot), or a copy that both boots of FKVM_REBOOT write to
disk="$vm/disk-$name.img"
snapshot=(-snapshot)
if [ "${FKVM_REBOOT:-}" = 1 ]; then
	disk="$vm/runs/$name$tag.disk.img"
	cp --sparse=always "$vm/disk-$name.img" "$disk"
	snapshot=()
fi

# boot <log> <kernel command line>: one boot of the VM, then its summary, its screen dumps as PNGs (<log>-fb/) and
# what its sound card played (<log>.wav, QEMU 8.2 or later)
boot() {
	local log="$1" wav="${1%.log}.wav" started=$SECONDS sound=()
	rm -f "$wav"
	if qemu-system-arm -device help 2> /dev/null | grep -q '"virtio-sound-pci"'; then
		sound=(-audiodev "wav,id=snd0,path=$wav" -device virtio-sound-pci,audiodev=snd0)
	fi
	timeout 1h qemu-system-arm -M virt,highmem=off -cpu cortex-a7 -smp 1 -m "${FKVM_RAM:-256}" \
		-nographic -no-reboot ${snapshot[@]+"${snapshot[@]}"} -nic none -device virtio-gpu-pci,xres=240,yres=240 \
		${sound[@]+"${sound[@]}"} -kernel "$vm/vmlinuz" -initrd "$vm/initramfs.cpio.gz" -append "$2" \
		-drive if=none,file="$disk",format=raw,id=hd0 -device virtio-blk-pci,drive=hd0 \
		> "$log" 2>&1 || true
	sed -i 's/\r$//' "$log" # the serial console's line ends

	echo "log: $log ($((SECONDS - started)) s)"
	grep -aE "^FKVM (start|fb0|launch|power|boot|sync|SIGTERM|exit|timeout|error|insmod|notification|memory.peak|events (oom|max)|sound)" \
		"$log" || true
	# The stand-ins' log, what instant play would run, and the game's main lines.
	sed -n '/^FKVM file \/tmp\/funkey-os.log/,/^FKVM [a-z]/p; /^FKVM file \/mnt\/instant_play/,/^FKVM [a-z]/p' "$log" |
		grep -a '^FKLOG' || true
	sed -n '/^FKVM file \/mnt\/FunKey\/gltron\/logs\/launch.log$/,/^FKVM [a-z]/p' "$log" |
		grep -aiE "^FKLOG .*(\[funkey\]|error|warning|fail|can't|cannot|sound\]|SDL|power|game (started|ended)|signal)" || true
	rm -rf "${log%.log}-fb"
	python3 "$here/fb-dumps.py" "$log" "${log%.log}-fb"
	[ ! -s "$wav" ] || python3 "$here/sound.py" "$wav"
}

boot "$log" "$append"
finished=1
grep -aq "^FKVM end" "$log" || { echo "run.sh: the VM did not finish (see the log)" >&2; finished=0; }
if [ "${FKVM_REBOOT:-}" = 1 ]; then
	echo "--- the next boot, on the same card"
	boot "$vm/runs/$name$tag-boot.log" "$common fkvm.launcher=boot"
	grep -aq "^FKVM end" "$vm/runs/$name$tag-boot.log" ||
		{ echo "run.sh: the VM's next boot did not finish (see its log)" >&2; finished=0; }
	rm -f "$disk"
fi
[ "$finished" = 1 ]
