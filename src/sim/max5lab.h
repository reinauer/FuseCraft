/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_MAX5LAB_H
#define FUSECRAFT_MAX5LAB_H
#include "jedread.h"
#include "sim_equations.h"
void max5lab_devices(FILE *out);
void max5lab_ball(const char *name, unsigned pin, char *ball, size_t size);
int max5lab_unpack(const unsigned char *data, size_t size, jed_map_t *map);
int max5lab_decode(sim_equations_t *e, const char *forced, const char *header,
                   const unsigned char *bits, unsigned count);
#endif
