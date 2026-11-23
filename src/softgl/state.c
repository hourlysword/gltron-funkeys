/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Capabilities and the fixed-function state that decides how primitives are rasterised (blending, depth, culling,
 * polygon modes and offset, shading, point size, stencil), and the draw state built from it for the back end.
 */
#include <string.h>

#include "sgl_internal.h"

void sgl_state_init(struct softgl_context *c)
{
    c->error = GL_NO_ERROR;
    c->viewport[0] = 0;
    c->viewport[1] = 0;
    c->viewport[2] = c->width;
    c->viewport[3] = c->height;
    c->blend_src = GL_ONE;
    c->blend_dst = SGL_ZERO;
    c->depth_mask = GL_TRUE;
    c->cull_mode = GL_BACK;
    c->shade_model = GL_SMOOTH;
    c->polygon_mode[0] = GL_FILL;
    c->polygon_mode[1] = GL_FILL;
    c->point_size = 1.0f;
    c->stencil_func = SGL_ALWAYS;
    c->stencil_mask = ~(GLuint) 0;
    c->stencil_fail = SGL_KEEP;
    c->stencil_zfail = SGL_KEEP;
    c->stencil_zpass = SGL_KEEP;
    c->color[0] = c->color[1] = c->color[2] = c->color[3] = 1.0f;
    c->normal[2] = 1.0f;
    c->tex_env_mode = GL_MODULATE;
    c->unpack_alignment = 4;
    c->pack_alignment = 4;
    c->tex_default->name = 0;
    c->tex_default->min_filter = SGL_NEAREST_MIPMAP_LINEAR;
    c->tex_default->mag_filter = GL_LINEAR;
    c->tex_default->wrap_s = GL_REPEAT;
    c->tex_default->wrap_t = GL_REPEAT;
    c->tex_default->complete = -1;
    c->tex_bound = c->tex_default;
    c->tex_next_name = 1;
    c->draw_dirty = 1;
}

/* ---- glEnable and glDisable ------------------------------------------------------------------------------------ */

static void set_cap(struct softgl_context *c, GLenum cap, unsigned char on, const char *name)
{
    SGL_OUTSIDE_BEGIN(c, name);
    switch (cap) {
    case GL_BLEND: c->blend = on; break;
    case GL_CULL_FACE: c->cull_face = on; break;
    case GL_DEPTH_TEST: c->depth_test = on; break;
    case GL_FOG: c->fog = on; break;
    case GL_LIGHTING: c->lighting = on; SGL_LIGHT_DIRTY(c); break;
    case GL_LINE_SMOOTH: c->line_smooth = on; break;
    case GL_NORMALIZE: c->normalize = on; SGL_LIGHT_DIRTY(c); break;
    case GL_POLYGON_OFFSET_FILL: c->polygon_offset_fill = on; break;
    case GL_STENCIL_TEST: c->stencil_test = on; break;
    case GL_TEXTURE_2D: c->texture_2d = on; break;
    case GL_COLOR_MATERIAL:
        c->color_material = on;
        /* the material starts tracking the current colour at once */
        if (on)
            sgl_color_material_apply(c);
        SGL_LIGHT_DIRTY(c);
        break;
    default:
        if (cap >= GL_LIGHT0 && cap < GL_LIGHT0 + SGL_MAX_LIGHTS) {
            c->light_enabled[cap - GL_LIGHT0] = on;
            SGL_LIGHT_DIRTY(c);
            break;
        }
        sgl_error(c, SGL_INVALID_ENUM, name);
        return;
    }
    SGL_DIRTY(c);
}

void glEnable(GLenum cap)
{
    SGL_CONTEXT(c);
    set_cap(c, cap, 1, "glEnable");
}

void glDisable(GLenum cap)
{
    SGL_CONTEXT(c);
    set_cap(c, cap, 0, "glDisable");
}

/* ---- per-fragment state ---------------------------------------------------------------------------------------- */

static int blend_src_ok(GLenum f)
{
    switch (f) {
    case SGL_ZERO: case GL_ONE: case SGL_DST_COLOR: case SGL_ONE_MINUS_DST_COLOR: case GL_SRC_ALPHA:
    case GL_ONE_MINUS_SRC_ALPHA: case SGL_DST_ALPHA: case SGL_ONE_MINUS_DST_ALPHA: case SGL_SRC_ALPHA_SATURATE:
        return 1;
    }
    return 0;
}

