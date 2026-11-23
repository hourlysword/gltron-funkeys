/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * From vertices in clip space to primitives in window space: primitive assembly for every mode, trivial rejection,
 * culling, glPolygonMode, clipping against the view volume, lighting, flat shading, the perspective divide and the
 * viewport transform, and the hand-off to the back end (sgl_backend.h for the conventions).
 *
 * Polygons (triangles, quads, polygons) are handled whole, as OpenGL defines them: a quad faces the way its whole
 * outline turns, and drawn as lines it shows its four edges, not the diagonal it is split along. A triangle's facing
 * comes from the determinant of its clip-space x, y, w, which has the sign of its window-space area even where it
 * reaches behind the eye, so it can be culled before it is clipped; a larger polygon is clipped first when it needs
 * to be and then measured in window space. Polygons that cross the view volume's boundary are clipped against it
 * exactly (Sutherland-Hodgman in clip space, each new vertex interpolated from the inside vertex, so that two
 * polygons sharing an edge get the same points) and handed over as fans of triangles. Lines are clipped
 * parametrically; points are kept when their centre is inside.
 *
 * The work is done as late as it can be: a triangle that is outside, faces away or covers no pixel centre costs its
 * vertices' transform and its position only. A vertex is lit for the side it is seen from, when a primitive that
 * shows that side is drawn, and keeps the result (and its window position) for the next primitive that uses it;
 * under GL_FLAT only the provoking vertex is lit. Vertices are lit before clipping, as OpenGL does, and the vertices
 * clipping makes get their colours by interpolation.
 *
 * Statistics: each assembled triangle ends up wholly outside, culled, or drawn as a filled triangle that covers
 * pixels or not (as reported by the back end) or as outline; triangles that crossed the boundary are counted as
 * clipped as well. Polygon dispositions go to the row of the draw call's kind, which is that of the front face's
 * polygon mode; the game never gives the two faces different modes.
 */
#include <math.h>
#include <string.h>

#include "sgl_internal.h"

typedef struct pipe {
    struct softgl_context *c;
    const sgl_draw_state *st;
    sgl_backend *be;
    const sgl_lighting *light; /* NULL: lighting off */
    const float *mv;           /* the modelview matrix, for the fog coordinate */
    int kind;     /* the draw call's: SGL_PRIM_TRI, _LINE or _POINT */
    int outline;  /* polygons drawn as lines (glPolygonMode) */
    int smooth, fog, two_side;
    float sx, ox; /* window x = ox + sx * x / w */
    float sy, oy; /* window y (downwards) = oy + sy * y / w */
} pipe;

#define COUNT(p, kind_, outline_, field, n)                                                                       \
    do {                                                                                                          \
        if ((p)->c->stats) {                                                                                      \
            sgl_stats_row *row_ = sgl_stats_row_for((p)->c, (p)->st, (kind_), (outline_));                       \
            if (row_)                                                                                             \
                row_->field += (unsigned) (n);                                                                    \
        }                                                                                                         \
    } while (0)
#define COUNT_POLY(p, field, n) COUNT(p, (p)->kind, (p)->outline, field, n)
#define COUNT_FILL(p, field, n) COUNT(p, SGL_PRIM_TRI, 0, field, n)

/* ---- what a vertex is drawn with ------------------------------------------------------------------------------- */

static float channel(float v)
{
    return v <= 0.0f ? 0.0f : v >= 1.0f ? 255.0f : v * 255.0f;
}

/* The perspective divide and the viewport transform, once per vertex and draw call */
static const float *win_pos(const pipe *p, sgl_cvert *v)
{
    if (!(v->flags & SGL_CV_WIN)) {
        float iw = 1.0f / v->w;
        float z = v->z * iw * 0.5f + 0.5f;
        v->win[0] = p->ox + p->sx * (v->x * iw);
        v->win[1] = p->oy + p->sy * (v->y * iw);
        v->win[2] = z < 0.0f ? 0.0f : z > 1.0f ? 1.0f : z;
        v->win[3] = iw;
        v->flags |= SGL_CV_WIN;
    }
    return v->win;
}

