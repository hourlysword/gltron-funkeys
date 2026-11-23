/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Lights, the light model, materials, colour material and fog, and lighting itself: OpenGL 1.x's fixed-function
 * equation, per vertex.
 *
 * Light positions and spot directions are kept in eye coordinates, transformed by the modelview matrix of the moment
 * they are set, as OpenGL defines it. What lighting needs that is the same for every vertex of a draw call (the
 * enabled lights, their colours times the material's, the normal matrix, the half vectors of directional lights) is
 * worked out once per draw call (sgl_light_begin); a vertex is lit only when a primitive that uses it is drawn, and
 * only for the side the primitive shows (sgl_light_vertex). Materials set between glBegin and glEnd apply to the
 * whole primitive, not from the vertex on (the game never sets them there).
 */
#include <math.h>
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
    SGL_LIGHT_DIRTY(c);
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
        return;
    }
    SGL_LIGHT_DIRTY(c);
}

void glLightModelfv(GLenum pname, const GLfloat *params)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glLightModelfv");
    switch (pname) {
    case GL_LIGHT_MODEL_AMBIENT: memcpy(c->light_model_ambient, params, 4 * sizeof(float)); break;
    case GL_LIGHT_MODEL_LOCAL_VIEWER: c->light_model_local_viewer = params[0] != 0.0f; break;
    case GL_LIGHT_MODEL_TWO_SIDE: c->light_model_two_side = params[0] != 0.0f; break;
    default: sgl_error(c, SGL_INVALID_ENUM, "glLightModelfv"); return;
    }
    SGL_LIGHT_DIRTY(c);
}

void glLightModeli(GLenum pname, GLint param)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glLightModeli");
    switch (pname) {
    case GL_LIGHT_MODEL_LOCAL_VIEWER: c->light_model_local_viewer = param != 0; break;
    case GL_LIGHT_MODEL_TWO_SIDE: c->light_model_two_side = param != 0; break;
    default: sgl_error(c, SGL_INVALID_ENUM, "glLightModeli"); return; /* the ambient colour needs a vector */
    }
    SGL_LIGHT_DIRTY(c);
}

/* ---- materials ------------------------------------------------------------------------------------------------- */

static int face_ok(GLenum face)
{
    return face == GL_FRONT || face == GL_BACK || face == GL_FRONT_AND_BACK;
}

/* Sets one material property on the faces named; 0 for an unknown property */
static int set_material(struct softgl_context *c, GLenum face, GLenum pname, const float *v)
{
    int ok = 1;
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
        default: ok = 0; break;
        }
    }
    return ok;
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
    else
        SGL_LIGHT_DIRTY(c);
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
    SGL_LIGHT_DIRTY(c);
}

/* Under GL_COLOR_MATERIAL the material follows the current colour. The lighting itself takes the tracked colours
   from each vertex's own colour; this keeps the stored material as OpenGL defines it, for whoever reads it, and
   changes nothing the lighting set-up uses (it uses only the colours not tracked). */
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
    SGL_LIGHT_DIRTY(c);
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

/* ---- lighting -------------------------------------------------------------------------------------------------- */

static void normalize3(float *v)
{
    float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 0.0f) {
        l = 1.0f / l;
        v[0] *= l;
        v[1] *= l;
        v[2] *= l;
    }
}

static void mul3(float *d, const float *a, const float *b)
{
    d[0] = a[0] * b[0];
    d[1] = a[1] * b[1];
    d[2] = a[2] * b[2];
}

/* The material colours of one side that follow the vertex colour (SGL_TRACK_*) */
static int tracked(const struct softgl_context *c, int side)
{
    int t = 0;
    GLenum face = c->color_material_face;
    if (!c->color_material || (side == 0 && face == GL_BACK) || (side == 1 && face == GL_FRONT))
        return 0;
    switch (c->color_material_mode) {
    case GL_AMBIENT: t = SGL_TRACK_AMBIENT; break;
    case GL_DIFFUSE: t = SGL_TRACK_DIFFUSE; break;
    case GL_SPECULAR: t = SGL_TRACK_SPECULAR; break;
    case SGL_EMISSION: t = SGL_TRACK_EMISSION; break;
    default: t = SGL_TRACK_AMBIENT | SGL_TRACK_DIFFUSE; break; /* GL_AMBIENT_AND_DIFFUSE */
    }
    return t;
}

/* The normal matrix: the inverse transpose of the modelview's upper 3x3, row by row (normals are columns); the
   identity when that is singular */
