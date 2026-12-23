/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_min.h - small sums of products for BDDs (xc95_min.c).
 */
#ifndef XC95_MIN_H
#define XC95_MIN_H

#include "xc95_bdd.h"

/* A small cover of f into out (if not NULL): its number of cubes, or -1
 * if it has more than max. */
int xc95_min_cover(XBdd f, int max, XCover *out);
/* inputs of the functions xc95_exact_cover takes */
#define XC95_EXACT_VARS 10
/* The smallest cover of f, a function of at most XC95_EXACT_VARS inputs,
 * into out (if not NULL), if it has fewer than `below` cubes: its number
 * of cubes, else -1 (also when the search gave up early without one). */
int xc95_exact_cover(XBdd f, int below, XCover *out);
/* forget the remembered covers (before the BDD manager is reset) */
void xc95_min_reset(void);

#endif
