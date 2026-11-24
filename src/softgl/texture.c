/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Texture objects: names, binding, image upload with the unpack alignment, filters and wrap modes, the texture
 * environment, and completeness. Every level is kept as 8-bit RGBA whatever the upload's format (alpha 255 for a
 * GL_RGB internal format), and each texture notes whether any of its texels has alpha under 255, so that blending
 * with an opaque texture can take an opaque path later. GL_TEXTURE_2D is the only target; borders are not supported.
 *
 * For the span functions (span.c) the upload also notes whether a level's texels are all one colour (the sky's are:
 * sampling it is then a constant, whatever the coordinates and the filter) and keeps an RGB565 copy of each level
 * without alpha, the colour a span writes where the texel is the fragment's colour as it is (the floor, the walls).
 */
#include <stdlib.h>
#include <string.h>

#include "sgl_raster.h"

/* ---- the table of named textures: open addressing, linear probing ---------------------------------------------- */

/* marks a slot whose texture was deleted, so that probing goes on past it */
static sgl_texture deleted_marker;
#define DELETED (&deleted_marker)

static unsigned slot_of(GLuint name, int cap)
{
    return (unsigned) (name * 2654435761u) & (unsigned) (cap - 1);
}

static sgl_texture *lookup(const struct softgl_context *c, GLuint name)
{
    unsigned i;
    if (name == 0)
        return c->tex_default;
    if (!c->tex_cap)
        return NULL;
    for (i = slot_of(name, c->tex_cap);; i = (i + 1) & (unsigned) (c->tex_cap - 1)) {
        sgl_texture *t = c->tex_table[i];
        if (!t)
            return NULL;
        if (t != DELETED && t->name == name)
            return t;
    }
}

/* Rebuilds the table at a size with room for 'live' entries, dropping deleted markers; 0 when out of memory */
static int rehash(struct softgl_context *c, int live)
{
    int cap = 16, i;
    sgl_texture **table;
    while (cap < live * 4)
        cap *= 2;
    table = (sgl_texture **) calloc((size_t) cap, sizeof(*table));
    if (!table)
        return 0;
    for (i = 0; i < c->tex_cap; i++) {
        sgl_texture *t = c->tex_table[i];
        unsigned j;
        if (!t || t == DELETED)
            continue;
        for (j = slot_of(t->name, cap); table[j]; j = (j + 1) & (unsigned) (cap - 1))
            ;
        table[j] = t;
    }
    free(c->tex_table);
    c->tex_table = table;
    c->tex_cap = cap;
    return 1;
}

static int used_slots(const struct softgl_context *c)
{
    int i, n = 0;
    for (i = 0; i < c->tex_cap; i++)
        n += c->tex_table[i] != NULL;
    return n;
}

/* A new texture object in its initial state, entered in the table; NULL when out of memory */
static sgl_texture *create(struct softgl_context *c, GLuint name)
{
    sgl_texture *t;
    unsigned i;
    if ((used_slots(c) + 1) * 2 > c->tex_cap && !rehash(c, c->tex_count + 1))
        return NULL;
    t = (sgl_texture *) calloc(1, sizeof(*t));
    if (!t)
        return NULL;
    t->name = name;
    t->min_filter = SGL_NEAREST_MIPMAP_LINEAR;
    t->mag_filter = GL_LINEAR;
    t->wrap_s = GL_REPEAT;
    t->wrap_t = GL_REPEAT;
    t->complete = -1;
    for (i = slot_of(name, c->tex_cap); c->tex_table[i] && c->tex_table[i] != DELETED;
         i = (i + 1) & (unsigned) (c->tex_cap - 1))
        ;
    c->tex_table[i] = t;
    c->tex_count++;
    return t;
}

static void free_levels(sgl_texture *t)
{
    int i;
    for (i = 0; i < SGL_MAX_TEXTURE_LEVELS; i++) {
        free(t->level[i].texels);
        free(t->level[i].rgb565);
        t->level[i].texels = NULL;
        t->level[i].rgb565 = NULL;
    }
}

