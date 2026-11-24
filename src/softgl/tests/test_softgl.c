/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * softgl's unit tests: matrices against values worked out by hand, the matrix stacks and their errors, glGetFloatv
 * round trips, primitive assembly for every mode, clipping and the pixel area counted, near-plane clipping against
 * an independent ray-cast count, culling and glPolygonMode, glDrawElements, the window-space conventions handed to
 * the back end, textures, and errors; every specialised span function against the generic one on random spans; the
 * vertex stage's two paths (glDrawElements' and immediate mode's) against each other.
 * Prints one line per check; exits with 1 if any fails.
 *
 * Build and run: see this folder's CMakeLists.txt.
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sgl_raster.h"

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

/* ---- a back end that keeps what it is handed, then draws it --------------------------------------------------- */

typedef struct capture {
    sgl_backend base;
    sgl_backend *inner;
    int ntri, nline, npoint;
    sgl_vertex tri[16][3], line[16][2], point[16];
    sgl_draw_state st;
} capture;

static int cap_prepare(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *a, const sgl_vertex *b,
                       const sgl_vertex *c)
{
    capture *k = (capture *) be;
    return k->inner->prepare(k->inner, st, a, b, c);
}

static void cap_draw(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *a, const sgl_vertex *b,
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
    k->inner->draw(k->inner, st, a, b, c);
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
    k->base.prepare = cap_prepare;
    k->base.draw = cap_draw;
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
            double a0 = 6.2831853 * k / n, a1 = 6.2831853 * k1 / n;
            glVertex2f(120.37f, 119.81f);
            glVertex2f((float) (120 + 100.3 * cos(a0)), (float) (120 + 100.3 * sin(a0)));
            glVertex2f((float) (120 + 100.3 * cos(a1)), (float) (120 + 100.3 * sin(a1)));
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
    CHECK(!t->constant && t->level[0].rgb565 && t->level[0].rgb565[2] == SGL_RGB565(99, 99, 7),
          "texels of different colours: not constant; the level's RGB565 copy truncated from them");

    glBindTexture(GL_TEXTURE_2D, names[1]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, half);
    CHECK(c->tex_bound->has_alpha, "an RGBA texel with alpha 128: the texture has alpha");
    CHECK(!c->tex_bound->level[0].rgb565, "a level with alpha: no RGB565 copy");
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, half);
    CHECK(!c->tex_bound->has_alpha && c->tex_bound->level[0].texels[3] == 255,
          "the same texel into an RGB texture: alpha dropped");
    CHECK(c->tex_bound->constant && c->tex_bound->constant_texel == (10u | 20u << 8 | 30u << 16 | 255u << 24) &&
              c->tex_bound->level[0].rgb565 && c->tex_bound->level[0].rgb565[0] == SGL_RGB565(10, 20, 30),
          "one texel: constant, the texel packed red first; an RGB565 copy again");

    glBindTexture(GL_TEXTURE_2D, names[2]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, mip4);
    CHECK(!sgl_texture_complete(c->tex_bound), "level 0 alone under the default mipmap filter: incomplete");
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, mip2);
    glTexImage2D(GL_TEXTURE_2D, 2, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, mip1);
    CHECK(sgl_texture_complete(c->tex_bound), "levels 4, 2 and 1: complete");
    CHECK(c->tex_bound->has_alpha, "levels with alpha 0: has alpha");
    CHECK(c->tex_bound->constant && c->tex_bound->constant_texel == 0,
          "every level transparent black: the texture is constant");
    {
        static const unsigned char grey[4] = {9, 9, 9, 255};
        glTexImage2D(GL_TEXTURE_2D, 2, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, grey);
        CHECK(c->tex_bound->level[2].constant && !c->tex_bound->constant,
              "one level of another colour: each level constant, the texture not");
    }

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

/* ---- drawing --------------------------------------------------------------------------------------------------- */

/* An 8-bit value as the RGB565 buffer keeps it: 5 or 6 bits, read back by bit replication */
static int q5(int v)
{
    return ((v >> 3) << 3) | (v >> 5);
}

static int q6(int v)
{
    return ((v >> 2) << 2) | (v >> 6);
}

/* x / 255 rounded, the rasteriser's rule, worked out independently */
static int round255(int x)
{
    return (2 * x + 255) / 510;
}

/* Pixel (x, y) as glReadPixels gives it, y from the bottom */
static void read_px(int x, int y, unsigned char *rgb)
{
    unsigned char b[4];
    glReadPixels(x, y, 1, 1, GL_RGB, GL_UNSIGNED_BYTE, b);
    rgb[0] = b[0];
    rgb[1] = b[1];
    rgb[2] = b[2];
}

static int px_is(int x, int y, int r, int g, int b)
{
    unsigned char c[3];
    read_px(x, y, c);
    return c[0] == q5(r) && c[1] == q6(g) && c[2] == q5(b);
}

/* A deterministic sequence for jittered meshes */
static unsigned lcg_state = 12345u;
static float jitter(void)
{
    lcg_state = lcg_state * 1103515245u + 12345u;
    return (float) ((lcg_state >> 16) & 0x7FFF) / 32768.0f;
}

/* Every pixel of the viewport's colour with additive drawing of 32 per pass: how many were touched once, more than
   once, and not at all */
static void coverage(int w, int h, int *once, int *more, int *none)
{
    static unsigned char buf[64 * 64 * 4];
    int i;
    *once = *more = *none = 0;
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, buf);
    for (i = 0; i < w * h; i++) {
        int v = buf[3 * i];
        if (v == 0)
            ++*none;
        else if (v == q5(32))
            ++*once;
        else
            ++*more;
    }
}

