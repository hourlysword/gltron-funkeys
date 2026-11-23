# M1: measured before the renderer is written

2026-11-22. What a frame of GLtron costs on the FunKey S, part by part, before any pixel is drawn: the game's logic,
the sound, and the geometry, timed on the console; and what there is to rasterise, counted on the PC. The plan's
estimates ([porting-plan.md](porting-plan.md)) are replaced by these numbers.

**Result: go on to M2.** A steady 30 pictures a second is within reach with ordinary work. 60 needs the average frame
cut by a third and the worst frames halved, and much of that has to come from the geometry, not from the pixels.

## How it was measured

* **The workload** is the game's own timedemo: four computer players, fixed 20 ms steps, a fixed seed. Two forms of
  it: the demo as upstream wrote it (circling camera, an arena of 200, 378 frames) and "in play" (the camera behind
  the cycle and an arena of 720, the game's defaults: `GLTRON_TIMEDEMO_CAM=1 GLTRON_TIMEDEMO_GRID=720`, 1,420
  frames). The numbers below are for the in-play form unless they say otherwise.
* **The counting layer.** `src/softgl` is the front half of the renderer to come: OpenGL state, matrices, immediate
  mode and vertex arrays, clipping, culling, the viewport transform. Where a rasteriser will sit it has a back end
  that counts: per frame and per pipeline state, vertices, triangles (outside the view, back-facing, too small to
  touch a pixel, left to draw), the pixels and rows they cover, lines and points. `SOFTGL_STATS=file` writes them as
  CSV; `scripts/measure/gl-stats.py` summarises them.
* **On the console** (`scripts/device/timedemo.sh`): the FunKey build of the same game, started over SSH with SDL's
  dummy video and sound drivers while the menu keeps running. The demo prints the CPU time of the game's own thread
  and of the program's other threads (the sound mixer), which other programs do not change. The console's own clock,
  1008 MHz, throughout.
* **The same game everywhere.** The demo's state hash (every cycle's position, direction and speed at every frame)
  is `41719ceb` in play and `46c87f43` for upstream's form on the PC with real OpenGL, on the PC through `softgl`,
  and on the console.

## On the console

