/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The sound's last stage, and what the sound device took.
 *
 * The FunKey's speaker is on the right channel only, and FunKey-OS's default ALSA device (/etc/asound.conf) adds the
 * left channel into the right one: whatever SDL plays reaches the speaker as L+R, which clips once the sound is
 * louder than half of full scale. So with the console's behaviour on, the stage after the game's mixer writes
 * (L+R)/2 to the right channel and silence to the left: the route then adds nothing, the speaker gets the mix at
 * the level of either channel, and it can't clip. It runs in SDL's sound thread, on 16-bit stereo, which is what the
 * mixer makes whatever the device took (Audio_Init() in the patched sound_glue.cpp), and logs nothing there.
 *
 * Adapted from my other FunKey S projects.
 */
#include "funkey.h"
#include "layer.h"
#include "log.h"

#include <stdio.h>
#include <string.h>

#include "audio/sound_glue.h"

static void (*g_mixer)(void *, Uint8 *, int);
static void *g_mixer_data;

/* In SDL's sound thread: the game's mixer, then (L+R)/2 to the right channel, silence to the left */
static void last_stage(void *userdata, Uint8 *stream, int len)
{
    Sint16 *s = (Sint16 *) stream;
    int i, frames = len / 4;
    (void) userdata;
    g_mixer(g_mixer_data, stream, len);
    for (i = 0; i < frames; i++) {
        int mono = ((int) s[2 * i] + s[2 * i + 1]) / 2;
        s[2 * i] = 0;
        s[2 * i + 1] = (Sint16) mono;
    }
}

void funkey_sound_wrap(void (**callback)(void *, Uint8 *, int), void **userdata)
{
    if (!funkey_console() || *callback == NULL)
        return;
    g_mixer = *callback;
    g_mixer_data = *userdata;
    *callback = last_stage;
    *userdata = NULL;
}

static const char *format_name(Uint16 format)
{
    switch (format) {
    case AUDIO_U8: return "unsigned 8-bit";
    case AUDIO_S8: return "signed 8-bit";
    case AUDIO_U16LSB: return "unsigned 16-bit little-endian";
    case AUDIO_S16LSB: return "signed 16-bit little-endian";
    case AUDIO_U16MSB: return "unsigned 16-bit big-endian";
    case AUDIO_S16MSB: return "signed 16-bit big-endian";
    default: return "unknown format";
    }
}

void funkey_sound_opened(const SDL_AudioSpec *asked, const SDL_AudioSpec *got, int converted)
{
    char driver[32];
    if (!funkey_console())
        return;
    funkey_log("sound: SDL's %s driver; asked for %d Hz, %s, %d channels; the device took %d Hz, %s, %d channel(s), "
               "%d frames a call",
               SDL_AudioDriverName(driver, sizeof(driver)) ? driver : "?", asked->freq, format_name(asked->format),
               asked->channels, got->freq, format_name(got->format), got->channels, got->samples);
    funkey_log("sound: %s; last stage: (L+R)/2 to the right channel, the speaker's, nothing to the left",
               converted ? "SDL converts the mixer's 16-bit stereo to that" : "the mixer runs at that rate");
}

void funkey_sound_notes(char *buf, size_t size)
{
    int clamped, clipped, underruns, skipped;
    size_t n = 0;
    buf[0] = '\0';
    Audio_TakeMixerNotes(&clamped, &clipped, &underruns, &skipped);
    if (clamped)
        n += (size_t) snprintf(buf + n, size - n, ", doppler shifts clamped: %d", clamped);
    if (clipped && n < size)
        n += (size_t) snprintf(buf + n, size - n, ", samples clipped: %d", clipped);
    if (underruns && n < size)
        n += (size_t) snprintf(buf + n, size - n, ", music buffer empty: %d", underruns);
    if (skipped && n < size)
        snprintf(buf + n, size - n, ", music mixes skipped: %d", skipped);
}
