/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_ISPLSI_H
#define FUSECRAFT_ISPLSI_H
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
/* An output of the last 1048C map that bypasses the output routing
 * pool (the fitter's CRIT attribute). */
int lsi_bypass_pin(unsigned pin);

/* ispLSI 2000 (isplsi2000.c); the lsi_ entry points above pass these
 * parts on. lsi2_part gives the die prefix, package and speed grades of
 * a part for project files; lsi2_native_drain
 * sets how later decodes show open drain: 0 marks the pad and shows
 * OE = OE & !output, 1 marks the pad only, 2 shows the enable only;
 * lsi2_drain_marked says the mode is 1. */
int lsi2_known(const char *name);
void lsi2_devices(FILE *out);
void lsi2_ball(const char *name, unsigned pin, char *ball, size_t size);
int lsi2_decode(sim_equations_t *e, const char *device, const char *description,
                const unsigned char *bits, unsigned count, unsigned pins, int protected_map);
int lsi2_part(const char *name, const char **prefix, const char **package, const char **speeds);
int lsi2_active(void);
void lsi2_reset(void);
void lsi2_options(sim_options_t *o);
void lsi2_native_drain(int on);
int lsi2_drain_marked(void);
#endif
