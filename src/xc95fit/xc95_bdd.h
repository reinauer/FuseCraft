/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_bdd.h - reduced ordered binary decision diagrams for the mapping.
 *
 * One manager for the whole program. A function is a node index: 0 is
 * false, 1 is true. The variable order is the variable number. The
 * manager has a node limit; an operation that would exceed it returns
 * XBDD_FAIL, and every operation given XBDD_FAIL returns XBDD_FAIL, so
 * callers check once at the end of a computation.
 */
#ifndef XC95_BDD_H
#define XC95_BDD_H

#include <stddef.h>
#include <stdint.h>

typedef int XBdd;

#define XBDD_FALSE 0
#define XBDD_TRUE 1
#define XBDD_FAIL (-1)

void xbdd_init(size_t node_limit);
void xbdd_done(void);
size_t xbdd_nodes(void);
size_t xbdd_node_limit(void);
int xbdd_full(void);           /* the node limit is reached */

XBdd xbdd_var(int var);
XBdd xbdd_lit(int var, int negative);
XBdd xbdd_not(XBdd f);
XBdd xbdd_and(XBdd f, XBdd g);
XBdd xbdd_or(XBdd f, XBdd g);
XBdd xbdd_xor(XBdd f, XBdd g);
XBdd xbdd_ite(XBdd f, XBdd g, XBdd h);
XBdd xbdd_cofactor(XBdd f, int var, int value);
/* f with var replaced by g */
XBdd xbdd_compose(XBdd f, int var, XBdd g);

int xbdd_top(XBdd f);           /* variable of the root; -1 for constants */
XBdd xbdd_low(XBdd f);
XBdd xbdd_high(XBdd f);
int xbdd_depends(XBdd f, int var);
/* The variables f depends on, ascending, into vars (at most max); the
 * number of them (which may be larger than max). Pass NULL and zero
 * to count the variables without storing them. */
int xbdd_support(XBdd f, int *vars, int max);

/* A sum of products: cube c has the literals lit[start[c]..start[c+1]),
 * a literal being 2 * var + (1 if complemented). */
typedef struct {
    int n;                       /* cubes */
    int *start;                  /* n + 1 entries */
    int *lit;
    int cap_cubes, cap_lits;
} XCover;

/* literals of all cubes */
static inline int xcover_lits(const XCover *c)
{
    return c->n ? c->start[c->n] : 0;
}

void xcover_init(XCover *c);
void xcover_free(XCover *c);
void xcover_clear(XCover *c);
void xcover_add(XCover *c, const int *lits, int n);
void xcover_copy(XCover *to, const XCover *from);
/* the cover as a function */
XBdd xcover_bdd(const XCover *c);

/* An irredundant sum of products of f (Minato-Morreale). Returns the
 * number of cubes, or -1 if f has more than max_cubes or the node limit
 * was reached; out is then cleared. */
int xbdd_isop(XBdd f, int max_cubes, XCover *out);
/* The same, splitting on the variables in the given order first. */
int xbdd_isop_order(XBdd f, int max_cubes, const int *order, int n_order, XCover *out);
/* A hash of the function f over the variable numbers, the same in every
 * run of the manager (xbdd_init() to xbdd_done()); 0 for XBDD_FAIL. */
uint64_t xbdd_hash(XBdd f);
/* the share of the assignments for which f is true */
double xbdd_density(XBdd f);

#endif
