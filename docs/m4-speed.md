# M4: speed

2026-11-23. The frame in play went from 45 ms to 11 ms on the console, in two halves done side by side: the game
sends less, and the renderer draws what is left with functions made for it.

**Result: done.** At the console's own 1008 MHz a round plays at the 60 pictures a second the layer allows, with
frames of 9 to 13 ms on average; unlimited, the timed round runs at 89 a second. Two views run at 65. The target
was never under 30 with 60 as the aim.

## On the console

1008 MHz, the OPK started as the menu starts it, on the screen, music and effects on, nearest filtering.

The timedemo, as fast as it goes:

| | After M3 | The game's side only | After M4 |
|---|---|---|---|
| In play | 45.3 ms, 22 a second | 24.7 ms, 40 a second | **11.2 ms, 89 a second** |
| Upstream's demo | | 32.1 ms, 31 a second | 13.5 ms, 74 a second |
| Two views, in play | | | 15.4 ms, 65 a second |

A round played by script with the FunKey's buttons at the game's own pace
(`scripts/measure/play-funkey.txt`):

| | After M3 | The game's side only | After M4 |
|---|---|---|---|
| Pictures a second in the round | 21 to 30 | 36 to 47 | 58 to 60, the layer's limit |
| Frame time, mean of each 5 s | 31 to 48 ms | 21 to 28 ms | 9 to 13 ms |

* **The worst frames** of one-player play are now under 33 ms: 24 to 29 ms in the scripted round, 31 ms in the
  timed one. With two views the worst are 35 to 43 ms.
* **A screenshot** (the script takes seven) makes a frame of 57 to 69 ms; those are left out of the worst frames
  above. Nothing in play takes one.
* **Memory:** 21.9 MB resident, 0.4 MB more than before: every texture without transparency now also has a 16-bit
  copy.
* **The same game:** the state hashes on the console are the PC's, `46c87f43` and `41719ceb`.
* **My second play test,** the same day, with this build installed: it runs much smoother than M3's.

## Where the instructions went

Million ARM instructions a frame under QEMU (`scripts/measure/armprof.sh`, the sound device closed), console
settings:

| | Before M4 | The game's side | Both |
|---|---|---|---|
| In play, first 300 frames | 26.9 | 14.5 | **4.5** |
| Upstream's demo | 33.0 | 20.6 | 5.9 |
| Two views in play, first 300 frames | 30.1 (with the sound mixer) | 15.3 | 5.7 |

In play the 4.5 million are: pixels 1.5, triangle set-up 0.8, the vertex path 1.0, the game and Lua 1.1, the clear
0.04. Before M4 the pixels alone were 18.8.

## The game's side: patches 0015 to 0020

Changes to the game's drawing code only; the game's logic is not touched.

| Patch | What | Per frame in play |
|---|---|---|
| 0015 | A fifth level of cycle detail, "small screen", the console's default: the 431-triangle model for cycles within 30 units of the camera (the player's own), the 126-triangle one beyond, never the 1,189-triangle one, and every shadow from the 126-triangle model | 11,700 vertices become 4,900 |
| 0016 | A model whose bounding box is wholly outside the view is not sent: cycles, their shadows, the recognizer and its outline. Upstream's own test never rejected anything | 3,300 |
| 0017 | The crash effects: the exploding model without a matrix per triangle; each shockwave as one strip in place of 25; the impact glow no larger than its texture's visible part | 2,600, and the worst frames: 19,600 vertices at the 95th percentile become 4,000 |
| 0018 | The trail buffers kept from frame to frame. Also an upstream fault: a fixed buffer that a trail of about 155 segments overran | ten allocations a player less |
| 0019 | The sky not drawn where the floor and the walls cover it: from inside the arena, all of it below the walls' top | 133,000 pixels become 79,000 |
| 0020 | A cycle's halo not drawn when its opacity is nothing | up to a screenful of pixels in some frames |

