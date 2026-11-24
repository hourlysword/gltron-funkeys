/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * FunKey-OS integration. See fkos.h for the design.
 *
 * Adapted from my other FunKey S projects.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* pthread_getattr_np, pipe2, F_DUPFD_CLOEXEC */
#endif
#include "fkos.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#ifndef SCHED_RESET_ON_FORK
#define SCHED_RESET_ON_FORK 0x40000000
#endif

extern char **environ;

/* Above everything else on the one core, so that the takeover fits in FunKey-OS's 0.1 s whatever the game is
   doing. */
#define SIGNAL_PRIORITY 20
#define SIGNAL_STACK_BYTES (64 * 1024)
/* Once the power-off is taken over, the game's other threads take the CPU before FunKey-OS's programs (`powerdown
   handle`, started then, among them): at nice -10 they get about 90% of it. */
#define POWEROFF_NICE (-10)
/* On a FunKey the game runs at this nice value from the start (fkos_init()): FunKey-OS's battery check runs a handful
   of programs every 2 s, which at the same nice value took the CPU from the game for 15 to 20 ms at a time; with the
   game's threads at -10, the worst frames of a two-view round fell from 30-36 ms to 23-30 ms (measured on the
   console). */
#define GAME_NICE (-10)
/* The main loop has this long after the signal to write the settings and reach fkos_finish_poweroff()... (a closed
   lid cuts the power after 3 s) */
#define WATCHDOG_SECONDS 2.0
/* ...and this long in all, once it is finishing the power-off itself. */
#define MAIN_FINISH_SECONDS 2.6
/* A settings write under way when the watchdog powers off is waited for this long at most (inside the lid's 3 s) */
#define WRITE_WAIT_SECONDS 0.5

#define DEFAULT_NOTIFICATION "/sys/class/graphics/fb0/notification"
#define SHUTTING_DOWN "   Shutting down..."

/* Where FunKey-OS's `pid record` keeps the folder of the recorded program's executable, from which `instant_play
   save` makes the relaunch's path (read here only to say in the log what will be relaunched) */
#define PID_PATH "/var/run/pid_path"

/* The display's SPI controller, in its runtime power management */
#define SPI_POWER "/sys/devices/platform/soc/1c68000.spi/power/control"

enum stage {
    STAGE_NONE,
    STAGE_REQUESTED, /* taken over: the main loop must stop */
    STAGE_MAIN,      /* the main loop is finishing it */
    STAGE_WATCHDOG   /* the signal thread is */
};

/* Whether the main loop serves a power-off yet */
enum loop {
    LOOP_LOADING,      /* not yet: the game is loading */
    LOOP_TURNING,      /* it does */
    LOOP_POWERING_OFF  /* a power-off came during loading: the signal thread has it */
};

/* Shared between the threads: read and written with GCC's atomic built-ins */
static int g_stage = STAGE_NONE;
static int g_loop = LOOP_LOADING;
static int g_stop_signal;
static int g_handle_pid = -1;
static int g_settings_written;
static int g_settings_writing; /* the main loop is writing the settings for a power-off */
static int g_spi_to_restore;
static double g_poweroff_time;

static double g_watchdog_seconds = WATCHDOG_SECONDS;
static double g_main_finish_seconds = MAIN_FINISH_SECONDS;

static int g_takeover; /* talk to FunKey-OS (the console, or stand-ins) */
static const char *g_powerdown = "powerdown";
static const char *g_instant_play = "instant_play";
static char g_relaunch[256]; /* what `instant_play save` is given: the launcher next to the program ("": none) */
static char g_schedule_pattern[128];
static const char *g_notification = DEFAULT_NOTIFICATION;
static char g_report[256];
static char g_nice_report[128]; /* what fkos_init() did with the game's nice value ("": nothing) */
static char g_spi_power_before[16];
static struct sigaction g_old_crash_actions[NSIG];

#define LOAD(x) __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define STORE(x, v) __atomic_store_n(&(x), (v), __ATOMIC_SEQ_CST)
#define EXCHANGE(x, v) __atomic_exchange_n(&(x), (v), __ATOMIC_SEQ_CST)
#define CAS(x, expected, v) __atomic_compare_exchange_n(&(x), (expected), (v), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)

/* ---- small things ------------------------------------------------------------------------------------------- */

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

void fkos_log(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(line, sizeof(line) - 2, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if (n > (int) sizeof(line) - 2)
        n = (int) sizeof(line) - 2;
    line[n++] = '\n';
    if (write(STDERR_FILENO, line, (size_t) n) < 0) {
        /* nowhere else to say it */
    }
}

static sigset_t stop_signals(void)
{
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGHUP);
    return set;
}