/* The colour of a vertex seen from one side (0 front, 1 back): its own, or lit for that side */
static const float *colour_of(const pipe *p, sgl_cvert *v, int side)
{
    if ((v->flags & SGL_CV_FINAL) || !p->light)
        return v->col;
    if (!(v->flags & (SGL_CV_LIT << side)))
        sgl_light_vertex(p->light, v, side);
    return v->lit[side];
}

/* The fog coordinate: the eye-space distance, approximated by |z| as most implementations do */
static float fog_of(const pipe *p, sgl_cvert *v)
{
    if (!(v->flags & SGL_CV_FOG)) {
        const float *m = p->mv, *o = v->obj;
        float z = m[2] * o[0] + m[6] * o[1] + m[10] * o[2] + m[14] * o[3];
        float w = m[3] * o[0] + m[7] * o[1] + m[11] * o[2] + m[15] * o[3];
        if (w != 1.0f && w != 0.0f)
            z /= w;
        v->fogc = fabsf(z);
        v->flags |= SGL_CV_FOG;
    }
    return v->fogc;
}

/* A window vertex's position */
static void place(const pipe *p, sgl_cvert *v, sgl_vertex *o)
{
    const float *w = win_pos(p, v);
    o->x = w[0];
    o->y = w[1];
    o->z = w[2];
    o->iw = w[3];
}

/* The rest of a window vertex, its position placed: flat, the colour every vertex gets under GL_FLAT, or NULL */
static void fill(const pipe *p, sgl_cvert *v, int side, const float *flat, sgl_vertex *o)
{
    const float *col = flat ? flat : colour_of(p, v, side);
    o->s = v->s * o->iw;
    o->t = v->t * o->iw;
    o->r = channel(col[0]);
    o->g = channel(col[1]);
    o->b = channel(col[2]);
    o->a = channel(col[3]);
    o->f = p->fog ? fog_of(p, v) * o->iw : 0.0f;
}

/* Room for n window-space vertices; NULL when out of memory */
static sgl_vertex *window_buffer(pipe *p, int n)
{
    sgl_vertex *w = (sgl_vertex *) sgl_reserve(p->c->win, &p->c->win_cap, n, sizeof(sgl_vertex));
    if (!w) {
        sgl_error(p->c, SGL_OUT_OF_MEMORY, "drawing");
        return NULL;
    }
    return p->c->win = w;
}

/* Twice the signed area of a polygon in window space (y downwards): negative for one that turns counter-clockwise
   in OpenGL's window space, that is, front-facing */
static double area_down(const sgl_vertex *w, int n)
{
    double s = 0.0;
    int i;
    for (i = 0; i < n; i++) {
        const sgl_vertex *a = &w[i], *b = &w[i + 1 == n ? 0 : i + 1];
        s += (double) a->x * b->y - (double) b->x * a->y;
    }
    return s;
}

/* ---- clipping -------------------------------------------------------------------------------------------------- */

/* Distance to a plane of the view volume (SGL_CLIP_* bit number): negative outside */
static float plane_dist(const sgl_cvert *v, int plane)
{
    switch (plane) {
    case 0: return v->w + v->x;
    case 1: return v->w - v->x;
    case 2: return v->w + v->y;
    case 3: return v->w - v->y;
    case 4: return v->w + v->z;
    default: return v->w - v->z;
    }
}

/* A vertex between a (t = 0) and b (t = 1), both with their final colours */
static void lerp(const sgl_cvert *a, const sgl_cvert *b, float t, sgl_cvert *o)
{
    int i;
    o->x = a->x + (b->x - a->x) * t;
    o->y = a->y + (b->y - a->y) * t;
    o->z = a->z + (b->z - a->z) * t;
    o->w = a->w + (b->w - a->w) * t;
    for (i = 0; i < 4; i++)
        o->col[i] = a->col[i] + (b->col[i] - a->col[i]) * t;
    o->s = a->s + (b->s - a->s) * t;
    o->t = a->t + (b->t - a->t) * t;
    o->fogc = a->fogc + (b->fogc - a->fogc) * t;
    o->clip = 0;
    o->flags = SGL_CV_FINAL | SGL_CV_FOG;
}

/* A copy of v for the clipper, with the colour it is drawn with on 'side' and its fog coordinate fixed; side -1:
   its position alone matters (the colour is left as it is) */
