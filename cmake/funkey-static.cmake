# SPDX-License-Identifier: GPL-2.0-or-later
# Included after every project() of a FunKey build (CMAKE_PROJECT_INCLUDE in funkey.cmake): CMake's platform files
# would otherwise reset the library suffixes the toolchain file sets. find_library() finds static libraries only, so
# that the game needs nothing from the console but its C library and SDL 1.2, which CMakeLists.txt names by its file.
#
# From my other FunKey S projects.
set(CMAKE_FIND_LIBRARY_SUFFIXES .a)
