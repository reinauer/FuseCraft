/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_COOLRUNNER2_H
#define FUSECRAFT_COOLRUNNER2_H
#include "sim_equations.h"
void cr2_devices(FILE *out);
int cr2_decode(sim_equations_t *e, const char *device, const char *hint, const unsigned char *bits,
               unsigned count, unsigned pins);
void cr2_ball(const char *name, unsigned pin, char *ball, size_t size);
#endif
