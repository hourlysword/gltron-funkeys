# Porting plan

Status: plan drafted and its questions answered 2026-11-22 (see the end). M0 and M1 done the same day. M0: upstream
fetched and pinned, built for the PC on real OpenGL, the timedemo running and repeatable, the OpenGL calls listed. M1
(docs/m1-measured.md): the front half of `softgl` written, counting what the game draws; the FunKey build running on
the console and playing the same game as the PC; logic 0.8 ms, sound 0.6 ms and geometry 7.2 ms a frame measured
there at 1008 MHz, rasterising estimated at 14 ms. M2 (docs/m2-picture.md), also that day: `softgl` draws, and its
picture matches the PC's OpenGL; a frame in play costs 79 ms on the console as first written (12 pictures a
second), 83% of it in the one generic pixel function that M4 replaces. 30 pictures a second needs the frame 2.4
times faster, 60 needs 4.8 times. M3 (docs/m3-on-the-console.md), also that day: the console layer, the OPK and
the test VM; the game runs on the console's screen with its buttons and sound, a round at 21 to 30 pictures a
second with nearest filtering (the default) and 13 to 17 with bilinear. My first play test, 2026-11-23: buttons,
speaker, two players and the power button all work, and nearest filtering is fine on the real screen. M4
(docs/m4-speed.md), 2026-11-23: the game sends a quarter of the vertices and the renderer has a function for each
kind of pixel; a frame in play is 11 ms on the console, 89 pictures a second in the timed round and the layer's
60 in play. M5 (docs/m5-fit-for-the-screen.md), also that day: menus and HUD laid out for 240 pixels, two layouts
for two players, the buttons rebound from the game's menu, the FunKey menu, Instant Play, the final icons, the
README and the kit and release scripts; a round holds 60 with one player and with two. My play test of the M5
build, 2026-11-24: the text is readable on the real screen, two players side by side works well, the FunKey menu's
volume and brightness work, and a power-off in a round comes back at the game's title; side by side has been
the two-player default since 2026-11-28. Next: M6.

Numbers are marked *(upstream)* when they come from GLtron's source or its packagers, *(console)* when measured on a
FunKey S in my other FunKey S projects, and *(estimate)* when they are guesses that a milestone below replaces with
a measurement.

## Goal

