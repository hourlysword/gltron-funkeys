/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The FunKey menu, on the Menu button wherever it is pressed (keys.c), but not in the timedemo.
 *
 * Its look and handling are those of FunKey-OS's own emulators' menus (FunKey-Project's forks of them, and the
 * pictures and fonts in /usr/games/menu_resources on the console): one item at a time in a 180x140 box of light grey
 * (236) with rounded corners in the middle of the screen, the picture behind it darkened by black at 100/255, dark
 * grey text (85) in Open Sans Bold, 22 pixels for the item and 16 for its value (text.h), 20x13 arrows above and
 * below the box, the volume and the brightness as ten bars, the next item sliding in 30 pixels a picture at 50
 * pictures a second. All drawn here, the box and the arrows too, into the 240x240 picture the layer shows
 * (video_system.c), not through OpenGL.
 *
 * The items: VOLUME and BRIGHTNESS (FunKey-OS's own, through its `volume` and `brightness` commands in steps of 10,
 * as its emulators' menus set them; FunKey-OS keeps them for the next boot), SHOW FPS (the game's own setting
 * show_fps, kept in its settings file; upstream's HUD draws the number), EXIT GAME (the settings written and the game
 * ended, funkey_quit(), with no credits). Up and Down move between the items, Left and Right change the value, A
 * switches SHOW FPS (Left and Right do too) and asks "Are you sure ?" before EXIT GAME, B takes the question back,
 * Menu (or B outside a question) closes the menu. Up, Down, Left and Right repeat when held.
 *
 * The menu is a screen of the main loop's own (SystemRegisterCallbacks()), put in front of the one it opens over,
 * which is put back as it was when it closes: the game's menus, the pause screen, the credits, a key prompt. The main
 * loop keeps turning meanwhile, so that it serves the power-off and the stop signals (funkey_loop()) and scripted
 * keys (GLTRON_SCRIPT) as in play, while the screen under the menu does nothing. A round is first paused as Start
 * pauses it (RETURN_GAME_PAUSE, upstream's pause screen, whose clock stands still), and the menu opens over its pause
 * screen at the main loop's next turn: when the menu closes the round waits there, to be resumed with Start. Dropping
 * the player straight back into a round, which moves fast, would crash them.
 *
 * Sound as FunKey-OS's emulators have it: the speaker's amplifier off while the menu is open (`audio_amp off`) and on
 * again when it closes (`audio_amp on`, which FunKey-OS leaves off at volume 0). The game's mixer is paused as well
 * (SDL_PauseAudio()): `volume set` switches the amplifier back on by itself, and the game's music should not run on
 * behind the menu; it goes on from where it stopped when the menu closes.
 *
 * What it does goes to the log: opened (over what, what the volume and brightness are), each change with the
 * command's result, the question, closed.
 *
 * For tests, f12 (a key no button sends; scripts use it for screenshots) writes the picture shown, menu included, to
 * funkey-menu-<n>.bmp in the game's screenshot folder.
 *
 * Adapted from my other FunKey S projects.
 */
#include "fkos.h"
#include "funkey.h"
#include "layer.h"
#include "log.h"
#include "text.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "SDL.h"
#include "base/nebu_system.h"
#include "configuration/configuration.h"
#include "configuration/settings.h"
#include "filesystem/path.h"
#include "game/game.h"
#include "input/nebu_input_system.h"
#include "video/nebu_video_system.h"

#define W FUNKEY_SCREEN_W
#define H FUNKEY_SCREEN_H
#define PIXELS (W * H)

#define TICK 0.02     /* 50 turns a second while the menu is open */
#define SCROLL_PX 30  /* the next item slides in over 8 pictures */
#define BOX_W 180
#define BOX_H 140
#define BOX_X ((W - BOX_W) / 2)
#define BOX_Y ((H - BOX_H) / 2)
#define BOX_RADIUS 5
#define LINE 18       /* lines of text, from the box's middle */
#define TEXT_RGB 0x555555
#define BOX_RGB 0xececec
#define DIM 155       /* what is left of the picture behind (black at 100/255 over it) */
#define ARROW_W 20
#define ARROW_H 13
#define BAR_W 100
#define BAR_H 20
#define BARS 10
#define STEP 10       /* volume and brightness, percent */
#define REPEAT_FIRST 0.5 /* a held direction repeats after 0.5 s... */
#define REPEAT_NEXT 0.1  /* ...every 0.1 s */
#define REFRESH 0.3   /* the picture handed to the display again this often (the driver draws its overlay then) */

enum item { ITEM_VOLUME, ITEM_BRIGHTNESS, ITEM_FPS, ITEM_EXIT, ITEM_COUNT };
static const char *const titles[ITEM_COUNT] = { "VOLUME", "BRIGHTNESS", "SHOW FPS", "EXIT GAME" };
/* The item's name, in lines from the box's middle */
static const int title_lines[ITEM_COUNT] = { -1, -1, -1, 0 };

enum { K_UP, K_DOWN, K_LEFT, K_RIGHT, K_A, K_B, K_COUNT };

static void menu_display(void);
static void menu_idle(void);
static void menu_keyboard(int state, int key, int x, int y);
static void menu_mouse(int buttons, int state, int x, int y);
static void menu_mouse_motion(int x, int y);

static char menu_name[] = "funkey menu";
static Callbacks menu_callbacks = {
    menu_display, menu_idle, menu_keyboard, NULL, NULL, NULL, menu_mouse, menu_mouse_motion, menu_name
};

static struct {
    int open;
    int pending;     /* asked for in a round: opens once the round's pause screen is in front */
    Callbacks *under; /* the screen it opened over */
    double opened_at;
    uint16_t *dim;   /* the picture it opened over, darkened */
    uint16_t *out;   /* the picture shown */
    int item;        /* the item shown (kept from one opening to the next) */
    int prev;        /* sliding from this item... */
    int slide;       /* ...down the list (1) or up (-1), 0 when not */
    int offset;      /* pixels slid so far */
    int confirm;     /* "Are you sure ?" */
    int volume, brightness; /* -1: unknown */
    int mixer_paused; /* the menu paused the mixer */
    int redraw;
    double next_turn, shown_at;
    struct {
        int down;
        double since, repeated;
    } keys[K_COUNT];
} m = { .item = ITEM_VOLUME };

static unsigned char corner[BOX_RADIUS][BOX_RADIUS]; /* the box's top left corner, coverage */
static unsigned char arrow[ARROW_H][ARROW_W];        /* the arrow pointing up, coverage */

/* ---- drawing ------------------------------------------------------------------------------------------------- */

static uint16_t rgb565(uint32_t rgb)
{
    return (uint16_t) (((rgb >> 19) & 31) << 11 | ((rgb >> 10) & 63) << 5 | ((rgb >> 3) & 31));
}

static uint16_t dimmed(uint16_t p)
{
    int r = p >> 11, g = (p >> 5) & 63, b = p & 31;
    return (uint16_t) ((r * DIM / 255) << 11 | (g * DIM / 255) << 5 | (b * DIM / 255));
}

/* The coverage of the corner's pixels and of the arrow's, from 4x4 points in each */
static void make_shapes(void)
{
    static int done;
    int x, y, sx, sy;
    if (done)
        return;
    for (y = 0; y < BOX_RADIUS; y++)
        for (x = 0; x < BOX_RADIUS; x++) {
            int n = 0;
            for (sy = 0; sy < 4; sy++)
                for (sx = 0; sx < 4; sx++) {
                    float dx = BOX_RADIUS - (x + (sx + 0.5f) / 4), dy = BOX_RADIUS - (y + (sy + 0.5f) / 4);
                    n += dx * dx + dy * dy <= BOX_RADIUS * BOX_RADIUS;
                }
            corner[y][x] = (unsigned char) (n * 255 / 16);
        }
    for (y = 0; y < ARROW_H; y++)
        for (x = 0; x < ARROW_W; x++) {
            int n = 0;
            for (sy = 0; sy < 4; sy++)
                for (sx = 0; sx < 4; sx++) {
                    float px = x + (sx + 0.5f) / 4 - ARROW_W / 2.0f, py = y + (sy + 0.5f) / 4;
                    float half = 1.0f + 0.85f * py;
                    n += px >= -half && px <= half;
                }
            arrow[y][x] = (unsigned char) (n * 255 / 16);
        }
    done = 1;
}

static void fill(int x, int y, int w, int h, uint32_t rgb)
{
    uint16_t c = rgb565(rgb);
    int i, j;
    for (j = y < 0 ? 0 : y; j < y + h && j < H; j++)
        for (i = x < 0 ? 0 : x; i < x + w && i < W; i++)
            m.out[j * W + i] = c;
}

static int box_alpha(int x, int y)
{
    int cx = x < BOX_RADIUS ? x : x >= BOX_W - BOX_RADIUS ? BOX_W - 1 - x : -1;
    int cy = y < BOX_RADIUS ? y : y >= BOX_H - BOX_RADIUS ? BOX_H - 1 - y : -1;
    return cx < 0 || cy < 0 ? 255 : corner[cy][cx];
}

static void draw_box(int dy)
{
    uint16_t c = rgb565(BOX_RGB);
    int x, y;
    for (y = 0; y < BOX_H; y++) {
        int py = BOX_Y + dy + y;
        uint16_t *row;
        if (py < 0 || py >= H)
            continue;
        row = m.out + py * W + BOX_X;
        for (x = 0; x < BOX_W; x++) {
            int a = box_alpha(x, y);
            if (a == 255)
                row[x] = c;
            else if (a > 0)
                row[x] = text_blend(row[x], BOX_RGB, a);
        }
    }
}

static void draw_arrows(void)
{
    int x0 = (W - ARROW_W) / 2, top = (H - BOX_H) / 4 - ARROW_H / 2;
    int bottom = H - (H - BOX_H) / 4 - ARROW_H / 2, x, y;
    for (y = 0; y < ARROW_H; y++)
        for (x = 0; x < ARROW_W; x++) {
            int a = arrow[y][x];
            uint16_t *up = &m.out[(top + y) * W + x0 + x];
            uint16_t *down = &m.out[(bottom + ARROW_H - 1 - y) * W + x0 + x];
            if (a > 0) {
                *up = text_blend(*up, BOX_RGB, a);
                *down = text_blend(*down, BOX_RGB, a);
            }
        }
}

/* Text in the middle of the screen across, `line` pixels below its middle, dy pixels below that */
static void centered(enum text_font font, int line, int dy, const char *s)
{
    int x, y;
    if (font == FONT_TITLE && text_width(font, s) > BOX_W - 8)
        font = FONT_INFO;
    x = (W - text_width(font, s)) / 2;
    y = H / 2 - text_height(font) / 2 + line + dy;
    text_draw(m.out, W, W, H, font, x, y, s, TEXT_RGB);
}

static void draw_bar(int dy, int percent)
{
    int bar_w = (BAR_W / BARS) * 3 / 4 + 1, gap = bar_w / 3, i;
    int x0 = (W - BAR_W) / 2, y0 = H / 2 - BAR_H / 2 + LINE + dy;
    int full = percent < 0 ? 0 : BARS * percent / 100;
    for (i = 0; i < BARS; i++) {
        int x = x0 + i * (bar_w + gap);
        fill(x, y0, bar_w, BAR_H, TEXT_RGB);
        if (i >= full)
            fill(x + 1, y0 + 1, bar_w - 2, BAR_H - 2, BOX_RGB);
    }
}

/* An item in its box, dy pixels below its place */
static void draw_item(int item, int dy)
{
    draw_box(dy);
    centered(FONT_TITLE, title_lines[item] * LINE, dy, titles[item]);
    switch (item) {
    case ITEM_VOLUME:
        draw_bar(dy, m.volume);
        break;
    case ITEM_BRIGHTNESS:
        draw_bar(dy, m.brightness);
        break;
    case ITEM_FPS:
        centered(FONT_INFO, LINE, dy, getSettingi("show_fps") ? "<   ON   >" : "<   OFF   >");
        break;
    case ITEM_EXIT:
        if (m.confirm && item == m.item)
            centered(FONT_INFO, 2 * LINE, dy, "Are you sure ?");
        break;
    }
}

static void draw(void)
{
    memcpy(m.out, m.dim, PIXELS * sizeof(uint16_t));
    if (m.slide == 0) {
        draw_item(m.item, 0);
        draw_arrows();
    } else {
        int s = m.slide * m.offset;
        draw_item(m.prev, -s);
        draw_item(m.item, s > 0 ? H - s : -(H + s));
    }
}

/* ---- what the menu does --------------------------------------------------------------------------------------- */

static const char *screen_name(const Callbacks *cb)
{
    static const struct {
        const char *name, *said;
    } names[] = {
        { "pause", "the round's pause screen" }, { "gui", "the game's menus" }, { "credits", "the credits" },
        { "configure", "a key prompt" },         { "prompt", "the prompt" },    { "game", "the round" },
    };
    size_t i;
    if (cb == NULL || cb->name == NULL)
        return "nothing";
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (strcmp(cb->name, names[i].name) == 0)
            return names[i].said;
    return cb->name;
}

/* A round is under the menu (its pause screen, the round not over): its clock, for the log */
static int round_under(void)
{
    return m.under != NULL && m.under->name != NULL && strcmp(m.under->name, "pause") == 0 && game != NULL &&
           game->pauseflag == PAUSE_GAME_SUSPENDED;
}

static int clamp_percent(int value)
{
    return value < 0 ? 0 : value > 100 ? 100 : value;
}

static void toggle_fps(void)
{
    int on = !getSettingi("show_fps");
    setSettingi("show_fps", on);
    updateSettingsCache(); /* (the HUD reads the setting from there) */
    funkey_log("menu: SHOW FPS %s (show_fps = %d)", on ? "on" : "off", on);
}

/* Left or Right on the item shown */
static void change(int dir)
{
    int status, value;
    switch (m.item) {
    case ITEM_VOLUME:
        if (m.volume < 0) {
            funkey_log("menu: VOLUME unknown: not changed");
            break;
        }
        value = clamp_percent(m.volume + dir * STEP);
        if (value == m.volume)
            break;
        status = fkos_volume_set(value);
        funkey_log("menu: VOLUME %d: 'volume set %d' %s", value, value, fkos_status_text(status));
        if (status == 0)
            m.volume = value;
        break;
    case ITEM_BRIGHTNESS:
        if (m.brightness < 0) {
            funkey_log("menu: BRIGHTNESS unknown: not changed");
            break;
        }
        value = clamp_percent(m.brightness + dir * STEP);
        if (value == m.brightness)
            break;
        status = fkos_brightness_set(value);
        funkey_log("menu: BRIGHTNESS %d: 'brightness set %d' %s", value, value, fkos_status_text(status));
        if (status == 0)
            m.brightness = value;
        break;
    case ITEM_FPS:
        toggle_fps();
        break;
    }
    if (m.confirm)
        funkey_log("menu: the question taken back");
    m.confirm = 0;
    m.redraw = 1;
}

/* Up or Down: the next item slides in */
static void move(int dir)
{
    if (m.confirm)
        funkey_log("menu: the question taken back");
    m.prev = m.item;
    m.item = (m.item + dir + ITEM_COUNT) % ITEM_COUNT;
    m.slide = dir;
    m.offset = 0;
    m.confirm = 0;
    m.redraw = 1;
}

static void close_menu(const char *why);

/* A */
static void choose(void)
{
    switch (m.item) {
    case ITEM_FPS:
        toggle_fps();
        break;
    case ITEM_EXIT:
        if (!m.confirm) {
            m.confirm = 1;
            funkey_log("menu: EXIT GAME: Are you sure ?");
            break;
        }
        funkey_log("menu: EXIT GAME: confirmed, %.1f s after it opened", funkey_now() - m.opened_at);
        funkey_quit("EXIT GAME in the FunKey menu"); /* does not return */
        break;
    }
    m.redraw = 1;
}

/* B: the question taken back, or the menu closed */
static void back(void)
{
    if (m.confirm) {
        m.confirm = 0;
        m.redraw = 1;
        funkey_log("menu: the question taken back");
    } else {
        close_menu("B");
    }
}

static void press(int k)
{
    if (m.slide != 0 && (k == K_UP || k == K_DOWN)) {
        m.slide = m.offset = 0; /* the slide under way ends at once */
    }
    switch (k) {
    case K_UP: move(-1); break;
    case K_DOWN: move(1); break;
    case K_LEFT: change(-1); break;
    case K_RIGHT: change(1); break;
    case K_A: choose(); break;
    case K_B: back(); break;
    }
}

/* ---- the menu as a screen of the main loop -------------------------------------------------------------------- */

/* For tests (f12): the picture shown, as a BMP file in the screenshot folder */
static void save_picture(void)
{
    static int n;
    const char *dir = getDirectory(PATH_SNAPSHOTS);
    char path[1024];
    SDL_Surface *s;
    if (dir == NULL || m.out == NULL)
        return;
    snprintf(path, sizeof(path), "%s/funkey-menu-%02d.bmp", dir, ++n);
    s = SDL_CreateRGBSurfaceFrom(m.out, W, H, 16, W * 2, 0xF800, 0x07E0, 0x001F, 0);
    if (s == NULL)
        return;
    funkey_log("menu: the picture written to %s%s", path, SDL_SaveBMP(s, path) == 0 ? "" : " (FAILED)");
    SDL_FreeSurface(s);
}

static int key_of(int key)
{
    switch (key) {
    case 'u': case SDLK_UP: return K_UP;
    case 'd': case SDLK_DOWN: return K_DOWN;
    case 'l': case SDLK_LEFT: return K_LEFT;
    case 'r': case SDLK_RIGHT: return K_RIGHT;
    case 'a': case 13: return K_A;
    case 'b': case 27: return K_B;
    default: return -1;
    }
}

static void menu_keyboard(int state, int key, int x, int y)
{
    int k = key_of(key);
    (void) x;
    (void) y;
    if (!m.open)
        return;
    if (state != SYSTEM_KEYSTATE_DOWN) {
        if (k >= 0)
            m.keys[k].down = 0;
        return;
    }
    if (key == SDLK_F12) {
        save_picture();
        return;
    }
    if (k < 0)
        return;
    m.keys[k].down = 1;
    m.keys[k].since = m.keys[k].repeated = funkey_now();
    press(k);
}

static void menu_mouse(int buttons, int state, int x, int y)
{
    (void) buttons;
    (void) state;
    (void) x;
    (void) y;
}

static void menu_mouse_motion(int x, int y)
{
    (void) x;
    (void) y;
}

static void menu_display(void)
{
    if (!m.open)
        return;
    draw();
    funkey_video_show(m.out, W, H, W * 2);
    m.shown_at = funkey_now();
    m.redraw = 0;
}

static void sleep_until(double t)
{
    double left = t - funkey_now();
    struct timespec ts;
    if (left <= 0)
        return;
    ts.tv_sec = (time_t) left;
    ts.tv_nsec = (long) ((left - (double) ts.tv_sec) * 1e9);
    while (nanosleep(&ts, &ts) != 0) {
        /* interrupted: the rest */
    }
}

static void menu_idle(void)
{
    double t = funkey_now();
    int k;
    if (!m.open)
        return;
    if (m.slide != 0) {
        m.offset += SCROLL_PX;
        if (m.offset >= H)
            m.slide = m.offset = 0;
        m.redraw = 1;
    }
    for (k = K_UP; k <= K_RIGHT; k++)
        if (m.keys[k].down && t - m.keys[k].since >= REPEAT_FIRST && t - m.keys[k].repeated >= REPEAT_NEXT) {
            m.keys[k].repeated = t;
            press(k);
            if (!m.open)
                return;
        }
    if (m.redraw)
        SystemPostRedisplay();
    else if (t - m.shown_at >= REFRESH) {
        funkey_video_refresh();
        m.shown_at = t;
    }
    sleep_until(m.next_turn);
    t = funkey_now();
    m.next_turn = (m.next_turn > t - TICK ? m.next_turn : t) + TICK;
}

static void free_pictures(void)
{
    free(m.dim);
    free(m.out);
    m.dim = m.out = NULL;
}

static void open_menu(void)
{
    int w, h, pitch, x, y, amp, volume_status, brightness_status;
    const unsigned short *picture = funkey_video_picture(&w, &h, &pitch);
    char clock[64] = "";

    if (current == NULL)
        return;
    if (picture == NULL || w != W || h != H) {
        funkey_log("menu: not opened: no %dx%d picture to draw over", W, H);
        return;
    }
    m.dim = malloc(PIXELS * sizeof(uint16_t));
    m.out = malloc(PIXELS * sizeof(uint16_t));
    if (m.dim == NULL || m.out == NULL) {
        free_pictures();
        funkey_log("menu: not opened: no memory for its pictures");
        return;
    }
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++)
            m.dim[y * W + x] = dimmed(picture[y * (pitch / 2) + x]);
    make_shapes();

    m.under = current;
    SystemRegisterCallbacks(&menu_callbacks);
    m.open = 1;
    m.opened_at = funkey_now();
    m.prev = m.item;
    m.slide = m.offset = m.confirm = 0;
    memset(m.keys, 0, sizeof(m.keys));
    m.next_turn = 0;
    funkey_video_menu(1);
    if (round_under())
        snprintf(clock, sizeof(clock), " (paused at game time %.3f s)", game2->time.current / 1000.0);
    funkey_log("menu: opened over %s%s, on %s", screen_name(m.under), clock, titles[m.item]);

    /* sound off */
    amp = fkos_amp(0);
    m.mixer_paused = SDL_GetAudioStatus() == SDL_AUDIO_PLAYING;
    if (m.mixer_paused)
        SDL_PauseAudio(1);
    funkey_log("menu: sound off: 'audio_amp off' %s, the mixer %s", fkos_status_text(amp),
               m.mixer_paused ? "paused" : "not playing");

    m.volume = m.brightness = -1;
    volume_status = fkos_volume_get(&m.volume);
    if (volume_status != 0)
        m.volume = -1;
    brightness_status = fkos_brightness_get(&m.brightness);
    if (brightness_status != 0)
        m.brightness = -1;
    funkey_log("menu: volume %d ('volume get' %s), brightness %d ('brightness get' %s); text: %s", m.volume,
               fkos_status_text(volume_status), m.brightness, fkos_status_text(brightness_status), text_source());

    m.redraw = 1;
    SystemPostRedisplay();
}