static void resolve(const pipe *p, sgl_cvert *v, int side, const float *flat, sgl_cvert *o)
{
    *o = *v;
    if (side >= 0) {
        const float *col = flat ? flat : colour_of(p, v, side);
        memcpy(o->col, col, sizeof(o->col));
        o->fogc = p->fog ? fog_of(p, v) : 0.0f;
    }
    o->flags = SGL_CV_FINAL | SGL_CV_FOG;
}

/* Clips the polygon v[0..n-1], seen from 'side' (-1: for its position only), against the planes in 'planes'.
   Returns the number of vertices left, 0 when fewer than three are, with *out pointing at them (valid until the next
   call). */
static int clip_polygon(pipe *p, sgl_cvert *const *v, int n, unsigned planes, int side, const float *flat,
                        sgl_cvert **out)
{
    struct softgl_context *c = p->c;
    int cap = 2 * (n + 6), plane, i, m;
    sgl_cvert *a, *b, *t;
    for (i = 0; i < 2; i++) {
        sgl_cvert *buf = (sgl_cvert *) sgl_reserve(c->clip_buf[i], &c->clip_cap[i], cap, sizeof(sgl_cvert));
        if (!buf) {
            sgl_error(c, SGL_OUT_OF_MEMORY, "clipping");
            return 0;
        }
        c->clip_buf[i] = buf;
    }
    a = c->clip_buf[0];
    b = c->clip_buf[1];
    for (i = 0; i < n; i++)
        resolve(p, v[i], side, flat, &a[i]);
    for (plane = 0; plane < 6; plane++) {
        if (!(planes & (1u << plane)))
            continue;
        m = 0;
        for (i = 0; i < n; i++) {
            const sgl_cvert *P = &a[i], *Q = &a[i + 1 == n ? 0 : i + 1];
            float dp = plane_dist(P, plane), dq = plane_dist(Q, plane);
            if (dp >= 0.0f && m < cap)
                b[m++] = *P;
            if ((dp >= 0.0f) != (dq >= 0.0f) && m < cap) {
                /* the new vertex, interpolated from the edge's inside end */
                if (dp >= 0.0f)
                    lerp(P, Q, dp / (dp - dq), &b[m++]);
                else
                    lerp(Q, P, dq / (dq - dp), &b[m++]);
            }
        }
        t = a;
        a = b;
        b = t;
        n = m;
        if (n < 3)
            return 0;
    }
    *out = a;
    return n;
}

/* Clips the line a-b (resolved copies); 0 when nothing of it is inside */
static int clip_line(const sgl_cvert *a, const sgl_cvert *b, unsigned planes, sgl_cvert *oa, sgl_cvert *ob)
{
    float t0 = 0.0f, t1 = 1.0f;
    int plane;
    for (plane = 0; plane < 6; plane++) {
        float da, db;
        if (!(planes & (1u << plane)))
            continue;
        da = plane_dist(a, plane);
        db = plane_dist(b, plane);
        if (da < 0.0f && db < 0.0f)
            return 0;
        if (da < 0.0f) {
            float t = da / (da - db);
            if (t > t0)
                t0 = t;
        } else if (db < 0.0f) {
            float t = da / (da - db);
            if (t < t1)
                t1 = t;
        }
    }
    if (t0 > t1)
        return 0;
    if (t0 > 0.0f)
        lerp(a, b, t0, oa);
    else
        *oa = *a;
    if (t1 < 1.0f)
        lerp(a, b, t1, ob);
    else
        *ob = *b;
    return 1;
}

/* ---- primitives ------------------------------------------------------------------------------------------------ */

static void point(pipe *p, sgl_cvert *v)
{
    sgl_vertex w;
    if (v->clip)
        return;
    place(p, v, &w);
    fill(p, v, 0, NULL, &w);
    p->be->point(p->be, p->st, &w);
}

