#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build a small 32-bit ARM VM that runs the GLtron OPK the way FunKey-OS does: QEMU's "virt" machine with one
# Cortex-A7, a 240x240 framebuffer (virtio-gpu) that SDL 1.2's fbcon driver draws on, the console's C library, SDL
# and ALSA from the FunKey SDK, FunKey-OS's ALSA configuration (etc/asound.conf: both channels go to the right one,
# the speaker's) on a loopback card that stands for the console's codec, whose sound sndfwd.c copies to a sound card
# (virtio-sound, which run.sh records), a stand-in for the button daemon (fakekeys.c) and for FunKey-OS's opkrun,
# pid, notif, powerdown, instant_play, keymap, audio_amp, volume, brightness and termfix_all (sbin/: they log what
# they are asked to do, and do of it what the VM can). run.sh starts it; test.sh builds it, runs it and checks what
# the console would show.
#
# usage: scripts/vm/make-vm.sh <opk> <name> [file...]
#   files: .gltronrc: the game's settings to start with, put in /mnt/FunKey/gltron (by default there are none, as
#          after a fresh install); test scripts (.sh) in /usr/local/bin, to run as the launcher (run.sh:
#          FKVM_LAUNCHER)
#   FKVM_MENU_FONTS: a folder holding FunKey-OS's menu font, OpenSans-Bold.ttf, which the console has in its firmware
#          (/usr/games/menu_resources) and nothing here ships: the VM gets it there too, and the game's FunKey menu
#          draws its text as on the console. Without it, the menu uses the font built into the program.
#
# Produces in $GFK_WORK/vm: vmlinuz, initramfs.cpio.gz (busybox, the kernel modules needed) and disk-<name>.img
# (ext4: the OPK in /mnt/Emulators, the files, FunKey-OS's libraries from the SDK and its /etc/asound.conf, busybox,
# fakekeys, sndfwd, the stand-ins, and sound.py's test tone in /usr/local/share/fkvm/music for run.sh's FKVM_TONE).
# The kernel and busybox are Debian 13 armhf packages, pinned by their SHA-256: taken from $GFK_SHARED/vm/debs when
# my other FunKey S projects have them there (nothing there is changed), otherwise downloaded once into
# $GFK_WORK/vm/debs. Nothing is written into the repository.
#
# Adapted from my other FunKey S projects.
set -euo pipefail
source "$(dirname "$0")/../env.sh"

usage="usage: $0 <opk> <name> [file...]"
[ $# -ge 2 ] || { echo "$usage" >&2; exit 1; }
opk="$(realpath "$1")"
name="$2"
shift 2
[ -f "$opk" ] || { echo "make-vm: no OPK at $opk (scripts/funkey/make-opk.sh)" >&2; exit 1; }
case "$name" in
	*[!A-Za-z0-9_.-]* | "") echo "make-vm: the name may hold letters, digits, '.', '_' and '-' only" >&2; exit 1 ;;
esac
files=()
for file in "$@"; do
	files+=("$(realpath "$file")")
done

here="$(cd "$(dirname "$0")" && pwd)"
sysroot="$GFK_FUNKEY_SYSROOT"
cross="$GFK_FUNKEY_BIN-"
[ -x "${cross}gcc" ] || { echo "make-vm: no FunKey SDK at $GFK_FUNKEY_SDK" >&2; exit 1; }
[ -x "$GFK_FUNKEY_SDK/bin/unsquashfs" ] || { echo "make-vm: no unsquashfs in $GFK_FUNKEY_SDK/bin" >&2; exit 1; }
for tool in xz cpio gzip mkfs.ext4 ar tar sha256sum python3; do
	command -v "$tool" > /dev/null || { echo "make-vm: $tool is missing" >&2; exit 1; }
done
vm="$GFK_WORK/vm"
debs="$vm/debs"
mkdir -p "$debs"

# --- Debian packages: the kernel and busybox ------------------------------------
# Pinned, and checked; snapshot.debian.org keeps them once deb.debian.org has moved on to newer versions. The kernel
# is the one my other FunKey S projects keep in $GFK_SHARED/vm/debs (also in debian-security from 2026-09-29).
snapshot=https://snapshot.debian.org/archive/debian/20261016T000000Z
kernel_deb=pool/main/l/linux/linux-image-6.12.111+deb13-armmp_6.12.111-1_armhf.deb
kernel_sha256=8525d291b64e786c6044080d4967a4535a238385568e3b011b8c421375222a42
busybox_deb=pool/main/b/busybox/busybox-static_1.37.0-6+b9_armhf.deb
busybox_sha256=8b35210e08d559ecc0ddb660dd96f6f9694f69eb27f1dc608f5eeda56d94509e

