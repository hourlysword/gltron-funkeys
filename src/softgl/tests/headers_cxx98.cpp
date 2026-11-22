// SPDX-License-Identifier: GPL-2.0-or-later
// The public headers compiled as strict C++98 (-std=c++98 -pedantic-errors), as a C++ source of the game would.
#include "SDL_opengl.h"
#include "softgl.h"

int softgl_headers_cxx98();

int softgl_headers_cxx98()
{
    GLuint names[2];
    glGenTextures(2, names);
    glBindTexture(GL_TEXTURE_2D, names[0]);
    glDeleteTextures(2, names);
    return softgl_current() != 0 && glGetError() == GL_NO_ERROR;
}
