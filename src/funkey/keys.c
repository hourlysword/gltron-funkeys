/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The FunKey's buttons. They arrive as keyboard keys from FunKey-OS's button daemon: Up, Down, Left, Right u d l r,
 * A B X Y a b x y, L m, R n, Start s, Fn alone k, Menu q; Fn with Left, Down, Right, L, R j h i v o (the other Fn
 * combinations never reach the game). Scripted keys (GLTRON_SCRIPT) arrive the same way, so a script with these
 * letters plays as the buttons do.
 *
 * With the console's behaviour on, funkey_key() hands each screen the keys it understands:
 *   menus (gui):       Up, Down move; Left, Right change a value; A or Start confirm; B or Fn back
 *   play (game):       Start pauses, Fn opens the menu, X changes the camera with one player; every other button
 *                      (X too, with two players) goes to the game as it is, to be matched against settings.keys,
 *                      upstream's key bindings
 *   paused (pause):    Start resumes (or starts the next round), Fn opens the menu; nothing else
 *   key prompt (configure): Fn leaves it; any other button as it is: a binding records the FunKey's button itself,
 *                      and the menu refuses those the layer keeps (defaults.lua's funkey_refuse())
 *   the rest (credits, timedemo): as it is
 * Menu goes to funkey_menu() wherever it is pressed; the Fn combinations do nothing. Keys that are not the FunKey's
 * (f12 for a screenshot, from a script) pass as they are everywhere.
 *
 * In play the bindings come from upstream's data, settings.keys, so that they can be rebound from the game's own key
 * menu. The console's two layouts (defaults.lua), one player alone or players 1 and 2 sharing the buttons, are kept
 * in settings.funkey_keys; funkey_use_keys() copies the one that fits into settings.keys, keeping what was rebound
 * there, as soon as a button is pressed in a round with the other. The key menu loads the layout it shows the same
 * way.
 */
#include "funkey.h"
#include "layer.h"
#include "log.h"

#include <string.h>

#include "base/nebu_system.h"
#include "game/game.h"
#include "scripting/nebu_scripting.h"

/* The FunKey's buttons as keys */
#define KEY_UP SDLK_u
#define KEY_DOWN SDLK_d
#define KEY_LEFT SDLK_l
#define KEY_RIGHT SDLK_r
#define KEY_A SDLK_a
#define KEY_B SDLK_b
#define KEY_X SDLK_x
#define KEY_Y SDLK_y
#define KEY_L SDLK_m
#define KEY_R SDLK_n
#define KEY_START SDLK_s
#define KEY_FN SDLK_k
#define KEY_MENU SDLK_q

enum screen { SCREEN_OTHER, SCREEN_GAME, SCREEN_PAUSE, SCREEN_MENU, SCREEN_PROMPT, SCREEN_CONFIGURE };

/* The screen in front: the callback set the main loop runs */
static enum screen screen_now(void)
{
    static const struct {
        const char *name;
        enum screen screen;
    } screens[] = {
        { "game", SCREEN_GAME },     { "pause", SCREEN_PAUSE },         { "gui", SCREEN_MENU },
        { "prompt", SCREEN_PROMPT }, { "configure", SCREEN_CONFIGURE },
    };
    size_t i;
    if (current == NULL || current->name == NULL)
        return SCREEN_OTHER;
    for (i = 0; i < sizeof(screens) / sizeof(screens[0]); i++)
        if (strcmp(current->name, screens[i].name) == 0)
            return screens[i].screen;
    return SCREEN_OTHER;
}

static int is_button(int sym)
{
    switch (sym) {
    case KEY_UP: case KEY_DOWN: case KEY_LEFT: case KEY_RIGHT: case KEY_A: case KEY_B: case KEY_X: case KEY_Y:
    case KEY_L: case KEY_R: case KEY_START: case KEY_FN: case KEY_MENU:
    case SDLK_j: case SDLK_h: case SDLK_i: case SDLK_v: case SDLK_o:
        return 1;
    default:
        return 0;
    }
}

/* Players 1 and 2 human and nobody else: the two-player layout */
static int two_players(void)
{
    int i, humans = 0;
    if (game == NULL || game->players < 2)
        return 0;
    for (i = 0; i < game->players; i++)
        if (game->player[i].ai != NULL && game->player[i].ai->active == AI_HUMAN)
            humans |= 1 << i;
    return humans == 3;
}

/* The layout that fits the round into settings.keys (defaults.lua's funkey_use_keys(), which does nothing when it is
   there already). Asked at every button in a round: the game's key menu loads the layout it shows too. */
static void use_layout(int two)
{
    int swapped = 0;
    scripting_RunFormat("return funkey_use_keys and funkey_use_keys(\"%s\") or 0", two ? "two" : "one");
    scripting_GetIntegerResult(&swapped);
    if (swapped)
        funkey_log("buttons: the %s layout", two ? "two-player" : "one-player");
}

int funkey_key(int sym, int down)
{
    if (!funkey_console() || !is_button(sym))
        return sym;
    if (sym == KEY_MENU) {
        if (down)
            funkey_menu();
        return SDLK_UNKNOWN;
    }
    if (sym == SDLK_j || sym == SDLK_h || sym == SDLK_i || sym == SDLK_v || sym == SDLK_o)
        return SDLK_UNKNOWN;

    switch (screen_now()) {
    case SCREEN_MENU:
        switch (sym) {
        case KEY_UP: return SDLK_UP;
        case KEY_DOWN: return SDLK_DOWN;
        case KEY_LEFT: return SDLK_LEFT;
        case KEY_RIGHT: return SDLK_RIGHT;
        case KEY_A: case KEY_START: return SDLK_RETURN;
        case KEY_B: case KEY_FN: return SDLK_ESCAPE;
        default: return SDLK_UNKNOWN;
        }
    case SCREEN_GAME: {
        int two = two_players();
        use_layout(two);
        switch (sym) {
        case KEY_START: return SDLK_SPACE;
        case KEY_FN: return SDLK_ESCAPE;
        case KEY_X: return two ? sym : SDLK_F10;
        default: return sym;
        }
    }
    case SCREEN_PAUSE:
        switch (sym) {
        case KEY_START: return SDLK_SPACE;
        case KEY_FN: return SDLK_ESCAPE;
        default: return SDLK_UNKNOWN;
        }
    case SCREEN_PROMPT:
        return sym == KEY_FN || sym == KEY_B ? SDLK_ESCAPE : SDLK_UNKNOWN;
    case SCREEN_CONFIGURE:
        /* Fn leaves the prompt with nothing bound; the menu refuses the other buttons the layer keeps */
        return sym == KEY_FN ? SDLK_ESCAPE : sym;
    default: /* the credits, the timedemo */
        return sym;
    }
}
