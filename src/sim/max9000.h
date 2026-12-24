/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_MAX9000_H
#define FUSECRAFT_MAX9000_H
#include "sim_equations.h"

void max9_devices(FILE *out);
void max9_ball(const char *device, unsigned pin, char *ball, size_t size);
int max9_decode(sim_equations_t *e, const char *part, const char *header,
                const unsigned char *bits, unsigned count);
#endif
