/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The modelview and projection matrix stacks and the functions that change them. Matrices are 4x4 floats in OpenGL's
 * column-major order (m[col * 4 + row]); each call multiplies the top of the current stack on the right, as OpenGL
 * specifies. Rotations, glOrtho and glFrustum build their matrix in double precision first.
 */
#include <math.h>
#include <string.h>

#include "sgl_internal.h"

#define SGL_PI 3.14159265358979323846

void sgl_mat_identity(float *m)
{
    memset(m, 0, 16 * sizeof(float));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

void sgl_mat_mul(float *r, const float *a, const float *b)
{
    int col, row;
    for (col = 0; col < 4; col++) {
        for (row = 0; row < 4; row++) {
            r[col * 4 + row] = a[row] * b[col * 4] + a[4 + row] * b[col * 4 + 1] + a[8 + row] * b[col * 4 + 2] +
                               a[12 + row] * b[col * 4 + 3];
        }
    }
}

void sgl_mat_apply(const float *m, const float *v, float *out)
{
    int row;
    for (row = 0; row < 4; row++)
        out[row] = m[row] * v[0] + m[4 + row] * v[1] + m[8 + row] * v[2] + m[12 + row] * v[3];
}

void sgl_matrix_init(struct softgl_context *c)
{
    c->matrix_mode = GL_MODELVIEW;
    c->modelview_depth = 1;
    c->projection_depth = 1;
    sgl_mat_identity(c->modelview[0]);
    sgl_mat_identity(c->projection[0]);
    c->mvp_dirty = 1;
    c->mv_serial = 1;
}

const float *sgl_modelview(const struct softgl_context *c)
{
    return c->modelview[c->modelview_depth - 1];
}

const float *sgl_mvp(struct softgl_context *c)
{
    if (c->mvp_dirty) {
        sgl_mat_mul(c->mvp, c->projection[c->projection_depth - 1], c->modelview[c->modelview_depth - 1]);
        c->mvp_dirty = 0;
    }
    return c->mvp;
}

/* The top of the current stack, about to change */
static float *top(struct softgl_context *c)
{
    c->mvp_dirty = 1;
    if (c->matrix_mode == GL_PROJECTION)
        return c->projection[c->projection_depth - 1];
    c->mv_serial++;
    return c->modelview[c->modelview_depth - 1];
}

/* top = top * m */
static void mult(struct softgl_context *c, const float *m)
{
    float r[16];
    float *t = top(c);
    sgl_mat_mul(r, t, m);
    memcpy(t, r, sizeof(r));
}

void glMatrixMode(GLenum mode)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glMatrixMode");
    if (mode != GL_MODELVIEW && mode != GL_PROJECTION) {
        sgl_error(c, SGL_INVALID_ENUM, "glMatrixMode");
        return;
    }
    c->matrix_mode = mode;
}

void glLoadIdentity(void)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glLoadIdentity");
    sgl_mat_identity(top(c));
}

void glLoadMatrixf(const GLfloat *m)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glLoadMatrixf");
    memcpy(top(c), m, 16 * sizeof(float));
}

void glMultMatrixf(const GLfloat *m)
{
    float copy[16];
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glMultMatrixf");
    memcpy(copy, m, sizeof(copy)); /* m may be the caller's copy of the very matrix */
    mult(c, copy);
}

void glPushMatrix(void)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glPushMatrix");
    if (c->matrix_mode == GL_PROJECTION) {
        if (c->projection_depth >= SGL_PROJECTION_DEPTH) {
            sgl_error(c, SGL_STACK_OVERFLOW, "glPushMatrix");
            return;
        }
        memcpy(c->projection[c->projection_depth], c->projection[c->projection_depth - 1], 16 * sizeof(float));
        c->projection_depth++;
    } else {
        if (c->modelview_depth >= SGL_MODELVIEW_DEPTH) {
            sgl_error(c, SGL_STACK_OVERFLOW, "glPushMatrix");
            return;
        }
        memcpy(c->modelview[c->modelview_depth], c->modelview[c->modelview_depth - 1], 16 * sizeof(float));
        c->modelview_depth++;
    }
}

void glPopMatrix(void)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glPopMatrix");
    if (c->matrix_mode == GL_PROJECTION) {
        if (c->projection_depth <= 1) {
            sgl_error(c, SGL_STACK_UNDERFLOW, "glPopMatrix");
            return;
        }
        c->projection_depth--;
    } else {
        if (c->modelview_depth <= 1) {
            sgl_error(c, SGL_STACK_UNDERFLOW, "glPopMatrix");
            return;
        }
        c->modelview_depth--;
        c->mv_serial++;
    }
    c->mvp_dirty = 1;
}

