/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * softgl's internals: the context with all of OpenGL's state, and the functions the library's parts call in one
 * another. Back ends read the context through sgl_draw_state.ctx; the tests use it too.
 */
#ifndef SGL_INTERNAL_H
#define SGL_INTERNAL_H

#include <stddef.h>

#include "SDL_opengl.h"
#include "softgl.h"
#include "sgl_backend.h"

/* ---- OpenGL values the library accepts that the game never names (so SDL_opengl.h leaves them out) ----------- */

#define SGL_INVALID_ENUM 0x0500
#define SGL_INVALID_VALUE 0x0501
#define SGL_INVALID_OPERATION 0x0502
#define SGL_STACK_OVERFLOW 0x0503
#define SGL_STACK_UNDERFLOW 0x0504
#define SGL_OUT_OF_MEMORY 0x0505

#define SGL_ZERO 0x0000
#define SGL_SRC_COLOR 0x0300
#define SGL_ONE_MINUS_SRC_COLOR 0x0301
#define SGL_DST_ALPHA 0x0304
#define SGL_ONE_MINUS_DST_ALPHA 0x0305
#define SGL_DST_COLOR 0x0306
#define SGL_ONE_MINUS_DST_COLOR 0x0307
#define SGL_SRC_ALPHA_SATURATE 0x0308

#define SGL_NEVER 0x0200
#define SGL_LESS 0x0201
#define SGL_EQUAL 0x0202
#define SGL_LEQUAL 0x0203
#define SGL_NOTEQUAL 0x0205
#define SGL_GEQUAL 0x0206
#define SGL_ALWAYS 0x0207
#define SGL_KEEP 0x1E00
#define SGL_INCR 0x1E02
#define SGL_DECR 0x1E03
#define SGL_INVERT 0x150A

#define SGL_EMISSION 0x1600
#define SGL_SPOT_DIRECTION 0x1204
#define SGL_SPOT_EXPONENT 0x1205
#define SGL_SPOT_CUTOFF 0x1206
#define SGL_CONSTANT_ATTENUATION 0x1207
#define SGL_LINEAR_ATTENUATION 0x1208
#define SGL_QUADRATIC_ATTENUATION 0x1209
#define SGL_FOG_DENSITY 0x0B62
#define SGL_EXP 0x0800
#define SGL_EXP2 0x0801

#define SGL_MATRIX_MODE 0x0BA0
#define SGL_VIEWPORT 0x0BA2
#define SGL_MODELVIEW_STACK_DEPTH 0x0BA3
#define SGL_PROJECTION_STACK_DEPTH 0x0BA4
#define SGL_PROJECTION_MATRIX 0x0BA7
#define SGL_MAX_LIGHTS_QUERY 0x0D31
#define SGL_MAX_MODELVIEW_STACK_DEPTH 0x0D36
#define SGL_MAX_PROJECTION_STACK_DEPTH 0x0D38
#define SGL_MAX_VIEWPORT_DIMS 0x0D3A
#define SGL_TEXTURE_BINDING_2D 0x8069
#define SGL_PACK_ALIGNMENT 0x0D05

#define SGL_NEAREST_MIPMAP_NEAREST 0x2700
#define SGL_NEAREST_MIPMAP_LINEAR 0x2702

/* ---- limits --------------------------------------------------------------------------------------------------- */

#define SGL_MAX_LIGHTS 8
#define SGL_MODELVIEW_DEPTH 32   /* OpenGL asks for at least 32 */
#define SGL_PROJECTION_DEPTH 32  /* at least 2 */
#define SGL_MAX_TEXTURE_SIZE 256 /* the game's largest textures; it skips larger levels itself */
#define SGL_MAX_TEXTURE_LEVELS 9 /* 256 down to 1 */
#define SGL_MAX_VIEWPORT SOFTGL_MAX_SIZE

/* ---- textures ------------------------------------------------------------------------------------------------- */

