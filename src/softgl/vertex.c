/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The vertex stage, immediate mode (glBegin, glEnd and the vertex attributes) and vertex arrays (glDrawElements).
 *
 * Every vertex goes through the vertex stage once: in immediate mode when glVertex is called, for glDrawElements once
 * per vertex the call refers to however many times it does. The vertex stage transforms the position to clip space
 * and computes the outcode, and keeps the vertex's object position, normal, colour and texture coordinates: lighting
 * and the rest are done later, only for vertices of primitives that are drawn (prim.c).
 */
#include <string.h>

#include "sgl_internal.h"

void sgl_vertex_stage(struct softgl_context *c, const float *pos, const float *col, const float *tex, const float *nrm,
                      sgl_cvert *out)
{
    const float *m = sgl_mvp(c);
    float x = m[0] * pos[0] + m[4] * pos[1] + m[8] * pos[2] + m[12] * pos[3];
    float y = m[1] * pos[0] + m[5] * pos[1] + m[9] * pos[2] + m[13] * pos[3];
    float z = m[2] * pos[0] + m[6] * pos[1] + m[10] * pos[2] + m[14] * pos[3];
    float w = m[3] * pos[0] + m[7] * pos[1] + m[11] * pos[2] + m[15] * pos[3];
    unsigned clip = 0;
    out->x = x;
    out->y = y;
    out->z = z;
    out->w = w;
    out->flags = 0;
    out->obj[0] = pos[0];
    out->obj[1] = pos[1];
    out->obj[2] = pos[2];
    out->obj[3] = pos[3];
    out->nrm[0] = nrm[0];
    out->nrm[1] = nrm[1];
    out->nrm[2] = nrm[2];
    out->col[0] = col[0];
    out->col[1] = col[1];
    out->col[2] = col[2];
    out->col[3] = col[3];
    out->s = tex[0];
    out->t = tex[1];
    if (x < -w) clip |= SGL_CLIP_LEFT;
    if (x > w) clip |= SGL_CLIP_RIGHT;
    if (y < -w) clip |= SGL_CLIP_BOTTOM;
    if (y > w) clip |= SGL_CLIP_TOP;
    if (z < -w) clip |= SGL_CLIP_NEAR;
    if (z > w) clip |= SGL_CLIP_FAR;
    out->clip = clip;
}

static int mode_ok(GLenum mode)
{
    switch (mode) {
    case GL_POINTS: case GL_LINES: case GL_LINE_LOOP: case GL_TRIANGLES: case GL_TRIANGLE_FAN: case GL_QUADS:
    case GL_QUAD_STRIP: case GL_POLYGON:
        return 1;
    }
    return 0;
}

/* ---- immediate mode -------------------------------------------------------------------------------------------- */

void glBegin(GLenum mode)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glBegin");
    if (!mode_ok(mode)) {
        sgl_error(c, SGL_INVALID_ENUM, "glBegin");
        return;
    }
    c->in_begin = 1;
    c->begin_mode = mode;
    c->imm_count = 0;
}

void glEnd(void)
{
    SGL_CONTEXT(c);
    if (!c->in_begin) {
        sgl_error(c, SGL_INVALID_OPERATION, "glEnd");
        return;
    }
    c->in_begin = 0;
    sgl_draw_prims(c, c->begin_mode, c->imm, NULL, c->imm_count, c->imm_count);
}

/* A vertex outside glBegin/glEnd specifies nothing (OpenGL leaves it undefined; no error is recorded) */
static void vertex(float x, float y, float z)
{
    float pos[4];
    SGL_CONTEXT(c);
    if (!c->in_begin)
        return;
    if (c->imm_count >= c->imm_cap) {
        sgl_cvert *b = (sgl_cvert *) sgl_reserve(c->imm, &c->imm_cap, c->imm_count + 1, sizeof(sgl_cvert));
        if (!b) {
            sgl_error(c, SGL_OUT_OF_MEMORY, "glVertex");
            return;
        }
        c->imm = b;
    }
    pos[0] = x;
    pos[1] = y;
    pos[2] = z;
    pos[3] = 1.0f;
    sgl_vertex_stage(c, pos, c->color, c->texcoord, c->normal, &c->imm[c->imm_count++]);
}

void glVertex2d(GLdouble x, GLdouble y) { vertex((float) x, (float) y, 0.0f); }
void glVertex2f(GLfloat x, GLfloat y) { vertex(x, y, 0.0f); }
void glVertex2i(GLint x, GLint y) { vertex((float) x, (float) y, 0.0f); }
void glVertex3d(GLdouble x, GLdouble y, GLdouble z) { vertex((float) x, (float) y, (float) z); }
void glVertex3f(GLfloat x, GLfloat y, GLfloat z) { vertex(x, y, z); }
void glVertex3fv(const GLfloat *v) { vertex(v[0], v[1], v[2]); }
void glVertex3i(GLint x, GLint y, GLint z) { vertex((float) x, (float) y, (float) z); }

