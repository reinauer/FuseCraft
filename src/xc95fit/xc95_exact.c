/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_exact.c - the smallest sum of products of a function of few inputs.
 *
 * The prime implicants come from the truth table: over the 3^n cubes
 * (each input 0, 1 or free) a cube is an implicant when both its halves
 * along a free input are, and prime when no literal can be dropped. Then
 * a branch and bound picks the fewest primes that cover every minterm:
 * branch on the uncovered minterm with the fewest primes, try those
 * covering the most uncovered minterms first, and cut a branch when the
 * primes chosen plus a set of uncovered minterms no two of which share a
 * prime reach the best cover known. The search has a node limit; the
 * best cover found until then is kept.
 */
#include "xc95_min.h"
#include "bits.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXACT_PRIMES 4096
#define EXACT_NODES 1000

typedef struct {
    int n;                      /* inputs */
    int words;                  /* 64-bit words of a minterm set */
    int n_primes;
    int *prime;                 /* ternary index */
    uint64_t *cov;              /* per prime: its minterms */
    int **by_mt;                /* per minterm: the primes that cover it */
    int *n_by_mt;
    int *chosen, *best;
    int n_best;
    long nodes, limit;
    int *blocked;               /* scratch of the bound: per prime a stamp */
    int stamp;
} Search;

static void *xcalloc(size_t n, size_t size)
{
    void *p = calloc(n ? n : 1, size ? size : 1);
    if (!p) {
        fprintf(stderr, "xc95fit: out of memory\n");
        exit(2);
    }
    return p;
}

static int bit(const uint64_t *s, int m)
{
    return (int)((s[m >> 6] >> (m & 63)) & 1u);
}

/* uncovered minterms no two of which share a prime: a lower bound of the
 * primes still needed */
static int bound(Search *s, const uint64_t *unc)
{
    int count = 0;
    s->stamp++;
    for (int m = 0; m < (1 << s->n); m++) {
        if (!bit(unc, m)) continue;
        int free_mt = 1;
        for (int k = 0; k < s->n_by_mt[m] && free_mt; k++)
            free_mt = s->blocked[s->by_mt[m][k]] != s->stamp;
        if (!free_mt) continue;
        count++;
        for (int k = 0; k < s->n_by_mt[m]; k++) s->blocked[s->by_mt[m][k]] = s->stamp;
    }
    return count;
}

static void search(Search *s, const uint64_t *unc, int depth)
{
    if (++s->nodes > s->limit) return;
    int pick = -1;
    for (int m = 0; m < (1 << s->n); m++)
        if (bit(unc, m) && (pick < 0 || s->n_by_mt[m] < s->n_by_mt[pick])) pick = m;
    if (pick < 0) {
        if (depth < s->n_best) {
            s->n_best = depth;
            memcpy(s->best, s->chosen, (size_t)depth * sizeof(int));
        }
        return;
    }
    if (depth + 1 >= s->n_best || depth + bound(s, unc) >= s->n_best) return;
    int nc = s->n_by_mt[pick];
    int *cand = xcalloc((size_t)nc, sizeof(int));
    int *gain = xcalloc((size_t)nc, sizeof(int));
    for (int k = 0; k < nc; k++) {
        int p = s->by_mt[pick][k], g = 0;
        for (int w = 0; w < s->words; w++)
            g += fusecraft_popcount64(s->cov[(size_t)p * s->words + w] & unc[w]);
        /* insertion by gain, the earlier prime first among equals */
        int j = k;
        while (j > 0 && gain[j - 1] < g) {
            cand[j] = cand[j - 1];
            gain[j] = gain[j - 1];
            j--;
        }
        cand[j] = p;
        gain[j] = g;
    }
    uint64_t *next = xcalloc((size_t)s->words, sizeof(uint64_t));
    for (int k = 0; k < nc && s->nodes <= s->limit; k++) {
        const uint64_t *c = s->cov + (size_t)cand[k] * s->words;
        for (int w = 0; w < s->words; w++) next[w] = unc[w] & ~c[w];
        s->chosen[depth] = cand[k];
        search(s, next, depth + 1);
    }
    free(next);
    free(cand);
    free(gain);
}