static int blend_dst_ok(GLenum f)
{
    switch (f) {
    case SGL_ZERO: case GL_ONE: case SGL_SRC_COLOR: case SGL_ONE_MINUS_SRC_COLOR: case GL_SRC_ALPHA:
    case GL_ONE_MINUS_SRC_ALPHA: case SGL_DST_ALPHA: case SGL_ONE_MINUS_DST_ALPHA:
        return 1;
    }
    return 0;
}

void glBlendFunc(GLenum sfactor, GLenum dfactor)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glBlendFunc");
    if (!blend_src_ok(sfactor) || !blend_dst_ok(dfactor)) {
        sgl_error(c, SGL_INVALID_ENUM, "glBlendFunc");
        return;
    }
    c->blend_src = sfactor;
    c->blend_dst = dfactor;
    SGL_DIRTY(c);
}

void glDepthMask(GLboolean flag)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glDepthMask");
    c->depth_mask = flag ? GL_TRUE : GL_FALSE;
    SGL_DIRTY(c);
}

void glCullFace(GLenum mode)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glCullFace");
    if (mode != GL_FRONT && mode != GL_BACK && mode != GL_FRONT_AND_BACK) {
        sgl_error(c, SGL_INVALID_ENUM, "glCullFace");
        return;
    }
    c->cull_mode = mode;
    SGL_DIRTY(c);
}

void glShadeModel(GLenum mode)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glShadeModel");
    if (mode != GL_FLAT && mode != GL_SMOOTH) {
        sgl_error(c, SGL_INVALID_ENUM, "glShadeModel");
        return;
    }
    c->shade_model = mode;
    SGL_DIRTY(c);
}

/* GL_POINT, the third polygon mode, is not implemented: the game never uses it */
void glPolygonMode(GLenum face, GLenum mode)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glPolygonMode");
    if ((face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK) || (mode != GL_FILL && mode != GL_LINE)) {
        sgl_error(c, SGL_INVALID_ENUM, "glPolygonMode");
        return;
    }
    if (face != GL_BACK)
        c->polygon_mode[0] = mode;
    if (face != GL_FRONT)
        c->polygon_mode[1] = mode;
    SGL_DIRTY(c);
}

void glPolygonOffset(GLfloat factor, GLfloat units)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glPolygonOffset");
    c->offset_factor = factor;
    c->offset_units = units;
    SGL_DIRTY(c);
}

void glPointSize(GLfloat size)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glPointSize");
    if (!(size > 0.0f)) {
        sgl_error(c, SGL_INVALID_VALUE, "glPointSize");
        return;
    }
    c->point_size = size;
    SGL_DIRTY(c);
}

/* ---- stencil: kept and validated, never applied ----------------------------------------------------------------- */

void glStencilFunc(GLenum func, GLint ref, GLuint mask)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glStencilFunc");
    if (func < SGL_NEVER || func > SGL_ALWAYS) {
        sgl_error(c, SGL_INVALID_ENUM, "glStencilFunc");
        return;
    }
    c->stencil_func = func;
    c->stencil_ref = ref;
    c->stencil_mask = mask;
}

static int stencil_op_ok(GLenum op)
{
    return op == SGL_KEEP || op == SGL_ZERO || op == GL_REPLACE || op == SGL_INCR || op == SGL_DECR ||
           op == SGL_INVERT;
}

void glStencilOp(GLenum fail, GLenum zfail, GLenum zpass)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glStencilOp");
    if (!stencil_op_ok(fail) || !stencil_op_ok(zfail) || !stencil_op_ok(zpass)) {
        sgl_error(c, SGL_INVALID_ENUM, "glStencilOp");
        return;
    }
    c->stencil_fail = fail;
    c->stencil_zfail = zfail;
    c->stencil_zpass = zpass;
}

/* ---- the draw state -------------------------------------------------------------------------------------------- */

static unsigned char blend_code(GLenum f)
{
    switch (f) {
    case SGL_ZERO: return SGL_BF_ZERO;
    case GL_ONE: return SGL_BF_ONE;
    case SGL_SRC_COLOR: return SGL_BF_SRC_COLOR;
    case SGL_ONE_MINUS_SRC_COLOR: return SGL_BF_ONE_MINUS_SRC_COLOR;
    case GL_SRC_ALPHA: return SGL_BF_SRC_ALPHA;
    case GL_ONE_MINUS_SRC_ALPHA: return SGL_BF_ONE_MINUS_SRC_ALPHA;
    case SGL_DST_ALPHA: return SGL_BF_DST_ALPHA;
    case SGL_ONE_MINUS_DST_ALPHA: return SGL_BF_ONE_MINUS_DST_ALPHA;
    case SGL_DST_COLOR: return SGL_BF_DST_COLOR;
    case SGL_ONE_MINUS_DST_COLOR: return SGL_BF_ONE_MINUS_DST_COLOR;
    default: return SGL_BF_SRC_ALPHA_SATURATE;
    }
}

