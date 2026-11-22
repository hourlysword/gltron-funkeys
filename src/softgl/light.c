/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Lights, the light model, materials, colour material and fog. The state is validated and kept as OpenGL defines it
 * (light positions and spot directions in eye coordinates, transformed when they are set) for the lighting stage;
 * this stage lights nothing.
 */
#include <string.h>

#include "sgl_internal.h"

static void set4(float *d, float a, float b, float c, float e)
{
    d[0] = a;
    d[1] = b;
    d[2] = c;
    d[3] = e;
}

void sgl_light_init(struct softgl_context *c)
{
    int i, f;
    for (i = 0; i < SGL_MAX_LIGHTS; i++) {
        sgl_light *l = &c->light[i];
        float on = i == 0 ? 1.0f : 0.0f;
        set4(l->ambient, 0.0f, 0.0f, 0.0f, 1.0f);
        set4(l->diffuse, on, on, on, 1.0f);
        set4(l->specular, on, on, on, 1.0f);
        set4(l->position, 0.0f, 0.0f, 1.0f, 0.0f);
        l->spot_direction[0] = 0.0f;
        l->spot_direction[1] = 0.0f;
        l->spot_direction[2] = -1.0f;
        l->spot_exponent = 0.0f;
        l->spot_cutoff = 180.0f;
        l->attenuation[0] = 1.0f;
        l->attenuation[1] = 0.0f;
        l->attenuation[2] = 0.0f;
    }
    set4(c->light_model_ambient, 0.2f, 0.2f, 0.2f, 1.0f);
    for (f = 0; f < 2; f++) {
        sgl_material *m = &c->material[f];
        set4(m->ambient, 0.2f, 0.2f, 0.2f, 1.0f);
        set4(m->diffuse, 0.8f, 0.8f, 0.8f, 1.0f);
        set4(m->specular, 0.0f, 0.0f, 0.0f, 1.0f);
        set4(m->emission, 0.0f, 0.0f, 0.0f, 1.0f);
        m->shininess = 0.0f;
    }
    c->color_material_face = GL_FRONT_AND_BACK;
    c->color_material_mode = GL_AMBIENT_AND_DIFFUSE;
    c->fog_mode = SGL_EXP;
    c->fog_density = 1.0f;
    c->fog_start = 0.0f;
    c->fog_end = 1.0f;
}

/* ---- lights ---------------------------------------------------------------------------------------------------- */

void glLightfv(GLenum light, GLenum pname, const GLfloat *params)
{
    sgl_light *l;
    const float *mv;
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glLightfv");
    if (light < GL_LIGHT0 || light >= GL_LIGHT0 + SGL_MAX_LIGHTS) {
        sgl_error(c, SGL_INVALID_ENUM, "glLightfv");
        return;
    }
    l = &c->light[light - GL_LIGHT0];
    mv = sgl_modelview(c);
    switch (pname) {
    case GL_AMBIENT: memcpy(l->ambient, params, 4 * sizeof(float)); break;
    case GL_DIFFUSE: memcpy(l->diffuse, params, 4 * sizeof(float)); break;
    case GL_SPECULAR: memcpy(l->specular, params, 4 * sizeof(float)); break;
    case GL_POSITION:
        /* kept in eye coordinates: the modelview matrix of this moment applies */
        sgl_mat_apply(mv, params, l->position);
        break;
    case SGL_SPOT_DIRECTION: {
        int i;
        for (i = 0; i < 3; i++)
            l->spot_direction[i] = mv[i] * params[0] + mv[4 + i] * params[1] + mv[8 + i] * params[2];
        break;
    }
    case SGL_SPOT_EXPONENT:
        if (params[0] < 0.0f || params[0] > 128.0f) {
            sgl_error(c, SGL_INVALID_VALUE, "glLightfv");
            return;
        }
        l->spot_exponent = params[0];
        break;
    case SGL_SPOT_CUTOFF:
        if ((params[0] < 0.0f || params[0] > 90.0f) && params[0] != 180.0f) {
            sgl_error(c, SGL_INVALID_VALUE, "glLightfv");
            return;
        }
        l->spot_cutoff = params[0];
        break;
    case SGL_CONSTANT_ATTENUATION:
    case SGL_LINEAR_ATTENUATION:
    case SGL_QUADRATIC_ATTENUATION:
        if (params[0] < 0.0f) {
            sgl_error(c, SGL_INVALID_VALUE, "glLightfv");
            return;
        }
        l->attenuation[pname - SGL_CONSTANT_ATTENUATION] = params[0];
        break;
    default:
        sgl_error(c, SGL_INVALID_ENUM, "glLightfv");
        break;
    }
}

void glLightModelfv(GLenum pname, const GLfloat *params)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glLightModelfv");
    switch (pname) {
    case GL_LIGHT_MODEL_AMBIENT: memcpy(c->light_model_ambient, params, 4 * sizeof(float)); break;
    case GL_LIGHT_MODEL_LOCAL_VIEWER: c->light_model_local_viewer = params[0] != 0.0f; break;
    case GL_LIGHT_MODEL_TWO_SIDE: c->light_model_two_side = params[0] != 0.0f; break;
    default: sgl_error(c, SGL_INVALID_ENUM, "glLightModelfv"); break;
    }
}

