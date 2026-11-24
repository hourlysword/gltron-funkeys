/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Text for the FunKey menu. See text.h.
 *
 * Adapted from my other FunKey S projects.
 */
#include "text.h"

#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"
#include "font8x8_basic.h"
#pragma GCC diagnostic pop

#define FONT_DIR "/usr/games/menu_resources"
#define FONT_FILE "OpenSans-Bold.ttf"
#define FIRST_CHAR 32
#define CHARS 95 /* ASCII 32-126; the others are drawn as '?' */

static const struct {
    float px; /* to the em, as SDL_ttf's point size at its 72 dpi */
    int scale_8x8;
} font_specs[FONT_COUNT] = {
    [FONT_TITLE] = { 22, 2 },
    [FONT_INFO] = { 16, 1 },
};

struct glyph {
    unsigned char *bits; /* w x h coverage, 0-255 */
    int w, h, x, y;      /* the box from the pen position on the baseline */
    int advance;
    int done;
};

static struct {
    int state; /* 0: not open; 1: the TTF font; -1: the built-in one */
    void *data;
    size_t size;
    char source[PATH_MAX + 64];
    struct font {
        stbtt_fontinfo info;
        float scale;
        int ascent, height;
        struct glyph glyphs[CHARS];
    } fonts[FONT_COUNT];
} t;

