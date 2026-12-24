/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_MAX5000_H
#define FUSECRAFT_MAX5000_H
#include "jedread.h"
#include "sim_equations.h"
void max5_devices(FILE *out);
int max5_decode(sim_equations_t *e, const char *device, const char *hint, const unsigned char *bits,
                unsigned count, unsigned pins);
unsigned max5_cells(const char *name);
int max5_packet(unsigned cells, unsigned index, const unsigned char *p, unsigned bytes);
int max5_unpack(jed_map_t *map, unsigned cells, const char *name, const unsigned char **payload);
#endif