void sgl_textures_free(struct softgl_context *c)
{
    int i;
    for (i = 0; i < c->tex_cap; i++) {
        sgl_texture *t = c->tex_table[i];
        if (t && t != DELETED) {
            free_levels(t);
            free(t);
        }
    }
    free(c->tex_table);
    c->tex_table = NULL;
    c->tex_cap = c->tex_count = 0;
    if (c->tex_default) {
        free_levels(c->tex_default);
        free(c->tex_default);
        c->tex_default = NULL;
    }
    c->tex_bound = NULL;
}

void sgl_textures_each(const struct softgl_context *c, void (*fn)(const sgl_texture *t, void *arg), void *arg)
{
    int i;
    fn(c->tex_default, arg);
    for (i = 0; i < c->tex_cap; i++) {
        const sgl_texture *t = c->tex_table[i];
        if (t && t != DELETED)
            fn(t, arg);
    }
}

/* ---- names and binding ----------------------------------------------------------------------------------------- */

void glGenTextures(GLsizei n, GLuint *textures)
{
    GLsizei i;
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glGenTextures");
    if (n < 0) {
        sgl_error(c, SGL_INVALID_VALUE, "glGenTextures");
        return;
    }
    for (i = 0; i < n; i++) {
        GLuint name = c->tex_next_name;
        while (name == 0 || lookup(c, name))
            name++;
        c->tex_next_name = name + 1;
        if (!create(c, name)) {
            sgl_error(c, SGL_OUT_OF_MEMORY, "glGenTextures");
            return;
        }
        textures[i] = name;
    }
}

void glDeleteTextures(GLsizei n, const GLuint *textures)
{
    GLsizei k;
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glDeleteTextures");
    if (n < 0) {
        sgl_error(c, SGL_INVALID_VALUE, "glDeleteTextures");
        return;
    }
    for (k = 0; k < n; k++) {
        GLuint name = textures[k];
        unsigned i;
        if (name == 0 || !c->tex_cap)
            continue;
        for (i = slot_of(name, c->tex_cap); c->tex_table[i]; i = (i + 1) & (unsigned) (c->tex_cap - 1)) {
            sgl_texture *t = c->tex_table[i];
            if (t == DELETED || t->name != name)
                continue;
            /* deleting the bound texture binds the default one */
            if (c->tex_bound == t) {
                c->tex_bound = c->tex_default;
                SGL_DIRTY(c);
            }
            free_levels(t);
            free(t);
            c->tex_table[i] = DELETED;
            c->tex_count--;
            break;
        }
    }
}

void glBindTexture(GLenum target, GLuint texture)
{
    sgl_texture *t;
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glBindTexture");
    if (target != GL_TEXTURE_2D) {
        sgl_error(c, SGL_INVALID_ENUM, "glBindTexture");
        return;
    }
    t = lookup(c, texture);
    if (!t) {
        /* binding an unused name creates the texture object */
        t = create(c, texture);
        if (!t) {
            sgl_error(c, SGL_OUT_OF_MEMORY, "glBindTexture");
            return;
        }
    }
    if (t != c->tex_bound) {
        c->tex_bound = t;
        SGL_DIRTY(c);
    }
}

/* ---- images ---------------------------------------------------------------------------------------------------- */

static int power_of_two_or_zero(int v)
{
    return (v & (v - 1)) == 0;
}

void glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border,
                  GLenum format, GLenum type, const GLvoid *pixels)
{
    GLenum internal;
    sgl_texture *t;
    sgl_teximage *img;
    unsigned char *texels = NULL;
    unsigned short *rgb565 = NULL;
    size_t bpp, stride, k, n = 0;
    int x, y, i, alpha = 0, constant = 0, first = -1;
    unsigned constant_texel = 0;
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glTexImage2D");
    if (target != GL_TEXTURE_2D || (format != GL_RGB && format != GL_RGBA) || type != GL_UNSIGNED_BYTE) {
        sgl_error(c, SGL_INVALID_ENUM, "glTexImage2D");
        return;
    }
    if (internalformat == 3 || internalformat == GL_RGB)
        internal = GL_RGB;
    else if (internalformat == 4 || internalformat == GL_RGBA)
        internal = GL_RGBA;
    else {
        sgl_error(c, SGL_INVALID_VALUE, "glTexImage2D");
        return;
    }
    if (level < 0 || level >= SGL_MAX_TEXTURE_LEVELS || width < 0 || height < 0 || width > SGL_MAX_TEXTURE_SIZE ||
        height > SGL_MAX_TEXTURE_SIZE || !power_of_two_or_zero(width) || !power_of_two_or_zero(height) ||
        border != 0) {
        sgl_error(c, SGL_INVALID_VALUE, "glTexImage2D");
        return;
    }
    if (width && height) {
        texels = (unsigned char *) malloc((size_t) width * (size_t) height * 4);
        if (!texels) {
            sgl_error(c, SGL_OUT_OF_MEMORY, "glTexImage2D");
            return;
        }
        bpp = format == GL_RGB ? 3 : 4;
        stride = (bpp * (size_t) width + (size_t) c->unpack_alignment - 1) / (size_t) c->unpack_alignment *
                 (size_t) c->unpack_alignment;
        for (y = 0; y < height; y++) {
            const unsigned char *src = pixels ? (const unsigned char *) pixels + stride * (size_t) y : NULL;
            unsigned char *dst = texels + (size_t) y * (size_t) width * 4;
            for (x = 0; x < width; x++, dst += 4) {
                if (!src) { /* no data: the contents are undefined, here opaque black */
                    dst[0] = dst[1] = dst[2] = 0;
                    dst[3] = 255;
                    continue;
                }
                dst[0] = src[0];
                dst[1] = src[1];
                dst[2] = src[2];
                dst[3] = bpp == 4 && internal == GL_RGBA ? src[3] : 255;
                alpha |= dst[3] != 255;
                src += bpp;
            }
        }
        /* all one colour? */
        n = (size_t) width * (size_t) height;
        constant = 1;
        for (k = 1; k < n && constant; k++)
            constant = texels[k * 4] == texels[0] && texels[k * 4 + 1] == texels[1] &&
                       texels[k * 4 + 2] == texels[2] && texels[k * 4 + 3] == texels[3];
        constant_texel = (unsigned) texels[0] | (unsigned) texels[1] << 8 | (unsigned) texels[2] << 16 |
                         (unsigned) texels[3] << 24;
        if (!alpha) {
            rgb565 = (unsigned short *) malloc(n * sizeof(*rgb565));
            if (!rgb565) {
                free(texels);
                sgl_error(c, SGL_OUT_OF_MEMORY, "glTexImage2D");
                return;
            }
            for (k = 0; k < n; k++)
                rgb565[k] = SGL_RGB565(texels[k * 4], texels[k * 4 + 1], texels[k * 4 + 2]);
        }
    }
    t = c->tex_bound;
    img = &t->level[level];
    free(img->texels);
    free(img->rgb565);
    img->w = width;
    img->h = height;
    img->internal = internal;
    img->texels = texels;
    img->rgb565 = rgb565;
    img->has_alpha = alpha;
    img->constant = constant;
    img->constant_texel = constant_texel;
    t->has_alpha = 0;
    for (i = 0; i < SGL_MAX_TEXTURE_LEVELS; i++)
        t->has_alpha |= t->level[i].texels && t->level[i].has_alpha;
    /* constant when every level there is has the same one colour */
    t->constant = 0;
    for (i = 0; i < SGL_MAX_TEXTURE_LEVELS; i++) {
        const sgl_teximage *l = &t->level[i];
        if (!l->texels)
            continue;
        if (first < 0) {
            first = i;
            t->constant = l->constant;
            t->constant_texel = l->constant_texel;
        } else if (!l->constant || l->constant_texel != t->constant_texel) {
            t->constant = 0;
        }
    }
    t->complete = -1;
    t->uploads++;
    SGL_DIRTY(c);
}

