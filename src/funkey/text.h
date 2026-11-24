/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Text for the FunKey menu (menu.c), drawn into 240x240 RGB565 pictures.
 *
 * The font is FunKey-OS's own, the one its emulators' menus use: Open Sans Bold in /usr/games/menu_resources, at the
 * sizes those menus ask SDL_ttf for (22 pixels to the em for an item's name, 16 for its value), drawn with
 * stb_truetype (src/third_party). FUNKEY_MENU_FONTS names another folder holding OpenSans-Bold.ttf (tests on a PC, the
 * test VM). Where the file is missing the text is drawn with a font built into the program, 8x8 pixels a character
 * and twice that for the names, so that the menu works everywhere.
 *
 * Adapted from my other FunKey S projects.
 */
#ifndef FUNKEY_TEXT_H
#define FUNKEY_TEXT_H

#include <stdint.h>

enum text_font {
    FONT_TITLE, /* Open Sans Bold, 22: an item's name */
    FONT_INFO,  /* Open Sans Bold, 16: its value, the question */
    FONT_COUNT
};

/* Load the font (once; later calls do nothing). 0 with FunKey-OS's font, -1 with the built-in one; the functions
   below work either way. */
int text_open(void);
/* Free what text_open() and the drawing took. */
void text_close(void);
/* Where the font came from, for the log */
const char *text_source(void);

/* The height of a line of text (as SDL_ttf gives it: above and below the baseline, and the baseline's row) and the
   width of `s`, in pixels. */
int text_height(enum text_font font);
int text_width(enum text_font font, const char *s);

/* Draw `s` with the top left corner of its box (text_width() x text_height()) at x, y in the colour rgb (0xRRGGBB),
   over what px holds, clipped to the picture (w x h pixels, a row every `stride` pixels). */
void text_draw(uint16_t *px, int stride, int w, int h, enum text_font font, int x, int y, const char *s,
               uint32_t rgb);

/* Mix an RGB565 pixel with the colour rgb (0xRRGGBB), `alpha` of 255 of it. */
uint16_t text_blend(uint16_t pixel, uint32_t rgb, int alpha);

#endif
