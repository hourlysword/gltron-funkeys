# M3: on the console

2026-11-22, the play test 2026-11-23. The game runs on the FunKey S from its OPK: the picture on the screen, the
buttons, sound on the speaker, quitting and power-off with the settings written, a log. This is what was built,
what the test VM and the console showed, and what my first play test found.

**Result: done, slow as expected.** A round plays at 21 to 30 pictures a second with textures sampled at their
nearest texel, which is the console's default, and at 13 to 17 with the game's own bilinear filtering. The speed
is M4's job; everything else M3 asked for is in place, and the play test confirmed the buttons, the speaker, two
players and the power button on the console itself.

## What was built

* **The console layer**, `src/funkey/` (1,700 lines of C and a Lua file), linked into the builds that draw with
  `softgl`:
  * **Screen** (`video_system.c`): SDL 1.2's fbcon driver, 240×240×16 as a hardware surface, which is the
    framebuffer's first page. A finished picture is copied into it and handed to the display driver with
    `FBIOPAN_DISPLAY` once; the display's SPI controller is kept powered meanwhile. At most about 60 pictures a
    second, the rest of the time slept, except in the timedemo.
  * **Buttons** (`keys.c`): each screen gets the keys it understands. In the menus the D-pad moves and changes, A
    or Start confirms, B or Fn goes back. In play Start pauses, Fn opens the game's menu, X changes the camera, and
    the other buttons are matched against upstream's own key bindings, so they can be rebound from the game's key
    menu. Two layouts, one player alone or players 1 and 2 sharing the console, swapped when a round needs the
    other. Menu does nothing yet (M5).
  * **Sound** (`sound.c`): a last stage after the game's mixer writes (L+R)/2 to the right channel, the speaker's,
    and silence to the left. The amplifier is switched on at start.
  * **Power-off and quitting** (`fkos.c`, `layer.c`): a signal thread takes FunKey-OS's power-off signal, cancels
    the scheduled power-off, lets the main loop write the settings, and runs `powerdown now`; a watchdog powers off
    after 2 s whatever happens. SIGTERM, a closed window and a test script's end write the settings and quit.
    Upstream wrote its settings only when Quit was chosen in the menu.
  * **Defaults** (`defaults.lua`, built into the program): what a fresh install starts with: 240×240, the button
    layouts, one human and three computer players, the camera behind the cycle, sound on, nearest filtering.
  * **Log:** what the layer found at start, a line every 5 s (pictures, frame and present times, memory, what the
    mixer met), the signal on a crash.
  * `GLTRON_FUNKEY=1` switches the console's behaviour on in a PC build, so the buttons, the sound stage and the
    power-off can be tested there.
* **Upstream patches 0011 to 0014:**

  | Patch | What |
  |---|---|
  | 0011 | A bug: saving the settings twice in one session wrote every table as its name alone, and the next start had lost all key bindings. |
  | 0012 | The mixer printed from the sound device's thread (clamped doppler shifts, clipped samples, the music's buffer). It counts them now, and the log line reports the counts. |
  | 0013 | The mixer ignored the rate the sound device opened with: at another rate the sound would have played at the wrong speed. It runs at the device's rate now. |
  | 0014 | The hooks for the console layer, compiled only into the builds that have it: start and settings, buttons, the sound's last stage, the ways out. |

* **The OPK** (`scripts/funkey/make-opk.sh`, `opk/`): the program, its launcher `gltron.sh`, the game's data, the
  icon, the desktop entry, the licence notices (`scripts/funkey/licenses.sh`) and a version line: 2.5 MB. The
  launcher keeps the settings and `logs/launch.log` in `FunKey/gltron`, records the game's PID for the power-off,
  and turns the way the game ended into a message on the screen when it ended badly.
* **The test VM** (`scripts/vm/`): QEMU with one Cortex-A7, a 240×240 framebuffer, the console's libraries and
  ALSA configuration, and stand-ins for FunKey-OS's button daemon and commands. `scripts/vm/test.sh` builds it
  from the OPK and runs it three times.
* **On the console** (`scripts/device/play.sh`): the OPK started with `opkrun` as the menu starts it, on the
  screen, the menu stopped for the run and put back after it, the log and the screen brought back.

## In the test VM

`scripts/vm/test.sh`, 28 checks, all passing on the final OPK:

| What | Result |
|---|---|
| Start | The OPK mounted at /opk, its desktop entry run, the game's PID recorded, the title menu on the framebuffer |
| Buttons | Down and Up move the menu's highlight, A opens the Game menu, A starts a round, Start sets it running |
| Sound | The amplifier switched on; a test tone on the left channel only comes out on the right channel only, at 3,999 for an expected 4,000: (L+R)/2, not L+R |
| Power button in a round | The game takes the power-off over, the settings go from none to complete, `powerdown now` 0.4 to 0.5 s after the button with nothing left open for writing on the card |
| SIGTERM | The game quits with status 0 and the settings are complete |
| Log | `launch.log` has the layer's lines |