# fetch <pool path> <sha256>: the package's file: the shared one or the one in the cache if its SHA-256 is right
# (the shared copies may be named differently, e.g. with the version's epoch), otherwise downloaded into the cache.
fetch() {
	local file candidate
	file="$debs/$(basename "$1")"
	for candidate in "$file" "$GFK_SHARED"/vm/debs/*.deb; do
		[ -f "$candidate" ] || continue
		if echo "$2  $candidate" | sha256sum -c --status 2> /dev/null; then
			echo "$candidate"
			return
		fi
	done
	command -v curl > /dev/null || { echo "make-vm: curl is missing (to download $1)" >&2; exit 1; }
	for base in https://deb.debian.org/debian "$snapshot"; do
		echo "Downloading $base/$1" >&2
		curl -fL --retry 3 -o "$file.part" "$base/$1" && break
	done
	if ! echo "$2  $file.part" | sha256sum -c --status 2> /dev/null; then
		echo "make-vm: could not download $1 (or its SHA-256 is wrong)" >&2
		exit 1
	fi
	mv "$file.part" "$file"
	echo "$file"
}

# unpack <deb> <dir>
unpack() {
	local member
	member="$(ar t "$1" | grep '^data\.tar')"
	rm -rf "$2" && mkdir -p "$2"
	case "$member" in
		*.xz) ar p "$1" "$member" | xz -dc | tar -x -C "$2" ;;
		*.zst) ar p "$1" "$member" | zstd -dc | tar -x -C "$2" ;;
		*) ar p "$1" "$member" | tar -xz -C "$2" ;;
	esac
}

linux="$vm/linux"
if [ "$(cat "$linux/.deb" 2> /dev/null)" != "$kernel_deb" ]; then
	deb="$(fetch "$kernel_deb" "$kernel_sha256")"
	unpack "$deb" "$linux"
	echo "$kernel_deb" > "$linux/.deb"
fi
busybox="$vm/busybox"
if [ "$(cat "$busybox/.deb" 2> /dev/null)" != "$busybox_deb" ]; then
	deb="$(fetch "$busybox_deb" "$busybox_sha256")"
	unpack "$deb" "$busybox"
	echo "$busybox_deb" > "$busybox/.deb"
fi
kver="$(ls "$linux/usr/lib/modules")"
cp "$linux/boot/vmlinuz-$kver" "$vm/vmlinuz"

# --- initramfs -------------------------------------------------------------------
initramfs="$vm/initramfs"
rm -rf "$initramfs" && mkdir -p "$initramfs"/{bin,dev,proc,sys,mnt,tmp,lib/modules}
cp "$busybox/usr/bin/busybox" "$initramfs/bin/busybox"
tr -d '\r' < "$here/init.sh" > "$initramfs/init"
chmod 755 "$initramfs/init"

# The modules, after the ones they depend on (their .modinfo says which): the disk (virtio_blk, ext4), the OPK
# (loop, squashfs), the screen (virtio-gpu), the keyboard (uinput; evdev as on the console), the sound: a loopback
# card as card 0 (snd-aloop), which stands for the console's codec, and the sound card QEMU records (virtio_snd),
# card 1.
declare -A loaded=()
module_order=()
add_module() {
	local name="$1" file dep
	[ -z "${loaded[$name]:-}" ] || return 0
	loaded[$name]=1
	file="$(find "$linux/usr/lib/modules/$kver/kernel" \( -name "$name.ko.xz" -o -name "${name//_/-}.ko.xz" \
		-o -name "${name//-/_}.ko.xz" \) -print -quit)"
	[ -n "$file" ] || { echo "make-vm: no kernel module $name" >&2; exit 1; }
	for dep in $(xz -dc "$file" | tr '\0' '\n' | sed -n 's/^depends=//p' | head -n 1 | tr ',' ' '); do
		add_module "$dep"
	done
	xz -dc "$file" > "$initramfs/lib/modules/$name.ko"
	module_order+=("$name")
}
for module in virtio_blk crc32c_generic ext4 loop squashfs virtio-gpu evdev uinput snd-aloop virtio_snd; do
	add_module "$module"
done
# Their parameters: the loopback card is card 0 (hw:0, which FunKey-OS's asound.conf plays on) with one substream,
# so hw:0,1 captures what it plays.
declare -A module_params=([snd-aloop]="index=0 pcm_substreams=1")
for module in "${module_order[@]}"; do
	echo "$module ${module_params[$module]:-}"
done > "$initramfs/lib/modules/order"
(cd "$initramfs" && find . | cpio -o -H newc --quiet | gzip -9 > "$vm/initramfs.cpio.gz")

# --- disk image --------------------------------------------------------------------
root="$vm/root-$name"
rm -rf "$root"
mkdir -p "$root"/{bin,lib,usr/lib,usr/bin,usr/sbin,sbin,proc,sys,dev,tmp,run,var,opk,etc} \
	"$root"/usr/local/{bin,sbin,share/fkvm/music} "$root/mnt/Emulators" "$root/mnt/FunKey"
ln -s ../run "$root/var/run"
ln -s ../run/lock "$root/var/lock"
cp "$busybox/usr/bin/busybox" "$root/bin/busybox"
ln -s busybox "$root/bin/sh"
cp "$opk" "$root/mnt/Emulators/"
for file in "$here"/sbin/*; do
	tr -d '\r' < "$file" > "$root/usr/local/sbin/$(basename "$file")"
done
chmod 755 "$root"/usr/local/sbin/*
if [ -n "${FKVM_MENU_FONTS:-}" ]; then
	[ -f "$FKVM_MENU_FONTS/OpenSans-Bold.ttf" ] || { echo "make-vm: no OpenSans-Bold.ttf in $FKVM_MENU_FONTS" >&2; exit 1; }
	mkdir -p "$root/usr/games/menu_resources"
	cp "$FKVM_MENU_FONTS/OpenSans-Bold.ttf" "$root/usr/games/menu_resources/"
fi
"${cross}gcc" -O2 -Wall -Wextra -o "$root/usr/local/bin/fakekeys" "$here/fakekeys.c"
"${cross}strip" "$root/usr/local/bin/fakekeys"
# The music run.sh's FKVM_TONE plays in place of the OPK's (opkrun binds this folder over /opk/music).
python3 "$here/sound.py" --tone "$root/usr/local/share/fkvm/music/tone.wav" > /dev/null

for file in ${files[@]+"${files[@]}"}; do
	case "$file" in
		*/.gltronrc)
			mkdir -p "$root/mnt/FunKey/gltron"
			tr -d '\r' < "$file" > "$root/mnt/FunKey/gltron/.gltronrc" ;;
		*.sh)
			tr -d '\r' < "$file" > "$root/usr/local/bin/$(basename "$file")"
			chmod 755 "$root/usr/local/bin/$(basename "$file")" ;;
		*) echo "make-vm: don't know where to put $file" >&2; exit 1 ;;
	esac
