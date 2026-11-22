/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The public headers compiled as strict C90 (-std=c90 -pedantic-errors), as the game's C sources include them. */
#define NO_SDL_GLEXT
#include "SDL_opengl.h"
#include "softgl.h"

#ifndef GL_VERSION_1_2
#error GL_VERSION_1_2 is what the game tests before using GL_CLAMP_TO_EDGE
#endif

int softgl_headers_c90(void);

int softgl_headers_c90(void)
{
    GLfloat m[16];
    GLint size;
    softgl_context *ctx = softgl_current();
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &size);
    return ctx != 0 && glGetError() == GL_NO_ERROR;
}
