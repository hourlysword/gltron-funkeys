# gltron-funkeys (GLtron - FunKey S)

This project is a port of [GLtron](https://sourceforge.net/projects/gltron/) 0.70, the open-source 3D light cycle
game by Andreas Umbach, to the [FunKey S](https://www.funkey-project.com/). The console has no graphics chip, so the
port draws the game's OpenGL with a software renderer written for it.

## Features

- **Full speed:** a round runs at 60 pictures a second at the console's normal clock, with one player or two.
- **One or two players:** one player against three computer players, or two players sharing the console in split
  screen, each player's view on their own side of the screen (or one above the other, from the game's menu).
- **Nothing to add:** GLtron's art, music and sounds are free and ship inside the OPK. Copy it over and play.
- **Made for the screen:** the picture fills the 240x240 screen, and the menus, the map, the score and the messages
  are laid out again to be read on it.
- **Sound:** the music and the engine and crash sounds, through the console's speaker.
- **Buttons:** laid out for the console, and they can be changed in the game's Buttons menu, for one player and for
  two.
- **FunKey menu:** the menu of the console's own emulators on the Menu button: volume, brightness, a counter of
  pictures a second and exit game. The game is paused while it is open.
- **Power button:** powering off in the middle of a game writes the settings first, and the game is back at its
  title when the console is switched on again.
- **Launchers:** GLtron has an entry in GMenu2X and in RetroFE and starts from either.

## Limitations/Considerations

- Textures are drawn without smoothing, which is what makes the speed: the far end of the floor is grainier than on
  a PC, and thin lines have hard edges.
- With two players the buttons run out: nobody can glance sideways, and the camera cannot be changed in a
  two-player round.
- A game that is powered off comes back at the title, not in the round: a round lasts a minute or two and is not
  saved.
- No split screen for three or four players, no joystick and no mouse camera: the console has neither.
- Not yet tested on stock FunKey-OS.

## Install

1. Copy `gltron_funkey-s.opk` and `gltron_funkey-s.png` (its picture in RetroFE) into the **Native games** folder of
   the FunKey's USB share.
2. That is all the game needs: its data is inside the OPK.
3. Start *GLtron* from GMenu2X, or `gltron_funkey-s` in RetroFE's Native games. The game keeps its settings in
   `FunKey/gltron`, with a log of each start in `FunKey/gltron/logs`.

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

A two-player round is set up in the game's menu: Game, Players, Player 2: Human. Its views are side by side; Game,
Play Settings, Split: stacked puts them one above the other. The FunKey menu: VOLUME, BRIGHTNESS, SHOW FPS
(pictures a second, top left) and EXIT GAME (A, then A again: the settings are written).

## How it's made

- **An OpenGL of its own:** GLtron draws with 72 functions of OpenGL 1.x. `src/softgl` implements exactly those over
  a software rasteriser with a 16-bit picture and a 16-bit depth buffer; a function the game would call and the
  layer lacks fails when the game is linked, not on the screen. Its first version drew nothing and counted, which
  said 60 pictures a second was possible before a rasteriser existed.
- **A function for each kind of pixel:** the first rasteriser had one function for every pixel, 320 instructions
  each, and a frame took 78 ms. The floor, the walls, the trails, the text and the lit models now each have their
  own, checked against the first one to the bit over 4.4 million spans, and the frame takes 11 ms.
- **The game sends less:** the sky is not drawn where the floor and the walls cover it, the cycles have a level of
  detail for a small screen, and a model outside the view is not sent: a quarter of the vertices and 60% of the
  pixels are left.
- **The same game on every machine:** the game's demo prints a hash of every cycle's position at every frame. It is
  the same on a PC with real OpenGL, on a PC with `softgl`, under QEMU and on the console, and getting there found
  an upstream bug where memory read before it was set let one seed play two different games.
- **Text made for its size:** upstream's font is drawn for 640 pixels and up. Each size the port needs is a copy
  reduced once and drawn pixel for pixel, so nothing the player reads is under 8 pixels high.
- **The console's own rhythm:** FunKey-OS gives a program 0.1 s to power off; the game has written its settings and
  handed over about 40 ms after the signal. And the long frames that were left turned out not to be the game's: the
  system's battery check takes the CPU every 2 seconds, and at a higher priority the worst frame of a timed round
  fell from 31 ms to 23.

The full write-ups, one per milestone, are in [docs/](docs/).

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

hourlysword.dev@gmail.com: bugs, suggestions, rights-holder requests. Issues are welcome too.

## Credits

- [GLtron](https://sourceforge.net/projects/gltron/) by Andreas Umbach and its contributors: the game this port
  builds on. Its soundtrack, "Revenge of Cats", is by Peter Hajba. The game's own credits are in its menu.
- [Debian](https://tracker.debian.org/pkg/gltron)'s package of GLtron: fixes that open the patch series.
- Libraries built into the program: [Lua](https://www.lua.org) 4.0 (it comes with GLtron),
  [SDL_sound](https://icculus.org/SDL_sound/) with [libmikmod](https://mikmod.sourceforge.net),
  [libpng](http://www.libpng.org), [zlib](https://zlib.net), the maths functions of
  [musl](https://musl.libc.org), and for the FunKey menu's text [stb_truetype](https://github.com/nothings/stb)
  and [font8x8](https://github.com/dhepper/font8x8). [SDL](https://libsdl.org) 1.2 is the console's own.

## License

GPL 2.0 or later ([LICENSE](LICENSE)), the same as GLtron: this repository's renderer, console layer, patches,
scripts, launcher files and documentation. GLtron itself, with its art, models, music and sounds, is © Andreas
Umbach and its contributors under the same licence, and ships inside the OPK with the notices of the libraries
built in. This project is not affiliated with or endorsed by GLtron's authors, nor by the owners of the film that
inspired the game.