static void test_fill_rule(void)
{
    softgl_context *c = new_ctx(64, 64);
    float vx[9][9], vy[9][9];
    int i, j, once, more, none;
    ortho_pixels(64, 64);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glColor3f(32.0f / 255.0f, 32.0f / 255.0f, 32.0f / 255.0f);

    glClear(GL_COLOR_BUFFER_BIT);
    quad_ccw(0, 0, 64, 64);
    coverage(64, 64, &once, &more, &none);
    CHECK(once == 4096 && more == 0 && none == 0, "a quad over the viewport: each of 4096 pixels written once");

    /* a mesh of jittered vertices, some on pixel centres and pixel edges, diagonals both ways */
    for (i = 0; i <= 8; i++) {
        for (j = 0; j <= 8; j++) {
            float x = (float) (j * 8), y = (float) (i * 8);
            if (j > 0 && j < 8)
                x += (i + j) % 3 == 0 ? 0.5f : (i + j) % 3 == 1 ? 0.0f : 3.0f * jitter() - 1.5f;
            if (i > 0 && i < 8)
                y += (i * j) % 4 == 0 ? 0.5f : 3.0f * jitter() - 1.5f;
            vx[i][j] = x;
            vy[i][j] = y;
        }
    }
    glClear(GL_COLOR_BUFFER_BIT);
    glBegin(GL_TRIANGLES);
#define MESH(a, b) glVertex2f(vx[a][b], vy[a][b])
    for (i = 0; i < 8; i++) {
        for (j = 0; j < 8; j++) {
            if ((i + j) & 1) {
                MESH(i, j); MESH(i, j + 1); MESH(i + 1, j + 1);
                MESH(i, j); MESH(i + 1, j + 1); MESH(i + 1, j);
            } else {
                MESH(i, j); MESH(i, j + 1); MESH(i + 1, j);
                MESH(i, j + 1); MESH(i + 1, j + 1); MESH(i + 1, j);
            }
        }
    }
#undef MESH
    glEnd();
    coverage(64, 64, &once, &more, &none);
    CHECK(once == 4096 && more == 0 && none == 0,
          "128 jittered triangles sharing edges: every pixel once (%d once, %d more, %d none)", once, more, none);

    /* a fan round a point off the pixel grid, out past the viewport on every side */
    glClear(GL_COLOR_BUFFER_BIT);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(31.3f, 33.7f);
    for (i = 0; i <= 24; i++) {
        double a = 6.283185307179586 * (i % 24) / 24.0;
        glVertex2f((float) (31.3 + 60.0 * cos(a)), (float) (33.7 + 60.0 * sin(a)));
    }
    glEnd();
    coverage(64, 64, &once, &more, &none);
    CHECK(once == 4096 && more == 0 && none == 0,
          "a fan of 24 clipped triangles over the viewport: every pixel once (%d once, %d more, %d none)", once, more,
          none);
    softgl_destroy(c);
}

static void test_depth(void)
{
    softgl_context *c = new_ctx(16, 16);
    ortho_pixels(16, 16); /* glOrtho's near -1 and far 1: depth = (1 - z) / 2 */
    glEnable(GL_DEPTH_TEST);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

#define QUAD_Z(z)                                                                                                    \
    glBegin(GL_QUADS);                                                                                               \
    glVertex3f(0, 0, z);                                                                                             \
    glVertex3f(16, 0, z);                                                                                            \
    glVertex3f(16, 16, z);                                                                                           \
    glVertex3f(0, 16, z);                                                                                            \
    glEnd()
    glColor3f(1, 0, 0);
    QUAD_Z(0.0f);
    CHECK(px_is(8, 8, 255, 0, 0), "a quad over the cleared depth buffer is drawn");
    glColor3f(0, 1, 0);
    QUAD_Z(-0.5f);
    CHECK(px_is(8, 8, 255, 0, 0), "one behind it is not");
    QUAD_Z(0.0f);
    CHECK(px_is(8, 8, 255, 0, 0), "one at the same depth is not: the test is 'less'");
    glColor3f(0, 0, 1);
    QUAD_Z(0.5f);
    CHECK(px_is(8, 8, 0, 0, 255), "one in front is");
    glDepthMask(GL_FALSE);
    glColor3f(1, 1, 1);
    QUAD_Z(0.6f);
    CHECK(px_is(8, 8, 255, 255, 255), "with the depth mask off it is drawn...");
    glDepthMask(GL_TRUE);
    glColor3f(1, 1, 0);
    QUAD_Z(0.55f);
    CHECK(px_is(8, 8, 255, 255, 0), "...and the depth it would have written is not there");
    glDisable(GL_DEPTH_TEST);
    glColor3f(0, 1, 1);
    QUAD_Z(-0.9f);
    CHECK(px_is(8, 8, 0, 255, 255), "with the test off a quad far behind is drawn");
    glEnable(GL_DEPTH_TEST);
    glColor3f(1, 0, 1);
    QUAD_Z(0.0f);
    CHECK(px_is(8, 8, 0, 255, 255), "and wrote no depth either: a quad behind the depth left before still fails");
    /* lines test depth too */
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glColor3f(1, 0, 0);
    QUAD_Z(0.0f);
    glColor3f(0, 1, 0);
    glBegin(GL_LINES);
    glVertex3f(0, 4.5f, -0.5f); glVertex3f(16, 4.5f, -0.5f);
    glVertex3f(0, 8.5f, 0.5f); glVertex3f(16, 8.5f, 0.5f);
    glEnd();
    CHECK(px_is(8, 4, 255, 0, 0) && px_is(8, 8, 0, 255, 0), "a line behind the quad is hidden, one in front shows");

    /* polygon offset: the same plane drawn again, pushed back or pulled forward */
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glColor3f(1, 0, 0);
    QUAD_Z(0.0f);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1, 1);
    glColor3f(0, 1, 0);
    QUAD_Z(0.0f);
    CHECK(px_is(8, 8, 255, 0, 0), "glPolygonOffset(1, 1): the same plane again is pushed back and hidden");
    glPolygonOffset(-1, -1);
    glColor3f(0, 0, 1);
    QUAD_Z(0.0f);
    CHECK(px_is(8, 8, 0, 0, 255), "glPolygonOffset(-1, -1): pulled forward, it shows");
    glDisable(GL_POLYGON_OFFSET_FILL);
#undef QUAD_Z
    softgl_destroy(c);
}