/* Where a started program's output goes when not into a pipe: where the game's goes, or nowhere */
#define OUT_INHERIT (-1)
#define OUT_NOWHERE (-2)

/* Start a program with the signals as a fresh process has them, its standard output into the pipe `out`, or as
   OUT_INHERIT and OUT_NOWHERE say (both streams then). Looks in PATH, then in /usr/local/sbin, where FunKey-OS keeps
   its commands. */
static pid_t spawn_out(const char *program, const char *arg1, const char *arg2, int out)
{
    const char *argv[4];
    posix_spawnattr_t attr;
    posix_spawn_file_actions_t actions;
    sigset_t none, defaults = stop_signals();
    pid_t pid = -1;
    int err;

    argv[0] = program;
    argv[1] = arg1;
    argv[2] = arg2;
    argv[3] = NULL;
    sigemptyset(&none);
    sigaddset(&defaults, SIGPIPE);
    posix_spawnattr_init(&attr);
    posix_spawnattr_setsigmask(&attr, &none);
    posix_spawnattr_setsigdefault(&attr, &defaults);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    posix_spawn_file_actions_init(&actions);
    if (out >= 0) {
        posix_spawn_file_actions_adddup2(&actions, out, STDOUT_FILENO);
    } else if (out == OUT_NOWHERE) {
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    }
    err = posix_spawnp(&pid, program, &actions, &attr, (char *const *) argv, environ);
    if (err == ENOENT && strchr(program, '/') == NULL) {
        char path[256];
        snprintf(path, sizeof(path), "/usr/local/sbin/%s", program);
        err = posix_spawn(&pid, path, &actions, &attr, (char *const *) argv, environ);
    }
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    if (err != 0) {
        errno = err;
        return -1;
    }
    return pid;
}

/* Run `program arg1 [arg2]` and wait for it; the start of its standard output into out (if not NULL; its errors go
   where the game's go). Returns its exit status, FKOS_NOT_RUN if it couldn't run, 128 + the signal that ended it. */
static int run_command(const char *program, const char *arg1, const char *arg2, char *out, size_t size)
{
    int fds[2] = { -1, -1 }, status;
    size_t got = 0;
    pid_t pid;

    if (out != NULL) {
        out[0] = '\0';
        if (pipe2(fds, O_CLOEXEC) != 0)
            return FKOS_NOT_RUN;
    }
    pid = spawn_out(program, arg1, arg2, out != NULL ? fds[1] : OUT_INHERIT);
    if (fds[1] >= 0)
        close(fds[1]);
    if (pid > 0 && out != NULL) {
        for (;;) {
            char rest[64];
            ssize_t n = got + 1 < size ? read(fds[0], out + got, size - 1 - got) : read(fds[0], rest, sizeof(rest));
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                break;
            if (got + 1 < size)
                got += (size_t) n;
        }
        out[got] = '\0';
    }
    if (fds[0] >= 0)
        close(fds[0]);
    if (pid <= 0)
        return FKOS_NOT_RUN;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR)
            return FKOS_NOT_RUN;
    return WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : FKOS_NOT_RUN;
}

static void write_notification(const char *text)
{
    int fd = open(g_notification, O_WRONLY | O_TRUNC | O_CLOEXEC);
    if (fd < 0)
        return;
    if (write(fd, text, strlen(text)) < 0) {
        /* the picture says nothing either: nothing lost */
    }
    close(fd);
}

