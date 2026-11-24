/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The vertex stage, immediate mode (glBegin, glEnd and the vertex attributes) and vertex arrays (glDrawElements).
 *
 * Every vertex goes through the vertex stage once: in immediate mode when glVertex is called, for glDrawElements once
 * per vertex the call refers to however many times it does. The vertex stage transforms the position to clip space
 * and computes the outcode, and keeps the vertex's colour and texture coordinates, and its object position and normal
 * where lighting or fog will read them: lighting and the rest are done later, only for vertices of primitives that
 * are drawn (prim.c). What does not change within a draw call (the matrix, the arrays' layout) is looked up once for
 * it, glDrawElements' vertices go through the stage in one loop of their own, which keeps the matrix in registers.
 */
#include <string.h>

#include "sgl_internal.h"

/* The vertex stage for one vertex. m: projection times modelview (sgl_mvp()); keep: the object position and normal
   are kept too. */
static inline void stage(const float *m, const float *pos, const float *col, const float *tex, const float *nrm,
                         int keep, sgl_cvert *out)
{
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
    if (keep) {
        out->obj[0] = pos[0];
        out->obj[1] = pos[1];
        out->obj[2] = pos[2];
        out->obj[3] = pos[3];
        out->nrm[0] = nrm[0];
        out->nrm[1] = nrm[1];
        out->nrm[2] = nrm[2];
    }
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

/* Whether a draw call's vertices keep their object position and normal: lighting and fog are what read them */
static int keeps_object(const struct softgl_context *c)
{
    return c->lighting || c->fog;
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
    /* (neither the matrices nor lighting and fog can change before glEnd) */
    c->imm_mvp = sgl_mvp(c);
    c->imm_keep = keeps_object(c);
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
    stage(c->imm_mvp, pos, c->color, c->texcoord, c->normal, c->imm_keep, &c->imm[c->imm_count++]);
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

/* An array as a draw call reads it: where element 0 starts and how far apart elements are; NULL when disabled */
typedef struct array_view {
    const unsigned char *ptr;
    size_t stride;
    int size;
} array_view;

static void view_of(const sgl_array *a, size_t component, array_view *v)
{
    v->ptr = a->enabled ? a->ptr : NULL;
    v->stride = a->stride ? (size_t) a->stride : (size_t) a->size * component;
    v->size = a->size;
}

/* A draw call's arrays and what the vertex stage takes from it */
typedef struct array_call {
    float m[16];                 /* projection times modelview */
    int keep;                    /* the object position and normal are kept */
    array_view pos, col, tex, nrm;
    int col_bytes;               /* the colour array holds bytes (else floats) */
    const float *cur_col, *cur_tex, *cur_nrm; /* the current values, for the arrays disabled */
} array_call;

/* Fetches vertex i of the enabled arrays (the current values for the others): pos with w 1 where the array has no w */
static inline void fetch(const array_call *a, int i, float *pos, float *col, float *tex, const float **normal)
{
    const float *nrm = a->cur_nrm;
    const float *p = (const float *) (a->pos.ptr + a->pos.stride * (size_t) i);
    int k;
    pos[0] = pos[1] = pos[2] = 0.0f;
    pos[3] = 1.0f;
    for (k = 0; k < a->pos.size; k++)
        pos[k] = p[k];
    if (a->col.ptr) {
        if (a->col_bytes) {
            const unsigned char *q = a->col.ptr + a->col.stride * (size_t) i;
            for (k = 0; k < 3; k++)
                col[k] = q[k] / 255.0f;
            col[3] = a->col.size == 4 ? q[3] / 255.0f : 1.0f;
        } else {
            const float *q = (const float *) (a->col.ptr + a->col.stride * (size_t) i);
            for (k = 0; k < 3; k++)
                col[k] = q[k];
            col[3] = a->col.size == 4 ? q[3] : 1.0f;
        }
    } else {
        memcpy(col, a->cur_col, 4 * sizeof(float));
    }
    if (a->tex.ptr) {
        const float *q = (const float *) (a->tex.ptr + a->tex.stride * (size_t) i);
        tex[0] = q[0];
        tex[1] = a->tex.size > 1 ? q[1] : 0.0f;
    } else {
        tex[0] = a->cur_tex[0];
        tex[1] = a->cur_tex[1];
    }
    if (a->nrm.ptr)
        nrm = (const float *) (a->nrm.ptr + a->nrm.stride * (size_t) i);
    *normal = nrm;
}

#if defined(__GNUC__)
#define VERTEX_NOINLINE __attribute__((noinline))
#else
#define VERTEX_NOINLINE
#endif

/* The vertex stage for the n vertices of a glDrawElements call listed in 'list' (slots: array indices less lo) into
   their slots of xf: a loop of its own, so that the matrix stays in registers */
static VERTEX_NOINLINE void transform_list(struct softgl_context *c, const int *list, int n, int lo, sgl_cvert *xf)
{
    array_call a;
    int k;
    memcpy(a.m, sgl_mvp(c), sizeof(a.m));
    a.keep = keeps_object(c);
    view_of(&c->vertex_array, sizeof(float), &a.pos);
    view_of(&c->color_array, c->color_array.type == GL_UNSIGNED_BYTE ? 1 : sizeof(float), &a.col);
    view_of(&c->texcoord_array, sizeof(float), &a.tex);
    view_of(&c->normal_array, sizeof(float), &a.nrm);
    a.col_bytes = c->color_array.type == GL_UNSIGNED_BYTE;
    a.cur_col = c->color;
    a.cur_tex = c->texcoord;
    a.cur_nrm = c->normal;
    for (k = 0; k < n; k++) {
        float pos[4], col[4], tex[2];
        const float *nrm;
        fetch(&a, list[k] + lo, pos, col, tex, &nrm);
        stage(a.m, pos, col, tex, nrm, a.keep, &xf[list[k]]);
    }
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
            int *list;
            c->xf_stamp = stamp;
            if (c->xf_stamp_cap > old)
                memset(stamp + old, 0, (size_t) (c->xf_stamp_cap - old) * sizeof(unsigned));
            list = (int *) sgl_reserve(c->xf_list, &c->xf_list_cap, range, sizeof(int));
            if (list) {
                c->xf_list = list;
                ix = (int *) sgl_reserve(c->idx, &c->idx_cap, count, sizeof(int));
            }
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
    {
        /* the vertices the call uses, each once, then through the vertex stage */
        unsigned *stamp = c->xf_stamp;
        int *ix = c->idx, *list = c->xf_list;
        const unsigned serial = c->xf_serial;
        for (k = 0; k < count; k++) {
            const int slot = (type == GL_UNSIGNED_SHORT ? i16[k] : i8[k]) - lo;
            if (stamp[slot] != serial) {
                stamp[slot] = serial;
                list[nxf++] = slot;
            }
            ix[k] = slot;
        }
        transform_list(c, list, nxf, lo, c->xf);
    }
    sgl_draw_prims(c, mode, c->xf, c->idx, count, nxf);
}
