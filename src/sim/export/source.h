/* SPDX-License-Identifier: BSD-2-Clause
 * Same-device sources in the other languages cupl reads, written from the
 * equations of a fuse map: PALASM (palasm.c) and ABEL-HDL (abel.c).  Each
 * writes nothing and explains in error what it cannot express.
 */
#ifndef FUSECRAFT_EXPORT_SOURCE_H
#define FUSECRAFT_EXPORT_SOURCE_H
#include <stddef.h>
#include <stdio.h>
#include "sim_equations.h"

int eq_write_palasm(FILE *out, const sim_equations_t *e, char *error, size_t size);
int eq_write_abel(FILE *out, const sim_equations_t *e, const char *library, char *error,
                  size_t size);
/* ABEL-HDL for ispLEVER Classic's compiler (an ispMACH 4000 project):
 * no device statement and no pin or node numbers. */
int eq_write_abel_isplever(FILE *out, const sim_equations_t *e, char *error, size_t size);
/* The ABEL-HDL name of a signal: '_' added to a keyword. */
void eq_abel_name(const char *name, char *out, size_t size);

/* Helpers shared by the writers (palasm.c). */
/* A control at its default (enabled, no reset, no preset), or an equation
 * of a signal no pin depends on: left out. */
int eq_source_hidden(const sim_equations_t *e, const sim_eq_equation_t *eq);
/* The equation is a register's or latch's data input. */
int eq_source_storage(const sim_equations_t *e, unsigned signal);
/* The signal has an output enable equation that is written. */
int eq_source_has_oe(const sim_equations_t *e, unsigned signal);

#endif
