/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_SIM_EQUATIONS_INTERNAL_H
#define FUSECRAFT_SIM_EQUATIONS_INTERNAL_H
#include "sim_equations.h"

/* Products beyond this many in one sum are dropped and the equation is
 * marked truncated. */
#define EQ_MAX_TERMS 2048

/* Builders for the walkers of the decoders. Memory is malloc'ed and owned
 * by the description; failures are fatal_error() inside the phase. */
unsigned eq_signal(sim_equations_t *e, const char *name, const char *ext,
                   unsigned pin, int role, int low, int named);
sim_eq_equation_t *eq_equation(sim_equations_t *e, unsigned signal, const char *ext);
/* Add the product of n literals to a group (n = 0: constant 1). A
 * contradictory or repeated product is not added. */
void eq_add_term(sim_equations_t *e, sim_eq_equation_t *eq, int group,
                 const sim_eq_literal_t *literals, unsigned n, int shared);
void eq_note(sim_equations_t *e, const char *text);
/* Mark the nodes and intermediates no pin equation depends on. */
void eq_finish(sim_equations_t *e);

void equations_legacy(sim_equations_t *e);
void jed150x_equations(sim_equations_t *e);
void jed95_equations(sim_equations_t *e);
void jed4k_equations(sim_equations_t *e);

#endif