static void *map_file(const char *path, size_t *size)
{
    struct stat st;
    void *data;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return NULL;
    if (fstat(fd, &st) != 0 || st.st_size <= 0) {
        close(fd);
        return NULL;
    }
    data = mmap(NULL, (size_t) st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (data == MAP_FAILED)
        return NULL;
    *size = (size_t) st.st_size;
    return data;
}

static void unmap_file(void)
{
    if (t.data != NULL)
        munmap(t.data, t.size);
    t.data = NULL;
}

static int open_ttf(void)
{
    const char *dir = getenv("FUNKEY_MENU_FONTS");
    char path[PATH_MAX];
    int i;

    if (dir == NULL || dir[0] == '\0')
        dir = FONT_DIR;
    snprintf(path, sizeof(path), "%s/%s", dir, FONT_FILE);
    t.data = map_file(path, &t.size);
    if (t.data == NULL) {
        snprintf(t.source, sizeof(t.source), "the built-in 8x8 font (no %s)", path);
        return -1;
    }
    for (i = 0; i < FONT_COUNT; i++) {
        struct font *f = &t.fonts[i];
        const unsigned char *data = t.data;
        int ascent, descent, gap;
        if (!stbtt_InitFont(&f->info, data, stbtt_GetFontOffsetForIndex(data, 0))) {
            snprintf(t.source, sizeof(t.source), "the built-in 8x8 font (%s unreadable)", path);
            unmap_file();
            return -1;
        }
        /* As SDL_ttf: the em at the point size; ascent and descent rounded up (the descent is negative), and a row
           for the baseline. */
        f->scale = stbtt_ScaleForMappingEmToPixels(&f->info, font_specs[i].px);
        stbtt_GetFontVMetrics(&f->info, &ascent, &descent, &gap);
        f->ascent = (int) ceilf(ascent * f->scale);
        f->height = f->ascent - (int) ceilf(descent * f->scale) + 1;
    }
    snprintf(t.source, sizeof(t.source), "%s", path);
    return 0;
}

int text_open(void)
{
    if (t.state == 0)
        t.state = open_ttf() == 0 ? 1 : -1;
    return t.state > 0 ? 0 : -1;
}

void text_close(void)
{
    int i, c;
    for (i = 0; i < FONT_COUNT; i++)
        for (c = 0; c < CHARS; c++) {
            free(t.fonts[i].glyphs[c].bits); /* (stb_truetype's STBTT_free is free) */
            memset(&t.fonts[i].glyphs[c], 0, sizeof(struct glyph));
        }
    unmap_file();
    t.state = 0;
}

const char *text_source(void)
{
    text_open();
    return t.source;
}

static int char_index(char c)
{
    unsigned char u = (unsigned char) c;
    return u >= FIRST_CHAR && u < FIRST_CHAR + CHARS ? u - FIRST_CHAR : '?' - FIRST_CHAR;
}

static struct glyph *glyph_of(struct font *f, int index)
{
    struct glyph *g = &f->glyphs[index];
    if (!g->done) {
        int cp = FIRST_CHAR + index, advance, lsb;
        stbtt_GetCodepointHMetrics(&f->info, cp, &advance, &lsb);
        /* SDL_ttf's hinted glyphs advance by whole pixels */
        g->advance = (int) lroundf(advance * f->scale);
        g->bits = stbtt_GetCodepointBitmap(&f->info, f->scale, f->scale, cp, &g->w, &g->h, &g->x, &g->y);
        if (g->bits == NULL)
            g->w = g->h = 0;
        g->done = 1;
    }
    return g;
}

/* What SDL_ttf adds between two characters: the font's 'kern' table only (FreeType's FT_Get_Kerning), in whole
   pixels. */
static int kerning(struct font *f, int prev, int index)
{
    int g1, g2;
    if (prev < 0 || !f->info.kern)
        return 0;
    g1 = stbtt_FindGlyphIndex(&f->info, FIRST_CHAR + prev);
    g2 = stbtt_FindGlyphIndex(&f->info, FIRST_CHAR + index);
    return (int) lroundf(stbtt__GetGlyphKernInfoAdvance(&f->info, g1, g2) * f->scale);
}

int text_height(enum text_font font)
{
    text_open();
    return t.state > 0 ? t.fonts[font].height : 8 * font_specs[font].scale_8x8;
}

int text_width(enum text_font font, const char *s)
{
    int pen = 0, right = 0, prev = -1;
    struct font *f;
    text_open();
    if (t.state < 0)
        return (int) strlen(s) * 8 * font_specs[font].scale_8x8;
    f = &t.fonts[font];
    for (; *s; s++) {
        int index = char_index(*s);
        struct glyph *g = glyph_of(f, index);
        pen += kerning(f, prev, index);
        if (g->w > 0 && pen + g->x + g->w > right)
            right = pen + g->x + g->w;
        pen += g->advance;
        prev = index;
    }
    return pen > right ? pen : right;
}

uint16_t text_blend(uint16_t pixel, uint32_t rgb, int alpha)
{
    int r = pixel >> 11, g = (pixel >> 5) & 63, b = pixel & 31;
    int cr = (rgb >> 16) & 255, cg = (rgb >> 8) & 255, cb = rgb & 255;
    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    r = (r * (255 - alpha) + cr * alpha + 127) / 255;
    g = (g * (255 - alpha) + cg * alpha + 127) / 255;
    b = (b * (255 - alpha) + cb * alpha + 127) / 255;
    return (uint16_t) ((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
}

static void draw_8x8(uint16_t *px, int stride, int w, int h, int scale, int x, int y, const char *s, uint32_t rgb)
{
    for (; *s; s++, x += 8 * scale) {
        const char *rows = font8x8_basic[FIRST_CHAR + char_index(*s)];
        int row, col;
        for (row = 0; row < 8 * scale; row++) {
            int py = y + row;
            if (py < 0 || py >= h)
                continue;
            for (col = 0; col < 8 * scale; col++) {
                int pxx = x + col;
                if (pxx >= 0 && pxx < w && (rows[row / scale] >> (col / scale) & 1))
                    px[py * stride + pxx] = text_blend(px[py * stride + pxx], rgb, 255);
            }
        }
    }
}

void text_draw(uint16_t *px, int stride, int w, int h, enum text_font font, int x, int y, const char *s,
               uint32_t rgb)
{
    int prev = -1, baseline;
    struct font *f;
    text_open();
    if (t.state < 0) {
        draw_8x8(px, stride, w, h, font_specs[font].scale_8x8, x, y, s, rgb);
        return;
    }
    f = &t.fonts[font];
    baseline = y + f->ascent;
    for (; *s; s++) {
        int index = char_index(*s), row, col;
        struct glyph *g = glyph_of(f, index);
        x += kerning(f, prev, index);
        for (row = 0; row < g->h; row++) {
            int py = baseline + g->y + row;
            if (py < 0 || py >= h)
                continue;
            for (col = 0; col < g->w; col++) {
                int pxx = x + g->x + col, a = g->bits[row * g->w + col];
                if (a != 0 && pxx >= 0 && pxx < w)
                    px[py * stride + pxx] = text_blend(px[py * stride + pxx], rgb, a);
            }
        }
        x += g->advance;
        prev = index;
    }
}