static void test_blend(void)
{
    static const struct {
        GLenum src, dst;
        const char *name;
    } pairs[] = {
        {GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, "GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA"},
        {GL_SRC_ALPHA, GL_ONE, "GL_SRC_ALPHA, GL_ONE"},
        {GL_ONE, GL_ONE, "GL_ONE, GL_ONE"},
        {SGL_DST_COLOR, SGL_ZERO, "GL_DST_COLOR, GL_ZERO (the generic path)"},
        {SGL_ZERO, SGL_ONE_MINUS_SRC_COLOR, "GL_ZERO, GL_ONE_MINUS_SRC_COLOR (the generic path)"},
    };
    softgl_context *c = new_ctx(8, 8);
    const int s[4] = {100, 60, 20, 96}; /* the source colour, alpha 96: no sum saturates */
    const int bg[3] = {60, 160, 220};    /* the background as cleared */
    int i, k;
    ortho_pixels(8, 8);
    glEnable(GL_BLEND);
    for (i = 0; i < (int) (sizeof(pairs) / sizeof(pairs[0])); i++) {
        int d[3], e[3];
        d[0] = q5(bg[0]);
        d[1] = q6(bg[1]);
        d[2] = q5(bg[2]);
        for (k = 0; k < 3; k++) {
            int v = 0, sf = 0, df = 0;
            switch (i) {
            case 0: sf = s[3]; df = 255 - s[3]; break;
            case 1: sf = s[3]; df = 255; break;
            case 2: sf = 255; df = 255; break;
            case 3: sf = d[k]; df = 0; break;
            default: sf = 0; df = 255 - s[k]; break;
            }
            /* the rasteriser's rules: each product rounded once over its sum, saturated */
            if (i == 1)
                v = d[k] + round255(s[k] * sf);
            else if (i == 2)
                v = s[k] + d[k];
            else
                v = round255(s[k] * sf + d[k] * df);
            e[k] = v > 255 ? 255 : v;
        }
        glClearColor(bg[0] / 255.0f, bg[1] / 255.0f, bg[2] / 255.0f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glBlendFunc(pairs[i].src, pairs[i].dst);
        glColor4f(s[0] / 255.0f, s[1] / 255.0f, s[2] / 255.0f, s[3] / 255.0f);
        quad_ccw(0, 0, 8, 8);
        {
            unsigned char got[3];
            read_px(4, 4, got);
            CHECK(got[0] == q5(e[0]) && got[1] == q6(e[1]) && got[2] == q5(e[2]),
                  "blend %s: %d %d %d, worked out %d %d %d", pairs[i].name, got[0], got[1], got[2], q5(e[0]),
                  q6(e[1]), q5(e[2]));
        }
    }
    /* an opaque fragment through GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA: the source exactly */
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glClearColor(1, 1, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor4f(10 / 255.0f, 20 / 255.0f, 30 / 255.0f, 1);
    quad_ccw(0, 0, 8, 8);
    CHECK(px_is(4, 4, 10, 20, 30), "an opaque fragment blended by its alpha: the fragment as it is");
    softgl_destroy(c);
}

/* A texture of w x h texels where texel (x, y) is red x * rs, green y * gs */
static void coded_texture(int w, int h, int rs, int gs, GLenum filter, GLenum wrap)
{
    static unsigned char texels[64 * 64 * 4];
    int x, y;
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            unsigned char *p = texels + 4 * (y * w + x);
            p[0] = (unsigned char) (x * rs);
            p[1] = (unsigned char) (y * gs);
            p[2] = 128;
            p[3] = 255;
        }
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (GLint) filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (GLint) filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint) wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLint) wrap);
}

static void textured_quad(float x0, float y0, float x1, float y1, float s0, float t0, float s1, float t1)
{
    glBegin(GL_QUADS);
    glTexCoord2f(s0, t0); glVertex2f(x0, y0);
    glTexCoord2f(s1, t0); glVertex2f(x1, y0);
    glTexCoord2f(s1, t1); glVertex2f(x1, y1);
    glTexCoord2f(s0, t1); glVertex2f(x0, y1);
    glEnd();
}

static void test_sampling(void)
{
    softgl_context *c = new_ctx(16, 16);
    GLuint tex;
    int x, y, ok;
    ortho_pixels(16, 16);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);

    coded_texture(4, 4, 64, 64, GL_NEAREST, GL_REPEAT);
    glClear(GL_COLOR_BUFFER_BIT);
    textured_quad(0, 0, 4, 4, 0, 0, 1, 1);
    for (ok = 1, y = 0; y < 4; y++)
        for (x = 0; x < 4; x++)
            ok &= px_is(x, y, x * 64, y * 64, 128);
    CHECK(ok, "nearest, a texel per pixel: each pixel centre at a texel centre gets that texel (t = 0 the first row)");

    glClear(GL_COLOR_BUFFER_BIT);
    textured_quad(0, 0, 8, 1, -1, 0, 1, 0.25f);
    for (ok = 1, x = 0; x < 8; x++)
        ok &= px_is(x, 0, (x & 3) * 64, 0, 128);
    CHECK(ok, "GL_REPEAT from s = -1 to 1: the texture twice");

    coded_texture(4, 4, 64, 64, GL_NEAREST, GL_CLAMP_TO_EDGE);
    glClear(GL_COLOR_BUFFER_BIT);
    textured_quad(0, 0, 8, 1, -0.5f, 0, 1.5f, 0.25f);
    for (ok = 1, x = 0; x < 8; x++)
        ok &= px_is(x, 0, (x < 2 ? 0 : x > 5 ? 3 : x - 2) * 64, 0, 128);
    CHECK(ok, "GL_CLAMP_TO_EDGE from s = -0.5 to 1.5: the edge texels repeated beyond the edges");

    coded_texture(4, 4, 64, 64, GL_NEAREST, GL_CLAMP);
    glClear(GL_COLOR_BUFFER_BIT);
    textured_quad(0, 0, 8, 1, -0.5f, 0, 1.5f, 0.25f);
    for (ok = 1, x = 0; x < 8; x++)
        ok &= px_is(x, 0, (x < 2 ? 0 : x > 5 ? 3 : x - 2) * 64, 0, 128);
    CHECK(ok, "GL_CLAMP with nearest filtering: as clamping to the edge");

    /* bilinear on a 2 x 1 texture, black and (200, 100, 40), across 8 pixels */
    {
        unsigned char two[8] = {0, 0, 0, 255, 200, 100, 40, 255};
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, two);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glClear(GL_COLOR_BUFFER_BIT);
        textured_quad(0, 0, 8, 1, 0, 0, 1, 1);
        for (ok = 1, x = 0; x < 8; x++) {
            /* the texel coordinate of the pixel's centre, less half a texel, clamped to the two texels */
            double u = (x + 0.5) / 4.0 - 0.5, f = u < 0 ? 0 : u > 1 ? 1 : u;
            unsigned char got[3];
            read_px(x, 0, got);
            ok &= abs(got[0] - q5((int) (200 * f + 0.5))) <= 8 && abs(got[1] - q6((int) (100 * f + 0.5))) <= 4;
        }
        CHECK(ok, "GL_LINEAR: texel centres at +0.5, the edge texel beyond them with GL_CLAMP_TO_EDGE");

        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
        glClear(GL_COLOR_BUFFER_BIT);
        textured_quad(0, 0, 8, 1, 0, 0, 1, 1);
        {
            unsigned char last[3];
            read_px(7, 0, last);
            /* the last pixel: s = 15/16, its footprint 62.5% the last texel and 37.5% the border beyond it, where
               clamping to the edge would give the texel alone */
            CHECK(abs(last[0] - q5(125)) <= 8,
                  "GL_CLAMP with GL_LINEAR: the border (transparent black) blended in at the edge (%d, about %d)",
                  last[0], q5(125));
        }
    }

    /* modulate and decal */
    {
        unsigned char half[4] = {200, 100, 50, 128};
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, half);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glColor4f(100 / 255.0f, 200 / 255.0f, 255 / 255.0f, 1);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        glClear(GL_COLOR_BUFFER_BIT);
        textured_quad(0, 0, 4, 4, 0, 0, 1, 1);
        CHECK(px_is(1, 1, round255(100 * 200), round255(200 * 100), round255(255 * 50)),
              "GL_MODULATE: the vertex colour times the texel");
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_DECAL);
        glClear(GL_COLOR_BUFFER_BIT);
        textured_quad(0, 0, 4, 4, 0, 0, 1, 1);
        CHECK(px_is(1, 1, round255(100 * 127 + 200 * 128), round255(200 * 127 + 100 * 128),
                    round255(255 * 127 + 50 * 128)),
              "GL_DECAL: the texel over the vertex colour by the texel's alpha");
    }
    glDeleteTextures(1, &tex);
    softgl_destroy(c);
}

