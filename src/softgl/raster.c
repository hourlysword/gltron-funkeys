/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The back end: primitives into an RGB565 colour buffer and a 16-bit depth buffer, both the context's size, row 0 at
 * the top (sgl_backend.h), and what it takes counted for the statistics.
 *
 * Triangles. prepare() snaps the vertices to 1/256 pixel (as the reference renderer does), sorts them from the top,
 * and walks the edges row by row in exact integer arithmetic: an edge's first pixel at or right of it on a row is
 * kept as a quotient and a remainder and stepped from row to row without division, so the top-left rule holds
 * exactly (a pixel whose centre is on an edge belongs to the triangle on its right, and on a flat top edge to the
 * triangle below) and two triangles sharing an edge touch each of its pixels once. A triangle with no pixel centre
 * between its leftmost and rightmost vertex is reported empty before its edges are set up; the edges' divisions are
 * done in 32 bits where the values fit (as on every small triangle), else in 64. It stops at the first row with a
 * pixel inside the viewport: a triangle with none is reported empty before anything else is worked out for it.
 * draw() chooses the span function first (span.c), from the draw state and the triangle (whether its fragments are
 * all opaque, whether its colour is the same at its three vertices, whether it needs the divide), then sets up from
 * the snapped positions only the planes of the values that function reads (depth; texture coordinates and fog
 * coordinate over w; 1/w; the colour, over w too where linear interpolation would be off by half a unit or more, as
 * on a long trail whose ends differ in colour), starts each row's span from them at its first pixel's centre, and
 * hands the span to the function, which steps in fixed point with the perspective divide every 8 pixels.
 *
 * The pixel pipeline (sgl_pipe) is set up once per draw state; per triangle only the texture's level and filter and
 * the flags above are decided. Where the filters take no mipmaps and minifying samples as magnifying does (the
 * console's nearest filtering), the level is level 0 whatever the scale. Otherwise the mipmap level is chosen for
 * each span, from the texel-to-pixel ratio at its middle (OpenGL picks it per pixel): the floor, a few triangles from
 * near the camera to far away, then fades into the distance as with OpenGL. GL_*_MIPMAP_LINEAR takes the nearest
 * level instead of blending two. With SOFTGL_LOD=triangle in the environment the level is chosen once per triangle,
 * at its centroid: a logarithm per row less, and far grid lines that stay sharp and sparkle.
 *
 * Lines are one pixel wide, a pixel per column (or row) along the major axis at the centre of each, from the
 * start up to but not including the end; antialiasing (GL_LINE_SMOOTH) is not done. Points are squares of the
 * point size rounded to whole pixels. Both go through the same pixel pipeline as triangles, a pixel at a time, with
 * colour and texture coordinates perspective correct.
 *
 * With SOFTGL_DRAW=0 nothing is drawn and there are no buffers: primitives are walked and counted only.
 *
 * Adapted from my other FunKey S projects.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "sgl_raster.h"

#define SUB_BITS 8
#define SUB_ONE (1 << SUB_BITS)
#define SUB_HALF (SUB_ONE >> 1)

/* An edge on the current row: q is the first pixel whose centre is at or right of it. With N the edge's x at the row's
   centre, minus half a pixel, times D (all in 1/SUB_ONE pixel), q = ceil(N / D) and r = q * D - N; from row to row
   N grows by S = a * D + b. */
typedef struct edge {
    int32_t q, r;
    int32_t a, b, D;
} edge;

/* The triangle prepare() accepted */
typedef struct tri {
    int order[3];          /* prepare()'s arguments from the top vertex down */
    int32_t X[3], Y[3];    /* their snapped positions, 1/SUB_ONE pixel */
    int64_t area2;         /* twice the signed area in (1/SUB_ONE pixel)^2: positive when the middle vertex is right */
    int y, ymid, yend;     /* the first row with a pixel, the first row of the lower half, one past the last row */
    int long_left;         /* the long edge (top to bottom vertex) is the left one */
    int lower;             /* es is the lower short edge */
    edge el, es;           /* the long edge and the current short edge at row y */
} tri;

/* A value across a triangle: v = a + dx * (x - x0) + dy * (y - y0), x0, y0 the top vertex */
typedef struct plane {
    float a, dx, dy;
} plane;

typedef struct raster {
    sgl_backend base;
    int w, h, draw;
    uint16_t *color, *depth;
    tri t;
    sgl_pipe pipe;
    unsigned pipe_version; /* the draw state the pipe was set up for */
    int lod_row;           /* the mipmap level is chosen per span (0 with SOFTGL_LOD=triangle: once per triangle) */
    sgl_span sp;           /* the span handed to the span function: what it does not read keeps older values */
} raster;

/* ---- integer helpers ------------------------------------------------------------------------------------------- */

static int64_t floor_div(int64_t n, int64_t d) /* d > 0 */
{
    int64_t q = n / d;
    if (q * d > n)
        q--;
    return q;
}

static int64_t ceil_div(int64_t n, int64_t d) /* d > 0 */
{
    return -floor_div(-n, d);
}

/* The same in 32 bits, for values that fit: a division the processor does itself (the 64-bit one is a library
   call) */
static inline int32_t floor_div32(int32_t n, int32_t d) /* d > 0 */
{
    int32_t q = n / d;
    if (q * d > n)
        q--;
    return q;
}

static inline int32_t ceil_div32(int32_t n, int32_t d) /* d > 0 */
{
    int32_t q = n / d;
    if (q * d < n)
        q++;
    return q;
}

static inline int fits32(int64_t v)
{
    return v > -2147483647 - 1 && v <= 2147483647;
}

/* The first pixel (column or row) whose centre is at or past v (1/SUB_ONE pixel): ceil((v - SUB_HALF) / SUB_ONE),
   a shift where ceil_div() would divide */
static inline int64_t first_centre(int32_t v)
{
    return -(((int64_t) SUB_HALF - v) >> SUB_BITS);
}

/* (int32_t) floorf(v) and (int32_t) ceilf(v) without the library call: below 2^23 the integer part converts exactly
   and the rest is worked out inline; past it a float has no fraction, and the library is kept for what converting
   gives there (a NaN, a value beyond 32 bits) */
static inline int32_t floor_int(float v)
{
    if (v > -8388608.0f && v < 8388608.0f) {
        const int32_t i = (int32_t) v;
        return (float) i > v ? i - 1 : i;
    }
    return (int32_t) floorf(v);
}

static inline int32_t ceil_int(float v)
{
    if (v > -8388608.0f && v < 8388608.0f) {
        const int32_t i = (int32_t) v;
        return (float) i < v ? i + 1 : i;
    }
    return (int32_t) ceilf(v);
}

/* floor(v * SUB_ONE + 0.5): the position in 1/SUB_ONE pixel */
static int32_t snap(float v)
{
    return floor_int(v * (float) SUB_ONE + 0.5f);
}

static void edge_init(edge *e, int32_t px, int32_t py, int32_t qx, int32_t qy, int row)
{
    int64_t dx = (int64_t) qx - px, dy = (int64_t) qy - py;
    int64_t D = (int64_t) SUB_ONE * dy;
    int64_t yc = (int64_t) row * SUB_ONE + SUB_HALF;
    int64_t N = ((int64_t) px - SUB_HALF) * dy + (yc - py) * dx;
    int64_t S = (int64_t) SUB_ONE * dx, q, a;
    if (fits32(N) && fits32(D) && fits32(S)) {
        q = ceil_div32((int32_t) N, (int32_t) D);
        a = floor_div32((int32_t) S, (int32_t) D);
    } else {
        q = ceil_div(N, D);
        a = floor_div(S, D);
    }
    e->q = (int32_t) q;
    e->r = (int32_t) (q * D - N);
    e->a = (int32_t) a;
    e->b = (int32_t) (S - a * D);
    e->D = (int32_t) D;
}

static void edge_step(edge *e)
{
    e->q += e->a;
    e->r -= e->b;
    if (e->r < 0) {
        e->q++;
        e->r += e->D;
    }
}

/* ---- the pipe -------------------------------------------------------------------------------------------------- */

static int blend_mode(const sgl_draw_state *st)
{
    if (!st->blend)
        return SGL_BLEND_NONE;
    if (st->blend_src == GL_SRC_ALPHA && st->blend_dst == GL_ONE_MINUS_SRC_ALPHA)
        return SGL_BLEND_ALPHA;
    if (st->blend_src == GL_SRC_ALPHA && st->blend_dst == GL_ONE)
        return SGL_BLEND_ADD_ALPHA;
    if (st->blend_src == GL_ONE && st->blend_dst == GL_ONE)
        return SGL_BLEND_ADD;
    return SGL_BLEND_GENERIC;
}

static int wrap_mode(GLenum w)
{
    return w == GL_REPEAT ? SGL_WRAP_REPEAT : w == GL_CLAMP ? SGL_WRAP_BORDER : SGL_WRAP_EDGE;
}

/* The pipe's fields that depend on the draw state alone */
static void pipe_state(raster *r, const sgl_draw_state *st)
{
    sgl_pipe *p = &r->pipe;
    const sgl_texture *tex = st->texture;
    if (r->pipe_version == st->version)
        return;
    r->pipe_version = st->version;
    p->depth_test = st->depth_test;
    p->depth_write = st->depth_write;
    p->blend = blend_mode(st);
    p->bsrc = st->key.blend_src;
    p->bdst = st->key.blend_dst;
    p->env = tex ? st->key.env : SGL_ENV_NONE;
    p->tex_rgba = tex && tex->level[0].internal == GL_RGBA;
    if (tex) {
        const GLenum mn = tex->min_filter;
        p->wrap_s = wrap_mode(tex->wrap_s);
        p->wrap_t = wrap_mode(tex->wrap_t);
        p->nearest = tex->mag_filter == GL_NEAREST &&
                     (mn == GL_NEAREST || mn == SGL_NEAREST_MIPMAP_NEAREST || mn == SGL_NEAREST_MIPMAP_LINEAR);
        p->tex_alpha = tex->has_alpha;
        /* one colour everywhere: so is every sample, but for a bilinear one reaching GL_CLAMP's border */
        p->tex_const = tex->constant &&
                       (p->nearest || (p->wrap_s != SGL_WRAP_BORDER && p->wrap_t != SGL_WRAP_BORDER));
        p->tex_texel = tex->constant_texel;
    }
    p->fog = SGL_FOG_NONE;
    if (st->fog) {
        int k;
        p->fog = st->fog_mode == GL_LINEAR ? SGL_FOG_LINEAR : st->fog_mode == SGL_EXP ? SGL_FOG_EXP : SGL_FOG_EXP2;
        p->fog_start = st->fog_start;
        p->fog_end = st->fog_end;
        p->fog_scale = st->fog_end != st->fog_start ? 1.0f / (st->fog_end - st->fog_start) : 1.0e30f;
        p->fog_density = st->fog_density;
        for (k = 0; k < 3; k++)
            p->fog_rgb[k] = (int) (st->fog_color[k] * 255.0f + 0.5f);
    }
}

/* The level a texture is sampled at for the scale lambda (log2 of texels per pixel; at most 0 for magnification),
   and the filter, into the pipe */
static void pipe_level(sgl_pipe *p, const sgl_texture *tex, float lambda)
{
    int lv = 0;
    GLenum f = tex->mag_filter;
    if (lambda > 0.0f) {
        f = tex->min_filter;
        if (f != GL_NEAREST && f != GL_LINEAR) {
            /* the nearest level, as GL_*_MIPMAP_NEAREST picks it */
            int last = 0;
            while (last + 1 < SGL_MAX_TEXTURE_LEVELS && tex->level[last + 1].texels)
                last++;
            /* (compared before converting: lambda may be huge, even infinite, at a grazing angle) */
            lv = lambda <= 0.5f ? 0 : lambda >= (float) last + 0.5f ? last : (int) ceilf(lambda + 0.5f) - 1;
            f = f == SGL_NEAREST_MIPMAP_NEAREST || f == SGL_NEAREST_MIPMAP_LINEAR ? GL_NEAREST : GL_LINEAR;
        }
    }
    p->texels = tex->level[lv].texels;
    p->texels565 = tex->level[lv].rgb565;
    p->tw = tex->level[lv].w;
    p->th = tex->level[lv].h;
    p->linear = f == GL_LINEAR;
}

/* log2 of the texel-to-pixel scale at a point where u/w, v/w and 1/w (level-0 texels) are su, sv, iw, from their
   gradients: OpenGL's rho, the larger of the two screen directions' scales */
static float lambda_at(float su, float sv, float iw, const plane *ps, const plane *pt, const plane *pw)
{
    float w = 1.0f / iw, u = su * w, v = sv * w;
    float dudx = (ps->dx - u * pw->dx) * w, dudy = (ps->dy - u * pw->dy) * w;
    float dvdx = (pt->dx - v * pw->dx) * w, dvdy = (pt->dy - v * pw->dy) * w;
    float rx = dudx * dudx + dvdx * dvdx, ry = dudy * dudy + dvdy * dvdy;
    float rho2 = rx > ry ? rx : ry;
    return rho2 > 0.0f ? 0.5f * log2f(rho2) : -100.0f;
}

/* Whether every fragment of the triangle has alpha 255, so that blending by its alpha leaves it as it is */
static int opaque(const sgl_pipe *p, const sgl_texture *tex, const sgl_vertex *a, const sgl_vertex *b,
                  const sgl_vertex *c)
{
    int va = a->a >= 255.0f && b->a >= 255.0f && c->a >= 255.0f;
    switch (p->env) {
    case SGL_ENV_NONE: return va;
    case SGL_ENV_MODULATE: return va && !tex->has_alpha;
    case SGL_ENV_DECAL: return va;
    default: return p->tex_rgba ? !tex->has_alpha : va; /* SGL_ENV_REPLACE */
    }
}

/* ---- triangles ------------------------------------------------------------------------------------------------- */

static int r_prepare(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *v0, const sgl_vertex *v1,
                     const sgl_vertex *v2)
{
    raster *r = (raster *) be;
    tri *t = &r->t;
    const sgl_vertex *v[3];
    int32_t X[3], Y[3], xmin, xmax;
    int o[3] = {0, 1, 2}, i, k, y, ys, ye, ym;
    v[0] = v0;
    v[1] = v1;
    v[2] = v2;
    for (i = 0; i < 3; i++) {
        X[i] = snap(v[i]->x);
        Y[i] = snap(v[i]->y);
    }
    /* the columns whose centres are in [left, right): none, and no row has a pixel either (every row's pixels lie
       between the edges, which lie between the leftmost and the rightmost vertex) */
    xmin = X[0] < X[1] ? X[0] : X[1];
    xmin = X[2] < xmin ? X[2] : xmin;
    xmax = X[0] > X[1] ? X[0] : X[1];
    xmax = X[2] > xmax ? X[2] : xmax;
    {
        const int64_t cx0 = first_centre(xmin), cx1 = first_centre(xmax);
        if (cx0 >= cx1 || cx1 <= st->clip_x0 || cx0 >= st->clip_x1)
            return 0;
    }
    /* top to bottom */
    if (Y[o[1]] < Y[o[0]]) { k = o[0]; o[0] = o[1]; o[1] = k; }
    if (Y[o[2]] < Y[o[1]]) { k = o[1]; o[1] = o[2]; o[2] = k; }
    if (Y[o[1]] < Y[o[0]]) { k = o[0]; o[0] = o[1]; o[1] = k; }
    for (i = 0; i < 3; i++) {
        t->order[i] = o[i];
        t->X[i] = X[o[i]];
        t->Y[i] = Y[o[i]];
    }
    t->area2 = ((int64_t) t->X[1] - t->X[0]) * ((int64_t) t->Y[2] - t->Y[0]) -
               ((int64_t) t->X[2] - t->X[0]) * ((int64_t) t->Y[1] - t->Y[0]);
    if (!t->area2)
        return 0;
    /* the rows whose centres are in [top, bottom) */
    ys = (int) first_centre(t->Y[0]);
    ym = (int) first_centre(t->Y[1]);
    ye = (int) first_centre(t->Y[2]);
    if (ys < st->clip_y0)
        ys = st->clip_y0;
    if (ye > st->clip_y1)
        ye = st->clip_y1;
    if (ys >= ye)
        return 0;
    t->long_left = t->area2 > 0;
    t->ymid = ym;
    t->yend = ye;
    edge_init(&t->el, t->X[0], t->Y[0], t->X[2], t->Y[2], ys);
    t->lower = ys >= ym;
    if (t->lower)
        edge_init(&t->es, t->X[1], t->Y[1], t->X[2], t->Y[2], ys);
    else
        edge_init(&t->es, t->X[0], t->Y[0], t->X[1], t->Y[1], ys);
    /* the first row with a pixel inside the viewport */
    for (y = ys; y < ye; y++) {
        int x0, x1;
        if (!t->lower && y >= ym) {
            edge_init(&t->es, t->X[1], t->Y[1], t->X[2], t->Y[2], y);
            t->lower = 1;
        }
        x0 = t->long_left ? t->el.q : t->es.q;
        x1 = t->long_left ? t->es.q : t->el.q;
        if (x0 < st->clip_x0)
            x0 = st->clip_x0;
        if (x1 > st->clip_x1)
            x1 = st->clip_x1;
        if (x0 < x1) {
            t->y = y;
            return 1;
        }
        edge_step(&t->el);
        edge_step(&t->es);
    }
    return 0;
}

static void set_plane(plane *pl, float a0, float a1, float a2, float ex1, float ey1, float ex2, float ey2, float inv)
{
    float d1 = a1 - a0, d2 = a2 - a0;
    pl->a = a0;
    pl->dx = (d1 * ey2 - d2 * ey1) * inv;
    pl->dy = (d2 * ex1 - d1 * ex2) * inv;
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* The largest minus the smallest of three values */
static float spread(float x, float y, float z)
{
    float lo = x < y ? x : y, hi = x > y ? x : y;
    lo = z < lo ? z : lo;
    hi = z > hi ? z : hi;
    return hi - lo;
}

/* Whether the colours need perspective-correct interpolation: whether linear interpolation would be off by half a
   unit (of 0..255) or more somewhere. Along an edge whose ends' 1/w have the ratio q, the two differ by at most
   d (q - 1) / (q + 1) / 2 for a colour difference d; flat colours, and anything drawn without perspective, are
   interpolated linearly. */
static int needs_persp(const sgl_vertex *a, const sgl_vertex *b, const sgl_vertex *c)
{
    float d = spread(a->r, b->r, c->r), lo, hi, e;
    e = spread(a->g, b->g, c->g);
    d = e > d ? e : d;
    e = spread(a->b, b->b, c->b);
    d = e > d ? e : d;
    e = spread(a->a, b->a, c->a);
    d = e > d ? e : d;
    if (d <= 0.0f)
        return 0;
    lo = a->iw < b->iw ? a->iw : b->iw;
    lo = c->iw < lo ? c->iw : lo;
    hi = a->iw > b->iw ? a->iw : b->iw;
    hi = c->iw > hi ? c->iw : hi;
    return d * (hi - lo) >= hi + lo;
}

/* The texture's level and filter for the scale lambda into the pipe, and the planes of its texel coordinates times
   1/w from those of level 0 (s0, t0) */
static void level_planes(sgl_pipe *p, const sgl_texture *tex, float lambda, const plane *s0, const plane *t0,
                         plane *s, plane *t)
{
    float fs, ft;
    pipe_level(p, tex, lambda);
    fs = (float) p->tw / (float) tex->level[0].w;
    ft = (float) p->th / (float) tex->level[0].h;
    s->a = s0->a * fs;
    s->dx = s0->dx * fs;
    s->dy = s0->dy * fs;
    t->a = t0->a * ft;
    t->dx = t0->dx * ft;
    t->dy = t0->dy * ft;
}

static void r_draw(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *v0, const sgl_vertex *v1,
                   const sgl_vertex *v2)
{
    raster *r = (raster *) be;
    tri *t = &r->t;
    sgl_pipe *p = &r->pipe;
    sgl_span *sp = &r->sp;
    const sgl_vertex *in[3], *a, *b, *c;
    const sgl_texture *tex = st->texture;
    float x0f, y0f, ex1, ey1, ex2, ey2, det, inv;
    plane pz = {0.0f, 0.0f, 0.0f}, pc[4], pw = {0.0f, 0.0f, 0.0f}, ps = {0.0f, 0.0f, 0.0f};
    plane pt = {0.0f, 0.0f, 0.0f}, ps0 = {0.0f, 0.0f, 0.0f}, pt0 = {0.0f, 0.0f, 0.0f}, pf = {0.0f, 0.0f, 0.0f};
    sgl_stats_row *row = NULL;
    unsigned covered = 0, rows = 0, cut = 0, passed = 0;
    edge el, es;
    const int long_left = t->long_left, clip_x0 = st->clip_x0, clip_x1 = st->clip_x1;
    int y, k, textured, lod_row = 0, needs, fixed_level = 0, colour_rows, same_colour, lower;

    in[0] = v0;
    in[1] = v1;
    in[2] = v2;
    a = in[t->order[0]];
    b = in[t->order[1]];
    c = in[t->order[2]];
    pipe_state(r, st);
    textured = p->env != SGL_ENV_NONE;
    /* (the same colour at the three vertices: needs_persp() finds no spread and says no) */
    same_colour = a->r == b->r && b->r == c->r && a->g == b->g && b->g == c->g && a->b == b->b && b->b == c->b &&
                  a->a == b->a && b->a == c->a;
    p->persp = same_colour ? 0 : needs_persp(a, b, c);

    /* the planes' frame, from the snapped positions */
    x0f = (float) t->X[0] / SUB_ONE;
    y0f = (float) t->Y[0] / SUB_ONE;
    ex1 = (float) (t->X[1] - t->X[0]) / SUB_ONE;
    ey1 = (float) (t->Y[1] - t->Y[0]) / SUB_ONE;
    ex2 = (float) (t->X[2] - t->X[0]) / SUB_ONE;
    ey2 = (float) (t->Y[2] - t->Y[0]) / SUB_ONE;
    det = ex1 * ey2 - ex2 * ey1;
    inv = 1.0f / det;

    /* flat: the same colour at the three vertices (needs_persp() leaves persp off then) and a finite inverse, so that
       each colour plane's gradients come to zero and every row works out its a as the colour, with no step; the
       colour as the span function takes it */
    p->flat = same_colour && inv - inv == 0.0f;
    if (p->flat) {
        const float col[4] = {a->r, a->g, a->b, a->a};
        for (k = 0; k < 4; k++) {
            const int32_t cf = (int32_t) clampf(col[k] * 65536.0f + 32768.0f, -1.0e9f, 1.0e9f);
            p->rgba[k] = (cf >> 16) < 0 ? 0 : (cf >> 16) > 255 ? 255 : cf >> 16;
            sp->c[k] = cf;
            sp->dc[k] = 0;
        }
    }
    p->opaque = opaque(p, tex, a, b, c);
    sgl_span_choose(p);
    needs = p->needs;

    /* only the planes the span function reads, and those choosing the texture's level needs */
    if (needs & SGL_NEEDS_Z) {
        set_plane(&pz, a->z * 65535.0f, b->z * 65535.0f, c->z * 65535.0f, ex1, ey1, ex2, ey2, inv);
        if (st->offset) {
            /* glPolygonOffset: factor times the depth's largest slope, plus units of the 16-bit buffer's resolution */
            float m = fabsf(pz.dx) > fabsf(pz.dy) ? fabsf(pz.dx) : fabsf(pz.dy);
            pz.a += st->offset_factor * m + st->offset_units;
        }
        sp->dz = (int32_t) clampf(pz.dx * 256.0f, -1.0e9f, 1.0e9f);
    }
    colour_rows = (needs & SGL_NEEDS_CW) || ((needs & SGL_NEEDS_C) && !p->flat);
    if (colour_rows) {
        if (p->persp) {
            set_plane(&pc[0], a->r * a->iw, b->r * b->iw, c->r * c->iw, ex1, ey1, ex2, ey2, inv);
            set_plane(&pc[1], a->g * a->iw, b->g * b->iw, c->g * c->iw, ex1, ey1, ex2, ey2, inv);
            set_plane(&pc[2], a->b * a->iw, b->b * b->iw, c->b * c->iw, ex1, ey1, ex2, ey2, inv);
            set_plane(&pc[3], a->a * a->iw, b->a * b->iw, c->a * c->iw, ex1, ey1, ex2, ey2, inv);
            for (k = 0; k < 4; k++)
                sp->dcw[k] = pc[k].dx;
        } else {
            set_plane(&pc[0], a->r, b->r, c->r, ex1, ey1, ex2, ey2, inv);
            set_plane(&pc[1], a->g, b->g, c->g, ex1, ey1, ex2, ey2, inv);
            set_plane(&pc[2], a->b, b->b, c->b, ex1, ey1, ex2, ey2, inv);
            set_plane(&pc[3], a->a, b->a, c->a, ex1, ey1, ex2, ey2, inv);
            /* (clamped before converting: a sliver's gradient can be huge; it is never stepped then, as the sliver's
               spans are a pixel long) */
            for (k = 0; k < 4; k++)
                sp->dc[k] = (int32_t) clampf(pc[k].dx * 65536.0f, -1.0e9f, 1.0e9f);
        }
    }
    if (textured) {
        /* the level: fixed where the filters take no mipmaps and minifying samples as magnifying does (the scale
           then changes nothing, nor do the coordinates' planes, level 0's scaled by 1); else chosen at the
           centroid, and again per row */
        const GLenum mn = tex->min_filter;
        fixed_level = (mn == GL_NEAREST || mn == GL_LINEAR) && mn == tex->mag_filter;
        if (fixed_level)
            pipe_level(p, tex, 0.0f);
    }
    if ((needs & SGL_NEEDS_W) || (textured && !fixed_level))
        set_plane(&pw, a->iw, b->iw, c->iw, ex1, ey1, ex2, ey2, inv);
    if (textured && ((needs & SGL_NEEDS_ST) || !fixed_level)) {
        /* level 0's texel coordinates times 1/w */
        set_plane(&ps0, a->s * tex->level[0].w, b->s * tex->level[0].w, c->s * tex->level[0].w, ex1, ey1, ex2, ey2,
                  inv);
        set_plane(&pt0, a->t * tex->level[0].h, b->t * tex->level[0].h, c->t * tex->level[0].h, ex1, ey1, ex2, ey2,
                  inv);
        if (fixed_level) {
            ps = ps0;
            pt = pt0;
        } else {
            float px = (ex1 + ex2) / 3.0f, py = (ey1 + ey2) / 3.0f;
            lod_row = r->lod_row && tex->level[1].texels;
            level_planes(p, tex,
                         lambda_at(ps0.a + ps0.dx * px + ps0.dy * py, pt0.a + pt0.dx * px + pt0.dy * py,
                                   pw.a + pw.dx * px + pw.dy * py, &ps0, &pt0, &pw),
                         &ps0, &pt0, &ps, &pt);
        }
    }
    if (needs & SGL_NEEDS_W)
        sp->diw = pw.dx;
    if (needs & SGL_NEEDS_ST) {
        sp->ds = ps.dx;
        sp->dt = pt.dx;
    }
    if (needs & SGL_NEEDS_F) {
        set_plane(&pf, a->f, b->f, c->f, ex1, ey1, ex2, ey2, inv);
        sp->df = pf.dx;
    }
    if (st->ctx->stats)
        row = sgl_stats_row_for(st->ctx, st, SGL_PRIM_TRI, 0);

    /* the walk down the rows, on copies of the edges (in registers: the span written every row cannot alias them) */
    el = t->el;
    es = t->es;
    lower = t->lower;
    for (y = t->y; y < t->yend; y++) {
        int xa, xb, x0, x1;
        if (!lower && y >= t->ymid) {
            edge_init(&es, t->X[1], t->Y[1], t->X[2], t->Y[2], y);
            lower = 1;
        }
        xa = long_left ? el.q : es.q;
        xb = long_left ? es.q : el.q;
        x0 = xa < clip_x0 ? clip_x0 : xa;
        x1 = xb > clip_x1 ? clip_x1 : xb;
        rows++;
        if (x0 < x1) {
            covered += (unsigned) (x1 - x0);
            cut += (unsigned) ((xb - xa) - (x1 - x0));
            if (r->draw) {
                /* each value at the span's first pixel centre, from its plane */
                const float px = (float) x0 + 0.5f - x0f, py = (float) y + 0.5f - y0f;
                const size_t at = (size_t) y * (size_t) r->w + (size_t) x0;
                sp->color = r->color + at;
                sp->depth = r->depth + at;
                sp->x = x0;
                sp->y = y;
                sp->n = x1 - x0;
                if (needs & SGL_NEEDS_Z)
                    sp->z = (int32_t) clampf((pz.a + pz.dx * px + pz.dy * py) * 256.0f + 128.0f, -1.0e9f, 1.0e9f);
                if (colour_rows) {
                    if (p->persp) {
                        for (k = 0; k < 4; k++)
                            sp->cw[k] = pc[k].a + pc[k].dx * px + pc[k].dy * py;
                    } else {
                        for (k = 0; k < 4; k++)
                            sp->c[k] = (int32_t) clampf((pc[k].a + pc[k].dx * px + pc[k].dy * py) * 65536.0f +
                                                            32768.0f, -1.0e9f, 1.0e9f);
                    }
                }
                if (needs & SGL_NEEDS_W)
                    sp->iw = pw.a + pw.dx * px + pw.dy * py;
                if (lod_row && (needs & SGL_NEEDS_ST)) {
                    /* the level chosen again at the middle of the span */
                    float mx = (float) (x0 + x1) * 0.5f - x0f;
                    level_planes(p, tex,
                                 lambda_at(ps0.a + ps0.dx * mx + ps0.dy * py, pt0.a + pt0.dx * mx + pt0.dy * py,
                                           pw.a + pw.dx * mx + pw.dy * py, &ps0, &pt0, &pw),
                                 &ps0, &pt0, &ps, &pt);
                    sp->ds = ps.dx;
                    sp->dt = pt.dx;
                }
                if (needs & SGL_NEEDS_ST) {
                    sp->s = ps.a + ps.dx * px + ps.dy * py;
                    sp->t = pt.a + pt.dx * px + pt.dy * py;
                }
                if (needs & SGL_NEEDS_F)
                    sp->f = pf.a + pf.dx * px + pf.dy * py;
                passed += (unsigned) p->fn(p, sp);
            }
        } else if (xb > xa) {
            cut += (unsigned) (xb - xa);
        }
        edge_step(&el);
        edge_step(&es);
    }

    if (row) {
        float area = (float) (t->area2 < 0 ? -t->area2 : t->area2) / (2.0f * SUB_ONE * SUB_ONE);
        int bucket = sgl_stats_bucket(area);
        row->px += covered;
        row->rows += rows;
        row->px_cut += cut;
        row->hist_tris[bucket]++;
        row->hist_px[bucket] += covered;
        if (r->draw && p->depth_test) {
            row->z_tested += covered;
            row->z_passed += passed;
        }
    }
}

/* ---- lines and points ------------------------------------------------------------------------------------------ */

/* The pipe for a line or a point: the texture's level 0 with its magnification filter, the fragments' alpha as given */
static void pipe_single(raster *r, const sgl_draw_state *st, int opaque_alpha)
{
    sgl_pipe *p = &r->pipe;
    pipe_state(r, st);
    if (p->env != SGL_ENV_NONE)
        pipe_level(p, st->texture, 0.0f);
    p->opaque = opaque_alpha && (p->env == SGL_ENV_NONE || p->env == SGL_ENV_DECAL ||
                                 (p->env == SGL_ENV_MODULATE && !st->texture->has_alpha) ||
                                 (p->env == SGL_ENV_REPLACE && !p->tex_rgba));
    p->persp = 0;
    p->flat = 0;
    sgl_span_choose(p);
}

/* A pixel of a line or point at t between a and b (perspective-correct where it matters) */
static int line_pixel(raster *r, const sgl_draw_state *st, int x, int y, const sgl_vertex *a, const sgl_vertex *b,
                      float t)
{
    const sgl_pipe *p = &r->pipe;
    size_t at = (size_t) y * (size_t) r->w + (size_t) x;
    float z = a->z + (b->z - a->z) * t, iw = a->iw + (b->iw - a->iw) * t, w = 1.0f / iw;
    float wa = (1.0f - t) * a->iw * w, wb = t * b->iw * w; /* a's and b's shares of the colour */
    int rgba[4], zi;
    int32_t u = 0, v = 0;
    float fc = 0.0f;
    (void) st;
    rgba[0] = (int) clampf(a->r * wa + b->r * wb + 0.5f, 0.0f, 255.0f);
    rgba[1] = (int) clampf(a->g * wa + b->g * wb + 0.5f, 0.0f, 255.0f);
    rgba[2] = (int) clampf(a->b * wa + b->b * wb + 0.5f, 0.0f, 255.0f);
    rgba[3] = (int) clampf(a->a * wa + b->a * wb + 0.5f, 0.0f, 255.0f);
    zi = (int) (z * 65535.0f + 0.5f);
    if (p->env != SGL_ENV_NONE) {
        u = (int32_t) clampf((a->s + (b->s - a->s) * t) * w * (float) p->tw * 65536.0f, -1.0e9f, 1.0e9f);
        v = (int32_t) clampf((a->t + (b->t - a->t) * t) * w * (float) p->th * 65536.0f, -1.0e9f, 1.0e9f);
    }
    if (p->fog != SGL_FOG_NONE)
        fc = (a->f + (b->f - a->f) * t) * w;
    return sgl_pixel(p, r->color + at, r->depth + at, zi, rgba, u, v, fc);
}

static void r_line(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *a, const sgl_vertex *b, int outline)
{
    raster *r = (raster *) be;
    float dx = b->x - a->x, dy = b->y - a->y;
    int xmajor = fabsf(dx) >= fabsf(dy), i, i0, i1, frags = 0, passed = 0;
    sgl_stats_row *row = st->ctx->stats ? sgl_stats_row_for(st->ctx, st, SGL_PRIM_LINE, outline) : NULL;
    if (r->draw)
        pipe_single(r, st, a->a >= 255.0f && b->a >= 255.0f);
    if (xmajor ? dx != 0.0f : dy != 0.0f) {
        /* one pixel per column (row) whose centre the line passes, from its start to before its end */
        float s0 = xmajor ? a->x : a->y, s1 = xmajor ? b->x : b->y;
        if (s1 > s0) {
            /* centres c with s0 <= c < s1 */
            i0 = ceil_int(s0 - 0.5f);
            i1 = ceil_int(s1 - 0.5f);
        } else {
            /* centres c with s1 < c <= s0 */
            i0 = floor_int(s1 - 0.5f) + 1;
            i1 = floor_int(s0 - 0.5f) + 1;
        }
        for (i = i0; i < i1; i++) {
            float t = ((float) i + 0.5f - s0) / (s1 - s0);
            float o = xmajor ? a->y + dy * t : a->x + dx * t;
            int x = xmajor ? i : floor_int(o), y = xmajor ? floor_int(o) : i;
            /* OpenGL clips lines to the view volume, not their pixels to the viewport: a line along the viewport's
               edge can light the row or column beside it, so only the framebuffer bounds them */
            if (x < 0 || x >= r->w || y < 0 || y >= r->h)
                continue;
            t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
            frags++;
            if (r->draw)
                passed += line_pixel(r, st, x, y, a, b, t);
        }
    }
    if (row) {
        row->lines++;
        row->line_px += frags;
        if (r->draw && r->pipe.depth_test) {
            row->z_tested += (unsigned) frags;
            row->z_passed += (unsigned) passed;
        }
    }
}

/* The pixels of an aliased point's square along one axis, from its centre coordinate and its size in pixels */
static void point_span(float x, int size, int *first, int *end)
{
    if (size & 1)
        *first = floor_int(x) - (size - 1) / 2;
    else
        *first = floor_int(x + 0.5f) - size / 2;
    *end = *first + size;
}

static void r_point(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *v)
{
    raster *r = (raster *) be;
    int size = floor_int(st->point_size + 0.5f), x0, x1, y0, y1, x, y, frags = 0, passed = 0;
    sgl_stats_row *row = st->ctx->stats ? sgl_stats_row_for(st->ctx, st, SGL_PRIM_POINT, 0) : NULL;
    if (size < 1)
        size = 1;
    point_span(v->x, size, &x0, &x1);
    point_span(v->y, size, &y0, &y1);
    /* as for lines: a point's square may reach past the viewport, not past the framebuffer */
    if (x0 < 0)
        x0 = 0;
    if (x1 > r->w)
        x1 = r->w;
    if (y0 < 0)
        y0 = 0;
    if (y1 > r->h)
        y1 = r->h;
    if (r->draw && x0 < x1 && y0 < y1)
        pipe_single(r, st, v->a >= 255.0f);
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            frags++;
            if (r->draw)
                passed += line_pixel(r, st, x, y, v, v, 0.0f);
        }
    }
    if (row) {
        row->points++;
        row->point_px += (unsigned) frags;
        if (r->draw && r->pipe.depth_test) {
            row->z_tested += (unsigned) frags;
            row->z_passed += (unsigned) passed;
        }
    }
}

