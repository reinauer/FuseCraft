/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_bdd.c - the BDD manager of xc95_bdd.h.
 *
 * Nodes live in three arrays (variable, low, high); a hash table makes
 * them unique and a direct-mapped cache remembers results of operations.
 * Nothing is ever freed before xbdd_done: the mapping of one design needs
 * far fewer nodes than the limit.
 */
#include "xc95_bdd.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CONST_VAR INT_MAX
#define CACHE_BITS 20

enum { OP_ITE = 1, OP_COF0, OP_COF1, OP_COMPOSE };

typedef struct {
    int op, a, b, c, result;
} CacheEntry;

static struct {
    int *var, *low, *high;
    size_t n, cap, limit;
    int *table;                  /* node index + 1, 0 = empty */
    size_t table_size;
    CacheEntry *cache;
    unsigned *mark;
    unsigned stamp;
    double *density;        /* per node: its share of true assignments, < 0 unknown */
    uint64_t *hash;         /* per node: see xbdd_hash() */
} M;

static unsigned *g_var_mark;     /* per variable: the stamp of the support walk */
static size_t g_var_mark_size;

static void *grow(void *p, size_t n, size_t size)
{
    void *q = realloc(p, n * size);
    if (!q) {
        fprintf(stderr, "xc95fit: out of memory\n");
        exit(2);
    }
    return q;
}

void xbdd_init(size_t node_limit)
{
    xbdd_done();
    M.limit = node_limit < 16 ? 16 : node_limit;
    M.cap = 1024;
    M.var = grow(NULL, M.cap, sizeof(int));
    M.low = grow(NULL, M.cap, sizeof(int));
    M.high = grow(NULL, M.cap, sizeof(int));
    M.mark = calloc(M.cap, sizeof(unsigned));
    M.density = grow(NULL, M.cap, sizeof(double));
    for (size_t i = 0; i < M.cap; i++) M.density[i] = -1;
    M.hash = grow(NULL, M.cap, sizeof(uint64_t));
    for (int i = 0; i < 2; i++) {
        M.var[i] = CONST_VAR;
        M.low[i] = M.high[i] = i;
        M.hash[i] = 0x9e3779b97f4a7c15u * (uint64_t)(i + 1);
    }
    M.n = 2;
    M.table_size = 4096;
    M.table = calloc(M.table_size, sizeof(int));
    M.cache = calloc((size_t)1 << CACHE_BITS, sizeof(CacheEntry));
    if (!M.mark || !M.table || !M.cache) {
        fprintf(stderr, "xc95fit: out of memory\n");
        exit(2);
    }
}

void xbdd_done(void)
{
    free(M.var);
    free(M.low);
    free(M.high);
    free(M.table);
    free(M.cache);
    free(M.mark);
    free(M.density);
    free(M.hash);
    memset(&M, 0, sizeof(M));
    free(g_var_mark);
    g_var_mark = NULL;
    g_var_mark_size = 0;
}

int xbdd_full(void)
{
    return M.n >= M.limit;
}

size_t xbdd_node_limit(void)
{
    return M.limit;
}

size_t xbdd_nodes(void)
{
    return M.n;
}

static size_t hash3(unsigned a, unsigned b, unsigned c)
{
    uint64_t h = (uint64_t)a * 0x9E3779B97F4A7C15ull;
    h ^= (uint64_t)b * 0xC2B2AE3D27D4EB4Full + (h >> 29);
    h ^= (uint64_t)c * 0x165667B19E3779F9ull + (h >> 31);
    return (size_t)(h ^ (h >> 33));
}

static void rehash(void)
{
    size_t size = M.table_size * 2;
    int *t = calloc(size, sizeof(int));
    if (!t) {
        fprintf(stderr, "xc95fit: out of memory\n");
        exit(2);
    }
    for (size_t i = 2; i < M.n; i++) {
        size_t h = hash3((unsigned)M.var[i], (unsigned)M.low[i], (unsigned)M.high[i]) & (size - 1);
        while (t[h]) h = (h + 1) & (size - 1);
        t[h] = (int)i + 1;
    }
    free(M.table);
    M.table = t;
    M.table_size = size;
}

/* splitmix64's finalizer */
static uint64_t mix64(uint64_t x)
{
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9u;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebu;
    return x ^ (x >> 31);
}

