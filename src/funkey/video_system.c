/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The game's window as a plain SDL 1.2 surface drawn by src/softgl. This replaces GLtron's nebu/video/video_system.c,
 * which asks SDL for an OpenGL context, and has the same functions (nebu_video_system.h).
 *
 * On a PC the window is a 16-bit software surface, which SDL opens under X11 and with SDL_VIDEODRIVER=dummy alike, of
 * the size the settings ask for. A buffer swap ends the softgl frame, copies the picture to the surface and flips it.
 *
 * On the console (the FunKey build) the screen is 240x240 and SDL's fbcon driver gives a hardware surface: the
 * framebuffer's first page itself. Not double-buffered: the FunKey's display driver doesn't flip pages. A finished
 * picture is copied into it and handed to the driver with FBIOPAN_DISPLAY, which then sends it to the panel once,
 * instead of at every refresh of the panel; the display's SPI controller is kept powered meanwhile. Where SDL gives a
 * software surface instead (the test VM's 32-bit framebuffer, SDL's dummy driver), SDL converts it at every flip.
 *
 * With the console's behaviour on (funkey.h), pictures are shown at most about 60 times a second, the rest of the
 * time slept away (the menus would otherwise spin the one core for nothing), except in the timedemo; and every 5 s
 * a "[funkey]" line goes to the log: the pictures shown, the frame time (from one picture shown to the next, the
 * sleep left out), the present time (the picture finished, copied and handed over), the resident memory.
 *
 * The FunKey menu (menu.c) draws over the last picture softgl finished and shows pictures of its own the same way;
 * the time it is open counts in no period of the 5-second line.
 *
 * Adapted from my other FunKey S projects.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef FUNKEY_TARGET
#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#endif

#include "Nebu_video.h"

#include "SDL.h"
#include "fkos.h"
#include "funkey.h"
#include "layer.h"
#include "log.h"
#include "softgl.h"

#define PICTURE_SECONDS (1.0 / 60) /* at most about 60 pictures a second */
#define STATS_SECONDS 5.0

static SDL_Surface *screen;
static softgl_context *gl;
static int width, height;
static int fullscreen;
extern int video_initialized;

#ifdef FUNKEY_TARGET
/* The framebuffer, when the surface is its first page: pictures are handed to the driver with FBIOPAN_DISPLAY. */
static int fb_fd = -1;
static struct fb_var_screeninfo fb_var;
#endif

/* When the next picture may be shown, and when the last one was (after the sleep) */
static double g_due, g_last;

/* The pictures shown in the period and their times, for the 5-second line */
static struct {
    double start;
    int pictures, frames;
    double frame_sum, frame_max, present_sum;
} stats;

/* A picture (RGB565, row 0 at the top) to the surface: copied row by row when the surface is RGB565 too, as it is
   when SDL gives the 16 bits per pixel asked for, otherwise blitted by SDL, which converts */
