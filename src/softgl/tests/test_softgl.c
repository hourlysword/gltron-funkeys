/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * softgl's unit tests: matrices against values worked out by hand, the matrix stacks and their errors, glGetFloatv
 * round trips, primitive assembly for every mode, clipping and the pixel area counted, near-plane clipping against
 * an independent ray-cast count, culling and glPolygonMode, glDrawElements, the window-space conventions handed to
 * the back end, textures, and errors. Prints one line per check; exits with 1 if any fails.
 *
 * Build and run: see this folder's CMakeLists.txt.
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sgl_internal.h"

static int checks, failures;

static void check(int ok, int line, const char *fmt, ...)
{
    va_list ap;
    checks++;
    if (!ok)
        failures++;
    printf("%s line %d: ", ok ? "ok  " : "FAIL", line);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
}

#define CHECK(cond, ...) check((cond) != 0, __LINE__, __VA_ARGS__)

static int near_eq(float a, float b)
{
    return fabsf(a - b) <= 1e-5f * (1.0f + fabsf(b));
}

static int mat_eq(const float *a, const float *b)
{
    int i;
    for (i = 0; i < 16; i++)
        if (!near_eq(a[i], b[i]))
            return 0;
    return 1;
}

/* A context with statistics kept in memory */
static softgl_context *new_ctx(int w, int h)
{
    softgl_context *c = softgl_create(w, h);
    if (!c) {
        printf("FAIL: no context\n");
        exit(1);
    }
    if (!c->stats)
        sgl_stats_attach(c, 1);
    return c;
}

static sgl_stats_row totals(softgl_context *c)
{
    sgl_stats_row t;
    sgl_stats_total(c, &t);
    return t;
}

/* Ends the frame, which empties the statistics */
static void next_frame(softgl_context *c)
{
    softgl_end_frame(c);
}

