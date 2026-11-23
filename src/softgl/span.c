/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Span functions: the pixel pipeline over one row of a triangle (sgl_raster.h for the contract), and the same for
 * the single pixels of lines and points.
 *
 * sgl_span_generic does any pipe: it works in segments of 8 pixels, divides by w at each segment's ends for the
 * texture and fog coordinates (and the colour, where the triangle needs it) and steps linearly in between, and per
 * pixel tests depth, samples (nearest or bilinear, repeat, clamp to edge or clamp with border), applies the texture
 * environment (modulate, decal, replace), fog and blending, and writes RGB565 and depth. sgl_span_choose() is where
 * specialised span functions are chosen; the one here (colour stepped linearly, no texture, no blending, no fog,
 * depth tested and written: the lit models and their shadows) shows the shape, and SOFTGL_CHECK_SPANS=1 in the
 * environment compares every span it draws with the generic one.
 *
 * Adapted from my other FunKey S projects.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sgl_raster.h"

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

/* The texel at (x, y) of the level, as r | g << 8 | b << 16 | a << 24 */
static inline uint32_t texel(const sgl_pipe *p, int x, int y)
{
    const unsigned char *q = p->texels + ((size_t) y * (size_t) p->tw + (size_t) x) * 4;
    return (uint32_t) q[0] | (uint32_t) q[1] << 8 | (uint32_t) q[2] << 16 | (uint32_t) q[3] << 24;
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

static inline uint32_t sample_linear(const sgl_pipe *p, int32_t u, int32_t v)
{
    int x0, y0, fx, fy, k;
    uint32_t c00, c10, c01, c11, out = 0;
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
    fx = (u >> 8) & 0xFF;
    fy = (v >> 8) & 0xFF;
    c00 = texel_or_border(p, x0, y0);
    c10 = texel_or_border(p, x0 + 1, y0);
    c01 = texel_or_border(p, x0, y0 + 1);
    c11 = texel_or_border(p, x0 + 1, y0 + 1);
    for (k = 0; k < 32; k += 8) {
        int top = (int) ((c00 >> k) & 0xFF) * (256 - fx) + (int) ((c10 >> k) & 0xFF) * fx;
        int bot = (int) ((c01 >> k) & 0xFF) * (256 - fx) + (int) ((c11 >> k) & 0xFF) * fx;
        out |= (uint32_t) ((top * (256 - fy) + bot * fy + 32768) >> 16) << k;
    }
    return out;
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

/* Colour stepped linearly (persp off), no texture, no blending, no fog, the depth tested and written */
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

static int check_spans = -1; /* SOFTGL_CHECK_SPANS, read once */
static unsigned long checked_spans, wrong_spans;

static void report_checks(void)
{
    fprintf(stderr, "[softgl] spans checked against the generic span function: %lu, %lu of them differing\n",
            checked_spans, wrong_spans);
}

/* A specialised span function and the generic one on the same span, compared to the bit; the specialised one's
   pixels are kept */
static int span_check(const sgl_pipe *p, const sgl_span *sp)
{
    uint16_t c0[SOFTGL_MAX_SIZE], z0[SOFTGL_MAX_SIZE], c1[SOFTGL_MAX_SIZE], z1[SOFTGL_MAX_SIZE];
    const size_t bytes = (size_t) sp->n * 2;
    int a, b;
    memcpy(c0, sp->color, bytes);
    memcpy(z0, sp->depth, bytes);
    a = sgl_span_generic(p, sp);
    memcpy(c1, sp->color, bytes);
    memcpy(z1, sp->depth, bytes);
    memcpy(sp->color, c0, bytes);
    memcpy(sp->depth, z0, bytes);
    b = p->checked(p, sp);
    checked_spans++;
    if (a != b || memcmp(c1, sp->color, bytes) || memcmp(z1, sp->depth, bytes)) {
        if (wrong_spans++ < 10)
            fprintf(stderr, "[softgl] span at %d,%d (%d pixels): a specialised span function differs\n", sp->x, sp->y,
                    sp->n);
    }
    return b;
}

void sgl_span_choose(sgl_pipe *p)
{
    sgl_span_fn fn = sgl_span_generic;
    p->eblend = p->opaque && p->blend == SGL_BLEND_ALPHA ? SGL_BLEND_NONE : p->blend;
    if (p->env == SGL_ENV_NONE && p->eblend == SGL_BLEND_NONE && p->fog == SGL_FOG_NONE && !p->persp &&
        p->depth_test && p->depth_write)
        fn = span_smooth_depth;
    if (check_spans < 0) {
        const char *s = getenv("SOFTGL_CHECK_SPANS");
        check_spans = s && *s && *s != '0';
        if (check_spans)
            atexit(report_checks); /* programs end with exit(), without destroying their context */
    }
    p->checked = NULL;
    if (check_spans && fn != sgl_span_generic) {
        p->checked = fn;
        fn = span_check;
    }
    p->fn = fn;
}