/* A receding floor textured with coded texels, against the texel each pixel's ray meets */
static void test_perspective(void)
{
    softgl_context *c = new_ctx(64, 64);
    GLuint tex;
    int x, y, inside = 0, exact = 0, near1 = 0;
    glViewport(0, 0, 64, 64);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -1, 1, 1, 10);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    coded_texture(32, 64, 8, 4, GL_NEAREST, GL_REPEAT);
    glClear(GL_COLOR_BUFFER_BIT);
    /* the floor y = -1 from z = -1.5 to -9, x from -10 to 10: s across, t along */
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex3f(-10, -1, -9);
    glTexCoord2f(0, 1); glVertex3f(-10, -1, -1.5f);
    glTexCoord2f(1, 1); glVertex3f(10, -1, -1.5f);
    glTexCoord2f(1, 0); glVertex3f(10, -1, -9);
    glEnd();
    for (y = 0; y < 64; y++) {
        for (x = 0; x < 64; x++) {
            double nx = (x + 0.5) / 32.0 - 1.0, ny = (y + 0.5) / 32.0 - 1.0, X, Z, s, t;
            int ex, ey, gx, gy;
            unsigned char got[3];
            if (ny >= 0.0)
                continue;
            X = -nx / ny;
            Z = 1.0 / ny;
            if (Z > -1.5 || Z < -9.0 || X < -10.0 || X > 10.0)
                continue;
            /* keep away from the quad's own edges, where coverage and not sampling decides */
            if (Z > -1.6 || Z < -8.9 || X < -9.9 || X > 9.9)
                continue;
            s = (X + 10.0) / 20.0;
            t = (Z + 9.0) / 7.5;
            ex = (int) floor(s * 32.0);
            ey = (int) floor(t * 64.0);
            read_px(x, y, got);
            gx = got[0] >> 3;
            gy = got[1] >> 2;
            inside++;
            exact += gx == ex && gy == ey;
            near1 += abs(gx - ex) <= 1 && abs(gy - ey) <= 1;
        }
    }
    CHECK(inside > 500 && near1 == inside && exact * 10 >= inside * 9,
          "a receding floor: of %d pixels, %d sample the texel their ray meets, all within one", inside, exact);
    glDeleteTextures(1, &tex);

    /* A wall at an angle, from (-2, -2) to (2, -4) in x and z, red from 255 at its near end to 0 at its far end:
       along a row the wall's parameter is u = (nx + 1) / (2 - nx) for the pixel's x in -1..1, the red 255 (1 - u).
       Interpolated linearly across the screen it would be off by up to 42; the divide every 8 pixels leaves about 4
       (565 truncation adds up to 7) */
    {
        int worst = 0, checked = 0, persp_vs_linear = 0;
        glDisable(GL_TEXTURE_2D);
        glShadeModel(GL_SMOOTH);
        glClear(GL_COLOR_BUFFER_BIT);
        glBegin(GL_QUADS);
        glColor3f(1, 0, 0); glVertex3f(-2, -1, -2);
        glColor3f(0, 0, 0); glVertex3f(2, -1, -4);
        glColor3f(0, 0, 0); glVertex3f(2, 1, -4);
        glColor3f(1, 0, 0); glVertex3f(-2, 1, -2);
        glEnd();
        for (y = 26; y < 38; y++) {
            for (x = 0; x < 64; x++) {
                double nx = (x + 0.5) / 32.0 - 1.0, u = (nx + 1.0) / (2.0 - nx);
                double want = 255.0 * (1.0 - u), linear = 255.0 * (1.0 - (nx + 1.0) / 1.5);
                unsigned char got[3];
                int d;
                if (nx < -0.95 || nx > 0.45)
                    continue;
                read_px(x, y, got);
                d = abs(got[0] - q5((int) (want + 0.5)));
                worst = d > worst ? d : worst;
                checked++;
                if (fabs(want - linear) > (double) persp_vs_linear)
                    persp_vs_linear = (int) fabs(want - linear);
            }
        }
        CHECK(checked > 400 && worst <= 11 && persp_vs_linear > 30,
              "colour along a wall at an angle: perspective correct within %d of 255 at %d pixels (linear "
              "interpolation would be %d off)", worst, checked, persp_vs_linear);
    }
    softgl_destroy(c);
}

/* The colour lighting gives a triangle's first vertex, from the capturing back end */
static float lit_red(capture *k)
{
    return k->ntri ? k->tri[k->ntri - 1][0].r : -1.0f;
}

static void lit_triangle(float nz, int ccw)
{
    float n[3] = {0.0f, 0.0f, 1.0f};
    n[2] = nz;
    glNormal3fv(n);
    glBegin(GL_TRIANGLES);
    glVertex3f(1, 0, -3);
    if (ccw) {
        glVertex3f(2, 0, -3);
        glVertex3f(1, 1, -3);
    } else {
        glVertex3f(1, 1, -3);
        glVertex3f(2, 0, -3);
    }
    glEnd();
}