/* Window coordinates for object coordinates: x and y in pixels from the bottom left */
static void ortho_pixels(int w, int h)
{
    glViewport(0, 0, w, h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, w, 0, h, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

/* A quad counter-clockwise in OpenGL's window space (front-facing) */
static void quad_ccw(float x0, float y0, float x1, float y1)
{
    glBegin(GL_QUADS);
    glVertex2f(x0, y0);
    glVertex2f(x1, y0);
    glVertex2f(x1, y1);
    glVertex2f(x0, y1);
    glEnd();
}

static void quad_cw(float x0, float y0, float x1, float y1)
{
    glBegin(GL_QUADS);
    glVertex2f(x0, y0);
    glVertex2f(x0, y1);
    glVertex2f(x1, y1);
    glVertex2f(x1, y0);
    glEnd();
}

/* ---- a back end that keeps what it is handed, then counts it -------------------------------------------------- */

typedef struct capture {
    sgl_backend base;
    sgl_backend *inner;
    int ntri, nline, npoint;
    sgl_vertex tri[16][3], line[16][2], point[16];
    sgl_draw_state st;
} capture;

static int cap_triangle(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *a, const sgl_vertex *b,
                        const sgl_vertex *c)
{
    capture *k = (capture *) be;
    if (k->ntri < 16) {
        k->tri[k->ntri][0] = *a;
        k->tri[k->ntri][1] = *b;
        k->tri[k->ntri][2] = *c;
    }
    k->ntri++;
    k->st = *st;
    return k->inner->triangle(k->inner, st, a, b, c);
}

static void cap_line(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *a, const sgl_vertex *b, int o)
{
    capture *k = (capture *) be;
    if (k->nline < 16) {
        k->line[k->nline][0] = *a;
        k->line[k->nline][1] = *b;
    }
    k->nline++;
    k->inner->line(k->inner, st, a, b, o);
}

static void cap_point(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *v)
{
    capture *k = (capture *) be;
    if (k->npoint < 16)
        k->point[k->npoint] = *v;
    k->npoint++;
    k->inner->point(k->inner, st, v);
}

static void cap_clear(sgl_backend *be, const sgl_draw_state *st, GLbitfield b, const float *col, float d)
{
    capture *k = (capture *) be;
    k->inner->clear(k->inner, st, b, col, d);
}

static void cap_end_frame(sgl_backend *be)
{
    capture *k = (capture *) be;
    k->inner->end_frame(k->inner);
}

static const unsigned short *cap_picture(sgl_backend *be, int *pitch)
{
    capture *k = (capture *) be;
    return k->inner->picture(k->inner, pitch);
}

static void cap_destroy(sgl_backend *be)
{
    (void) be;
}

static void capture_install(capture *k, softgl_context *c)
{
    memset(k, 0, sizeof(*k));
    k->base.triangle = cap_triangle;
    k->base.line = cap_line;
    k->base.point = cap_point;
    k->base.clear = cap_clear;
    k->base.end_frame = cap_end_frame;
    k->base.picture = cap_picture;
    k->base.destroy = cap_destroy;
    k->inner = c->backend;
    c->backend = &k->base;
}

static void capture_remove(capture *k, softgl_context *c)
{
    c->backend = k->inner;
}

/* ---- matrices -------------------------------------------------------------------------------------------------- */

static void test_matrices(void)
{
    softgl_context *c = new_ctx(240, 240);
    float m[16];
    static const float ts[16] = {2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 1, 2, 3, 1};
    static const float rz90[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    static const float rxyz120[16] = {0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 1};
    static const float ry90[16] = {0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1};
    static const float ortho[16] = {2.0f / 240, 0, 0, 0, 0, 2.0f / 240, 0, 0, 0, 0, -2, 0, -1, -1, -1, 1};
    static const float frustum[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -11.0f / 9, -1, 0, 0, -20.0f / 9, 0};
    static const float rt[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 5, 0, 0, 1};

    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(1, 2, 3);
    glScalef(2, 3, 4);
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    CHECK(mat_eq(m, ts), "translate(1,2,3) then scale(2,3,4)");

    glLoadIdentity();
    glRotatef(90, 0, 0, 1);
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    CHECK(mat_eq(m, rz90) && m[2] == 0.0f && m[8] == 0.0f && m[10] == 1.0f,
          "rotate 90 degrees about z, exact zeros and one off the xy block");

    glLoadIdentity();
    glRotatef(120, 1, 1, 1);
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    CHECK(mat_eq(m, rxyz120), "rotate 120 degrees about (1,1,1): x to y, y to z, z to x");

    glLoadIdentity();
    glRotated(90, 0, 2, 0);
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    CHECK(mat_eq(m, ry90), "rotate 90 degrees about (0,2,0), axis normalised");

    glLoadIdentity();
    glRotatef(90, 0, 0, 1);
    glTranslatef(0, -5, 0);
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    CHECK(mat_eq(m, rt), "rotate then translate: the translation turns with the axes");

    glLoadIdentity();
    glRotatef(30, 0, 0, 0);
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    CHECK(m[0] == 1.0f && m[5] == 1.0f && m[1] == 0.0f, "rotation about a zero axis changes nothing");

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, 240, 0, 240, 0, 1);
    glGetFloatv(SGL_PROJECTION_MATRIX, m);
    CHECK(mat_eq(m, ortho), "glOrtho(0, 240, 0, 240, 0, 1) as the game's rasonly() sets it");

    glLoadIdentity();
    glFrustum(-1, 1, -1, 1, 1, 10);
    glGetFloatv(SGL_PROJECTION_MATRIX, m);
    CHECK(mat_eq(m, frustum), "glFrustum(-1, 1, -1, 1, 1, 10)");

    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    CHECK(m[12] == 0.0f && m[0] == 1.0f, "projection calls leave the modelview matrix alone");

    /* a point through both: (0, 0, -5) in eye space lands at the centre, depth (11/9 * 5 - 20/9) / 5 */
    {
        float p[4] = {0, 0, -5, 1}, q[4];
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        sgl_mat_apply(sgl_mvp(c), p, q);
        CHECK(near_eq(q[3], 5.0f) && near_eq(q[2] / q[3], (55.0f / 9 - 20.0f / 9) / 5),
              "clip coordinates of (0, 0, -5): w = 5, depth as worked out");
    }
    CHECK(glGetError() == GL_NO_ERROR, "no error from any of it");
    softgl_destroy(c);
}

static void test_stacks(void)
{
    softgl_context *c = new_ctx(64, 64);
    GLint depth;
    float m[16];
    int i;

    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glPushMatrix();
    glTranslatef(7, 8, 9);
    glPopMatrix();
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    CHECK(m[12] == 0.0f && m[13] == 0.0f && m[14] == 0.0f, "glPopMatrix restores what glPushMatrix kept");

    for (i = 1; i < SGL_MODELVIEW_DEPTH; i++)
        glPushMatrix();
    glGetIntegerv(SGL_MODELVIEW_STACK_DEPTH, &depth);
    CHECK(depth == 32 && glGetError() == GL_NO_ERROR, "modelview stack: 32 deep without error");
    glTranslatef(1, 0, 0);
    glPushMatrix();
    glGetIntegerv(SGL_MODELVIEW_STACK_DEPTH, &depth);
    CHECK(glGetError() == SGL_STACK_OVERFLOW && depth == 32, "modelview push past 32: GL_STACK_OVERFLOW, no change");
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    CHECK(m[12] == 1.0f, "the top is untouched by the failed push");
    for (i = 1; i < SGL_MODELVIEW_DEPTH; i++)
        glPopMatrix();
    CHECK(glGetError() == GL_NO_ERROR, "31 pops back to the bottom");
    glPopMatrix();
    glGetIntegerv(SGL_MODELVIEW_STACK_DEPTH, &depth);
    CHECK(glGetError() == SGL_STACK_UNDERFLOW && depth == 1, "modelview pop at the bottom: GL_STACK_UNDERFLOW");

    glMatrixMode(GL_PROJECTION);
    for (i = 1; i < SGL_PROJECTION_DEPTH; i++)
        glPushMatrix();
    glPushMatrix();
    CHECK(glGetError() == SGL_STACK_OVERFLOW, "projection stack overflow at %d", SGL_PROJECTION_DEPTH);
    for (i = 1; i < SGL_PROJECTION_DEPTH; i++)
        glPopMatrix();
    glPopMatrix();
    CHECK(glGetError() == SGL_STACK_UNDERFLOW, "projection stack underflow");
    glGetIntegerv(SGL_MODELVIEW_STACK_DEPTH, &depth);
    CHECK(depth == 1, "the projection stack is separate from the modelview stack");
    softgl_destroy(c);
}

static void test_get_roundtrip(void)
{
    softgl_context *c = new_ctx(64, 64);
    float in[16], out[16], id[16];
    int i;
    for (i = 0; i < 16; i++)
        in[i] = (float) (i * 1.37 - 7.1) / 3.0f + (i == 5 ? 1e-30f : 0.0f);
    sgl_mat_identity(id);

    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(in);
    glGetFloatv(GL_MODELVIEW_MATRIX, out);
    CHECK(memcmp(in, out, sizeof(in)) == 0, "glLoadMatrixf then glGetFloatv: the same bits");
    glMultMatrixf(id);
    glGetFloatv(GL_MODELVIEW_MATRIX, out);
    CHECK(memcmp(in, out, sizeof(in)) == 0, "times the identity: the same bits");

    glMatrixMode(GL_PROJECTION);
    glLoadMatrixf(in);
    glGetFloatv(SGL_PROJECTION_MATRIX, out);
    CHECK(memcmp(in, out, sizeof(in)) == 0, "projection matrix: the same bits");

    /* the game's billboard (graphics_fx.c): the modelview read back after a translation */
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glRotatef(90, 0, 0, 1);
    glTranslatef(10, 20, 30);
    glGetFloatv(GL_MODELVIEW_MATRIX, out);
    CHECK(near_eq(out[12], -20) && near_eq(out[13], 10) && near_eq(out[14], 30) && out[15] == 1.0f,
          "billboard: the translation read back in eye space");
    glGetFloatv(0x1234, out);
    CHECK(glGetError() == SGL_INVALID_ENUM, "glGetFloatv of an unknown value: GL_INVALID_ENUM");
    {
        GLint size = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &size);
        CHECK(size == 256, "GL_MAX_TEXTURE_SIZE is 256");
    }
    softgl_destroy(c);
}

/* ---- primitives ------------------------------------------------------------------------------------------------ */

/* Vertices on a circle around (50, 50): any three make a real triangle */
static void circle_vertex(int k, int n)
{
    double a = 6.283185307179586 * k / n;
    glVertex2f((float) (50 + 40 * cos(a)), (float) (50 + 40 * sin(a)));
}

static void draw_mode(GLenum mode, int n)
{
    int k;
    glBegin(mode);
    for (k = 0; k < n; k++)
        circle_vertex(k, n);
    glEnd();
}

static void test_assembly(void)
{
    softgl_context *c = new_ctx(100, 100);
    sgl_stats_row t;
    int k;
    ortho_pixels(100, 100);

    draw_mode(GL_POINTS, 5);
    t = totals(c);
    CHECK(t.draws == 1 && t.verts == 5 && t.prims == 5 && t.points == 5, "GL_POINTS, 5 vertices: 5 points");
    next_frame(c);
    draw_mode(GL_LINES, 5);
    t = totals(c);
    CHECK(t.prims == 2 && t.lines == 2 && t.verts == 5, "GL_LINES, 5 vertices: 2 lines, the odd one dropped");
    next_frame(c);
    draw_mode(GL_LINE_LOOP, 4);
    t = totals(c);
    CHECK(t.prims == 4 && t.lines == 4, "GL_LINE_LOOP, 4 vertices: 4 lines");
    next_frame(c);
    draw_mode(GL_LINE_LOOP, 1);
    t = totals(c);
    CHECK(t.draws == 1 && t.prims == 0 && t.lines == 0, "GL_LINE_LOOP, 1 vertex: nothing");
    next_frame(c);
    draw_mode(GL_TRIANGLES, 7);
    t = totals(c);
    CHECK(t.prims == 2 && t.tri_drawn == 2, "GL_TRIANGLES, 7 vertices: 2 triangles");
    next_frame(c);
    draw_mode(GL_TRIANGLE_FAN, 6);
    t = totals(c);
    CHECK(t.prims == 4 && t.tri_drawn == 4, "GL_TRIANGLE_FAN, 6 vertices: 4 triangles");
    next_frame(c);
    draw_mode(GL_QUADS, 9);
    t = totals(c);
    CHECK(t.prims == 4 && t.tri_drawn == 4, "GL_QUADS, 9 vertices: 2 quads, 4 triangles");
    next_frame(c);
    draw_mode(GL_POLYGON, 6);
    t = totals(c);
    CHECK(t.prims == 4 && t.tri_drawn == 4, "GL_POLYGON, 6 vertices: 4 triangles");
    next_frame(c);
    draw_mode(GL_POLYGON, 2);
    t = totals(c);
    CHECK(t.prims == 0 && t.tri_drawn == 0, "GL_POLYGON, 2 vertices: nothing");
    next_frame(c);

    for (k = 7; k <= 8; k++) {
        int i;
        glBegin(GL_QUAD_STRIP);
        for (i = 0; i < k; i++)
            glVertex2f(10.0f + 10.0f * (float) (i / 2), i & 1 ? 90.0f : 10.0f);
        glEnd();
        t = totals(c);
        CHECK(t.prims == (unsigned) ((k - 2) / 2 * 2) && t.tri_drawn == t.prims,
              "GL_QUAD_STRIP, %d vertices: %d quads, %d triangles", k, (k - 2) / 2, (k - 2) / 2 * 2);
        next_frame(c);
    }

    glBegin(GL_TRIANGLES);
    glEnd();
    t = totals(c);
    CHECK(t.draws == 1 && t.prims == 0, "an empty glBegin/glEnd pair is a draw call with nothing in it");
    next_frame(c);

    /* text as the game draws it: one quad per character */
    glPushMatrix();
    glScalef(10, 10, 10);
    for (k = 0; k < 5; k++) {
        glBegin(GL_QUADS);
        glTexCoord2f(0, 0); glVertex2f((float) k, 0);
        glTexCoord2f(1, 0); glVertex2f((float) k + 1, 0);
        glTexCoord2f(1, 1); glVertex2f((float) k + 1, 1);
        glTexCoord2f(0, 1); glVertex2f((float) k, 1);
        glEnd();
    }
    glPopMatrix();
    t = totals(c);
    CHECK(t.prims == 10 && t.tri_drawn == 10 && t.px == 500, "5 characters of size 10: 10 triangles, 500 pixels");
    next_frame(c);
    CHECK(glGetError() == GL_NO_ERROR, "no error");
    softgl_destroy(c);
}

static void test_area_and_clipping(void)
{
    softgl_context *c = new_ctx(240, 240);
    sgl_stats_row t;
    ortho_pixels(240, 240);

    quad_ccw(0, 0, 240, 240);
    t = totals(c);
    CHECK(t.px == 57600 && t.tri_drawn == 2 && t.tri_clipped == 0 && t.px_cut == 0,
          "a quad covering the viewport: 240 x 240 = 57600 pixels (%u)", t.px);
    next_frame(c);

    quad_ccw(-240, -240, 480, 480);
    t = totals(c);
    CHECK(t.px == 57600 && t.tri_clipped == 2 && t.tri_drawn == 2 && t.px_cut == 0,
          "a quad three times the viewport, clipped: 57600 pixels (%u)", t.px);
    next_frame(c);

    quad_ccw(-120, 0, 120, 240);
    t = totals(c);
    CHECK(t.px == 28800 && t.tri_clipped == 2, "a quad half off the left edge: half, 28800 (%u)", t.px);
    next_frame(c);

    quad_ccw(60, -1000, 180, 120);
    t = totals(c);
    CHECK(t.px == 120 * 120, "a quad half below the bottom edge: 14400 (%u)", t.px);
    next_frame(c);

    quad_ccw(300, 0, 400, 240);
    t = totals(c);
    CHECK(t.tri_outside == 2 && t.px == 0, "a quad wholly right of the viewport: outside, no pixels");
    next_frame(c);

    /* depth: glOrtho's -1..1, so z = 2 lies beyond the near plane and z = -2 beyond the far one */
    glBegin(GL_QUADS);
    glVertex3f(0, 0, 2); glVertex3f(240, 0, 2); glVertex3f(240, 240, 2); glVertex3f(0, 240, 2);
    glEnd();
    glBegin(GL_QUADS);
    glVertex3f(0, 0, -2); glVertex3f(240, 0, -2); glVertex3f(240, 240, -2); glVertex3f(0, 240, -2);
    glEnd();
    t = totals(c);
    CHECK(t.tri_outside == 4 && t.px == 0, "quads in front of the near plane or behind the far plane: outside");
    next_frame(c);

    /* a quad tilted through the near plane: z from 0 at x = 0 to 2 at x = 240; the part with z <= 1 is seen */
    glBegin(GL_QUADS);
    glVertex3f(0, 0, 0); glVertex3f(240, 0, 2); glVertex3f(240, 240, 2); glVertex3f(0, 240, 0);
    glEnd();
    t = totals(c);
    CHECK(t.px == 120 * 240 && t.tri_clipped == 2, "a quad tilted through the near plane: its near half, 28800 (%u)",
          t.px);
    next_frame(c);

    /* a 7 x 7 grid of quads whose edges fall between pixels: every pixel once, none twice */
    {
        int i, j;
        float s = 240.0f / 7.0f;
        for (i = 0; i < 7; i++)
            for (j = 0; j < 7; j++)
                quad_ccw(i * s, j * s, (i + 1) * s, (j + 1) * s);
        t = totals(c);
        CHECK(t.px == 57600 && t.tri_drawn == 98, "a 7 x 7 grid over the viewport: 57600 pixels exactly (%u)", t.px);
        next_frame(c);
    }

    /* the same polygon as a fan from a corner and as triangles round its centre */
    {
        int k, n = 16;
        unsigned a, b;
        glBegin(GL_POLYGON);
        for (k = 0; k < n; k++)
            glVertex2f((float) (120 + 100.3 * cos(6.2831853 * k / n)), (float) (120 + 100.3 * sin(6.2831853 * k / n)));
        glEnd();
        a = totals(c).px;
        next_frame(c);
        glBegin(GL_TRIANGLES);
        for (k = 0; k < n; k++) {
            int k1 = (k + 1) % n;
            glVertex2f(120.37f, 119.81f);
            glVertex2f((float) (120 + 100.3 * cos(6.2831853 * k / n)), (float) (120 + 100.3 * sin(6.2831853 * k / n)));
            glVertex2f((float) (120 + 100.3 * cos(6.2831853 * k1 / n)), (float) (120 + 100.3 * sin(6.2831853 * k1 / n)));
        }
        glEnd();
        b = totals(c).px;
        next_frame(c);
        CHECK(a == b && a > 30000, "a 16-gon as one polygon and as 16 triangles: the same pixels (%u, %u)", a, b);
    }
    softgl_destroy(c);
}

/* Pixel centres of a 200 x 200 view whose ray from the eye meets the floor y = -1 inside triangle (a, b, c), given
   in the floor's x and z, between the near plane z = -1 and the far plane z = -10 of glFrustum(-1, 1, -1, 1, 1, 10) */
static int raycast_floor(const double *a, const double *b, const double *c)
{
    int i, j, n = 0;
    for (j = 0; j < 200; j++) {
        for (i = 0; i < 200; i++) {
            double nx = (i + 0.5) / 100.0 - 1.0;
            double ny = (200 - (j + 0.5)) / 100.0 - 1.0; /* rows are counted from the top */
            double x, z, d1, d2, d3;
            if (ny >= -0.1 || ny < -1.0)
                continue;
            x = -nx / ny;
            z = 1.0 / ny;
            d1 = (b[0] - a[0]) * (z - a[1]) - (b[1] - a[1]) * (x - a[0]);
            d2 = (c[0] - b[0]) * (z - b[1]) - (c[1] - b[1]) * (x - b[0]);
            d3 = (a[0] - c[0]) * (z - c[1]) - (a[1] - c[1]) * (x - c[0]);
            if ((d1 >= 0 && d2 >= 0 && d3 >= 0) || (d1 <= 0 && d2 <= 0 && d3 <= 0))
                n++;
        }
    }
    return n;
}

static void test_near_plane(void)
{
    softgl_context *c = new_ctx(200, 200);
    sgl_stats_row t;
    static const double a[2] = {0, 3}, b[2] = {3, -6}, d[2] = {-3, -6};
    int expect;

    glViewport(0, 0, 200, 200);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -1, 1, 1, 10);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    /* the floor from behind the eye to beyond the far plane: the strip between them, 200 x 90 pixels */
    glBegin(GL_QUADS);
    glVertex3f(-100, -1, 5); glVertex3f(100, -1, 5); glVertex3f(100, -1, -20); glVertex3f(-100, -1, -20);
    glEnd();
    t = totals(c);
    CHECK(t.px == 18000 && t.tri_clipped == 2, "the floor through the near and far planes: 200 x 90 = 18000 (%u)",
          t.px);
    next_frame(c);

    /* a triangle with one corner behind the eye, against a count of the rays that hit it */
    glBegin(GL_TRIANGLES);
    glVertex3f((float) a[0], -1, (float) a[1]);
    glVertex3f((float) b[0], -1, (float) b[1]);
    glVertex3f((float) d[0], -1, (float) d[1]);
    glEnd();
    t = totals(c);
    expect = raycast_floor(a, b, d);
    CHECK(t.tri_clipped == 1 && t.tri_drawn == 1 && abs((int) t.px - expect) <= 2,
          "a triangle straddling the near plane: %u pixels, %d by ray casting", t.px, expect);
    next_frame(c);

    /* the same triangle wholly behind the eye */
    glBegin(GL_TRIANGLES);
    glVertex3f(0, -1, 6); glVertex3f(3, -1, 2); glVertex3f(-3, -1, 2);
    glEnd();
    t = totals(c);
    CHECK(t.tri_outside == 1 && t.px == 0, "a triangle behind the eye: outside, nothing counted");
    next_frame(c);
    softgl_destroy(c);
}