int fkos_is_funkey(void)
{
    static int known = -1;
    char buf[512];
    ssize_t n, i;
    int fd;

    if (known >= 0)
        return known;
    known = 0;
    fd = open("/proc/device-tree/compatible", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return known;
    n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return known;
    for (i = 0; i < n; i++) /* the strings are NUL-separated */
        if (buf[i] == '\0')
            buf[i] = ' ';
    buf[n] = '\0';
    known = strstr(buf, "allwinner,sun8i-v3s") != NULL;
    return known;
}

int fkos_takeover(void)
{
    return g_takeover;
}

/* ---- the display's SPI controller ----------------------------------------------------------------------------- */

void fkos_keep_spi_powered(void)
{
    char before[sizeof(g_spi_power_before)] = "";
    int fd, n, none = 0;

    if (!fkos_is_funkey() || (fd = open(SPI_POWER, O_RDONLY | O_CLOEXEC)) < 0)
        return;
    n = (int) read(fd, before, sizeof(before) - 1);
    close(fd);
    if (n <= 0)
        return;
    before[n] = '\0';
    before[strcspn(before, "\n")] = '\0';
    if (strcmp(before, "on") == 0) {
        fkos_log("[funkey] display's SPI controller: already kept powered");
        return;
    }
    if ((fd = open(SPI_POWER, O_WRONLY | O_CLOEXEC)) < 0)
        return;
    n = (int) write(fd, "on", 2);
    close(fd);
    if (n != 2)
        return;
    memcpy(g_spi_power_before, before, sizeof(before));
    if (CAS(g_spi_to_restore, &none, 1))
        atexit(fkos_restore_spi_power);
    fkos_log("[funkey] display's SPI controller kept powered (was '%s')", before);
}

/* Async-signal-safe: open, write, close. */
void fkos_restore_spi_power(void)
{
    int fd;
    if (!EXCHANGE(g_spi_to_restore, 0))
        return;
    fd = open(SPI_POWER, O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        if (write(fd, g_spi_power_before, strlen(g_spi_power_before)) < 0) {
            /* nothing more to do */
        }
        close(fd);
    }
}

/* ---- crashes -------------------------------------------------------------------------------------------------- */

static void add_str(char *buf, size_t *len, size_t size, const char *s)
{
    while (*s && *len < size - 1)
        buf[(*len)++] = *s++;
}

static void add_dec(char *buf, size_t *len, size_t size, unsigned v)
{
    char digits[12];
    int n = 0;
    do {
        digits[n++] = (char) ('0' + v % 10);
        v /= 10;
    } while (v && n < (int) sizeof(digits));
    while (n > 0 && *len < size - 1)
        buf[(*len)++] = digits[--n];
}

static void add_hex(char *buf, size_t *len, size_t size, unsigned long v)
{
    char digits[2 * sizeof(v) + 1];
    int n = 0;
    do {
        digits[n++] = "0123456789abcdef"[v & 15];
        v >>= 4;
    } while (v && n < (int) sizeof(digits));
    add_str(buf, len, size, "0x");
    while (n > 0 && *len < size - 1)
        buf[(*len)++] = digits[--n];
}

static void on_crash(int sig, siginfo_t *info, void *context)
{
    char line[256];
    size_t len = 0;
    struct sigaction *old = &g_old_crash_actions[sig];

    add_str(line, &len, sizeof(line), "[funkey] crash: signal ");
    add_dec(line, &len, sizeof(line), (unsigned) sig);
#if defined(__arm__)
    {
        const mcontext_t *mc = &((ucontext_t *) context)->uc_mcontext;
        add_str(line, &len, sizeof(line), " at pc ");
        add_hex(line, &len, sizeof(line), mc->arm_pc);
        add_str(line, &len, sizeof(line), ", lr ");
        add_hex(line, &len, sizeof(line), mc->arm_lr);
    }
#else
    (void) context;
#endif
    add_str(line, &len, sizeof(line), ", address ");
    add_hex(line, &len, sizeof(line), (unsigned long) (uintptr_t) info->si_addr);
    add_str(line, &len, sizeof(line), " (on_crash at ");
    add_hex(line, &len, sizeof(line), (unsigned long) (uintptr_t) &on_crash);
    add_str(line, &len, sizeof(line), ")\n");
    if (write(STDERR_FILENO, line, len) < 0) {
        /* nowhere else to say it */
    }

    fkos_restore_spi_power();

    /* Then whatever was installed before (SDL's handler gives the text console back), and finally the default
       action. */
    if ((old->sa_flags & SA_SIGINFO) && old->sa_sigaction != NULL)
        old->sa_sigaction(sig, info, context);
    else if (old->sa_handler != SIG_DFL && old->sa_handler != SIG_IGN)
        old->sa_handler(sig);
    signal(sig, SIG_DFL);
    raise(sig);
}

void fkos_install_crash_handler(void)
{
    static const int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
    struct sigaction sa;
    size_t i;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = on_crash;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    for (i = 0; i < sizeof(sigs) / sizeof(sigs[0]); i++)
        sigaction(sigs[i], &sa, &g_old_crash_actions[sigs[i]]);
}

/* ---- power-off ------------------------------------------------------------------------------------------------ */

/* End the power-offs FunKey-OS scheduled (`powerdown schedule 0.1`, a shell script sleeping before `powerdown
   now`), as `pkill -f "powerdown schedule"` would: by their command lines. Returns how many. */
static int kill_scheduled_poweroffs(void)
{
    DIR *proc = opendir("/proc");
    struct dirent *entry;
    pid_t self = getpid();
    int killed = 0;

    if (proc == NULL)
        return -1;
    while ((entry = readdir(proc)) != NULL) {
        char *end = NULL, path[48], cmdline[512];
        long pid = strtol(entry->d_name, &end, 10);
        ssize_t n, i;
        int fd;
        if (*end != '\0' || pid <= 0 || pid == self)
            continue;
        snprintf(path, sizeof(path), "/proc/%ld/cmdline", pid);
        fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0)
            continue;
        n = read(fd, cmdline, sizeof(cmdline) - 1);
        close(fd);
        if (n <= 0)
            continue;
        for (i = 0; i < n; i++) /* arguments are NUL-separated */
            if (cmdline[i] == '\0')
                cmdline[i] = ' ';
        cmdline[n] = '\0';
        if (strstr(cmdline, g_schedule_pattern) != NULL && kill((pid_t) pid, SIGTERM) == 0)
            killed++;
    }
    closedir(proc);
    return killed;
}