static void test_lighting(void)
{
    softgl_context *c = new_ctx(64, 64);
    capture k;
    float pos[4], col[4], amb[4] = {0.2f, 0.2f, 0.2f, 1.0f};
    double e;
    capture_install(&k, c);
    glViewport(0, 0, 64, 64);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(-4, 4, -4, 4, 1, 10);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);

    /* the defaults: light 0 white along +z, material ambient 0.2, diffuse 0.8, the model's ambient 0.2 */
    lit_triangle(1.0f, 1);
    e = 0.2 * 0.2 + 1.0 * 0.8;
    CHECK(fabs(lit_red(&k) - e * 255.0) < 0.05, "directional light head on: 0.2 x 0.2 + 0.8 = %.4f (%.2f)", e,
          lit_red(&k) / 255.0);

    pos[0] = 0; pos[1] = 1; pos[2] = 1; pos[3] = 0;
    glLightfv(GL_LIGHT0, GL_POSITION, pos);
    lit_triangle(1.0f, 1);
    e = 0.04 + 0.8 * sqrt(0.5);
    CHECK(fabs(lit_red(&k) - e * 255.0) < 0.05, "directional light at 45 degrees: 0.04 + 0.8 cos 45 = %.4f", e);

    col[0] = col[1] = col[2] = 1.0f;
    col[3] = 1.0f;
    glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, col);
    glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, 4);
    col[0] = col[1] = col[2] = 0.25f;
    glLightfv(GL_LIGHT0, GL_SPECULAR, col);
    lit_triangle(1.0f, 1);
    /* the half vector between the light (0, .707, .707) and the eye (0, 0, 1): (0, .3827, .9239) */
    e = 0.04 + 0.8 * sqrt(0.5) + 0.25 * pow(0.92387953251128674, 4.0);
    CHECK(fabs(lit_red(&k) - e * 255.0) < 0.1, "with specular, shininess 4: %.4f", e);
    col[0] = col[1] = col[2] = 0.0f;
    glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, col);

    /* a positional light 2 above the eye-space origin; the vertex at (1, 0, -3): towards the light (-1, 0, 5) */
    pos[0] = 0; pos[1] = 0; pos[2] = 2; pos[3] = 1;
    glLightfv(GL_LIGHT0, GL_POSITION, pos);
    lit_triangle(1.0f, 1);
    e = 0.04 + 0.8 * 5.0 / sqrt(26.0);
    CHECK(fabs(lit_red(&k) - e * 255.0) < 0.05, "positional light: 0.04 + 0.8 x 5 / sqrt(26) = %.4f", e);

    /* placed through the modelview matrix of the moment it is set */
    glPushMatrix();
    glTranslatef(1, 0, 0);
    pos[0] = 0; pos[1] = 0; pos[2] = 2; pos[3] = 1;
    glLightfv(GL_LIGHT0, GL_POSITION, pos);
    glPopMatrix();
    lit_triangle(1.0f, 1);
    e = 0.04 + 0.8 * 5.0 / 5.0;
    CHECK(fabs(lit_red(&k) - e * 255.0) < 0.05, "a light set under a translation stays where it was put: %.4f", e);
    pos[0] = 0; pos[1] = 0; pos[2] = 1; pos[3] = 0;
    glLightfv(GL_LIGHT0, GL_POSITION, pos);

    /* the back of a triangle: one-sided lighting lights it as the front, two-sided with the normal turned round */
    lit_triangle(1.0f, 0);
    CHECK(fabs(lit_red(&k) - 0.84 * 255.0) < 0.05, "one-sided: a back face lit as the front");
    glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, 1);
    lit_triangle(1.0f, 0);
    CHECK(fabs(lit_red(&k) - 0.04 * 255.0) < 0.05, "two-sided: a back face facing away from the light, ambient only");
    glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, 0);

    /* normals through the inverse transpose: scaled by 2 they shrink to half, unless GL_NORMALIZE */
    glPushMatrix();
    glScalef(2, 2, 2);
    glBegin(GL_TRIANGLES);
    glNormal3fv(pos);
    glVertex3f(0.5f, 0, -1.5f);
    glVertex3f(1, 0, -1.5f);
    glVertex3f(0.5f, 0.5f, -1.5f);
    glEnd();
    CHECK(fabs(lit_red(&k) - (0.04 + 0.4) * 255.0) < 0.05, "scaled by 2 without GL_NORMALIZE: the normal at half");
    glEnable(GL_NORMALIZE);
    glBegin(GL_TRIANGLES);
    glVertex3f(0.5f, 0, -1.5f);
    glVertex3f(1, 0, -1.5f);
    glVertex3f(0.5f, 0.5f, -1.5f);
    glEnd();
    CHECK(fabs(lit_red(&k) - 0.84 * 255.0) < 0.05, "with GL_NORMALIZE: a unit normal again");
    glDisable(GL_NORMALIZE);
    glPopMatrix();

    /* colour material: ambient and diffuse from the vertex colour */
    glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
    glEnable(GL_COLOR_MATERIAL);
    glColor3f(0.5f, 0.25f, 1.0f);
    lit_triangle(1.0f, 1);
    CHECK(fabs(k.tri[k.ntri - 1][0].r - 0.6 * 255.0) < 0.05 && fabs(k.tri[k.ntri - 1][0].g - 0.3 * 255.0) < 0.05 &&
              k.tri[k.ntri - 1][0].b == 255.0f,
          "GL_COLOR_MATERIAL: 0.2 x colour + colour, clamped");
    glDisable(GL_COLOR_MATERIAL);

    /* the light model's ambient and the light's own ambient */
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, amb);
    amb[0] = amb[1] = amb[2] = 0.5f;
    glLightfv(GL_LIGHT0, GL_AMBIENT, amb);
    col[0] = col[1] = col[2] = 0.5f;
    glMaterialfv(GL_FRONT, GL_AMBIENT, col);
    lit_triangle(1.0f, 1);
    CHECK(fabs(lit_red(&k) - (0.2 * 0.5 + 0.5 * 0.5 + 1.0 * 0.5) * 255.0) < 0.05,
          "ambient light, and the material the colour material left: 0.1 + 0.25 + 0.5 (its diffuse the colour's)");
    capture_remove(&k, c);
    softgl_destroy(c);
}