static void normal_matrix(const float *m, float *nm)
{
    /* the 3x3 a (column-major in m): a[r][c] = m[c * 4 + r] */
    float a00 = m[0], a01 = m[4], a02 = m[8];
    float a10 = m[1], a11 = m[5], a12 = m[9];
    float a20 = m[2], a21 = m[6], a22 = m[10];
    float c00 = a11 * a22 - a12 * a21, c01 = a12 * a20 - a10 * a22, c02 = a10 * a21 - a11 * a20;
    float c10 = a02 * a21 - a01 * a22, c11 = a00 * a22 - a02 * a20, c12 = a01 * a20 - a00 * a21;
    float c20 = a01 * a12 - a02 * a11, c21 = a02 * a10 - a00 * a12, c22 = a00 * a11 - a01 * a10;
    float det = a00 * c00 + a01 * c01 + a02 * c02, inv;
    if (det == 0.0f) {
        memset(nm, 0, 9 * sizeof(float));
        nm[0] = nm[4] = nm[8] = 1.0f;
        return;
    }
    /* inverse = cofactors transposed / det; its transpose is the cofactor matrix / det */
    inv = 1.0f / det;
    nm[0] = c00 * inv; nm[1] = c01 * inv; nm[2] = c02 * inv;
    nm[3] = c10 * inv; nm[4] = c11 * inv; nm[5] = c12 * inv;
    nm[6] = c20 * inv; nm[7] = c21 * inv; nm[8] = c22 * inv;
}

const sgl_lighting *sgl_light_begin(struct softgl_context *c)
{
    sgl_lighting *L = &c->lighting_setup;
    int i, s;
    if (L->valid && L->mv_serial == c->mv_serial)
        return L;
    if (!L->valid) {
        L->n = 0;
        L->two_side = c->light_model_two_side;
        L->local_viewer = c->light_model_local_viewer;
        L->normalize = c->normalize;
        memcpy(L->model_ambient, c->light_model_ambient, sizeof(L->model_ambient));
        for (s = 0; s < 2; s++) {
            const sgl_material *m = &c->material[s];
            L->mat[s] = m;
            L->track[s] = tracked(c, s);
            L->shininess[s] = m->shininess;
            L->alpha[s] = m->diffuse[3];
            for (i = 0; i < 3; i++)
                L->scene[s][i] = m->emission[i] + c->light_model_ambient[i] * m->ambient[i];
        }
        for (i = 0; i < SGL_MAX_LIGHTS; i++) {
            const sgl_light *l = &c->light[i];
            sgl_lit_light *t;
            if (!c->light_enabled[i])
                continue;
            t = &L->light[L->n++];
            t->positional = l->position[3] != 0.0f;
            if (t->positional) {
                float iw = 1.0f / l->position[3];
                t->pos[0] = l->position[0] * iw;
                t->pos[1] = l->position[1] * iw;
                t->pos[2] = l->position[2] * iw;
            } else {
                memcpy(t->pos, l->position, 3 * sizeof(float));
                normalize3(t->pos);
                t->half[0] = t->pos[0];
                t->half[1] = t->pos[1];
                t->half[2] = t->pos[2] + 1.0f;
                normalize3(t->half);
            }
            memcpy(t->att, l->attenuation, sizeof(t->att));
            t->spot = l->spot_cutoff != 180.0f;
            if (t->spot) {
                memcpy(t->spot_dir, l->spot_direction, sizeof(t->spot_dir));
                normalize3(t->spot_dir);
                t->spot_cos = cosf(l->spot_cutoff * 0.017453292519943295f);
                t->spot_exp = l->spot_exponent;
            }
            memcpy(t->amb, l->ambient, 3 * sizeof(float));
            memcpy(t->dif, l->diffuse, 3 * sizeof(float));
            memcpy(t->spe, l->specular, 3 * sizeof(float));
            for (s = 0; s < 2; s++) {
                mul3(t->amb_m[s], t->amb, c->material[s].ambient);
                mul3(t->dif_m[s], t->dif, c->material[s].diffuse);
                mul3(t->spe_m[s], t->spe, c->material[s].specular);
            }
        }
        L->valid = 1;
    }
    memcpy(L->mv, sgl_modelview(c), sizeof(L->mv));
    normal_matrix(L->mv, L->nm);
    L->mv_serial = c->mv_serial;
    return L;
}

