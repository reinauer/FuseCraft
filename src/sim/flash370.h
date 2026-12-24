/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_FLASH370_H
#define FUSECRAFT_FLASH370_H
#include "sim_equations.h"

int flash370_decode(sim_equations_t *e, const char *device, const char *header, const char *package,
                    const unsigned char *bits, unsigned count, unsigned pins);
void flash370_devices(FILE *out);
void flash370_ball(const char *name, unsigned pin, char *ball, size_t size);
#endif
