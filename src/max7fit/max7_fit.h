/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, LinCUPL team
 *
 * max7_fit.h - fit a mapped netlist into a MAX 7000S device.
 *
 * The netlist comes from the mapping of xc95fit (xc95_map.c), run with the
 * limits of the MAX 7000: no clock enable (it is folded into the data),
 * no inverted sum with an XOR term, and output enables that are single
 * literals. max7_fit gives every node a cell and a cell setting, routes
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
} M7Options;

typedef struct {
    int cell_of_node_count;
    int *node_cell;                 /* per node: its cell, -1 for none */
    int *node_donors;               /* per node: the cells below it that lend terms */
    int *node_mode;                 /* per node: the cell setting */
    int *sig_pin;                   /* per signal: its pin, 0 for none */
    int cells, pterms, donors, inputs[M7_CELLS / 16], labs;
    int oe_used, gclk1, gclk2, gclr;
    int init_high;                  /* registers the design has power up high */
    char init_names[512];           /* their signals, blanks apart */
    int split;                      /* a node behind a pin whose sum would fit elsewhere, -1 */
    int oe_buffer;                  /* an enable that needs a cell repeating it, -1 */
    int unfold;                     /* a register with a preset no cell setting takes, -1 */
    char message[400];              /* why the design does not fit */
} M7Fit;

/* 1 fitted, 0 does not fit (fit->message), -1 cannot be fitted at all. */
int max7_fit(XNet *net, const XMapStats *st, const max7_part_t *part, const M7Options *opt,
             M7Config *cfg, M7Fit *fit);
void max7_fit_free(M7Fit *fit);

/* Move the sum of node i into a new combinational node that it reads:
 * the cell of a pin whose neighbours cannot lend it terms then takes the
 * sum from a cell that can. 0 if it cannot be split. */
int max7_split(XNet *net, int i);

/* Add a combinational node "<signal>$oe" that repeats signal sig, for the
 * output enables: one where the signal is an enable in both polarities
 * (the complement then comes from the node), or, on request of
 * max7_fit, one for an enable whose pin reaches no free global enable.
 * 0 if there is one already. max7_oe_buffers adds them for all signals
 * that are enables in both polarities. */
int max7_oe_buffer(XNet *net, int sig);

/* name is a word of list (words apart by blanks or commas) */
int max7_listed(const char *list, const char *name);

/* Move register node i with a preset and no reset into a new node
 * "<name>$reg" that holds its complement, with the preset as its reset,
 * and make node i the combinational complement of it. 0 if it cannot. */
int max7_unfold(XNet *net, int i);
void max7_oe_buffers(XNet *net);

/* Compare the logic the bits give, as the MAX 7000 reader decodes them
 * from the POF at path, with the netlist. 1 if equal, else 0 with err. */
int max7_fit_check(const char *path, const XNet *net, const M7Fit *fit, const max7_part_t *part,
                   char *err, size_t size);

/* The fit report. */
void max7_fit_report(FILE *fp, const XNet *net, const M7Fit *fit, const M7Config *cfg,
                     const char *design);

#endif