static void test_culling(void)
{
    softgl_context *c = new_ctx(100, 100);
    sgl_stats_row t;
    const sgl_stats_row *r;
    ortho_pixels(100, 100);

    glEnable(GL_CULL_FACE);
    quad_ccw(10, 10, 50, 50);
    quad_cw(10, 10, 50, 50);
    t = totals(c);
    CHECK(t.tri_drawn == 2 && t.tri_culled == 2 && t.px == 1600, "cull back: the clockwise quad goes");
    next_frame(c);

    glCullFace(GL_FRONT);
    quad_ccw(10, 10, 50, 50);
    quad_cw(10, 10, 50, 50);
    t = totals(c);
    CHECK(t.tri_drawn == 2 && t.tri_culled == 2, "cull front: the counter-clockwise quad goes");
    next_frame(c);

    glCullFace(GL_FRONT_AND_BACK);
    quad_ccw(10, 10, 50, 50);
    quad_cw(10, 10, 50, 50);
    glBegin(GL_LINES);
    glVertex2f(10, 10);
    glVertex2f(50, 10);
    glEnd();
    t = totals(c);
    CHECK(t.tri_culled == 4 && t.tri_drawn == 0 && t.lines == 1, "cull both: no polygons, lines still drawn");
    next_frame(c);

    /* a triangle through the near plane, facing away: culled before it is clipped */
    glCullFace(GL_BACK);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -1, 1, 1, 10);
    glMatrixMode(GL_MODELVIEW);
    glBegin(GL_TRIANGLES);
    glVertex3f(0, -1, 3); glVertex3f(-3, -1, -6); glVertex3f(3, -1, -6);
    glVertex3f(0, -1, 3); glVertex3f(3, -1, -6); glVertex3f(-3, -1, -6);
    glEnd();
    t = totals(c);
    CHECK(t.tri_culled == 1 && t.tri_drawn == 1 && t.tri_clipped == 1,
          "through the near plane: the back-facing one culled, the other clipped and drawn");
    next_frame(c);
    ortho_pixels(100, 100);

    /* outlines: a quad shows its four edges, not its diagonal, and is culled whole */
    glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    quad_ccw(10, 10, 50, 50);
    quad_cw(10, 10, 50, 50);
    t = totals(c);
    CHECK(t.lines == 4 && t.tri_culled == 2 && t.tri_drawn == 0 && t.px == 0,
          "glPolygonMode GL_LINE: 4 edges for the front quad, the back one culled");
    r = sgl_stats_row_at(c, 0);
    CHECK(sgl_stats_rows(c) == 1 && r->key.prim == SGL_PRIM_LINE && r->key.poly_mode == SGL_PM_LINE &&
              r->prims == 4 && near_eq((float) r->line_px, 160.0f),
          "outlines counted as lines of polygon mode line: 4 x 40 pixels");
    next_frame(c);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);

    /* an outline crossing the viewport's edge: its edges clipped, no edge along the boundary */
    glDisable(GL_CULL_FACE);
    glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    quad_ccw(50, 10, 150, 50);
    t = totals(c);
    CHECK(t.lines == 3 && near_eq((float) t.line_px, 50 + 40 + 50), "a clipped outline: 3 edges, 140 pixels");
    next_frame(c);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    softgl_destroy(c);
}