int xc95_exact_cover(XBdd f, int below, XCover *out)
{
    int vars[XC95_EXACT_VARS];
    int n = xbdd_support(f, vars, XC95_EXACT_VARS);
    if (n > XC95_EXACT_VARS || n == 0 || below <= 1) return -1;
    int size = 1 << n, n3 = 1;
    for (int i = 0; i < n; i++) n3 *= 3;
    /* the truth table, bit i of a minterm being vars[i] */
    uint64_t *on = xcalloc((size_t)(size + 63) / 64, sizeof(uint64_t));
    for (int m = 0; m < size; m++) {
        XBdd g = f;
        while (g >= 2) {
            int v = xbdd_top(g), i = 0;
            while (vars[i] != v) i++;
            g = (m >> i) & 1 ? xbdd_high(g) : xbdd_low(g);
        }
        if (g == XBDD_TRUE) on[m >> 6] |= (uint64_t)1 << (m & 63);
    }
    /* implicants over the ternary cubes: digit i of t is input i
     * (0, 1, or 2 for free) */
    uint8_t *impl = xcalloc((size_t)n3, 1);
    int pow3[XC95_EXACT_VARS + 1];
    pow3[0] = 1;
    for (int i = 0; i < n; i++) pow3[i + 1] = pow3[i] * 3;
    for (int t = 0; t < n3; t++) {
        int free_digit = -1, m = 0;
        for (int i = 0, r = t; i < n; i++, r /= 3) {
            int d = r % 3;
            if (d == 2 && free_digit < 0) free_digit = i;
            if (d == 1) m |= 1 << i;
        }
        impl[t] = free_digit < 0 ? (uint8_t)bit(on, m)
                                 : (uint8_t)(impl[t - 2 * pow3[free_digit]] && impl[t - pow3[free_digit]]);
    }
    Search s = { 0 };
    s.n = n;
    s.words = (size + 63) / 64;
    s.prime = xcalloc(EXACT_PRIMES, sizeof(int));
    int too_many = 0;
    for (int t = 0; t < n3 && !too_many; t++) {
        if (!impl[t]) continue;
        int prime = 1;
        for (int i = 0, r = t; i < n && prime; i++, r /= 3) {
            int d = r % 3;
            if (d != 2 && impl[t + (2 - d) * pow3[i]]) prime = 0;
        }
        if (!prime) continue;
        if (s.n_primes == EXACT_PRIMES) too_many = 1;
        else s.prime[s.n_primes++] = t;
    }
    free(impl);
    int result = -1;
    if (!too_many && s.n_primes > 0) {
        s.cov = xcalloc((size_t)s.n_primes * s.words, sizeof(uint64_t));
        s.n_by_mt = xcalloc((size_t)size, sizeof(int));
        for (int p = 0; p < s.n_primes; p++) {
            int care = 0, val = 0;
            for (int i = 0, r = s.prime[p]; i < n; i++, r /= 3) {
                int d = r % 3;
                if (d != 2) care |= 1 << i;
                if (d == 1) val |= 1 << i;
            }
            for (int m = 0; m < size; m++)
                if ((m & care) == val) {
                    s.cov[(size_t)p * s.words + (m >> 6)] |= (uint64_t)1 << (m & 63);
                    s.n_by_mt[m]++;
                }
        }
        s.by_mt = xcalloc((size_t)size, sizeof(int *));
        for (int m = 0; m < size; m++) {
            s.by_mt[m] = xcalloc((size_t)s.n_by_mt[m], sizeof(int));
            s.n_by_mt[m] = 0;
        }
        for (int p = 0; p < s.n_primes; p++)
            for (int m = 0; m < size; m++)
                if (bit(s.cov + (size_t)p * s.words, m)) s.by_mt[m][s.n_by_mt[m]++] = p;
        s.chosen = xcalloc((size_t)below, sizeof(int));
        s.best = xcalloc((size_t)below, sizeof(int));
        s.n_best = below;
        s.blocked = xcalloc((size_t)s.n_primes, sizeof(int));
        s.limit = EXACT_NODES;
        search(&s, on, 0);
        if (s.n_best < below) {
            result = s.n_best;
            if (out) {
                xcover_clear(out);
                for (int k = 0; k < s.n_best; k++) {
                    int lits[XC95_EXACT_VARS], nl = 0;
                    for (int i = 0, r = s.prime[s.best[k]]; i < n; i++, r /= 3) {
                        int d = r % 3;
                        if (d != 2) lits[nl++] = 2 * vars[i] + (d == 0);
                    }
                    xcover_add(out, lits, nl);
                }
            }
        }
        for (int m = 0; m < size; m++) free(s.by_mt[m]);
        free(s.by_mt);
        free(s.n_by_mt);
        free(s.cov);
        free(s.chosen);
        free(s.best);
        free(s.blocked);
    }
    free(s.prime);
    free(on);
    return result;
}