The test found one fault, fixed: `powerdown handle` was started with the game's log as its output and could still
hold it open when `powerdown now` remounts the card read-only. Its output goes nowhere now. By hand: with the main
loop made to hang, the watchdog powers off 2.2 s after the button.

The VM's framebuffer is 32-bit, so the hardware-surface path and `FBIOPAN_DISPLAY` do not run there; the console
runs below cover them. The test's timeline is fixed and needs `GFK_VM_DELAY` on a busy PC.

## On the console

At 1008 MHz, started with `opkrun`, on the screen, music and effects on.

The timedemo (as fast as it goes; the state hashes are the PC's, `46c87f43` and `41719ceb`):

| Run | Frames | Time | Per frame | Pictures a second |
|---|---|---|---|---|
| Upstream's demo, bilinear | 378 | 33.1 s | 87.5 ms | 11.4 |
| In play, bilinear | 1,420 | 110.5 s | 77.8 ms | 12.9 |
| In play, nearest | 1,420 | 64.3 s | 45.3 ms | 22.1 |

A round played by script with the FunKey's buttons at the game's own pace (`scripts/measure/play-funkey.txt`):
menus, a round with turns, a glance, a boost and a camera change, pause and resume, the game's menu and back.

| | Title menu | In the round | Worst frame after loading |
|---|---|---|---|
| Bilinear | 22 a second | 13 to 17 a second | 165 ms |
| Nearest (the default now) | 21 to 25 | 21 to 30 | 100 ms |

* **The screen works as planned:** a hardware surface, 240×720 virtual, pictures handed over with the pan. Copying
  and handing over a picture takes 1.0 to 1.3 ms.
* **The sound device took 22,050 Hz, 16-bit stereo,** what the game asks for, so nothing is converted. The sound
  thread used 1.1 to 1.8 s of CPU in 64 to 110 s: under 2%.
* **Memory:** 21.5 MB resident, with 48 MB available before the start.
* **Quitting:** SIGTERM and the script's end write the settings in 3 to 5 ms and end with status 0. The console is
  left as it was found: the menu back, the amplifier and the SPI power setting as before.
* **Loading** shows as one frame of 1.9 s at start.

## Decided on the way

* **Nearest filtering is the console's default** (`softwareRendering` in upstream's terms): nearly twice the
  pictures a second as the renderer stands. The far floor grid looks grainier with it; on the console's own screen
  that did not bother me (the play test below), so it stays, and M4 tunes the nearest paths first.
* **Pause resumes with Start only.** Upstream resumed on any key, which on the console would be a touch of the
  D-pad.
* **The fixes in patches 0011 to 0013 apply to every build,** the PC reference too: they change no game state.

## My first play test

2026-11-23, the OPK installed in Native games and started from GMenu2X.

* **The buttons and the speaker** work as set out above.
* **Two players** on the one console, each with a view: works.
* **The power button during a round** powers the console off as it should. Until then this had only been tested in
  the VM and on the PC.
* **Nearest filtering:** the grainy far floor did not bother me on the real screen.
* **What stood out** is what M2 had already listed: text too small to read in several menus.

The logs of the play test (`FunKey/gltron/logs`), read afterwards:

* **The power button, twice:** the signal taken over in 6 and 13 ms, the main loop stopped 40 and 44 ms after it,
  the settings written in 2.9 ms, and the power-off handed to FunKey-OS 43 and 47 ms after the signal: inside its
  0.1 s even without the takeover.
* **A session of 48 minutes,** most of it waiting in a menu, paused or on the credits: never under 22 pictures a
  second in any 5 s, the worst frame at or under 60 ms in 95% of those periods, memory flat at 21.5 MB, no fault.
* **Found there:** Quit in the game's menu shows upstream's credits and waits for a button; the session sat on
  that screen for 14 minutes. On the console Quit should quit (M5).

## Left for M4 and M5

* Speed (M4): the frame is 45 ms in play with nearest filtering and 78 with bilinear, against a 33 ms target.
* The Menu button and the FunKey menu, Instant Play, and a power-off during loading, which today only the watchdog
  catches, without writing the settings (M5).
* Menus (M5, with the list in [m2-picture.md](m2-picture.md)): Left and Right change sliders but not list values,
  which A cycles; Screen Options breaks the picture until the next start and goes; Configure Joystick and the
  mouse camera go; Quit quits instead of waiting on the credits.
* The game's three sound effects are stereo, and SDL_sound doubles a stereo sound's rate wrongly. It does not
  matter while the device opens at 22,050 Hz, which the console's does.