static void test_draw_elements(void)
{
    softgl_context *c = new_ctx(100, 100);
    sgl_stats_row t;
    capture k;
    static const float v[] = {10, 10, 0, 50, 10, 0, 50, 50, 0, 10, 50, 0};
    static const float v13[13 * 2] = {0};
    static const unsigned char col[] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 128};
    static const unsigned short i16[] = {0, 1, 2, 0, 2, 3};
    static const unsigned char i8[] = {0, 1, 2, 0, 2, 3};
    static const unsigned short iq[] = {0, 1, 2, 3};
    ortho_pixels(100, 100);

    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, v);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, i16);
    t = totals(c);
    CHECK(t.draws == 1 && t.verts == 4 && t.prims == 2 && t.px == 1600,
          "glDrawElements, 16-bit indices: 4 vertices through the vertex stage, 2 triangles, 1600 pixels");
    next_frame(c);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_BYTE, i8);
    t = totals(c);
    CHECK(t.verts == 4 && t.prims == 2 && t.px == 1600, "8-bit indices: the same");
    next_frame(c);
    glDrawElements(GL_QUADS, 4, GL_UNSIGNED_SHORT, iq);
    t = totals(c);
    CHECK(t.prims == 2 && t.px == 1600, "GL_QUADS from indices: 2 triangles");
    next_frame(c);
    glVertexPointer(3, GL_FLOAT, 6 * sizeof(float), v);
    {
        static const unsigned short every_other[] = {0, 1, 1, 0};
        glDrawElements(GL_LINES, 4, GL_UNSIGNED_SHORT, every_other);
        t = totals(c);
        CHECK(t.verts == 2 && t.lines == 2 && near_eq((float) t.line_px, 80.0f),
              "a stride of 6 floats: vertices 0 and 2, two diagonals of 40 pixels");
        next_frame(c);
    }
    glVertexPointer(2, GL_FLOAT, 0, v13);
    {
        static const unsigned short high[] = {10, 11, 12};
        glDrawElements(GL_POINTS, 3, GL_UNSIGNED_SHORT, high);
        t = totals(c);
        CHECK(t.verts == 3 && t.prims == 3, "indices 10 to 12: 3 vertices through the vertex stage");
        next_frame(c);
    }

    glVertexPointer(3, GL_FLOAT, 0, v);
    glEnableClientState(GL_COLOR_ARRAY);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, col);
    capture_install(&k, c);
    glShadeModel(GL_SMOOTH);
    glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, i16);
    CHECK(k.ntri == 1 && k.tri[0][0].r == 255.0f && k.tri[0][1].g == 255.0f && k.tri[0][2].b == 255.0f &&
              k.tri[0][2].a == 255.0f,
          "the colour array, 8-bit, reaches the back end as 0..255");
    capture_remove(&k, c);
    glDisableClientState(GL_COLOR_ARRAY);
    next_frame(c);

    glDisableClientState(GL_VERTEX_ARRAY);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, i16);
    t = totals(c);
    CHECK(t.draws == 1 && t.verts == 0 && t.prims == 0, "without the vertex array: nothing drawn");
    next_frame(c);
    glDrawElements(GL_TRIANGLES, 6, GL_FLOAT, i16);
    CHECK(glGetError() == SGL_INVALID_ENUM, "indices of type GL_FLOAT: GL_INVALID_ENUM");
    glDrawElements(GL_TRIANGLES, -1, GL_UNSIGNED_SHORT, i16);
    CHECK(glGetError() == SGL_INVALID_VALUE, "a negative count: GL_INVALID_VALUE");
    softgl_destroy(c);
}

