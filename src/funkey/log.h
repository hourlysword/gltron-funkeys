/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * The console layer's log lines: "[funkey] ..." on stderr, which the launcher appends to FunKey/gltron/logs/
 * launch.log. One line at a time, whole. Only ever from the main thread: the signal thread writes with
 * fkos_log() (no stdio lock to wait on) and the sound thread writes nothing at all.
 */
#ifndef FUNKEY_LOG_H
#define FUNKEY_LOG_H

#include <stdio.h>

#define funkey_log(...)                                                                                               \
    do {                                                                                                              \
        flockfile(stderr);                                                                                            \
        fputs("[funkey] ", stderr);                                                                                   \
        fprintf(stderr, __VA_ARGS__);                                                                                 \
        fputc('\n', stderr);                                                                                          \
        funlockfile(stderr);                                                                                          \
    } while (0)

#endif
