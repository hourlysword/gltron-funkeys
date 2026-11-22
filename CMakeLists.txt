# SPDX-License-Identifier: GPL-2.0-or-later
# Builds GLtron 0.70 from the patched upstream work tree (GLTRON_SRC, made by scripts/fetch-upstream.sh) together with
# this repository's own code. Upstream's autotools files from 2003 are not used: the source lists below are the ones
# in its Makefile.am files.
#
# Use scripts/build.sh, which picks the options for each target.
cmake_minimum_required(VERSION 3.20)
project(gltron-funkeys LANGUAGES C CXX)

set(GLTRON_SRC "" CACHE PATH "The patched GLtron 0.70 work tree (scripts/fetch-upstream.sh)")
if(NOT EXISTS "${GLTRON_SRC}/src/gltron.c")
    message(FATAL_ERROR "GLTRON_SRC (${GLTRON_SRC}) is not a GLtron work tree: run scripts/fetch-upstream.sh")
endif()

# Where the game looks for art/, data/, music/ and scripts/. Empty: next to the program (upstream's LOCAL_DATA).
set(GLTRON_DATA_DIR "${GLTRON_SRC}" CACHE PATH "The folder holding the game's art, data, music and scripts")

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# ---- upstream's sources, by the library its Makefile.am files put them in --------------------------------------

set(LUA_SOURCES
    lapi.c lcode.c ldebug.c ldo.c lfunc.c lgc.c llex.c lmem.c lobject.c lparser.c lstate.c lstring.c ltable.c
    ltests.c ltm.c lundump.c lvm.c lzio.c
    lib/lauxlib.c lib/lbaselib.c lib/ldblib.c lib/liolib.c lib/lmathlib.c lib/lstrlib.c)
list(TRANSFORM LUA_SOURCES PREPEND "${GLTRON_SRC}/lua/src/")

set(NEBU_SOURCES
    audio/SoundSystem.cpp audio/Source.cpp audio/Source3D.cpp audio/SourceCopy.cpp audio/SourceEngine.cpp
    audio/SourceMusic.cpp audio/SourceSample.cpp
    base/geom.c base/vector.c base/matrix.c base/random.c base/util.c base/system.c
    filesystem/filesystem.c filesystem/file_io.c filesystem/directory.c filesystem/findpath.c
    input/system_keynames.c input/input_system.c
    scripting/scripting.c
    video/console.c video/pixels.c video/png_texture.c video/video_system.c)
list(TRANSFORM NEBU_SOURCES PREPEND "${GLTRON_SRC}/nebu/")

set(GAME_SOURCES
    gltron.c
    audio/sound.c audio/sound_glue.cpp
    base/util.c
    configuration/settings.c
    filesystem/path.c filesystem/dirsetup.c
    game/camera.c game/computer.c game/computer_utilities.c game/credits.c game/engine.c game/event.c game/game.c
    game/globals.c game/gui.c game/init.c game/init_sdl.c game/menu.c game/pause.c game/timedemo.c
    game/switchCallbacks.c game/scripting_interface.c
    input/input.c
    video/artpack.c video/explosion.c video/fonts.c video/fonttex.c video/gamegraphics.c video/graphics_fx.c
    video/graphics_hud.c video/graphics_lights.c video/graphics_utility.c video/graphics_world.c
    video/load_texture.c video/material.c video/model.c video/recognizer.c video/screenshot.c video/skybox.c
    video/texture.c video/trail.c video/trail_geometry.c video/trail_render.c video/video.c video/visuals_2d.c)
list(TRANSFORM GAME_SOURCES PREPEND "${GLTRON_SRC}/src/")

# Lua 4.0 is ISO C90 and builds as upstream builds it.
add_library(lua STATIC ${LUA_SOURCES})
target_include_directories(lua PUBLIC "${GLTRON_SRC}/lua/include" PRIVATE "${GLTRON_SRC}/lua/src")
target_compile_options(lua PRIVATE -ansi)

add_executable(gltron ${NEBU_SOURCES} ${GAME_SOURCES})
target_include_directories(gltron PRIVATE "${GLTRON_SRC}/src/include" "${GLTRON_SRC}/nebu/include")
# nebu/scripting includes its two headers by their bare names.
set_source_files_properties("${GLTRON_SRC}/nebu/scripting/scripting.c" PROPERTIES
    INCLUDE_DIRECTORIES "${GLTRON_SRC}/nebu/include/scripting;${GLTRON_SRC}/nebu/include/base")
# The game is C from 2003: GNU C90 with its inline rules, as the compilers of its day read it.
set_target_properties(gltron PROPERTIES C_STANDARD 90 C_EXTENSIONS ON CXX_STANDARD 98 CXX_EXTENSIONS ON)
target_compile_options(gltron PRIVATE -Wall -Wno-unused-but-set-variable -Wno-unused-variable)
target_compile_definitions(gltron PRIVATE
    "SEPARATOR='/'" "VERSION=\"0.70\"" "PREF_DIR=\"~\"" "SNAP_DIR=\"~\"")
if(GLTRON_DATA_DIR)
    target_compile_definitions(gltron PRIVATE "DATA_DIR=\"${GLTRON_DATA_DIR}\"")
else()
    target_compile_definitions(gltron PRIVATE LOCAL_DATA)
endif()
target_link_libraries(gltron PRIVATE lua m)

# ---- libraries --------------------------------------------------------------------------------------------------

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL REQUIRED IMPORTED_TARGET sdl)
pkg_check_modules(PNG REQUIRED IMPORTED_TARGET libpng)
pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib)
target_link_libraries(gltron PRIVATE PkgConfig::SDL PkgConfig::PNG PkgConfig::ZLIB)

# SDL_sound decodes the effects and the music; it ships no pkg-config file.
find_library(SDL_SOUND_LIBRARY SDL_sound REQUIRED)
find_path(SDL_SOUND_INCLUDE_DIR SDL_sound.h PATH_SUFFIXES SDL REQUIRED)
target_include_directories(gltron PRIVATE "${SDL_SOUND_INCLUDE_DIR}")
target_link_libraries(gltron PRIVATE "${SDL_SOUND_LIBRARY}")

# The picture: the system's OpenGL. This is the PC reference build (host-gl), upstream drawing as it always has.
set(OpenGL_GL_PREFERENCE LEGACY)
find_package(OpenGL REQUIRED)
target_link_libraries(gltron PRIVATE OpenGL::GL)
