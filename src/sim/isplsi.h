/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef LINCUPL_ISPLSI_H
#define LINCUPL_ISPLSI_H
#include "sim_equations.h"
void lsi_devices(FILE *out);
void lsi_ball(const char *name, unsigned pin, char *ball, size_t size);
int lsi_decode(sim_equations_t *e, const char *device, const char *description,
               const unsigned char *bits, unsigned count, unsigned pins, int protected_map);
#endif