static void reap_handle(void)
{
    int pid = LOAD(g_handle_pid), status;
    if (pid > 0 && waitpid(pid, &status, WNOHANG) == pid)
        STORE(g_handle_pid, -1);
}

/* The game's threads but this one to POWEROFF_NICE (root only, as on the console). Returns how many. exec passes
   the main thread's nice value on to `powerdown now`. */
static int prioritize_threads(void)
{
    DIR *task = opendir("/proc/self/task");
    struct dirent *entry;
    long self = syscall(SYS_gettid);
    int done = 0;

    if (task == NULL)
        return 0;
    while ((entry = readdir(task)) != NULL) {
        long tid = strtol(entry->d_name, NULL, 10);
        if (tid > 0 && tid != self && setpriority(PRIO_PROCESS, (id_t) tid, POWEROFF_NICE) == 0)
            done++;
    }
    closedir(task);
    return done;
}

static void take_over_poweroff(const siginfo_t *info)
{
    double start = now();
    g_poweroff_time = start;
    if (g_takeover) {
        int killed = kill_scheduled_poweroffs(), prioritized;
        double killed_at = now();
        /* (its output nowhere: it may still be running when `powerdown now` remounts the card read-only, which a
           file open for writing there, the launcher's log, would prevent) */
        pid_t handle = spawn_out(g_powerdown, "handle", NULL, OUT_NOWHERE);
        STORE(g_handle_pid, handle);
        write_notification(SHUTTING_DOWN);
        STORE(g_stage, STAGE_REQUESTED);
        prioritized = prioritize_threads();
        fkos_log("[funkey] power-off signal from PID %d taken over in %.1f ms: %d scheduled power-off(s) ended "
                 "after %.1f ms, '%s handle' %s, %d thread(s) at nice %d",
                 (int) info->si_pid, (now() - start) * 1000, killed, (killed_at - start) * 1000, g_powerdown,
                 handle > 0 ? "started" : "NOT started", prioritized, POWEROFF_NICE);
    } else {
        STORE(g_stage, STAGE_REQUESTED);
        fkos_log("[funkey] power-off signal from PID %d (not a FunKey: FunKey-OS left alone)", (int) info->si_pid);
    }
}

static void ignore_signal(int sig)
{
    (void) sig;
}

/* Run a FunKey-OS command in this process (exec). Returns only on failure. */
static void exec_command(const char *const argv[])
{
    execvp(argv[0], (char *const *) argv);
    if (errno == ENOENT && strchr(argv[0], '/') == NULL) {
        char path[256];
        snprintf(path, sizeof(path), "/usr/local/sbin/%s", argv[0]);
        execv(path, (char *const *) argv);
    }
}