void glNormal3fv(const GLfloat *v)
{
    SGL_CONTEXT(c);
    c->normal[0] = v[0];
    c->normal[1] = v[1];
    c->normal[2] = v[2];
}

static void texcoord(float s, float t)
{
    SGL_CONTEXT(c);
    c->texcoord[0] = s;
    c->texcoord[1] = t;
}

void glTexCoord2f(GLfloat s, GLfloat t) { texcoord(s, t); }
void glTexCoord2fv(const GLfloat *v) { texcoord(v[0], v[1]); }
void glTexCoord2i(GLint s, GLint t) { texcoord((float) s, (float) t); }

/* The current colour is kept as given; colours are clamped to 0..1 after the vertex stage */
static void color(float r, float g, float b, float a)
{
    SGL_CONTEXT(c);
    c->color[0] = r;
    c->color[1] = g;
    c->color[2] = b;
    c->color[3] = a;
    if (c->color_material)
        sgl_color_material_apply(c);
}

void glColor3d(GLdouble red, GLdouble green, GLdouble blue) { color((float) red, (float) green, (float) blue, 1.0f); }
void glColor3f(GLfloat red, GLfloat green, GLfloat blue) { color(red, green, blue, 1.0f); }
void glColor3fv(const GLfloat *v) { color(v[0], v[1], v[2], 1.0f); }
void glColor4f(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha) { color(red, green, blue, alpha); }
void glColor4fv(const GLfloat *v) { color(v[0], v[1], v[2], v[3]); }

void glColor3ubv(const GLubyte *v)
{
    color(v[0] / 255.0f, v[1] / 255.0f, v[2] / 255.0f, 1.0f);
}

/* ---- vertex arrays --------------------------------------------------------------------------------------------- */

static sgl_array *client_array(struct softgl_context *c, GLenum array)
{
    switch (array) {
    case GL_VERTEX_ARRAY: return &c->vertex_array;
    case GL_NORMAL_ARRAY: return &c->normal_array;
    case GL_COLOR_ARRAY: return &c->color_array;
    case GL_TEXTURE_COORD_ARRAY: return &c->texcoord_array;
    }
    return NULL;
}

static void client_state(GLenum array, int on, const char *name)
{
    sgl_array *a;
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, name);
    a = client_array(c, array);
    if (!a) {
        sgl_error(c, SGL_INVALID_ENUM, name);
        return;
    }
    a->enabled = on;
}

void glEnableClientState(GLenum array) { client_state(array, 1, "glEnableClientState"); }
void glDisableClientState(GLenum array) { client_state(array, 0, "glDisableClientState"); }

static void set_pointer(sgl_array *a, GLint size, GLenum type, GLsizei stride, const GLvoid *pointer)
{
    a->size = size;
    a->type = type;
    a->stride = stride;
    a->ptr = (const unsigned char *) pointer;
}

void glVertexPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *pointer)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glVertexPointer");
    if (size < 2 || size > 4 || stride < 0) {
        sgl_error(c, SGL_INVALID_VALUE, "glVertexPointer");
        return;
    }
    if (type != GL_FLOAT) {
        sgl_error(c, SGL_INVALID_ENUM, "glVertexPointer");
        return;
    }
    set_pointer(&c->vertex_array, size, type, stride, pointer);
}

void glNormalPointer(GLenum type, GLsizei stride, const GLvoid *pointer)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glNormalPointer");
    if (stride < 0) {
        sgl_error(c, SGL_INVALID_VALUE, "glNormalPointer");
        return;
    }
    if (type != GL_FLOAT) {
        sgl_error(c, SGL_INVALID_ENUM, "glNormalPointer");
        return;
    }
    set_pointer(&c->normal_array, 3, type, stride, pointer);
}

void glTexCoordPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *pointer)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glTexCoordPointer");
    if (size < 1 || size > 4 || stride < 0) {
        sgl_error(c, SGL_INVALID_VALUE, "glTexCoordPointer");
        return;
    }
    if (type != GL_FLOAT) {
        sgl_error(c, SGL_INVALID_ENUM, "glTexCoordPointer");
        return;
    }
    set_pointer(&c->texcoord_array, size, type, stride, pointer);
}

void glColorPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *pointer)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glColorPointer");
    if (size < 3 || size > 4 || stride < 0) {
        sgl_error(c, SGL_INVALID_VALUE, "glColorPointer");
        return;
    }
    if (type != GL_UNSIGNED_BYTE && type != GL_FLOAT) {
        sgl_error(c, SGL_INVALID_ENUM, "glColorPointer");
        return;
    }
    set_pointer(&c->color_array, size, type, stride, pointer);
}

