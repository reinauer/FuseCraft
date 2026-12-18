/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef LINCUPL_ISPLSI_H
#define LINCUPL_ISPLSI_H
#include "sim_equations.h"
#include "sim_export.h"
void lsi_devices(FILE *out);
void lsi_ball(const char *name, unsigned pin, char *ball, size_t size);
int lsi_decode(sim_equations_t *e, const char *device, const char *description,
               const unsigned char *bits, unsigned count, unsigned pins, int protected_map);
/* The options of the last decoded ispLSI map (y1-reset and y2-input on
 * the 1016, pin N pull-up, pin N slew on the E die); lsi_active says
 * there is one. */
int lsi_active(void);
void lsi_reset(void);
void lsi_options(sim_options_t *o);
#endif
