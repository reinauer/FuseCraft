/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_CLASSIC_H
#define FUSECRAFT_CLASSIC_H
#include "jedread.h"
#include "sim_equations.h"

int classic_pof(FILE *fp, jed_map_t *map, char *reason, size_t length);
int classic_decode(sim_equations_t *e, const char *part, const char *hint,
                   const unsigned char *fuses, unsigned count, unsigned pins);
void classic_ball(unsigned pin, char *name, size_t size);
void classic_devices(FILE *out);
#endif
