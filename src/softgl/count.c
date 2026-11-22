/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The back end of the first stage: it draws nothing and counts what a rasteriser would have to do. For each filled
 * triangle it walks the rows a scanline rasteriser would walk and counts, row by row, the pixel centres the triangle
 * covers under the conventions of sgl_backend.h (centres at half pixels, the top-left rule), inside the viewport;
 * a triangle that covers none is reported as empty. Lines are measured by their length in pixels, points by the
 * pixels of their square. Everything is added to the statistics row of the primitive's state key (stats.c); with
 * statistics off, every function returns at once.
 */
#include <math.h>
#include <stdlib.h>

#include "sgl_internal.h"

static int imax(int a, int b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }

/* x of the edge from p to q (p above q) on the row whose centre is at yc */
static float edge_x(const sgl_vertex *p, const sgl_vertex *q, float dxdy, float yc)
{
    (void) q;
    return p->x + (yc - p->y) * dxdy;
}

static int count_triangle(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *v0, const sgl_vertex *v1,
                          const sgl_vertex *v2)
{
    const sgl_vertex *a = v0, *b = v1, *c = v2, *t;
    float area, long_dxdy, top_dxdy, bottom_dxdy;
    int j, j0, j1, px = 0, cut = 0, rows, bucket;
    sgl_stats_row *row;
    (void) be;
    if (!st->ctx->stats)
        return 1;

    /* sorted from the top row down; each edge is then always followed from its upper end, the same way by every
       triangle that shares it, so that shared edges split their pixels exactly */
    if (b->y < a->y) { t = a; a = b; b = t; }
    if (c->y < b->y) { t = b; b = c; c = t; }
    if (b->y < a->y) { t = a; a = b; b = t; }

    area = 0.5f * fabsf((b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y));
    /* the rows whose centres lie in [a.y, c.y): j + 0.5 >= a.y and j + 0.5 < c.y */
    j0 = (int) ceilf(a->y - 0.5f);
    j1 = (int) ceilf(c->y - 0.5f);
    if (j1 <= j0 || !(area > 0.0f))
        return 0;
    long_dxdy = (c->x - a->x) / (c->y - a->y);
    top_dxdy = b->y > a->y ? (b->x - a->x) / (b->y - a->y) : 0.0f;
    bottom_dxdy = c->y > b->y ? (c->x - b->x) / (c->y - b->y) : 0.0f;

    for (j = j0; j < j1; j++) {
        float yc = (float) j + 0.5f;
        float xl = edge_x(a, c, long_dxdy, yc);
        float xs = yc < b->y ? edge_x(a, b, top_dxdy, yc) : edge_x(b, c, bottom_dxdy, yc);
        float lo = xl < xs ? xl : xs, hi = xl < xs ? xs : xl;
        /* the pixels whose centres i + 0.5 lie in [lo, hi) */
        int i0 = (int) ceilf(lo - 0.5f), i1 = (int) ceilf(hi - 0.5f), n = i1 - i0, in;
        if (n <= 0)
            continue;
        if (j < st->clip_y0 || j >= st->clip_y1) {
            cut += n;
            continue;
        }
        in = imin(i1, st->clip_x1) - imax(i0, st->clip_x0);
        if (in < 0)
            in = 0;
        px += in;
        cut += n - in;
    }
    if (!px)
        return 0;

    rows = imin(j1, st->clip_y1) - imax(j0, st->clip_y0);
    row = sgl_stats_row_for(st->ctx, st, SGL_PRIM_TRI, 0);
    if (row) {
        bucket = sgl_stats_bucket(area);
        row->px += (unsigned) px;
        row->rows += (unsigned) (rows > 0 ? rows : 0);
        row->px_cut += (unsigned) cut;
        row->hist_tris[bucket]++;
        row->hist_px[bucket] += (unsigned) px;
    }
    return 1;
}

static void count_line(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *v0, const sgl_vertex *v1,
                       int outline)
{
    sgl_stats_row *row;
    float dx, dy;
    (void) be;
    if (!st->ctx->stats)
        return;
    row = sgl_stats_row_for(st->ctx, st, SGL_PRIM_LINE, outline);
    if (!row)
        return;
    /* an aliased line one pixel wide makes one fragment per pixel along its major axis */
    dx = fabsf(v1->x - v0->x);
    dy = fabsf(v1->y - v0->y);
    row->lines++;
    row->line_px += dx > dy ? dx : dy;
}

/* The pixels of an aliased point's square along one axis, from its centre coordinate and its size in pixels */
static void point_span(float x, int size, int *first, int *end)
{
    if (size & 1)
        *first = (int) floorf(x) - (size - 1) / 2;
    else
        *first = (int) floorf(x + 0.5f) - size / 2;
    *end = *first + size;
}

static void count_point(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *v)
{
    sgl_stats_row *row;
    int size, x0, x1, y0, y1, w, h;
    (void) be;
    if (!st->ctx->stats)
        return;
    row = sgl_stats_row_for(st->ctx, st, SGL_PRIM_POINT, 0);
    if (!row)
        return;
    size = (int) floorf(st->point_size + 0.5f);
    if (size < 1)
        size = 1;
    point_span(v->x, size, &x0, &x1);
    point_span(v->y, size, &y0, &y1);
    w = imin(x1, st->clip_x1) - imax(x0, st->clip_x0);
    h = imin(y1, st->clip_y1) - imax(y0, st->clip_y0);
    row->points++;
    if (w > 0 && h > 0)
        row->point_px += (unsigned) (w * h);
}

/* Clears are counted by glClear itself */
static void count_clear(sgl_backend *be, const sgl_draw_state *st, GLbitfield buffers, const float color[4],
                        float depth)
{
    (void) be;
    (void) st;
    (void) buffers;
    (void) color;
    (void) depth;
}

static void count_end_frame(sgl_backend *be)
{
    (void) be;
}

static const unsigned short *count_picture(sgl_backend *be, int *pitch)
{
    (void) be;
    *pitch = 0;
    return NULL;
}

static void count_destroy(sgl_backend *be)
{
    free(be);
}

sgl_backend *sgl_count_backend_create(void)
{
    sgl_backend *be = (sgl_backend *) calloc(1, sizeof(*be));
    if (!be)
        return NULL;
    be->triangle = count_triangle;
    be->line = count_line;
    be->point = count_point;
    be->clear = count_clear;
    be->end_frame = count_end_frame;
    be->picture = count_picture;
    be->destroy = count_destroy;
    return be;
}