static void test_read_pixels(void)
{
    softgl_context *c = new_ctx(4, 3);
    unsigned char buf[3 * 4 * 4];
    ortho_pixels(4, 3);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor3f(132 / 255.0f, 130 / 255.0f, 8 / 255.0f); /* values RGB565 keeps exactly */
    quad_ccw(0, 2, 4, 3); /* the top row */
    glColor3f(0, 0, 1);
    quad_ccw(3, 0, 4, 1); /* the bottom right pixel */
    memset(buf, 0xAA, sizeof(buf));
    glReadPixels(0, 0, 4, 3, GL_RGBA, GL_UNSIGNED_BYTE, buf);
    CHECK(buf[0] == 0 && buf[3] == 255 && buf[12] == 0 && buf[14] == 255 && buf[32] == 132 && buf[33] == 130 &&
              buf[34] == 8 && buf[47] == 255,
          "glReadPixels GL_RGBA: rows from the bottom up, the drawn colours exact, alpha 255");
    glPixelStorei(SGL_PACK_ALIGNMENT, 4);
    memset(buf, 0xAA, sizeof(buf));
    glReadPixels(1, 0, 3, 2, GL_RGB, GL_UNSIGNED_BYTE, buf);
    CHECK(buf[6] == 0 && buf[8] == 255 && buf[9] == 0xAA && buf[12] == 0 && buf[20] == 0 && buf[21] == 0xAA,
          "glReadPixels GL_RGB of 3 pixels at x 1: rows 12 bytes apart, the blue pixel last in the first");
    softgl_destroy(c);
}

/* ---- span functions -------------------------------------------------------------------------------------------- */

static uint32_t span_rng = 2463534242u;

static uint32_t rnd(void)
{
    span_rng ^= span_rng << 13;
    span_rng ^= span_rng >> 17;
    span_rng ^= span_rng << 5;
    return span_rng;
}

/* lo..hi, both included */
static int rnd_in(int lo, int hi)
{
    return lo + (int) (rnd() % (uint32_t) (hi - lo + 1));
}

static float rnd_f(float lo, float hi)
{
    return lo + (hi - lo) * (float) (rnd() >> 8) / 16777216.0f;
}

/* A case's texture: none, opaque, with alpha (0, 255 and between), all one colour */
enum { TEX_NONE, TEX_OPAQUE, TEX_ALPHA, TEX_CONST };
/* Its colour: stepped, flat, flat white, perspective correct */
enum { COL_SMOOTH, COL_FLAT, COL_WHITE, COL_PERSP };

typedef struct span_case {
    const char *want; /* the function sgl_span_choose() should choose */
    int tex, env, linear, wrap_s, wrap_t;
    int blend, bsrc, bdst, opaque;
    int depth_test, depth_write;
    int colour;
} span_case;

/* Each kind of pipe a specialised span function serves (and one it does not), set up as the rasteriser sets it up:
   the function chosen, and 400 random spans through it (what it does not read spoilt) and through the generic
   function, compared to the bit */