/* A line into the log through `fd` (exec_poweroff(), whose stderr goes nowhere by then) */
static void log_to(int fd, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void log_to(int fd, const char *fmt, ...)
{
    char line[512];
    va_list ap;
    int n;
    if (fd < 0)
        return;
    va_start(ap, fmt);
    n = vsnprintf(line, sizeof(line) - 1, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if (n > (int) sizeof(line) - 2)
        n = (int) sizeof(line) - 2;
    line[n++] = '\n';
    if (write(fd, line, (size_t) n) < 0) {
        /* nowhere else to say it */
    }
}

/* What the power-off hands over to, for the log: Instant Play with what it will relaunch, or the plain power-off */
static void log_handover(const char *who)
{
    char folder[256] = "";
    int fd, n = -1;

    if (!g_relaunch[0]) {
        fkos_log("[funkey] power-off (%s): '%s now'; no Instant Play (no launcher next to the program)", who,
                 g_powerdown);
        return;
    }
    if ((fd = open(PID_PATH, O_RDONLY | O_CLOEXEC)) >= 0) {
        n = (int) read(fd, folder, sizeof(folder) - 1);
        close(fd);
    }
    if (n > 0) {
        const char *base = strrchr(g_relaunch, '/');
        folder[n] = '\0';
        folder[strcspn(folder, "\n")] = '\0';
        fkos_log("[funkey] power-off (%s): Instant Play: '%s save %s', which runs '%s now'; FunKey-OS's program "
                 "folder is %s, so the next boot runs %s/%s",
                 who, g_instant_play, g_relaunch, g_powerdown, folder, folder, base ? base + 1 : g_relaunch);
    } else {
        fkos_log("[funkey] power-off (%s): Instant Play: '%s save %s', which runs '%s now'; FunKey-OS's program "
                 "folder unknown (no %s)",
                 who, g_instant_play, g_relaunch, g_powerdown, PID_PATH);
    }
}

/* Power off: Instant Play's `instant_play save <launcher>` in place of this process, which records the relaunch for
   the next boot and runs `powerdown now` itself; `powerdown now` if there is no launcher or instant_play can't run.
   Prepares the process for exec: FunKey-OS remounts the SD card read-only before powering off, which a file still
   open for writing there (the launcher's log, which stdout and stderr go to) would prevent. Returns only if nothing
   could be run. */
static void exec_poweroff(void)
{
    struct sigaction nothing;
    sigset_t stop = stop_signals();
    int log_fd = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 3);
    int null_fd = open("/dev/null", O_WRONLY | O_CLOEXEC);
    const char *argv[4];
    int fd, err;

    /* Late signals are caught by a handler that does nothing until the exec (which puts caught signals back to
       their defaults). */
    memset(&nothing, 0, sizeof(nothing));
    nothing.sa_handler = ignore_signal;
    sigemptyset(&nothing.sa_mask);
    sigaction(SIGUSR1, &nothing, NULL);
    sigaction(SIGTERM, &nothing, NULL);
    sigaction(SIGINT, &nothing, NULL);
    sigaction(SIGHUP, &nothing, NULL);
    signal(SIGPIPE, SIG_DFL);
    pthread_sigmask(SIG_UNBLOCK, &stop, NULL);

    if (null_fd >= 0) {
        dup2(null_fd, STDOUT_FILENO);
        dup2(null_fd, STDERR_FILENO);
        close(null_fd);
    }
    for (fd = 3; fd < 1024; fd++)
        fcntl(fd, F_SETFD, FD_CLOEXEC);

    if (g_relaunch[0]) {
        argv[0] = g_instant_play;
        argv[1] = "save";
        argv[2] = g_relaunch;
        argv[3] = NULL;
        exec_command(argv);
        /* (the log is still open through log_fd, which the next exec closes) */
        log_to(log_fd, "[funkey] power-off: could not run '%s save %s' (%s): '%s now' instead, no Instant Play",
               g_instant_play, g_relaunch, strerror(errno), g_powerdown);
    }
    argv[0] = g_powerdown;
    argv[1] = "now";
    argv[2] = NULL;
    exec_command(argv);

    err = errno;
    if (log_fd >= 0) {
        dup2(log_fd, STDOUT_FILENO);
        dup2(log_fd, STDERR_FILENO);
        close(log_fd);
    }
    fkos_log("[funkey] power-off: could not run '%s now' (%s): the console stays on", g_powerdown, strerror(err));
}

/* The settings write the main loop may have under way, for WRITE_WAIT_SECONDS at most: neither cut short (an empty
   file) nor left open for writing on the card when the process is replaced. The caller has set STAGE_WATCHDOG
   first, so no write starts after this looks (fkos_poweroff_may_write_settings()). */
static void wait_for_settings_write(void)
{
    double until = now() + WRITE_WAIT_SECONDS;
    struct timespec ts = { 0, 10 * 1000 * 1000 };
    if (!LOAD(g_settings_writing))
        return;
    while (LOAD(g_settings_writing) && now() < until)
        nanosleep(&ts, NULL);
    fkos_log("[funkey] power-off: the main loop was writing the settings: %s", LOAD(g_settings_writing)
             ? "still not done, powering off anyway" : "done, waited for");
}

/* Power off from the signal thread (the watchdog, or a power-off during loading): never returns. */
static void power_off_here(const char *who)
{
    struct sched_param normal;
    wait_for_settings_write();
    if (!g_takeover) {
        fkos_log("[funkey] (not a FunKey) would run: %s; ending the program",
                 g_relaunch[0] ? "instant_play save <launcher>" : "powerdown now");
        _exit(128 + SIGUSR1);
    }
    kill_scheduled_poweroffs();
    sync();
    fkos_restore_spi_power();
    /* exec keeps the thread's priority: FunKey-OS's scripts must not run in real time. */
    memset(&normal, 0, sizeof(normal));
    pthread_setschedparam(pthread_self(), SCHED_OTHER, &normal);
    log_handover(who);
    exec_poweroff();
    _exit(128 + SIGUSR1);
}

static void watchdog(int stage)
{
    int written = LOAD(g_settings_written);
    if (stage == STAGE_REQUESTED) {
        int expected = STAGE_REQUESTED;
        if (!CAS(g_stage, &expected, STAGE_WATCHDOG))
            return;
        fkos_log("[funkey] power-off watchdog: the game hasn't stopped %.0f ms after the signal; powering off, the "
                 "settings %s",
                 (now() - g_poweroff_time) * 1000, written ? "written" : "NOT written");
    } else {
        fkos_log("[funkey] power-off watchdog: still not powered off %.0f ms after the signal; powering off from here",
                 (now() - g_poweroff_time) * 1000);
    }
    power_off_here("the watchdog");
}

/* A power-off before the main loop turns: the game is loading, nothing is unsaved, and nothing else would serve it
   before the watchdog. Powers off at once, unless the main loop has started meanwhile. */
static void power_off_during_loading(void)
{
    int loading = LOOP_LOADING, requested = STAGE_REQUESTED;
    if (!CAS(g_loop, &loading, LOOP_POWERING_OFF))
        return; /* the main loop turns: it has it */
    if (!CAS(g_stage, &requested, STAGE_WATCHDOG))
        return;
    fkos_log("[funkey] power-off during loading (the main loop has not started, nothing to write): powering off at "
             "once, %.0f ms after the signal",
             (now() - g_poweroff_time) * 1000);
    power_off_here("during loading");
}

static void on_signal(int sig, const siginfo_t *info)
{
    int none = 0;
    if (sig == SIGUSR1) {
        int stage = LOAD(g_stage);
        if (stage == STAGE_NONE) {
            take_over_poweroff(info);
            if (LOAD(g_loop) == LOOP_LOADING)
                power_off_during_loading();
        } else if (g_takeover) {
            /* Each of FunKey-OS's triggers (power button, lid, low battery) schedules a power-off of its own. */
            int killed = kill_scheduled_poweroffs();
            fkos_log("[funkey] power-off signal again (from PID %d): %d scheduled power-off(s) ended",
                     (int) info->si_pid, killed);
        }
        return;
    }
    if (LOAD(g_stage) != STAGE_NONE)
        return; /* powering off already */
    if (CAS(g_stop_signal, &none, sig)) {
        fkos_log("[funkey] signal %d from PID %d: quitting", sig, (int) info->si_pid);
        return;
    }
    /* A second one: the main loop hasn't stopped. */
    fkos_log("[funkey] signal %d again: quitting at once", sig);
    fkos_restore_spi_power();
    _exit(128 + sig);
}

static void *signal_thread(void *arg)
{
    sigset_t set = stop_signals();
    (void) arg;
    for (;;) {
        siginfo_t info;
        int sig, stage = LOAD(g_stage);
        memset(&info, 0, sizeof(info));
        if (stage == STAGE_REQUESTED || stage == STAGE_MAIN) {
            double due, left, wait;
            struct timespec ts;
            reap_handle();
            due = g_poweroff_time + (stage == STAGE_REQUESTED ? g_watchdog_seconds : g_main_finish_seconds);
            left = due - now();
            if (left <= 0) {
                watchdog(stage);
                continue;
            }
            wait = left < 0.05 ? left : 0.05;
            ts.tv_sec = (time_t) wait;
            ts.tv_nsec = (long) ((wait - (time_t) wait) * 1e9);
            sig = sigtimedwait(&set, &info, &ts);
        } else {
            sig = sigwaitinfo(&set, &info);
        }
        if (sig > 0)
            on_signal(sig, &info);
    }
    return NULL;
}

static void start_signal_thread(void)
{
    static const struct {
        int policy; /* -1: inherited */
        const char *name;
    } attempts[] = {
        { SCHED_FIFO | SCHED_RESET_ON_FORK, "SCHED_FIFO" }, /* musl passes the flag on to the kernel */
        { SCHED_FIFO, "SCHED_FIFO (no reset on fork)" },
        { -1, "normal priority" },
    };
    pthread_t thread;
    pthread_attr_t actual;
    const char *got = NULL, *locked = "stack not locked";
    size_t i;

    for (i = 0; i < sizeof(attempts) / sizeof(attempts[0]) && got == NULL; i++) {
        pthread_attr_t attr;
        int err = 0;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, SIGNAL_STACK_BYTES);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (attempts[i].policy >= 0) {
            struct sched_param param;
            memset(&param, 0, sizeof(param));
            param.sched_priority = SIGNAL_PRIORITY;
            err = pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
            if (!err)
                err = pthread_attr_setschedpolicy(&attr, attempts[i].policy);
            if (!err)
                err = pthread_attr_setschedparam(&attr, &param);
        }
        if (!err && pthread_create(&thread, &attr, signal_thread, NULL) == 0)
            got = attempts[i].name;
        pthread_attr_destroy(&attr);
    }
    if (got == NULL) {
        snprintf(g_report, sizeof(g_report), "NO signal thread: power-off and stop signals are lost");
        return;
    }

    /* Its stack in memory for good: it must answer within 0.1 s even while the game's memory is being swapped. */
    if (pthread_getattr_np(thread, &actual) == 0) {
        void *stack;
        size_t size;
        if (pthread_attr_getstack(&actual, &stack, &size) == 0 && mlock(stack, size) == 0)
            locked = "stack locked";
        pthread_attr_destroy(&actual);
    }
    snprintf(g_report, sizeof(g_report), "signal thread at %s, %s", got, locked);
}