static unsigned char env_code(GLenum mode)
{
    switch (mode) {
    case GL_DECAL: return SGL_ENV_DECAL;
    case GL_REPLACE: return SGL_ENV_REPLACE;
    default: return SGL_ENV_MODULATE;
    }
}

static int imax(int a, int b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }

const sgl_draw_state *sgl_get_draw_state(struct softgl_context *c)
{
    sgl_draw_state *d = &c->draw;
    sgl_key *k = &d->key;
    sgl_texture *tex;
    if (!c->draw_dirty)
        return d;
    c->draw_dirty = 0;

    d->version = ++c->draw_version;
    d->ctx = c;
    d->fb_w = c->width;
    d->fb_h = c->height;
    /* the viewport, y flipped, clamped to the framebuffer */
    d->clip_x0 = imax(c->viewport[0], 0);
    d->clip_x1 = imin(c->viewport[0] + c->viewport[2], c->width);
    d->clip_y0 = imax(c->height - (c->viewport[1] + c->viewport[3]), 0);
    d->clip_y1 = imin(c->height - c->viewport[1], c->height);
    if (d->clip_x1 < d->clip_x0)
        d->clip_x1 = d->clip_x0;
    if (d->clip_y1 < d->clip_y0)
        d->clip_y1 = d->clip_y0;

    /* texturing is on when enabled with a complete texture bound */
    tex = c->tex_bound;
    d->texture = c->texture_2d && sgl_texture_complete(tex) ? tex : NULL;
    d->tex_env = c->tex_env_mode;

    d->blend = c->blend;
    d->blend_src = c->blend_src;
    d->blend_dst = c->blend_dst;
    d->depth_test = c->depth_test;
    /* with the depth test off OpenGL writes no depth either, whatever the mask */
    d->depth_write = c->depth_test && c->depth_mask;
    d->smooth = c->shade_model == GL_SMOOTH;
    d->fog = c->fog;
    d->fog_mode = c->fog_mode;
    memcpy(d->fog_color, c->fog_color, sizeof(d->fog_color));
    d->fog_start = c->fog_start;
    d->fog_end = c->fog_end;
    d->fog_density = c->fog_density;
    d->offset = c->polygon_offset_fill;
    d->offset_factor = c->offset_factor;
    d->offset_units = c->offset_units;
    d->point_size = c->point_size;
    d->line_smooth = c->line_smooth;
    d->stencil_test = c->stencil_test;

    /* the state key, kind of primitive left to the draw call */
    memset(k, 0, sizeof(*k));
    if (d->texture) {
        k->tex = d->texture->name;
        k->env = env_code(d->tex_env);
        k->tex_alpha = (unsigned char) (d->texture->has_alpha != 0);
    }
    if (d->blend) {
        k->blend_src = blend_code(d->blend_src);
        k->blend_dst = blend_code(d->blend_dst);
    }
    if (d->depth_test)
        k->flags |= SGL_KF_DEPTH_TEST;
    if (d->depth_write)
        k->flags |= SGL_KF_DEPTH_WRITE;
    if (c->lighting)
        k->flags |= SGL_KF_LIGHTING;
    if (d->smooth)
        k->flags |= SGL_KF_SMOOTH;
    if (d->fog)
        k->flags |= SGL_KF_FOG;
    if (d->offset) {
        k->flags |= SGL_KF_OFFSET;
        k->offset_factor = d->offset_factor;
        k->offset_units = d->offset_units;
    }
    if (c->cull_face)
        k->cull = c->cull_mode == GL_BACK ? SGL_CULL_BACK : c->cull_mode == GL_FRONT ? SGL_CULL_FRONT : SGL_CULL_BOTH;
    k->poly_mode = c->polygon_mode[0] == GL_LINE ? SGL_PM_LINE : SGL_PM_FILL;
    memcpy(k->vp, c->viewport, sizeof(k->vp));
    return d;
}
