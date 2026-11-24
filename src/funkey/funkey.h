/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The console layer (src/funkey) as the game calls it: the hooks in the patched upstream sources, compiled when
 * FUNKEY_LAYER is defined, which the builds on src/softgl (host-soft, host-ref, funkey) do and host-gl doesn't.
 *
 * Two switches decide what the layer does:
 *   - The console's behaviour (funkey_console()): the FunKey's buttons and their mapping, the console's default
 *     settings, the 240x240 picture whatever the settings file says, no joysticks and no mouse camera, the sound's
 *     last stage to the speaker, at most about 60 pictures a second outside the timedemo, a "[funkey]" log line every
 *     5 s. On in the FunKey build; GLTRON_FUNKEY=1 in the environment turns it on in a PC build (to test the mapping
 *     with GLTRON_SCRIPT, the last stage with SDL's dummy or disk sound driver), GLTRON_FUNKEY=0 off in the FunKey
 *     build.
 *   - The console's hardware (the FunKey build only, FUNKEY_TARGET): the screen as SDL's fbcon driver gives it,
 *     pictures handed to the display driver with FBIOPAN_DISPLAY, the display's SPI controller kept powered.
 * FunKey-OS's power-off is taken over on a FunKey, or with FUNKEY_POWERDOWN set (fkos.h); the stop signals are
 * handled in every build that has the layer.
 */
#ifndef FUNKEY_H
#define FUNKEY_H

#include "SDL.h"

#ifdef __cplusplus
extern "C" {
#endif

/* First thing in main(), before any other thread exists: the signal thread, the log, the amplifier. */
void funkey_start(int argc, const char *argv[]);

/* Is the console's behaviour on? */
int funkey_console(void);

/* Settings. funkey_settings_defaults() runs after upstream's defaults (config.lua, artpack.lua), wherever the game
   runs them, and before the player's settings file: the console's defaults on top of upstream's (defaults.lua).
   funkey_settings_force() runs once the player's settings are in: what the console needs whatever they say. */
void funkey_settings_defaults(void);
void funkey_settings_force(void);

/* A key event's key (an SDLKey) as the screen in front should see it, for the FunKey's buttons; SDLK_UNKNOWN to drop
   the event. Other keys, and every key without the console's behaviour, are returned as they are. */
int funkey_key(int sym, int down);

/* Every turn of the main loop: quits, or powers off, when a signal asked for it, and opens the FunKey menu the Menu
   button asked for in a round once the round is paused. */
void funkey_loop(void);

/* The way out: settings written (not in the timedemo), the sound stopped, SDL closed (the console given back), the
   program ended with status 0. `why` goes to the log. */
void funkey_quit(const char *why);

/* Sound. Audio_Init() hands the layer the mixer's callback before it opens the device (the layer puts its last
   stage after it), then reports what it asked for and what it got; converted: SDL converts to what the device
   took, else the mixer runs at the device's own format. */
void funkey_sound_wrap(void (**callback)(void *, Uint8 *, int), void **userdata);
void funkey_sound_opened(const SDL_AudioSpec *asked, const SDL_AudioSpec *got, int converted);

#ifdef __cplusplus
}
#endif

#endif
