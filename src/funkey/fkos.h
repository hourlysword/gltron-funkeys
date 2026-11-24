/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * FunKey-OS integration: the stop signals, power-off and Instant Play, crashes, the display's SPI controller, the
 * speaker's amplifier, the volume and the brightness.
 *
 * Power-off, as FunKey-OS does it (rootfs-overlay/usr/local/sbin/powerdown): the launcher records the game's PID
 * (`pid record`); the power button, the lid or a low battery runs `powerdown schedule 0.1`, which sends SIGUSR1 to
 * that PID and powers off 0.1 s later unless the program cancels it. A closed lid also cuts the power in hardware
 * 3 s later.
 *
 * So the signal is taken by a thread of its own at real-time priority, which at once ends the scheduled power-off
 * (as `powerdown handle` does, which it also starts), shows "Shutting down..." on the display driver's overlay and
 * puts the game's other threads before FunKey-OS's programs (nice -10). The main loop then writes the settings and
 * calls fkos_finish_poweroff(), which hands over to Instant Play (below) in place of the game. If the main loop
 * hasn't got there 2 s after the signal, a watchdog in the signal thread powers off itself, settings written or not.
 * Before the main loop has started turning (while the game loads its art, models and music) nothing is unsaved and
 * nothing would serve the power-off: the signal thread powers off at once (fkos_main_loop_turns()).
 *
 * Instant Play, as FunKey-OS does it for its own programs (rootfs-overlay/usr/local/sbin/instant_play): `instant_play
 * save <program> [args...]` writes /mnt/instant_play, a line `'<folder>/<name of program>' [args...] &` followed by
 * `pid record $!`, `wait $!` and `pid erase`, where <folder> is the folder of the executable `pid record` last saw
 * (/var/run/pid_path), then runs `powerdown now` itself. At the next boot `instant_play load` mounts the same OPK at
 * /opk again (/mnt/last_opk) and sources that file. What it is given here is the OPK's launcher next to the program
 * (fkos_init()): the game's PID is recorded, so the folder is the OPK's, and the next boot runs the launcher, which
 * sets the game's folders and log up and records the new game's PID, rather than the bare program. Without a
 * launcher next to the program, or if instant_play cannot be run, `powerdown now` instead, as before.
 *
 * SIGTERM, SIGINT and SIGHUP ask the main loop to quit (settings written, the console given back); a second one
 * while it hasn't ends the program at once.
 *
 * The power-off is taken over ("the takeover") on a FunKey, known by its device tree, or with FUNKEY_POWERDOWN set.
 * Otherwise SIGUSR1 writes the settings and quits. For tests away from the console these stand in for FunKey-OS:
 *   FUNKEY_POWERDOWN      the powerdown command (and the takeover on)
 *   FUNKEY_INSTANT_PLAY   the instant_play command
 *   FUNKEY_NOTIFICATION   the file used as the display driver's overlay
 *   FUNKEY_AUDIO_AMP, FUNKEY_VOLUME, FUNKEY_BRIGHTNESS  the audio_amp, volume and brightness commands
 *   FUNKEY_TEST_HANG_ON_POWEROFF  the main loop hangs on power-off before writing the settings (tests the
 *                         watchdog); `shutdown`: after writing them
 *   FUNKEY_TEST_WATCHDOG_SECONDS  the watchdog's delay instead of 2 s, for machines slower than the console
 *   FUNKEY_TEST_LOADING_SECONDS   loading takes this much longer (the main loop's first turn waits that long before
 *                         it counts as turning), so that a power-off during loading can be tested
 *
 * Adapted from my other FunKey S projects.
 */
#ifndef FUNKEY_FKOS_H
#define FUNKEY_FKOS_H

/* First thing in main(), before any other thread exists: the threads started later (SDL's sound thread) inherit
   the signal mask set here, so that only the signal thread takes the stop signals, and, on a FunKey (the FunKey
   build), the nice value: -10, so that FunKey-OS's own programs (its battery check, every 2 s) do not take the CPU
   from the game. `launcher`: the name of the launcher next to the program that Instant Play relaunches at the next
   boot (none if there is no such file). */
void fkos_init(const char *launcher);

/* Log what fkos_init() got (the signal thread's priority, the nice value, the takeover, Instant Play). */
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

/* From the main loop, before it writes the settings for a power-off: 0 if the watchdog has the power-off already,
   and the main loop must then leave the settings file alone (and wait for the end); 1 if it may write them, and a
   watchdog that fires meanwhile waits for fkos_poweroff_settings_written() (0.5 s at most) before it powers off, so
   that the file is neither cut short nor left open for writing on the card. */
int fkos_poweroff_may_write_settings(void);

/* From the main loop: the settings are written (the watchdog says so in its log line). */
void fkos_poweroff_settings_written(void);

/* From the main loop: power off. With the takeover, runs `instant_play save <launcher>` (or `powerdown now`) in place
   of this process and returns only if nothing could run; without it, returns (the caller then quits). */
void fkos_finish_poweroff(void);

/* From the main loop, when it first turns: from then on the main loop is the one that finishes a power-off. Until
   then (the game loading) the signal thread powers off by itself, at once; if it has begun to, this never returns. */
void fkos_main_loop_turns(void);

/* Keep the SPI controller the display hangs off powered ("on" in its runtime power management) instead of waking it
   up for every picture; the setting found is put back at exit and on a crash. FunKey only. */
void fkos_keep_spi_powered(void);
void fkos_restore_spi_power(void);

/* FunKey-OS's commands for the speaker and the screen, run and waited for: on a FunKey, or with FUNKEY_AUDIO_AMP,
   FUNKEY_VOLUME or FUNKEY_BRIGHTNESS naming a stand-in. Each returns the command's exit status, FKOS_NOT_HERE if
   there is no such command here (not a FunKey) or FKOS_NOT_RUN if it could not be started.
     fkos_amp(on)            `audio_amp on|off`: the speaker's amplifier (RetroFE switches it off after each game;
                             FunKey-OS's `audio_amp on` leaves it off while the volume is 0)
     fkos_volume_get(&p)     `volume get`: the volume, 0-100, into *p (left as it is on failure)
     fkos_volume_set(p)      `volume set p`: FunKey-OS keeps it for the next boot, and switches the amplifier on, or
                             off at 0, itself
     fkos_brightness_get(&p), fkos_brightness_set(p)  the same for `brightness` */
#define FKOS_NOT_HERE (-1)
#define FKOS_NOT_RUN (-2)
int fkos_amp(int on);
int fkos_volume_get(int *percent);
int fkos_volume_set(int percent);
int fkos_brightness_get(int *percent);
int fkos_brightness_set(int percent);
/* What such a status says, for the log: "done", "FAILED (status 1)", "not run (not a FunKey)"... */
const char *fkos_status_text(int status);

/* The amplifier on at start (fkos_amp(1)). Returns the command's exit status, -1 if none was run. */
int fkos_amp_on(void);

/* A log line written at once with write(2), safe from the signal thread and from a crash. */
void fkos_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