typedef struct sgl_teximage {
    int w, h;               /* 0: not defined */
    GLenum internal;        /* GL_RGB or GL_RGBA (the internal format asked for) */
    unsigned char *texels;  /* w * h texels of 8-bit RGBA, row 0 first as uploaded (t = 0) */
    unsigned short *rgb565; /* the same texels as RGB565 (truncated), for a level without alpha; else NULL */
    int has_alpha;          /* a texel with alpha under 255 */
    int constant;           /* every texel the same: constant_texel */
    unsigned constant_texel; /* red | green << 8 | blue << 16 | alpha << 24 */
} sgl_teximage;

typedef struct sgl_texture {
    GLuint name;
    sgl_teximage level[SGL_MAX_TEXTURE_LEVELS];
    GLenum min_filter, mag_filter;
    GLenum wrap_s, wrap_t;
    int has_alpha;          /* some level has a texel with alpha under 255: blending it is not opaque */
    int constant;           /* every texel of every level the same: constant_texel (as sgl_teximage) */
    unsigned constant_texel;
    int complete;           /* complete for its filters (else texturing with it is off); -1: not yet known */
    unsigned uploads;       /* glTexImage2D calls */
} sgl_texture;

/* Completeness as OpenGL 1.x defines it, cached */
int sgl_texture_complete(sgl_texture *t);
/* Frees every texture of a context */
void sgl_textures_free(struct softgl_context *c);
/* Calls fn for every texture object (the default one, name 0, included), in no particular order */
void sgl_textures_each(const struct softgl_context *c, void (*fn)(const sgl_texture *t, void *arg), void *arg);

/* ---- lighting ------------------------------------------------------------------------------------------------- */

typedef struct sgl_light {
    float ambient[4], diffuse[4], specular[4];
    float position[4];        /* in eye coordinates: transformed by the modelview matrix when set */
    float spot_direction[3];  /* in eye coordinates */
    float spot_exponent, spot_cutoff;
    float attenuation[3];     /* constant, linear, quadratic */
} sgl_light;

typedef struct sgl_material {
    float ambient[4], diffuse[4], specular[4], emission[4];
    float shininess;
} sgl_material;

/* One enabled light as the vertices of a draw call see it (light.c) */
typedef struct sgl_lit_light {
    int positional;
    float pos[3];             /* positional: where it is; directional: the unit vector towards it */
    float half[3];            /* directional, viewer at infinity: the unit half vector, the same for every vertex */
    float att[3];             /* attenuation (positional lights) */
    int spot;                 /* a spot light: cutoff under 180 degrees */
    float spot_dir[3], spot_cos, spot_exp;
    float amb[3], dif[3], spe[3];          /* the light's colours */
    float amb_m[2][3], dif_m[2][3], spe_m[2][3]; /* the same times the material of each side (not tracked ones) */
} sgl_lit_light;

/* Lighting worked out once per draw call: what does not change from one vertex to the next (light.c) */
typedef struct sgl_lighting {
    int valid;                /* made for the current lighting state... */
    unsigned mv_serial;       /* ...and modelview matrix */
    int n;                    /* enabled lights */
    sgl_lit_light light[SGL_MAX_LIGHTS];
    float mv[16];             /* the modelview matrix */
    float nm[9];              /* the inverse transpose of its upper 3x3, row by row: normals to eye space */
    int normalize, two_side, local_viewer;
    int track[2];             /* per side: the SGL_TRACK_* material colours that follow the vertex colour */
    float scene[2][3];        /* per side: emission + the light model's ambient times the material's (untracked) */
    float shininess[2], alpha[2];
    float model_ambient[3];
    const sgl_material *mat[2];
} sgl_lighting;

#define SGL_TRACK_AMBIENT 1
#define SGL_TRACK_DIFFUSE 2
#define SGL_TRACK_SPECULAR 4
#define SGL_TRACK_EMISSION 8

/* ---- vertices ------------------------------------------------------------------------------------------------- */

/* A client vertex array (glVertexPointer and the others) */
typedef struct sgl_array {
    int enabled;
    GLint size;
    GLenum type;
    GLsizei stride;          /* as given: 0 means tightly packed */
    const unsigned char *ptr;
} sgl_array;