void glLightModeli(GLenum pname, GLint param)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glLightModeli");
    switch (pname) {
    case GL_LIGHT_MODEL_LOCAL_VIEWER: c->light_model_local_viewer = param != 0; break;
    case GL_LIGHT_MODEL_TWO_SIDE: c->light_model_two_side = param != 0; break;
    default: sgl_error(c, SGL_INVALID_ENUM, "glLightModeli"); break; /* the ambient colour needs a vector */
    }
}

/* ---- materials ------------------------------------------------------------------------------------------------- */

static int face_ok(GLenum face)
{
    return face == GL_FRONT || face == GL_BACK || face == GL_FRONT_AND_BACK;
}

/* Sets one material property on the faces named; 0 for an unknown property */
static int set_material(struct softgl_context *c, GLenum face, GLenum pname, const float *v)
{
    int f;
    for (f = 0; f < 2; f++) {
        sgl_material *m = &c->material[f];
        if ((f == 0 && face == GL_BACK) || (f == 1 && face == GL_FRONT))
            continue;
        switch (pname) {
        case GL_AMBIENT: memcpy(m->ambient, v, 4 * sizeof(float)); break;
        case GL_DIFFUSE: memcpy(m->diffuse, v, 4 * sizeof(float)); break;
        case GL_SPECULAR: memcpy(m->specular, v, 4 * sizeof(float)); break;
        case SGL_EMISSION: memcpy(m->emission, v, 4 * sizeof(float)); break;
        case GL_AMBIENT_AND_DIFFUSE:
            memcpy(m->ambient, v, 4 * sizeof(float));
            memcpy(m->diffuse, v, 4 * sizeof(float));
            break;
        case GL_SHININESS: m->shininess = v[0]; break;
        default: return 0;
        }
    }
    return 1;
}

/* glMaterial is one of the commands allowed between glBegin and glEnd */
void glMaterialfv(GLenum face, GLenum pname, const GLfloat *params)
{
    SGL_CONTEXT(c);
    if (!face_ok(face)) {
        sgl_error(c, SGL_INVALID_ENUM, "glMaterialfv");
        return;
    }
    if (pname == GL_SHININESS && (params[0] < 0.0f || params[0] > 128.0f)) {
        sgl_error(c, SGL_INVALID_VALUE, "glMaterialfv");
        return;
    }
    if (!set_material(c, face, pname, params))
        sgl_error(c, SGL_INVALID_ENUM, "glMaterialfv");
}

void glMaterialf(GLenum face, GLenum pname, GLfloat param)
{
    SGL_CONTEXT(c);
    if (!face_ok(face) || pname != GL_SHININESS) {
        sgl_error(c, SGL_INVALID_ENUM, "glMaterialf");
        return;
    }
    if (param < 0.0f || param > 128.0f) {
        sgl_error(c, SGL_INVALID_VALUE, "glMaterialf");
        return;
    }
    set_material(c, face, pname, &param);
}

void sgl_color_material_apply(struct softgl_context *c)
{
    if (c->color_material)
        set_material(c, c->color_material_face, c->color_material_mode, c->color);
}

void glColorMaterial(GLenum face, GLenum mode)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glColorMaterial");
    if (!face_ok(face) || (mode != GL_AMBIENT && mode != GL_DIFFUSE && mode != GL_SPECULAR && mode != SGL_EMISSION &&
                           mode != GL_AMBIENT_AND_DIFFUSE)) {
        sgl_error(c, SGL_INVALID_ENUM, "glColorMaterial");
        return;
    }
    c->color_material_face = face;
    c->color_material_mode = mode;
    sgl_color_material_apply(c);
}

/* ---- fog ------------------------------------------------------------------------------------------------------- */

static void set_fog(struct softgl_context *c, GLenum pname, const float *v, int vector, const char *name)
{
    switch (pname) {
    case GL_FOG_MODE: {
        GLenum mode = (GLenum) v[0];
        if (mode != GL_LINEAR && mode != SGL_EXP && mode != SGL_EXP2) {
            sgl_error(c, SGL_INVALID_ENUM, name);
            return;
        }
        c->fog_mode = mode;
        break;
    }
    case SGL_FOG_DENSITY:
        if (v[0] < 0.0f) {
            sgl_error(c, SGL_INVALID_VALUE, name);
            return;
        }
        c->fog_density = v[0];
        break;
    case GL_FOG_START: c->fog_start = v[0]; break;
    case GL_FOG_END: c->fog_end = v[0]; break;
    case GL_FOG_COLOR: {
        int i;
        if (!vector) { /* the colour cannot be set with glFogi */
            sgl_error(c, SGL_INVALID_ENUM, name);
            return;
        }
        for (i = 0; i < 4; i++)
            c->fog_color[i] = v[i] < 0.0f ? 0.0f : v[i] > 1.0f ? 1.0f : v[i];
        break;
    }
    default:
        sgl_error(c, SGL_INVALID_ENUM, name);
        return;
    }
    SGL_DIRTY(c);
}

void glFogfv(GLenum pname, const GLfloat *params)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glFogfv");
    set_fog(c, pname, params, 1, "glFogfv");
}

void glFogi(GLenum pname, GLint param)
{
    float v = (float) param;
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glFogi");
    set_fog(c, pname, &v, 0, "glFogi");
}