void glTranslatef(GLfloat x, GLfloat y, GLfloat z)
{
    float *m;
    int i;
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glTranslatef");
    m = top(c);
    for (i = 0; i < 4; i++)
        m[12 + i] = m[i] * x + m[4 + i] * y + m[8 + i] * z + m[12 + i];
}

void glScalef(GLfloat x, GLfloat y, GLfloat z)
{
    float *m;
    int i;
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glScalef");
    m = top(c);
    for (i = 0; i < 4; i++) {
        m[i] *= x;
        m[4 + i] *= y;
        m[8 + i] *= z;
    }
}

/* The rotation by 'angle' degrees about the axis (x, y, z), counter-clockwise looking down the axis towards the
   origin. A rotation about a coordinate axis is built with exact zeros and ones; a zero axis rotates nothing. */
static void rotate(struct softgl_context *c, double angle, double x, double y, double z)
{
    float m[16];
    double a = angle * (SGL_PI / 180.0);
    double s = sin(a), co = cos(a), t, len;
    sgl_mat_identity(m);
    if (x == 0.0 && y == 0.0 && z != 0.0) {
        if (z < 0.0)
            s = -s;
        m[0] = (float) co; m[4] = (float) -s;
        m[1] = (float) s;  m[5] = (float) co;
    } else if (x == 0.0 && z == 0.0 && y != 0.0) {
        if (y < 0.0)
            s = -s;
        m[0] = (float) co;  m[8] = (float) s;
        m[2] = (float) -s;  m[10] = (float) co;
    } else if (y == 0.0 && z == 0.0 && x != 0.0) {
        if (x < 0.0)
            s = -s;
        m[5] = (float) co; m[9] = (float) -s;
        m[6] = (float) s;  m[10] = (float) co;
    } else {
        len = sqrt(x * x + y * y + z * z);
        if (len == 0.0)
            return;
        x /= len;
        y /= len;
        z /= len;
        t = 1.0 - co;
        m[0] = (float) (x * x * t + co);
        m[1] = (float) (y * x * t + z * s);
        m[2] = (float) (x * z * t - y * s);
        m[4] = (float) (x * y * t - z * s);
        m[5] = (float) (y * y * t + co);
        m[6] = (float) (y * z * t + x * s);
        m[8] = (float) (x * z * t + y * s);
        m[9] = (float) (y * z * t - x * s);
        m[10] = (float) (z * z * t + co);
    }
    mult(c, m);
}

void glRotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glRotatef");
    rotate(c, angle, x, y, z);
}

void glRotated(GLdouble angle, GLdouble x, GLdouble y, GLdouble z)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glRotated");
    rotate(c, angle, x, y, z);
}

void glOrtho(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top_, GLdouble zNear, GLdouble zFar)
{
    float m[16];
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glOrtho");
    if (left == right || bottom == top_ || zNear == zFar) {
        sgl_error(c, SGL_INVALID_VALUE, "glOrtho");
        return;
    }
    sgl_mat_identity(m);
    m[0] = (float) (2.0 / (right - left));
    m[5] = (float) (2.0 / (top_ - bottom));
    m[10] = (float) (-2.0 / (zFar - zNear));
    m[12] = (float) (-(right + left) / (right - left));
    m[13] = (float) (-(top_ + bottom) / (top_ - bottom));
    m[14] = (float) (-(zFar + zNear) / (zFar - zNear));
    mult(c, m);
}

void glFrustum(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top_, GLdouble zNear, GLdouble zFar)
{
    float m[16];
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glFrustum");
    if (zNear <= 0.0 || zFar <= 0.0 || left == right || bottom == top_ || zNear == zFar) {
        sgl_error(c, SGL_INVALID_VALUE, "glFrustum");
        return;
    }
    memset(m, 0, sizeof(m));
    m[0] = (float) (2.0 * zNear / (right - left));
    m[5] = (float) (2.0 * zNear / (top_ - bottom));
    m[8] = (float) ((right + left) / (right - left));
    m[9] = (float) ((top_ + bottom) / (top_ - bottom));
    m[10] = (float) (-(zFar + zNear) / (zFar - zNear));
    m[11] = -1.0f;
    m[14] = (float) (-2.0 * zFar * zNear / (zFar - zNear));
    mult(c, m);
}