/* A line seen from 'side' (lines of polygon outlines take their polygon's; others the front) */
static void line(pipe *p, sgl_cvert *a, sgl_cvert *b, int side, const float *flat, int outline)
{
    sgl_vertex wa, wb;
    if (a->clip & b->clip)
        return;
    if (a->clip | b->clip) {
        sgl_cvert ra, rb, ca, cb;
        resolve(p, a, side, flat, &ra);
        resolve(p, b, side, flat, &rb);
        if (!clip_line(&ra, &rb, a->clip | b->clip, &ca, &cb))
            return;
        place(p, &ca, &wa);
        fill(p, &ca, side, NULL, &wa);
        place(p, &cb, &wb);
        fill(p, &cb, side, NULL, &wb);
    } else {
        place(p, a, &wa);
        fill(p, a, side, flat, &wa);
        place(p, b, &wb);
        fill(p, b, side, flat, &wb);
    }
    p->be->line(p->be, p->st, &wa, &wb, outline);
}

/* The colour a polygon seen from 'side' is drawn with under GL_FLAT (its provoking vertex's), or NULL */
static const float *flat_colour(const pipe *p, sgl_cvert *prov, int side)
{
    return p->smooth ? NULL : colour_of(p, prov, side);
}

/* A polygon drawn as lines: its own edges, each clipped as a line (edges made by clipping are not drawn) */
static void outline(pipe *p, sgl_cvert *const *v, int n, int side, sgl_cvert *prov)
{
    const float *flat = flat_colour(p, prov, side);
    int i;
    for (i = 0; i < n; i++)
        line(p, v[i], v[i + 1 == n ? 0 : i + 1], side, flat, 1);
}

static int culled(const pipe *p, int front)
{
    if (!p->c->cull_face)
        return 0;
    if (p->c->cull_mode == GL_BACK)
        return !front;
    if (p->c->cull_mode == GL_FRONT)
        return front;
    return 1;
}

static int drawn_as_lines(const pipe *p, int front)
{
    return p->c->polygon_mode[front ? 0 : 1] == GL_LINE;
}

/* The side a polygon is lit from: the back only under two-sided lighting */
static int side_of(const pipe *p, int front)
{
    return !front && p->light && p->two_side;
}

/* One triangle of vertices a, b, c (window vertices placed) that lie inside: prepared, and if it covers a pixel,
   completed and drawn. Returns whether it was drawn. */
static int draw_one(pipe *p, sgl_cvert *a, sgl_cvert *b, sgl_cvert *c, sgl_vertex *wa, sgl_vertex *wb,
                    sgl_vertex *wc, int side, sgl_cvert *prov)
{
    const float *flat;
    if (!p->be->prepare(p->be, p->st, wa, wb, wc))
        return 0;
    flat = flat_colour(p, prov, side);
    fill(p, a, side, flat, wa);
    fill(p, b, side, flat, wb);
    fill(p, c, side, flat, wc);
    p->be->draw(p->be, p->st, wa, wb, wc);
    return 1;
}

/* A clipped polygon cv[0..m-1] (final colours) as a fan; returns how many of its triangles covered a pixel */
static int draw_fan(pipe *p, sgl_cvert *cv, int m, int side)
{
    sgl_vertex *w = window_buffer(p, m);
    int i, drawn = 0;
    if (!w)
        return 0;
    for (i = 0; i < m; i++) {
        place(p, &cv[i], &w[i]);
        fill(p, &cv[i], side, NULL, &w[i]);
    }
    for (i = 1; i + 1 < m; i++) {
        if (p->be->prepare(p->be, p->st, &w[0], &w[i], &w[i + 1])) {
            p->be->draw(p->be, p->st, &w[0], &w[i], &w[i + 1]);
            drawn++;
        }
    }
    return drawn;
}