What can be seen of it, on the console's settings: 1% of the pixels in play differ from before, all of it from the
detail level. The player's own cycle is the 431-triangle model, with slightly less round wheels, and an explosion
breaks into fewer, larger pieces. The other five patches leave the picture as it was on both renderers.

## The renderer's side

`src/softgl` only, and every picture stays bit for bit what the generic function drew.

* **Span functions for the game's kinds of pixel** (`span.c`), each in plain C, which is the PC's path, with NEON
  for fills, depth tests and blending. Pixels a frame in play:

  | Function | Draws | Pixels |
  |---|---|---|
  | `copy_repeat` | The floor: an opaque texture, nearest, repeated | 47,500 (65%) |
  | `copy` | The walls: opaque texture with the depth test | 9,900 (14%) |
  | `blend` | Flat blended shapes: the map's background | 6,200 (8%) |
  | `fill` | One colour, not blended: the sky (its textures are one colour each), flat shapes | 6,000 (8%) |
  | `decal`, `modulate_blend`, `smooth_depth`, `smooth_persp_depth`, `smooth_blend` | Trails, text and glow, the lit models, explosions | 3,300 (5%) |

  With the console's settings nothing is left to the generic function, in play, in the demo, with two views or in
  the menus. A textured function tests the depth of the whole span first, eight pixels at a time, and samples only
  what passed. A texture that is one colour is found when it is loaded, and one without transparency gets a
  16-bit copy to be read as it is.
* **Triangle set-up** (`raster.c`): no library calls and no 64-bit divisions; a triangle with no pixel centre
  between its leftmost and rightmost vertex is dropped before its edges are set up; only the values the chosen
  span function reads are worked out; with nearest filtering no mipmap level is computed at all.
* **The vertex path** (`vertex.c`): the matrix fetched once per draw call, `glDrawElements` transforming the
  vertices it uses in a loop of their own, normals copied only when lighting reads them.
* **Bilinear filtering** keeps the generic function: it is not the console's setting.
* `SOFTGL_SPAN_COUNTS=1` prints the spans and pixels of each function; `SOFTGL_CHECK_SPANS=1` now also spoils
  every value a function says it does not read before comparing it with the generic one.

Tried and dropped: a NEON vertex transform. It was exact and passed its test, and was slower than the C loop.

## Checked

* **State hashes** `46c87f43` and `41719ceb` on the PC with OpenGL, on the PC with `softgl`, on the console build
  under QEMU and on the console.
* **The renderer's work changed no pixel:** screenshots of five sets of runs (the demo, in play, two views,
  bilinear, the line floor) are byte for byte those of the renderer before it, on all three `softgl` builds.
* **The span checker:** 4.4 million spans of a whole round in play, none differing from the generic function; the
  same in the demo, with two views and in the menus, on the PC and under QEMU.
* **The console build's pictures under QEMU** are the PC build's to the bit.
* **Against real OpenGL** at the same settings: 2.1% of the pixels differ by more than 16 of 255, as in M2.
* **Unit tests:** 215 checks, on the PC and under QEMU. **The test VM:** all 28 checks on the new OPK.
* The program grew from 1,170 to 1,268 KB of code; the OPK is 2.6 MB.

## Not done, and left

* **Profile-guided optimisation and the 1296 MHz clock** were on M4's list and were not measured: the target is met
  without them. Whether the FunKey menu still needs an OVERCLOCK item is M5's question.
* **Two views** reach 35 to 43 ms in their worst frames, at crashes. To look at with the two-player layout in M5.
* **Upstream never checks how many trail segments a player has** against the array's size (`newTrail()`). It is
  the game's logic, so M4 left it; M5 should give it a bound.
* **The impact glow's cut** is fitted to the game's own art, the only art pack that ships.
* `scripts/measure/gl-stats.py` still prices the counts for a plain-C rasteriser: its estimate is now far too high.
