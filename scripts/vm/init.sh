#!/bin/busybox sh
# SPDX-License-Identifier: GPL-2.0-or-later
# PID 1 of the test VM (see make-vm.sh): runs the GLtron OPK as FunKey-OS does, with a stand-in for the button
# daemon pressing buttons, then reports on the serial console (FKVM lines, files with FKLOG lines, screen dumps as
# FKVMFB blocks) and powers off.
#
# Kernel command line parameters (run.sh sets them):
#   fkvm.keys=20:down,22:a:0.3  button presses for fakekeys, <seconds>:<button>[:<hold>]
#   fkvm.shots=19,21            screen dumps at these times (seconds)
#   fkvm.fbdump=0               and/or every this many seconds (0: none)
#   fkvm.poweroff=30            run `powerdown schedule 0.1` at this time, as the power button does
#   fkvm.term=40                send SIGTERM at this time to the PID FunKey-OS signals (the one `pid record` wrote)
#   fkvm.timeout=300            seconds after which whatever still runs is stopped
#   fkvm.cap=max                memory.max of the launcher's cgroup (e.g. 46M)
#   fkvm.launcher=opkrun        opkrun (the stand-in: mounts the OPK at /opk and runs its desktop entry), or a
#                               program in the PATH, e.g. a test script given to make-vm.sh, or boot: what FunKey-OS
#                               starts a boot with that matters here, `instant_play load`, which runs again what
#                               Instant Play recorded at a power-off (run.sh's FKVM_REBOOT boots the VM a second
#                               time on the same card for this); it runs from /, with what busybox's init gives a
#                               boot script (HOME=/, its PATH and FunKey-OS's commands), and once the relaunched
#                               game's main loop turns the VM takes a screen dump of it (fb-boot) and sends it SIGTERM
#   fkvm.tone=1                 read by the opkrun stand-in: sound.py's test tone in place of the OPK's music
#   fkvm.watchdog=6             the console layer's power-off watchdog in seconds
#                               (FUNKEY_TEST_WATCHDOG_SECONDS; default: the console's 2 s)
#   fkvm.hang=...               FUNKEY_TEST_HANG_ON_POWEROFF for the console layer (makes it hang on power-off)
#   fkvm.loading=20             FUNKEY_TEST_LOADING_SECONDS for the console layer: loading takes that much longer
#   fkvm.sync=main|pid          the times count from the game's main loop turning (its first "main loop: turning"
#                               line in launch.log), or from its PID being recorded, instead of the launcher's start
# Times count from the moment the launcher starts, or from the sync point.
#
# Adapted from my other FunKey S projects.
/bin/busybox --install -s /bin
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t devtmpfs devtmpfs /dev
mkdir -p /tmp

while read -r mod params; do
	insmod "/lib/modules/$mod.ko" $params || echo "FKVM insmod $mod failed"
done < /lib/modules/order
if ! mount -t ext4 /dev/vda /mnt; then
	echo "FKVM error: cannot mount /dev/vda"
	poweroff -f
fi
mount -t proc proc /mnt/proc
mount -t sysfs sysfs /mnt/sys
mount -t devtmpfs devtmpfs /mnt/dev
mkdir -p /mnt/dev/shm
mount -t tmpfs tmpfs /mnt/dev/shm
mount -t tmpfs tmpfs /mnt/tmp
mount -t tmpfs tmpfs /mnt/run
mkdir -p /mnt/run/lock
# The VM's own helpers (the button daemon's stand-in, the timers, the screen dumps, the sound's forwarding) above the
# game, which runs at nice -10 on a FunKey: on a slow PC the game takes all the CPU it gets, and they must still keep
# their times. The launcher goes back to nice 0, as FunKey-OS's launchers run.
renice -15 -p $$ > /dev/null 2>&1 || echo "FKVM error: the VM's helpers are not above the game (renice)"

