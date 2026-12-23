/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_net.h - the netlist of a design for the XC9500XL fitter.
 *
 * A signal is a physical value: the level at an input pad, the level at
 * the pad of an output pin read back, or the output of a node. Every
 * signal is a BDD variable (its index). A node is the logic of one
 * macrocell: a combinational function or the data of a register, with
 * its controls. Functions are BDDs over the signals and give the value
 * the macrocell holds or drives, so the pad of an output pin shows the
 * node's value as it is; active-low pins are folded in when the design
 * is read.
 *
 * The mapping (xc95_map.c) collapses, splits and adds nodes and then
 * gives every live node its macrocell form: a sum of product terms with
 * the polarity, the XOR term, D or T, and the control inputs.
 *
 * On the XC9500 the interconnect ANDs the outputs of the macrocells a
 * block input selects. A buried node with an output enable (gated)
 * drives its value there only while enabled and reads 1 otherwise, so
 * its value is f | !oe. A wired-AND signal (XS_WAND) is the AND of
 * macrocell outputs, each true or complemented, built on the
 * interconnect: the mapping (xc95_uim.c) turns a node that only ANDs
 * other macrocell outputs into one, and the node is gone.
 */
#ifndef XC95_NET_H
#define XC95_NET_H

#include <stdio.h>

#include "xc95_bdd.h"

enum { XS_PAD_IN, XS_PAD_READ, XS_NODE, XS_WAND };

typedef struct {
    char *name;
    int kind;
    int node;               /* XS_NODE: the node; XS_PAD_READ: the node of the pin;
                             * XS_WAND: the node it replaced */
    int pin;                /* package pin number, 0 for none */
    int number;             /* XS_NODE: the number the design gives the buried
                             * node (Pinnode n = name), 0 for none; read only
                             * with XNet.number_nodes */
    int fanout;             /* uses as a literal (set by the mapping) */
    XCover wand;            /* XS_WAND: one cube, the macrocell outputs it ANDs */
} XSig;

enum { XN_COMB, XN_DFF, XN_TFF, XN_LATCH };

/* controls of a node */
enum { XC_CLK, XC_CE, XC_AR, XC_AP, XC_OE, XC_LE, XC_COUNT };

#define XBDD_NONE (-2)          /* a control that is not there */

/* a control input of a macrocell */
enum { XCT_NONE, XCT_GLOBAL, XCT_PT };

typedef struct {
    int kind;
    int sig;                /* XCT_GLOBAL: the pad signal */
    int inv;                /* the macrocell inverts it (clock, OE) */
    XCover pt;              /* XCT_PT: one product term */
} XCtl;

typedef struct {
    int sig;                /* the signal it drives */
    int kind;               /* XN_* as read */
    XBdd f;                 /* value / D / T / latch data */
    XBdd ctl[XC_COUNT];     /* XBDD_NONE where absent */
    int global_req[XC_COUNT]; /* the design asks for a global net */
    int init;               /* power-up value of a register */
    int pad;                /* drives the pad of an output pin */
    int out_inv;            /* the design's signal is the complement of the node */
    int keep;               /* stays a node of its own */
    int dead;               /* collapsed into its users */
    int added;              /* made by the mapping */
    int absorbed;           /* 1 + the node this pad node took over, 0 none */
    int absorbed_inv;       /* holding the complement of that node */
    int absorbed_by;        /* 1 + the pad node that took this one over, 0 none */
    int gated;              /* buried, its output enable gates its value on the
                             * interconnect (XC9500): readers see f | !oe */
    /* the function as read, for the check */
    int orig_kind;
    XBdd orig_f, orig_ctl[XC_COUNT];
    /* macrocell form */
    int reg;                /* 0 combinational, 1 D, 2 T */
    int inv;                /* the sum is inverted */
    XCover sum;
    int has_xor;
    XCover xor_pt;          /* the product term XORed with the sum */
    XCtl c[XC_COUNT];       /* XC_CLK, XC_CE, XC_AR, XC_AP, XC_OE */
} XNode;

typedef struct {
    XSig *sig;
    int n_sig, cap_sig;
    XNode *node;
    int n_node, cap_node;
    char device[64];        /* as the design names it, or "" */
    char *source;           /* file name, for messages */
    char **prop;            /* fitter options of the design: name, value, ... */
    int n_prop;
    const char *prop_class; /* the PROPERTY class read, lower case; NULL: xilinx */
    int keep_inputs;        /* set before reading: a pin the PLA declares with
                             * its number that no logic reads is still an
                             * input signal (MAX 7000) */
    int number_nodes;       /* set before reading: a buried node the PLA
                             * declares with a number keeps it (XSig.number)
                             * and stays a node of its own (MAX 7000) */
} XNet;

void xnet_init(XNet *net);

/* A fitter option of the design (PROPERTY xilinx name = value); the last
 * one of a name counts. xnet_prop: its value, NULL if not given; the
 * name is compared without case. */
