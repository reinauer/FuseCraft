/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_esp.c - Espresso (third_party/espresso) on one sum of products.
 *
 * The cover is handed to espresso() as a single-output function without
 * don't-cares, over the variables it uses only; the off-set is its
 * complement. The library keeps its state in global variables and has its
 * symbols renamed (fusecraft_embed.h), so this file is the only one of
 * xc95fit that sees them.
 */
#include <stdint.h>
#include <stdlib.h>

#include "xc95_bdd.h"

/* free() of the C library; below, free means the library's allocator */
static void release(void *block)
{
    free(block);
}

static void *grab(size_t size)
{
    return calloc(size ? size : 1, 1);
}

#include "../../third_party/espresso/fusecraft_embed.h"
#include "../../third_party/espresso/espresso/espresso.h"
#include "xc95_esp.h"

#define ESP_BUDGET 64           /* ticks of one call (see tick) */

typedef struct {
    const XCover *in;
    const int *vars;            /* Espresso input -> variable */
    int n_vars;
    int *lits;                  /* the result: cubes of literals */
    int *start;
    int n_cubes;
    int failed;
} Job;

static int var_index(const Job *j, int var)
{
    int lo = 0, hi = j->n_vars - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (j->vars[mid] == var) return mid;
        if (j->vars[mid] < var) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

static void run(void *arg)
{
    Job *j = arg;
    cube.num_binary_vars = j->n_vars;
    cube.num_vars = j->n_vars + 1;
    cube.part_size = ALLOC(int, cube.num_vars);
    cube.part_size[cube.num_vars - 1] = 1;
    cube_setup();
    int out_part = cube.first_part[cube.output];

    pcover F = new_cover(j->in->n);
    pcube c = cube.temp[0];
    for (int i = 0; i < j->in->n; i++) {
        (void)set_copy(c, cube.fullset);
        for (int k = j->in->start[i]; k < j->in->start[i + 1]; k++) {
            int lit = j->in->lit[k], v = var_index(j, lit >> 1);
            /* part 2v: the input may be 0, 2v + 1: it may be 1; a literal
             * takes away the value it excludes */
            c[WHICH_WORD(2 * v + (lit & 1))] &= ~(1u << WHICH_BIT(2 * v + (lit & 1)));
        }
        F = sf_addset(F, c);
    }
    pcover D = new_cover(0);
    pcover R = complement(cube2list(F, D));
    F = espresso(F, D, R);

    int n_lits = 0;
    pcube p, last;
    foreach_set(F, last, p) {
        if (!((p[WHICH_WORD(out_part)] >> WHICH_BIT(out_part)) & 1u)) continue;
        for (int v = 0; v < j->n_vars; v++) {
            int may0 = (p[WHICH_WORD(2 * v)] >> WHICH_BIT(2 * v)) & 1u;
            int may1 = (p[WHICH_WORD(2 * v + 1)] >> WHICH_BIT(2 * v + 1)) & 1u;
            n_lits += may0 != may1;
        }
    }
    j->lits = grab((size_t)n_lits * sizeof(int));
    j->start = grab((size_t)(F->count + 1) * sizeof(int));
    if (!j->lits || !j->start) {
        j->failed = 1;
    } else {
        int n = 0, l = 0;
        foreach_set(F, last, p) {
            if (!((p[WHICH_WORD(out_part)] >> WHICH_BIT(out_part)) & 1u)) continue;
            j->start[n++] = l;
            for (int v = 0; v < j->n_vars; v++) {
                int may0 = (p[WHICH_WORD(2 * v)] >> WHICH_BIT(2 * v)) & 1u;
                int may1 = (p[WHICH_WORD(2 * v + 1)] >> WHICH_BIT(2 * v + 1)) & 1u;
                if (may0 != may1) j->lits[l++] = 2 * j->vars[v] + may0;
            }
        }
        j->start[n] = l;
        j->n_cubes = n;
    }
    free_cover(F);
    free_cover(D);
    free_cover(R);
    FREE(cube.part_size);
    setdown_cube();
    sf_cleanup();
    sm_cleanup();
}

/* the work of one call, counted in calls of the tick (one per 256
 * allocations of the library): a count, so the result does not depend on
 * the speed of the machine */
static long g_ticks, g_tick_budget;

static void tick(void)
{
    if (++g_ticks > g_tick_budget) fusecraft_esp_exit(1);
}

static int by_value(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

int xc95_esp_minimize(const XCover *in, XCover *out)
{
    int n_lits = xcover_lits(in);
    int *vars = grab((size_t)n_lits * sizeof(int));
    if (!vars) return -1;
    int n = 0;
    for (int k = 0; k < n_lits; k++) vars[n++] = in->lit[k] >> 1;
    qsort(vars, (size_t)n, sizeof(int), by_value);
    int u = 0;
    for (int k = 0; k < n; k++)
        if (!u || vars[u - 1] != vars[k]) vars[u++] = vars[k];
    if (u == 0) {
        release(vars);
        return -1;
    }
    Job j = { in, vars, u, NULL, NULL, 0, 0 };
    fusecraft_esp_teardown();
    g_ticks = 0;
    g_tick_budget = ESP_BUDGET;
    fusecraft_esp_set_tick(tick);
    int status = fusecraft_esp_run(run, &j);
    fusecraft_esp_set_tick(NULL);
    fusecraft_esp_teardown();
    int result = -1;
    if (status == FUSECRAFT_ESP_OK && !j.failed) {
        xcover_clear(out);
        for (int c = 0; c < j.n_cubes; c++) xcover_add(out, j.lits + j.start[c], j.start[c + 1] - j.start[c]);
        result = j.n_cubes;
    }
    release(j.lits);
    release(j.start);
    release(vars);
    return result;
}
