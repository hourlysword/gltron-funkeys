/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * FunKey-OS integration: the stop signals, power-off, crashes, the display's SPI controller, the speaker's amplifier.
 *
 * Power-off, as FunKey-OS does it (rootfs-overlay/usr/local/sbin/powerdown): the launcher records the game's PID
 * (`pid record`); the power button, the lid or a low battery runs `powerdown schedule 0.1`, which sends SIGUSR1 to
 * that PID and powers off 0.1 s later unless the program cancels it. A closed lid also cuts the power in hardware
 * 3 s later.
 *
 * So the signal is taken by a thread of its own at real-time priority, which at once ends the scheduled power-off
 * (as `powerdown handle` does, which it also starts), shows "Shutting down..." on the display driver's overlay and
 * puts the game's other threads before FunKey-OS's programs (nice -10). The main loop then writes the settings and
 * calls fkos_finish_poweroff(), which runs `powerdown now` in place of the game. If the main loop hasn't got there
 * 2 s after the signal, a watchdog in the signal thread powers off itself, settings written or not.
 *
 * SIGTERM, SIGINT and SIGHUP ask the main loop to quit (settings written, the console given back); a second one
 * while it hasn't ends the program at once.
 *
 * The power-off is taken over ("the takeover") on a FunKey, known by its device tree, or with FUNKEY_POWERDOWN set.
 * Otherwise SIGUSR1 writes the settings and quits. For tests away from the console these stand in for FunKey-OS:
 *   FUNKEY_POWERDOWN      the powerdown command (and the takeover on)
 *   FUNKEY_NOTIFICATION   the file used as the display driver's overlay
 *   FUNKEY_AUDIO_AMP      the audio_amp command
 *   FUNKEY_TEST_HANG_ON_POWEROFF  the main loop hangs on power-off before writing the settings (tests the
 *                         watchdog); `shutdown`: after writing them
 *   FUNKEY_TEST_WATCHDOG_SECONDS  the watchdog's delay instead of 2 s, for machines slower than the console
 *
 * Adapted from my other FunKey S projects.
 */
#ifndef FUNKEY_FKOS_H
#define FUNKEY_FKOS_H

/* First thing in main(), before any other thread exists: the threads started later (SDL's sound thread) inherit
   the signal mask set here, so that only the signal thread takes the stop signals. */
void fkos_init(void);

/* Log what fkos_init() got (the signal thread's priority, the takeover). */
void fkos_describe(void);

/* The crash handler: logs the signal, puts the SPI controller back, then hands over to whatever was installed
   before (SDL's, which gives the text console back). Call after SDL_Init(). */
void fkos_install_crash_handler(void);

/* Running on a FunKey S? (the device tree names the Allwinner V3s) */
int fkos_is_funkey(void);

/* Is the power-off taken over from FunKey-OS? */
int fkos_takeover(void);

/* SIGTERM, SIGINT or SIGHUP arrived: the main loop should quit. */
int fkos_stop_requested(void);

/* SIGUSR1 arrived: the main loop should write the settings and call fkos_finish_poweroff(). */
int fkos_poweroff_requested(void);

/* Seconds since the power-off signal (0 if none). */
double fkos_poweroff_seconds(void);

/* From the main loop: the settings are written (the watchdog says so in its log line). */
void fkos_poweroff_settings_written(void);

/* From the main loop: power off. With the takeover, runs `powerdown now` in place of this process and returns only
   if that couldn't run; without it, returns (the caller then quits). */
void fkos_finish_poweroff(void);

/* Keep the SPI controller the display hangs off powered ("on" in its runtime power management) instead of waking it
   up for every picture; the setting found is put back at exit and on a crash. FunKey only. */
void fkos_keep_spi_powered(void);
void fkos_restore_spi_power(void);

/* The speaker's amplifier on (FunKey-OS's `audio_amp on`): RetroFE switches it off after each game. On a FunKey, or
   with FUNKEY_AUDIO_AMP naming a stand-in. Returns the command's exit status, -1 if none was run. */
int fkos_amp_on(void);

/* A log line written at once with write(2), safe from the signal thread and from a crash. */
void fkos_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