keys=""
shots=""
fbdump=0
poweroff_at=""
term_at=""
timeout=300
cap=max
launcher_name=opkrun
watchdog=""
hang=""
loading=""
sync=""
for arg in $(cat /proc/cmdline); do
	case "$arg" in
		fkvm.loading=*) loading="${arg#fkvm.loading=}" ;;
		fkvm.sync=*) sync="${arg#fkvm.sync=}" ;;
		fkvm.keys=*) keys="${arg#fkvm.keys=}" ;;
		fkvm.shots=*) shots="${arg#fkvm.shots=}" ;;
		fkvm.fbdump=*) fbdump="${arg#fkvm.fbdump=}" ;;
		fkvm.poweroff=*) poweroff_at="${arg#fkvm.poweroff=}" ;;
		fkvm.term=*) term_at="${arg#fkvm.term=}" ;;
		fkvm.timeout=*) timeout="${arg#fkvm.timeout=}" ;;
		fkvm.cap=*) cap="${arg#fkvm.cap=}" ;;
		fkvm.launcher=*) launcher_name="${arg#fkvm.launcher=}" ;;
		fkvm.watchdog=*) watchdog="${arg#fkvm.watchdog=}" ;;
		fkvm.hang=*) hang="${arg#fkvm.hang=}" ;;
	esac
done
opk="$(ls /mnt/mnt/Emulators/*.opk | head -n 1)"
opk="${opk#/mnt}"

