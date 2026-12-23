/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * A difference that jedcompare finds with combinational loops held as
 * state (each loop cut at feedback nets that hold their level) assumes
 * that the other cells of a loop follow its cut nets at once. Where two
 * cells of one loop change together, the level the loop settles at can
 * depend on which switches first. Before such a difference is reported,
 * the trace is stepped again with every cell of each loop as state and
 * three-valued settling, which leaves a level unknown wherever some
 * order of the cells gives another one.
 */
#include "jedrace.h"
#include "sim_seq.h"
#include "../sim/export/graph.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static sim_seq_model_t *race_model(const char *path, const char *library, const char *device,
                                   char *error, size_t size)
{
    graph_t g;
    sim_equations_t e;
    memset(&g, 0, sizeof(g));
    /* The ispMACH 4000 graph with its hold loops and the ZE oscillator
     * outputs as free inputs, as --registers loads it. */
    jed4k_graph_oscillator(1);
    jed4k_graph_loops(1);
    int loaded = sim_load_export(&g, path, library, device, 0, &e, NULL, NULL, error, size);
    jed4k_graph_oscillator(0);
    jed4k_graph_loops(0);
    if (!loaded) return NULL;
    sim_seq_model_t *model = graph_sequence_ex(&g, NULL, GRAPH_LOOP_STATE | GRAPH_LOOP_RACE,
                                               error, size);
    if (!model) graph_free(&g);
    return model;
}

static int known(int level) { return level == '0' || level == '1' || level == 'Z'; }

static int output_pin(const sim_seq_view_t *view, unsigned p)
{
    for (unsigned i = 0; i < view->noutputs; i++)
        if (view->outputs[i] == p) return 1;
    return 0;
}

int jedrace_confirm(const char *const paths[2], const char *library, const char *device,
                    const jed_ignore_t *ignore, const jedrace_level_t *const preload[2],
                    const unsigned npreload[2], const unsigned *inputs, unsigned ninputs,
                    const unsigned char *vectors, size_t steps, int loops, unsigned *pin,
                    int *left, int *right, char *error, size_t size)
{
    sim_seq_model_t *model[2] = {NULL, NULL};
    sim_seq_view_t view[2];
    unsigned char *state[2] = {NULL, NULL}, *next[2] = {NULL, NULL}, *before[2] = {NULL, NULL};
    unsigned char *output[2] = {NULL, NULL}, *status[2] = {NULL, NULL}, *drive = NULL;
    char why[256];
    int result = 2;
    for (int s = 0; s < 2; s++) {
        why[0] = '\0';
        model[s] = race_model(paths[s], library, device, why, sizeof(why));
        if (!model[s]) {
            if (!loops) result = -1;
            else snprintf(error, size, "%s: cannot load the map with its loop cells as state: %s",
                          paths[s], why);
            goto done;
        }
        sim_seq_view(model[s], &view[s]);
    }
    if (!sim_seq_loop_count(model[0]) && !sim_seq_loop_count(model[1])) {
        result = -1;
        goto done;
    }
    if (view[0].npins != view[1].npins) {
        snprintf(error, size, "the maps have %u and %u pins", view[0].npins, view[1].npins);
        goto done;
    }
    unsigned npins = view[0].npins;
    drive = calloc((size_t)npins + 1, 1);
    for (int s = 0; s < 2; s++) {
        size_t bytes = sim_seq_state_size(model[s]) + 1;
        state[s] = calloc(1, bytes);
        next[s] = calloc(1, bytes);
        before[s] = calloc(1, bytes);
        output[s] = calloc((size_t)npins + 1, 1);
        status[s] = calloc((size_t)npins + 1, 1);
        if (!state[s] || !next[s] || !before[s] || !output[s] || !status[s] || !drive) {
            snprintf(error, size, "out of memory");
            goto done;
        }
        sim_seq_initial(model[s], state[s]);
        unsigned count = sim_seq_storage_count(model[s]);
        for (unsigned i = 0; preload && i < npreload[s]; i++) {
            unsigned index;
            char name[32];
            unsigned char level;
            for (index = 0; index < count; index++)
                if (sim_seq_storage(model[s], index, name, sizeof(name), &level) &&
                    !strcmp(name, preload[s][i].name))
                    break;
            if (index == count ||
                !sim_seq_preload(model[s], state[s], index, (int)preload[s][i].level)) {
                snprintf(error, size, "%s: cannot preload %s with the loop cells as state",
                         paths[s], preload[s][i].name);
                goto done;
            }
        }
    }
    for (size_t t = 0; t < steps; t++) {
        /* Inputs the trace does not drive are unknown. */
        for (int s = 0; s < 2; s++)
            for (unsigned i = 0; i < view[s].ninputs; i++) drive[view[s].inputs[i]] = SIM_SEQ_X;
        for (unsigned j = 0; j < ninputs; j++)
            if (inputs[j] <= npins) drive[inputs[j]] = vectors[t * ninputs + j];
        for (int s = 0; s < 2; s++) {
            size_t bytes = sim_seq_state_size(model[s]);
            memset(output[s], 0, (size_t)npins + 1);
            memset(status[s], 0, (size_t)npins + 1);
            why[0] = '\0';
            if (!sim_seq_step_n(model[s], state[s], next[s], drive, SIM_SEQ_ALLOW_UNKNOWN,
                                output[s], status[s], (size_t)npins + 1, why, sizeof(why))) {
                snprintf(error, size, "%s: step %zu with the loop cells as state: %s", paths[s],
                         t, why);
                goto done;
            }
            memcpy(before[s], state[s], bytes);
            memcpy(state[s], next[s], bytes);
        }
    }
    /* A difference at the given pin first, then at any other. */
    unsigned found = 0;
    for (unsigned k = 0; k <= npins && !found; k++) {
        unsigned p = k ? k : *pin;
        if (!p || p > npins || jed_ignored(ignore, p)) continue;
        if (!output_pin(&view[0], p) || !output_pin(&view[1], p)) continue;
        int a = output[0][p], b = output[1][p];
        if (known(a) && known(b) && a != b) {
            found = p;
            *left = a;
            *right = b;
        }
    }
    if (found) {
        *pin = found;
        result = 1;
        goto done;
    }
    result = 0;
    unsigned p = *pin;
    int side = p && p <= npins && !known(output[0][p]) ? 0 : 1;
    if (!p || p > npins || known(output[side][p])) {
        snprintf(error, size, "P%u does not differ", p);
        goto done;
    }
    /* The model's own words for the unknown level, from the last step
     * again without unknown levels allowed. */
    for (size_t t = steps ? steps - 1 : 0, j = 0; steps && j < ninputs; j++)
        if (inputs[j] <= npins) drive[inputs[j]] = vectors[t * ninputs + j];
    why[0] = '\0';
    memset(status[side], 0, (size_t)npins + 1);
    if (steps && !sim_seq_step_n(model[side], before[side], next[side], drive, 0, output[side],
                                 status[side], (size_t)npins + 1, why, sizeof(why)) && why[0])
        snprintf(error, size, "%s map: %s", side ? "right" : "left", why);
    else
        snprintf(error, size, "%s map: P%u is unknown when the cells of its loops may switch "
                 "in any order", side ? "right" : "left", p);
done:
    for (int s = 0; s < 2; s++) {
        free(state[s]);
        free(next[s]);
        free(before[s]);
        free(output[s]);
        free(status[s]);
        if (model[s]) sim_seq_free(model[s]);
    }
    free(drive);
    return result;
}