static void close_menu(const char *why)
{
    char clock[64] = "";
    int amp;
    if (!m.open)
        return;
    m.open = 0;
    SystemRegisterCallbacks(m.under);
    if (round_under())
        snprintf(clock, sizeof(clock), " (still at game time %.3f s: it waits for Start)",
                 game2->time.current / 1000.0);
    funkey_log("menu: closed (%s) after %.1f s, back to %s%s", why, funkey_now() - m.opened_at, screen_name(m.under),
               clock);

    /* sound back */
    amp = fkos_amp(1);
    if (m.mixer_paused)
        SDL_PauseAudio(0);
    funkey_log("menu: sound back: 'audio_amp on' %s, the mixer %s", fkos_status_text(amp),
               m.mixer_paused ? "playing again" : "as it was (not playing)");
    m.mixer_paused = 0;

    free_pictures();
    text_close();
    funkey_video_menu(0);
    SystemPostRedisplay();
}

void funkey_menu(void)
{
    static int told;
    if (funkey_timedemo()) {
        if (!told)
            funkey_log("menu: not in the timedemo");
        told = 1;
        return;
    }
    if (m.open) {
        close_menu("Menu");
        return;
    }
    if (m.pending || current == NULL)
        return;
    if (current->name != NULL && strcmp(current->name, "game") == 0) {
        /* A round: paused first, as Start pauses it; the menu opens over the pause screen at the next turn. */
        SystemExitLoop(RETURN_GAME_PAUSE);
        m.pending = 1;
        funkey_log("menu: the Menu button in a round at game time %.3f s: the round pauses first",
                   game2->time.current / 1000.0);
        return;
    }
    open_menu();
}

void funkey_menu_turn(void)
{
    if (!m.pending || current == NULL || current == &menu_callbacks)
        return;
    if (current->name != NULL && strcmp(current->name, "game") == 0)
        return; /* (not left yet) */
    m.pending = 0;
    open_menu();
}