void sgl_light_vertex(const sgl_lighting *L, sgl_cvert *v, int side)
{
    const float *m = L->mv, *nm = L->nm, *o = v->obj;
    const sgl_material *mat = L->mat[side];
    const int track = L->track[side];
    const float *ma = track & SGL_TRACK_AMBIENT ? v->col : mat->ambient;
    const float *md = track & SGL_TRACK_DIFFUSE ? v->col : mat->diffuse;
    const float *ms = track & SGL_TRACK_SPECULAR ? v->col : mat->specular;
    float e[4], n[3], c[3], *out = v->lit[side];
    int i, k;

    /* the vertex in eye space */
    for (k = 0; k < 4; k++)
        e[k] = m[k] * o[0] + m[4 + k] * o[1] + m[8 + k] * o[2] + m[12 + k] * o[3];
    if (e[3] != 1.0f && e[3] != 0.0f) {
        float iw = 1.0f / e[3];
        e[0] *= iw;
        e[1] *= iw;
        e[2] *= iw;
    }
    /* its normal; seen from the back (two-sided lighting), turned round */
    for (k = 0; k < 3; k++)
        n[k] = nm[3 * k] * v->nrm[0] + nm[3 * k + 1] * v->nrm[1] + nm[3 * k + 2] * v->nrm[2];
    if (L->normalize)
        normalize3(n);
    if (side) {
        n[0] = -n[0];
        n[1] = -n[1];
        n[2] = -n[2];
    }

    /* emission and the light model's ambient light */
    if (track & (SGL_TRACK_AMBIENT | SGL_TRACK_EMISSION)) {
        const float *me = track & SGL_TRACK_EMISSION ? v->col : mat->emission;
        for (k = 0; k < 3; k++)
            c[k] = me[k] + L->model_ambient[k] * ma[k];
    } else {
        memcpy(c, L->scene[side], sizeof(c));
    }

    for (i = 0; i < L->n; i++) {
        const sgl_lit_light *t = &L->light[i];
        float vp[3], coef = 1.0f, ndl;
        if (t->positional) {
            float d2, d, inv;
            vp[0] = t->pos[0] - e[0];
            vp[1] = t->pos[1] - e[1];
            vp[2] = t->pos[2] - e[2];
            d2 = vp[0] * vp[0] + vp[1] * vp[1] + vp[2] * vp[2];
            d = sqrtf(d2);
            if (d > 0.0f) {
                inv = 1.0f / d;
                vp[0] *= inv;
                vp[1] *= inv;
                vp[2] *= inv;
            }
            if (t->att[0] != 1.0f || t->att[1] != 0.0f || t->att[2] != 0.0f)
                coef = 1.0f / (t->att[0] + t->att[1] * d + t->att[2] * d2);
        } else {
            vp[0] = t->pos[0];
            vp[1] = t->pos[1];
            vp[2] = t->pos[2];
        }
        if (t->spot) {
            /* the cosine between the spot's direction and the way to the vertex */
            float sd = -(vp[0] * t->spot_dir[0] + vp[1] * t->spot_dir[1] + vp[2] * t->spot_dir[2]);
            if (sd < t->spot_cos)
                continue;
            coef *= t->spot_exp != 0.0f ? powf(sd, t->spot_exp) : 1.0f;
        }
        /* ambient */
        if (track & SGL_TRACK_AMBIENT) {
            for (k = 0; k < 3; k++)
                c[k] += coef * t->amb[k] * ma[k];
        } else {
            for (k = 0; k < 3; k++)
                c[k] += coef * t->amb_m[side][k];
        }
        ndl = n[0] * vp[0] + n[1] * vp[1] + n[2] * vp[2];
        if (ndl > 0.0f) {
            float h[3], ndh;
            const float *hv = h;
            /* diffuse */
            if (track & SGL_TRACK_DIFFUSE) {
                for (k = 0; k < 3; k++)
                    c[k] += coef * ndl * t->dif[k] * md[k];
            } else {
                for (k = 0; k < 3; k++)
                    c[k] += coef * ndl * t->dif_m[side][k];
            }
            /* specular, from the half vector between the light and the eye */
            if (L->local_viewer) {
                float ve[3];
                ve[0] = -e[0];
                ve[1] = -e[1];
                ve[2] = -e[2];
                normalize3(ve);
                h[0] = vp[0] + ve[0];
                h[1] = vp[1] + ve[1];
                h[2] = vp[2] + ve[2];
                normalize3(h);
            } else if (t->positional) {
                h[0] = vp[0];
                h[1] = vp[1];
                h[2] = vp[2] + 1.0f;
                normalize3(h);
            } else {
                hv = t->half;
            }
            ndh = n[0] * hv[0] + n[1] * hv[1] + n[2] * hv[2];
            if (ndh > 0.0f) {
                float sp = L->shininess[side] != 0.0f ? powf(ndh, L->shininess[side]) : 1.0f;
                if (track & SGL_TRACK_SPECULAR) {
                    for (k = 0; k < 3; k++)
                        c[k] += coef * sp * t->spe[k] * ms[k];
                } else {
                    for (k = 0; k < 3; k++)
                        c[k] += coef * sp * t->spe_m[side][k];
                }
            }
        }
    }
    for (k = 0; k < 3; k++)
        out[k] = c[k] < 0.0f ? 0.0f : c[k] > 1.0f ? 1.0f : c[k];
    out[3] = track & SGL_TRACK_DIFFUSE ? v->col[3] : L->alpha[side];
    out[3] = out[3] < 0.0f ? 0.0f : out[3] > 1.0f ? 1.0f : out[3];
    v->flags |= SGL_CV_LIT << side;
}