uint64_t xbdd_hash(XBdd f)
{
    return f < 0 ? 0 : M.hash[f];
}

static XBdd make(int var, XBdd low, XBdd high)
{
    if (low < 0 || high < 0) return XBDD_FAIL;
    if (low == high) return low;
    size_t mask = M.table_size - 1;
    size_t h = hash3((unsigned)var, (unsigned)low, (unsigned)high) & mask;
    for (int e; (e = M.table[h]) != 0; h = (h + 1) & mask) {
        int i = e - 1;
        if (M.var[i] == var && M.low[i] == low && M.high[i] == high) return i;
    }
    if (M.n >= M.limit) return XBDD_FAIL;
    if (M.n == M.cap) {
        M.cap *= 2;
        M.var = grow(M.var, M.cap, sizeof(int));
        M.low = grow(M.low, M.cap, sizeof(int));
        M.high = grow(M.high, M.cap, sizeof(int));
        M.mark = grow(M.mark, M.cap, sizeof(unsigned));
        memset(M.mark + M.cap / 2, 0, M.cap / 2 * sizeof(unsigned));
        M.density = grow(M.density, M.cap, sizeof(double));
        for (size_t k = M.cap / 2; k < M.cap; k++) M.density[k] = -1;
        M.hash = grow(M.hash, M.cap, sizeof(uint64_t));
    }
    int i = (int)M.n++;
    M.var[i] = var;
    M.low[i] = low;
    M.high[i] = high;
    M.hash[i] = mix64(mix64(mix64((uint64_t)var) ^ M.hash[low]) + M.hash[high]);
    M.table[h] = i + 1;
    if (M.n * 2 > M.table_size) rehash();
    return i;
}

static CacheEntry *cache_slot(int op, int a, int b, int c)
{
    return &M.cache[hash3((unsigned)(op * 0x3779 + a), (unsigned)b, (unsigned)c) &
                    (((size_t)1 << CACHE_BITS) - 1)];
}

static int lookup(int op, int a, int b, int c, int *result)
{
    CacheEntry *e = cache_slot(op, a, b, c);
    if (e->op == op && e->a == a && e->b == b && e->c == c) {
        *result = e->result;
        return 1;
    }
    return 0;
}

static XBdd store(int op, int a, int b, int c, XBdd result)
{
    if (result >= 0) *cache_slot(op, a, b, c) = (CacheEntry){ op, a, b, c, result };
    return result;
}

XBdd xbdd_var(int var)
{
    return make(var, XBDD_FALSE, XBDD_TRUE);
}

XBdd xbdd_lit(int var, int negative)
{
    return negative ? make(var, XBDD_TRUE, XBDD_FALSE) : make(var, XBDD_FALSE, XBDD_TRUE);
}

int xbdd_top(XBdd f)
{
    return f < 2 ? -1 : M.var[f];
}

XBdd xbdd_low(XBdd f)
{
    return f < 2 ? f : M.low[f];
}

XBdd xbdd_high(XBdd f)
{
    return f < 2 ? f : M.high[f];
}

static int top_var(XBdd f)
{
    return M.var[f];
}

static XBdd cof(XBdd f, int var, int value)
{
    return M.var[f] == var ? (value ? M.high[f] : M.low[f]) : f;
}

XBdd xbdd_ite(XBdd f, XBdd g, XBdd h)
{
    if (f < 0 || g < 0 || h < 0) return XBDD_FAIL;
    if (f == XBDD_TRUE) return g;
    if (f == XBDD_FALSE) return h;
    if (g == h) return g;
    if (g == XBDD_TRUE && h == XBDD_FALSE) return f;
    XBdd r;
    if (lookup(OP_ITE, f, g, h, &r)) return r;
    int v = top_var(f);
    if (top_var(g) < v) v = top_var(g);
    if (top_var(h) < v) v = top_var(h);
    XBdd t = xbdd_ite(cof(f, v, 1), cof(g, v, 1), cof(h, v, 1));
    XBdd e = t < 0 ? XBDD_FAIL : xbdd_ite(cof(f, v, 0), cof(g, v, 0), cof(h, v, 0));
    return store(OP_ITE, f, g, h, make(v, e, t));
}

XBdd xbdd_not(XBdd f)
{
    return xbdd_ite(f, XBDD_FALSE, XBDD_TRUE);
}

