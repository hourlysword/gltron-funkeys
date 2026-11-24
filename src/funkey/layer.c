/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The console layer's start, its settings, and the ways out of the game.
 *
 * Upstream writes its settings file (~/gltron/.gltronrc on the console) only when Quit is chosen in the menu, and
 * with F5. Every other way out of the game goes through here and writes it first: the stop signals (SIGTERM, SIGINT,
 * SIGHUP), the power-off (SIGUSR1), a closed window, the end of a test script. Not in the timedemo, whose settings
 * are a test's.
 *
 * The console's defaults are defaults.lua, built into the program (defaults_lua.c is made from it at build time):
 * nothing has to sit next to the game's own scripts, and the OPK carries nothing more than upstream's data.
 */
#include "funkey.h"
#include "fkos.h"
#include "layer.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "SDL.h"
#include "audio/sound_glue.h"
#include "base/nebu_system.h"
#include "configuration/configuration.h"
#include "filesystem/path.h"
#include "scripting/nebu_scripting.h"

/* defaults.lua, as made into C by cmake/embed-text.cmake */
extern const char funkey_defaults_lua[];

/* The OPK's launcher (opk/gltron.sh), next to the program: what Instant Play relaunches at the next boot (fkos.h) */
#define LAUNCHER "gltron.sh"

static int g_console = -1;  /* the console's behaviour */
static int g_timedemo;
static const char *g_console_why = "";
static double g_started;    /* when funkey_start() ran */

double funkey_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

int funkey_console(void)
{
    if (g_console < 0) {
        const char *env = getenv("GLTRON_FUNKEY");
        if (env != NULL && *env) {
            g_console = strcmp(env, "0") != 0;
            g_console_why = "GLTRON_FUNKEY";
        } else {
#ifdef FUNKEY_TARGET
            g_console = 1;
            g_console_why = "the FunKey build";
#else
            g_console = 0;
            g_console_why = "a PC build";
#endif
        }
    }
    return g_console;
}

int funkey_timedemo(void)
{
    return g_timedemo;
}

/* At exit, however the program ends (upstream ends it with exit() from Lua and from the credits): SDL closed, which
   stops the sound thread before the program is taken down around it and, on the console, gives the text console
   back. Registered in main(), so it runs before the C++ runtime's own exit handlers. */
static void at_exit(void)
{
    if (SDL_WasInit(SDL_INIT_EVERYTHING))
        SDL_Quit();
}

void funkey_start(int argc, const char *argv[])
{
    const char *timedemo = getenv("GLTRON_TIMEDEMO");
    int amp;
    (void) argc;
    (void) argv;

    fkos_init(LAUNCHER); /* first: no other thread may exist yet */
    g_started = funkey_now();
    g_timedemo = timedemo != NULL && *timedemo;
    /* The launcher appends the output to its log: a line at a time, in order with stderr, and nothing left in a
       buffer when the power-off replaces the program */
    setvbuf(stdout, NULL, _IOLBF, 0);
#ifdef FUNKEY_TARGET
    /* SDL 1.2's fbcon driver won't start without a mouse unless SDL_NOMOUSE is set, and the FunKey has none.
       FunKey-OS's /etc/profile sets it for the menu's launches; set it here for every other way of starting. */
    setenv("SDL_NOMOUSE", "1", 0);
#endif
    atexit(at_exit);

    if (funkey_console() || fkos_takeover()) {
        funkey_log("console layer: the console's behaviour %s (%s)%s", funkey_console() ? "on" : "off",
                   g_console_why, fkos_is_funkey() ? ", on a FunKey S" : "");
        fkos_describe();
    }
    amp = fkos_amp_on();
    if (amp >= 0)
        funkey_log("speaker's amplifier: 'audio_amp on' %s", amp == 0 ? "done" : "FAILED");
}

void funkey_settings_defaults(void)
{
    static int folders;
    if (!funkey_console())
        return;
    if (!folders) {
        /* The settings' and screenshots' folder (~/gltron on the console): the launcher makes it, but not every way
           of starting the game goes through the launcher, and upstream makes none. */
        int where[2] = { PATH_PREFERENCES, PATH_SNAPSHOTS }, i;
        for (i = 0; i < 2; i++) {
            const char *dir = getDirectory(where[i]);
            if (dir != NULL && *dir && mkdir(dir, 0755) == 0)
                funkey_log("made the folder %s", dir);
        }
        folders = 1;
    }
    scripting_Run(funkey_defaults_lua);
}

