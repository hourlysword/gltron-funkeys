# M5: fit for the screen, and polish

2026-11-23, the play test 2026-11-24. The game's menus and its HUD are laid out for 240×240, two players have two
layouts to choose from, the Menu button opens the FunKey menu, a power-off brings the game back at the next boot,
and the icons, the README and the kit and release scripts are made. Two pieces were written side by side, the
game's side (patches 0021 to 0029) and the console layer's, and merged.

**Result: done.** A round holds 60 pictures a second on the console with one player and with two, and my play
test of the installed build confirmed what only the console can show: all the text is readable on the real
screen, the side-by-side layout plays well, VOLUME and BRIGHTNESS work from the FunKey menu, and a power-off in
the middle of a round followed by switching on again brings the game back at its title.

## The game's menus and HUD: patches 0021 to 0029

| Patch | What |
|---|---|
| 0021 | Text is drawn from copies of upstream's fonts reduced to the size it is drawn at, pixel for pixel |
| 0022 | The menus fill the screen under the logo, at the largest size that fits, trimmed and with shorter labels |
| 0023 | Left and Right step a list's value back and forward; A or Start steps forward |
| 0024 | Quit ends the program at once on the console; the credits are an item of the main menu |
| 0025 | The key menu shows the FunKey's buttons and binds them, for one player and for two |
| 0026 | The HUD: score, frames a second, map, messages, pause and round results, each placed for the screen |
| 0027 | Two players: one view above the other, or side by side |
| 0028 | A cycle's trail never outgrows its array |
| 0029 | The frames-a-second counter counts while it is hidden |

* **The font.** Upstream draws text from 32-pixel cells scaled down with bilinear sampling. At 8 to 16 pixels that
  broke the menu font's dotted fill and the HUD font's two-pixel strokes. Each size now gets a copy of the font
  page made once, every pixel the average of the texels it covers, drawn at whole pixels with nearest sampling: the
  game keeps its two fonts and its colours. Making a copy costs about 9 million instructions, one frame's hitch the
  first time a size appears (estimated at 10 to 15 ms on the console, not measured there).
* **Sizes at 240×240.** Glyph heights: 14 pixels in the main, Game and Buttons menus, 11 in Players, One Player and
  Audio, 10.5 in Play Settings and Video, 9.6 in Game Rules and Two Players, 8.75 in the key prompt. HUD lines are
  16 pixels with 8-pixel glyphs, the score 10-pixel digits. After M2 the smallest menus were 4 and 5 pixels.
* **Trimmed.** Gone: Configure Joystick, Screen Options, the art pack and song choices (one of each ships), the
  mipmap filter and the shadow type (neither does anything here), the mouse camera, and Viewports, which Split
  replaces. Detail Options is part of Video. PC builds get the same menus, with PC key names.
