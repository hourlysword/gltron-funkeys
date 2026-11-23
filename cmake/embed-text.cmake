# SPDX-License-Identifier: GPL-2.0-or-later
# A text file made into a C source that holds it as a string, for files the program carries inside itself (the
# console's default settings, src/funkey/defaults.lua):
#
#   cmake -DIN=file -DOUT=file.c -DNAME=symbol -P cmake/embed-text.cmake
#
# OUT defines `const char NAME[]`: the file's bytes and a terminating zero.
if(NOT IN OR NOT OUT OR NOT NAME)
    message(FATAL_ERROR "embed-text.cmake needs IN, OUT and NAME")
endif()
file(READ "${IN}" hex HEX)
# 16 bytes to a line
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
string(REGEX REPLACE "((0x[0-9a-f][0-9a-f],){16})" "\\1\n    " bytes "${bytes}")
get_filename_component(in_name "${IN}" NAME)
file(WRITE "${OUT}.new"
    "/* ${in_name} as a string, made by cmake/embed-text.cmake: not to be edited */\n"
    "const char ${NAME}[] = {\n    ${bytes}0\n};\n")
# Only a changed file is replaced (configure_file leaves an identical one alone), so that an unchanged one doesn't
# make the program link again
configure_file("${OUT}.new" "${OUT}" COPYONLY)
file(REMOVE "${OUT}.new")
