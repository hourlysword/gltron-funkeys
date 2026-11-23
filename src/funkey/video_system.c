/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The game's window as a plain SDL 1.2 surface drawn by src/softgl. This replaces GLtron's nebu/video/video_system.c,
 * which asks SDL for an OpenGL context, and has the same functions (nebu_video_system.h).
 *
 * The window is a 16-bit software surface, which SDL opens under X11 and with SDL_VIDEODRIVER=dummy alike, and a
 * softgl context of the window's size is created with it. A buffer swap ends the softgl frame, copies the picture to
 * the surface when the library has one, and flips the surface. The console's own display path comes later.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Nebu_video.h"

#include "SDL.h"
#include "softgl.h"

static SDL_Surface *screen;
static softgl_context *gl;
static int width, height;
static int fullscreen;
extern int video_initialized;

/* softgl's picture (RGB565, row 0 at the top) to the surface: copied row by row when the surface is RGB565 too, as
   it is when SDL gives the 16 bits per pixel asked for, otherwise blitted by SDL, which converts */
static void present(void)
{
    int w, h, pitch, y;
    const unsigned short *picture = softgl_picture(gl, &w, &h, &pitch);
    const SDL_PixelFormat *f = screen->format;
    if (!picture)
        return;
    if (f->BitsPerPixel == 16 && f->Rmask == 0xF800 && f->Gmask == 0x07E0 && f->Bmask == 0x001F) {
        if (w > screen->w)
            w = screen->w;
        if (h > screen->h)
            h = screen->h;
        if (SDL_MUSTLOCK(screen) && SDL_LockSurface(screen) < 0)
            return;
        for (y = 0; y < h; y++)
            memcpy((char *) screen->pixels + (size_t) y * screen->pitch, (const char *) picture + (size_t) y * pitch,
                   (size_t) w * 2);
        if (SDL_MUSTLOCK(screen))
            SDL_UnlockSurface(screen);
    } else {
        SDL_Surface *s = SDL_CreateRGBSurfaceFrom((void *) picture, w, h, 16, pitch, 0xF800, 0x07E0, 0x001F, 0);
        if (s) {
            SDL_BlitSurface(s, NULL, screen, NULL);
            SDL_FreeSurface(s);
        }
    }
}

void SystemSwapBuffers(void)
{
    if (!gl)
        return;
    softgl_end_frame(gl);
    present();
    SDL_Flip(screen);
}

void SystemInitWindow(int x, int y, int w, int h)
{
    (void) x;
    (void) y;
    width = w;
    height = h;
}

/* The OpenGL attributes upstream asks for here from the flags (double buffering, depth and stencil sizes) have no use:
   softgl always has a depth buffer and never a stencil buffer. */
void SystemInitDisplayMode(int f, unsigned char full)
{
    (void) f;
    fullscreen = full;
    if (!video_initialized) {
        if (SDL_InitSubSystem(SDL_INIT_VIDEO) < 0) {
            fprintf(stderr, "[system] can't initialize Video: %s\n", SDL_GetError());
            exit(1); /* OK: critical, no visual */
        }
    }
    video_initialized = 1;
}

void SystemSetGamma(float red, float green, float blue)
{
    SDL_SetGamma(red, green, blue);
}

int SystemCreateWindow(char *name)
{
    Uint32 f = SDL_SWSURFACE;
    (void) name;
    if (fullscreen & SYSTEM_FULLSCREEN)
        f |= SDL_FULLSCREEN;
    if ((screen = SDL_SetVideoMode(width, height, 16, f)) == NULL) {
        fprintf(stderr, "[system] Couldn't set video mode: %s\n", SDL_GetError());
        exit(1); /* OK: critical, no visual */
    }
    SDL_WM_SetCaption("GLtron", "");
    gl = softgl_create(screen->w, screen->h);
    if (!gl) {
        fprintf(stderr, "[system] Couldn't create a %dx%d softgl context\n", screen->w, screen->h);
        exit(1); /* OK: critical, no visual */
    }
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    SystemSwapBuffers();
    return 1;
}

void SystemDestroyWindow(int id)
{
    (void) id;
    softgl_destroy(gl);
    gl = NULL;
    screen = NULL;
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    video_initialized = 0;
}

void SystemReshapeFunc(void (*reshape)(int, int))
{
    (void) reshape;
}

/* Taken from GLtron's nebu/video/video_system.c, whose author credits it to Ray Kelm */
int SystemWriteBMP(char *filename, int x, int y, unsigned char *pixels) {
  /* this code is shamelessly stolen from Ray Kelm, but I believe he
     put it in the public domain */
  SDL_Surface *temp;
  int i;

  temp = SDL_CreateRGBSurface(SDL_SWSURFACE, x, y, 24,
#if SDL_BYTEORDER == SDL_LIL_ENDIAN
			      0x000000FF, 0x0000FF00, 0x00FF0000, 0
#else
			      0x00FF0000, 0x0000FF00, 0x000000FF, 0
#endif
			      );

  if (temp == NULL)
    return -1;

  for (i = 0; i < y; i++)
    memcpy(((char *) temp->pixels) + temp->pitch * i,
	   pixels + 3 * x * (y - i - 1), x * 3);

  SDL_SaveBMP(temp, filename);
  SDL_FreeSurface(temp);
  return 0;
}
