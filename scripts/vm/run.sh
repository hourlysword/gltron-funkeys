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
#   FKVM_RAM: the VM's RAM in MB (default 256); FKVM_CAP: memory.max of the launcher's cgroup (default max; the
#             console has about 46M free)
# Times count from the launcher's start, in seconds (decimals allowed).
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

append="console=ttyAMA0 rdinit=/init quiet loglevel=3 vt.global_cursor_default=0"
append+=" fkvm.keys=$keys fkvm.timeout=${FKVM_TIMEOUT:-300} fkvm.cap=${FKVM_CAP:-max}"
append+=" fkvm.fbdump=${FKVM_FBDUMP:-0}${FKVM_SHOTS:+ fkvm.shots=$FKVM_SHOTS}"
append+="${FKVM_POWEROFF:+ fkvm.poweroff=$FKVM_POWEROFF}${FKVM_TERM:+ fkvm.term=$FKVM_TERM}"
append+="${FKVM_TONE:+ fkvm.tone=$FKVM_TONE}"
append+="${FKVM_LAUNCHER:+ fkvm.launcher=$FKVM_LAUNCHER}${FKVM_WATCHDOG:+ fkvm.watchdog=$FKVM_WATCHDOG}"
append+="${FKVM_HANG:+ fkvm.hang=$FKVM_HANG}"
# A sound card whose output goes to a WAV file (QEMU 8.2 or later).
rm -f "$vm/runs/$name$tag.wav"
sound=()
if qemu-system-arm -device help 2> /dev/null | grep -q '"virtio-sound-pci"'; then
	sound=(-audiodev "wav,id=snd0,path=$vm/runs/$name$tag.wav" -device virtio-sound-pci,audiodev=snd0)
fi
started=$SECONDS
timeout 1h qemu-system-arm -M virt,highmem=off -cpu cortex-a7 -smp 1 -m "${FKVM_RAM:-256}" \
	-nographic -no-reboot -snapshot -nic none -device virtio-gpu-pci,xres=240,yres=240 ${sound[@]+"${sound[@]}"} \
	-kernel "$vm/vmlinuz" -initrd "$vm/initramfs.cpio.gz" -append "$append" \
	-drive if=none,file="$vm/disk-$name.img",format=raw,id=hd0 -device virtio-blk-pci,drive=hd0 \
	> "$log" 2>&1 || true
sed -i 's/\r$//' "$log" # the serial console's line ends

echo "log: $log ($((SECONDS - started)) s)"
grep -aE "^FKVM (start|fb0|launch|power|SIGTERM|exit|timeout|error|insmod|notification|memory.peak|events (oom|max)|sound)" \
	"$log" || true
# The stand-ins' log, what instant play would run, and the game's main lines.
sed -n '/^FKVM file \/tmp\/funkey-os.log/,/^FKVM [a-z]/p; /^FKVM file \/mnt\/instant_play/,/^FKVM [a-z]/p' "$log" |
	grep -a '^FKLOG' || true
sed -n '/^FKVM file \/mnt\/FunKey\/gltron\/logs\/launch.log$/,/^FKVM [a-z]/p' "$log" |
	grep -aiE "^FKLOG .*(\[funkey\]|error|warning|fail|can't|cannot|sound\]|SDL|power|game (started|ended)|signal)" || true
rm -rf "$vm/runs/$name$tag-fb"
python3 "$here/fb-dumps.py" "$log" "$vm/runs/$name$tag-fb"
[ ! -s "$vm/runs/$name$tag.wav" ] || python3 "$here/sound.py" "$vm/runs/$name$tag.wav"
grep -aq "^FKVM end" "$log" || { echo "run.sh: the VM did not finish (see the log)" >&2; exit 1; }