/* Where element i of an array starts */
static const unsigned char *element(const sgl_array *a, int i, size_t component)
{
    size_t stride = a->stride ? (size_t) a->stride : (size_t) a->size * component;
    return a->ptr + stride * (size_t) i;
}

/* Fetches vertex i of the enabled arrays (the current values for the others) and runs it through the vertex stage */
static void array_vertex(struct softgl_context *c, int i, sgl_cvert *out)
{
    float pos[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float col[4], tex[2];
    const float *nrm = c->normal;
    const float *p = (const float *) element(&c->vertex_array, i, sizeof(float));
    int k;
    for (k = 0; k < c->vertex_array.size; k++)
        pos[k] = p[k];
    if (c->color_array.enabled) {
        if (c->color_array.type == GL_UNSIGNED_BYTE) {
            const unsigned char *q = element(&c->color_array, i, 1);
            for (k = 0; k < 3; k++)
                col[k] = q[k] / 255.0f;
            col[3] = c->color_array.size == 4 ? q[3] / 255.0f : 1.0f;
        } else {
            const float *q = (const float *) element(&c->color_array, i, sizeof(float));
            for (k = 0; k < 3; k++)
                col[k] = q[k];
            col[3] = c->color_array.size == 4 ? q[3] : 1.0f;
        }
    } else {
        memcpy(col, c->color, sizeof(col));
    }
    if (c->texcoord_array.enabled) {
        const float *q = (const float *) element(&c->texcoord_array, i, sizeof(float));
        tex[0] = q[0];
        tex[1] = c->texcoord_array.size > 1 ? q[1] : 0.0f;
    } else {
        tex[0] = c->texcoord[0];
        tex[1] = c->texcoord[1];
    }
    if (c->normal_array.enabled)
        nrm = (const float *) element(&c->normal_array, i, sizeof(float));
    sgl_vertex_stage(c, pos, col, tex, nrm, out);
}

void glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid *indices)
{
    const unsigned char *i8 = (const unsigned char *) indices;
    const unsigned short *i16 = (const unsigned short *) indices;
    int k, lo, hi, range, nxf = 0;
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glDrawElements");
    if (!mode_ok(mode) || (type != GL_UNSIGNED_BYTE && type != GL_UNSIGNED_SHORT)) {
        sgl_error(c, SGL_INVALID_ENUM, "glDrawElements");
        return;
    }
    if (count < 0) {
        sgl_error(c, SGL_INVALID_VALUE, "glDrawElements");
        return;
    }
    /* without the vertex array no vertex is specified */
    if (!c->vertex_array.enabled || count == 0) {
        sgl_draw_prims(c, mode, NULL, NULL, 0, 0);
        return;
    }
    lo = 65536;
    hi = -1;
    for (k = 0; k < count; k++) {
        int v = type == GL_UNSIGNED_SHORT ? i16[k] : i8[k];
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    range = hi - lo + 1;
    {
        int old = c->xf_stamp_cap;
        sgl_cvert *xf = (sgl_cvert *) sgl_reserve(c->xf, &c->xf_cap, range, sizeof(sgl_cvert));
        unsigned *stamp = NULL;
        int *ix = NULL;
        if (xf) {
            c->xf = xf;
            stamp = (unsigned *) sgl_reserve(c->xf_stamp, &c->xf_stamp_cap, range, sizeof(unsigned));
        }
        if (stamp) {
            c->xf_stamp = stamp;
            if (c->xf_stamp_cap > old)
                memset(stamp + old, 0, (size_t) (c->xf_stamp_cap - old) * sizeof(unsigned));
            ix = (int *) sgl_reserve(c->idx, &c->idx_cap, count, sizeof(int));
        }
        if (!ix) {
            sgl_error(c, SGL_OUT_OF_MEMORY, "glDrawElements");
            return;
        }
        c->idx = ix;
    }
    /* a vertex whose stamp is this call's serial has been through the vertex stage for it */
    if (++c->xf_serial == 0) {
        memset(c->xf_stamp, 0, (size_t) c->xf_stamp_cap * sizeof(unsigned));
        c->xf_serial = 1;
    }
    for (k = 0; k < count; k++) {
        int slot = (type == GL_UNSIGNED_SHORT ? i16[k] : i8[k]) - lo;
        if (c->xf_stamp[slot] != c->xf_serial) {
            array_vertex(c, slot + lo, &c->xf[slot]);
            c->xf_stamp[slot] = c->xf_serial;
            nxf++;
        }
        c->idx[k] = slot;
    }
    sgl_draw_prims(c, mode, c->xf, c->idx, count, nxf);
}