/* ---- what the back end is handed ------------------------------------------------------------------------------- */

static void test_window_space(void)
{
    softgl_context *c = new_ctx(100, 50);
    capture k;
    const sgl_draw_state *st;
    capture_install(&k, c);
    ortho_pixels(100, 50);

    glBegin(GL_TRIANGLES);
    glColor4f(1, 0, 0, 1);
    glTexCoord2f(0.25f, 0.75f);
    glVertex3f(10, 5, 0);
    glColor4f(0, 1, 0, 0.5f);
    glTexCoord2f(1, 0);
    glVertex3f(90, 5, 0.5f);
    glColor4f(0, 0, 2, -1);
    glTexCoord2f(0, 1);
    glVertex3f(50, 45, -0.5f);
    glEnd();
    CHECK(k.ntri == 1, "one triangle handed over");
    CHECK(near_eq(k.tri[0][0].x, 10) && near_eq(k.tri[0][0].y, 45) && near_eq(k.tri[0][2].y, 5),
          "y downwards: GL y 5 is row 45 of 50, GL y 45 is row 5");
    CHECK(near_eq(k.tri[0][0].z, 0.5f) && near_eq(k.tri[0][1].z, 0.25f) && near_eq(k.tri[0][2].z, 0.75f),
          "z from 0 (near) to 1 (far)");
    CHECK(near_eq(k.tri[0][0].iw, 1) && near_eq(k.tri[0][0].s, 0.25f) && near_eq(k.tri[0][0].t, 0.75f),
          "1/w and s/w, t/w for an orthographic view");
    CHECK(k.tri[0][0].r == 255.0f && k.tri[0][1].a == 127.5f && k.tri[0][2].b == 255.0f && k.tri[0][2].a == 0.0f,
          "colours 0..255, clamped");

    k.ntri = 0;
    glShadeModel(GL_FLAT);
    glBegin(GL_TRIANGLES);
    glColor3f(1, 0, 0); glVertex2f(10, 5);
    glColor3f(0, 1, 0); glVertex2f(90, 5);
    glColor3f(0, 0, 1); glVertex2f(50, 45);
    glEnd();
    CHECK(k.tri[0][0].b == 255.0f && k.tri[0][0].r == 0.0f && k.tri[0][1].b == 255.0f,
          "GL_FLAT: every vertex gets the last one's colour");
    k.npoint = 0;
    glBegin(GL_POLYGON);
    glColor3f(1, 0, 0); glVertex2f(10, 5);
    glColor3f(0, 1, 0); glVertex2f(90, 5);
    glColor3f(0, 0, 1); glVertex2f(90, 45);
    glColor3f(1, 1, 1); glVertex2f(10, 45);
    glEnd();
    CHECK(k.tri[2][2].r == 255.0f && k.tri[2][2].g == 0.0f, "GL_FLAT, GL_POLYGON: the first vertex's colour");
    glShadeModel(GL_SMOOTH);

    /* perspective: w = -z in eye space */
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -0.5, 0.5, 1, 10);
    glMatrixMode(GL_MODELVIEW);
    k.ntri = 0;
    glBegin(GL_TRIANGLES);
    glTexCoord2f(1, 1);
    glVertex3f(0, 0, -4);
    glVertex3f(1, 0, -4);
    glVertex3f(0, 1, -4);
    glEnd();
    CHECK(k.ntri == 1 && near_eq(k.tri[0][0].iw, 0.25f) && near_eq(k.tri[0][0].s, 0.25f) &&
              near_eq(k.tri[0][0].x, 50) && near_eq(k.tri[0][0].y, 25),
          "perspective: 1/w = 1/4, s/w = 1/4, the axis at the view's centre");
    CHECK(near_eq(k.tri[0][0].z, (float) ((11.0 / 9 * 4 - 20.0 / 9) / 4 * 0.5 + 0.5)), "perspective depth");

    /* a viewport in part of the picture */
    next_frame(c);
    glViewport(10, 20, 50, 30);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    k.ntri = 0;
    glBegin(GL_QUADS);
    glVertex2f(-1, -1); glVertex2f(1, -1); glVertex2f(1, 1); glVertex2f(-1, 1);
    glEnd();
    st = &k.st;
    CHECK(st->clip_x0 == 10 && st->clip_x1 == 60 && st->clip_y0 == 0 && st->clip_y1 == 30,
          "viewport (10, 20, 50, 30) of a 100 x 50 picture: pixels x 10..60, rows 0..30 from the top");
    CHECK(near_eq(k.tri[0][0].x, 10) && near_eq(k.tri[0][0].y, 30) && near_eq(k.tri[0][1].x, 60) &&
              near_eq(k.tri[0][2].y, 0),
          "its corners in window space");
    CHECK(totals(c).px == 1500, "and its 1500 pixels counted");
    capture_remove(&k, c);
    softgl_destroy(c);
}

