/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * What the console layer's parts share among themselves (funkey.h is what the game calls).
 */
#ifndef FUNKEY_LAYER_H
#define FUNKEY_LAYER_H

#include <stddef.h>

/* The FunKey S's screen */
#define FUNKEY_SCREEN_W 240
#define FUNKEY_SCREEN_H 240

/* The timedemo is running (GLTRON_TIMEDEMO): no settings written, no limit on the pictures a second. */
int funkey_timedemo(void);

/* Seconds on a clock that only goes forward */
double funkey_now(void);

/* The Menu button was pressed: the FunKey menu opens, or closes if it is open (menu.c). */
void funkey_menu(void);

/* Every turn of the main loop (funkey_loop()): the FunKey menu asked for in a round opens here, once the round's
   pause screen is in front. */
void funkey_menu_turn(void);

/* The FunKey menu's pictures (video_system.c): the last picture softgl finished, 240x240 RGB565 (NULL if none); a
   picture of the menu's shown on the screen; the one on the screen shown again (on the console the display driver
   then draws its overlay, "Shutting down..." say, over it); and the 5-second log line told when the menu opens and
   closes. */
const unsigned short *funkey_video_picture(int *w, int *h, int *pitch);
void funkey_video_show(const unsigned short *picture, int w, int h, int pitch);
void funkey_video_refresh(void);
void funkey_video_menu(int open);

/* The sound's part of the 5-second log line: what the mixer met in its thread since the last call ("" if
   nothing). */
void funkey_sound_notes(char *buf, size_t size);

#endif
