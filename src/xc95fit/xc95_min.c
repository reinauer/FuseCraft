/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_min.c - small sums of products for BDDs.
 *
 * The irredundant cover of a BDD depends on the order in which the
 * inputs are split: the order of the BDD's variables keeps their
 * neighbourhood, the order of their influence (how many of the input
 * combinations change the function when the input changes) splits on
 * the inputs that select between parts first, as the select inputs of a
 * multiplexer. The smaller of the two is kept. Results are kept per
 * function (BDD nodes are never freed, so the index identifies the
 * function), as the mapping asks for the same functions many times.
 */
#include "xc95_min.h"
#include "xc95_esp.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


#define ISOP_LIMIT 400          /* largest cover looked for */

typedef struct {
    XBdd f;
    int terms;                  /* -1: more than `above` */
    int above;
    XCover cover;
} Entry;

static Entry *g_table;
static size_t g_size, g_used;

void xc95_min_reset(void)
{
    for (size_t i = 0; i < g_size; i++)
        if (g_table[i].f >= 0) xcover_free(&g_table[i].cover);
    free(g_table);
    g_table = NULL;
    g_size = g_used = 0;
}

static Entry *slot(XBdd f)
{
    if (g_used * 2 >= g_size) {
        size_t size = g_size ? g_size * 2 : 4096;
        Entry *t = malloc(size * sizeof(Entry));
        if (!t) {
            fprintf(stderr, "xc95fit: out of memory\n");
            exit(2);
        }
        for (size_t i = 0; i < size; i++) t[i].f = -1;
        for (size_t i = 0; i < g_size; i++) {
            if (g_table[i].f < 0) continue;
            size_t h = ((size_t)g_table[i].f * 2654435761u) & (size - 1);
            while (t[h].f >= 0) h = (h + 1) & (size - 1);
            t[h] = g_table[i];
        }
        free(g_table);
        g_table = t;
        g_size = size;
    }
    size_t h = ((size_t)f * 2654435761u) & (g_size - 1);
    while (g_table[h].f >= 0 && g_table[h].f != f) h = (h + 1) & (g_size - 1);
    return &g_table[h];
}

typedef struct {
    int var;
    double weight;
} Influence;

static int by_influence(const void *a, const void *b)
{
    const Influence *x = a, *y = b;
    if (x->weight != y->weight) return x->weight < y->weight ? 1 : -1;
    return (x->var > y->var) - (x->var < y->var);
}

/* The support of f, the inputs that change f most often first. */
static int influence_order(XBdd f, int **order)
{
    int n = xbdd_support(f, NULL, 0);
    int *vars = malloc((size_t)n * sizeof(int) + 1);
    Influence *inf = malloc((size_t)n * sizeof(Influence) + 1);
    if (!vars || !inf) {
        fprintf(stderr, "xc95fit: out of memory\n");
        exit(2);
    }
    xbdd_support(f, vars, n);
    for (int i = 0; i < n; i++) {
        XBdd d = xbdd_xor(xbdd_cofactor(f, vars[i], 0), xbdd_cofactor(f, vars[i], 1));
        inf[i] = (Influence){ vars[i], d < 0 ? 0 : xbdd_density(d) };
    }
    qsort(inf, (size_t)n, sizeof(Influence), by_influence);
    for (int i = 0; i < n; i++) vars[i] = inf[i].var;
    free(inf);
    *order = vars;
    return n;
}

int xc95_min_cover(XBdd f, int max, XCover *out)
{
    if (f < 0) return -1;
    Entry *e = slot(f);
    if (e->f == f) {
        if (e->terms < 0 && max <= e->above) return -1;
        if (e->terms >= 0) {
            if (e->terms > max) return -1;
            if (out) xcover_copy(out, &e->cover);
            return e->terms;
        }
    }
    XCover isop, best;
    xcover_init(&isop);
    xcover_init(&best);
    int limit = max < 2 ? 64 : max * 8 < ISOP_LIMIT ? max * 8 : ISOP_LIMIT;
    int terms = xbdd_isop(f, limit, &best);
    if (terms != 0 && terms != 1) {
        /* the cover depends on the order of the splits: also try the
         * inputs by their influence */
        int *order, n = influence_order(f, &order);
        int other = xbdd_isop_order(f, terms >= 0 ? terms - 1 : limit, order, n, &isop);
        free(order);
        if (other >= 0) {
            xcover_copy(&best, &isop);
            terms = other;
        }
        /* then Espresso on the smaller one, and the smallest cover of a
         * function of few inputs */
        if (terms >= 3) {
            int r = xc95_esp_minimize(&best, &isop);
            if (r >= 0 && r < terms) {
                xcover_copy(&best, &isop);
                terms = r;
            }
        }
        if (terms >= 3) {
            int r = xc95_exact_cover(f, terms, &isop);
            if (r >= 0) {
                xcover_copy(&best, &isop);
                terms = r;
            }
        }
    }
    e = slot(f);
    if (e->f != f) {
        e->f = f;
        xcover_init(&e->cover);
        g_used++;
        e->terms = -1;
        e->above = 0;
    }
    if (terms >= 0) {
        e->terms = terms;
        xcover_copy(&e->cover, &best);
    } else if (limit > e->above) {
        e->above = limit;
    }
    xcover_free(&isop);
    if (terms >= 0 && terms <= max) {
        if (out) xcover_copy(out, &best);
        xcover_free(&best);
        return terms;
    }
    xcover_free(&best);
    return -1;
}
