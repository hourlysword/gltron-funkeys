# SPDX-License-Identifier: GPL-2.0-or-later
# src/funkey: the console layer (funkey.h), a static library in C99 that the builds on src/softgl link into the game.
# The game's patched sources call it where they have FUNKEY_LAYER hooks; it calls the game's own functions back (the
# settings, the sound, the main loop), which the game's objects provide at link time. FUNKEY_TARGET: the FunKey build.

# The console's default settings, carried inside the program
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/defaults_lua.c"
    COMMAND "${CMAKE_COMMAND}" "-DIN=${CMAKE_CURRENT_SOURCE_DIR}/defaults.lua"
            "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/defaults_lua.c" -DNAME=funkey_defaults_lua
            -P "${PROJECT_SOURCE_DIR}/cmake/embed-text.cmake"
    DEPENDS defaults.lua "${PROJECT_SOURCE_DIR}/cmake/embed-text.cmake"
    VERBATIM)

add_library(funkey STATIC
    fkos.c
    keys.c
    layer.c
    menu.c
    sound.c
    text.c
    video_system.c
    "${CMAKE_CURRENT_BINARY_DIR}/defaults_lua.c")
target_include_directories(funkey
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "${GLTRON_SRC}/src/include" "${GLTRON_SRC}/nebu/include" "${GLTRON_SRC}/lua/include"
            "${PROJECT_SOURCE_DIR}/src/third_party")
set_target_properties(funkey PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON C_EXTENSIONS ON)
target_compile_options(funkey PRIVATE -Wall -Wextra)
if(CMAKE_CROSSCOMPILING)
    target_compile_definitions(funkey PRIVATE FUNKEY_TARGET)
endif()
# (the menu's text: stb_truetype's maths)
target_link_libraries(funkey PRIVATE m)
