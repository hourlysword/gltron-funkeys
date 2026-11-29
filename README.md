# gltron-funkeys (GLtron - FunKey S)

This project is a port of [GLtron](https://sourceforge.net/projects/gltron/) 0.70, the open-source 3D light cycle
game by Andreas Umbach, to the [FunKey S](https://www.funkey-project.com/). The console has no GPU, so the
port draws the game's OpenGL with a custom software renderer.

## Features

- **Full speed:** The game currently runs at 60 FPS, even in split screen mode.
- **One or two players:** For those of you crazy enough to do it, it supports a hotseat-style splitscreen mode with up to 2 additional CPUs. Or you can play single player with up to 3 CPUs. In splitscreen you can set it to stacked view or side-by-side (side-by-side is the default).
- **Nothing to add:** The full game is packaged with this release and nothing else is needed for the install.
- **Made for the screen:** The game, along with its menus and other gameplay elements, has been optimized for the 240x240 screen of the FunKey S.
- **Sound:** Supports all the music and sound effects of the original game.
- **Buttons:** Mapped out for the console. They can be changed in the game's Buttons menu, for P1 and P2.
- **FunKey menu:** A FunKey-OS-style menu with the following options: volume, brightness, an FPS counter and exit game. The game is paused while it is open.
- **Power button:** Powering off in the middle of a game writes the settings first, and FunKey-OS's Instant Play
  brings the game back to its title when the console is powered on again.
- **Launchers:** Supports the GMenu2X and RetroFE launchers.

## Screenshots

At the console's own 240x240, shown one and a half times the size.

<table>
  <tr>
    <td align="center"><img src="docs/screenshots/title.png" width="360" alt="The title menu"><br>The title menu</td>
    <td align="center"><img src="docs/screenshots/round.png" width="360" alt="A round, behind the cycle"><br>A round, behind the cycle</td>
  </tr>
  <tr>
    <td align="center"><img src="docs/screenshots/two-players.png" width="360" alt="Two players, side by side"><br>Two players, side by side</td>
    <td align="center"><img src="docs/screenshots/crash.png" width="360" alt="A crash"><br>A crash</td>
  </tr>
  <tr>
    <td align="center"><img src="docs/screenshots/menu.png" width="360" alt="Play Settings"><br>Play Settings</td>
    <td align="center"><img src="docs/screenshots/funkey-menu.png" width="360" alt="The FunKey menu"><br>The FunKey menu</td>
  </tr>
</table>

## Limitations/Considerations

- For performance reasons, texture smoothing isn't applied in this build, so the far end of the floor is grainier
  than on a PC and thin lines have hard edges.
- Since there are only so many buttons on the console, the following sacrifices were made for splitscreen mode: nobody can glance sideways, and the camera cannot be changed for either player.
- If the console is powered off mid-game, it boots back up to the title, not to your in-progress game.
- Only supports up to two players: obviously 3 or 4 would be impossible here without an external controller of some kind or something.
- Not yet tested on stock FunKey-OS, only on my own custom build of it.

## Install

1. Download `gltron-funkeys-<version>.zip` from [Releases](https://github.com/hourlysword/gltron-funkeys/releases)
   and unzip it at the root of the FunKey's USB share: `gltron_funkey-s.opk` and its picture in RetroFE,
   `gltron_funkey-s.png`, should then be in the **Native games** folder. Nothing else is needed: the game's data is included in the OPK.
2. Start *GLtron* from GMenu2X, or `gltron_funkey-s` in RetroFE's Native games. The game keeps its settings in
   `FunKey/gltron`, and a log of each of its last three starts in `FunKey/gltron/logs`.

## Controls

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
| Start | pause / resume | pause / resume | confirm |
| Fn | the game's menu | the game's menu | back |
| Menu | the FunKey menu | the FunKey menu | the FunKey menu |

The FunKey menu: VOLUME and BRIGHTNESS (Left and Right), SHOW FPS (pictures a second, top left) and EXIT GAME (A,
then A again: the settings are written). Opened in a round, it pauses the round first; closed, the round waits on
its pause screen until Start.

## How it's made

- **OpenGL:** GLtron draws with 72 functions of OpenGL 1.x, and `src/softgl` implements exactly those
  over a software rasteriser with a 16-bit picture and depth buffer. Its first testing version only counted what the game
  drew, which showed that 60 pictures a second was within reach before a single pixel was drawn.
- **A function for each kind of pixel:** the first rasteriser drew every pixel with one general function, 320
  instructions each, and a frame took 78 ms on the console. The floor, the walls, the trails, the text and the lit
  models now each have their own, checked against the general one to the bit over 4.4 million spans: a frame takes
  11 ms.
- **The game sends less:** the sky isn't drawn where the floor and walls are blocking it, the cycles' details are
  optimized for the small screen, and anything out of view is not drawn (culling); what is left to draw is a quarter
  of the vertices and about 60% of the pixels.
- **The same game on every machine:** the game's demo prints a hash of every cycle's position at every frame, and it
  is the same on a PC with real OpenGL, under QEMU and on the console. Getting there found an upstream bug: memory
  read before it was set let one seed play two different games.
- **Text made for its size:** upstream's fonts are drawn for 640 pixels and up. Each size the port needs is a copy
  reduced once and drawn pixel for pixel, so in-game text and menus are much more readable on the small screen.
- **The console's own rhythm:** the long frames left after the speed work were not the game's but FunKey-OS's
  battery check, which takes the CPU every 2 seconds; at a higher priority the game's worst frame in a timed round
  fell from 31 ms to 24. A power-off, for which FunKey-OS gives 0.1 s, is handed over in about 40 ms with the
  settings written.

The full write-ups can be found in [docs/](docs/).

## Layout

| Path | What |
|---|---|
| `docs/` | the plan and one write-up per milestone |
| `src/softgl/` | the OpenGL 1.x subset and its rasteriser, with its tests |
| `src/funkey/` | the console layer: screen, buttons, sound output, the FunKey menu, power-off |
| `src/third_party/` | other people's code built in, each with its licence |
| `patches/gltron/` | our changes to GLtron 0.70, as a `git am` series |
| `scripts/` | `env.sh` (paths), `fetch-upstream.sh`, `export-patches.sh`, `build.sh host-gl\|host-soft\|host-ref\|funkey` |
| `opk/` | the OPK's launcher, desktop entry and icons, and the scripts that make the icons from the game |
| `scripts/funkey/` | correct maths library, ELF checks, licence notices, `make-opk.sh`, `make-release.sh` (the release zip), `make-kit.sh` (a kit for testers) |
| `scripts/measure/` | the timedemo, scripted play, screenshot comparison, drawing statistics, instruction counts under QEMU |
| `scripts/vm/` | a FunKey-like test VM that every OPK goes through before the console (`test.sh`) |
| `scripts/device/` | running on the console over SSH: the timedemo, and the OPK on the screen playing a script |
| `cmake/`, `CMakeLists.txt` | the build and the FunKey toolchain |

Builds run in WSL (Debian) as root, with the FunKey SDK and a GCC 14 for the FunKey already set up (`scripts/env.sh`
says where it looks for them):

```bash
bash scripts/fetch-upstream.sh              # GLtron 0.70, checked, with the patches applied
bash scripts/build.sh host-gl               # the game on this PC's OpenGL: the reference
bash scripts/build.sh host-soft             # the same game on softgl
bash scripts/build.sh funkey
bash scripts/funkey/make-opk.sh             # out/gltron_funkey-s.opk
bash scripts/vm/test.sh                     # the OPK in the test VM
bash scripts/funkey/make-release.sh v1.0.0  # out/gltron-funkeys-v1.0.0.zip
```

## Contact

hourlysword.dev@gmail.com: bugs, suggestions, rights-holder requests. Feel free to start up an issue here on GitHub for feature requests/bugs/port & platform requests too.

## Credits

- [GLtron](https://sourceforge.net/projects/gltron/) by Andreas Umbach and the GLtron team: the game this port is built on. Its soundtrack, "Revenge of Cats", is by Peter Hajba. The game's own credits are in its menu.
- [Debian](https://tracker.debian.org/pkg/gltron)'s package of GLtron: fixes that open the patch series.
- Libraries built into the program: [Lua](https://www.lua.org) 4.0 (it comes with GLtron),
  [SDL_sound](https://icculus.org/SDL_sound/) with [libmikmod](https://mikmod.sourceforge.net),
  [libogg and libvorbis](https://xiph.org), [libpng](http://www.libpng.org), [zlib](https://zlib.net), the maths
  functions of [musl](https://musl.libc.org), and for the FunKey menu's text
  [stb_truetype](https://github.com/nothings/stb) and [font8x8](https://github.com/dhepper/font8x8).
  [SDL](https://libsdl.org) 1.2 is the console's own.

## License

GPL 2.0 or later ([LICENSE](LICENSE)), the same as GLtron. It covers this repository's renderer, console layer,
patches, scripts, launcher files and documentation; the files in `src/third_party/` keep their own terms (public
domain, or MIT). GLtron itself is © 1999-2003 Andreas Umbach and the GLtron team, its soundtrack © Peter Hajba; the
game, with its art, models, music and sounds, has been distributed under the same licence since 1999, and ships
inside the OPK with the notices of every library built in. This project is not affiliated with or endorsed by
GLtron's authors, nor by the owners of the film that inspired the game.
