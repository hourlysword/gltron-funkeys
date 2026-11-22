# SPDX-License-Identifier: GPL-2.0-or-later
# CMake toolchain for the FunKey S: GCC 14 for arm-linux-musleabihf (built with musl-cross-make) with the FunKey SDK's
# sysroot (FunKey-OS 2.3.0: musl 1.2.1 and the console's libraries), and correct maths functions linked into every
# program (FUNKEY_LIBM). scripts/build.sh passes the three paths. Libraries come from the sysroot only.
#
# Adapted from my other FunKey S projects.

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)

if(NOT FUNKEY_SDK AND DEFINED ENV{GFK_FUNKEY_SDK})
    set(FUNKEY_SDK "$ENV{GFK_FUNKEY_SDK}")
endif()
if(NOT FUNKEY_GCC AND DEFINED ENV{GFK_FUNKEY_GCC})
    set(FUNKEY_GCC "$ENV{GFK_FUNKEY_GCC}")
endif()
if(NOT FUNKEY_LIBM AND DEFINED ENV{GFK_FUNKEY_LIBM})
    set(FUNKEY_LIBM "$ENV{GFK_FUNKEY_LIBM}")
endif()
if(NOT FUNKEY_SDK OR NOT FUNKEY_GCC OR NOT FUNKEY_LIBM)
    message(FATAL_ERROR "funkey.cmake needs FUNKEY_SDK, FUNKEY_GCC and FUNKEY_LIBM (scripts/build.sh passes them)")
endif()
if(NOT EXISTS "${FUNKEY_LIBM}")
    message(FATAL_ERROR "no ${FUNKEY_LIBM}: scripts/funkey/build-libm.sh")
endif()
# Try-compile projects run the toolchain file again without the cache: pass the paths on.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES FUNKEY_SDK FUNKEY_GCC FUNKEY_LIBM)

set(CMAKE_SYSROOT "${FUNKEY_SDK}/arm-funkey-linux-musleabihf/sysroot")
set(CMAKE_C_COMPILER "${FUNKEY_GCC}/bin/arm-linux-musleabihf-gcc")
set(CMAKE_CXX_COMPILER "${FUNKEY_GCC}/bin/arm-linux-musleabihf-g++")
set(CMAKE_ASM_COMPILER "${FUNKEY_GCC}/bin/arm-linux-musleabihf-gcc")

# Allwinner V3s: one Cortex-A7 core with NEON, VFPv4 and hardware integer division (ARMv7VE). Thumb-2 by default: on
# this core, with its 32 KB instruction cache, smaller code has been faster code in my other FunKey S projects.
# GFK_ARM_MODE=-marm in the environment when a build folder is first configured: ARM mode (the flags stay in the
# folder's cache).
# -ffp-contract=off: no fused multiply-adds, so the game's logic computes the same numbers as on a PC and the
# timedemo's state hash can be compared between the two. Code that may trade exactness for speed (the rasteriser)
# sets its own flags.
if(DEFINED ENV{GFK_ARM_MODE})
    set(GFK_ARM_MODE "$ENV{GFK_ARM_MODE}")
else()
    set(GFK_ARM_MODE "-mthumb")
endif()
set(GFK_ARM_FLAGS "-march=armv7ve -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard ${GFK_ARM_MODE} -ffp-contract=off")
# Every function and variable in its own section, so that the linker drops what nothing uses.
set(CMAKE_C_FLAGS_INIT "${GFK_ARM_FLAGS} -ffunction-sections -fdata-sections")
set(CMAKE_CXX_FLAGS_INIT "${GFK_ARM_FLAGS} -ffunction-sections -fdata-sections")
set(CMAKE_ASM_FLAGS_INIT "${GFK_ARM_FLAGS}")

# The C++ runtime is linked statically: GCC 14's is newer than the console's (GCC 10's). --as-needed drops libraries
# linked by name but unused. FUNKEY_LIBM: the whole archive, so that calls from the C++ runtime and libgcc, which come
# later in the link, use the correct maths too; --exclude-libs keeps them out of the exported symbols.
# scripts/funkey/check-elf.sh checks that none is left to the C library.
get_filename_component(GFK_LIBM_NAME "${FUNKEY_LIBM}" NAME)
set(GFK_LIBM_FLAGS "-Wl,--whole-archive ${FUNKEY_LIBM} -Wl,--no-whole-archive -Wl,--exclude-libs,${GFK_LIBM_NAME}")
set(CMAKE_EXE_LINKER_FLAGS_INIT
    "-static-libstdc++ -static-libgcc -Wl,--gc-sections -Wl,--as-needed ${GFK_LIBM_FLAGS}")
set(CMAKE_PROJECT_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/funkey-static.cmake")

set(CMAKE_FIND_ROOT_PATH "${CMAKE_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Run target binaries (try_run, tests) through qemu, with the SDK's musl loader and libraries.
set(CMAKE_CROSSCOMPILING_EMULATOR qemu-arm -cpu cortex-a7 -L "${CMAKE_SYSROOT}")