/* A vertex after the vertex stage, in clip space, as primitive assembly and clipping use it. The vertex stage only
   places it; what depends on the side it is seen from or is needed only for drawing (lighting, the fog coordinate, the
   window position) is worked out when a primitive that uses it is drawn, and kept here for the next one. */
typedef struct sgl_cvert {
    float x, y, z, w;        /* clip coordinates */
    unsigned clip;           /* SGL_CLIP_* planes the vertex is outside of */
    unsigned flags;          /* SGL_CV_*: what is worked out below */
    float obj[4];            /* object position (kept only for a draw call with lighting or fog, which read it) */
    float nrm[3];            /* object normal (the same) */
    float col[4];            /* colour, RGBA as given (or, with SGL_CV_FINAL, the colour to draw with); unclamped */
    float s, t;              /* texture coordinates */
    float win[4];            /* window x, y (downwards), z and 1/w (SGL_CV_WIN) */
    float lit[2][4];         /* the lit colour seen from the front and from the back (SGL_CV_LIT) */
    float fogc;              /* the fog coordinate, |z| in eye space (SGL_CV_FOG) */
} sgl_cvert;

#define SGL_CV_WIN 0x01      /* win is set */
#define SGL_CV_LIT 0x02      /* lit[0] is set; SGL_CV_LIT << 1: lit[1] */
#define SGL_CV_FOG 0x08      /* fogc is set */
#define SGL_CV_FINAL 0x10    /* col is the colour to draw with (a vertex made by clipping) */

#define SGL_CLIP_LEFT 0x01   /* x < -w */
#define SGL_CLIP_RIGHT 0x02  /* x > w */
#define SGL_CLIP_BOTTOM 0x04 /* y < -w */
#define SGL_CLIP_TOP 0x08    /* y > w */
#define SGL_CLIP_NEAR 0x10   /* z < -w */
#define SGL_CLIP_FAR 0x20    /* z > w */

/* ---- the context ---------------------------------------------------------------------------------------------- */

struct sgl_stats;

struct softgl_context {
    int width, height;

    GLenum error;               /* the first error since glGetError, GL_NO_ERROR for none */

    /* capabilities */
    unsigned char blend, cull_face, depth_test, fog, lighting, line_smooth, normalize, polygon_offset_fill;
    unsigned char stencil_test, texture_2d, color_material;
    unsigned char light_enabled[SGL_MAX_LIGHTS];

    /* rasterisation and fragment state */
    int viewport[4];
    float clear_color[4];
    GLint clear_stencil;
    GLenum blend_src, blend_dst;
    GLboolean depth_mask;
    GLenum cull_mode;
    GLenum shade_model;
    GLenum polygon_mode[2];     /* front, back */
    float offset_factor, offset_units;
    float point_size;

    /* stencil: kept and queryable, never applied (softgl has no stencil buffer and never will) */
    GLenum stencil_func;
    GLint stencil_ref;
    GLuint stencil_mask;
    GLenum stencil_fail, stencil_zfail, stencil_zpass;

    /* fog */
    GLenum fog_mode;
    float fog_color[4];
    float fog_density, fog_start, fog_end;

    /* lighting */
    sgl_light light[SGL_MAX_LIGHTS];
    float light_model_ambient[4];
    int light_model_local_viewer, light_model_two_side;
    sgl_material material[2];   /* front, back */
    GLenum color_material_face, color_material_mode;
    sgl_lighting lighting_setup; /* rebuilt per draw call when the lighting state or the modelview changed */

    /* matrices */
    GLenum matrix_mode;
    float modelview[SGL_MODELVIEW_DEPTH][16];
    float projection[SGL_PROJECTION_DEPTH][16];
    int modelview_depth, projection_depth; /* entries in use, 1 at least */
    float mvp[16];              /* projection * modelview */
    int mvp_dirty;
    unsigned mv_serial;         /* changes with the modelview matrix */

    /* current vertex attributes */
    float color[4], normal[3], texcoord[2];

