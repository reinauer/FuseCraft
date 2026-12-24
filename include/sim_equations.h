/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * The logic a JEDEC fuse map implements, as CUPL-style equations: the
 * decoded model of csim -f, read back into sums of products. Like
 * sim_run(), building it uses simulator globals and must not run
 * concurrently with the simulator.
 */
#ifndef FUSECRAFT_SIM_EQUATIONS_H
#define FUSECRAFT_SIM_EQUATIONS_H

#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Roles of a signal. */
enum {
    SIM_EQ_INPUT,           /* a pin read by the array */
    SIM_EQ_OUTPUT,          /* a combinational output pin */
    SIM_EQ_REGISTERED,      /* an output pin behind storage */
    SIM_EQ_NODE,            /* a buried node */
    SIM_EQ_INTERMEDIATE     /* a named subexpression, no pin */
};

/* A pin, node or intermediate. Literals and equations refer to signals
 * by index; ext is a CUPL extension such as "io" ("" for none). */
typedef struct {
    char name[40];
    char ext[8];
    unsigned pin;           /* physical pin or node number, 0 for none */
    unsigned char role;
    unsigned char low;      /* declared active low (Pin n = !name) */
    unsigned char named;    /* the name comes from the .pld file */
    unsigned char unused;   /* a node or intermediate no pin depends on */
    unsigned char initial, dual; /* storage power-up and dual-edge trigger */
    unsigned char drain, termination; /* open drain; 1 keeper, 2 pull-up, 3 pull-down */
    unsigned char keep;     /* a node shown although no pin depends on it */
    unsigned char slow;     /* the output pad has the slow slew rate */
} sim_eq_signal_t;

typedef struct {
    unsigned signal;
    unsigned char negated;
} sim_eq_literal_t;

/* A product of literals; no literal is constant 1. */
typedef struct {
    sim_eq_literal_t *literals;
    unsigned nliterals;
    unsigned char shared;   /* the row also drives other equations */
} sim_eq_term_t;

/* A sum of products; no term is constant 0. */
typedef struct {
    sim_eq_term_t *terms;
    unsigned nterms;
} sim_eq_sum_t;

/* lhs[.ext] = group[0] or (group[0]) $ (group[1]), negated if set. */
typedef struct {
    unsigned signal;
    char ext[8];            /* d, l, t, oe, ar, sp, ck, ckmux, ... */
    unsigned char negated;
    unsigned char ngroups;  /* 1, or 2 for an XOR of two sums */
    unsigned char truncated;/* terms beyond the size limit were dropped */
    sim_eq_sum_t group[2];
    int clock;              /* fixed clock pin signal of storage, -1 none */
    unsigned char clock_falling;
    char comment[80];
} sim_eq_equation_t;

typedef struct {
    char device[28];
    char name[32];          /* design name for a .pld */
    unsigned npins;
    sim_eq_signal_t *signals;
    unsigned nsignals;
    sim_eq_equation_t *equations;
    unsigned nequations;
    char note[256];         /* a limitation of the description, "" if none */
    char property[64];      /* a PROPERTY statement of a .pld ("LATTICE { ... }"), "" if none */
} sim_equations_t;

/* Load flags: SIM_LOAD_PLD_NAMES of sim_seq.h names the pins. */
int sim_jed_equations(const char *path, const char *library, const char *device,
                      unsigned flags, sim_equations_t *equations,
                      char *error, size_t size);
void sim_equations_free(sim_equations_t *equations);

enum { SIM_EQ_TEXT, SIM_EQ_PLD, SIM_EQ_JSON };
/* Print in one of the formats; returns 0 on a write error. */
int sim_equations_print(FILE *out, const sim_equations_t *equations, int format);

#ifdef __cplusplus
}
#endif

#endif