/* ---- the rest -------------------------------------------------------------------------------------------------- */

static void fill16(uint16_t *p, size_t n, uint16_t v)
{
    size_t i;
    for (i = 0; i < n; i++)
        p[i] = v;
}

static void r_clear(sgl_backend *be, const sgl_draw_state *st, GLbitfield buffers, const float color[4], float depth)
{
    raster *r = (raster *) be;
    size_t n = (size_t) r->w * (size_t) r->h;
    (void) st;
    if (!r->draw)
        return;
    if (buffers & GL_COLOR_BUFFER_BIT) {
        int c8[3], k;
        for (k = 0; k < 3; k++)
            c8[k] = (int) (color[k] * 255.0f + 0.5f);
        fill16(r->color, n, SGL_RGB565(c8[0], c8[1], c8[2]));
    }
    if (buffers & GL_DEPTH_BUFFER_BIT)
        fill16(r->depth, n, (uint16_t) (int) (depth * 65535.0f + 0.5f));
}

static void r_end_frame(sgl_backend *be)
{
    (void) be;
}

static const unsigned short *r_picture(sgl_backend *be, int *pitch)
{
    raster *r = (raster *) be;
    *pitch = r->w * 2;
    return r->color;
}

static void r_destroy(sgl_backend *be)
{
    raster *r = (raster *) be;
    free(r->color);
    free(r->depth);
    free(r);
}

sgl_backend *sgl_raster_create(int width, int height, int draw)
{
    raster *r = (raster *) calloc(1, sizeof(*r));
    const char *lod = getenv("SOFTGL_LOD");
    if (!r)
        return NULL;
    r->w = width;
    r->h = height;
    r->draw = draw;
    r->lod_row = !(lod && strcmp(lod, "triangle") == 0);
    if (draw) {
        size_t n = (size_t) width * (size_t) height;
        r->color = (uint16_t *) calloc(n, sizeof(uint16_t));
        r->depth = (uint16_t *) malloc(n * sizeof(uint16_t));
        if (!r->color || !r->depth) {
            free(r->color);
            free(r->depth);
            free(r);
            return NULL;
        }
        fill16(r->depth, n, 0xFFFF);
    }
    r->base.prepare = r_prepare;
    r->base.draw = r_draw;
    r->base.line = r_line;
    r->base.point = r_point;
    r->base.clear = r_clear;
    r->base.end_frame = r_end_frame;
    r->base.picture = r_picture;
    r->base.destroy = r_destroy;
    return &r->base;
}
