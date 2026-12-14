/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef LINCUPL_MAX7000_H
#define LINCUPL_MAX7000_H
#include "sim_equations.h"
void max7_devices(FILE *out);
void max7_ball(const char *device, unsigned pin, char *ball, size_t size);
int max7_decode(sim_equations_t *e, const char *part, const char *header, const unsigned char *bits,
                unsigned count);
#endif