Play [GLtron](https://sourceforge.net/projects/gltron/) 0.70 on the [FunKey S](https://www.funkey-project.com/): one
player against three computer players, or two players sharing the console in split screen, the picture filling the
240×240 screen, with the engine sounds and the music, started from GMenu2X or RetroFE. GLtron's data is free and
ships inside the OPK, so the player copies one file and its picture and plays.

Speed target: never under 30 pictures a second at the console's own clock (1008 MHz), with 50–60 as the aim once the
renderer is tuned. If 60 cannot be held, a steady 30 is fine (my choice). M1 measures whether the aim is realistic
before the renderer is written.

## What upstream gives us

| Fact | Detail |
|---|---|
| Release | 0.70, 2003-12-14, `gltron-0.70-source.tar.gz`, 2.2 MB. Every distribution ships this version *(upstream)* |
| Later code | A 0.71 SVN trunk (last change 2011) and a 0.72 git line (SDL2, Xcode and Visual Studio projects only, iOS work unfinished, 2017). Neither has a release tarball or a known-good Linux build |
| Licence | GPL 2.0 or later for the code. The art, models, music and sounds have no licence text of their own and have been distributed as part of the GPL game since 1999 (Debian lists the whole package as GPL-2+) |
| Size | About 19,000 lines of C plus under 1,000 of C++ (the sound mixer), Lua 4.0 bundled. The drawing code is 22 files, roughly 3,500 lines, in `src/video/` |
| Libraries | SDL 1.2, OpenGL 1.x through `SDL_opengl.h` only (no GLU, no GLEW, no extensions), libpng, zlib, SDL_sound for the WAV effects and the tracker music |
| Data | 2.3 MB: `art/default` 329 KB, `data` 1.32 MB (models, three WAV effects), `music` 638 KB (one Impulse Tracker module), `scripts` 30 KB of Lua |
| Platform layer | SDL video, input and sound are already behind `nebu/`. The two calls that need a GPU context, `SDL_SetVideoMode(..., SDL_OPENGL)` and `SDL_GL_SwapBuffers`, sit in one file, `nebu/video/video_system.c` |
| Timing | Wall-clock time, physics in slices of at most 20 ms, the computer players once per slice. No frame limiter, so the frame rate is free |
| A built-in benchmark | A deterministic timedemo: fixed 20 ms steps, a fixed seed, four computer players. Its menu entry is commented out but the code is there (`src/game/timedemo.c`) |
| Models | Lightcycle at three levels of detail: 126, 431 and 1,189 triangles; recognizer 292 triangles. OBJ files, no texture coordinates, no vertices shared between triangles |
| Textures | Nothing larger than 256×256. Floor, trail and impact are 64×64, the walls 256×64, the four font pages 256×256, and the default skybox faces are 4×4 (flat colours) |

What the game asks of OpenGL, from reading the 0.70 drawing code:

* **Geometry:** immediate mode (quads, lines, line loops, points, quad strips, triangles, fans, polygons) for the
  world, the text and the effects; vertex arrays with `glDrawElements` and 16-bit indices for the models and the
  trails. No display lists.
* **Blending:** three pairs only: `SRC_ALPHA, ONE_MINUS_SRC_ALPHA` (text, logo, floor, walls, shadows, trail lines,
  optional see-through trails), `SRC_ALPHA, ONE` (halo) and `ONE, ONE` (crash spires, map trails). No alpha test.
* **Depth:** test and write mask switched often, a 16-bit buffer by default, `glPolygonOffset(1,1)` on the trails
  and the recognizer.
* **Lighting:** up to three lights, per-material colours, two-sided, on the models only.
* **Textures:** RGB8 and RGBA8, mipmaps built by the game itself, repeat and clamp, three texture environments
  (decal, modulate, replace).
* **Optional or rare:** fog (only on the untextured grid floor), stencil shadows (off by default), smooth lines,
  the recognizer's outline through `glPolygonMode`, `glReadPixels` for screenshots.

Two things upstream gets wrong for this screen:

* **The view assumes 4:3 and a width divisible by 32.** At 240×240 the stock code would draw a 224×168 view in a
  corner. The viewport table and the integer `vp_w / 32` have to change.
* **Text is sized for 640 pixels and up.** The menu's glyph size works out to about 5 pixels for its longest line,
  the message console to an unreadable strip, the score to 32 pixels. Menus and the HUD need a layout made for 240.

Earlier ports to weak or GPU-less machines, as a warning list: on a Nokia without 3D hardware the game was "very
poor"; the Pandora, Android and etnaviv ports each dropped the recognizer outline, the shockwaves, the crash spires
or the exploding model as too slow. SerenityOS runs the stock 0.70 on its own software OpenGL with three small build
patches, which says the game's OpenGL use is plain. Nobody has published a run on TinyGL or PortableGL.

## The main decision: how to draw without a GPU

The FunKey S has no GPU and its SDK has no OpenGL of any kind. Three ways to get a picture:

| Approach | For | Against |
|---|---|---|
| An existing software OpenGL (TinyGL and its forks, Mesa's old swrast) | Least new code on paper | The C TinyGL forks lack alpha blending from texture alpha, `glDrawElements`, `glOrtho` and a dozen entry points the game uses; the one fork that has them is C++ tied to ScummVM's classes; Mesa's swrast is megabytes and slow. None is tuned for this CPU, and my other FunKey S projects rejected this route for its overhead |
| Rewrite the game's drawing code against a rasteriser | Fastest possible | Touches all 22 drawing files, a large patch series, and the PC build can no longer be compared with real OpenGL |
| **A small OpenGL 1.x layer of our own, over a rasteriser from my other FunKey S projects** | The game's drawing code stays almost as upstream wrote it; the same game builds against real OpenGL on a PC for picture-by-picture comparison; the rasteriser is already tuned and measured on this console | The layer itself is new: state, matrices, immediate mode, arrays, lighting, texture upload |

**Proposed: the third.** The layer (called `softgl` here) implements exactly the calls listed above and nothing
else. A call the game makes that the layer lacks fails at link time, which keeps the list honest. Behind it:

* **Vertex stage:** float matrices, lighting per vertex, clipping against the near plane and a guard band,
  culling, with triangles that cover no pixel centre dropped before their colours are computed.
* **Rasteriser:** fixed-point spans in 8-pixel segments with a vector depth test, perspective-correct texture
  coordinates at segment ends, RGB565 colour and a 16-bit depth buffer. Two such rasterisers exist in my other
  FunKey S projects; the newer one, with span functions generated per pipeline state, is the starting point.
* **Span functions per state:** the game uses a handful of state combinations (flat, textured decal, textured
  modulate, each with or without one of three blends and depth write). Each gets a specialised span function; a
  generic one that is correct for any state covers the rest and logs once when it is hit.
* **Textures:** converted at upload to 16-bit formats; a texture with no transparent texel is marked opaque so that
  "blended" floor and wall quads take the opaque path; the mip level is chosen once per triangle, not per pixel.
* **Left out:** stencil (its menu option goes), smooth lines (ignored), trilinear filtering.

## Expected cost on the console

These were the estimates before anything was measured. M1 replaced them: see [m1-measured.md](m1-measured.md). The
logic and the sound came out smaller than guessed here, the geometry larger (7.2 ms a frame: the estimate below had
the wrong triangle counts and far too few vertices), and the pixels about as guessed.

Unit costs measured on the console at 1296 MHz with one of those rasterisers *(console)*: flat fill 21 million
pixels a second, texture times vertex colour 8.1, alpha blend 4.7; about 1.1 µs to set up a triangle and 0.5 µs per
row; 343 ns per vertex; a 240×180 clear 143 µs; memory copies 450–500 MB a second.

A frame of the default view (the camera behind the player's cycle), 57,600 pixels *(estimate)*:

| Part | Reasoning | Estimate |
|---|---|---|
| Game logic | Four cycles, 2D segment collisions, three computer players once per 20 ms | under 1 ms |
| Sound | Five looping sources resampled in float, plus the tracker music, at 22,050 Hz | 1–3 ms per frame's worth |
| Clear | Colour and depth | 0.4 ms |
| Sky | Flat colours: part of the clear, or about 25,000 flat pixels | 0–1.2 ms |
| Floor | About 30,000 textured pixels, opaque path | 3–4 ms |
| Walls, trails | About 18,000 textured pixels; see-through trails cost about double | 2–3 ms |
| Cycles and their shadows | With the levels of detail picked for this screen: about 1,700 triangles, most of them a few pixels | 2–3 ms |
| Text and HUD | A few thousand blended pixels | under 1 ms |
| Present | One 115 KB copy and a pan; the kernel's rotation of each picture takes a few percent of the CPU on top | 1–2 ms |

That sums to 11–18 ms, so 30 pictures a second with room to spare and 50–60 within reach on ordinary frames. The
display is refreshed about 59 times a second, so 60 is the ceiling. The weak points of the estimate are the sound
(float mixing and the tracker decoder have never been measured on this CPU) and frames with many small triangles,
where setup cost dominates.

## Architecture

```
        GMenu2X or RetroFE + opkrun (OPK mounted at /opk)
                         |
                         v  opk/gltron.sh (the game's folder, its log, the game's PID recorded)
 +-----------------------------------------------------------------------------+
 | gltron: upstream 0.70 + patches/gltron                                      |
 |  src/ (game, AI, menus in Lua 4.0, drawing code)      almost unchanged      |
 |  nebu/ (video, input, audio, scripting)               small patches         |
 +---------------+---------------------------+---------------------------------+
                 | gl* calls                 | SDL 1.2 events, audio, timer
                 v                           v
 +-------------------------------+  +------------------------------------------+
 | src/softgl: OpenGL 1.x subset |  | src/funkey: console layer                |
 |  state, matrices, lighting    |  |  display: SDL 1.2 surface on fb0,        |
 |  immediate mode, arrays       |  |    FBIOPAN once per picture              |
 |  clip, cull, project          |  |  keys: the FunKey's buttons              |
 |  spans (NEON), RGB565 + Z16   |  |  power-off takeover, amplifier, volume,  |
 +---------------+---------------+  |    brightness, Instant Play, logs        |
                 | 240x240 RGB565   |  the FunKey menu                         |
                 +----------------->|  sound: (L+R)/2 to the right channel     |
                                    +------------------------------------------+
 Links: libSDL-1.2.so.0 and libc.so from the console; everything else static
 (libpng, zlib, SDL_sound with its WAV and MikMod decoders, Lua, the C++ runtime),
 plus libfkm.a: the console's own maths library gets floor, ceil and round wrong.
```

## Decisions (proposed)

* **Version 0.70.** It is the release everyone ships, it is SDL 1.2 like the console, and it has a working Unix
  build. The later lines add little a 240-pixel screen can show and have no Linux build files.
* **Upstream pinned, our changes as a patch series** (the workflow of my other FunKey S projects):
  `scripts/fetch-upstream.sh` downloads the 0.70 tarball, checks its SHA-256, and unpacks it into a git work tree
  under `$GFK_WORK` in WSL; `patches/gltron/` holds the changes to upstream's files. New code that is ours alone
  (`softgl`, the console layer) is ordinary source in this repository, not patches. Debian's fixes for real bugs
  (a wrong comparison in `trail.c`, an operator-precedence bug in the camera code, type fixes) open the series,
  credited to Debian.
* **Our own build files.** Upstream's 2003 autotools setup is not worth cross-compiling. One `CMakeLists.txt` here
  lists upstream's sources from the work tree plus `src/`, with the toolchain files from my other FunKey S projects.
* **Three builds:** `host-gl` (upstream on real OpenGL, Mesa under Xvfb, for reference pictures), `host-soft` (the
  same game on `softgl`, a 240×240 window or headless screenshots) and `funkey`.
* **Toolchain:** GCC 14 `arm-linux-musleabihf` with the FunKey SDK 2.3.0 sysroot, shared with my other FunKey S
  projects under `$GFK_SHARED`. Flags `-march=armv7ve -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -mthumb -O2`
  with unused sections dropped. `-ffast-math` only inside `softgl` (NEON float compares need it), never in the
  game's own code, so the timedemo plays the same on PC and ARM.
* **Linking:** SDL 1.2 from the console, since every firmware has it for its launchers; everything else static.
  `check-elf.sh` enforces the list and refuses maths imports from the console's C library.
* **Picture:** the 3D view fills 240×240 with a square projection. No 4:3 mode: a 3D view has no fixed shape to
  preserve, so nothing is stretched.
* **One or two players (my choice).** One player against up to three computer players, or two players on the one
  console, each with a view of their own, with computer players filling the arena. Upstream already has the
  two-view layout; it needs the same fit to 240×240 as the single view. Two 240×120 views one above the other give
  the wider picture; two 120×240 views side by side put each view on its player's side of the console. Both are in
  (M5); side by side is the console's default, picked at my play test of M5, and one above the other is a choice in
  the game's menu. The three- and four-player layouts, the joystick code, the resolution menu, windowed mode and the
  screenshot keys go. The mouse camera goes; the circling, behind and cockpit cameras stay.
* **Menus and HUD remade for 240 pixels:** shorter labels, a minimum glyph height, options that do not apply
  removed. Whether upstream's 32-pixel-cell fonts stay readable when drawn at 8–12 pixels is checked in M2; the
  fallback is a pixel font drawn 1:1.
* **Sound:** the game's own mixer stays. The device's real rate is honoured (the stock code ignores what the device
  opened at, which plays at the wrong speed), the last stage writes (L+R)/2 to the right channel, the speaker's, and
  the mixer's `printf` calls leave the audio callback. Music through SDL_sound's MikMod decoder as upstream does;
  libxmp-lite is the fallback if that decoder is wrong or costly on the module.
* **Controls (my choice, 2026-11-22):**

  | FunKey | One player | Two players | In the game's menus |
  |---|---|---|---|
  | D-pad Left / Right | turn | player 1 turns | change a value |
  | D-pad Up / Down | | | move |
  | A | boost (hold) | player 2 turns right | confirm |
  | Y | | player 2 turns left | |
  | B | | | back |
  | X | next camera | | |
  | L | glance left (hold) | player 1 boosts (hold) | |
  | R | glance right (hold) | player 2 boosts (hold) | |
  | Start | pause, resume | pause, resume | confirm |
  | Fn | the game's menu | the game's menu | back |
  | Menu | FunKey menu | FunKey menu | FunKey menu |

  With two players nobody can glance or change the camera: every button is taken. Which of the four right-hand
  buttons turn for player 2 (Y and A here, the left and right ones) is checked at the play test.
* **Stretch goal: the buttons rebound from the game's menu.** Upstream has a key-configuration menu to build on;
  it would show the FunKey's button names.
* **The FunKey menu:** VOLUME, BRIGHTNESS, SHOW FPS, EXIT GAME, adapted from my other FunKey S projects (SDL 1.2,
  C). No save and load items: a round lasts a minute or two and the game has nothing to save in it. The OVERCLOCK
  item first planned was dropped in M5: the game holds 60 pictures a second at the console's normal clock.
* **Power-off:** settings written, exit inside the console's 0.1 s. Instant Play reopens the game at its title.
* **Data on the card:** `/mnt/FunKey/gltron/` holds the settings file and `logs/`. The game's data is read from the
  OPK.
* **Icons:** `gltron.png`, 32×32, in the OPK for GMenu2X, and `gltron_funkey-s.png`, 60×60 with a transparent
  background, next to the OPK for RetroFE. One script makes both from one source picture. A drawn draft exists from
  M0 so the OPK has an icon during development; the final one is a picture of the game's own cycle and trail,
  rendered by this port.
* **Licence:** GPL 2.0 or later, as upstream. New files carry `SPDX-License-Identifier: GPL-2.0-or-later`.

### Taken from my other FunKey S projects

| Finding or piece | Here |
|---|---|
| A triangle rasteriser with NEON spans, generated per-state span functions and a NEON vertex stage, with its fill-rate benchmark | the back end of `softgl`, and the unit costs above |
| SDL 1.2 on the console: `SDL_HWSURFACE` at 240×240×16, no double buffer, `FBIOPAN_DISPLAY` once per picture (4–12% faster), `SDL_NOMOUSE` | `src/funkey/display.c` |
| The buttons arrive as keyboard keys (`u d l r a b x y m n s k q`) | `src/funkey/keys.c` |
| FunKey-OS's maths library is wrong (built with `-Ofast`) | `libfkm.a` linked whole, maths imports refused |
| Only the launchers' libraries are sure to exist on every firmware | static linking, `check-elf.sh` |
| Speaker on the right channel only; the codec plays at 44,062.5 Hz; the amplifier is switched off by RetroFE | (L+R)/2 to the right, amplifier on at start and off in the menu |
| Power-off gives 0.1 s | signal thread, settings saved, exit, watchdog |
| The in-game menu in the style of the console's own emulators | `src/funkey/menu.c` |
| 1296 MHz needs the K=2, M=1 PLL factors; +20–30% | not used: 60 is reached at 1008 MHz |
| A7 tuning: divisions are slow, prefetch ahead of NEON loops, time gains are smaller than instruction-count gains | M4 |
| A FunKey-like VM (SDL 1.2 on a 240×240 framebuffer, fake buttons, stand-ins for the console's commands) | every OPK before the console |
| Instruction counts per function under QEMU; profile-guided optimisation, +4–5% | M1, M2, M4 |
| OPK, kit and release scripts, the licences folder in the OPK, the icon scripts | `scripts/funkey/`, `opk/` |

Code moves by its licence: pieces I wrote entirely myself move freely, GPL 2.0-or-later pieces fit this project
as they are, and anything derived from code with other terms stays where it is and is only read.

## Repository layout

| Path | What |
|---|---|
| `docs/` | This plan and one write-up per milestone |
| `src/softgl/` | The OpenGL 1.x subset: header, state, vertex stage, rasteriser, span generator, tests, benchmark |
| `src/funkey/` | The console layer: display, keys, power-off, sound output, menu, settings |
| `src/third_party/` | Libraries built in, each with its licence |
| `patches/gltron/` | Our changes to upstream 0.70 |
| `cmake/`, `CMakeLists.txt` | Toolchain files and the build |
| `opk/` | Desktop file, launcher, icon sources and scripts |
| `scripts/` | `env.sh`, `fetch-upstream.sh`, `export-patches.sh`, `build.sh`; `funkey/`, `measure/`, `device/`, `vm/` |

Ignored by git: build output, `*.opk`, the upstream work tree and logs brought back from tests.

## Milestones

### M0: ground work (2026-11-22)

- [x] Local git repository, `.gitignore`, `.gitattributes` and `LICENSE` (upstream's `COPYING`: the GPL, version 2)
- [x] `scripts/env.sh`, `fetch-upstream.sh`, `export-patches.sh`. The tarball's SHA-256 is the one SerenityOS's
      port pins for the same file; it unpacks to 341 files in `$GFK_WORK/gltron`, one commit tagged `gltron-0.70`
- [x] `host-gl` (`scripts/build.sh`, `CMakeLists.txt`): upstream built for the PC with GCC 14 against SDL 1.2,
      SDL_sound, libpng, zlib and Mesa; 288 KB of code. With Debian's fixes it compiles as it is
- [x] The patch series so far, `patches/gltron/`:
      0001 four of Debian's fixes (types, a float comparison, prototypes);
      0002 the other players' shadows no longer vanish while they turn (an operator-precedence bug; Debian's fix
      for it hides every cycle's shadow during its turn instead);
      0003 the timedemo from the environment (`GLTRON_TIMEDEMO`, a frame limit, screenshots, a state hash);
      0004 a Lua glue function read array elements from a fixed stack slot: in the timedemo every colour came back
      black;
      0005 the default music track's name matches the file that ships
- [x] The timedemo (`scripts/measure/timedemo.sh`): one round of 378 frames, the same state hash (`46c87f43`) on
      every run and at every window size, about 100 pictures a second on Mesa's software renderer under Xvfb. At
      240×240 the stock game draws a 224×168 view in the bottom-left corner, as expected
- [x] The OpenGL calls the game links against (`scripts/measure/gl-calls.sh`): 72 functions, listed below
- [x] Draft icons at 32×32 and 60×60 and the script that makes them (`opk/make-icons.py`)

The 72 OpenGL functions, which is the whole of what `softgl` must provide:

* **Frame and state:** `glClear`, `glClearColor`, `glClearStencil`, `glViewport`, `glEnable`, `glDisable`,
  `glBlendFunc`, `glDepthMask`, `glCullFace`, `glShadeModel`, `glPolygonMode`, `glPolygonOffset`, `glPointSize`,
  `glStencilFunc`, `glStencilOp`, `glFogfv`, `glFogi`, `glGetError`, `glGetFloatv`, `glGetIntegerv`,
  `glReadPixels`
* **Matrices:** `glMatrixMode`, `glLoadIdentity`, `glLoadMatrixf`, `glMultMatrixf`, `glPushMatrix`, `glPopMatrix`,
  `glTranslatef`, `glRotatef`, `glRotated`, `glScalef`, `glOrtho`, `glFrustum`
* **Immediate mode:** `glBegin`, `glEnd`, `glVertex2d`, `glVertex2f`, `glVertex2i`, `glVertex3d`, `glVertex3f`,
  `glVertex3fv`, `glVertex3i`, `glNormal3fv`, `glTexCoord2f`, `glTexCoord2fv`, `glTexCoord2i`, `glColor3d`,
  `glColor3f`, `glColor3fv`, `glColor3ubv`, `glColor4f`, `glColor4fv`
* **Arrays:** `glEnableClientState`, `glDisableClientState`, `glVertexPointer`, `glNormalPointer`,
  `glTexCoordPointer`, `glColorPointer`, `glDrawElements`
* **Lighting:** `glLightfv`, `glLightModelfv`, `glLightModeli`, `glMaterialf`, `glMaterialfv`, `glColorMaterial`
* **Textures:** `glGenTextures`, `glDeleteTextures`, `glBindTexture`, `glTexImage2D`, `glTexParameteri`,
  `glTexEnvi`, `glPixelStorei`

Plus SDL's `SDL_GL_SetAttribute` and `SDL_GL_SwapBuffers`, both in `nebu/video/video_system.c`. Worth noting for
what is absent: no `glDepthFunc` (the test is always "less"), no `glAlphaFunc`, no `glScissor`, no `glLineWidth`,
no `glDrawArrays`, no display lists.

### M1: measured before the renderer is written (done 2026-11-22, **GO**: [m1-measured.md](m1-measured.md))

- [x] `src/softgl`, front half: the 72 functions with OpenGL's semantics for state, matrices, immediate mode,
      vertex arrays, clipping, culling and the viewport; lighting, fog and textures stored for M2; a back-end
      interface, and a back end that counts instead of drawing (`SOFTGL_STATS`, `scripts/measure/gl-stats.py`).
      131 unit checks, on the PC and under QEMU. `src/funkey/video_system.c` opens a plain SDL surface in place of
      upstream's OpenGL window. `host-soft` plays the same game as `host-gl` (the same state hashes)
- [x] Patch 0006: the view fills the screen at any size and shape. The timedemo patch grew options for the camera,
      the arena, real-time pacing and logic-only runs, and prints CPU times
- [x] The counts, in play at 240x240: 11,750 vertices and 730 drawn triangles a frame on average, 133,000 pixels
      (2.3 times the screen); the sky and the floor are most of the pixels, the cycles most of the vertices; crashes
      are the busiest frames
- [x] The `funkey` build (`cmake/funkey.cmake`, `scripts/build.sh funkey`, `scripts/funkey/`): GCC 14, the SDK's
      sysroot, static but for SDL 1.2 and the C library, correct maths linked whole; 1.1 MB of code. On the console
      (`scripts/device/`) at 1008 MHz: logic 0.78 ms a frame, music and engine sounds 0.64 ms per 20 ms, the front
      end of `softgl` 7.2 ms a frame as first written. The console plays the same game as the PC
- [x] The frame added up: about 24 ms on average with nothing tuned (41 pictures a second), about 32 ms at the 95th
      percentile. **Decision:** aim for 60, with 30 as the floor that already holds on average; the detail levels
      for a 240-pixel screen, the sky and the crash effects are the first things to make cheaper (M4)
- [x] Was open: under QEMU's user-mode emulation upstream's form of the demo played differently from the PC and
      from the console. Closed in M2: an uninitialised field in upstream's computer players (patch 0008)

### M2: a picture, on the PC first (done 2026-11-22: [m2-picture.md](m2-picture.md))

- [x] `softgl` complete in portable C: lighting, the rasteriser with the exact fill rule (`raster.c`), one generic
      span function for every pipeline and the frame for specialised ones with a bit-for-bit checker (`span.c`),
      textures nearest and bilinear with the mipmap level chosen per row, blending, fog, polygon offset, lines,
      points, `glReadPixels`. RGB565 colour, 16-bit depth. 174 unit checks, on the PC and under QEMU
- [x] The 240×240 view: patch 0006, in M1
- [x] `host-soft` screenshots of the timedemo compared with `host-gl` at the same frames
      (`scripts/measure/compare-shots.py`): 2% to 8% of the pixels differ by more than 16 of 255, from lines that
      are not antialiased, the mipmap level per row, texel choice at grazing angles and 16-bit blending. Nothing
      missing or misplaced
- [x] Menus and HUD looked at in 240×240 screenshots, on both builds (patch 0007: scripted keys;
      `scripts/measure/play-script.sh`, `tour-menus.txt`). The list of what has to be re-laid out is in the
      write-up: four menus unreadable or borderline, PC key names, the map a ninth of the screen and over the
      messages
- [x] Instructions per frame under QEMU (`scripts/measure/armprof.sh`): 51 million in play, 83% in the generic span
      function at 320 a pixel; 27 million with nearest filtering
- [x] Ahead of M3, the drawn frame timed on the console without a screen: 78.5 ms in play at 1008 MHz, 15.7 ms of
      it for everything but the pixels
- [x] Three upstream bugs fixed on the way: 0008 per-player data read before it was set (one field made the same
      seed play different games), 0009 the screenshot's file never closed, 0010 the program ending with the sound
      still running (a crash at exit in about one PC run in eight)

### M3: on the console (done 2026-11-23: [m3-on-the-console.md](m3-on-the-console.md))

- [x] `src/funkey`: the screen as a hardware surface with a pan per picture (1.0 to 1.3 ms a picture), the buttons
      in two layouts through upstream's own key bindings, the sound's last stage ((L+R)/2 to the right channel),
      the power-off taken over with the settings written, every other way out writing them too, console defaults,
      a log line every 5 s. Patches 0011 to 0014: three upstream fixes (settings saved twice lost the key
      bindings; the mixer printed from the sound thread; the mixer ignored the device's rate) and the layer's hooks
- [x] `libfkm.a`, static libraries, `check-elf.sh` passing (since M1)
- [x] Launcher, desktop file, OPK (2.5 MB) with icon and licence notices (`opk/`, `scripts/funkey/make-opk.sh`,
      `licenses.sh`). The test VM (`scripts/vm/`, `test.sh`: 28 checks of start, buttons, sound level and channel,
      power button, SIGTERM and log, all passing), then the console (`scripts/device/play.sh`)
- [x] Pictures a second and frame times on the console's screen at 1008 MHz, sound on: the timedemo in play 12.9 a
      second with bilinear filtering and 22.1 with nearest; a scripted round at the game's own pace 13 to 17 and
      21 to 30. The same state hashes as the PC. 21.5 MB of memory
- [x] Decided: nearest filtering is the console's default; pause resumes with Start only
- [x] My first play test (2026-11-23): the buttons, the speaker, a two-player round and the power button during a
      game all work on the console. The grain of nearest filtering on the far floor did not bother me. What stood
      out was the menu text that is too small to read, already on M5's list

### M4: speed (done 2026-11-23: [m4-speed.md](m4-speed.md))

The frame in play was 78 ms on the console's screen with bilinear filtering and 45 with nearest after M3. The aim
was about 17 ms. It is 11 ms: 89 pictures a second in the timed round, the 60 the layer allows in play.

- [x] Span functions for the game's kinds of pixel, nearest sampling, plain C with NEON for fills, depth tests and
      blending, each bit for bit the generic function (`SOFTGL_CHECK_SPANS`): the floor (65% of the pixels in
      play), the walls, flat and blended fills, the sky as a fill, trails, text, the lit models. Nothing is left to
      the generic function with the console's settings. Pixels: 18.8 million instructions a frame to 1.5
- [x] The sky not drawn where the floor and the walls cover it (patch 0019): 133,000 pixels a frame to 79,000
- [x] Filtering: settled at the play test. Nearest is the console's default; bilinear keeps the generic function
- [x] Triangle set-up without 64-bit divisions or library calls, empty triangles dropped before their edges, only
      what the span function reads worked out; the vertex path with the matrix fetched once per draw call
- [x] A level of cycle detail for small screens (0015) and whole models rejected by their bounding box (0016):
      11,700 vertices a frame in play to 3,300
- [x] The crash effects with fewer calls and triangles (0017), a halo with no opacity not drawn (0020): 19,600
      vertices at the 95th percentile to 4,000
- [x] The trail buffers kept from frame to frame, and upstream's fixed buffer that long trails overran (0018)
- [x] Measured on the console at 1008 MHz, on the screen, sound on: in play 11.2 ms a frame, upstream's demo 13.5,
      two views 15.4; worst frames 24 to 31 ms with one view, 35 to 43 with two. The same state hashes; the
      pictures bit for bit what the renderer drew before; the test VM's 28 checks pass
- [x] My second play test (2026-11-23), with this build on the console: much smoother than M3's
- [ ] Not done, not needed for the target: profile-guided optimisation, and measuring the 1296 MHz clock

Not needed: the sound mixer (M1: 0.6 ms).

### M5: fit for the screen, and polish (done 2026-11-23: [m5-fit-for-the-screen.md](m5-fit-for-the-screen.md))

- [x] Menus re-laid out and trimmed, HUD sizes for 240 pixels (patches 0021, 0022, 0026, 0029): text from copies
      of upstream's fonts made for each size, nothing under 8 pixels high; the score, the map, the messages and the
      pause band each in a place of their own
- [x] Two players (0027): side by side or one above the other, chosen in the game's menu, the views filling
      the screen with the HUD in each. 15.0 ms a frame in the timed round in either layout, worst frames 25 to 30
      ms one above the other and 22 to 34 side by side; a scripted round holds 60
- [x] The FunKey menu on the Menu button (VOLUME, BRIGHTNESS, SHOW FPS, EXIT GAME; no OVERCLOCK: 60 is reached at
      1008 MHz); Instant Play; a power-off during loading. Left and Right step list values (0023); Quit quits at
      once and the credits have an item (0024)
- [x] The buttons rebound from the game's menu (0025), for one player and for two: the stretch goal
- [x] Final icons, made from a frame of the game's own demo drawn by the port (`opk/make-icons.sh`)
- [x] README written from the baseline's skeleton, with its "How it's made" section; this write-up
- [x] Kit and release scripts (`scripts/funkey/make-kit.sh`, `make-release.sh`)
- [x] Small things: a trail's bound (0028); the detail menu's label is "small"
- [x] The long frames left after M4 were FunKey-OS's battery check taking the CPU every 2 s: the game runs at
      nice -10 on the console, and the worst frames of a timed round fell from 24 to 31 ms to 20 to 24 with one
      view. A fault since M3 fixed on the way: the watchdog could power off with the settings file half written
- [x] The test VM: 89 checks, 61 of them new (the FunKey menu, Instant Play with a second boot, a power-off with
      the menu open and one during loading), all passing on the final OPK
- [x] My play test (2026-11-24): the text all readable on the real screen, two players side by side, VOLUME and
      BRIGHTNESS in the FunKey menu, and a power-off in the middle of a round coming back at the game's title, all
      as they should be
- [x] The two-player default (2026-11-28): side by side, after my play test
- [ ] Left open: the default arena size, a power-off during loading on the console itself

### M6: release

- [ ] The GitHub repository, created by me, and the upload
- [ ] Tag, draft release with the release file, the link for my approval; badges after it is published

## Memory budget

The console has about 45 MB free *(console)*. This game needs little *(estimate)*: textures under 1 MB in 16-bit
formats with their mipmaps, the three effects 0.9 MB decoded, the music 0.6 MB plus the decoder's samples, colour
and depth buffers 230 KB, Lua and the models well under 1 MB. Under 8 MB in all; memory is not a risk here.

## Risks

1. **Speed of small triangles and blended pixels** on one in-order core. M1 counts them before any renderer exists.
2. **Sound cost:** measured in M1 at 0.64 ms per 20 ms with SDL's dummy device; the real device's conversion is
   still to be added in M3.
3. **Readability at 240 pixels:** fonts drawn at a quarter of their designed size, a 2D map a third of the screen.
4. **Picture differences from real OpenGL** that matter in play: depth precision at 16 bits over a 720-unit arena,
   polygon offset on the trails, nearest filtering on the floor.
5. **Upstream's age:** 2003 C with known out-of-bounds risks (the trail buffers) and assumptions about `long`.
6. **The name and look** come from a film. Upstream and every distribution have used the name since 1999; the port
   keeps the game's name and uses only the game's own art for its icons.

## Questions answered (2026-11-22)

1. Version: 0.70.
2. Upstream: a pinned tarball plus a patch series.
3. Players: one, or two in split screen sharing the console (player 1 on the D-pad and L, player 2 on the four
   right-hand buttons and R).
4. Controls: as in the table above; rebinding them from the game's menu is a stretch goal.
5. Speed: 60 pictures a second if it can be held, otherwise 30.
