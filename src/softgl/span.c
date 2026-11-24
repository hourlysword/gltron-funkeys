/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Span functions: the pixel pipeline over one row of a triangle (sgl_raster.h for the contract), and the same for
 * the single pixels of lines and points.
 *
 * sgl_span_generic does any pipe: it works in segments of 8 pixels, divides by w at each segment's ends for the
 * texture and fog coordinates (and the colour, where the triangle needs it) and steps linearly in between, and per
 * pixel tests depth, samples (nearest or bilinear, repeat, clamp to edge or clamp with border), applies the texture
 * environment (modulate, decal, replace), fog and blending, and writes RGB565 and depth.
 *
 * sgl_span_choose() chooses a specialised function for the kinds of pixel the game draws most, each giving what the
 * generic one gives to the bit, each in plain C, with NEON where 8 pixels at a time pay (on ARM only):
 *   fill, fill_z, fill_zw     the same fragment at every pixel, not blended: a flat colour, untextured or with a
 *                             texture all one colour (the sky); NEON stores and depth tests
 *   blend, blend_z, blend_zw  the same fragment blended (the map's background); NEON for alpha blending
 *   copy..., copy_repeat...   the texel's colour as it is, nearest (the floor, the walls): an RGB565 copy of the level
 *   decal...                  GL_DECAL, nearest (the trails)
 *   modulate_blend...         a flat colour times the texel, alpha blended (the text, bilinear; the impact's flash)
 *   smooth_depth              colour stepped, no texture, no blending, depth tested and written (the lit models)
 *   smooth_persp_depth        the same with the colour perspective correct
 *   smooth_blend...           colour stepped, no texture, blended (the glow round an explosion)
 * (_z: the depth test; _zw: the test and the write.) The textured ones test the depth of a whole span first, 8
 * pixels at a time with NEON, then sample only for the pixels that pass. What none of them serves (fog, other
 * textures and blends) stays with the generic function. With the function the choice gives what it reads of a span
 * (sgl_pipe's reads), and the rasteriser works out only that.
 *
 * SOFTGL_CHECK_SPANS=1 in the environment compares every span a specialised function draws with the generic one, the
 * specialised one getting the span with what it does not read spoilt; SOFTGL_SPAN_COUNTS=1 counts the spans and
 * pixels each function draws; both report when the program ends.
 *
 * Adapted from my other FunKey S projects.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sgl_raster.h"

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define SGL_NEON 1
#else
#define SGL_NEON 0
#endif

/* ---- 8-bit arithmetic ------------------------------------------------------------------------------------------ */

/* x / 255, rounded, for 0 <= x <= 255 * 255 * 2 */
static inline int div255(int x)
{
    x += 128;
    return (x + (x >> 8)) >> 8;
}

static inline int mul8(int a, int b)
{
    return div255(a * b);
}

static inline int clamp8(int v)
{
    return v < 0 ? 0 : v > 255 ? 255 : v;
}

/* A 16.16 texel coordinate from a float, kept far from overflow */
static inline int32_t to_fixed(float v)
{
    float f = v * 65536.0f;
    return f >= 1.0e9f ? 1000000000 : f <= -1.0e9f ? -1000000000 : (int32_t) f;
}

/* A 16.16 colour channel (0..255) from a float, with the rounding the >> 16 needs, kept far from overflow */
static inline int32_t colour_fixed(float v)
{
    float f = v * 65536.0f + 32768.0f;
    return f >= 1.0e9f ? 1000000000 : f <= -1.0e9f ? -1000000000 : (int32_t) f;
}

/* ---- sampling -------------------------------------------------------------------------------------------------- */

/* Texel 'at' of the level (y * tw + x), as r | g << 8 | b << 16 | a << 24 */
static inline uint32_t texel_index(const sgl_pipe *p, int at)
{
    const unsigned char *q = p->texels + (size_t) at * 4;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    uint32_t v;
    memcpy(&v, q, 4); /* red, green, blue, alpha in memory: one word on a little-endian machine */
    return v;
#else
    return (uint32_t) q[0] | (uint32_t) q[1] << 8 | (uint32_t) q[2] << 16 | (uint32_t) q[3] << 24;
#endif
}

/* The texel at (x, y) of the level */
static inline uint32_t texel(const sgl_pipe *p, int x, int y)
{
    return texel_index(p, y * p->tw + x);
}

/* A coordinate wrapped into 0..size-1 for nearest sampling (GL_CLAMP clamps s to 0..1 first, which comes to the
   same as clamping the texel) */
static inline int wrap_nearest(int i, int size, int mode)
{
    if (mode == SGL_WRAP_REPEAT)
        return i & (size - 1);
    return i < 0 ? 0 : i >= size ? size - 1 : i;
}

/* The integer part of a 16.16 coordinate, rounded down (an arithmetic shift, as GCC does it for signed values) */
#define FLOOR16(u) ((int) ((u) >> 16))

static inline uint32_t sample_nearest(const sgl_pipe *p, int32_t u, int32_t v)
{
    return texel(p, wrap_nearest(FLOOR16(u), p->tw, p->wrap_s), wrap_nearest(FLOOR16(v), p->th, p->wrap_t));
}

/* One texel of a bilinear footprint: wrapped, or for GL_CLAMP beyond the edge the border colour (0, 0, 0, 0) */
static inline uint32_t texel_or_border(const sgl_pipe *p, int x, int y)
{
    if (p->wrap_s == SGL_WRAP_REPEAT)
        x &= p->tw - 1;
    else if (p->wrap_s == SGL_WRAP_EDGE)
        x = x < 0 ? 0 : x >= p->tw ? p->tw - 1 : x;
    else if (x < 0 || x >= p->tw)
        return 0;
    if (p->wrap_t == SGL_WRAP_REPEAT)
        y &= p->th - 1;
    else if (p->wrap_t == SGL_WRAP_EDGE)
        y = y < 0 ? 0 : y >= p->th ? p->th - 1 : y;
    else if (y < 0 || y >= p->th)
        return 0;
    return texel(p, x, y);
}

/* A bilinear footprint: the four texels round (u, v) and the weights (0..255) of the right and lower ones */
typedef struct footprint {
    uint32_t c00, c10, c01, c11;
    int fx, fy;
} footprint;

static inline void linear_footprint(const sgl_pipe *p, int32_t u, int32_t v, footprint *q)
{
    int x0, y0;
    /* GL_CLAMP: s and t clamped to 0..1 before the footprint is taken */
    if (p->wrap_s == SGL_WRAP_BORDER)
        u = u < 0 ? 0 : u > (p->tw << 16) ? p->tw << 16 : u;
    if (p->wrap_t == SGL_WRAP_BORDER)
        v = v < 0 ? 0 : v > (p->th << 16) ? p->th << 16 : v;
    /* texel centres are at +0.5 */
    u -= 0x8000;
    v -= 0x8000;
    x0 = FLOOR16(u);
    y0 = FLOOR16(v);
    q->fx = (u >> 8) & 0xFF;
    q->fy = (v >> 8) & 0xFF;
    if ((unsigned) x0 < (unsigned) (p->tw - 1) && (unsigned) y0 < (unsigned) (p->th - 1)) {
        /* the four inside the level: no wrap, clamp or border applies, whatever the mode */
        const int at = y0 * p->tw + x0;
        q->c00 = texel_index(p, at);
        q->c10 = texel_index(p, at + 1);
        q->c01 = texel_index(p, at + p->tw);
        q->c11 = texel_index(p, at + p->tw + 1);
        return;
    }
    q->c00 = texel_or_border(p, x0, y0);
    q->c10 = texel_or_border(p, x0 + 1, y0);
    q->c01 = texel_or_border(p, x0, y0 + 1);
    q->c11 = texel_or_border(p, x0 + 1, y0 + 1);
}

/* One channel (k: 0, 8, 16, 24 for red, green, blue, alpha) of a footprint, filtered */
static inline int linear_channel(const footprint *q, int k)
{
    int top = (int) ((q->c00 >> k) & 0xFF) * (256 - q->fx) + (int) ((q->c10 >> k) & 0xFF) * q->fx;
    int bot = (int) ((q->c01 >> k) & 0xFF) * (256 - q->fx) + (int) ((q->c11 >> k) & 0xFF) * q->fx;
    return (top * (256 - q->fy) + bot * q->fy + 32768) >> 16;
}

static inline uint32_t sample_linear(const sgl_pipe *p, int32_t u, int32_t v)
{
    footprint q;
    linear_footprint(p, u, v, &q);
    return (uint32_t) linear_channel(&q, 0) | (uint32_t) linear_channel(&q, 8) << 8 |
           (uint32_t) linear_channel(&q, 16) << 16 | (uint32_t) linear_channel(&q, 24) << 24;
}

static inline uint32_t sample(const sgl_pipe *p, int32_t u, int32_t v)
{
    return p->linear ? sample_linear(p, u, v) : sample_nearest(p, u, v);
}

/* ---- the pixel pipeline ---------------------------------------------------------------------------------------- */

/* The texture environment: fragment colour f from the vertex colour f and the texel tx */
static inline void environment(const sgl_pipe *p, int *f, uint32_t tx)
{
    int tr = (int) (tx & 0xFF), tg = (int) ((tx >> 8) & 0xFF), tb = (int) ((tx >> 16) & 0xFF);
    int ta = (int) (tx >> 24);
    switch (p->env) {
    case SGL_ENV_MODULATE:
        f[0] = mul8(f[0], tr);
        f[1] = mul8(f[1], tg);
        f[2] = mul8(f[2], tb);
        f[3] = mul8(f[3], ta); /* textures without alpha are stored with 255 */
        break;
    case SGL_ENV_DECAL:
        /* RGB textures (alpha 255) come to the texel's colour */
        f[0] = div255(f[0] * (255 - ta) + tr * ta);
        f[1] = div255(f[1] * (255 - ta) + tg * ta);
        f[2] = div255(f[2] * (255 - ta) + tb * ta);
        break;
    default: /* SGL_ENV_REPLACE */
        f[0] = tr;
        f[1] = tg;
        f[2] = tb;
        if (p->tex_rgba)
            f[3] = ta;
        break;
    }
}

/* The fog factor (0..255, 255 for no fog) for the fog coordinate fc */
static inline int fog_factor(const sgl_pipe *p, float fc)
{
    float f;
    switch (p->fog) {
    case SGL_FOG_LINEAR: f = (p->fog_end - fc) * p->fog_scale; break;
    case SGL_FOG_EXP: f = expf(-p->fog_density * fc); break;
    default: {
        float d = p->fog_density * fc;
        f = expf(-d * d);
        break;
    }
    }
    f = f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
    return (int) (f * 255.0f + 0.5f);
}

static inline void apply_fog(const sgl_pipe *p, int *f, int ff)
{
    f[0] = div255(f[0] * ff + p->fog_rgb[0] * (255 - ff));
    f[1] = div255(f[1] * ff + p->fog_rgb[1] * (255 - ff));
    f[2] = div255(f[2] * ff + p->fog_rgb[2] * (255 - ff));
}

/* A blend factor for one channel: s the source's channel, d the destination's, as, ad the alphas (the framebuffer
   has no alpha: ad is 255) */
static inline int factor(int bf, int s, int d, int as, int ad)
{
    switch (bf) {
    case SGL_BF_ZERO: return 0;
    case SGL_BF_ONE: return 255;
    case SGL_BF_SRC_COLOR: return s;
    case SGL_BF_ONE_MINUS_SRC_COLOR: return 255 - s;
    case SGL_BF_SRC_ALPHA: return as;
    case SGL_BF_ONE_MINUS_SRC_ALPHA: return 255 - as;
    case SGL_BF_DST_ALPHA: return ad;
    case SGL_BF_ONE_MINUS_DST_ALPHA: return 255 - ad;
    case SGL_BF_DST_COLOR: return d;
    case SGL_BF_ONE_MINUS_DST_COLOR: return 255 - d;
    default: return as < 255 - ad ? as : 255 - ad; /* SGL_BF_SRC_ALPHA_SATURATE */
    }
}

/* The colour written for fragment f over the pixel's colour dst */
static inline uint16_t blend(const sgl_pipe *p, const int *f, uint16_t dst)
{
    int dr, dg, db, k;
    int d[3];
    switch (p->eblend) {
    case SGL_BLEND_NONE:
        return SGL_RGB565(f[0], f[1], f[2]);
    case SGL_BLEND_ALPHA:
        dr = SGL_R8(dst);
        dg = SGL_G8(dst);
        db = SGL_B8(dst);
        return SGL_RGB565(div255(f[0] * f[3] + dr * (255 - f[3])), div255(f[1] * f[3] + dg * (255 - f[3])),
                          div255(f[2] * f[3] + db * (255 - f[3])));
    case SGL_BLEND_ADD_ALPHA:
        dr = SGL_R8(dst) + mul8(f[0], f[3]);
        dg = SGL_G8(dst) + mul8(f[1], f[3]);
        db = SGL_B8(dst) + mul8(f[2], f[3]);
        return SGL_RGB565(dr > 255 ? 255 : dr, dg > 255 ? 255 : dg, db > 255 ? 255 : db);
    case SGL_BLEND_ADD:
        dr = SGL_R8(dst) + f[0];
        dg = SGL_G8(dst) + f[1];
        db = SGL_B8(dst) + f[2];
        return SGL_RGB565(dr > 255 ? 255 : dr, dg > 255 ? 255 : dg, db > 255 ? 255 : db);
    default:
        d[0] = SGL_R8(dst);
        d[1] = SGL_G8(dst);
        d[2] = SGL_B8(dst);
        for (k = 0; k < 3; k++) {
            int v = div255(f[k] * factor(p->bsrc, f[k], d[k], f[3], 255) +
                           d[k] * factor(p->bdst, f[k], d[k], f[3], 255));
            d[k] = v > 255 ? 255 : v;
        }
        return SGL_RGB565(d[0], d[1], d[2]);
    }
}

int sgl_pixel(const sgl_pipe *p, uint16_t *cbuf, uint16_t *zbuf, int zi, const int *rgba, int32_t u, int32_t v,
              float fc)
{
    int f[4];
    if (p->depth_test && zi >= *zbuf)
        return 0;
    f[0] = rgba[0];
    f[1] = rgba[1];
    f[2] = rgba[2];
    f[3] = rgba[3];
    if (p->env != SGL_ENV_NONE)
        environment(p, f, sample(p, u, v));
    if (p->fog != SGL_FOG_NONE)
        apply_fog(p, f, fog_factor(p, fc));
    *cbuf = blend(p, f, *cbuf);
    if (p->depth_write)
        *zbuf = (uint16_t) zi;
    return 1;
}

/* ---- spans ----------------------------------------------------------------------------------------------------- */

/* The steps of a 16.16 value from a to b over seg pixels (8, or fewer at a span's end) */
static inline int32_t step16(int32_t a, int32_t b, int seg)
{
    return seg == 8 ? (b - a) >> 3 : (b - a) / seg;
}

int sgl_span_generic(const sgl_pipe *p, const sgl_span *sp)
{
    uint16_t *cb = sp->color, *zb = sp->depth;
    const int n = sp->n, textured = p->env != SGL_ENV_NONE, fogged = p->fog != SGL_FOG_NONE, persp = p->persp;
    const int depth_test = p->depth_test, depth_write = p->depth_write;
    int32_t z = sp->z;
    int32_t c0 = sp->c[0], c1 = sp->c[1], c2 = sp->c[2], c3 = sp->c[3];
    int32_t d0 = sp->dc[0], d1 = sp->dc[1], d2 = sp->dc[2], d3 = sp->dc[3];
    const int32_t dz = sp->dz;
    int32_t u = 0, v = 0;
    float fc = 0.0f;
    int i = 0, passed = 0;

    if (textured || fogged || persp) {
        float w = 1.0f / sp->iw;
        if (textured) {
            u = to_fixed(sp->s * w);
            v = to_fixed(sp->t * w);
        }
        if (fogged)
            fc = sp->f * w;
        if (persp) {
            c0 = colour_fixed(sp->cw[0] * w);
            c1 = colour_fixed(sp->cw[1] * w);
            c2 = colour_fixed(sp->cw[2] * w);
            c3 = colour_fixed(sp->cw[3] * w);
        }
    }
    while (i < n) {
        const int seg = n - i < 8 ? n - i : 8;
        int32_t du = 0, dv = 0, u1 = 0, v1 = 0, e0 = 0, e1 = 0, e2 = 0, e3 = 0;
        float dfc = 0.0f, fc1 = 0.0f;
        int k;
        if (textured || fogged || persp) {
            /* the values at the next segment's first pixel, exact; linear in between */
            const float e = (float) (i + seg);
            const float w = 1.0f / (sp->iw + sp->diw * e);
            if (textured) {
                u1 = to_fixed((sp->s + sp->ds * e) * w);
                v1 = to_fixed((sp->t + sp->dt * e) * w);
                du = step16(u, u1, seg);
                dv = step16(v, v1, seg);
            }
            if (fogged) {
                fc1 = (sp->f + sp->df * e) * w;
                dfc = seg == 8 ? (fc1 - fc) * 0.125f : (fc1 - fc) / (float) seg;
            }
            if (persp) {
                e0 = colour_fixed((sp->cw[0] + sp->dcw[0] * e) * w);
                e1 = colour_fixed((sp->cw[1] + sp->dcw[1] * e) * w);
                e2 = colour_fixed((sp->cw[2] + sp->dcw[2] * e) * w);
                e3 = colour_fixed((sp->cw[3] + sp->dcw[3] * e) * w);
                d0 = step16(c0, e0, seg);
                d1 = step16(c1, e1, seg);
                d2 = step16(c2, e2, seg);
                d3 = step16(c3, e3, seg);
            }
        }
        for (k = 0; k < seg; k++) {
            int zi = z >> 8;
            zi = zi < 0 ? 0 : zi > 0xFFFF ? 0xFFFF : zi;
            if (!depth_test || zi < zb[k]) {
                int f[4];
                f[0] = clamp8(c0 >> 16);
                f[1] = clamp8(c1 >> 16);
                f[2] = clamp8(c2 >> 16);
                f[3] = clamp8(c3 >> 16);
                if (textured)
                    environment(p, f, sample(p, u, v));
                if (fogged)
                    apply_fog(p, f, fog_factor(p, fc));
                cb[k] = blend(p, f, cb[k]);
                if (depth_write)
                    zb[k] = (uint16_t) zi;
                passed++;
            }
            z += dz;
            c0 += d0;
            c1 += d1;
            c2 += d2;
            c3 += d3;
            u += du;
            v += dv;
            fc += dfc;
        }
        u = u1;
        v = v1;
        fc = fc1;
        if (persp) {
            c0 = e0;
            c1 = e1;
            c2 = e2;
            c3 = e3;
        }
        cb += seg;
        zb += seg;
        i += seg;
    }
    return passed;
}

/* ---- specialised span functions -------------------------------------------------------------------------------- */

/* Inlined into each caller, where the depth test and write (and the wrap) are constants: a loop of its own for each */
#if defined(__GNUC__)
#define SPAN_INLINE static inline __attribute__((always_inline))
#else
#define SPAN_INLINE static inline
#endif

/* The depth a pixel is tested and written with, from its 24.8 z, as sgl_span_generic works it out */
static inline int depth16(int32_t z)
{
    const int zi = z >> 8;
    return zi < 0 ? 0 : zi > 0xFFFF ? 0xFFFF : zi;
}

/* The texel coordinates at a span's first pixel, and at its pixel 'at' (the end of a segment), as sgl_span_generic
   works them out */
static inline void uv_first(const sgl_span *sp, int32_t *u, int32_t *v)
{
    const float w = 1.0f / sp->iw;
    *u = to_fixed(sp->s * w);
    *v = to_fixed(sp->t * w);
}

static inline void uv_at(const sgl_span *sp, int at, int32_t *u, int32_t *v)
{
    const float e = (float) at;
    const float w = 1.0f / (sp->iw + sp->diw * e);
    *u = to_fixed((sp->s + sp->ds * e) * w);
    *v = to_fixed((sp->t + sp->dt * e) * w);
}

/* GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA of a fragment over the pixel d: fa the fragment's channels times its alpha,
   ia 255 less its alpha (blend()'s SGL_BLEND_ALPHA) */
static inline uint16_t blend_alpha(const int *fa, int ia, uint16_t d)
{
    return SGL_RGB565(div255(fa[0] + SGL_R8(d) * ia), div255(fa[1] + SGL_G8(d) * ia), div255(fa[2] + SGL_B8(d) * ia));
}

#if SGL_NEON
/* The depths of 8 pixels from their 24.8 z: depth16() in each lane (a saturating narrow) */
static inline uint16x8_t depth16x8(int32x4_t z0, int32x4_t z1)
{
    return vcombine_u16(vqshrun_n_s32(z0, 8), vqshrun_n_s32(z1, 8));
}

/* The sum of the lanes */
static inline int lanes_sum(uint16x8_t v)
{
    const uint64x2_t s = vpaddlq_u32(vpaddlq_u16(v));
    return (int) (vgetq_lane_u64(s, 0) + vgetq_lane_u64(s, 1));
}

/* blend_alpha() on 8 pixels: far, fag, fab the fragment's channels times its alpha, ia 255 less its alpha. The
   channels are read back by bit replication, each product sum divided by 255 as div255() does it,
   (x + ((x + 128) >> 8) + 128) >> 8, and packed by truncation. */
static inline uint16x8_t blend_alpha8(uint16x8_t d, uint16x8_t far, uint16x8_t fag, uint16x8_t fab, uint8x8_t ia)
{
    uint8x8_t r = vand_u8(vshrn_n_u16(d, 8), vdup_n_u8(0xF8));
    uint8x8_t g = vand_u8(vshrn_n_u16(d, 3), vdup_n_u8(0xFC));
    uint8x8_t b = vshl_n_u8(vmovn_u16(d), 3);
    uint16x8_t xr, xg, xb, o;
    r = vsri_n_u8(r, r, 5);
    g = vsri_n_u8(g, g, 6);
    b = vsri_n_u8(b, b, 5);
    xr = vmlal_u8(far, r, ia);
    xg = vmlal_u8(fag, g, ia);
    xb = vmlal_u8(fab, b, ia);
    r = vraddhn_u16(xr, vrshrq_n_u16(xr, 8));
    g = vraddhn_u16(xg, vrshrq_n_u16(xg, 8));
    b = vraddhn_u16(xb, vrshrq_n_u16(xb, 8));
    o = vshll_n_u8(r, 8);
    o = vsriq_n_u16(o, vshll_n_u8(g, 8), 5);
    return vsriq_n_u16(o, vshll_n_u8(b, 8), 11);
}
#endif

/* n pixels of one colour */
static void fill_colour(uint16_t *cb, int n, uint16_t c)
{
#if SGL_NEON
    if (n >= 16) {
        const uint16x8_t v = vdupq_n_u16(c);
        for (; (uintptr_t) cb & 15; n--)
            *cb++ = c;
        for (; n >= 8; n -= 8, cb += 8)
            vst1q_u16(cb, v);
    }
#endif
    for (; n > 0; n--)
        *cb++ = c;
}

/* The same fragment at every pixel (sgl_span_choose's frag565), no blending, no depth test: the sky, and shapes drawn
   in one colour without depth */
static int span_fill(const sgl_pipe *p, const sgl_span *sp)
{
    fill_colour(sp->color, sp->n, p->frag565);
    return sp->n;
}

/* The same with the depth test, and the depth written where zwrite */
SPAN_INLINE int fill_depth(const sgl_pipe *p, const sgl_span *sp, const int zwrite)
{
    uint16_t *cb = sp->color, *zb = sp->depth;
    const uint16_t c = p->frag565;
    const int n = sp->n;
    int32_t z = sp->z;
    const int32_t dz = sp->dz;
    int k = 0, passed = 0;
#if SGL_NEON
    if (n >= 8) {
        static const int32_t lane[4] = {0, 1, 2, 3};
        const int32x4_t dzv = vdupq_n_s32(dz), step = vshlq_n_s32(dzv, 3);
        const uint16x8_t cv = vdupq_n_u16(c);
        int32x4_t z0 = vmlaq_s32(vdupq_n_s32(z), dzv, vld1q_s32(lane));
        int32x4_t z1 = vaddq_s32(z0, vshlq_n_s32(dzv, 2));
        uint16x8_t count = vdupq_n_u16(0);
        for (; k + 8 <= n; k += 8) {
            const uint16x8_t zi = depth16x8(z0, z1), old = vld1q_u16(zb + k);
            const uint16x8_t pass = vcltq_u16(zi, old);
            vst1q_u16(cb + k, vbslq_u16(pass, cv, vld1q_u16(cb + k)));
            if (zwrite)
                vst1q_u16(zb + k, vminq_u16(zi, old));
            count = vsubq_u16(count, pass);
            z0 = vaddq_s32(z0, step);
            z1 = vaddq_s32(z1, step);
        }
        passed = lanes_sum(count);
        z = vgetq_lane_s32(z0, 0);
    }
#endif
    for (; k < n; k++) {
        const int zi = depth16(z);
        if (zi < zb[k]) {
            cb[k] = c;
            if (zwrite)
                zb[k] = (uint16_t) zi;
            passed++;
        }
        z += dz;
    }
    return passed;
}

static int span_fill_z(const sgl_pipe *p, const sgl_span *sp)
{
    return fill_depth(p, sp, 0);
}

static int span_fill_zw(const sgl_pipe *p, const sgl_span *sp)
{
    return fill_depth(p, sp, 1);
}

/* The same fragment at every pixel, blended (the map's background), with the depth test where ztest and the depth
   written where zwrite */
SPAN_INLINE int blend_span(const sgl_pipe *p, const sgl_span *sp, const int ztest, const int zwrite)
{
    uint16_t *cb = sp->color, *zb = sp->depth;
    const int n = sp->n;
    int32_t z = sp->z;
    const int32_t dz = sp->dz;
    int k = 0, passed = 0;
    if (p->eblend == SGL_BLEND_ALPHA) {
        const int a = p->frag[3], ia = 255 - a;
        int fa[3];
        fa[0] = p->frag[0] * a;
        fa[1] = p->frag[1] * a;
        fa[2] = p->frag[2] * a;
#if SGL_NEON
        if (!ztest && n >= 8) {
            const uint16x8_t far = vdupq_n_u16((uint16_t) fa[0]), fag = vdupq_n_u16((uint16_t) fa[1]);
            const uint16x8_t fab = vdupq_n_u16((uint16_t) fa[2]);
            const uint8x8_t iav = vdup_n_u8((uint8_t) ia);
            for (; k + 8 <= n; k += 8)
                vst1q_u16(cb + k, blend_alpha8(vld1q_u16(cb + k), far, fag, fab, iav));
        }
#endif
        for (; k < n; k++) {
            if (ztest) {
                const int zi = depth16(z);
                z += dz;
                if (zi >= zb[k])
                    continue;
                if (zwrite)
                    zb[k] = (uint16_t) zi;
            }
            cb[k] = blend_alpha(fa, ia, cb[k]);
            passed++;
        }
    } else {
        for (; k < n; k++) {
            if (ztest) {
                const int zi = depth16(z);
                z += dz;
                if (zi >= zb[k])
                    continue;
                if (zwrite)
                    zb[k] = (uint16_t) zi;
            }
            cb[k] = blend(p, p->frag, cb[k]);
            passed++;
        }
    }
    return ztest ? passed : n;
}

static int span_blend(const sgl_pipe *p, const sgl_span *sp)
{
    return blend_span(p, sp, 0, 0);
}

static int span_blend_z(const sgl_pipe *p, const sgl_span *sp)
{
    return blend_span(p, sp, 1, 0);
}

static int span_blend_zw(const sgl_pipe *p, const sgl_span *sp)
{
    return blend_span(p, sp, 1, 1);
}

/* Whether the nearest texels along one axis of a segment need no wrapping: never for GL_REPEAT (the mask is the
   wrap); for a clamped axis, where the first and the last of its seg coordinates from u in steps du fall inside the
   level (those between lie between them: the steps stay between a segment's exact ends, far from overflow) */
static inline int seg_inside(int32_t u, int32_t du, int seg, int size, int wrap)
{
    const int32_t last = (int32_t) ((uint32_t) u + (uint32_t) (seg - 1) * (uint32_t) du);
    return wrap == SGL_WRAP_REPEAT ||
           ((unsigned) FLOOR16(u) < (unsigned) size && (unsigned) FLOOR16(last) < (unsigned) size);
}

/* The index of the texel nearest (u, v), as sample_nearest() finds it: masked where the segment needs no wrapping
   (inside), else wrapped as the pipe says */
static inline int nearest_at(const sgl_pipe *p, int32_t u, int32_t v, const int inside)
{
    if (inside)
        return (FLOOR16(v) & (p->th - 1)) * p->tw + (FLOOR16(u) & (p->tw - 1));
    return wrap_nearest(FLOOR16(v), p->th, p->wrap_t) * p->tw + wrap_nearest(FLOOR16(u), p->tw, p->wrap_s);
}

/* The depth test of a segment's seg pixels (1..8) from depth *z in steps dz, the depth written where zwrite: a bit for
   each pixel that passes, the first pixel's the lowest; *z moves on past the segment. A whole segment of 8 is tested
   at once with NEON. (The colours are written after the depths, a pixel's test reading only its own depth: the same
   pixels and depths as sgl_span_generic's pixel by pixel.) */
SPAN_INLINE unsigned depth_seg(uint16_t *zb, int seg, int32_t *z, int32_t dz, const int zwrite)
{
    int32_t zz = *z;
    unsigned pass = 0;
    int k;
#if SGL_NEON
    if (seg == 8) {
        static const int32_t lane[4] = {0, 1, 2, 3};
        static const uint8_t bit[8] = {1, 2, 4, 8, 16, 32, 64, 128};
        const int32x4_t dzv = vdupq_n_s32(dz);
        const int32x4_t z0 = vmlaq_s32(vdupq_n_s32(zz), dzv, vld1q_s32(lane));
        const int32x4_t z1 = vaddq_s32(z0, vshlq_n_s32(dzv, 2));
        const uint16x8_t zi = depth16x8(z0, z1), old = vld1q_u16(zb);
        uint8x8_t b = vand_u8(vmovn_u16(vcltq_u16(zi, old)), vld1_u8(bit));
        if (zwrite)
            vst1q_u16(zb, vminq_u16(zi, old));
        b = vpadd_u8(b, b);
        b = vpadd_u8(b, b);
        b = vpadd_u8(b, b);
        *z = (int32_t) ((uint32_t) zz + 8u * (uint32_t) dz);
        return vget_lane_u8(b, 0);
    }
#endif
    for (k = 0; k < seg; k++) {
        const int zi = depth16(zz);
        if (zi < zb[k]) {
            if (zwrite)
                zb[k] = (uint16_t) zi;
            pass |= 1u << k;
        }
        zz += dz;
    }
    *z = zz;
    return pass;
}

/* The number of bits set in an 8-bit mask */
static inline int bits8(unsigned m)
{
    m = m - ((m >> 1) & 0x55u);
    m = (m & 0x33u) + ((m >> 2) & 0x33u);
    return (int) ((m + (m >> 4)) & 0x0Fu);
}

#if defined(__GNUC__)
#define SPAN_NOINLINE __attribute__((noinline))
#else
#define SPAN_NOINLINE
#endif

/* The pixels of a segment of copy_span() that pass (bits of pass) where the texels need wrapping: rare (at a clamped
   texture's edges), kept out of the common loop */
static SPAN_NOINLINE void copy_wrapped(const sgl_pipe *p, uint16_t *cb, int seg, int32_t u, int32_t v, int32_t du,
                                       int32_t dv, unsigned pass)
{
    int k;
    for (k = 0; k < seg; k++) {
        if (pass >> k & 1)
            cb[k] = p->texels565[nearest_at(p, u, v, 0)];
        u += du;
        v += dv;
    }
}

/* The depth test of a span's n pixels, a segment of 8 at a time: mask[s] the bits of segment s's pixels that pass,
   the depth written where zwrite. Returns how many pass. */
SPAN_INLINE int depth_masks(uint16_t *zb, int n, int32_t z, int32_t dz, const int zwrite, unsigned char *mask)
{
    int i, s, passed = 0;
    for (i = 0, s = 0; i < n; i += 8, s++) {
        const unsigned m = depth_seg(zb + i, n - i < 8 ? n - i : 8, &z, dz, zwrite);
        mask[s] = (unsigned char) m;
        passed += bits8(m);
    }
    return passed;
}

/* The texels of copy_span(): every pixel's (mask NULL), or those of the bits set in mask, a byte for each segment of
   8 pixels */
SPAN_INLINE void copy_texels(const sgl_pipe *p, const sgl_span *sp, const int repeat, const unsigned char *mask)
{
    uint16_t *cb = sp->color;
    const uint16_t *const tex = p->texels565;
    const int n = sp->n, tw = p->tw, ms = p->tw - 1, mt = p->th - 1;
    int32_t u = 0, v = 0;
    int i, s, k, start = 0; /* start: u, v hold the coordinates at pixel i */
    for (i = 0, s = 0; i < n; i += 8, s++) {
        const int seg = n - i < 8 ? n - i : 8;
        const unsigned m = mask ? mask[s] : 0xFFu;
        int32_t u1, v1, du, dv;
        if (!m) {
            start = 0;
            continue;
        }
        /* (the coordinates at a segment's start, as the segment before it ends them) */
        if (i == 0)
            uv_first(sp, &u, &v);
        else if (!start)
            uv_at(sp, i, &u, &v);
        uv_at(sp, i + seg, &u1, &v1);
        du = step16(u, u1, seg);
        dv = step16(v, v1, seg);
        if (!repeat && !(seg_inside(u, du, seg, p->tw, p->wrap_s) && seg_inside(v, dv, seg, p->th, p->wrap_t))) {
            copy_wrapped(p, cb + i, seg, u, v, du, dv, m);
        } else if (m == 0xFFu || m == (1u << seg) - 1) {
            for (k = 0; k < seg; k++) {
                cb[i + k] = tex[(FLOOR16(v) & mt) * tw + (FLOOR16(u) & ms)];
                u += du;
                v += dv;
            }
        } else {
            for (k = 0; k < seg; k++) {
                if (m >> k & 1)
                    cb[i + k] = tex[(FLOOR16(v) & mt) * tw + (FLOOR16(u) & ms)];
                u += du;
                v += dv;
            }
        }
        u = u1;
        v = v1;
        start = 1;
    }
}

/* copy_texels() for each kind of span, a function of its own each, so that its loop has the registers to itself */
static SPAN_NOINLINE void copy_all_repeat(const sgl_pipe *p, const sgl_span *sp)
{
    copy_texels(p, sp, 1, NULL);
}

static SPAN_NOINLINE void copy_all(const sgl_pipe *p, const sgl_span *sp)
{
    copy_texels(p, sp, 0, NULL);
}

static SPAN_NOINLINE void copy_masked_repeat(const sgl_pipe *p, const sgl_span *sp, const unsigned char *mask)
{
    copy_texels(p, sp, 1, mask);
}

static SPAN_NOINLINE void copy_masked(const sgl_pipe *p, const sgl_span *sp, const unsigned char *mask)
{
    copy_texels(p, sp, 0, mask);
}

/* The texel's colour as it is (sgl_span_choose says when), nearest, no blending, no fog: the level's RGB565 copy. The
   floor; the walls with the depth test and write, tested for the whole span first: where every pixel passes (on
   the walls nearly always) the texel loop is the floor's, and segments wholly hidden cost nothing. repeat: both
   coordinates wrap with GL_REPEAT, else as the pipe says. */
SPAN_INLINE int copy_span(const sgl_pipe *p, const sgl_span *sp, const int ztest, const int zwrite, const int repeat)
{
    unsigned char mask[SOFTGL_MAX_SIZE / 8 + 1];
    int passed = sp->n;
    if (ztest)
        passed = depth_masks(sp->depth, sp->n, sp->z, sp->dz, zwrite, mask);
    if (passed == sp->n) {
        if (repeat)
            copy_all_repeat(p, sp);
        else
            copy_all(p, sp);
    } else if (passed) {
        if (repeat)
            copy_masked_repeat(p, sp, mask);
        else
            copy_masked(p, sp, mask);
    }
    return passed;
}

static int span_copy(const sgl_pipe *p, const sgl_span *sp)
{
    return copy_span(p, sp, 0, 0, 0);
}

static int span_copy_z(const sgl_pipe *p, const sgl_span *sp)
{
    return copy_span(p, sp, 1, 0, 0);
}

static int span_copy_zw(const sgl_pipe *p, const sgl_span *sp)
{
    return copy_span(p, sp, 1, 1, 0);
}

static int span_copy_repeat(const sgl_pipe *p, const sgl_span *sp)
{
    return copy_span(p, sp, 0, 0, 1);
}

static int span_copy_repeat_z(const sgl_pipe *p, const sgl_span *sp)
{
    return copy_span(p, sp, 1, 0, 1);
}

static int span_copy_repeat_zw(const sgl_pipe *p, const sgl_span *sp)
{
    return copy_span(p, sp, 1, 1, 1);
}

/* One segment of decal_span(): the pixels whose bit is set in pass, with texel coordinates from u, v in steps du, dv
   and the colour from c0, c1, c2 in steps d0, d1, d2 */
SPAN_INLINE void decal_seg(const sgl_pipe *p, uint16_t *cb, int seg, int32_t u, int32_t v, int32_t du, int32_t dv,
                           int32_t c0, int32_t c1, int32_t c2, int32_t d0, int32_t d1, int32_t d2, unsigned pass,
                           const int inside)
{
    int k;
    for (k = 0; k < seg; k++) {
        if (pass >> k & 1) {
            const uint32_t tx = texel_index(p, nearest_at(p, u, v, inside));
            const int ta = (int) (tx >> 24);
            const int r = clamp8(c0 >> 16), g = clamp8(c1 >> 16), b = clamp8(c2 >> 16);
            if (ta == 0) { /* div255(255 x) is x: the colour */
                cb[k] = SGL_RGB565(r, g, b);
            } else if (ta == 255) { /* the texel */
                cb[k] = SGL_RGB565((int) (tx & 0xFF), (int) ((tx >> 8) & 0xFF), (int) ((tx >> 16) & 0xFF));
            } else {
                const int ca = 255 - ta;
                cb[k] = SGL_RGB565(div255(r * ca + (int) (tx & 0xFF) * ta),
                                   div255(g * ca + (int) ((tx >> 8) & 0xFF) * ta),
                                   div255(b * ca + (int) ((tx >> 16) & 0xFF) * ta));
            }
        }
        c0 += d0;
        c1 += d1;
        c2 += d2;
        u += du;
        v += dv;
    }
}

/* GL_DECAL, nearest, no blending, no fog: the texel over the colour by the texel's alpha (the trails), the colour
   stepped as sgl_span_generic steps it (alpha left out: neither decal nor writing without blending reads it) */
SPAN_INLINE int decal_span(const sgl_pipe *p, const sgl_span *sp, const int ztest, const int zwrite)
{
    unsigned char mask[SOFTGL_MAX_SIZE / 8 + 1];
    uint16_t *cb = sp->color;
    const int n = sp->n, persp = p->persp;
    int32_t u = 0, v = 0;
    int32_t c0 = sp->c[0], c1 = sp->c[1], c2 = sp->c[2];
    int32_t d0 = sp->dc[0], d1 = sp->dc[1], d2 = sp->dc[2];
    int i, s, passed = n, start = 0; /* start: u, v (and a perspective-correct colour) hold pixel i's values */
    if (ztest)
        passed = depth_masks(sp->depth, n, sp->z, sp->dz, zwrite, mask);
    for (i = 0, s = 0; i < n; i += 8, s++) {
        const int seg = n - i < 8 ? n - i : 8;
        const unsigned m = ztest ? mask[s] : 0xFFu;
        int32_t u1, v1, du, dv, e0 = 0, e1 = 0, e2 = 0;
        if (m && !start) {
            /* the values at the segment's start, as the segment before it ends them */
            const float e = (float) i;
            const float w = i == 0 ? 1.0f / sp->iw : 1.0f / (sp->iw + sp->diw * e);
            if (i == 0) {
                u = to_fixed(sp->s * w);
                v = to_fixed(sp->t * w);
            } else {
                u = to_fixed((sp->s + sp->ds * e) * w);
                v = to_fixed((sp->t + sp->dt * e) * w);
            }
            if (persp && i == 0) {
                c0 = colour_fixed(sp->cw[0] * w);
                c1 = colour_fixed(sp->cw[1] * w);
                c2 = colour_fixed(sp->cw[2] * w);
            } else if (persp) {
                c0 = colour_fixed((sp->cw[0] + sp->dcw[0] * e) * w);
                c1 = colour_fixed((sp->cw[1] + sp->dcw[1] * e) * w);
                c2 = colour_fixed((sp->cw[2] + sp->dcw[2] * e) * w);
            }
        }
        if (m) {
            const float e = (float) (i + seg);
            const float w = 1.0f / (sp->iw + sp->diw * e);
            u1 = to_fixed((sp->s + sp->ds * e) * w);
            v1 = to_fixed((sp->t + sp->dt * e) * w);
            du = step16(u, u1, seg);
            dv = step16(v, v1, seg);
            if (persp) {
                e0 = colour_fixed((sp->cw[0] + sp->dcw[0] * e) * w);
                e1 = colour_fixed((sp->cw[1] + sp->dcw[1] * e) * w);
                e2 = colour_fixed((sp->cw[2] + sp->dcw[2] * e) * w);
                d0 = step16(c0, e0, seg);
                d1 = step16(c1, e1, seg);
                d2 = step16(c2, e2, seg);
            }
            if (seg_inside(u, du, seg, p->tw, p->wrap_s) && seg_inside(v, dv, seg, p->th, p->wrap_t))
                decal_seg(p, cb + i, seg, u, v, du, dv, c0, c1, c2, d0, d1, d2, m, 1);
            else
                decal_seg(p, cb + i, seg, u, v, du, dv, c0, c1, c2, d0, d1, d2, m, 0);
            u = u1;
            v = v1;
            start = 1;
        } else {
            start = 0;
        }
        if (persp) {
            c0 = e0;
            c1 = e1;
            c2 = e2;
        } else {
            /* the colour steps on across segments, as sgl_span_generic steps it */
            c0 = (int32_t) ((uint32_t) c0 + (uint32_t) seg * (uint32_t) d0);
            c1 = (int32_t) ((uint32_t) c1 + (uint32_t) seg * (uint32_t) d1);
            c2 = (int32_t) ((uint32_t) c2 + (uint32_t) seg * (uint32_t) d2);
        }
    }
    return passed;
}

static int span_decal(const sgl_pipe *p, const sgl_span *sp)
{
    return decal_span(p, sp, 0, 0);
}

static int span_decal_z(const sgl_pipe *p, const sgl_span *sp)
{
    return decal_span(p, sp, 1, 0);
}

static int span_decal_zw(const sgl_pipe *p, const sgl_span *sp)
{
    return decal_span(p, sp, 1, 1);
}

/* One segment of modulate_blend_span(): the pixels whose bit is set in pass, with texel coordinates from u, v in
   steps du, dv; linear: bilinear sampling (inside unused) */
SPAN_INLINE void modulate_blend_seg(const sgl_pipe *p, uint16_t *cb, int seg, int32_t u, int32_t v, int32_t du,
                                    int32_t dv, unsigned pass, const int linear, const int inside)
{
    const int fr = p->rgba[0], fg = p->rgba[1], fb = p->rgba[2], fa = p->rgba[3];
    int k;
    for (k = 0; k < seg; k++) {
        if (pass >> k & 1) {
            int a, tr = 0, tg = 0, tb = 0;
            if (linear) {
                footprint q;
                linear_footprint(p, u, v, &q);
                a = mul8(fa, linear_channel(&q, 24));
                if (a) {
                    tr = linear_channel(&q, 0);
                    tg = linear_channel(&q, 8);
                    tb = linear_channel(&q, 16);
                }
            } else {
                const uint32_t tx = texel_index(p, nearest_at(p, u, v, inside));
                a = mul8(fa, (int) (tx >> 24));
                tr = (int) (tx & 0xFF);
                tg = (int) ((tx >> 8) & 0xFF);
                tb = (int) ((tx >> 16) & 0xFF);
            }
            if (a) {
                const int ia = 255 - a;
                const uint16_t d = cb[k];
                cb[k] = SGL_RGB565(div255(mul8(fr, tr) * a + SGL_R8(d) * ia),
                                   div255(mul8(fg, tg) * a + SGL_G8(d) * ia),
                                   div255(mul8(fb, tb) * a + SGL_B8(d) * ia));
            }
        }
        u += du;
        v += dv;
    }
}

/* GL_MODULATE of the flat colour, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, no fog: the text (bilinear) and the impact's
   flash (nearest). Where the fragment's alpha comes to 0 the pixel stays as it is, which is what blending gives it;
   bilinear sampling filters the alpha first and the colour only where that is not 0. linear: the span's filter, as
   the pipe has it for the span's level. The depth tested for the whole span first, as in copy_span(). */
SPAN_INLINE int modulate_blend_span(const sgl_pipe *p, const sgl_span *sp, const int ztest, const int zwrite,
                                    const int linear)
{
    unsigned char mask[SOFTGL_MAX_SIZE / 8 + 1];
    uint16_t *cb = sp->color;
    const int n = sp->n;
    int32_t u = 0, v = 0;
    int i, s, passed = n, start = 0;
    if (ztest)
        passed = depth_masks(sp->depth, n, sp->z, sp->dz, zwrite, mask);
    for (i = 0, s = 0; i < n; i += 8, s++) {
        const int seg = n - i < 8 ? n - i : 8;
        const unsigned m = ztest ? mask[s] : 0xFFu;
        int32_t u1, v1, du, dv;
        if (!m) {
            start = 0;
            continue;
        }
        if (i == 0)
            uv_first(sp, &u, &v);
        else if (!start)
            uv_at(sp, i, &u, &v);
        uv_at(sp, i + seg, &u1, &v1);
        du = step16(u, u1, seg);
        dv = step16(v, v1, seg);
        if (linear)
            modulate_blend_seg(p, cb + i, seg, u, v, du, dv, m, 1, 0);
        else if (seg_inside(u, du, seg, p->tw, p->wrap_s) && seg_inside(v, dv, seg, p->th, p->wrap_t))
            modulate_blend_seg(p, cb + i, seg, u, v, du, dv, m, 0, 1);
        else
            modulate_blend_seg(p, cb + i, seg, u, v, du, dv, m, 0, 0);
        u = u1;
        v = v1;
        start = 1;
    }
    return passed;
}

static int span_modulate_blend(const sgl_pipe *p, const sgl_span *sp)
{
    return p->linear ? modulate_blend_span(p, sp, 0, 0, 1) : modulate_blend_span(p, sp, 0, 0, 0);
}

static int span_modulate_blend_z(const sgl_pipe *p, const sgl_span *sp)
{
    return p->linear ? modulate_blend_span(p, sp, 1, 0, 1) : modulate_blend_span(p, sp, 1, 0, 0);
}

static int span_modulate_blend_zw(const sgl_pipe *p, const sgl_span *sp)
{
    return p->linear ? modulate_blend_span(p, sp, 1, 1, 1) : modulate_blend_span(p, sp, 1, 1, 0);
}

/* Colour stepped linearly (persp off), no texture, blended, no fog: the glow round an explosion */
SPAN_INLINE int smooth_blend_span(const sgl_pipe *p, const sgl_span *sp, const int ztest, const int zwrite)
{
    uint16_t *cb = sp->color, *zb = sp->depth;
    int32_t z = sp->z, c0 = sp->c[0], c1 = sp->c[1], c2 = sp->c[2], c3 = sp->c[3];
    const int32_t dz = sp->dz, d0 = sp->dc[0], d1 = sp->dc[1], d2 = sp->dc[2], d3 = sp->dc[3];
    int k, passed = 0;
    for (k = 0; k < sp->n; k++) {
        const int zi = ztest ? depth16(z) : 0;
        if (!ztest || zi < zb[k]) {
            int f[4];
            f[0] = clamp8(c0 >> 16);
            f[1] = clamp8(c1 >> 16);
            f[2] = clamp8(c2 >> 16);
            f[3] = clamp8(c3 >> 16);
            cb[k] = blend(p, f, cb[k]);
            if (zwrite)
                zb[k] = (uint16_t) zi;
            passed++;
        }
        z += dz;
        c0 += d0;
        c1 += d1;
        c2 += d2;
        c3 += d3;
    }
    return ztest ? passed : sp->n;
}

static int span_smooth_blend(const sgl_pipe *p, const sgl_span *sp)
{
    return smooth_blend_span(p, sp, 0, 0);
}

static int span_smooth_blend_z(const sgl_pipe *p, const sgl_span *sp)
{
    return smooth_blend_span(p, sp, 1, 0);
}

static int span_smooth_blend_zw(const sgl_pipe *p, const sgl_span *sp)
{
    return smooth_blend_span(p, sp, 1, 1);
}

/* Colour perspective correct (persp on), no texture, no blending, no fog, the depth tested and written: lit models
   whose colour changes much across a triangle at an angle (alpha left out: writing without blending never reads it) */
static int span_smooth_persp_depth(const sgl_pipe *p, const sgl_span *sp)
{
    uint16_t *cb = sp->color, *zb = sp->depth;
    const int n = sp->n;
    int32_t z = sp->z, c0, c1, c2;
    const int32_t dz = sp->dz;
    int i = 0, passed = 0;
    (void) p;
    {
        const float w = 1.0f / sp->iw;
        c0 = colour_fixed(sp->cw[0] * w);
        c1 = colour_fixed(sp->cw[1] * w);
        c2 = colour_fixed(sp->cw[2] * w);
    }
    while (i < n) {
        const int seg = n - i < 8 ? n - i : 8;
        const float e = (float) (i + seg);
        const float w = 1.0f / (sp->iw + sp->diw * e);
        const int32_t e0 = colour_fixed((sp->cw[0] + sp->dcw[0] * e) * w);
        const int32_t e1 = colour_fixed((sp->cw[1] + sp->dcw[1] * e) * w);
        const int32_t e2 = colour_fixed((sp->cw[2] + sp->dcw[2] * e) * w);
        const int32_t d0 = step16(c0, e0, seg), d1 = step16(c1, e1, seg), d2 = step16(c2, e2, seg);
        int k;
        for (k = 0; k < seg; k++) {
            const int zi = depth16(z);
            if (zi < zb[k]) {
                cb[k] = SGL_RGB565(clamp8(c0 >> 16), clamp8(c1 >> 16), clamp8(c2 >> 16));
                zb[k] = (uint16_t) zi;
                passed++;
            }
            z += dz;
            c0 += d0;
            c1 += d1;
            c2 += d2;
        }
        c0 = e0;
        c1 = e1;
        c2 = e2;
        cb += seg;
        zb += seg;
        i += seg;
    }
    return passed;
}

/* Colour stepped linearly (persp off), no texture, no blending, no fog, the depth tested and written: the lit models */
static int span_smooth_depth(const sgl_pipe *p, const sgl_span *sp)
{
    uint16_t *cb = sp->color, *zb = sp->depth;
    int32_t z = sp->z, r = sp->c[0], g = sp->c[1], b = sp->c[2];
    const int32_t dz = sp->dz, dr = sp->dc[0], dg = sp->dc[1], db = sp->dc[2];
    int k, passed = 0;
    (void) p;
    for (k = 0; k < sp->n; k++) {
        int zi = z >> 8;
        zi = zi < 0 ? 0 : zi > 0xFFFF ? 0xFFFF : zi;
        if (zi < zb[k]) {
            cb[k] = SGL_RGB565(clamp8(r >> 16), clamp8(g >> 16), clamp8(b >> 16));
            zb[k] = (uint16_t) zi;
            passed++;
        }
        z += dz;
        r += dr;
        g += dg;
        b += db;
    }
    return passed;
}

/* ---- choosing ------------------------------------------------------------------------------------------------- */

static const struct {
    sgl_span_fn fn;
    const char *name;
} span_names[] = {
    {sgl_span_generic, "generic"},
    {span_smooth_depth, "smooth_depth"},
    {span_smooth_persp_depth, "smooth_persp_depth"},
    {span_smooth_blend, "smooth_blend"},
    {span_smooth_blend_z, "smooth_blend_z"},
    {span_smooth_blend_zw, "smooth_blend_zw"},
    {span_fill, "fill"},
    {span_fill_z, "fill_z"},
    {span_fill_zw, "fill_zw"},
    {span_blend, "blend"},
    {span_blend_z, "blend_z"},
    {span_blend_zw, "blend_zw"},
    {span_copy, "copy"},
    {span_copy_z, "copy_z"},
    {span_copy_zw, "copy_zw"},
    {span_copy_repeat, "copy_repeat"},
    {span_copy_repeat_z, "copy_repeat_z"},
    {span_copy_repeat_zw, "copy_repeat_zw"},
    {span_decal, "decal"},
    {span_decal_z, "decal_z"},
    {span_decal_zw, "decal_zw"},
    {span_modulate_blend, "modulate_blend"},
    {span_modulate_blend_z, "modulate_blend_z"},
    {span_modulate_blend_zw, "modulate_blend_zw"},
};
#define SPAN_KINDS ((int) (sizeof(span_names) / sizeof(span_names[0])))

static int check_spans = -1, count_spans; /* SOFTGL_CHECK_SPANS and SOFTGL_SPAN_COUNTS, read once */
static unsigned long checked_spans, wrong_spans;
static unsigned long span_count[SPAN_KINDS], span_pixels[SPAN_KINDS];

static int span_index(sgl_span_fn fn)
{
    int i;
    for (i = 0; i < SPAN_KINDS; i++)
        if (span_names[i].fn == fn)
            return i;
    return 0;
}

const char *sgl_span_name(const sgl_pipe *p)
{
    return span_names[span_index(p->checked ? p->checked : p->fn)].name;
}

static void report_spans(void)
{
    int i;
    unsigned long px = 0;
    if (check_spans)
        fprintf(stderr, "[softgl] spans checked against the generic span function: %lu, %lu of them differing\n",
                checked_spans, wrong_spans);
    if (!count_spans)
        return;
    for (i = 0; i < SPAN_KINDS; i++)
        px += span_pixels[i];
    fprintf(stderr, "[softgl] span functions: spans, pixels, share of the pixels\n");
    for (i = 0; i < SPAN_KINDS; i++)
        if (span_count[i])
            fprintf(stderr, "[softgl]   %-20s %12lu %12lu %6.2f%%\n", span_names[i].name, span_count[i],
                    span_pixels[i], 100.0 * (double) span_pixels[i] / (double) (px ? px : 1));
}

void sgl_span_spoil(sgl_span *sp, int reads)
{
    int k;
    if (!(reads & SGL_NEEDS_Z)) {
        sp->z = 0x55555555;
        sp->dz = -0x2AAAAAAB;
    }
    for (k = 0; k < 4; k++) {
        if (!(reads & SGL_NEEDS_C)) {
            sp->c[k] = 0x7FFF0000;
            sp->dc[k] = 0x01010101;
        }
        if (!(reads & SGL_NEEDS_CW))
            sp->cw[k] = sp->dcw[k] = NAN;
    }
    if (!(reads & SGL_NEEDS_W))
        sp->iw = sp->diw = NAN;
    if (!(reads & SGL_NEEDS_ST))
        sp->s = sp->ds = sp->t = sp->dt = NAN;
    if (!(reads & SGL_NEEDS_F))
        sp->f = sp->df = NAN;
}

/* What SOFTGL_SPAN_COUNTS and SOFTGL_CHECK_SPANS ask for, around the span function chosen: the spans and pixels each
   function draws counted; a specialised function and the generic one run on the same span and compared to the bit,
   the specialised one's pixels kept. The specialised one runs on a copy of the span spoilt where it says it does not
   read, as the rasteriser leaves those values when not checking. */
static int span_debug(const sgl_pipe *p, const sgl_span *sp)
{
    uint16_t c0[SOFTGL_MAX_SIZE], z0[SOFTGL_MAX_SIZE], c1[SOFTGL_MAX_SIZE], z1[SOFTGL_MAX_SIZE];
    const size_t bytes = (size_t) sp->n * 2;
    sgl_span spoilt;
    int a, b;
    if (count_spans) {
        const int i = span_index(p->checked);
        span_count[i]++;
        span_pixels[i] += (unsigned long) sp->n;
    }
    if (!check_spans || p->checked == sgl_span_generic)
        return p->checked(p, sp);
    memcpy(c0, sp->color, bytes);
    memcpy(z0, sp->depth, bytes);
    a = sgl_span_generic(p, sp);
    memcpy(c1, sp->color, bytes);
    memcpy(z1, sp->depth, bytes);
    memcpy(sp->color, c0, bytes);
    memcpy(sp->depth, z0, bytes);
    spoilt = *sp;
    sgl_span_spoil(&spoilt, p->reads);
    b = p->checked(p, &spoilt);
    checked_spans++;
    if (a != b || memcmp(c1, sp->color, bytes) || memcmp(z1, sp->depth, bytes)) {
        if (wrong_spans++ < 10)
            fprintf(stderr, "[softgl] span at %d,%d (%d pixels): %s differs from the generic span function\n", sp->x,
                    sp->y, sp->n, span_names[span_index(p->checked)].name);
    }
    return b;
}

void sgl_span_choose(sgl_pipe *p)
{
    sgl_span_fn fn = sgl_span_generic;
    const int textured = p->env != SGL_ENV_NONE, zt = p->depth_test, zw = p->depth_write;
    /* what the generic function reads; the colour as the persp flag says */
    const int colour = p->persp ? SGL_NEEDS_CW : SGL_NEEDS_C;
    const int all = SGL_NEEDS_Z | colour | (textured || p->fog != SGL_FOG_NONE || p->persp ? SGL_NEEDS_W : 0) |
                    (textured ? SGL_NEEDS_ST : 0) | (p->fog != SGL_FOG_NONE ? SGL_NEEDS_F : 0);
    const int z = zt ? SGL_NEEDS_Z : 0;
    int needs = all;
    p->eblend = p->opaque && p->blend == SGL_BLEND_ALPHA ? SGL_BLEND_NONE : p->blend;
    if (p->fog != SGL_FOG_NONE) {
        /* fog: the generic function */
    } else if (p->flat && (!textured || p->tex_const)) {
        /* the same fragment at every pixel */
        int f[4], k;
        for (k = 0; k < 4; k++)
            f[k] = p->rgba[k];
        if (textured)
            environment(p, f, p->tex_texel);
        for (k = 0; k < 4; k++)
            p->frag[k] = f[k];
        p->frag565 = SGL_RGB565(f[0], f[1], f[2]);
        if (p->eblend == SGL_BLEND_NONE)
            fn = !zt ? span_fill : zw ? span_fill_zw : span_fill_z;
        else
            fn = !zt ? span_blend : zw ? span_blend_zw : span_blend_z;
        needs = z;
    } else if (textured) {
        /* the texel as it is: replaced, a decal without alpha, modulated by white (mul8(255, t) is t) */
        const int white = p->flat && p->rgba[0] == 255 && p->rgba[1] == 255 && p->rgba[2] == 255;
        if (p->nearest && p->eblend == SGL_BLEND_NONE && !p->tex_alpha &&
            (p->env == SGL_ENV_REPLACE || p->env == SGL_ENV_DECAL || (p->env == SGL_ENV_MODULATE && white))) {
            if (p->wrap_s == SGL_WRAP_REPEAT && p->wrap_t == SGL_WRAP_REPEAT)
                fn = !zt ? span_copy_repeat : zw ? span_copy_repeat_zw : span_copy_repeat_z;
            else
                fn = !zt ? span_copy : zw ? span_copy_zw : span_copy_z;
            needs = z | SGL_NEEDS_W | SGL_NEEDS_ST;
        } else if (p->nearest && p->eblend == SGL_BLEND_NONE && p->env == SGL_ENV_DECAL) {
            fn = !zt ? span_decal : zw ? span_decal_zw : span_decal_z;
            needs = z | colour | SGL_NEEDS_W | SGL_NEEDS_ST;
        } else if (p->eblend == SGL_BLEND_ALPHA && p->env == SGL_ENV_MODULATE && p->flat) {
            fn = !zt ? span_modulate_blend : zw ? span_modulate_blend_zw : span_modulate_blend_z;
            needs = z | SGL_NEEDS_W | SGL_NEEDS_ST;
        }
    } else if (p->eblend == SGL_BLEND_NONE) {
        if (zt && zw) {
            fn = p->persp ? span_smooth_persp_depth : span_smooth_depth;
            needs = p->persp ? SGL_NEEDS_Z | SGL_NEEDS_W | SGL_NEEDS_CW : SGL_NEEDS_Z | SGL_NEEDS_C;
        }
    } else if (!p->persp) {
        fn = !zt ? span_smooth_blend : zw ? span_smooth_blend_zw : span_smooth_blend_z;
        needs = z | SGL_NEEDS_C;
    }
    if (check_spans < 0) {
        const char *s = getenv("SOFTGL_CHECK_SPANS"), *c = getenv("SOFTGL_SPAN_COUNTS");
        check_spans = s && *s && *s != '0';
        count_spans = c && *c && *c != '0';
        if (check_spans || count_spans)
            atexit(report_spans); /* programs end with exit(), without destroying their context */
    }
    p->checked = NULL;
    p->reads = needs;
    if (count_spans || (check_spans && fn != sgl_span_generic)) {
        /* (the generic function may run on the span: it gets what it reads) */
        p->checked = fn;
        fn = span_debug;
        needs = all;
    }
    p->needs = needs;
    p->fn = fn;
}
