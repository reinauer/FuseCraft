/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_place.h - placing a mapped netlist on an XC9500XL or XC9500 device.
 *
 * Every live node of the mapped netlist (xc95_map.c) gets a macrocell,
 * every input pin and every output pin a pad; the product terms of each
 * macrocell are spread over its own five terms and, through the export
 * chains, the terms of its neighbours; the signals a function block reads
 * are routed into its 54 inputs (36 on the XC9500, where a macrocell
 * output reaches every input through the interconnect and a pin only
 * some). xc95_place_config turns the result into a device configuration
 * (xc95_cfg.h).
 */
#ifndef XC95_PLACE_H
#define XC95_PLACE_H

#include <stdio.h>

#include "xc95_cfg.h"
#include "xc95_dev.h"
#include "xc95_net.h"

enum { XC95_SLOTS = XC95_MAX_FBS * XC95_MCS };

/* What a product term of a macrocell carries. */
enum { XT_NONE, XT_SUM, XT_EXPORT, XT_SPECIAL };

typedef struct {
    int node;                   /* the node of the macrocell, -1 none */
    int pad_sig;                /* the signal at its pad (input pin or the pin's node), -1 */
    unsigned char use[XC95_PTS]; /* XT_* */
    int term_node[XC95_PTS];    /* XT_SUM/XT_EXPORT: the node whose sum the term is part of */
    int term_cube[XC95_PTS];    /* its cube; XT_SPECIAL: the control (XC_*) or -1 the XOR term */
    unsigned char up_sum, down_sum; /* its sum takes the chain from below / above */
    unsigned char dir_down;     /* exports towards the macrocell below */
    unsigned char chained;      /* in an export chain (gives or passes terms) */
    unsigned char ce_pt3;       /* the clock enable is term 3 */
} XSlot;

typedef struct {
    const Xc95Device *device;
    const Xc95Package *package;
    char part[48];              /* "xc95144xl-tq100" */
    int n_slots;
    XSlot slot[XC95_SLOTS];
    int *node_slot;             /* per node */
    int *sig_slot;              /* per pin signal: the macrocell of its pad, -1 */
    int imux_sig[XC95_MAX_FBS][XC95_MAX_IMUX]; /* signal routed into a block input, -1 */
    int gck_sig[3];             /* signal on the global clock k, -1 */
    int gts_sig[4];
    /* XC9500: the global clock pin and polarity of each block clock
     * (FCLK) and output enable (FOE), -1 none */
    int fclk_gck[3], fclk_inv[3];
    int foe_goe[4], foe_inv[4];
    int gsr_sig, gsr_inv;
    int demoted;                /* global nets turned into product terms */
    int split;                  /* pin nodes split from their logic */
    int fail_node;              /* the node that found no block, -1 */
    int fail_room;              /* the most terms free in a block that could read it */
    int spread;                 /* the logic is spread over the blocks; -1 packed
                                 * because spreading did not fit */
    int widened;                /* balancing gave blocks new inputs */
} XPlace;

/* Place the netlist on the device named by net->device. Global nets the
 * package cannot give (a pin that is not bonded, a lock on another pin)
 * become product terms; the controls of the nodes change accordingly.
 * seed varies the order of the attempts. With XC95_PLACE_SPREAD the nodes
 * go to the least used blocks instead of those that already read their
 * inputs; with XC95_PLACE_BALANCE blocks whose chains reach farther than
 * their functions need then exchange nodes with other blocks in use where
 * no block gains an input, with XC95_PLACE_WIDEN also where blocks gain
 * some (pl->widened tells whether such a move was kept).
 * Returns 1 when everything fits, 0 when it does not, -1 for a design the
 * device cannot take at all (pin locks); err says why. */
enum { XC95_PLACE_SPREAD = 1, XC95_PLACE_BALANCE = 2, XC95_PLACE_WIDEN = 4 };
int xc95_place(XNet *net, const XMapStats *st, int seed, int flags, XPlace *pl, char *err,
               size_t err_size);
/* Split the sum of node i (fail_node of a placement that did not fit):
 * up to room of its terms (fail_room) go to a new buried node, whose
 * output takes their place; 0 if the sum is too small to split. */
int xc95_place_split(XNet *net, int i, int room);
void xc95_place_free(XPlace *pl);

/* The configuration of a placed design. */
int xc95_place_config(const XNet *net, const XPlace *pl, const char *design, Xc95Config *cfg,
                      char *err, size_t err_size);

/* The fit report: resources per function block and the pins. */
void xc95_place_report(FILE *fp, const XNet *net, const XMapStats *st, const XPlace *pl,
                       const char *design);

#endif
