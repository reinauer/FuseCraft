/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, LinCUPL team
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
 */
#ifndef XC95_NET_H
#define XC95_NET_H

#include <stdio.h>

#include "xc95_bdd.h"

enum { XS_PAD_IN, XS_PAD_READ, XS_NODE };

typedef struct {
    char *name;
    int kind;
    int node;               /* XS_NODE: the node; XS_PAD_READ: the node of the pin */
    int pin;                /* package pin number, 0 for none */
    int fanout;             /* uses as a literal (set by the mapping) */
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
    int xc9500;             /* no clock enable, and clocks and output enables are
                             * inverted on the global nets only, not per macrocell */
} XMapOptions;

typedef struct {
    int macrocells, registers, pterms, sum_terms, xor_terms, control_terms;
    int collapsed, split_nodes, control_nodes;
    int unused;             /* buried nodes nothing reads, removed */
    int gck[3], n_gck;      /* signals on the global nets */
    int gck_inv[3];         /* XC9500: the net carries the complement */
    int gsr, gsr_inv;
    int gts[4], n_gts;
    int gts_inv[4];
    int checked, unchecked;
} XMapStats;

void xc95_map_defaults(XMapOptions *opt);
int xc95_map(XNet *net, const XMapOptions *opt, XMapStats *stats);
void xc95_map_write(FILE *fp, const XNet *net, const XMapStats *stats);

#endif
