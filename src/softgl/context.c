/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The context: creation and destruction, errors, the end of a frame, glClear, glViewport, the queries and
 * glReadPixels.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sgl_internal.h"

struct softgl_context *sgl_current = NULL;

static int debug_errors = -1; /* SOFTGL_DEBUG, read once */

void *sgl_reserve(void *buf, int *cap, int need, size_t size)
{
    int n;
    void *p;
    if (need <= *cap && buf)
        return buf;
    n = *cap > 0 ? *cap : 64;
    while (n < need)
        n *= 2;
    p = realloc(buf, (size_t) n * size);
    if (!p)
        return NULL;
    *cap = n;
    return p;
}

void sgl_error(struct softgl_context *c, GLenum error, const char *where)
{
    if (debug_errors < 0) {
        const char *s = getenv("SOFTGL_DEBUG");
        debug_errors = s && *s && *s != '0';
    }
    if (debug_errors)
        fprintf(stderr, "[softgl] %s: error 0x%04x\n", where, error);
    if (c->error == GL_NO_ERROR)
        c->error = error;
}

softgl_context *softgl_create(int width, int height)
{
    struct softgl_context *c;
    const char *draw = getenv("SOFTGL_DRAW");
    if (width < 1 || height < 1 || width > SOFTGL_MAX_SIZE || height > SOFTGL_MAX_SIZE)
        return NULL;
    c = (struct softgl_context *) calloc(1, sizeof(*c));
    if (!c)
        return NULL;
    c->width = width;
    c->height = height;
    c->tex_default = (sgl_texture *) calloc(1, sizeof(sgl_texture));
    c->backend = sgl_raster_create(width, height, !(draw && *draw == '0'));
    if (!c->tex_default || !c->backend) {
        free(c->tex_default);
        if (c->backend)
            c->backend->destroy(c->backend);
        free(c);
        return NULL;
    }
    sgl_state_init(c);
    sgl_matrix_init(c);
    sgl_light_init(c);
    sgl_stats_attach(c, 0);
    sgl_current = c;
    return c;
}

void softgl_destroy(softgl_context *c)
{
    if (!c)
        return;
    sgl_stats_detach(c);
    c->backend->destroy(c->backend);
    sgl_textures_free(c);
    free(c->imm);
    free(c->xf);
    free(c->xf_stamp);
    free(c->xf_list);
    free(c->idx);
    free(c->clip_buf[0]);
    free(c->clip_buf[1]);
    free(c->win);
    free((void *) c->poly);
    if (sgl_current == c)
        sgl_current = NULL;
    free(c);
}

void softgl_make_current(softgl_context *c)
{
    sgl_current = c;
}

softgl_context *softgl_current(void)
{
    return sgl_current;
}

void softgl_end_frame(softgl_context *c)
{
    if (!c)
        return;
    c->backend->end_frame(c->backend);
    if (c->stats)
        sgl_stats_end_frame(c);
}

const unsigned short *softgl_picture(softgl_context *c, int *width, int *height, int *pitch)
{
    const unsigned short *p;
    int stride = 0;
    if (!c)
        return NULL;
    p = c->backend->picture(c->backend, &stride);
    if (width)
        *width = c->width;
    if (height)
        *height = c->height;
    if (pitch)
        *pitch = stride;
    return p;
}

/* ---- errors ---------------------------------------------------------------------------------------------------- */

GLenum glGetError(void)
{
    GLenum e;
    SGL_CONTEXT_OR(c, GL_NO_ERROR);
    if (c->in_begin) {
        sgl_error(c, SGL_INVALID_OPERATION, "glGetError");
        return GL_NO_ERROR;
    }
    e = c->error;
    c->error = GL_NO_ERROR;
    return e;
}

/* ---- clearing and the viewport --------------------------------------------------------------------------------- */

static float clamp01(float v)
{
    return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

void glClearColor(GLclampf red, GLclampf green, GLclampf blue, GLclampf alpha)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glClearColor");
    c->clear_color[0] = clamp01(red);
    c->clear_color[1] = clamp01(green);
    c->clear_color[2] = clamp01(blue);
    c->clear_color[3] = clamp01(alpha);
}

void glClearStencil(GLint s)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glClearStencil");
    c->clear_stencil = s;
}

void glClear(GLbitfield mask)
{
    GLbitfield buffers;
    const sgl_draw_state *st;
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glClear");
    if (mask & ~(GLbitfield) (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT)) {
        sgl_error(c, SGL_INVALID_VALUE, "glClear");
        return;
    }
    /* the depth buffer is written only through the depth mask; colour and stencil have no write masks here */
    buffers = mask;
    if (!c->depth_mask)
        buffers &= ~(GLbitfield) GL_DEPTH_BUFFER_BIT;
    if (!buffers)
        return;
    st = sgl_get_draw_state(c);
    c->backend->clear(c->backend, st, buffers, c->clear_color, 1.0f);
    if (c->stats) {
        int b = 0;
        sgl_stats_row *row;
        if (buffers & GL_COLOR_BUFFER_BIT)
            b |= SGL_BUF_COLOR;
        if (buffers & GL_DEPTH_BUFFER_BIT)
            b |= SGL_BUF_DEPTH;
        if (buffers & GL_STENCIL_BUFFER_BIT)
            b |= SGL_BUF_STENCIL;
        row = sgl_stats_clear_row(c, b);
        if (row) {
            row->draws++;
            row->px += (unsigned) (c->width * c->height);
        }
    }
}

