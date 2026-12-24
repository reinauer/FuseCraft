/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_MAX7000_H
#define FUSECRAFT_MAX7000_H
#include "max7.h"
#include "sim_equations.h"
void max7_devices(FILE *out);
void max7_ball(const char *device, unsigned pin, char *ball, size_t size);
/* The routes of the programmable interconnect array, as the reader takes
 * them: line 0..35 of a LAB selects one of max7_route_width() sources,
 * global output enable k (0..max7_enables() - 1) likewise. A source is a
 * pin number, the feedback of cell c as -(c + 1), or 0 for none. On the
 * larger dies a line can also take its partner's selection; these give
 * its own. */
unsigned max7_route_width(const max7_part_t *d);
/* The global output enables: six, or ten on the 512-cell die. */
unsigned max7_enables(const max7_part_t *d);
int max7_route(const max7_part_t *d, unsigned line, unsigned pos);
int max7_enable_route(const max7_part_t *d, unsigned k, unsigned pos);
/* A cell setting (13 bits) the reader decodes for a family: 'S', 'A' (AE)
 * or 'B', apart from those only Quartus II fits of AE parts have shown. */
int max7_known_mode(unsigned mode, int family);
/* A cell setting fits of all three families have shown (S, AE and B
 * alike). */
int max7_attested_mode(unsigned mode);
int max7_decode(sim_equations_t *e, const char *part, const char *header, const unsigned char *bits,
                unsigned count);
#endif