static void test_span_functions(void)
{
    static const span_case cases[] = {
        {"fill", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_NONE, 0, 0, 1, 0, 0, COL_FLAT},
        {"fill", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_ALPHA, 0, 0, 1, 0, 0, COL_FLAT},
        {"fill", TEX_CONST, SGL_ENV_MODULATE, 0, SGL_WRAP_EDGE, SGL_WRAP_EDGE, SGL_BLEND_NONE, 0, 0, 1, 0, 0,
         COL_WHITE},
        {"fill", TEX_CONST, SGL_ENV_MODULATE, 1, SGL_WRAP_REPEAT, SGL_WRAP_EDGE, SGL_BLEND_NONE, 0, 0, 1, 0, 0,
         COL_FLAT},
        {"fill_z", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_NONE, 0, 0, 1, 1, 0, COL_FLAT},
        {"fill_zw", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_NONE, 0, 0, 1, 1, 1, COL_FLAT},
        {"fill_zw", TEX_CONST, SGL_ENV_DECAL, 0, SGL_WRAP_BORDER, SGL_WRAP_BORDER, SGL_BLEND_NONE, 0, 0, 1, 1, 1,
         COL_FLAT},
        {"blend", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_ALPHA, 0, 0, 0, 0, 0, COL_FLAT},
        {"blend", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_ADD_ALPHA, 0, 0, 0, 0, 0, COL_FLAT},
        {"blend_z", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_ADD, 0, 0, 0, 1, 0, COL_FLAT},
        {"blend_z", TEX_CONST, SGL_ENV_MODULATE, 0, SGL_WRAP_REPEAT, SGL_WRAP_REPEAT, SGL_BLEND_ALPHA, 0, 0, 0, 1, 0,
         COL_FLAT},
        {"blend_zw", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_ALPHA, 0, 0, 0, 1, 1, COL_FLAT},
        {"blend_zw", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_GENERIC, SGL_BF_DST_COLOR, SGL_BF_ONE_MINUS_SRC_ALPHA, 0,
         1, 1, COL_FLAT},
        {"copy_repeat", TEX_OPAQUE, SGL_ENV_MODULATE, 0, SGL_WRAP_REPEAT, SGL_WRAP_REPEAT, SGL_BLEND_ALPHA, 0, 0, 1, 0,
         0, COL_WHITE},
        {"copy_repeat_z", TEX_OPAQUE, SGL_ENV_REPLACE, 0, SGL_WRAP_REPEAT, SGL_WRAP_REPEAT, SGL_BLEND_NONE, 0, 0, 1, 1,
         0, COL_SMOOTH},
        {"copy_repeat_zw", TEX_OPAQUE, SGL_ENV_DECAL, 0, SGL_WRAP_REPEAT, SGL_WRAP_REPEAT, SGL_BLEND_NONE, 0, 0, 1, 1,
         1, COL_PERSP},
        {"copy", TEX_OPAQUE, SGL_ENV_REPLACE, 0, SGL_WRAP_EDGE, SGL_WRAP_BORDER, SGL_BLEND_NONE, 0, 0, 1, 0, 0,
         COL_SMOOTH},
        {"copy_z", TEX_OPAQUE, SGL_ENV_MODULATE, 0, SGL_WRAP_REPEAT, SGL_WRAP_EDGE, SGL_BLEND_NONE, 0, 0, 1, 1, 0,
         COL_WHITE},
        {"copy_zw", TEX_OPAQUE, SGL_ENV_MODULATE, 0, SGL_WRAP_REPEAT, SGL_WRAP_EDGE, SGL_BLEND_ALPHA, 0, 0, 1, 1, 1,
         COL_WHITE},
        {"decal", TEX_ALPHA, SGL_ENV_DECAL, 0, SGL_WRAP_REPEAT, SGL_WRAP_EDGE, SGL_BLEND_NONE, 0, 0, 1, 0, 0,
         COL_SMOOTH},
        {"decal_z", TEX_ALPHA, SGL_ENV_DECAL, 0, SGL_WRAP_EDGE, SGL_WRAP_REPEAT, SGL_BLEND_NONE, 0, 0, 1, 1, 0,
         COL_PERSP},
        {"decal_zw", TEX_ALPHA, SGL_ENV_DECAL, 0, SGL_WRAP_REPEAT, SGL_WRAP_EDGE, SGL_BLEND_NONE, 0, 0, 1, 1, 1,
         COL_FLAT},
        {"decal_zw", TEX_ALPHA, SGL_ENV_DECAL, 0, SGL_WRAP_REPEAT, SGL_WRAP_EDGE, SGL_BLEND_NONE, 0, 0, 1, 1, 1,
         COL_PERSP},
        {"modulate_blend", TEX_ALPHA, SGL_ENV_MODULATE, 1, SGL_WRAP_BORDER, SGL_WRAP_BORDER, SGL_BLEND_ALPHA, 0, 0, 0,
         0, 0, COL_FLAT},
        {"modulate_blend", TEX_ALPHA, SGL_ENV_MODULATE, 0, SGL_WRAP_REPEAT, SGL_WRAP_EDGE, SGL_BLEND_ALPHA, 0, 0, 0, 0,
         0, COL_FLAT},
        {"modulate_blend_z", TEX_ALPHA, SGL_ENV_MODULATE, 0, SGL_WRAP_REPEAT, SGL_WRAP_EDGE, SGL_BLEND_ALPHA, 0, 0, 0,
         1, 0, COL_FLAT},
        {"modulate_blend_zw", TEX_ALPHA, SGL_ENV_MODULATE, 1, SGL_WRAP_REPEAT, SGL_WRAP_REPEAT, SGL_BLEND_ALPHA, 0, 0,
         0, 1, 1, COL_FLAT},
        {"smooth_depth", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_NONE, 0, 0, 1, 1, 1, COL_SMOOTH},
        {"smooth_persp_depth", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_ALPHA, 0, 0, 1, 1, 1, COL_PERSP},
        {"smooth_blend", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_ALPHA, 0, 0, 0, 0, 0, COL_SMOOTH},
        {"smooth_blend_z", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_ADD_ALPHA, 0, 0, 0, 1, 0, COL_SMOOTH},
        {"smooth_blend_zw", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_GENERIC, SGL_BF_SRC_ALPHA_SATURATE, SGL_BF_ONE,
         0, 1, 1, COL_SMOOTH},
        {"generic", TEX_OPAQUE, SGL_ENV_MODULATE, 1, SGL_WRAP_REPEAT, SGL_WRAP_REPEAT, SGL_BLEND_NONE, 0, 0, 1, 0, 0,
         COL_WHITE},
        {"generic", TEX_NONE, SGL_ENV_NONE, 0, 0, 0, SGL_BLEND_ALPHA, 0, 0, 0, 1, 1, COL_PERSP},
    };
    static unsigned char tex8[16 * 8 * 4];
    static uint16_t tex565[16 * 8];
    uint16_t col0[64], dep0[64], col1[64], dep1[64];
    int ci, k;
    int mul_ok = 1;
    for (k = 0; k < 256; k++)
        mul_ok &= round255(255 * k) == k;
    CHECK(mul_ok, "255 times a channel, divided by 255 and rounded: the channel (modulating by white leaves a texel)");

    for (ci = 0; ci < (int) (sizeof(cases) / sizeof(cases[0])); ci++) {
        const span_case *sc = &cases[ci];
        const uint32_t one = rnd() | 0xFF000000u;
        int32_t flat_c[4];
        sgl_pipe p;
        sgl_span_fn fn;
        int t, bad = 0;
        for (t = 0; t < 16 * 8; t++) {
            const uint32_t v = sc->tex == TEX_CONST ? one : rnd();
            unsigned char *q = tex8 + t * 4;
            q[0] = (unsigned char) v;
            q[1] = (unsigned char) (v >> 8);
            q[2] = (unsigned char) (v >> 16);
            q[3] = sc->tex != TEX_ALPHA ? 255 : t % 3 == 0 ? 0 : t % 3 == 1 ? 255 : (unsigned char) (v >> 24);
            tex565[t] = SGL_RGB565(q[0], q[1], q[2]);
        }
        memset(&p, 0, sizeof(p));
        p.depth_test = sc->depth_test;
        p.depth_write = sc->depth_write;
        p.blend = sc->blend;
        p.bsrc = sc->bsrc;
        p.bdst = sc->bdst;
        p.env = sc->tex == TEX_NONE ? SGL_ENV_NONE : sc->env;
        p.tex_rgba = 1;
        p.fog = SGL_FOG_NONE;
        p.wrap_s = sc->wrap_s;
        p.wrap_t = sc->wrap_t;
        p.nearest = !sc->linear;
        p.tex_alpha = sc->tex == TEX_ALPHA;
        p.tex_const = sc->tex == TEX_CONST &&
                      (!sc->linear || (sc->wrap_s != SGL_WRAP_BORDER && sc->wrap_t != SGL_WRAP_BORDER));
        p.tex_texel = one;
        p.texels = tex8;
        p.texels565 = sc->tex == TEX_ALPHA ? NULL : tex565;
        p.tw = 16;
        p.th = 8;
        p.linear = sc->linear;
        p.opaque = sc->opaque;
        p.persp = sc->colour == COL_PERSP;
        p.flat = sc->colour == COL_FLAT || sc->colour == COL_WHITE;
        /* a flat colour as the rasteriser hands it: the same c in every span (beyond 0..255 at times), no step */
        for (k = 0; k < 4; k++) {
            int c8;
            flat_c[k] = sc->colour == COL_WHITE && k < 3 ? rnd_in(255 << 16, 300 << 16) : rnd_in(-(3 << 16), 300 << 16);
            c8 = flat_c[k] >> 16;
            p.rgba[k] = c8 < 0 ? 0 : c8 > 255 ? 255 : c8;
        }
        sgl_span_choose(&p);
        fn = p.checked ? p.checked : p.fn;
        for (t = 0; t < 400; t++) {
            sgl_span sp;
            const int n = t % 40 == 0 ? 64 : rnd_in(1, 40);
            int i, a, b;
            memset(&sp, 0, sizeof(sp));
            sp.x = t;
            sp.n = n;
            /* depths round both ends of the range, 24.8 */
            sp.z = rnd_in(-(1 << 20), (1 << 24) + (1 << 20));
            sp.dz = rnd_in(-(1 << 18), 1 << 18);
            sp.iw = rnd_f(0.05f, 2.0f);
            sp.diw = rnd_f(-0.9f, 0.9f) * sp.iw / (float) n;
            for (i = 0; i < 4; i++) {
                const float end = rnd_f(-10.0f, 270.0f) * (sp.iw + sp.diw * (float) n);
                sp.c[i] = p.flat ? flat_c[i] : rnd_in(-(10 << 16), 270 << 16);
                sp.dc[i] = p.flat ? 0 : rnd_in(-(12 << 16), 12 << 16) / n;
                sp.cw[i] = rnd_f(-10.0f, 270.0f) * sp.iw;
                sp.dcw[i] = (end - sp.cw[i]) / (float) n;
            }
            sp.s = rnd_f(-40.0f, 40.0f) * sp.iw;
            sp.ds = rnd_f(-3.0f, 3.0f) * sp.iw;
            sp.t = rnd_f(-20.0f, 20.0f) * sp.iw;
            sp.dt = rnd_f(-3.0f, 3.0f) * sp.iw;
            for (i = 0; i < 64; i++) {
                col0[i] = col1[i] = (uint16_t) rnd();
                dep0[i] = dep1[i] = (uint16_t) rnd();
            }
            sp.color = col0;
            sp.depth = dep0;
            a = sgl_span_generic(&p, &sp);
            /* the specialised function with what it says it does not read spoilt, as the rasteriser leaves it */
            sp.color = col1;
            sp.depth = dep1;
            sgl_span_spoil(&sp, p.reads);
            b = fn(&p, &sp);
            bad += a != b || memcmp(col0, col1, sizeof(col0)) != 0 || memcmp(dep0, dep1, sizeof(dep0)) != 0;
        }
        CHECK(!bad && strcmp(sgl_span_name(&p), sc->want) == 0,
              "span function %s (case %d): %s chosen, %d of 400 random spans unlike the generic function's", sc->want,
              ci, sgl_span_name(&p), bad);
    }
}