void xnet_add_prop(XNet *net, const char *name, const char *value);
const char *xnet_prop(const XNet *net, const char *name);
void xnet_free(XNet *net);
int xnet_add_sig(XNet *net, const char *name, int kind);
int xnet_add_node(XNet *net, int sig, int kind);
int xnet_find_sig(const XNet *net, const char *name);

/* Readers: 1 on success, else 0 with a message on stderr. */
int xc95_read_pla(FILE *fp, const char *file, XNet *net);
int xc95_read_edif(FILE *fp, const char *file, XNet *net);

typedef struct {
    int pterms;             /* most terms of one function before it is split */
    int inputs;             /* most inputs of one macrocell */
    int density;            /* collapse only when it saves macrocells */
    int n_gck, n_gts;       /* global nets of the device */
    int check;              /* compare the mapped netlist with the design */
    int extract;            /* shared logic becomes nodes of its own: 1 where
                             * paths get at most one level longer, 2 anywhere */
    int quiet;              /* logic too large to work with: the message goes
                             * to XMapStats.message, not to stderr */
    int xc9500;             /* no clock enable, and clocks and output enables are
                             * inverted on the global nets only, not per macrocell */
    int interconnect;       /* XC9500: wired ANDs and gated nodes on the interconnect */
    int wired_reads;        /* ... and terms that read several macrocell outputs
                             * read their wired AND (xc95_wired_reads()) */
    int xor_plain;          /* a sum XORed with a term is never inverted (MAX 7000) */
    int oe_literal;         /* an output enable that is not a single literal gets a
                             * node of its own (MAX 7000) */
    int t_plain;            /* a T register has no XOR term (MAX 7000) */
    /* the product terms of the sum a macrocell holds for node n in a form
     * (reg 0 comb, 1 D, 2 T; the sum inverted; with an XOR term), its
     * controls taking some of the macrocell's (MAX 7000); NULL: the
     * macrocells of a function are weighed as one per five terms */
    int (*cell_rows)(const void *ctx, const XNet *net, const XNode *n, int reg, int inv, int xor_term);
    const void *cell_rows_ctx;
    /* the macrocell of a pin (from 0, cell_rows_ctx its context), -1 for
     * none, and the node number before macrocell 0: a pad takes a node
     * that the design numbers (XSig.number) only where the number names
     * the pad's own macrocell. NULL: a pad takes no numbered node */
    int (*pin_cell)(const void *ctx, int pin);
    int node_base;
    int pad_takes;          /* a pad node that buffers or inverts a node takes
                             * its logic even where other nodes read it too:
                             * 1 the first such pad, 2 the last (or, where
                             * it cannot, the last of the others that can) */
    int ce_term;            /* the clock enable may stay a product term though the
                             * XC9500 has none (MAX 7000) */
    int expanders;          /* a buried node that is one product term or its
                             * complement costs no macrocell (a shared expander,
                             * MAX 7000): it is collapsed only where its users
                             * need no more macrocells for it */
    int expander_inputs;    /* with expanders: a shared expander counts as the
                             * inputs of its term against inputs, it and any
                             * other literal may be the XOR term, and nodes
                             * keep the inputs the design gives them (MAX 7000) */
    int init_low;           /* registers power up low, whatever they hold (MAX
                             * 7000S): a pad node does not take a register over
                             * as its complement where that would have to power
                             * up high */
} XMapOptions;

typedef struct {
    int macrocells, registers, pterms, sum_terms, xor_terms, control_terms;
    int collapsed, split_nodes, control_nodes;
    int pad_choices;        /* nodes several pads could take (opt->pad_takes) */
    int expander_choices;   /* decisions opt->expander_inputs changed */
    int extracted;          /* nodes made for shared logic */
    int unused;             /* buried nodes nothing reads, removed */
    int gck[3], n_gck;      /* signals on the global nets */
    int gck_inv[3];         /* XC9500: the net carries the complement */
    int gsr, gsr_inv;
    int gts[4], n_gts;
    int gts_inv[4];
    int checked, unchecked;
    int wired;              /* wired ANDs that replace a node */
    int wired_mcs, wired_pts;   /* the macrocells and product terms they save */
    int gated;              /* nodes whose output enable gates the interconnect */
    int wired_reads;        /* wired ANDs that terms read in place of macrocell outputs */
    char message[300];      /* see XMapOptions.quiet */
} XMapStats;

/* xc95_uim.c: the value of a node as its readers see it (a gated node
 * reads 1 while its output enable is off); a gated node made an ordinary
 * one with that value; the wired ANDs made of the mapped netlist (the
 * number). */
XBdd xc95_node_value(const XNode *n);
void xc95_ungate(XNode *n);
int xc95_wired_and(XNet *net, XMapStats *st);
/* Terms that read the same macrocell outputs, which nothing else reads,
 * read their wired AND on one block input instead (the number made). */
int xc95_wired_reads(XNet *net, XMapStats *st);

void xc95_map_defaults(XMapOptions *opt);
int xc95_map(XNet *net, const XMapOptions *opt, XMapStats *stats);
void xc95_map_write(FILE *fp, const XNet *net, const XMapStats *stats);

#endif