/* The launcher Instant Play relaunches: `name` in the program's own folder, if it is there and can be run */
static void find_relaunch(const char *name)
{
    char exe[sizeof(g_relaunch)];
    size_t folder, length;
    ssize_t n;
    char *slash;

    g_relaunch[0] = '\0';
    if (name == NULL || !*name)
        return;
    n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0 || (size_t) n >= sizeof(exe) - 1)
        return;
    exe[n] = '\0';
    if ((slash = strrchr(exe, '/')) == NULL)
        return;
    folder = (size_t) (slash + 1 - exe);
    length = strlen(name);
    if (folder + length >= sizeof(g_relaunch))
        return;
    memcpy(g_relaunch, exe, folder);
    memcpy(g_relaunch + folder, name, length + 1);
    if (access(g_relaunch, X_OK) != 0)
        g_relaunch[0] = '\0';
}

/* On a FunKey, the FunKey build at GAME_NICE: this thread's nice value, which the threads started later (the signal
   thread, SDL's sound thread) take from it, as do the commands the game runs */
static void set_game_nice(void)
{
#ifdef FUNKEY_TARGET
    int before;
    if (!fkos_is_funkey())
        return;
    errno = 0;
    before = getpriority(PRIO_PROCESS, 0);
    if (errno != 0)
        before = 0;
    if (setpriority(PRIO_PROCESS, 0, GAME_NICE) == 0)
        snprintf(g_nice_report, sizeof(g_nice_report), "the game's threads at nice %d (was %d), before "
                 "FunKey-OS's programs", GAME_NICE, before);
    else
        snprintf(g_nice_report, sizeof(g_nice_report), "the game's threads NOT at nice %d (%s), still at %d",
                 GAME_NICE, strerror(errno), before);
#endif
}

