/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * softgl's own interface: the context the gl* functions of SDL_opengl.h act on, the end of a frame, and the picture.
 *
 * A program creates one context the size of its picture, makes its gl* calls, and calls softgl_end_frame() where an
 * OpenGL program would swap its buffers. The library keeps OpenGL's state and does the vertex work (transforms,
 * primitive assembly, clipping, culling, the viewport transform), then hands each primitive to its back end. The first
 * back end draws nothing: it counts what would be drawn, per frame and per pipeline state (see SOFTGL_STATS below).
 *
 * Statistics: when the environment variable SOFTGL_STATS names a file at the first softgl_create(), the library writes
 * there, as CSV with a header line, one row per frame and per state key (scripts/measure/gl-stats.py reads it), and
 * to "<that name>.textures.csv" one row per texture object when the program ends. Unset, nothing is counted or
 * written. Give an absolute path: a relative one is taken from the working directory of that moment, which GLtron
 * built to find its data next to itself has already changed to its own folder.
 *
 * Plain C90 and C++.
 */
#ifndef SOFTGL_H
#define SOFTGL_H

#ifdef __cplusplus
extern "C" {
#endif

/* The largest picture a context can have, in either direction */
#define SOFTGL_MAX_SIZE 4096

typedef struct softgl_context softgl_context;

/* Creates a context for a width x height picture and makes it current: from then on every gl* call acts on it. Its
   viewport starts as the whole picture, the rest of its state as OpenGL's initial state. Returns NULL for a size
   outside 1..SOFTGL_MAX_SIZE or when memory runs out. */
softgl_context *softgl_create(int width, int height);

/* Destroys a context with its textures. If it was current, no context is current afterwards, and gl* calls do nothing
   until another is made current. */
void softgl_destroy(softgl_context *ctx);

/* Makes ctx (or none, for NULL) the context gl* calls act on. */
void softgl_make_current(softgl_context *ctx);

/* The context gl* calls act on, or NULL. */
softgl_context *softgl_current(void);

/* Ends a frame: called once per picture, where an OpenGL program swaps its buffers. The picture is complete when it
   returns, and the frame's statistics are written. Frames are numbered from 0, across contexts. */
void softgl_end_frame(softgl_context *ctx);

/* The picture of the frame last ended: *width x *height pixels in RGB565, row 0 at the top, rows *pitch bytes apart.
   It stays valid until the next gl* call. NULL while the back end only counts. */
const unsigned short *softgl_picture(softgl_context *ctx, int *width, int *height, int *pitch);

#ifdef __cplusplus
}
#endif

#endif
