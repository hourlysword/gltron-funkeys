/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A stand-in for FunKey-OS's button daemon (fkgpiod) in the test VM: a uinput keyboard set up as fkgpiod sets up its
 * own ("uinput-sample": keys 0-255, the left mouse button and relative axes, key repeat), which then presses the keys
 * given at the times given, and stays until it is killed.
 *
 * fkgpiod turns every FunKey button into a keyboard key (FunKey-OS's /etc/fkgpiod.conf): Up, Down, Left and Right
 * are u d l r, A B X Y are a b x y, L and R are m and n, Start s, Fn k and Menu q. The kernel's console keyboard
 * handler passes them to the foreground VT, where SDL 1.2's fbcon driver reads them, as on the console.
 *
 * usage: fakekeys <seconds>:<key>[:<hold seconds>]...
 *   seconds  since fakekeys started (decimals allowed)
 *   key      a FunKey button, as fkgpiod sends it: up down left right a b x y l r start fn menu, or an Fn
 *            combination fkgpiod turns into a key of its own: fn+left fn+down fn+right fn+l fn+r; or a Linux key
 *            code (linux/input-event-codes.h), e.g. 103 for the PC's Up arrow, 28 for Return, 1 for Esc
 *   hold     how long the key is held (default 0.1 s); presses may overlap, e.g. 40:a:3 41:left holds A (boost)
 *            and turns left meanwhile
 * e.g. fakekeys 30:down 36:a:0.3 presses Down at 30 s, then A for 0.3 s at 36 s.
 *
 * Built with the FunKey SDK by make-vm.sh; it runs from the VM's disk, with the console's C library.
 *
 * Adapted from my other FunKey S projects.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static const struct {
    const char *name;
    int code;
} buttons[] = {
    { "up", KEY_U },          { "down", KEY_D },      { "left", KEY_L },      { "right", KEY_R },
    { "a", KEY_A },           { "b", KEY_B },         { "x", KEY_X },         { "y", KEY_Y },
    { "l", KEY_M },           { "r", KEY_N },         { "start", KEY_S },     { "fn", KEY_K },
    { "menu", KEY_Q },        { "fn+left", KEY_J },   { "fn+down", KEY_H },   { "fn+right", KEY_I },
    { "fn+l", KEY_V },        { "fn+r", KEY_O },
};

struct event {
    long ms;   /* since the start */
    int code;
    int value; /* 1 pressed, 0 released */
    const char *spec;
};

static int compare_events(const void *a, const void *b)
{
    const struct event *x = a, *y = b;
    if (x->ms != y->ms)
        return x->ms < y->ms ? -1 : 1;
    return x->value - y->value; /* releases first */
}

static int key_code(const char *name)
{
    char *end;
    for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++)
        if (strcmp(name, buttons[i].name) == 0)
            return buttons[i].code;
    long code = strtol(name, &end, 10);
    return *name != '\0' && *end == '\0' && code > 0 && code < 256 ? (int)code : -1;
}

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* struct input_event as the kernel reads it: its time is two longs. The SDK's kernel headers (Linux 4.14) declare it
 * with a struct timeval, which musl 1.2 makes 64-bit on 32-bit ARM: written as is, the kernel would misread it. */
struct kernel_input_event {
    unsigned long sec, usec;
    unsigned short type, code;
    int value;
};

static void emit(int fd, int type, int code, int value)
{
    struct kernel_input_event event = { 0, 0, (unsigned short)type, (unsigned short)code, value };
    ssize_t n = write(fd, &event, sizeof(event));
    if (n != (ssize_t)sizeof(event))
        fprintf(stderr, "fakekeys: write: %zd of %zu bytes (%s)\n", n, sizeof(event), strerror(errno));
}

int main(int argc, char **argv)
{
    double start = now();
    struct event *events = calloc(2 * (argc > 1 ? argc - 1 : 1), sizeof(*events));
    int count = 0;

    for (int i = 1; i < argc; i++) {
        char name[32];
        double at, hold = 0.1;
        int n = sscanf(argv[i], "%lf:%31[^:]:%lf", &at, name, &hold);
        int code = n >= 2 ? key_code(name) : -1;
        if (code < 0 || at < 0 || hold <= 0) {
            fprintf(stderr, "fakekeys: not <seconds>:<key>[:<hold seconds>]: %s\n", argv[i]);
            return 2;
        }
        events[count++] = (struct event){ (long)(at * 1000 + 0.5), code, 1, argv[i] };
        events[count++] = (struct event){ (long)((at + hold) * 1000 + 0.5), code, 0, argv[i] };
    }
    qsort(events, count, sizeof(*events), compare_events);

    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        perror("fakekeys: /dev/uinput");
        return 1;
    }
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_EVBIT, EV_REP);
    ioctl(fd, UI_SET_KEYBIT, BTN_LEFT);
    ioctl(fd, UI_SET_EVBIT, EV_REL);
    ioctl(fd, UI_SET_RELBIT, REL_X);
    ioctl(fd, UI_SET_RELBIT, REL_Y);
    for (int key = 0; key < 256; key++)
        ioctl(fd, UI_SET_KEYBIT, key);
    struct uinput_setup setup;
    memset(&setup, 0, sizeof(setup));
    snprintf(setup.name, UINPUT_MAX_NAME_SIZE, "uinput-sample");
    setup.id.bustype = BUS_USB;
    setup.id.vendor = 1;
    setup.id.product = 1;
    setup.id.version = 1;
    if (ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        perror("fakekeys: creating the keyboard");
        return 1;
    }
    printf("fakekeys: keyboard created after %.3f s\n", now() - start);
    fflush(stdout);

    for (int i = 0; i < count; i++) {
        double due = start + events[i].ms / 1000.0;
        double wait;
        while ((wait = due - now()) > 0) {
            struct timespec ts = { (time_t)wait, (long)((wait - (time_t)wait) * 1e9) };
            if (nanosleep(&ts, NULL) != 0 && errno != EINTR)
                break;
        }
        emit(fd, EV_KEY, events[i].code, events[i].value);
        emit(fd, EV_SYN, SYN_REPORT, 0);
        printf("fakekeys: %.2f s: key %d %s (%s)\n", now() - start, events[i].code,
               events[i].value ? "pressed" : "released", events[i].spec);
        fflush(stdout);
    }
    /* Stay, as fkgpiod does: the keyboard (and the mouse SDL could find) remain. */
    for (;;)
        pause();
}
