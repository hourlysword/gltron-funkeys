/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The interface between softgl's front end and its back end, the part that turns primitives into pixels.
 *
 * The front end does everything up to rasterising: OpenGL's state, the vertex stage with lighting, primitive
 * assembly, clipping against the view volume, culling, glPolygonMode, flat shading, the perspective divide and the
 * viewport transform. It hands each filled triangle, line and point to the back end in window space, with the draw
 * state it is to be drawn with. A triangle goes in two steps: prepare() sees only its position and says whether it
 * covers a pixel centre; only then does the front end light its vertices and work out their other values for
 * draw(). The back end (raster.c) draws into an RGB565 colour buffer and a 16-bit depth buffer, and counts what it
 * does for the statistics.
 *
 * Window space (sgl_vertex):
 *   x, y    pixels of the framebuffer, x to the right and y DOWNWARDS: row 0 is the top row, as rows are in memory.
 *           (OpenGL's window y grows upwards from the bottom row; the front end flips it, y = height - y_gl.)
 *           Pixel (i, j) is the square [i, i + 1) x [j, j + 1), its centre at (i + 0.5, j + 0.5). A triangle covers
 *           the pixels whose centres lie inside it; a centre exactly on an edge belongs to the triangle whose left
 *           edge or flat top edge it is (the top-left rule), so triangles sharing an edge never cover a pixel twice.
 *   z       window depth, 0 at the near plane and 1 at the far plane (OpenGL's default depth range, the only one)
 *   iw      1 / w, w being the clip-space w (always positive after clipping)
 *   s, t    the texture coordinates times iw: interpolate s, t and iw linearly in window space and divide
 *   r..a    the colour, 0..255, clamped; lit when lighting is on; under GL_FLAT every vertex of a primitive carries
 *           the provoking vertex's colour
 *   f       the fog coordinate (the eye-space distance |z_eye|) times iw, when fog is on; 0 otherwise
 * Primitives are clipped to the view volume, so their vertices lie inside the viewport (up to rounding): the back end
 * still clips to the draw state's viewport rectangle. Triangles come in either winding (culling is done).
 */
#ifndef SGL_BACKEND_H
#define SGL_BACKEND_H

#include "SDL_opengl.h"

struct softgl_context;
struct sgl_texture;

typedef struct sgl_vertex {
    float x, y;
    float z;
    float iw;
    float s, t;
    float r, g, b, a;
    float f;
} sgl_vertex;

/* What a primitive is drawn as: the first part of the state key */
enum { SGL_PRIM_TRI, SGL_PRIM_LINE, SGL_PRIM_POINT, SGL_PRIM_CLEAR, SGL_PRIM_KINDS };

/* Texture environments in the state key */
enum { SGL_ENV_NONE, SGL_ENV_MODULATE, SGL_ENV_DECAL, SGL_ENV_REPLACE };

/* Blend factors in the state key (SGL_BF_OFF: blending disabled) */
enum {
    SGL_BF_OFF, SGL_BF_ZERO, SGL_BF_ONE, SGL_BF_SRC_COLOR, SGL_BF_ONE_MINUS_SRC_COLOR, SGL_BF_SRC_ALPHA,
    SGL_BF_ONE_MINUS_SRC_ALPHA, SGL_BF_DST_ALPHA, SGL_BF_ONE_MINUS_DST_ALPHA, SGL_BF_DST_COLOR,
    SGL_BF_ONE_MINUS_DST_COLOR, SGL_BF_SRC_ALPHA_SATURATE
};

/* Flags in the state key */
#define SGL_KF_DEPTH_TEST 0x01
#define SGL_KF_DEPTH_WRITE 0x02 /* depth is written: glDepthMask on and the depth test on */
#define SGL_KF_LIGHTING 0x04
#define SGL_KF_SMOOTH 0x08 /* GL_SMOOTH; clear for GL_FLAT */
#define SGL_KF_FOG 0x10
#define SGL_KF_OFFSET 0x20 /* GL_POLYGON_OFFSET_FILL, filled triangles only */

/* Culling in the state key (filled triangles only) */
enum { SGL_CULL_OFF, SGL_CULL_BACK, SGL_CULL_FRONT, SGL_CULL_BOTH };

/* Polygon modes in the state key: SGL_PM_NONE for primitives that are not polygons */
enum { SGL_PM_NONE, SGL_PM_FILL, SGL_PM_LINE };

/* Buffers a clear writes, in the state key of clears */
#define SGL_BUF_COLOR 0x01
#define SGL_BUF_DEPTH 0x02
#define SGL_BUF_STENCIL 0x04

/* Everything that would select a different pixel pipeline or vertex path. Compared and hashed as bytes: always
   memset to zero before it is filled in. */
typedef struct sgl_key {
    unsigned char prim;      /* SGL_PRIM_* */
    unsigned char env;       /* SGL_ENV_* */
    unsigned char tex_alpha; /* the texture has a texel with alpha under 255 */
    unsigned char blend_src; /* SGL_BF_* */
    unsigned char blend_dst;
    unsigned char flags;     /* SGL_KF_* */
    unsigned char cull;      /* SGL_CULL_* */
    unsigned char poly_mode; /* SGL_PM_* */
    unsigned char buffers;   /* clears only: SGL_BUF_* */
    unsigned char pad[3];
    unsigned int tex;            /* the bound texture's name; 0 when not texturing */
    float offset_factor;         /* glPolygonOffset, when SGL_KF_OFFSET */
    float offset_units;
    int vp[4];                   /* the viewport as glViewport took it: x, y from the bottom, width, height */
} sgl_key;

/* The state a primitive is drawn with. Rebuilt by the front end whenever the context's state changes, and then
   'version' changes, so that a back end can cache what it derives from it (its span function, say). */
typedef struct sgl_draw_state {
    unsigned version;
    const struct softgl_context *ctx; /* the whole of OpenGL's state, read-only (sgl_internal.h) */
    sgl_key key;                      /* for statistics; its prim field is the draw call's */

    int fb_w, fb_h;                   /* the framebuffer */
    int clip_x0, clip_y0;             /* the viewport in window space (y down), clamped to the framebuffer: */
    int clip_x1, clip_y1;             /* pixels [x0, x1) x [y0, y1) */

    const struct sgl_texture *texture; /* NULL: not texturing (disabled, or the bound texture incomplete) */
    GLenum tex_env;                   /* GL_MODULATE, GL_DECAL or GL_REPLACE */

    int blend;                        /* GL_BLEND, with the factors below */
    GLenum blend_src, blend_dst;
    int depth_test;                   /* the test is always GL_LESS */
    int depth_write;                  /* glDepthMask, and the test on: with the test off nothing is written */
    int smooth;                       /* GL_SMOOTH: colours are interpolated */
    int fog;                          /* GL_FOG, with the parameters below */
    GLenum fog_mode;
    float fog_color[4];
    float fog_start, fog_end, fog_density;
    int offset;                       /* GL_POLYGON_OFFSET_FILL: for filled triangles */
    float offset_factor, offset_units;
    float point_size;
    int line_smooth;                  /* GL_LINE_SMOOTH: kept, lines are drawn aliased */
    int stencil_test;                 /* GL_STENCIL_TEST: kept, never applied (there is no stencil buffer) */
} sgl_draw_state;

typedef struct sgl_backend sgl_backend;
struct sgl_backend {
    /* A filled triangle's first step: from its vertices' x and y alone, whether it covers a pixel centre inside the
       viewport (nonzero) or none. The back end keeps what it worked out for draw(). */
    int (*prepare)(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *v0, const sgl_vertex *v1,
                   const sgl_vertex *v2);
    /* The triangle prepare() last accepted, its vertices now complete (the same positions, in the same order). */
    void (*draw)(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *v0, const sgl_vertex *v1,
                 const sgl_vertex *v2);
    /* A line one pixel wide. outline: an edge of a polygon drawn under glPolygonMode(..., GL_LINE). */
    void (*line)(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *v0, const sgl_vertex *v1, int outline);
    /* A point st->point_size pixels across, centred on the vertex. */
    void (*point)(sgl_backend *be, const sgl_draw_state *st, const sgl_vertex *v);
    /* glClear of the whole framebuffer. buffers: GL_*_BUFFER_BIT, the depth bit already removed while the depth mask
       is off; the stencil bit is passed on although there is no stencil buffer. */
    void (*clear)(sgl_backend *be, const sgl_draw_state *st, GLbitfield buffers, const float color[4], float depth);
    /* The frame is complete (softgl_end_frame). */
    void (*end_frame)(sgl_backend *be);
    /* The colour buffer: RGB565, row 0 at the top, rows *pitch bytes apart; NULL when the back end draws none. */
    const unsigned short *(*picture)(sgl_backend *be, int *pitch);
    void (*destroy)(sgl_backend *be);
};

/* The back end: draws into its own colour and depth buffers of the context's size, or, with draw set to 0 (the
   environment variable SOFTGL_DRAW=0), only walks the primitives to count them (raster.c). NULL when out of memory. */
sgl_backend *sgl_raster_create(int width, int height, int draw);

#endif