# QEMU's virt machine has a power button (gpio-keys); the console has no input device but the button daemon's
# keyboard, which is then event0 here too.
for device in /sys/bus/platform/drivers/gpio-keys/*; do
	[ -e "$device/input" ] && basename "$device" > /sys/bus/platform/drivers/gpio-keys/unbind
done

# The console layer recognises a FunKey by its device tree (/proc/device-tree/compatible): the VM's says
# linux,dummy-virt. A file in its place makes it behave as on the console (power-off taken over, the amplifier and
# the other FunKey-OS commands run...).
printf 'allwinner,sun8i-v3s\0' > /tmp/compatible
mount --bind /tmp/compatible /mnt/sys/firmware/devicetree/base/compatible ||
	echo "FKVM error: cannot pass the VM off as a FunKey (device tree)"

mount -t cgroup2 none /sys/fs/cgroup
echo +memory > /sys/fs/cgroup/cgroup.subtree_control
cg=/sys/fs/cgroup/game
mkdir "$cg"
echo "$cap" > "$cg/memory.max"
echo 0 > "$cg/memory.swap.max" 2>/dev/null
echo "FKVM start cap=$cap keys=$keys shots=$shots poweroff=$poweroff_at term=$term_at" \
	"$(grep MemTotal /proc/meminfo | tr -s ' ')"

for _ in 1 2 3 4 5 6 7 8 9 10; do [ -e /dev/fb0 ] && break; sleep 1; done
[ -e /dev/fb0 ] || echo "FKVM error: no /dev/fb0"
fbsize="$(cat /sys/class/graphics/fb0/virtual_size)"
fbbpp="$(cat /sys/class/graphics/fb0/bits_per_pixel)"
fbstride="$(cat /sys/class/graphics/fb0/stride)"
echo "FKVM fb0 $(cat /sys/class/graphics/fb0/name): $fbsize bpp=$fbbpp stride=$fbstride"

chroot /mnt /bin/busybox --install -s /bin
# The display driver's notification overlay doesn't exist here: a file stands in for it (FUNKEY_NOTIFICATION, and
# the notif stand-in), and every message shown goes to the log.
: > /mnt/tmp/notification
(
	# (with the shell's own read: on a slow PC, a program started 5 times a second takes the game's CPU)
	last=""
	while :; do
		m=""
		IFS= read -r m < /mnt/tmp/notification
		if [ "$m" != "$last" ]; then
			read -r up _ < /proc/uptime
			echo "FKVM notification $up: $m|"
		fi
		last="$m"
		sleep 0.5
	done
) &
notifier=$!

# The sound: programs play on card 0, a loopback card, through FunKey-OS's /etc/asound.conf as on the console;
# sndfwd copies it, at the rate the program chose, to the sound card that QEMU records, card 1 (see make-vm.sh).
forwarder=""
if [ -x /mnt/usr/local/bin/sndfwd ] && [ -e /proc/asound/card1 ]; then
	chroot /mnt /usr/local/bin/sndfwd plughw:0,1 plughw:1 > /tmp/sndfwd.txt 2>&1 &
	forwarder=$!
fi

# dump <name>: the screen as it is now, and its geometry then (the game may change the mode).
dump() {
	echo "$(cat /sys/class/graphics/fb0/virtual_size) $(cat /sys/class/graphics/fb0/bits_per_pixel)" \
		"$(cat /sys/class/graphics/fb0/stride)" > "/tmp/$1.info"
	cat /dev/fb0 > "/tmp/$1.raw"
}

# wait_for <file> <grep pattern> <seconds>: until the file has a line with the pattern, at most that long on the VM's
# clock, and no longer than the launcher runs. Looks once a second, with as few programs started as can be: on a slow
# PC, what the VM's init starts takes the CPU from the game that it waits for.
wait_for() {
	local up deadline
	read -r up _ < /proc/uptime
	deadline=$(( ${up%.*} + $3 ))
	while ! grep -q -- "$2" "$1" 2> /dev/null; do
		read -r up _ < /proc/uptime
		[ "${up%.*}" -lt "$deadline" ] || return 1
		[ -z "${launcher:-}" ] || kill -0 "$launcher" 2> /dev/null || return 1
		sleep 1
	done
}
game_pid_line="pid record [0-9]*: /opk/gltron "
launch_log=/mnt/mnt/FunKey/gltron/logs/launch.log

# The clock: the button daemon and the timers. Time 0 is when they start: with the launcher, or at the sync point.
timers=""
start_clock() {
	chroot /mnt /usr/local/bin/fakekeys $(echo "$keys" | tr ',' ' ') > /tmp/fakekeys.txt 2>&1 &
	keyboard=$!
	for t in $(echo "$shots" | tr ',' ' '); do
		( sleep "$t"; dump "fb-${t}s" ) &
		timers="$timers $!"
	done
	if [ "$fbdump" != 0 ]; then
		(
			t=0
			while :; do
				sleep "$fbdump"
				t=$((t + fbdump))
				dump "fb-$(printf %03d $t)s"
			done
		) &
		timers="$timers $!"
	fi
	if [ -n "$poweroff_at" ]; then
		# As FunKey-OS does on the power button (or the lid, or a low battery).
		( sleep "$poweroff_at"; echo "FKVM power button at $(cut -d' ' -f1 /proc/uptime) s: powerdown schedule 0.1"
		  chroot /mnt /usr/local/sbin/powerdown schedule 0.1 ) &
		timers="$timers $!"
	fi
	if [ -n "$term_at" ]; then
		(
			sleep "$term_at"
			pid="$(cat /mnt/run/funkey.pid 2>/dev/null)"
			# (and the nice value of each of its threads: the 17th field after the command's name in their stat)
			nices="$(for t in /proc/${pid:-0}/task/*; do sed 's/^.*) //' "$t/stat" 2>/dev/null | cut -d' ' -f17; done |
				tr '\n' ' ')"
			echo "FKVM SIGTERM at $(cut -d' ' -f1 /proc/uptime) s to PID ${pid:-none}" \
				"($(tr '\0' ' ' < "/proc/${pid:-0}/cmdline" 2>/dev/null)), its threads at nice ${nices% }"
			[ -z "$pid" ] || kill -TERM "$pid"
		) &
		timers="$timers $!"
	fi
}
[ -n "$sync" ] || start_clock

if [ "$launcher_name" = boot ]; then
	# A boot's start: what busybox's init gives its scripts (HOME=/, its PATH; FunKey-OS's commands are in
	# /usr/local/sbin), from / (chroot), and FunKey-OS's `instant_play load`
	set -- HOME=/ PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin /usr/local/sbin/instant_play load
else
	if [ "$launcher_name" = opkrun ]; then
		set -- opkrun "$opk"
	else
		set -- "$launcher_name"
	fi
	# The environment FunKey-OS's launchers give (its /etc/profile sets SDL_NOMOUSE and the PATH; GMenu2X and RetroFE
	# pass them on), plus the overlay's stand-in and the test options.
	set -- HOME=/mnt/FunKey PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin SDL_NOMOUSE=1 \
		FUNKEY_NOTIFICATION=/tmp/notification ${watchdog:+FUNKEY_TEST_WATCHDOG_SECONDS=$watchdog} \
		${hang:+FUNKEY_TEST_HANG_ON_POWEROFF=$hang} ${loading:+FUNKEY_TEST_LOADING_SECONDS=$loading} "$@"
fi
echo "FKVM launch at $(cut -d' ' -f1 /proc/uptime) s: $(printf "'%s' " "$@")"
# A child shell moves itself into the cgroup and back to nice 0, then becomes the launcher.
export cg
sh -c 'echo $$ > "$cg/cgroup.procs" && renice 0 -p $$ > /dev/null && exec chroot /mnt /bin/busybox env -i "$@"' \
	sh "$@" > /mnt/tmp/launcher.txt 2>&1 &
launcher=$!
sleep 1
grep -q . "$cg/cgroup.procs" || echo "FKVM error: the launcher isn't in the memory cgroup"
(
	# Powering off: once `powerdown now` has marked it (/run/rebooting), the power goes; whatever still runs a
	# moment later is stopped.
	while [ ! -e /mnt/run/rebooting ]; do sleep 0.2; done
	sleep 1
	procs="$(cat "$cg/cgroup.procs")"
	if [ -n "$procs" ]; then
		echo "FKVM power cut: stopping what still runs: $procs"
		kill -9 $procs 2> /dev/null
	fi
) &
powercut=$!
(
	sleep "$timeout"
	echo "FKVM timeout: still running after $timeout s, stopped"
	kill $(cat "$cg/cgroup.procs")
	sleep 2
	kill -9 $(cat "$cg/cgroup.procs") 2>/dev/null
) &
stopper=$!
if [ -n "$sync" ]; then
	case "$sync" in
		pid) wait_for /mnt/tmp/funkey-os.log "$game_pid_line" "$timeout" ;;
		main) wait_for "$launch_log" "\[funkey\] main loop: turning" "$timeout" ;;
		*) false ;;
	esac || echo "FKVM error: no sync point ($sync)"
	echo "FKVM sync ($sync) at $(cut -d' ' -f1 /proc/uptime) s: the clock starts"
	start_clock
fi
ender=""
if [ "$launcher_name" = boot ]; then
	# The relaunched game, once its PID is recorded and its main loop turns: a screen dump (fb-boot) and SIGTERM to the
	# PID recorded last
	(
		if wait_for /mnt/tmp/funkey-os.log "$game_pid_line" "$timeout" &&
				wait_for "$launch_log" "\[funkey\] main loop: turning" "$timeout"; then
			sleep 3
			dump fb-boot
			echo "FKVM boot screen dump at $(cut -d' ' -f1 /proc/uptime) s"
			sleep 1
		else
			echo "FKVM error: no relaunched game whose main loop turns"
		fi
		pid="$(cat /mnt/run/funkey.pid 2>/dev/null)"
		echo "FKVM boot SIGTERM at $(cut -d' ' -f1 /proc/uptime) s to PID ${pid:-none}" \
			"($(tr '\0' ' ' < "/proc/${pid:-0}/cmdline" 2>/dev/null))"
		[ -z "$pid" ] || kill -TERM "$pid"
	) &
	ender=$!
fi

wait "$launcher"
status=$?
# A power-off still under way (FunKey-OS's own, after `powerdown schedule` found nobody to take it over) finishes
# its log lines first.
for _ in $(seq 1 25); do
	ps -o args | grep -q '[p]owerdown ' || break
	sleep 0.2
done
kill $timers "$powercut" "$stopper" "$notifier" $ender 2>/dev/null
sleep 0.3
kill "$keyboard" $forwarder 2>/dev/null
echo "FKVM exit status=$status at $(cut -d' ' -f1 /proc/uptime) s"
echo "FKVM memory.peak=$(cat "$cg/memory.peak")"
sed 's/^/FKVM events /' "$cg/memory.events"
sed 's/^/FKVM keys /' /tmp/fakekeys.txt
[ -z "$forwarder" ] || sed 's/^/FKVM sound /' /tmp/sndfwd.txt
sed 's/^/FKVM launcher /' /mnt/tmp/launcher.txt
u=/mnt/mnt/FunKey/gltron
# The launcher's logs (the ones before too), what FunKey-OS's stand-ins were asked to do, what instant play would
# run at the next boot (and the OPK it would mount) and the game's settings file.
for f in $u/logs/launch.log.2 $u/logs/launch.log.1 $u/logs/launch.log /mnt/tmp/funkey-os.log /mnt/mnt/instant_play \
	/mnt/mnt/last_opk $u/.gltronrc; do
	[ -f "$f" ] || continue
	echo "FKVM file ${f#/mnt}"
	sed 's/^/FKLOG /' "$f"
done
ls -la $u $u/logs 2>/dev/null | sed 's/^/FKVM files /'
for f in $(ls /tmp/fb-*.raw 2>/dev/null | sort -t- -k2 -n); do
	echo "FKVMFB begin $(basename "$f" .raw) $(cat "${f%.raw}.info")"
	gzip -c "$f" | base64
	echo "FKVMFB end"
done
sync
umount /mnt/sys/firmware/devicetree/base/compatible /mnt/run /mnt/tmp /mnt/dev/shm /mnt/dev /mnt/sys /mnt/proc \
	2>/dev/null
umount /mnt
echo "FKVM end"
poweroff -f
