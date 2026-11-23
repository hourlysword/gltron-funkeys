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

/* The Menu button was pressed: the FunKey menu, which M5 adds. */
void funkey_menu(void);

/* The sound's part of the 5-second log line: what the mixer met in its thread since the last call ("" if
   nothing). */
void funkey_sound_notes(char *buf, size_t size);

#endif