static void test_small_things(void)
{
    softgl_context *c = new_ctx(100, 100);
    sgl_stats_row t;
    ortho_pixels(100, 100);

    glBegin(GL_TRIANGLES);
    glVertex2f(10.4f, 10.4f); glVertex2f(11.4f, 10.4f); glVertex2f(10.4f, 11.4f);
    glEnd();
    t = totals(c);
    CHECK(t.tri_drawn == 1 && t.px == 1 && t.hist_tris[0] == 1 && t.hist_px[0] == 1,
          "a triangle of half a pixel around a pixel centre: 1 pixel, the first area bucket");
    next_frame(c);

    glBegin(GL_TRIANGLES);
    glVertex2f(10.6f, 10); glVertex2f(11.4f, 10); glVertex2f(11, 30);
    glEnd();
    t = totals(c);
    CHECK(t.tri_empty == 1 && t.tri_drawn == 0 && t.px == 0 && t.hist_tris[0] + t.hist_tris[1] == 0,
          "a sliver between pixel centres: empty, left out of the histogram");
    next_frame(c);

    quad_ccw(10, 10, 30, 30);
    t = totals(c);
    CHECK(t.hist_tris[4] == 2 && t.hist_px[4] == 400 && t.rows == 40,
          "a 20 x 20 square: 2 triangles of 200 (bucket 64-256), 400 pixels, 20 rows each");
    next_frame(c);

    glPointSize(2);
    glBegin(GL_POINTS);
    glVertex2f(10, 10);
    glVertex2f(0, 0);
    glVertex2f(-5, 50);
    glEnd();
    t = totals(c);
    CHECK(t.prims == 3 && t.points == 2 && t.point_px == 4 + 1,
          "points of size 2: 4 pixels, 1 at the corner, none outside");
    next_frame(c);
    glPointSize(0);
    CHECK(glGetError() == SGL_INVALID_VALUE, "glPointSize(0): GL_INVALID_VALUE");

    glBegin(GL_LINES);
    glVertex2f(10, 10); glVertex2f(50, 10);
    glVertex2f(-50, 20); glVertex2f(50, 20);
    glVertex2f(-50, 30); glVertex2f(-10, 30);
    glEnd();
    t = totals(c);
    CHECK(t.lines == 2 && near_eq((float) t.line_px, 90.0f), "lines: 40 pixels, 50 left after clipping, one outside");
    next_frame(c);

    glClearColor(0, 0, 0, 0);
    glDepthMask(GL_FALSE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    CHECK(sgl_stats_rows(c) == 2 && sgl_stats_row_at(c, 0)->key.buffers == SGL_BUF_COLOR &&
              sgl_stats_row_at(c, 1)->key.buffers == (SGL_BUF_COLOR | SGL_BUF_DEPTH) &&
              sgl_stats_row_at(c, 1)->px == 10000,
          "clears: the depth buffer only through the depth mask, the whole picture");
    next_frame(c);
    softgl_destroy(c);
}

/* ---- state ----------------------------------------------------------------------------------------------------- */

static void test_state_keys(void)
{
    softgl_context *c = new_ctx(64, 64);
    const sgl_stats_row *r;
    GLuint tex;
    static const unsigned char opaque[4 * 4] = {255, 255, 255, 255, 255, 255, 255, 255,
                                                255, 255, 255, 255, 255, 255, 255, 255};
    ortho_pixels(64, 64);

    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, opaque);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_DECAL);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_LIGHTING);
    glShadeModel(GL_FLAT);
    glEnable(GL_FOG);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1, 1);
    glEnable(GL_CULL_FACE);
    quad_ccw(0, 0, 10, 10);
    r = sgl_stats_row_at(c, 0);
    CHECK(sgl_stats_rows(c) == 1 && r->key.prim == SGL_PRIM_TRI && r->key.tex == tex &&
              r->key.env == SGL_ENV_DECAL && r->key.tex_alpha == 0 && r->key.blend_src == SGL_BF_SRC_ALPHA &&
              r->key.blend_dst == SGL_BF_ONE,
          "state key: texture, decal, opaque, blend src_alpha/one");
    CHECK(r->key.flags == (SGL_KF_DEPTH_TEST | SGL_KF_LIGHTING | SGL_KF_FOG | SGL_KF_OFFSET) &&
              r->key.offset_factor == 1.0f && r->key.cull == SGL_CULL_BACK && r->key.poly_mode == SGL_PM_FILL &&
              r->key.vp[2] == 64,
          "state key: depth test without writes, lighting, flat, fog, offset 1/1, cull back, the viewport");
    glDepthMask(GL_TRUE);
    glDisable(GL_DEPTH_TEST);
    quad_ccw(0, 0, 10, 10);
    CHECK(sgl_stats_rows(c) == 2 && !(sgl_stats_row_at(c, 1)->key.flags & SGL_KF_DEPTH_WRITE),
          "depth mask on with the test off: no depth writes in the key");
    glBegin(GL_LINES);
    glVertex2f(0, 0);
    glVertex2f(10, 0);
    glEnd();
    r = sgl_stats_row_at(c, 2);
    CHECK(r->key.prim == SGL_PRIM_LINE && r->key.cull == SGL_CULL_OFF && !(r->key.flags & SGL_KF_OFFSET) &&
              r->key.poly_mode == SGL_PM_NONE,
          "lines keep no polygon state in their key");
    next_frame(c);

    /* an incomplete texture turns texturing off */
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    quad_ccw(0, 0, 10, 10);
    CHECK(sgl_stats_row_at(c, 0)->key.tex == 0 && sgl_stats_row_at(c, 0)->key.env == SGL_ENV_NONE,
          "a mipmap filter with only level 0 given: incomplete, not textured");
    next_frame(c);
    CHECK(glGetError() == GL_NO_ERROR, "no error");
    softgl_destroy(c);
}