static void triangle(pipe *p, sgl_cvert *const *v, sgl_cvert *prov, unsigned any)
{
    const sgl_cvert *a = v[0], *b = v[1], *c = v[2];
    double det = (double) a->x * ((double) b->y * c->w - (double) c->y * b->w) -
                 (double) a->y * ((double) b->x * c->w - (double) c->x * b->w) +
                 (double) a->w * ((double) b->x * c->y - (double) c->x * b->y);
    int front = det >= 0.0; /* counter-clockwise; a triangle with no area counts as front-facing */
    int side, m;
    sgl_cvert *cv;
    if (culled(p, front)) {
        COUNT_POLY(p, tri_culled, 1);
        return;
    }
    side = side_of(p, front);
    if (drawn_as_lines(p, front)) {
        if (any)
            COUNT_POLY(p, tri_clipped, 1);
        outline(p, v, 3, side, prov);
        return;
    }
    if (!any) {
        sgl_vertex t[3];
        place(p, v[0], &t[0]);
        place(p, v[1], &t[1]);
        place(p, v[2], &t[2]);
        if (draw_one(p, v[0], v[1], v[2], &t[0], &t[1], &t[2], side, prov))
            COUNT_FILL(p, tri_drawn, 1);
        else
            COUNT_FILL(p, tri_empty, 1);
        return;
    }
    m = clip_polygon(p, v, 3, any, side, flat_colour(p, prov, side), &cv);
    if (!m) {
        /* nothing left: it was outside after all (it lay behind the eye, say) */
        COUNT_POLY(p, tri_outside, 1);
        return;
    }
    COUNT_POLY(p, tri_clipped, 1);
    if (draw_fan(p, cv, m, side))
        COUNT_FILL(p, tri_drawn, 1);
    else
        COUNT_FILL(p, tri_empty, 1);
}

/* A polygon of n vertices (n - 2 triangles); prov: its provoking vertex, whose colour it gets under GL_FLAT */
static void polygon(pipe *p, sgl_cvert *const *v, int n, sgl_cvert *prov)
{
    unsigned all = ~0u, any = 0;
    int i, m, ntri = n - 2, front, side;
    sgl_vertex *w;
    for (i = 0; i < n; i++) {
        all &= v[i]->clip;
        any |= v[i]->clip;
    }
    if (all) {
        COUNT_POLY(p, tri_outside, ntri);
        return;
    }
    if (n == 3) {
        triangle(p, v, prov, any);
        return;
    }
    if (!any) {
        /* wholly inside: measured where it is, then drawn as the fan of its own triangles */
        w = window_buffer(p, n);
        if (!w)
            return;
        for (i = 0; i < n; i++)
            place(p, v[i], &w[i]);
        front = area_down(w, n) <= 0.0;
        if (culled(p, front)) {
            COUNT_POLY(p, tri_culled, ntri);
            return;
        }
        side = side_of(p, front);
        if (drawn_as_lines(p, front)) {
            outline(p, v, n, side, prov);
            return;
        }
        for (i = 1; i + 1 < n; i++) {
            if (draw_one(p, v[0], v[i], v[i + 1], &w[0], &w[i], &w[i + 1], side, prov))
                COUNT_FILL(p, tri_drawn, 1);
            else
                COUNT_FILL(p, tri_empty, 1);
        }
        return;
    }
    /* crossing the boundary: measured from its position alone after clipping, then clipped for drawing with the
       colours of the side it shows */
    {
        sgl_cvert *cv;
        m = clip_polygon(p, v, n, any, -1, NULL, &cv);
        if (!m) {
            COUNT_POLY(p, tri_outside, ntri);
            return;
        }
        w = window_buffer(p, m);
        if (!w)
            return;
        for (i = 0; i < m; i++)
            place(p, &cv[i], &w[i]);
        front = area_down(w, m) <= 0.0;
    }
    if (culled(p, front)) {
        COUNT_POLY(p, tri_culled, ntri);
        return;
    }
    COUNT_POLY(p, tri_clipped, ntri);
    side = side_of(p, front);
    if (drawn_as_lines(p, front)) {
        outline(p, v, n, side, prov);
        return;
    }
    {
        sgl_cvert *cv;
        m = clip_polygon(p, v, n, any, side, flat_colour(p, prov, side), &cv);
        if (m && draw_fan(p, cv, m, side))
            COUNT_FILL(p, tri_drawn, ntri);
        else
            COUNT_FILL(p, tri_empty, ntri);
    }
}

/* ---- assembly -------------------------------------------------------------------------------------------------- */

/* Triangles a polygon mode assembles from n vertices */
static int triangles_of(GLenum mode, int n)
{
    switch (mode) {
    case GL_TRIANGLES: return n / 3;
    case GL_TRIANGLE_FAN: return n >= 3 ? n - 2 : 0;
    case GL_QUADS: return n / 4 * 2;
    case GL_QUAD_STRIP: return n >= 4 ? (n - 2) / 2 * 2 : 0;
    default: return n >= 3 ? n - 2 : 0; /* GL_POLYGON */
    }
}