void fkos_init(const char *launcher)
{
    const char *env, *base;
    sigset_t stop = stop_signals();

    pthread_sigmask(SIG_BLOCK, &stop, NULL);
    signal(SIGPIPE, SIG_IGN);
    set_game_nice(); /* (before any other thread exists, so that they all have it) */

    g_takeover = fkos_is_funkey();
    if ((env = getenv("FUNKEY_POWERDOWN")) != NULL && *env) {
        g_powerdown = env;
        g_takeover = 1;
    }
    if ((env = getenv("FUNKEY_INSTANT_PLAY")) != NULL && *env)
        g_instant_play = env;
    find_relaunch(launcher);
    if ((env = getenv("FUNKEY_NOTIFICATION")) != NULL && *env)
        g_notification = env;
    if ((env = getenv("FUNKEY_TEST_WATCHDOG_SECONDS")) != NULL && atof(env) > 0) {
        g_watchdog_seconds = atof(env);
        g_main_finish_seconds = g_watchdog_seconds + (MAIN_FINISH_SECONDS - WATCHDOG_SECONDS);
    }
    base = strrchr(g_powerdown, '/');
    snprintf(g_schedule_pattern, sizeof(g_schedule_pattern), "%s schedule", base ? base + 1 : g_powerdown);

    start_signal_thread();
}

void fkos_describe(void)
{
    fkos_log("[funkey] %s; power-off %s", g_report,
             g_takeover ? "taken over from FunKey-OS" : "not taken over (not a FunKey, no FUNKEY_POWERDOWN)");
    if (g_nice_report[0])
        fkos_log("[funkey] %s", g_nice_report);
    if (g_takeover) {
        if (g_relaunch[0])
            fkos_log("[funkey] Instant Play: a power-off hands over to '%s save %s', so that the next boot starts "
                     "the game again",
                     g_instant_play, g_relaunch);
        else
            fkos_log("[funkey] Instant Play: none (no launcher next to the program); a power-off runs '%s now'",
                     g_powerdown);
    }
    if (g_watchdog_seconds != WATCHDOG_SECONDS)
        fkos_log("[funkey] test: power-off watchdog after %.1f s instead of %.1f s", g_watchdog_seconds,
                 WATCHDOG_SECONDS);
}

int fkos_stop_requested(void)
{
    return LOAD(g_stop_signal) != 0;
}

