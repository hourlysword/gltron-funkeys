# M2: a picture, on the PC first

2026-11-22. `softgl` now draws. This is what it draws compared with real OpenGL, what a drawn frame costs on the
console before anything is tuned, what the menus and the HUD look like at 240×240, and three upstream bugs found on
the way.

**Result: go on to M3.** The picture is right: the same scene as the PC's OpenGL, with four small classes of
difference that are listed below. It is not fast yet, and was not meant to be: one function draws every kind of
pixel. A frame in play costs 79 ms on the console as written, and 83% of the instructions are in that one function.
M4 replaces it with functions made for the few kinds of pixel this game has.

## What was built

* **The back end of `softgl`** (`src/softgl/raster.c`, `span.c`), in portable C:
  * triangles with the exact top-left fill rule: vertices snapped to 1/256 pixel, edges walked in integer
    arithmetic, so two triangles that share an edge touch each of its pixels once;
  * an RGB565 colour buffer and a 16-bit depth buffer, the test always "less" (the game never changes it);
  * perspective-correct texture coordinates, fog and (where it matters) colour, divided exactly every 8 pixels and
    stepped linearly in between;
  * textures sampled nearest or bilinear as the game asks, the mipmap level chosen for each row of a triangle;
  * the three blend pairs the game uses, the three texture environments, fog, polygon offset;
  * lines and points, one pixel wide; `glReadPixels`, which the game's screenshots use.
* **Lighting** as OpenGL defines it, per vertex, and only for triangles that are known to cover a pixel.
* **One span function for every pipeline** (`sgl_span_generic`), and beside it the frame for specialised ones: a
  function is chosen per draw state, and `SOFTGL_CHECK_SPANS=1` draws every span of a specialised function with
  the generic one as well and compares them to the bit. One specialised function exists as an example.
* **Unit tests:** 174 checks, on the PC and cross-compiled under QEMU.
* **Tools:** `scripts/measure/compare-shots.py` (two folders of screenshots compared at RGB565 precision, with
  difference sheets), `play-script.sh` with patch 0007 (timed key presses from a file, for walking the menus),
  `armprof.sh` (ARM instructions per frame and per function under QEMU).

## The picture against real OpenGL

Screenshots of the timedemo at the same frames from `host-gl` (Mesa) and `host-soft`, 240×240, both reduced to
RGB565 first. The share of pixels that differ by more than 16 of 255 in any channel and, in brackets, the mean
difference per channel (of 255):

| Case | The game's default filtering | Nearest filtering (`softwareRendering`) |
|---|---|---|
| Upstream's demo, 7 frames | 4.8% (2.3) | 2.7% (1.5) |
| In play, 14 frames | 3.7% (2.2) | 2.1% (1.3) |
| Two views, 7 frames | 7.5% (3.6) | 4.7% (2.7) |
| The line floor instead of the textured one, 7 frames | 3.4% (1.6) | 2.7% (1.4) |
| The menus, 11 screens | 0.14% | |

Nothing is missing, misplaced or in the wrong colour, and depth order, texture orientation and lighting match. What
is left:

1. **Lines are not antialiased.** The game asks for smooth lines on the trail tops, the recognizer's outline and the
   crash rays; `softgl` draws them one pixel wide and hard.
2. **The mipmap level is chosen per row, not per pixel,** and never blended between two levels. On the floor the
   far grid lines fade at slightly different rows. (Choosing once per triangle, the first version, left them sharp
   and sparkling into the distance: 10% of the pixels in play instead of 3.7%. The per-row choice costs one
   logarithm per row.)
3. **Minified wall art at grazing angles** picks neighbouring texels.
4. **Blending in 16 bits:** the map's background over the scene is off by one step of a 5-bit channel. Under the
   threshold, visible only when the difference is amplified.