void sgl_draw_prims(struct softgl_context *c, GLenum mode, sgl_cvert *verts, const int *idx, int n, int nxf)
{
    pipe p;
    int k, nprims;
    sgl_cvert *q[4];
    float vw = (float) c->viewport[2], vh = (float) c->viewport[3];
#define V(k) (&verts[idx ? idx[k] : (k)])

    p.c = c;
    p.st = sgl_get_draw_state(c);
    p.be = c->backend;
    p.light = c->lighting ? sgl_light_begin(c) : NULL;
    p.two_side = p.light && p.light->two_side;
    p.mv = sgl_modelview(c);
    p.smooth = p.st->smooth;
    p.fog = p.st->fog;
    p.sx = vw * 0.5f;
    p.ox = (float) c->viewport[0] + vw * 0.5f;
    p.sy = -vh * 0.5f;
    p.oy = (float) (c->height - c->viewport[1]) - vh * 0.5f;
    p.outline = 0;
    switch (mode) {
    case GL_POINTS:
        p.kind = SGL_PRIM_POINT;
        nprims = n;
        break;
    case GL_LINES:
        p.kind = SGL_PRIM_LINE;
        nprims = n / 2;
        break;
    case GL_LINE_LOOP:
        p.kind = SGL_PRIM_LINE;
        nprims = n >= 2 ? n : 0;
        break;
    default:
        p.outline = c->polygon_mode[0] == GL_LINE;
        p.kind = p.outline ? SGL_PRIM_LINE : SGL_PRIM_TRI;
        nprims = triangles_of(mode, n);
        break;
    }
    if (c->stats) {
        sgl_stats_row *row = sgl_stats_row_for(c, p.st, p.kind, p.outline);
        if (row) {
            row->draws++;
            row->verts += (unsigned) nxf;
            row->prims += (unsigned) nprims;
        }
    }

    switch (mode) {
    case GL_POINTS:
        for (k = 0; k < n; k++)
            point(&p, V(k));
        break;
    case GL_LINES:
        for (k = 0; k + 1 < n; k += 2)
            line(&p, V(k), V(k + 1), 0, flat_colour(&p, V(k + 1), 0), 0);
        break;
    case GL_LINE_LOOP:
        if (n < 2)
            break;
        for (k = 0; k + 1 < n; k++)
            line(&p, V(k), V(k + 1), 0, flat_colour(&p, V(k + 1), 0), 0);
        line(&p, V(n - 1), V(0), 0, flat_colour(&p, V(0), 0), 0);
        break;
    case GL_TRIANGLES:
        for (k = 0; k + 2 < n; k += 3) {
            q[0] = V(k);
            q[1] = V(k + 1);
            q[2] = V(k + 2);
            polygon(&p, q, 3, q[2]);
        }
        break;
    case GL_TRIANGLE_FAN:
        for (k = 1; k + 1 < n; k++) {
            q[0] = V(0);
            q[1] = V(k);
            q[2] = V(k + 1);
            polygon(&p, q, 3, q[2]);
        }
        break;
    case GL_QUADS:
        for (k = 0; k + 3 < n; k += 4) {
            q[0] = V(k);
            q[1] = V(k + 1);
            q[2] = V(k + 2);
            q[3] = V(k + 3);
            polygon(&p, q, 4, q[3]);
        }
        break;
    case GL_QUAD_STRIP:
        for (k = 0; k + 3 < n; k += 2) {
            q[0] = V(k);
            q[1] = V(k + 1);
            q[2] = V(k + 3);
            q[3] = V(k + 2);
            polygon(&p, q, 4, q[2]);
        }
        break;
    case GL_POLYGON:
        if (n < 3)
            break;
        {
            sgl_cvert **pv = (sgl_cvert **) sgl_reserve((void *) c->poly, &c->poly_cap, n, sizeof(*c->poly));
            if (!pv) {
                sgl_error(c, SGL_OUT_OF_MEMORY, "glEnd");
                break;
            }
            c->poly = pv;
        }
        for (k = 0; k < n; k++)
            c->poly[k] = V(k);
        polygon(&p, c->poly, n, c->poly[0]);
        break;
    default:
        break;
    }
#undef V
}