    /* immediate mode: the vertices of the open glBegin, after the vertex stage, and what the stage takes from the
       state, which cannot change before glEnd (the matrix, whether the object position and normal are kept) */
    int in_begin;
    GLenum begin_mode;
    sgl_cvert *imm;
    int imm_count, imm_cap;
    const float *imm_mvp;
    int imm_keep;

    /* vertex arrays, and glDrawElements' transformed vertices (xf, stamped with the call they belong to) and its
       indices into them */
    sgl_array vertex_array, normal_array, color_array, texcoord_array;
    sgl_cvert *xf;
    unsigned *xf_stamp;
    int *xf_list;               /* the slots of xf a call puts through the vertex stage */
    int xf_cap, xf_stamp_cap, xf_list_cap;
    unsigned xf_serial;
    int *idx;
    int idx_cap;

    /* textures: an open-addressing table of the named ones, the default (name 0) and the bound one */
    sgl_texture **tex_table;
    int tex_cap, tex_count;
    GLuint tex_next_name;
    sgl_texture *tex_default;
    sgl_texture *tex_bound;
    GLenum tex_env_mode;
    GLint unpack_alignment, pack_alignment;

    /* scratch for clipping polygons and for their vertices in window space */
    sgl_cvert *clip_buf[2];
    int clip_cap[2];
    sgl_vertex *win;
    int win_cap;
    sgl_cvert **poly;           /* the vertices of a GL_POLYGON */
    int poly_cap;

    /* the draw state handed to the back end, rebuilt when draw_dirty */
    sgl_draw_state draw;
    int draw_dirty;
    unsigned draw_version;

    sgl_backend *backend;
    struct sgl_stats *stats;    /* NULL: no statistics */
};

/* The current context (softgl_make_current) */
extern struct softgl_context *sgl_current;

/* Records an error: the first one stays until glGetError. With SOFTGL_DEBUG set in the environment every error is
   printed with the function it came from. */
void sgl_error(struct softgl_context *c, GLenum error, const char *where);

/* The context state changed in a way the draw state depends on */
#define SGL_DIRTY(c) ((c)->draw_dirty = 1)

/* The draw state, rebuilt if needed (state.c) */
const sgl_draw_state *sgl_get_draw_state(struct softgl_context *c);

/* Initial state of a new context (state.c, matrix.c, light.c) */
void sgl_state_init(struct softgl_context *c);
void sgl_matrix_init(struct softgl_context *c);
void sgl_light_init(struct softgl_context *c);

/* Material tracking of the current colour under GL_COLOR_MATERIAL (light.c) */
void sgl_color_material_apply(struct softgl_context *c);

/* The lighting state changed: the per-draw lighting set-up is to be made again */
#define SGL_LIGHT_DIRTY(c) ((c)->lighting_setup.valid = 0)

/* Lighting for a draw call: brings c->lighting_setup up to date (light.c) */
const sgl_lighting *sgl_light_begin(struct softgl_context *c);
/* Lights one vertex for one side (0 front, 1 back) into v->lit[side], as OpenGL 1.x's fixed function does */
void sgl_light_vertex(const sgl_lighting *L, sgl_cvert *v, int side);

/* ---- matrices (matrix.c) -------------------------------------------------------------------------------------- */

/* r = a * b, column-major 4x4 (r may not be a or b) */
void sgl_mat_mul(float *r, const float *a, const float *b);
void sgl_mat_identity(float *m);
/* out = m * v for a 4-vector */
void sgl_mat_apply(const float *m, const float *v, float *out);
/* The top of the modelview stack */
const float *sgl_modelview(const struct softgl_context *c);
/* projection * modelview, kept up to date */
const float *sgl_mvp(struct softgl_context *c);

/* ---- primitives (prim.c) ---------------------------------------------------------------------------------------- */

/* Assembles and draws the primitives of one draw call: 'mode' over n positions, the k-th vertex being
   verts[idx ? idx[k] : k]. nxf: the vertices that went through the vertex stage for it (statistics). The vertices
   keep what is worked out for them while they are drawn (lighting, window positions). */
