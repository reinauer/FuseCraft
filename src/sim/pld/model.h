/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_PLD_MODEL_H
#define FUSECRAFT_PLD_MODEL_H
#include "sim_equations.h"

void pld_devices(FILE *out);
int pal_supports_device(const char *name);
int pld_equations(sim_equations_t *e, const char *device, unsigned pins,
                  const unsigned char *fuses, unsigned count);
void load_jed_logic(const char *path, int flags, sim_equations_t *extra, char ***notes);
#endif