XBdd xbdd_and(XBdd f, XBdd g)
{
    return xbdd_ite(f, g, XBDD_FALSE);
}

XBdd xbdd_or(XBdd f, XBdd g)
{
    return xbdd_ite(f, XBDD_TRUE, g);
}

XBdd xbdd_xor(XBdd f, XBdd g)
{
    XBdd n = xbdd_not(g);
    return xbdd_ite(f, n, g);
}

XBdd xbdd_cofactor(XBdd f, int var, int value)
{
    if (f < 2) return f;
    if (top_var(f) > var) return f;
    if (top_var(f) == var) return value ? M.high[f] : M.low[f];
    int op = value ? OP_COF1 : OP_COF0;
    XBdd r;
    if (lookup(op, f, var, 0, &r)) return r;
    XBdd lo = xbdd_cofactor(M.low[f], var, value);
    XBdd hi = lo < 0 ? XBDD_FAIL : xbdd_cofactor(M.high[f], var, value);
    return store(op, f, var, 0, make(top_var(f), lo, hi));
}

XBdd xbdd_compose(XBdd f, int var, XBdd g)
{
    if (f < 0 || g < 0) return XBDD_FAIL;
    if (f < 2 || top_var(f) > var) return f;
    if (top_var(f) == var) return xbdd_ite(g, M.high[f], M.low[f]);
    XBdd r;
    if (lookup(OP_COMPOSE, f, var, g, &r)) return r;
    XBdd lo = xbdd_compose(M.low[f], var, g);
    XBdd hi = lo < 0 ? XBDD_FAIL : xbdd_compose(M.high[f], var, g);
    XBdd v = hi < 0 ? XBDD_FAIL : xbdd_var(top_var(f));
    return store(OP_COMPOSE, f, var, g, xbdd_ite(v, hi, lo));
}

int xbdd_depends(XBdd f, int var)
{
    XBdd lo = xbdd_cofactor(f, var, 0), hi = xbdd_cofactor(f, var, 1);
    return lo != hi;
}

static void support_walk(XBdd f, int *vars, int max, int *n)
{
    if (f < 2 || M.mark[f] == M.stamp) return;
    M.mark[f] = M.stamp;
    size_t v = (size_t)M.var[f];
    if (v >= g_var_mark_size) {
        size_t size = g_var_mark_size ? g_var_mark_size : 256;
        while (size <= v) size *= 2;
        g_var_mark = grow(g_var_mark, size, sizeof(unsigned));
        memset(g_var_mark + g_var_mark_size, 0, (size - g_var_mark_size) * sizeof(unsigned));
        g_var_mark_size = size;
    }
    if (g_var_mark[v] != M.stamp) {
        g_var_mark[v] = M.stamp;
        if (*n < max) vars[*n] = (int)v;
        (*n)++;
    }
    support_walk(M.low[f], vars, max, n);
    support_walk(M.high[f], vars, max, n);
}