int fkos_poweroff_requested(void)
{
    return LOAD(g_stage) != STAGE_NONE;
}

double fkos_poweroff_seconds(void)
{
    return fkos_poweroff_requested() ? now() - g_poweroff_time : 0;
}

int fkos_poweroff_may_write_settings(void)
{
    /* (writing first, then the stage; the watchdog does the other way round: one of the two sees the other) */
    STORE(g_settings_writing, 1);
    if (LOAD(g_stage) == STAGE_WATCHDOG) {
        STORE(g_settings_writing, 0);
        return 0;
    }
    return 1;
}

void fkos_poweroff_settings_written(void)
{
    STORE(g_settings_written, 1);
    STORE(g_settings_writing, 0);
}

void fkos_finish_poweroff(void)
{
    int expected = STAGE_REQUESTED;
    if (!CAS(g_stage, &expected, STAGE_MAIN)) {
        if (expected != STAGE_WATCHDOG)
            return;
        for (;;) /* the watchdog has it and will end this process */
            pause();
    }
    fflush(NULL);
    fkos_log("[funkey] power-off: finishing %.0f ms after the signal, the settings %s",
             (now() - g_poweroff_time) * 1000, LOAD(g_settings_written) ? "written" : "NOT written");
    if (!g_takeover) {
        fkos_log("[funkey] (not a FunKey) would run: %s", g_relaunch[0] ? "instant_play save <launcher>"
                                                                       : "powerdown now");
        return;
    }
    sync();
    fkos_restore_spi_power();
    reap_handle();
    log_handover("the main loop");
    exec_poweroff();
}

void fkos_main_loop_turns(void)
{
    static int turning; /* (the main thread's own) */
    int loading = LOOP_LOADING;
    if (turning)
        return;
    if (CAS(g_loop, &loading, LOOP_TURNING)) {
        turning = 1;
        return;
    }
    for (;;) /* a power-off came during loading: the signal thread is powering off */
        pause();
}

/* ---- the amplifier, the volume, the brightness ---------------------------------------------------------------- */

/* FunKey-OS's command `name`, or its stand-in named by the environment variable `env_name`; NULL where there is
   neither (not a FunKey) */
static const char *fkos_command(const char *name, const char *env_name)
{
    const char *env = getenv(env_name);
    if (env != NULL && *env)
        return env;
    return fkos_is_funkey() ? name : NULL;
}

int fkos_amp(int on)
{
    const char *cmd = fkos_command("audio_amp", "FUNKEY_AUDIO_AMP");
    return cmd != NULL ? run_command(cmd, on ? "on" : "off", NULL, NULL, 0) : FKOS_NOT_HERE;
}

int fkos_amp_on(void)
{
    int status = fkos_amp(1);
    return status >= 0 ? status : -1;
}

static int get_percent(const char *name, const char *env_name, int *percent)
{
    const char *cmd = fkos_command(name, env_name);
    char out[32];
    int status;
    if (cmd == NULL)
        return FKOS_NOT_HERE;
    status = run_command(cmd, "get", NULL, out, sizeof(out));
    if (status == 0) {
        if (out[0] < '0' || out[0] > '9')
            return 255; /* (it said nothing usable: a failure) */
        *percent = atoi(out) > 100 ? 100 : atoi(out);
    }
    return status;
}

static int set_percent(const char *name, const char *env_name, int percent)
{
    const char *cmd = fkos_command(name, env_name);
    char value[16];
    if (cmd == NULL)
        return FKOS_NOT_HERE;
    snprintf(value, sizeof(value), "%d", percent < 0 ? 0 : percent > 100 ? 100 : percent);
    return run_command(cmd, "set", value, NULL, 0);
}

int fkos_volume_get(int *percent)
{
    return get_percent("volume", "FUNKEY_VOLUME", percent);
}

int fkos_volume_set(int percent)
{
    return set_percent("volume", "FUNKEY_VOLUME", percent);
}

int fkos_brightness_get(int *percent)
{
    return get_percent("brightness", "FUNKEY_BRIGHTNESS", percent);
}

int fkos_brightness_set(int percent)
{
    return set_percent("brightness", "FUNKEY_BRIGHTNESS", percent);
}

const char *fkos_status_text(int status)
{
    static char texts[4][32]; /* (a few at a time can be in one log line) */
    static int next;
    char *text;
    if (status == 0)
        return "done";
    if (status == FKOS_NOT_HERE)
        return "not run (not a FunKey)";
    if (status == FKOS_NOT_RUN)
        return "could not be run";
    text = texts[next];
    next = (next + 1) % 4;
    snprintf(text, sizeof(texts[0]), "FAILED (status %d)", status);
    return text;
}
