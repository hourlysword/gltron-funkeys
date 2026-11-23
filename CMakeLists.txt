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
# Where the game keeps its settings file and its screenshots. A leading ~ is the home folder.
set(GLTRON_PREF_DIR "~" CACHE STRING "The folder for the game's settings file and screenshots")

# What draws the picture:
#   gl    the system's OpenGL. The PC reference build (host-gl): upstream drawing as it always has.
#   soft  src/softgl, our own OpenGL 1.x subset, on a plain SDL surface (src/funkey/video_system.c in place of
#         upstream's nebu/video/video_system.c). No OpenGL library is linked. These builds also have src/funkey,
#         the console layer (its hooks in the patched upstream sources are compiled with FUNKEY_LAYER).
set(GFK_VIDEO "gl" CACHE STRING "What draws the picture: gl or soft")
set_property(CACHE GFK_VIDEO PROPERTY STRINGS gl soft)
if(NOT GFK_VIDEO MATCHES "^(gl|soft)$")
    message(FATAL_ERROR "GFK_VIDEO is '${GFK_VIDEO}': gl or soft")
endif()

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
if(GFK_VIDEO STREQUAL "soft")
    # The one upstream file that asks SDL for an OpenGL context: src/funkey's opens a plain surface.
    list(REMOVE_ITEM NEBU_SOURCES "${GLTRON_SRC}/nebu/video/video_system.c")
endif()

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
    "SEPARATOR='/'" "VERSION=\"0.70\"" "PREF_DIR=\"${GLTRON_PREF_DIR}\"" "SNAP_DIR=\"${GLTRON_PREF_DIR}\"")
if(GLTRON_DATA_DIR)
    target_compile_definitions(gltron PRIVATE "DATA_DIR=\"${GLTRON_DATA_DIR}\"")
else()
    target_compile_definitions(gltron PRIVATE LOCAL_DATA)
endif()
target_link_libraries(gltron PRIVATE lua m)

# ---- libraries --------------------------------------------------------------------------------------------------

if(CMAKE_CROSSCOMPILING)
    # The FunKey S (cmake/funkey.cmake). SDL 1.2 is the console's own shared library, named by its file because
    # find_library() only finds static libraries in this build; the flags are those of the SDK's sdl-config.
    add_library(funkey_sdl SHARED IMPORTED)
    set_target_properties(funkey_sdl PROPERTIES
        IMPORTED_LOCATION "${CMAKE_SYSROOT}/usr/lib/libSDL-1.2.so.0"
        IMPORTED_SONAME "libSDL-1.2.so.0"
        INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_SYSROOT}/usr/include/SDL"
        INTERFACE_COMPILE_DEFINITIONS "_GNU_SOURCE=1;_REENTRANT")
    target_link_libraries(gltron PRIVATE funkey_sdl)

    # Everything else is linked statically from the SDK's sysroot. SDL_sound decodes the effects (WAV) and the music
    # (MikMod); the SDK's build of it also has an Ogg Vorbis decoder, hence those three libraries.
    find_path(SDL_SOUND_INCLUDE_DIR SDL_sound.h PATH_SUFFIXES SDL REQUIRED)
    target_include_directories(gltron PRIVATE "${SDL_SOUND_INCLUDE_DIR}")
    foreach(lib SDL_sound mikmod vorbisfile vorbis ogg png16 z)
        find_library(FUNKEY_LIB_${lib} ${lib} REQUIRED)
        target_link_libraries(gltron PRIVATE "${FUNKEY_LIB_${lib}}")
    endforeach()
    target_link_libraries(gltron PRIVATE pthread)
else()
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
endif()

# ---- the picture ------------------------------------------------------------------------------------------------

if(GFK_VIDEO STREQUAL "soft")
    # src/softgl builds the static library "softgl". Its include folder holds an SDL_opengl.h of its own, which the
    # game's '#include "SDL_opengl.h"' must find before SDL's: hence BEFORE.
    add_subdirectory(src/softgl)
    target_include_directories(gltron BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/softgl/include")

    # src/funkey builds the console layer, "funkey": the window on softgl, the buttons, the sound's last stage, the
    # stop signals and the power-off. It calls the game back, and links before softgl, which it draws with.
    add_subdirectory(src/funkey)
    if(CMAKE_CROSSCOMPILING)
        target_link_libraries(funkey PRIVATE funkey_sdl softgl pthread)
        target_compile_definitions(gltron PRIVATE FUNKEY_TARGET)
    else()
        target_link_libraries(funkey PRIVATE PkgConfig::SDL softgl pthread)
    endif()
    target_compile_definitions(gltron PRIVATE FUNKEY_LAYER)
    target_link_libraries(gltron PRIVATE funkey softgl)
else()
    set(OpenGL_GL_PREFERENCE LEGACY)
    find_package(OpenGL REQUIRED)
    target_link_libraries(gltron PRIVATE OpenGL::GL)
endif()
