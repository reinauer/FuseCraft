/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_ULTRA37K_H
#define FUSECRAFT_ULTRA37K_H
#include "sim_equations.h"
int ultra37k_decode(sim_equations_t *e, const char *device, const char *header, const char *package_note,
                    const unsigned char *bits, unsigned count, unsigned pins);
void ultra37k_devices(FILE *out);
void ultra37k_ball(const char *name, unsigned pin, char *ball, size_t size);
#endif
