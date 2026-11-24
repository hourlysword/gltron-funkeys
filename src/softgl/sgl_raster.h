/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The rasteriser's inner interface: what the triangle walker (raster.c) hands a span function, the pixel pipeline a
 * span function implements (sgl_pipe), and the span functions themselves (span.c).
 *
 * A span is one row of one triangle: n pixels, all inside the viewport, with every value at its first pixel's centre
 * and its step per pixel. A span function draws it: per pixel the depth test (always "less") against the 16-bit
 * depth buffer, the colour (interpolated or flat), the texture sample and its environment, fog, blending, and the
 * writes of the RGB565 colour and the depth (when the mask allows). Texture coordinates and fog, and the colour where
 * the pipe's persp flag says so, are perspective correct at every 8th pixel (segments of 8 from the span's start),
 * linear in between; otherwise the colour steps linearly from the span's start. It returns the number of pixels that
 * passed the depth test (all n with the test off).
 *
 * sgl_span_generic is correct for every pipe. A specialised span function serves one combination of the pipe's
 * fields; it must give bit for bit what sgl_span_generic gives for that combination (SOFTGL_CHECK_SPANS=1 compares
 * them span by span), and sgl_span_choose() chooses it. The pipe is filled once per draw state, except for the
 * texture level, the filter and the opaque, persp and flat flags (with the flat colour), which are per triangle: the
 * choice depends on the draw state and those only, never on the level, so that a level chosen again per span keeps
 * the function right.
 *
 * Fixed point: depth 24.8 (the pixel's depth is z >> 8, rounding already in z; clamped to 0..65535); colours 16.16
 * of 0..255 (c >> 16, rounding already in c; clamped to 0..255); texel coordinates 16.16 of the level's texels.
 * Colour arithmetic is 8-bit with products divided by 255 and rounded; RGB565 is written by truncation and read back
 * by bit replication.
 */
#ifndef SGL_RASTER_H
#define SGL_RASTER_H

#include <stdint.h>

#include "sgl_internal.h"

/* One row of a triangle */
typedef struct sgl_span {
    uint16_t *color;      /* the colour and depth of the span's first pixel */
    uint16_t *depth;
    int x, y, n;          /* the first pixel, the row, the number of pixels (1 or more) */
    int32_t z, dz;        /* depth, 24.8 */
    int32_t c[4], dc[4];  /* red, green, blue, alpha, 16.16 (the pipe's persp flag off) */
    float cw[4], dcw[4];  /* red, green, blue, alpha (0..255) times 1/w (the persp flag on) */
    float iw, diw;        /* 1/w */
    float s, ds, t, dt;   /* the level's texel coordinates times 1/w */
    float f, df;          /* the fog coordinate times 1/w */
} sgl_span;

/* Blending as the pipe does it */
enum {
    SGL_BLEND_NONE,
    SGL_BLEND_ALPHA,      /* GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA */
    SGL_BLEND_ADD_ALPHA,  /* GL_SRC_ALPHA, GL_ONE */
    SGL_BLEND_ADD,        /* GL_ONE, GL_ONE */
    SGL_BLEND_GENERIC     /* any other pair of factors */
};

/* Texture wrap as the samplers do it */
enum {
    SGL_WRAP_REPEAT,
    SGL_WRAP_EDGE,        /* GL_CLAMP_TO_EDGE */
    SGL_WRAP_BORDER       /* GL_CLAMP: s clamped to 0..1, the border colour (transparent black) beyond the edge */
};

/* Fog as the pipe does it */
enum { SGL_FOG_NONE, SGL_FOG_LINEAR, SGL_FOG_EXP, SGL_FOG_EXP2 };

/* What a span function reads of a span besides its place (color, depth, x, y, n): the pipe's needs. The rasteriser
   works out only those values; the others keep whatever they held. */
#define SGL_NEEDS_Z 0x01  /* z, dz */
#define SGL_NEEDS_C 0x02  /* c, dc */
#define SGL_NEEDS_CW 0x04 /* cw, dcw */
#define SGL_NEEDS_W 0x08  /* iw, diw */
#define SGL_NEEDS_ST 0x10 /* s, ds, t, dt */
#define SGL_NEEDS_F 0x20  /* f, df */

typedef struct sgl_pipe sgl_pipe;
typedef int (*sgl_span_fn)(const sgl_pipe *p, const sgl_span *sp);

/* The pixel pipeline */
struct sgl_pipe {
    /* per draw state */
    int depth_test, depth_write;
    int blend;               /* SGL_BLEND_* */
    int bsrc, bdst;          /* the factors (SGL_BF_*), for SGL_BLEND_GENERIC */
    int env;                 /* SGL_ENV_*; SGL_ENV_NONE: no texture */
    int tex_rgba;            /* the texture's internal format has alpha */
    int fog;                 /* SGL_FOG_* */
    float fog_start, fog_end, fog_scale, fog_density; /* fog_scale: 1 / (end - start) */
    int fog_rgb[3];          /* the fog colour, 0..255 */
    int wrap_s, wrap_t;      /* SGL_WRAP_* */
    int nearest;             /* the texture is sampled nearest at every level and scale (both filters nearest) */
    int tex_alpha;           /* the texture has a texel with alpha under 255 (in any level) */
    int tex_const;           /* sampling the texture gives tex_texel wherever it samples (sgl_texture's constant) */
    uint32_t tex_texel;      /* red | green << 8 | blue << 16 | alpha << 24 */
    /* per triangle (or line, or point) */
    const unsigned char *texels; /* the level sampled, 8-bit RGBA rows */
    const uint16_t *texels565;   /* the same as RGB565 (truncated); NULL when the texture has alpha */
    int tw, th;              /* its size, powers of two */
    int linear;              /* bilinear filtering (else nearest) */
    int opaque;              /* every fragment has alpha 255: GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA leaves the source */
    int persp;               /* the colour is interpolated perspective correct (from cw), else linearly (from c) */
    int flat;                /* the colour is the same in every span, with no step (persp off): rgba */
    int rgba[4];             /* that colour, 0..255 each, as the span function takes it from c */
    /* set by sgl_span_choose() from the above */
    int eblend;              /* the blending done: blend, or SGL_BLEND_NONE where the opaque flag allows */
    int frag[4];             /* the fragment, where it is the same at every pixel (flat, no fog, a constant texel) */
    uint16_t frag565;        /* frag as RGB565 */
    int reads;               /* SGL_NEEDS_*: what the span function chosen reads of a span */
    int needs;               /* what the rasteriser works out for it: reads, or all the generic function reads where
                                SOFTGL_CHECK_SPANS runs that too */
    sgl_span_fn fn;          /* the span function */
    sgl_span_fn checked;     /* SOFTGL_CHECK_SPANS, SOFTGL_SPAN_COUNTS: the function fn checks or counts */
};

/* Settles eblend and chooses fn: a specialised span function where there is one, else sgl_span_generic */
void sgl_span_choose(sgl_pipe *p);

/* Correct for every pipe */
int sgl_span_generic(const sgl_pipe *p, const sgl_span *sp);

/* The name of the span function a pipe draws with (its fn, or the function SOFTGL_CHECK_SPANS checks), for tests
   and statistics */
const char *sgl_span_name(const sgl_pipe *p);

/* Overwrites what a span function does not read (reads: SGL_NEEDS_*) with values no drawing could use, for checking
   that it does not */
void sgl_span_spoil(sgl_span *sp, int reads);

/* One pixel of a line or a point: the depth test against *zbuf with depth zi (0..65535), then the pixel pipeline
   with colour rgba (0..255 each), texel coordinates u, v (16.16 of the level) and the fog coordinate fc. Returns
   whether the pixel passed the depth test (1 with the test off). */
int sgl_pixel(const sgl_pipe *p, uint16_t *cbuf, uint16_t *zbuf, int zi, const int *rgba, int32_t u, int32_t v,
              float fc);

/* RGB565 from 8-bit channels (truncated), and back (bit replication) */
#define SGL_RGB565(r, g, b) ((uint16_t) ((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
#define SGL_R8(c) ((((c) >> 8) & 0xF8) | ((c) >> 13))
#define SGL_G8(c) ((((c) >> 3) & 0xFC) | (((c) >> 9) & 0x03))
#define SGL_B8(c) ((((c) << 3) & 0xF8) | (((c) >> 2) & 0x07))

#endif