void sgl_draw_prims(struct softgl_context *c, GLenum mode, sgl_cvert *verts, const int *idx, int n, int nxf);

/* A buffer of 'size'-byte elements holding at least 'need' of them: buf itself when it is large enough (its capacity
   in *cap), else buf reallocated with *cap updated. NULL when out of memory, buf then left as it was. */
void *sgl_reserve(void *buf, int *cap, int need, size_t size);

/* ---- statistics (stats.c) ------------------------------------------------------------------------------------- */

#define SGL_HIST_BUCKETS 7      /* triangle area under 1, 1-4, 4-16, 16-64, 64-256, 256-1024, over 1024 pixels */

/* One row of statistics: a state key's counters over one frame */
typedef struct sgl_stats_row {
    sgl_key key;
    unsigned draws;             /* glBegin/glEnd pairs and glDrawElements calls (clears: glClear calls) */
    unsigned verts;             /* vertices through the vertex stage */
    unsigned prims;             /* primitives assembled: triangles (a quad is two), lines or points */
    unsigned tri_outside;       /* triangles wholly outside the view volume */
    unsigned tri_culled;        /* triangles culled as facing away */
    unsigned tri_clipped;       /* triangles that crossed the view volume's boundary and were clipped */
    unsigned tri_empty;         /* filled triangles left that cover no pixel centre */
    unsigned tri_drawn;         /* filled triangles left that cover one or more */
    unsigned px;                /* pixels covered by the triangles drawn, inside the viewport (clears: cleared) */
    unsigned rows;              /* pixel rows the triangles drawn span, summed */
    unsigned px_cut;            /* pixel centres of those triangles outside the viewport, not counted in px */
    unsigned z_tested;          /* pixels of triangles, lines and points that went through the depth test */
    unsigned z_passed;          /* those that passed it */
    unsigned hist_tris[SGL_HIST_BUCKETS]; /* triangles handed to the rasteriser (after clipping) by area */
    unsigned hist_px[SGL_HIST_BUCKETS];   /* and the pixels they cover */
    unsigned lines;             /* lines handed to the rasteriser */
    double line_px;             /* their pixels */
    unsigned points;            /* points handed to the rasteriser */
    unsigned point_px;          /* their pixels inside the viewport */
} sgl_stats_row;

/* Sets up statistics for a new context: from SOFTGL_STATS, or in memory only when force is set (the tests) */
void sgl_stats_attach(struct softgl_context *c, int force);
void sgl_stats_detach(struct softgl_context *c);
/* The row of the current state for primitives of kind 'prim' (SGL_PRIM_*); outline: lines from glPolygonMode */
sgl_stats_row *sgl_stats_row_for(const struct softgl_context *c, const sgl_draw_state *st, int prim, int outline);
/* The row for a clear of 'buffers' (SGL_BUF_*) */
sgl_stats_row *sgl_stats_clear_row(struct softgl_context *c, int buffers);
/* Ends the frame: its rows are written and the table emptied */
void sgl_stats_end_frame(struct softgl_context *c);
/* The bucket of a triangle area in pixels */
int sgl_stats_bucket(float area);
/* The current frame's rows (the tests): the number of rows, and row i */
int sgl_stats_rows(const struct softgl_context *c);
const sgl_stats_row *sgl_stats_row_at(const struct softgl_context *c, int i);
/* The counters of the current frame summed over its rows, clears left out (the tests) */
void sgl_stats_total(const struct softgl_context *c, sgl_stats_row *total);

/* ---- helpers for the gl* entry points ------------------------------------------------------------------------- */

/* The current context, or return when there is none */
#define SGL_CONTEXT(c) struct softgl_context *c = sgl_current; if (!c) return
#define SGL_CONTEXT_OR(c, value) struct softgl_context *c = sgl_current; if (!c) return value
/* Commands other than vertex attributes are errors between glBegin and glEnd */
#define SGL_OUTSIDE_BEGIN(c, name) \
    if ((c)->in_begin) { sgl_error((c), SGL_INVALID_OPERATION, (name)); return; }

#endif