/* ---- the vertex stage's two paths --------------------------------------------------------------------------- */

/* A back end that keeps the window-space position of every triangle prepare() is handed, and draws nothing */
typedef struct recorder {
    sgl_backend base;
    sgl_backend *inner;
    int n;
    float v[2400][4];
} recorder;

static int rec_prepare(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *a, const sgl_vertex *b,
                       const sgl_vertex *c)
{
    recorder *r = (recorder *) be;
    const sgl_vertex *t[3];
    int i;
    (void) st;
    t[0] = a;
    t[1] = b;
    t[2] = c;
    for (i = 0; i < 3 && r->n < 2400; i++, r->n++) {
        r->v[r->n][0] = t[i]->x;
        r->v[r->n][1] = t[i]->y;
        r->v[r->n][2] = t[i]->z;
        r->v[r->n][3] = t[i]->iw;
    }
    return 0;
}

static void rec_draw(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *a, const sgl_vertex *b,
                     const sgl_vertex *c)
{
    (void) be, (void) st, (void) a, (void) b, (void) c;
}

static void rec_install(recorder *r, softgl_context *c)
{
    r->base = *c->backend;
    r->base.prepare = rec_prepare;
    r->base.draw = rec_draw;
    r->inner = c->backend;
    r->n = 0;
    c->backend = &r->base;
}

/* A float of one of the kinds the vertex stage meets, or must survive: ordinary values, zeros, very small values
   (denormals among them), very large ones, and powers of two round 2^-50 and 2^50 */
static float any_float(float ordinary)
{
    const int kind = rnd_in(0, 99);
    const float sign = rnd() & 1 ? -1.0f : 1.0f;
    if (kind < 60)
        return rnd_f(-ordinary, ordinary);
    if (kind < 72)
        return sign * 0.0f;
    if (kind < 80)
        return sign * rnd_f(1.0e-20f, 1.0e-15f);
    if (kind < 85)
        return sign * 1.0e-40f;
    if (kind < 90)
        return sign * 1.0e20f;
    if (kind < 95)
        return sign * 0x1p-50f * (rnd() & 2 ? 1.0f : 0.99999994f);
    return sign * 0x1p50f * (rnd() & 2 ? 1.0f : 1.0000001f);
}

/* The same triangles through glDrawElements (its vertices transformed in a loop of their own) and through
   glBegin/glEnd (one vertex at a time): every triangle the back end is handed at the same window-space position, to
   the bit */
static void test_vertex_paths(void)
{
    static recorder rec[2];
    static float pos[300][3];
    static unsigned short idx[300];
    softgl_context *c = new_ctx(64, 64);
    int round, i, same = 1, handed = 0;
    float m[16];
    glViewport(0, 0, 64, 64);
    for (round = 0; round < 40; round++) {
        for (i = 0; i < 16; i++)
            m[i] = round < 10 ? rnd_f(-2.0f, 2.0f) : any_float(2.0f);
        for (i = 0; i < 300; i++) {
            pos[i][0] = round % 2 ? any_float(3.0f) : rnd_f(-3.0f, 3.0f);
            pos[i][1] = round % 2 ? any_float(3.0f) : rnd_f(-3.0f, 3.0f);
            pos[i][2] = round % 2 ? any_float(3.0f) : rnd_f(-3.0f, 3.0f);
            idx[i] = (unsigned short) i;
        }
        glMatrixMode(GL_PROJECTION);
        glLoadMatrixf(m);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        rec_install(&rec[0], c);
        glVertexPointer(3, GL_FLOAT, 0, pos);
        glEnableClientState(GL_VERTEX_ARRAY);
        glDrawElements(GL_TRIANGLES, 300, GL_UNSIGNED_SHORT, idx);
        glDisableClientState(GL_VERTEX_ARRAY);
        c->backend = rec[0].inner;
        rec_install(&rec[1], c);
        glBegin(GL_TRIANGLES);
        for (i = 0; i < 300; i++)
            glVertex3fv(pos[i]);
        glEnd();
        c->backend = rec[1].inner;
        same &= rec[0].n == rec[1].n && memcmp(rec[0].v, rec[1].v, sizeof(rec[0].v[0]) * (size_t) rec[0].n) == 0;
        handed += rec[0].n / 3;
    }
    CHECK(same && handed > 500,
          "glDrawElements and glBegin/glEnd: the same %d triangles at the same positions, to the bit, ordinary and "
          "awkward values alike", handed);
    softgl_destroy(c);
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
    test_fill_rule();
    test_depth();
    test_blend();
    test_sampling();
    test_perspective();
    test_lighting();
    test_read_pixels();
    test_span_functions();
    test_vertex_paths();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
