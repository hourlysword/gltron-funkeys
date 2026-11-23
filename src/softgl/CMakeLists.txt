# SPDX-License-Identifier: GPL-2.0-or-later
# softgl: the OpenGL 1.x subset GLtron 0.70 draws with, in software. A static library in plain C99 with no
# dependencies beyond libc and libm; include/ holds the game's SDL_opengl.h and the library's own softgl.h.
#
# The game's build adds this folder (GFK_VIDEO=soft in the top-level CMakeLists.txt). The unit tests are built on
# request only, from this folder on its own. In WSL, from the repository, one command builds and runs them:
#
#   source scripts/env.sh && cmake -S src/softgl -B "$GFK_WORK/build-softgl-tests" -G Ninja -DSOFTGL_TESTS=ON &&
#     cmake --build "$GFK_WORK/build-softgl-tests" && ctest --test-dir "$GFK_WORK/build-softgl-tests" -V
#
# (The test program, softgl-tests, prints one line per check and exits with 1 when any fails.)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.20)
    project(softgl LANGUAGES C CXX)
    enable_testing()
endif()

option(SOFTGL_TESTS "Build softgl's unit tests" OFF)

add_library(softgl STATIC
    context.c
    light.c
    matrix.c
    prim.c
    raster.c
    span.c
    state.c
    stats.c
    texture.c
    vertex.c)
target_include_directories(softgl PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(softgl PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_options(softgl PRIVATE -Wall -Wextra)
target_link_libraries(softgl PUBLIC m)

if(SOFTGL_TESTS)
    add_executable(softgl-tests tests/test_softgl.c)
    target_include_directories(softgl-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    set_target_properties(softgl-tests PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    target_compile_options(softgl-tests PRIVATE -Wall -Wextra)
    target_link_libraries(softgl-tests PRIVATE softgl)
    add_test(NAME softgl COMMAND softgl-tests)

    # The public headers as the game includes them: strict C90 and C++98
    add_library(softgl-headers OBJECT tests/headers_c90.c tests/headers_cxx98.cpp)
    target_include_directories(softgl-headers PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    set_target_properties(softgl-headers PROPERTIES C_STANDARD 90 C_EXTENSIONS OFF CXX_STANDARD 98
                                                    CXX_EXTENSIONS OFF)
    target_compile_options(softgl-headers PRIVATE -Wall -Wextra -pedantic-errors)
    add_dependencies(softgl-tests softgl-headers)
endif()
