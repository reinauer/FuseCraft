/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * A difference that jedcompare finds with combinational loops held as
 * state, stepped again with every cell of each loop as state.
 */
#ifndef FUSECRAFT_JEDRACE_H
#define FUSECRAFT_JEDRACE_H

#include <stddef.h>

#include "jedcompare_seq.h"

/* A preload: storage named as --list-state names it, level 0 or 1. */
typedef struct {
    const char *name;
    unsigned level;
} jedrace_level_t;

/* Step both maps from power-up (with the preloads of each) through the
 * input trace vectors[steps * ninputs], the levels of inputs[] at each
 * step; inputs of a map not listed are unknown. Each combinational loop
 * settles with all its cells as state, three-valued (GRAPH_LOOP_RACE), so
 * a level is known only where every order in which the cells switch ends
 * there. Returns:
 *   1 if a compared output has known, different levels in the two maps at
 *     the last step: *pin (kept if it is one), *left and *right;
 *   0 if none has: error names the race or unknown level at *pin;
 *  -1 if neither map has a combinational loop, so the trace needs no
 *     second look (also when a map cannot be loaded so and loops is 0);
 *   2 if the trace cannot be stepped so (error says why).
 * loops: the models that found the trace hold loops of either map. */
int jedrace_confirm(const char *const paths[2], const char *library, const char *device,
                    const jed_ignore_t *ignore, const jedrace_level_t *const preload[2],
                    const unsigned npreload[2], const unsigned *inputs, unsigned ninputs,
                    const unsigned char *vectors, size_t steps, int loops, unsigned *pin,
                    int *left, int *right, char *error, size_t size);

#endif