static void copy_to_screen(const unsigned short *picture, int w, int h, int pitch)
{
    const SDL_PixelFormat *f = screen->format;
    int y;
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

/* softgl's picture to the surface */
static void present(void)
{
    int w, h, pitch;
    const unsigned short *picture = softgl_picture(gl, &w, &h, &pitch);
    if (picture)
        copy_to_screen(picture, w, h, pitch);
}

/* The surface's picture on the screen */
static void show(void)
{
#ifdef FUNKEY_TARGET
    if (fb_fd >= 0) {
        /* The FunKey's driver returns an error even when it takes the picture: nothing to check */
        if (ioctl(fb_fd, FBIOPAN_DISPLAY, &fb_var) != 0) {
        }
        return;
    }
#endif
    SDL_Flip(screen);
}

/* The process's resident memory in MB, from /proc/self/statm */
static double resident_mb(void)
{
    long pages = 0, resident = 0;
    FILE *f = fopen("/proc/self/statm", "r");
    if (f == NULL)
        return 0;
    if (fscanf(f, "%ld %ld", &pages, &resident) != 2)
        resident = 0;
    fclose(f);
    return resident * (double) sysconf(_SC_PAGESIZE) / (1024 * 1024);
}

static void sleep_for(double seconds)
{
    struct timespec ts;
    ts.tv_sec = (time_t) seconds;
    ts.tv_nsec = (long) ((seconds - (double) ts.tv_sec) * 1e9);
    while (nanosleep(&ts, &ts) != 0) {
        /* interrupted: the rest */
    }
}

/* The period's line, up to t, and a new period from t */
static void stats_line(double t)
{
    double period = t - stats.start;
    char sound[160];
    funkey_sound_notes(sound, sizeof(sound));
    funkey_log("%.1f s: %d pictures (%.1f a second), frame %.1f ms mean, %.1f max, present %.2f ms mean, "
               "resident %.1f MB%s",
               period, stats.pictures, stats.pictures / period,
               stats.frames ? stats.frame_sum / stats.frames * 1000 : 0, stats.frame_max * 1000,
               stats.present_sum / stats.pictures * 1000, resident_mb(), sound);
    memset(&stats, 0, sizeof(stats));
    stats.start = t;
}

/* After a picture is shown (started at t0, shown at t1): the 5-second line, then the sleep up to the next picture */
static void pace(double t0, double t1)
{
    double t = t1;
    stats.pictures++;
    stats.present_sum += t1 - t0;
    if (g_last > 0) {
        double frame = t1 - g_last;
        stats.frames++;
        stats.frame_sum += frame;
        if (frame > stats.frame_max)
            stats.frame_max = frame;
    }
    if (stats.start == 0)
        stats.start = t1;
    if (t1 - stats.start >= STATS_SECONDS)
        stats_line(t1);

    if (!funkey_timedemo()) {
        if (g_due > t1) {
            sleep_for(g_due - t1);
            t = funkey_now();
        }
        g_due = (g_due > t1 ? g_due : t1) + PICTURE_SECONDS;
    }
    g_last = t;
}

void SystemSwapBuffers(void)
{
    double t0;
    if (!gl)
        return;
    t0 = funkey_now();
    softgl_end_frame(gl);
    present();
    show();
    if (funkey_console())
        pace(t0, funkey_now());
}

/* ---- the FunKey menu's pictures (menu.c) ---------------------------------------------------------------------- */

const unsigned short *funkey_video_picture(int *w, int *h, int *pitch)
{
    return gl ? softgl_picture(gl, w, h, pitch) : NULL;
}

void funkey_video_show(const unsigned short *picture, int w, int h, int pitch)
{
    if (!screen)
        return;
    copy_to_screen(picture, w, h, pitch);
    show();
}

void funkey_video_refresh(void)
{
    if (screen)
        show();
}

void funkey_video_menu(int open)
{
    if (!funkey_console())
        return;
    if (open) {
        /* the period so far gets its line: the time the menu is open is no frame of the game's */
        if (stats.pictures > 0)
            stats_line(funkey_now());
        memset(&stats, 0, sizeof(stats));
    }
    g_last = 0;
    g_due = 0;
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

/* What the window turned out to be, for the log */
static void describe(void)
{
    char driver[32];
    const SDL_VideoInfo *info = SDL_GetVideoInfo();
    funkey_log("screen: SDL's %s driver, %dx%d, %d bits a pixel%s, %s surface (display %d bits a pixel)",
               SDL_VideoDriverName(driver, sizeof(driver)) ? driver : "?", screen->w, screen->h,
               screen->format->BitsPerPixel, screen->format->Rmask == 0xF800 ? " RGB565" : "",
               (screen->flags & SDL_HWSURFACE) ? "a hardware" : "a software",
               info != NULL && info->vfmt != NULL ? info->vfmt->BitsPerPixel : 0);
#ifdef FUNKEY_TARGET
    if (fb_fd >= 0) {
        struct fb_fix_screeninfo fix;
        if (ioctl(fb_fd, FBIOGET_FSCREENINFO, &fix) != 0)
            memset(&fix, 0, sizeof(fix));
        funkey_log("framebuffer: %ux%u visible, %ux%u virtual, %u bits a pixel, %u bytes a line; pictures handed to "
                   "the driver with FBIOPAN_DISPLAY",
                   fb_var.xres, fb_var.yres, fb_var.xres_virtual, fb_var.yres_virtual, fb_var.bits_per_pixel,
                   fix.line_length);
    } else {
        funkey_log("framebuffer: not the surface (a software surface: SDL shows it at every flip)");
    }
#endif
    if (funkey_console())
        funkey_log("pictures: %s", funkey_timedemo() ? "as many as can be made (the timedemo)"
                                                     : "at most about 60 a second");
}

int SystemCreateWindow(char *name)
{
    Uint32 f = SDL_SWSURFACE;
    int w = width, h = height;
    static int crash_handler;
    (void) name;
    if (fullscreen & SYSTEM_FULLSCREEN)
        f |= SDL_FULLSCREEN;
#ifdef FUNKEY_TARGET
    /* The console's screen whatever the settings say. A hardware surface: the framebuffer's first page. */
    w = FUNKEY_SCREEN_W;
    h = FUNKEY_SCREEN_H;
    f = SDL_FULLSCREEN | SDL_HWSURFACE;
#endif
    if ((screen = SDL_SetVideoMode(w, h, 16, f)) == NULL) {
        fprintf(stderr, "[system] Couldn't set video mode: %s\n", SDL_GetError());
        exit(1); /* OK: critical, no visual */
    }
    SDL_WM_SetCaption("GLtron", "");
#ifdef FUNKEY_TARGET
    SDL_ShowCursor(SDL_DISABLE);
    /* The surface is the framebuffer only as a hardware surface */
    if (screen->flags & SDL_HWSURFACE) {
        fb_fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
        if (fb_fd >= 0 && ioctl(fb_fd, FBIOGET_VSCREENINFO, &fb_var) != 0) {
            close(fb_fd);
            fb_fd = -1;
        }
        fb_var.xoffset = fb_var.yoffset = 0;
    }
    fkos_keep_spi_powered();
#endif
    if (!crash_handler) {
        /* after SDL_Init(), so that it hands over to SDL's handler, which gives the text console back */
        fkos_install_crash_handler();
        crash_handler = 1;
    }
    if (funkey_console() || fkos_takeover())
        describe();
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
#ifdef FUNKEY_TARGET
    if (fb_fd >= 0)
        close(fb_fd);
    fb_fd = -1;
#endif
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
