#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Report what the test VM's sound card played (run.sh records it to a WAV file), or write the VM's test tone.

usage: scripts/vm/sound.py <run.wav>
       scripts/vm/sound.py --tone <tone.wav>

The first form prints the loudness (RMS, and the peak in brackets) of each channel for every second that isn't
silent, then each channel's peak over the whole recording, and the right channel's level: the commonest size of
its samples that aren't silent. For the test tone, a square wave, that level is the wave's amplitude as it reached
the speaker; for the game's own music it means little. Last, the silences of 3 s or more between the first second
with sound and the last one ("sound: silences: 28-40 s (13 s), ..."): the game's music has none of its own, so they
are the times the game stopped its sound (the FunKey menu open, say).

--tone writes the test tone, which make-vm.sh puts in the VM and run.sh's FKVM_TONE makes the game play as its
music: a square wave of TONE_AMPLITUDE at 441 Hz on the left channel only, 10 s long (the game loops its music),
16-bit stereo at 22050 Hz. That is the rate GLtron's mixer asks for and gets (the VM's sound takes the program's
rate, as the console's codec does: sndfwd.c), so SDL_sound plays the tone as it is. Converted to another rate it
would not be: SDL_sound doubles a stereo sound's rate sample by sample, not frame by frame, which leaves every other
frame of the left-only tone silent and puts the left channel's samples on both channels of the others.

What should reach the speaker: the game mixes its music at its music volume (SDL_MixAudio scales a sample by
int(volume * 128) / 128), the console layer writes (L+R)/2 to the right channel and nothing to the left, and
FunKey-OS's /etc/asound.conf adds both channels into the right one, the speaker's, and leaves the left one silent.
So the left channel is silent and the right one carries TONE_AMPLITUDE * int(volume * 128) / 128 / 2: 4000 at the
game's default volume, 0.5. A game that writes plain stereo gives twice that (L+R), which clips with loud sound.

Adapted from my other FunKey S projects.
"""
import collections
import math
import struct
import sys
import wave

TONE_AMPLITUDE = 16000
TONE_RATE = 22050
TONE_PERIOD = 50  # samples: 441 Hz at 22050 Hz
TONE_SECONDS = 10


def write_tone(path):
    half = TONE_PERIOD // 2
    frames = bytearray()
    for i in range(TONE_RATE * TONE_SECONDS):
        frames += struct.pack("<hh", TONE_AMPLITUDE if i % TONE_PERIOD < half else -TONE_AMPLITUDE, 0)
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(TONE_RATE)
        w.writeframes(bytes(frames))
    print(f"tone: {path}: {TONE_RATE // TONE_PERIOD} Hz square wave of {TONE_AMPLITUDE} on the left channel, "
          f"{TONE_SECONDS} s at {TONE_RATE} Hz")


def report(path):
    with wave.open(path) as w:
        channels, width, rate, frames = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        data = w.readframes(frames)
    if channels != 2 or width != 2:
        raise SystemExit(f"sound: {channels} channel(s) of {8 * width} bits: expected 16-bit stereo")
    loud = []
    loud_seconds = []
    peaks = [0, 0]
    sizes = collections.Counter()
    for second in range(math.ceil(frames / rate)):
        chunk = data[second * rate * 4 : (second + 1) * rate * 4]
        samples = struct.unpack(f"<{len(chunk) // 2}h", chunk)
        rms = [math.sqrt(sum(v * v for v in samples[c::2]) / max(1, len(samples) // 2)) for c in (0, 1)]
        peak = [max((abs(v) for v in samples[c::2]), default=0) for c in (0, 1)]
        peaks = [max(p, q) for p, q in zip(peaks, peak)]
        sizes.update(abs(v) for v in samples[1::2] if v != 0)
        if rms[0] >= 10 or rms[1] >= 10:
            loud.append(f"{second} s: left {rms[0]:.0f} ({peak[0]}), right {rms[1]:.0f} ({peak[1]})")
            loud_seconds.append(second)
    print(f"sound: {frames / rate:.1f} s at {rate} Hz; RMS (peak) of the seconds that aren't silent: "
          + ("; ".join(loud) if loud else "none"))
    print(f"sound: peaks: left {peaks[0]}, right {peaks[1]}")
    if sizes:
        level, count = sizes.most_common(1)[0]
        print(f"sound: right level: {level} ({100 * count / sum(sizes.values()):.0f}% of its sound)")
    else:
        print("sound: right level: silent")
    silences = [(a + 1, b - 1) for a, b in zip(loud_seconds, loud_seconds[1:]) if b - a - 1 >= 3]
    print("sound: silences: " + (", ".join(f"{a}-{b} s ({b - a + 1} s)" for a, b in silences) or "none"))


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--tone":
        write_tone(sys.argv[2])
    elif len(sys.argv) == 2:
        report(sys.argv[1])
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
