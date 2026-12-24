/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Equivalence of two decoded fuse maps by matching their registers.
 */
#ifndef FUSECRAFT_JEDEQUIV_H
#define FUSECRAFT_JEDEQUIV_H

#include <stdio.h>

#include "jedcompare_seq.h"
#include "../sim/export/graph.h"

typedef struct {
    unsigned outputs;          /* output pins compared */
    unsigned inputs;           /* input pins either map reads */
    unsigned registers[2];     /* live storage of each map */
    unsigned loops[2];         /* held nets of combinational loops */
    unsigned matched;          /* register classes with members of both maps */
    unsigned rounds;           /* refinement rounds */
} jedequiv_stats_t;

/* Prove that the maps behave alike at their pins from power-up on: find
 * the coarsest matching of their registers (a register may match the
 * complement of another, as its power-up level says) under which matched
 * registers load, clock and reset alike and every output pin, its output
 * enable and open drain included, follows the same function of the input
 * pins and the registers. Pins read back while released are inputs.
 * Returns 0 if proven, 1 if the maps differ (only for logic that depends
 * on no register; the counterexample is printed to out), 2 if no proof
 * was found (the reason is in error). Never modifies the graphs. */
int jedequiv_graphs(const graph_t *left, const graph_t *right, const jed_ignore_t *ignore,
                    jedequiv_stats_t *stats, FILE *out, char *error, size_t size);

/* Load both maps as csim -f decodes them and compare them. Returns as
 * jedequiv_graphs. */
int jedequiv_files(const char *left, const char *right, const char *library,
                   const char *device, const jed_ignore_t *ignore, jedequiv_stats_t *stats,
                   FILE *out, char *error, size_t size);

#endif