void glViewport(GLint x, GLint y, GLsizei width, GLsizei height)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glViewport");
    if (width < 0 || height < 0) {
        sgl_error(c, SGL_INVALID_VALUE, "glViewport");
        return;
    }
    /* sizes are silently clamped to the largest viewport, as OpenGL does */
    c->viewport[0] = x;
    c->viewport[1] = y;
    c->viewport[2] = width > SGL_MAX_VIEWPORT ? SGL_MAX_VIEWPORT : width;
    c->viewport[3] = height > SGL_MAX_VIEWPORT ? SGL_MAX_VIEWPORT : height;
    SGL_DIRTY(c);
}

/* ---- queries --------------------------------------------------------------------------------------------------- */

void glGetFloatv(GLenum pname, GLfloat *params)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glGetFloatv");
    switch (pname) {
    case GL_MODELVIEW_MATRIX:
        memcpy(params, c->modelview[c->modelview_depth - 1], 16 * sizeof(float));
        break;
    case SGL_PROJECTION_MATRIX:
        memcpy(params, c->projection[c->projection_depth - 1], 16 * sizeof(float));
        break;
    default:
        sgl_error(c, SGL_INVALID_ENUM, "glGetFloatv");
        break;
    }
}

void glGetIntegerv(GLenum pname, GLint *params)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glGetIntegerv");
    switch (pname) {
    case GL_MAX_TEXTURE_SIZE:
        params[0] = SGL_MAX_TEXTURE_SIZE;
        break;
    case SGL_MAX_LIGHTS_QUERY:
        params[0] = SGL_MAX_LIGHTS;
        break;
    case SGL_MAX_MODELVIEW_STACK_DEPTH:
        params[0] = SGL_MODELVIEW_DEPTH;
        break;
    case SGL_MAX_PROJECTION_STACK_DEPTH:
        params[0] = SGL_PROJECTION_DEPTH;
        break;
    case SGL_MAX_VIEWPORT_DIMS:
        params[0] = params[1] = SGL_MAX_VIEWPORT;
        break;
    case SGL_MODELVIEW_STACK_DEPTH:
        params[0] = c->modelview_depth;
        break;
    case SGL_PROJECTION_STACK_DEPTH:
        params[0] = c->projection_depth;
        break;
    case SGL_MATRIX_MODE:
        params[0] = (GLint) c->matrix_mode;
        break;
    case SGL_VIEWPORT:
        memcpy(params, c->viewport, 4 * sizeof(GLint));
        break;
    case SGL_TEXTURE_BINDING_2D:
        params[0] = (GLint) c->tex_bound->name;
        break;
    default:
        sgl_error(c, SGL_INVALID_ENUM, "glGetIntegerv");
        break;
    }
}

/* Reads back pixels from the colour buffer as OpenGL lays them out: rows from the bottom up, each starting at a
   multiple of the pack alignment, 8-bit channels from RGB565 by bit replication, alpha 255 (there is no alpha
   buffer). Pixels outside the framebuffer, and all of them when nothing is drawn (SOFTGL_DRAW=0), read as 0. */
void glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, GLvoid *pixels)
{
    size_t bpp, row, stride;
    int i, j, pitch = 0;
    unsigned char *p = (unsigned char *) pixels;
    const unsigned short *pic;
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glReadPixels");
    if (width < 0 || height < 0) {
        sgl_error(c, SGL_INVALID_VALUE, "glReadPixels");
        return;
    }
    if ((format != GL_RGB && format != GL_RGBA) || type != GL_UNSIGNED_BYTE) {
        sgl_error(c, SGL_INVALID_ENUM, "glReadPixels");
        return;
    }
    bpp = format == GL_RGB ? 3 : 4;
    row = bpp * (size_t) width;
    stride = (row + (size_t) c->pack_alignment - 1) / (size_t) c->pack_alignment * (size_t) c->pack_alignment;
    pic = c->backend->picture(c->backend, &pitch);
    for (i = 0; i < height; i++) {
        unsigned char *d = p + stride * (size_t) i;
        int gy = y + i, ry = c->height - 1 - gy; /* OpenGL's row gy is the picture's row ry */
        memset(d, 0, row);
        if (!pic || ry < 0 || ry >= c->height)
            continue;
        for (j = 0; j < width; j++) {
            int gx = x + j;
            unsigned v;
            if (gx < 0 || gx >= c->width)
                continue;
            v = pic[(size_t) ry * (size_t) (pitch / 2) + (size_t) gx];
            d[j * bpp] = (unsigned char) ((((v >> 8) & 0xF8) | (v >> 13)));
            d[j * bpp + 1] = (unsigned char) ((((v >> 3) & 0xFC) | ((v >> 9) & 0x03)));
            d[j * bpp + 2] = (unsigned char) ((((v << 3) & 0xF8) | ((v >> 2) & 0x07)));
            if (bpp == 4)
                d[j * bpp + 3] = 255;
        }
    }
}