done

# FunKey-OS's libraries, from the SDK: the C library (also the loader) and what the OPK's programs need, as on the
# console (lib/ or usr/lib/), plus ALSA's, which SDL loads when it opens the sound device.
cp -L "$sysroot/lib/libc.so" "$root/lib/libc.so"
ln -s libc.so "$root/lib/ld-musl-armhf.so.1"
opk_files="$vm/opk-$name"
rm -rf "$opk_files"
"$GFK_FUNKEY_SDK/bin/unsquashfs" -q -n -d "$opk_files" "$opk" > /dev/null
declare -A copied=([libc.so]=1)
copy_libraries() {
	local elf="$1" lib dir
	for lib in $("${cross}readelf" -d "$elf" 2> /dev/null | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p'); do
		[ -z "${copied[$lib]:-}" ] || continue
		copied[$lib]=1
		for dir in lib usr/lib; do
			if [ -e "$sysroot/$dir/$lib" ]; then
				cp -L "$sysroot/$dir/$lib" "$root/$dir/$lib"
				copy_libraries "$root/$dir/$lib"
				continue 2
			fi
		done
		[ -e "$opk_files/$lib" ] || echo "make-vm: warning: $(basename "$elf") needs $lib, which the SDK lacks" >&2
	done
}
while IFS= read -r -d '' elf; do
	copy_libraries "$elf"
done < <(find "$opk_files" -type f -print0)
if [ -e "$sysroot/usr/lib/libasound.so.2" ]; then
	cp -L "$sysroot/usr/lib/libasound.so.2" "$root/usr/lib/"
	mkdir -p "$root/usr/share"
	cp -R "$sysroot/usr/share/alsa" "$root/usr/share/"
	# FunKey-OS's ALSA default device: both channels added into the right one.
	tr -d '\r' < "$here/etc/asound.conf" > "$root/etc/asound.conf"
	"${cross}gcc" -O2 -Wall -Wextra -o "$root/usr/local/bin/sndfwd" "$here/sndfwd.c" -lasound
	"${cross}strip" "$root/usr/local/bin/sndfwd"
else
	echo "make-vm: warning: the SDK has no ALSA library: the VM will have no sound" >&2
fi
rm -rf "$opk_files"

# Room for ext4's own structures and for what the runs write (settings, logs).
size_mb=$(( $(du -sm "$root" | cut -f1) * 110 / 100 + 64 ))
rm -f "$vm/disk-$name.img"
truncate -s "${size_mb}M" "$vm/disk-$name.img"
mkfs.ext4 -q -O ^metadata_csum,^64bit -L fkvm -d "$root" "$vm/disk-$name.img"
rm -rf "$root"
echo "built $vm/disk-$name.img (${size_mb} MB, OPK $(basename "$opk")), kernel $kver"