static void test_textures(void)
{
    softgl_context *c = new_ctx(64, 64);
    GLuint names[3];
    GLint bound;
    sgl_texture *t;
    /* 2 x 2 RGB with the default alignment of 4: rows of 6 bytes padded to 8 */
    static const unsigned char rgb[16] = {1, 2, 3, 4, 5, 6, 99, 99, 7, 8, 9, 10, 11, 12, 99, 99};
    static const unsigned char half[4] = {10, 20, 30, 128};
    static const unsigned char mip4[4 * 4 * 4] = {0}, mip2[2 * 2 * 4] = {0}, mip1[4] = {0};

    glGenTextures(3, names);
    CHECK(names[0] && names[1] && names[2] && names[0] != names[1] && names[1] != names[2],
          "glGenTextures: three different names");
    glBindTexture(GL_TEXTURE_2D, names[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 2, 2, 0, GL_RGB, GL_UNSIGNED_BYTE, rgb);
    t = c->tex_bound;
    CHECK(t->level[0].w == 2 && t->level[0].texels[4] == 4 && t->level[0].texels[8] == 7 &&
              t->level[0].texels[15] == 255 && !t->has_alpha,
          "RGB upload with unpack alignment 4: rows found past the padding, alpha 255");
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 2, 2, 0, GL_RGB, GL_UNSIGNED_BYTE, rgb);
    CHECK(t->level[0].texels[8] == 99, "with alignment 1 the same bytes are read packed");

    glBindTexture(GL_TEXTURE_2D, names[1]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, half);
    CHECK(c->tex_bound->has_alpha, "an RGBA texel with alpha 128: the texture has alpha");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, half);
    CHECK(!c->tex_bound->has_alpha && c->tex_bound->level[0].texels[3] == 255,
          "the same texel into an RGB texture: alpha dropped");

    glBindTexture(GL_TEXTURE_2D, names[2]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, mip4);
    CHECK(!sgl_texture_complete(c->tex_bound), "level 0 alone under the default mipmap filter: incomplete");
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, mip2);
    glTexImage2D(GL_TEXTURE_2D, 2, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, mip1);
    CHECK(sgl_texture_complete(c->tex_bound), "levels 4, 2 and 1: complete");
    CHECK(c->tex_bound->has_alpha, "levels with alpha 0: has alpha");

    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 3, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, mip4);
    CHECK(glGetError() == SGL_INVALID_VALUE, "3 x 3: GL_INVALID_VALUE");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 512, 512, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    CHECK(glGetError() == SGL_INVALID_VALUE, "512 x 512, over the largest size: GL_INVALID_VALUE");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 1, GL_RGBA, GL_UNSIGNED_BYTE, mip4);
    CHECK(glGetError() == SGL_INVALID_VALUE, "a border: GL_INVALID_VALUE");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_FLOAT, mip4);
    CHECK(glGetError() == SGL_INVALID_ENUM, "texels of type GL_FLOAT: GL_INVALID_ENUM");
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_LINEAR);
    CHECK(glGetError() == SGL_INVALID_ENUM, "wrap mode GL_LINEAR: GL_INVALID_ENUM");
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_BLEND);
    CHECK(glGetError() == SGL_INVALID_ENUM, "texture environment GL_BLEND: not implemented, GL_INVALID_ENUM");

    glDeleteTextures(3, names);
    glGetIntegerv(SGL_TEXTURE_BINDING_2D, &bound);
    CHECK(bound == 0 && c->tex_count == 0, "deleting the bound texture binds the default one");
    glBindTexture(GL_TEXTURE_2D, 1000000);
    glGetIntegerv(SGL_TEXTURE_BINDING_2D, &bound);
    CHECK(bound == 1000000 && glGetError() == GL_NO_ERROR, "binding an unused name creates the texture");
    softgl_destroy(c);
}

