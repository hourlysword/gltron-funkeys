# Code from other projects

Copies of other people's code that is built into the FunKey S program, each under its own terms. They are unchanged
but for an SPDX line added at the top of each file. `scripts/funkey/licenses.sh` puts their notices into the OPK's
`licenses/THIRD-PARTY-LICENSES.txt`.

| File | From | Version | Licence |
|---|---|---|---|
| `stb_truetype.h` | [nothings/stb](https://github.com/nothings/stb), Sean Barrett | v1.26, commit `6e9f34d5429cf16790ec43c9bac3f1ee4ad1f760` | MIT or public domain (the Unlicense), at your choice (end of the file) |
| `font8x8_basic.h` | [dhepper/font8x8](https://github.com/dhepper/font8x8), Daniel Hepper, after Marcel Sondaar's and IBM's VGA fonts | commit `8e279d2d864e79128e96188a6b9526cfa3fbfef9` | public domain (top of the file) |

Both are used by the FunKey menu's text (`src/funkey/text.c`). `stb_truetype.h` draws it with FunKey-OS's own menu
font (Open Sans Bold, in `/usr/games/menu_resources` on the console, which the program reads from there and does not
carry); `font8x8_basic.h` is the font built into the program for where that file is missing (a PC, the test VM).
