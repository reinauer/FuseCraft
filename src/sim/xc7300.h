/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_XC7300_H
#define FUSECRAFT_XC7300_H
#include "sim_equations.h"
void xc73_devices(FILE *out);
void xc73_ball(const char *name, unsigned pin, char *ball, size_t size);
const char *xc73_target(FILE *fp, const char *forced);
int xc73_decode(sim_equations_t *e, const char *device, const int *words);
#endif