Deliberate differences from OpenGL, all invisible in this game or chosen for speed: 8-bit colour arithmetic; no
destination alpha; no dithering; 16-bit depth; perspective correction every 8 pixels; points are squares; the
border colour of a clamped texture is transparent black; stencil operations are accepted and not applied (the
game's stencil shadows are off by default).

## The same game on every machine, now

M1 left one thing open: under QEMU the console build played upstream's form of the demo differently from the PC.
It was not the emulator. Valgrind on the PC build found the cause in upstream's code: the time of each computer
player's last turn is read before it is ever set, so with whatever `malloc()` returned, the same seed could play
two different games. On the PC and on the console that memory happened to give the same game (it was most likely
zero); under QEMU it did not, and the game changed with every build. Patch 0008 fixes it, with the other fields
found the same way:

| Patch | What was wrong |
|---|---|
| 0008 | Per-player data read before it was set: the computer players' last-turn time (which changes the game), the cycles' last-turn time (the model's lean, the cockpit view, the camera), the wheel animation's state, and who is playing (read one step too early at the start of every round). All allocated zeroed now, and reset each round. |
| 0009 | The screenshot's file was never closed, so a screenshot could be cut short when the program ended badly. |
| 0010 | The program ended with the sound device open: the mixer's thread could run while the program was taken down, and about one PC run in eight crashed on the way out. The sound is shut down first now: 0 of 40 runs. |

With these, the state hashes (`46c87f43` for upstream's demo, `41719ceb` in play) are the same on the PC with
OpenGL, on the PC with `softgl`, on the console build under QEMU and on the console itself, with drawing on. And
the console build's pictures under QEMU are the PC build's to the bit: 14 frames of the round in play, no pixel
different.

## What a drawn frame costs

On the console at 1008 MHz, started over SSH with SDL's dummy video and sound drivers, CPU time of the game's own
thread:

| Run | Frames | CPU | Per frame |
|---|---|---|---|
| In play, drawn | 1,420 | 111.5 s | 78.5 ms |
| In play, everything but the pixels (`SOFTGL_DRAW=0`) | 1,420 | 22.3 s | 15.7 ms |
| Upstream's demo, drawn | 378 | 33.5 s | 88.6 ms |
| Upstream's demo, everything but the pixels | 378 | 8.8 s | 23.3 ms |

So the pixels cost 63 ms a frame in play: 0.47 µs, about 470 clock cycles, for each of 134,000 pixels. With music
and effects on, the same run used 3.1 s more on the game's thread and 0.8 s on the mixer's in 127 s of real time,
which is M1's figure for the sound.

Where the instructions go, counted under QEMU (millions per frame; the first 300 frames in play, the whole of
upstream's demo):

| | In play | Upstream's demo |
|---|---|---|
| The whole frame | 51.0 | 58.0 |
| `sgl_span_generic`, the one pixel function | 42.2 (83%) | 43.7 (75%) |
| Triangle set-up and the walk down its rows | 2.9 | 4.3 |
| Vertices: transform, assembly, clipping, lighting | 2.9 | 5.4 |
| Everything else: the game, Lua, the sound | 3.0 | 4.6 |
| The frame with nothing drawn | 6.8 | 11.2 |
| The frame with nearest filtering | 27.3 | |

* **The pixel function is 320 instructions a pixel** with bilinear filtering and 140 with nearest. It asks, for
  every pixel, every question a pipeline can raise. A function made for one kind of pixel needs a tenth of that or
  less, going by my other FunKey S projects.
* **The console spends 1.5 cycles per instruction** on this code (89 million cycles for 58 million instructions in
  upstream's demo): memory, mostly.
* **Everything but the pixels grew from 8.0 ms in M1 to 15.7 ms:** the exact edge walk with its 64-bit divisions,
  the real lighting, and library calls to `floorf` are new. All of it is first-version code.
* **M1's estimate for the pixels was 14 ms.** It priced the counts with costs measured on specialised functions.
  The counts were right; the generic function is 4.5 times dearer than that.

Which pixels (per frame, in play; the screen has 57,600):

| Kind | Pixels | Notes |
|---|---|---|
| Sky | 57,560 | Six faces, each texture one flat colour. No depth test. |
| Floor | 48,600 | Drawn over the sky with no depth test, blended by the game though no texel is transparent: `softgl` already treats it as opaque. |
| Walls | 8,950 | Opaque, depth-tested. |
| Map background | 6,240 | Blended. |
| Trails, cycles, shadows, effects, text, lines | 12,700 | 18 more states, none over 3,300 pixels on average. |

Only 12% of the pixels are depth-tested, and 93% of those pass: there is almost no hidden-surface work to save.
About a third of all the pixels drawn are sky that the floor then covers.

## The frame today, and what M4 has to do

| Part, in play, 1008 MHz | M1 | Now | After M4 (aim) |
|---|---|---|---|
| Logic | 0.8 ms | 0.8 ms | 0.8 ms |
| Sound | 0.6 ms | 0.6 ms | 0.6 ms |
| Geometry | 7.2 ms | 14.9 ms | 6 ms |
| Pixels | 14 ms (estimate) | 62.8 ms | 8 ms |
| Present | 1–2 ms | 1–2 ms (M3 measures it) | 1–2 ms |
| **Frame** | about 24 ms | **about 81 ms: 12 pictures a second** | about 17 ms |

30 pictures a second needs the frame 2.4 times faster, 60 needs 4.8 times. In the order the numbers give:

1. **Span functions for the four big kinds of pixel:** the sky (a flat fill once the texture is seen to be one
   colour), the floor (opaque texture, no depth), the walls (opaque texture, depth test and write), flat blended
   fills (the map background, shadows). Then the trail decal and the lit, untextured models. Each is checked
   against the generic function to the bit.
2. **The sky not drawn where the floor covers it,** or drawn as part of the clear.
3. **Bilinear or nearest:** nearest halves the pixel cost in the generic function. To be decided on the console's
   own screen, where 240 pixels may not show the difference.
4. **Triangle set-up:** the 64-bit divisions and the `floorf` calls replaced; the per-row set-up made incremental.
5. **Fewer vertices:** in play 40% of the triangles are outside the view, 26% face away and 18% touch no pixel;
   15% are drawn, and all of them are transformed first. Whole models rejected by their bounding box, the detail
   levels for a 240-pixel screen, vertices shared within a model.
6. **The crash effects,** which make the worst frames (M1).

## Menus and HUD at 240×240

Every menu and a round in play, walked with scripted keys (`scripts/measure/tour-menus.txt`) on the reference build
and on `softgl`; the two draw the same. What has to change (M5):

| Screen | At 240×240 | To do |
|---|---|---|
| Main menu | About 12-pixel text: readable | Nothing |
| Game menu (7 items) | About 8 pixels: borderline | Fewer items (Configure Joystick goes), larger text |
| Game Settings, Configure Players | About 7 pixels: borderline | The same |
| Game Rules (a label and a value per line) | About 5 pixels: not readable | Shorter labels, or the value on its own line |
| Video > Details (9 lines), Audio (5 lines, a long song name) | About 4 pixels: not readable | Trim to what matters on the console; new layout |
| Video > Screen Options (resolution, window mode), Game > Configure Joystick | Meaningless here | Remove |
| Configure Keys | Readable, but shows PC key names | The FunKey's button names; the menu reworked for the stretch goal of rebinding |
| In play: the 2D map | A 79×79 box, a ninth of the screen, over the bottom-left corner | Smaller, or off by default with a button to show it |
| In play: the score | A 32-pixel digit in the bottom-left corner, over the map's corner | Smaller, and clear of the map |
| In play: "GAME IS PAUSED" and the other messages | Run underneath the map | Moved clear of it |

The computer players' status line and the console text did not appear in the frames captured; they are to be
looked at in M5 with the rest.

## Left open

* The picture has only been seen in screenshots. M3 puts it on the console's screen.
* With the PC's SDL 1.2 compatibility library a crash at exit can still be provoked under valgrind, inside that
  library's own sound thread. Not seen in 40 normal runs, and the console has the real SDL 1.2.
* The art pack's script switches the textured floor back on after the settings file is read, so the line floor
  cannot be chosen from the settings (nor with upstream's own key for it). It only matters if M4 wants the line
  floor as a cheaper option.
* `src/funkey/video_system.c` copies the picture straight to an RGB565 surface; its path for any other surface
  format has not been run.