static void test_errors(void)
{
    softgl_context *c = new_ctx(64, 64);
    unsigned char buf[24];
    float p[4] = {1, 2, 3, 1}, red[4] = {1, 0, 0, 1};

    glEnable(0x1234);
    glPointSize(-1);
    CHECK(glGetError() == SGL_INVALID_ENUM && glGetError() == GL_NO_ERROR,
          "the first error is kept until glGetError, then cleared");
    glBegin(0x77);
    CHECK(glGetError() == SGL_INVALID_ENUM, "glBegin of an unknown mode: GL_INVALID_ENUM");
    glEnd();
    CHECK(glGetError() == SGL_INVALID_OPERATION, "glEnd without glBegin: GL_INVALID_OPERATION");
    glBegin(GL_TRIANGLES);
    glEnable(GL_BLEND);
    glBegin(GL_TRIANGLES);
    CHECK(glGetError() == GL_NO_ERROR, "glGetError between glBegin and glEnd returns 0...");
    glMaterialfv(GL_FRONT, GL_DIFFUSE, red);
    glEnd();
    CHECK(glGetError() == SGL_INVALID_OPERATION && !c->blend && c->material[0].diffuse[1] == 0.0f,
          "...state calls there are GL_INVALID_OPERATION and ignored; glMaterial is allowed");
    glClear(0x1);
    CHECK(glGetError() == SGL_INVALID_VALUE, "glClear of an unknown bit: GL_INVALID_VALUE");
    glViewport(0, 0, -1, 10);
    CHECK(glGetError() == SGL_INVALID_VALUE, "a negative viewport: GL_INVALID_VALUE");
    glBlendFunc(GL_SRC_ALPHA, 0x9999);
    CHECK(glGetError() == SGL_INVALID_ENUM, "an unknown blend factor: GL_INVALID_ENUM");
    glPolygonMode(GL_FRONT_AND_BACK, 0x1B00);
    CHECK(glGetError() == SGL_INVALID_ENUM, "polygon mode GL_POINT: not implemented, GL_INVALID_ENUM");
    glMaterialf(GL_FRONT, GL_SHININESS, 200);
    CHECK(glGetError() == SGL_INVALID_VALUE, "shininess 200: GL_INVALID_VALUE");
    glLightfv(GL_LIGHT0 + 8, GL_DIFFUSE, red);
    CHECK(glGetError() == SGL_INVALID_ENUM, "a ninth light: GL_INVALID_ENUM");
    glFrustum(-1, 1, -1, 1, 0, 10);
    CHECK(glGetError() == SGL_INVALID_VALUE, "glFrustum with near 0: GL_INVALID_VALUE");
    glOrtho(0, 0, 0, 1, 0, 1);
    CHECK(glGetError() == SGL_INVALID_VALUE, "glOrtho with left = right: GL_INVALID_VALUE");
    glMatrixMode(0x1702);
    CHECK(glGetError() == SGL_INVALID_ENUM, "the texture matrix: not implemented, GL_INVALID_ENUM");
    glFogi(GL_FOG_COLOR, 1);
    CHECK(glGetError() == SGL_INVALID_ENUM, "glFogi(GL_FOG_COLOR): GL_INVALID_ENUM");
    glVertex3f(1, 2, 3);
    CHECK(glGetError() == GL_NO_ERROR && totals(c).verts == 0, "a vertex outside glBegin/glEnd: ignored, no error");

    /* state that is only kept: light positions in eye space, colour material, stencil */
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(10, 0, 0);
    glLightfv(GL_LIGHT1, GL_POSITION, p);
    CHECK(c->light[1].position[0] == 11.0f && c->light[1].position[3] == 1.0f,
          "a light position is kept in eye space");
    glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
    glEnable(GL_COLOR_MATERIAL);
    glColor4f(0.25f, 0.5f, 0.75f, 1);
    CHECK(c->material[1].diffuse[2] == 0.75f && c->material[0].ambient[0] == 0.25f,
          "GL_COLOR_MATERIAL: the material follows the colour");
    glStencilFunc(GL_GREATER, 1, 1);
    glStencilOp(GL_REPLACE, GL_REPLACE, GL_REPLACE);
    CHECK(c->stencil_func == GL_GREATER && c->stencil_zpass == GL_REPLACE && glGetError() == GL_NO_ERROR,
          "stencil state kept");

    /* glReadPixels: zeros, rows of 9 bytes 4-aligned */
    memset(buf, 0xAA, sizeof(buf));
    glReadPixels(0, 0, 3, 2, GL_RGB, GL_UNSIGNED_BYTE, buf);
    CHECK(buf[0] == 0 && buf[8] == 0 && buf[9] == 0xAA && buf[11] == 0xAA && buf[12] == 0 && buf[20] == 0 &&
              buf[21] == 0xAA,
          "glReadPixels: black, rows 4-aligned, padding untouched");

    /* no current context: calls do nothing */
    softgl_make_current(NULL);
    glEnable(GL_BLEND);
    glBegin(GL_TRIANGLES);
    glVertex2f(0, 0);
    glEnd();
    CHECK(glGetError() == GL_NO_ERROR && !c->blend, "without a current context every call does nothing");
    softgl_make_current(c);
    softgl_destroy(c);
    CHECK(softgl_current() == NULL, "destroying the current context leaves none current");
}

int main(void)
{
    test_matrices();
    test_stacks();
    test_get_roundtrip();
    test_assembly();
    test_area_and_clipping();
    test_near_plane();
    test_culling();
    test_draw_elements();
    test_window_space();
    test_small_things();
    test_state_keys();
    test_textures();
    test_errors();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