* **The HUD.** The score at the top left, the frames a second under it when switched on ("60 FPS", the average of
  the frames that ran), the map at the top right and smaller (a quarter of the view's shorter side by default: 60
  pixels, where upstream's was 79 over the bottom corner), messages at the bottom left, the pause and the round's
  result on a dark band across the middle. On the console the band names the buttons: "Start: play", "Fn: menu".
* **Two players.** Play Settings > Split: side by side, 120×240 each and player 1 on the left (the console's
  default since 2026-11-28, after my play test), or one above the other, 240×120 each and player 1 on top (a PC
  build's default), with a two-pixel line between. The views fill
  the screen; upstream's were 225×115 with a border. Side by side keeps the square view's 105 degrees up and down;
  one above the other keeps 105 degrees across and shows a band of the square view a little above its middle, so
  that the player's own cycle and the horizon are both in it.
* **Buttons.** The Buttons menu has One Player and Two Players, the console's two layouts. Picking an action and
  pressing a button binds it; a button already bound in that layout swaps with it. Start, and X with one player,
  are refused with a message; Fn leaves the prompt. With two players X is free to bind.
* **A trail's bound.** A cycle whose trail holds 999 segments goes on straight when it turns. The computer players
  turn 13 to 47 times a round.

## The console layer

* **The FunKey menu** (`menu.c`, `text.c`): VOLUME, BRIGHTNESS, SHOW FPS, EXIT GAME, with the look and the handling
  of the menus of FunKey-OS's own emulators. It is a screen of the game's main loop, put in front of whatever was
  there, so the power button, the stop signals and scripted keys go on working while it is open.
  * In a round the Menu button pauses the round first, as Start does, and the menu opens over the pause screen;
    closed, the round waits there for Start.
  * VOLUME and BRIGHTNESS go through FunKey-OS's `volume` and `brightness` commands in steps of 10. SHOW FPS
    switches the game's own setting. EXIT GAME asks "Are you sure ?", then writes the settings and ends the program.
  * The speaker's amplifier is off and the mixer paused while the menu is open.
  * The text is drawn with stb_truetype from the firmware's own menu font, Open Sans Bold in
    `/usr/games/menu_resources`, which the program reads there and does not carry; where the file is missing (a PC,
    the test VM without it) a font built into the program is used.
  * No OVERCLOCK item: the game holds 60 at the console's normal clock.
* **Instant Play** (`fkos.c`, `opk/gltron.sh`): at a power-off the game hands over to `instant_play save
  /opk/gltron.sh`, the launcher next to the program, which records the relaunch for the next boot and powers off.
  The launcher now copes with what a boot gives it (no HOME, another working folder) and records the game's PID
  only once the launcher's own has been recorded and the process runs the game, since FunKey-OS takes the folder to
  relaunch from with the PID.
* **A power-off during loading:** until the main loop's first turn the signal thread powers off at once, with
  Instant Play recorded. It used to wait for the 2 s watchdog.
* **The watchdog and the settings file,** a fault since M3 that a very slow run of the test VM exposed: the watchdog
  could power off while the main loop, late, had just opened the settings file, leaving it empty. The main loop
  now asks first and leaves the file alone if the watchdog has the power-off, and the watchdog waits up to 0.5 s
  for a write that is under way.
* **Priority.** On a FunKey the game runs at nice -10 from its start (below).

## The long frames were FunKey-OS's

After M4 the worst frames of a timed round were 24 to 31 ms with one view and 35 to 43 with two, against means of
11 and 15. Counting what each frame draws did not explain it: the heaviest frame is 1.4 times the average one.
Nor was it the sound: with the music off the two-view round's worst frames were 35 ms, with all sound off 30 to
35.

It is FunKey-OS's battery check, a shell script that runs half a dozen programs every 2 seconds, and at the same
priority as the game takes the CPU from it for 15 to 20 ms at a time. With the game's threads at nice -10 the
script gets its turn in slices between frames. The same two-view round, all sound off: worst frames of 30 to 36 ms
before, 23 to 30 after.

## On the console

1008 MHz, the OPK started as the menu starts it, on the screen, music and effects on.

The timedemo, as fast as it goes:

| | M4 | M5 |
|---|---|---|
| One view | 11.2 ms, 89 a second | 10.9 and 11.4 ms in two runs, 88 to 92 a second |
| Two views, one above the other | 15.4 ms (225×115 views) | 15.0 ms, 67 a second (240×120 views) |
| Two views, side by side | | 15.0 ms, 67 a second |
| Worst frames, one view | 24 to 31 ms | 20 to 24 ms |
| Worst frames, two views | 35 to 43 ms | 25 to 30 ms one above the other; 22 to 34 side by side |

A round played by script at the game's own pace (`scripts/measure/play-funkey.txt`), the 5 s windows of the round
itself:

| | Pictures a second | Frame, mean | Worst frame without a screenshot in the window |
|---|---|---|---|
| One player | 59 to 60 | 8 to 13 ms | 11 to 15 ms |
| Two players, one above the other | 59 to 60 | 9 to 15 ms | 12 to 24 ms |
| Two players, side by side | 59 to 60 | 10 to 16 ms | 13 to 24 ms |

* **The FunKey menu,** driven by scripted buttons: it opens over a round paused at game time 3.000 s and closes
  with the round still there, draws with the firmware's Open Sans, reads the console's volume and brightness,
  switches SHOW FPS on, asks before EXIT GAME, and the game ends with status 0 and the setting written. The volume
  and the brightness were not changed by the test.
* **The power-off's path,** with stand-ins for `powerdown` and `instant_play` so that the console stayed on: the
  signal taken over in 33 ms, the settings written in 3.3 ms, the hand-over to `instant_play save /opk/gltron.sh`
  37 ms after the signal. FunKey-OS's `opkrun` does write `/mnt/last_opk`, which the next boot mounts, and the
  folder it relaunches from is `/opk`.
* **Loading** takes 2.1 s to the main loop's first turn.
* **Memory:** 23.0 to 23.3 MB resident, 1.1 to 1.4 MB more than M4: the font copies and the menu's font.
* **The same game:** the timed rounds on the console print `41719ceb`.

## Icons, README, scripts

* **The icons** are made from the game itself (`opk/make-icons.sh`, `make-icons.py`): frame 81 of the game's own
  demo, the first cycle seen from its front with its trail behind it, drawn by `softgl` at 1440×1440. The 32×32
  icon for GMenu2X is a square of the scene. The 60×60 picture for RetroFE is the cycle and its trail cut out: the
  frame is drawn twice more without sky, floor and walls, on black and on white, and where the two differ is
  transparent.
* **README.md,** from the baseline's skeleton, with its "How it's made" section. The badge lines wait for the first
  release.
* **`scripts/funkey/make-kit.sh`** (a kit for testers) and **`make-release.sh <version>`** (the players' zip: the
  OPK and its picture in `Native games`). The release script refuses an OPK built from changes that no commit
  holds; that refusal is tested, the zip it makes on a clean build is not yet.

## Checked

* **State hashes** `46c87f43` and `41719ceb` on the PC with OpenGL, on the PC with `softgl`, with the console's
  maths, on the console build under QEMU, and the second on the console.
* **Instructions per frame** under QEMU with the menus and HUD patches, against M4 measured the same way: in play
  4.46 million before and 4.37 after, upstream's demo 5.87 and 5.77, two views 5.68 and 5.69 (the views are 11%
  larger). The layer's own work each turn with the FunKey menu closed is about 35 instructions.
* **Nothing on the generic span function** with the console's settings: in play, the demo, two views in both
  layouts, the menus, with the frames a second on. "Trails: see-through", off by default, puts the trails there:
  about 1,000 pixels a frame.
* **Against real OpenGL** at the same settings: 2.0% of the pixels of a round differ by more than 16 of 255 with
  one view, 2.9% with two, 0.1% to 1.0% in the menus (the active item's colour pulses with time; the text is the
  same).
* **The test VM** (`scripts/vm/test.sh`): 89 checks where M3 had 28, all passing on the final OPK. The new ones:
  the FunKey menu in a round (the pause, `volume set 60` and `brightness set 40` reaching FunKey-OS's commands,
  the amplifier off and the sound silent while it is open, the game's clock standing still, SHOW FPS, the question
  before EXIT GAME, the settings written); the power button with the menu open, then a second boot of the VM on
  the same card, where `instant_play load` brings the game back at its title; the power button during loading
  (powered off about 90 ms after the signal, nothing written); the game's threads at nice -10. The first run on the
  merged build failed one check, which is what patch 0029 answers: a counter switched on in a paused round showed
  nothing.
* **The program** is 1,310 KB of code (1,268 after M4), still linked against the console's SDL 1.2 and C library
  only; the OPK is 2.6 MB.
* **Scripts that ran to their end:** the menu tours with PC keys and with the FunKey's buttons
  (`scripts/measure/tour-menus.txt`, `tour-funkey.txt`), Left and Right, Quit, the credits, rebinding with its
  refusals, a round to its end, on the PC and the last ones on the console build under QEMU.

## My play test

2026-11-24, the M5 build installed in Native games, started from the menu:

* **The text** is all readable on the console's screen now.
* **Two players side by side** works well. It became the console's default for two players afterwards
  (2026-11-28); one above the other stays in the game's menu.
* **The FunKey menu's** VOLUME and BRIGHTNESS work.
* **A power-off in the middle of a round,** then switching on again: the game came back at its title, as Instant
  Play should have it.

## Not done, and left

* **A power-off during loading** has not been tried on the console: in the test VM only.
* **The hitch when a text size first appears** was not looked for on the console.
* **The default arena size:** mine to pick.
* **Not exercised by any test:** a held button repeating in the FunKey menu, the FunKey menu over the credits or
  the key prompt.
* **A settings file from an earlier build** keeps its map size, 0.333, which the menu now calls "medium".
* **`softgl`** is as M4 left it; its unit tests were not run again.
* **The release script's zip** has not been made on a clean build yet (above).
* **Profile-guided optimisation and the 1296 MHz clock** stay undone: nothing needs them.