| Part | Measured at 1008 MHz | Per frame |
|---|---|---|
| The game's logic (four cycles, the computer players, Lua's collector) | 1,104 ms of CPU for 1,420 frames | 0.78 ms |
| Music (the tracker module decoded on the game's thread, mixed on the sound thread) | 235 ms more CPU in 10 s of real time | 0.47 ms per 20 ms |
| The cycles' engine sounds (mixed in float on the sound thread) | 53 ms more CPU in 10 s | 0.11 ms per 20 ms |
| Music and engines together | 322 ms more CPU in 10 s: 3.2% of the core | 0.64 ms per 20 ms |
| The front end of `softgl`, as first written (plain C, nothing tuned) | 10,203 ms more CPU for 1,420 frames | 7.2 ms |
| The same for upstream's form of the demo | 4,437 ms more for 378 frames | 11.7 ms |

* The logic and the sound are small: 1.4 ms of a frame together. The plan had the sound as a risk; it is not one.
  The sound device here was SDL's dummy one, so the real device's own conversion is still to be added (M3).
* The geometry is not small: 7.2 ms a frame before a single pixel, 0.6 µs for each of 11,750 vertices. That is the
  untuned first version, but the count is the game's.

## What the game draws

Per frame, at 240×240 (mean / 95th percentile / maximum):

| | In play | Upstream's demo | Two views, upstream's demo |
|---|---|---|---|
| Vertices | 11,747 / 19,648 / 21,538 | 20,710 / 31,084 / 31,108 | 38,865 / 59,618 / 62,107 |
| Triangles left to draw | 728 / 1,256 / 1,804 | 817 / 1,694 / 1,997 | 1,194 / 2,291 / 2,712 |
| Triangles that touch no pixel (mean) | 908 | 1,530 | 5,182 |
| Pixels in triangles (mean) | 132,743 | 138,671 | 118,561 |
| of them textured, opaque | 118,405 | 114,317 | 105,340 |
| of them flat colour | 5,376 | 10,103 | 4,498 |
| of them blended | 8,962 | 14,251 | 8,724 |

The screen has 57,600 pixels, so every pixel is drawn 2.3 times on average. Where it goes, in play:

* **The sky** is drawn as six textured faces, each texture a 4×4 block of one colour: 57,600 pixels every frame,
  most of them then covered by the floor, which is drawn next with no depth test.
* **The floor:** 48,600 pixels, textured. The game draws it blended, but its texture has no transparent texel.
* **The cycles** carry the vertices: the models share no vertices between triangles (three vertices each), every
  cycle is drawn twice (its shadow, then itself), and at the game's default detail setting a near cycle is the
  1,189-triangle model. Between 65% and 73% of the triangles that reach the rasteriser cover under 4 pixels, and
  more triangles touch no pixel at all than are drawn.
* **Crashes** are the busiest frames: the exploding cycle is one `glBegin`/`glEnd` per triangle (up to 3,567 in a
  frame, each with its own matrix), the shockwaves up to 7,500 triangles, nearly all outside the view or empty, and
  the impact glow a blended quad of up to 43,000 pixels.
* **The 2D map** blends a 79×79 background every frame.
* **Two views** nearly double the vertices and leave the pixels about the same, as expected.

The cycle models have 1,189, 431 and 126 triangles (counted; the plan's first figures were estimates).

## The frame, added up

The rasteriser does not exist yet, so its share is still an estimate: the counts above priced with the costs measured
on the console in my other FunKey S projects (a plain-C rasteriser at 1296 MHz, cost per triangle by its area, for
flat, textured and blended pipelines), scaled to 1008 MHz. That gives 14 ms a frame on average in play and 17 ms at
the 95th percentile, of which the sky is about 5 ms and the floor 4.3. The cycles cover few pixels: their cost is in
the geometry.

| Part, in play, 1008 MHz, nothing tuned | Mean | Source |
|---|---|---|
| Logic | 0.8 ms | measured |
| Sound | 0.6 ms | measured (dummy device) |
| Geometry | 7.2 ms | measured (first version of the front end) |
| Rasterising | 14 ms | estimate |
| Present | 1–2 ms | measured in my other FunKey S projects |
| **Frame** | **about 24 ms** | 41 pictures a second; about 32 ms at the 95th percentile |

## What follows for the plan

1. **30 pictures a second** holds on average today and needs only the worst frames brought down.
2. **60 needs 8 ms off the average frame and 15 off the worst.** In the order the numbers suggest:
   * detail levels chosen for a 240-pixel screen: the 126-triangle cycle at any distance but the nearest, the 431
     there, the 1,189 never; shadows from the lowest level. This cuts most of the vertices and most of the triangles
     too small to see;
   * the sky as part of the clear, or as flat fills only where the floor does not cover it: about 5 ms;
   * the floor, the walls and the map background on opaque paths;
   * the vertex stage tuned (shared vertices for the models, batches, NEON), then the span functions.
3. **The crash effects** need cheaper forms whatever the target: they are what makes the worst frames.
4. **Two players:** the geometry doubles. With the detail levels above it should cost what one view costs today.

## Left open

* Under QEMU's user-mode emulation the FunKey build plays upstream's form of the demo differently from the PC and
  from the console itself (state `edbddbe7`: a computer player turns at another moment from the 16th frame on). The
  in-play form matches everywhere. It is the same with and without optimisation and in ARM or Thumb mode, and the PC
  build with the console's maths code plays as the PC does. **Closed in M2:** it was neither the emulator nor the
  build. Upstream reads the time of a computer player's last turn before setting it, and under QEMU that memory
  held something else. Patch 0008 ([m2-picture.md](m2-picture.md)); every build now gives `46c87f43`.
* The engine sounds were measured with the cycles' sources playing but with no crash or recognizer sounds.