void funkey_settings_force(void)
{
    if (!funkey_console())
        return;
    /* the screen is 240x240 whatever the settings file says */
    if (getSettingi("width") != FUNKEY_SCREEN_W || getSettingi("height") != FUNKEY_SCREEN_H) {
        funkey_log("settings: the window was %dx%d, the screen is %dx%d", getSettingi("width"),
                   getSettingi("height"), FUNKEY_SCREEN_W, FUNKEY_SCREEN_H);
        setSettingi("width", FUNKEY_SCREEN_W);
        setSettingi("height", FUNKEY_SCREEN_H);
    }
    /* no mouse: the mouse camera is the camera behind the cycle */
    if (getSettingi("camType") == 3) {
        funkey_log("settings: no mouse camera here, the camera behind the cycle instead");
        setSettingi("camType", 1);
    }
}

/* The test hook FUNKEY_TEST_LOADING_SECONDS: loading takes that much longer (fkos.h) */
static void test_slow_loading(void)
{
    const char *env = getenv("FUNKEY_TEST_LOADING_SECONDS");
    double seconds = env != NULL ? atof(env) : 0;
    struct timespec ts;
    if (seconds <= 0)
        return;
    funkey_log("test: loading takes %.1f s longer (the main loop's first turn waits)", seconds);
    ts.tv_sec = (time_t) seconds;
    ts.tv_nsec = (long) ((seconds - (double) ts.tv_sec) * 1e9);
    while (nanosleep(&ts, &ts) != 0) {
        /* interrupted: the rest */
    }
}

/* The test hook FUNKEY_TEST_HANG_ON_POWEROFF: hang here, as a stuck main loop would (fkos.h) */
static void test_hang(const char *where)
{
    const char *hang = getenv("FUNKEY_TEST_HANG_ON_POWEROFF");
    if (hang == NULL || strcmp(where, strcmp(hang, "shutdown") == 0 ? "shutdown" : "loop") != 0)
        return;
    funkey_log("test: the main loop hangs %s", strcmp(where, "loop") == 0 ? "before writing the settings"
                                                                          : "after writing the settings");
    for (;;)
        pause();
}

static void write_settings(void)
{
    double start;
    if (g_timedemo)
        return;
    start = funkey_now();
    saveSettings();
    funkey_log("settings written in %.1f ms", (funkey_now() - start) * 1000);
}

/* The program's end: the settings written if asked, the sound stopped, SDL closed (the console given back) */
static void leave(const char *why, int settings)
{
    static int leaving;
    if (leaving)
        return;
    leaving = 1;
    funkey_log("quitting: %s", why);
    if (settings)
        write_settings();
    Audio_Quit();
    SystemExit();
    exit(0);
}

static void power_off(void)
{
    funkey_log("power-off: the main loop stops %.0f ms after the signal", fkos_poweroff_seconds() * 1000);
    test_hang("loop");
    if (!fkos_poweroff_may_write_settings()) {
        funkey_log("power-off: the watchdog has it already: the settings are left as they are");
        for (;;) /* the watchdog ends this process */
            pause();
    }
    write_settings();
    fkos_poweroff_settings_written();
    test_hang("shutdown");
    fkos_finish_poweroff(); /* on a FunKey: Instant Play's `instant_play save` (or `powerdown now`) in its place */
    leave("the power-off signal (not a FunKey)", 0);
}

void funkey_loop(void)
{
    static int turning;
    if (!turning) {
        /* The end of loading: from here on a power-off is served below, no longer by the signal thread at once */
        test_slow_loading();
        fkos_main_loop_turns();
        if (funkey_console() || fkos_takeover())
            funkey_log("main loop: turning, %.1f s after the start", funkey_now() - g_started);
        turning = 1;
    }
    if (fkos_poweroff_requested())
        power_off();
    else if (fkos_stop_requested())
        leave("a stop signal", 1);
    funkey_menu_turn();
}

void funkey_quit(const char *why)
{
    leave(why, 1);
}
