/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * max7_fit.h - fit a mapped netlist into a MAX 7000S, AE or B device.
 *
 * The netlist comes from the mapping of xc95fit (xc95_map.c), run with the
 * limits of the MAX 7000: a clock enable of one product term, no inverted
 * sum with an XOR term, no XOR term on a T register, output enables that
 * are single literals, and buried nodes of one product term kept as
 * shared expanders where that saves cells. max7_fit gives every node a
 * cell and a cell setting, holds the shared expanders, routes
 * the signals the logic array blocks read through the programmable
 * interconnect array and the output enables through the global enables,
 * and fills in the configuration (max7_cfg.h).
 */
#ifndef MAX7_FIT_H
#define MAX7_FIT_H

#include <stdio.h>

#include "max7_cfg.h"
#include "xc95_net.h"

typedef struct {
    int jtag;                       /* keep the JTAG port (default) */
    int slow;                       /* slow slew rate on all outputs */
    int seed;                       /* varies the order of the attempts */
    int lab_cap;                    /* signals a LAB may read as nodes are placed (at most 36) */
    const char *drains;             /* output pins with open-drain outputs, names apart */
    int expanders;                  /* buried nodes of one product term become shared expanders */
    const char *cells;              /* per node, 1: no shared expander (NULL: none) */
    int quick;                      /* place with less search (a fit is at hand) */
    const char *fast;               /* output pins with a fast slew rate, names apart; the
                                     * other outputs are slow (NULL: all as slow says) */
    const char *low;                /* signals whose cells run at low power (turbo bit off),
                                     * names apart */
    int low_all;                    /* every cell runs at low power */
    int node_base;                  /* a buried node the design numbers n goes to cell
                                     * n - node_base (cells from 1, LAB A first): the
                                     * pins of the design's device; 0: placed freely */
    int late;                       /* the second try: also the cell settings fits
                                     * of all three families have shown that
                                     * max7fit was not first checked with
                                     * (max7_attested_mode), and a deeper search
                                     * for the lines of partnered LABs */
    int expander_inputs;            /* XMapOptions.expander_inputs, for numbered nodes
                                     * that do not fit their cells otherwise */
} M7Options;

#define M7_EXP_NODE (1 << 16)
#define M7_EXP_POS (1 << 17)        /* the node is the term (else its complement) */

typedef struct {
    int cell_of_node_count;
    int *node_cell;                 /* per node: its cell, -1 for none */
    int *node_donors;               /* per node: the cells below it that lend terms */
    int *node_mode;                 /* per node: the cell setting */
    int *node_exp;                  /* per node: M7_EXP_NODE (and M7_EXP_POS) for a shared
                                     * expander, 0 for none */
    unsigned *node_exp_labs;        /* per node: bit l set where LAB l holds the expander */
    unsigned char *node_low;        /* per node: its cell (for a shared expander, a cell that
                                     * holds it) runs at low power */
    int *sig_pin;                   /* per signal: its pin, 0 for none */
    int cells, pterms, donors, inputs[M7_LABS], labs;
    int expanders, exp_cells;       /* shared expanders; those in cells that hold nothing else */
    int low_cells;                  /* cells at low power (turbo bit off) */
    int lab_exp[M7_LABS];           /* shared expanders per LAB */
    int oe_used, gclk1, gclk2, gclr;
    int init_high;                  /* registers the design has power up high */
    char init_names[512];           /* their signals, blanks apart */
    int split;                      /* a node behind a pin whose sum would fit elsewhere, -1 */
    unsigned long long split_keep;  /* the terms of its sum it keeps (bit c: term c), 0 for none */
    int oe_buffer;                  /* an enable that needs a cell repeating it, -1 */
    int unfold;                     /* a register with a preset no cell setting takes, -1 */
    int no_exp;                     /* a shared expander that would fit better as a cell, -1 */
    int numbered;                   /* buried nodes placed in the cells their numbers name */
    int late_cells;                 /* cells with a setting of M7Options.late */
    int late_useful;                /* without M7Options.late: choices or routings
                                     * that the second try might serve */
    char message[400];              /* why the design does not fit */
} M7Fit;

/* The product terms of its sum a cell of part (a max7_part_t) holds for
 * node n in the form the mapping weighs (XMapOptions.cell_rows), 0 if
 * no cell setting takes it: its clock and clear on global nets where
 * their pins (or pins yet free) allow, else on product terms of the
 * cell. */
int max7_cell_rows(const void *part, const XNet *net, const XNode *n, int reg, int inv, int xor_term);

/* 1 fitted, 0 does not fit (fit->message), -1 cannot be fitted at all. */
int max7_fit(XNet *net, const XMapStats *st, const max7_part_t *part, const M7Options *opt,
             M7Config *cfg, M7Fit *fit);
void max7_fit_free(M7Fit *fit);

/* Move the sum of node i into a new combinational node that it reads:
 * the cell of a pin whose neighbours cannot lend it terms then takes the
 * sum from a cell that can. With keep (bit c: term c, fit->split_keep)
 * the node keeps those terms and its inversion or XOR term, and reads
 * the new node, which sums the others, in one more term. 0 if it cannot
 * be split. */
int max7_split(XNet *net, int i, unsigned long long keep);

/* Add a combinational node "<signal>$oe" that repeats signal sig, for the
 * output enables: one where the signal is an enable in both polarities
 * (the complement then comes from the node), or, on request of
 * max7_fit, one for an enable whose pin reaches no free global enable.
 * 0 if there is one already. max7_oe_buffers adds them for all signals
 * that are enables in both polarities. */
int max7_oe_buffer(XNet *net, int sig);

/* name is a word of list (words apart by blanks or commas) */
int max7_listed(const char *list, const char *name);

/* The cell of signal name runs at low power: opt names it, or the
 * signal a node the fitter added for it ("<name>$...") stands for. */
int max7_low_power(const M7Options *opt, const char *name);

/* Move register node i with a preset and no reset into a new node
 * "<name>$reg" that holds its complement, with the preset as its reset,
 * and make node i the combinational complement of it. 0 if it cannot. */
int max7_unfold(XNet *net, int i);

/* An input pin the design declares with its number and no logic reads
 * (its logic cancels out, or the design only declares it) keeps its pin,
 * as an input that reads nothing: no other signal takes it, and the .fit
 * report lists it. One that cannot be an input (a JTAG pin while the port
 * is on, no input of the package, or a pin another signal has) is left
 * out, as one the design does not declare. */
void max7_declared_inputs(XNet *net, const max7_part_t *part, int jtag);
void max7_oe_buffers(XNet *net);

/* Compare the logic the bits give, as the MAX 7000 reader decodes them
 * from the POF at path, with the netlist. 1 if equal, else 0 with err.
 * The check starts the BDD manager afresh (a long placement search can
 * fill it), so no BDD made before it stays valid. */
int max7_fit_check(const char *path, const XNet *net, const M7Fit *fit, const max7_part_t *part,
                   char *err, size_t size);

/* The fit report. */
void max7_fit_report(FILE *fp, const XNet *net, const M7Fit *fit, const M7Config *cfg,
                     const char *design);

#endif