static int mipmapped(GLenum min_filter)
{
    return min_filter != GL_NEAREST && min_filter != GL_LINEAR;
}

int sgl_texture_complete(sgl_texture *t)
{
    int w, h, i;
    if (t->complete >= 0)
        return t->complete;
    t->complete = 0;
    w = t->level[0].w;
    h = t->level[0].h;
    if (!t->level[0].texels || w < 1 || h < 1)
        return 0;
    if (mipmapped(t->min_filter)) {
        /* every level down to 1x1, each half the size of the one before, in the same internal format */
        for (i = 1; w > 1 || h > 1; i++) {
            w = w > 1 ? w / 2 : 1;
            h = h > 1 ? h / 2 : 1;
            if (i >= SGL_MAX_TEXTURE_LEVELS || !t->level[i].texels || t->level[i].w != w || t->level[i].h != h ||
                t->level[i].internal != t->level[0].internal)
                return 0;
        }
    }
    t->complete = 1;
    return 1;
}

/* ---- parameters and the environment ---------------------------------------------------------------------------- */

void glTexParameteri(GLenum target, GLenum pname, GLint param)
{
    sgl_texture *t;
    GLenum p = (GLenum) param;
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glTexParameteri");
    if (target != GL_TEXTURE_2D) {
        sgl_error(c, SGL_INVALID_ENUM, "glTexParameteri");
        return;
    }
    t = c->tex_bound;
    switch (pname) {
    case GL_TEXTURE_MIN_FILTER:
        if (p != GL_NEAREST && p != GL_LINEAR && p != SGL_NEAREST_MIPMAP_NEAREST && p != GL_LINEAR_MIPMAP_NEAREST &&
            p != SGL_NEAREST_MIPMAP_LINEAR && p != GL_LINEAR_MIPMAP_LINEAR)
            break;
        t->min_filter = p;
        t->complete = -1;
        SGL_DIRTY(c);
        return;
    case GL_TEXTURE_MAG_FILTER:
        if (p != GL_NEAREST && p != GL_LINEAR)
            break;
        t->mag_filter = p;
        SGL_DIRTY(c);
        return;
    case GL_TEXTURE_WRAP_S:
    case GL_TEXTURE_WRAP_T:
        if (p != GL_CLAMP && p != GL_REPEAT && p != GL_CLAMP_TO_EDGE)
            break;
        if (pname == GL_TEXTURE_WRAP_S)
            t->wrap_s = p;
        else
            t->wrap_t = p;
        SGL_DIRTY(c);
        return;
    default:
        break;
    }
    sgl_error(c, SGL_INVALID_ENUM, "glTexParameteri");
}

/* GL_BLEND, the fourth environment, needs the environment colour, which the game never sets: not implemented */
void glTexEnvi(GLenum target, GLenum pname, GLint param)
{
    GLenum p = (GLenum) param;
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glTexEnvi");
    if (target != GL_TEXTURE_ENV || pname != GL_TEXTURE_ENV_MODE ||
        (p != GL_MODULATE && p != GL_DECAL && p != GL_REPLACE)) {
        sgl_error(c, SGL_INVALID_ENUM, "glTexEnvi");
        return;
    }
    c->tex_env_mode = p;
    SGL_DIRTY(c);
}

void glPixelStorei(GLenum pname, GLint param)
{
    SGL_CONTEXT(c);
    SGL_OUTSIDE_BEGIN(c, "glPixelStorei");
    if (pname != GL_UNPACK_ALIGNMENT && pname != SGL_PACK_ALIGNMENT) {
        sgl_error(c, SGL_INVALID_ENUM, "glPixelStorei");
        return;
    }
    if (param != 1 && param != 2 && param != 4 && param != 8) {
        sgl_error(c, SGL_INVALID_VALUE, "glPixelStorei");
        return;
    }
    if (pname == GL_UNPACK_ALIGNMENT)
        c->unpack_alignment = param;
    else
        c->pack_alignment = param;
}