static int cmp_int(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

int xbdd_support(XBdd f, int *vars, int max)
{
    int n = 0;
    if (f < 2) return 0;
    if (++M.stamp == 0) {
        memset(M.mark, 0, M.cap * sizeof(unsigned));
        if (g_var_mark_size) memset(g_var_mark, 0, g_var_mark_size * sizeof(unsigned));
        M.stamp = 1;
    }
    support_walk(f, vars, max, &n);
    if (max > 1 && n > 1)
        qsort(vars, (size_t)(n < max ? n : max), sizeof(int), cmp_int);
    return n;
}

/* ---- covers ---- */

void xcover_init(XCover *c)
{
    memset(c, 0, sizeof(*c));
}

void xcover_free(XCover *c)
{
    free(c->start);
    free(c->lit);
    xcover_init(c);
}

void xcover_clear(XCover *c)
{
    c->n = 0;
    if (c->start) c->start[0] = 0;
}

void xcover_add(XCover *c, const int *lits, int n)
{
    if (c->n + 2 > c->cap_cubes) {
        c->cap_cubes = c->cap_cubes ? c->cap_cubes * 2 : 16;
        c->start = grow(c->start, (size_t)c->cap_cubes, sizeof(int));
        if (c->n == 0) c->start[0] = 0;
    }
    int used = c->start[c->n];
    if (used + n > c->cap_lits) {
        while (used + n > c->cap_lits) c->cap_lits = c->cap_lits ? c->cap_lits * 2 : 64;
        c->lit = grow(c->lit, (size_t)c->cap_lits, sizeof(int));
    }
    if (n) memcpy(c->lit + used, lits, (size_t)n * sizeof(int));
    c->start[++c->n] = used + n;
}

void xcover_copy(XCover *to, const XCover *from)
{
    xcover_clear(to);
    for (int i = 0; i < from->n; i++)
        xcover_add(to, from->lit + from->start[i], from->start[i + 1] - from->start[i]);
}

XBdd xcover_bdd(const XCover *c)
{
    XBdd f = XBDD_FALSE;
    for (int i = 0; i < c->n && f >= 0; i++) {
        XBdd cube = XBDD_TRUE;
        for (int k = c->start[i]; k < c->start[i + 1] && cube >= 0; k++)
            cube = xbdd_and(cube, xbdd_lit(c->lit[k] >> 1, c->lit[k] & 1));
        f = xbdd_or(f, cube);
    }
    return f;
}

/* ---- irredundant sum of products ---- */

typedef struct {
    XCover *out;
    int max, failed;
    int *stack, depth, cap;
    const int *order;       /* split variables in this order, or NULL */
    int n_order;
} Isop;

double xbdd_density(XBdd f)
{
    if (f < 2) return f;
    if (M.density[f] >= 0) return M.density[f];
    double d = 0.5 * xbdd_density(M.low[f]) + 0.5 * xbdd_density(M.high[f]);
    M.density[f] = d;
    return d;
}

static int split_var(Isop *s, XBdd lower, XBdd upper)
{
    int v = top_var(lower) < top_var(upper) ? top_var(lower) : top_var(upper);
    for (int i = 0; s->order && i < s->n_order; i++) {
        int x = s->order[i];
        if (x == v || xbdd_depends(lower, x) || xbdd_depends(upper, x)) return x;
    }
    return v;
}

static XBdd isop(Isop *s, XBdd lower, XBdd upper)
{
    if (s->failed || lower < 0 || upper < 0) {
        s->failed = 1;
        return XBDD_FAIL;
    }
    if (lower == XBDD_FALSE) return XBDD_FALSE;
    if (upper == XBDD_TRUE) {
        if (s->out->n >= s->max) {
            s->failed = 1;
            return XBDD_FAIL;
        }
        xcover_add(s->out, s->stack, s->depth);
        return XBDD_TRUE;
    }
    int v = split_var(s, lower, upper);
    XBdd l0 = xbdd_cofactor(lower, v, 0), l1 = xbdd_cofactor(lower, v, 1);
    XBdd u0 = xbdd_cofactor(upper, v, 0), u1 = xbdd_cofactor(upper, v, 1);
    if (s->depth == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 64;
        s->stack = grow(s->stack, (size_t)s->cap, sizeof(int));
    }
    s->stack[s->depth++] = 2 * v + 1;
    XBdd r0 = isop(s, xbdd_and(l0, xbdd_not(u1)), u0);
    s->stack[s->depth - 1] = 2 * v;
    XBdd r1 = isop(s, xbdd_and(l1, xbdd_not(u0)), u1);
    s->depth--;
    if (s->failed) return XBDD_FAIL;
    XBdd rest = xbdd_or(xbdd_and(l0, xbdd_not(r0)), xbdd_and(l1, xbdd_not(r1)));
    XBdd rd = isop(s, rest, xbdd_and(u0, u1));
    if (s->failed) return XBDD_FAIL;
    XBdd r = xbdd_or(xbdd_ite(xbdd_var(v), r1, r0), rd);
    if (r < 0) s->failed = 1;
    return r;
}

int xbdd_isop_order(XBdd f, int max_cubes, const int *order, int n_order, XCover *out)
{
    Isop s = { out, max_cubes, 0, NULL, 0, 0, order, n_order };
    xcover_clear(out);
    if (f < 0) return -1;
    isop(&s, f, f);
    free(s.stack);
    if (s.failed) {
        xcover_clear(out);
        return -1;
    }
    return out->n;
}

int xbdd_isop(XBdd f, int max_cubes, XCover *out)
{
    return xbdd_isop_order(f, max_cubes, NULL, 0, out);
}
