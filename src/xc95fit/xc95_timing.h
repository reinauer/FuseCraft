/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_timing.h - path delays of an XC9500XL or XC9500 configuration.
 *
 * The model is built from the device configuration (xc95_cfg.h), the
 * same data the fuse map is written from, so that it times the device as
 * programmed. Every element has the delay of the speed data of its grade
 * (Xc95Speed): pad to block input, macrocell output to block input
 * (feedback), block input through a product term into the sum (high
 * performance or low power), each macrocell an exported term passes,
 * sum to combinational output, clock to register output, set/reset to
 * register output, output buffer by slew rate, and the global and term
 * clocks, set/resets, clock enables and output enables. On the XC9500 a
 * block input is a pad, the wired AND of macrocell outputs on the
 * interconnect, or the local feedback of a macrocell of the block.
 */
#ifndef XC95_TIMING_H
#define XC95_TIMING_H

#include <stdint.h>
#include <stdio.h>

#include "xc95_cfg.h"
#include "xc95_dev.h"

enum { XT_MAX_SLOTS = XC95_MAX_FBS * XC95_MCS };

/* what a control of a macrocell comes from */
enum { XTC_NONE, XTC_PT, XTC_GLOBAL };

/* an exported term that reaches a macrocell's sum */
typedef struct {
    short mc;                   /* the macrocell the term sits in */
    signed char pt;
    signed char hops;           /* macrocells it passes: 1 for the neighbour */
} XTImport;

typedef struct {
    int used;
    int comb;                   /* the output is the combinational one */
    int tff;
    int init, inv;
    int slow;
    int gnd;                    /* the pin is driven low, whatever the logic */
    int pin;                    /* the pin the macrocell drives, 0 none */
    int alloc[XC95_PTS];        /* XC95_V_NONE, SUM, EXPORT, SPECIAL */
    int hp[XC95_PTS];
    uint64_t pos[XC95_PTS], neg[XC95_PTS];
    int clk, clk_k, clk_inv;    /* XTC_*, the global clock k */
    int ce_pt;                  /* term of the clock enable, 0 none */
    int rst, set;               /* XTC_* */
    int oe, oe_k, oe_inv;       /* XTC_NONE: always on (oe_inv) or off */
    int xor_pt;                 /* term 4 is XORed with the sum */
    int uim_oe;                 /* XC9500: drives the interconnect: XTC_NONE never,
                                 * XTC_GLOBAL always, XTC_PT with the output enable
                                 * oe_mux, oe_mux_k (XTC_*, the global enable k) */
    int oe_mux, oe_mux_k;
    int uim_inv;                /* XC9500: inverted on the interconnect */
    int n_imp;
    XTImport imp[XC95_MCS * XC95_PTS];
} XTMc;

typedef struct {
    const Xc95Device *d;
    const Xc95Package *pkg;
    const Xc95Speed *sp;
    int n_slots, n_src;
    int keeper;                 /* retain undriven input pad levels */
    XTMc mc[XT_MAX_SLOTS];
    signed char src_kind[XC95_MAX_FBS][XC95_MAX_IMUX];  /* XC95_SRC_* */
    short src_mc[XC95_MAX_FBS][XC95_MAX_IMUX];
    int xc9500;
    int fclk[3];                /* macrocell of the global clock pad, -1 off */
    int foe[4];
    int fclk_inv[3], foe_inv[4];  /* XC9500: the global net inverted */
    /* XC9500: per block, block input and source block the macrocells
     * (bit mc) in the wired AND */
    uint32_t uim[XC95_MAX_FBS][XC95_UIM_INPUTS][XC95_MAX_FBS];
    int fsr, fsr_inv;
    int pin_of_mc[XT_MAX_SLOTS];
    const char *pad_name[XT_MAX_SLOTS];     /* the signal at a pad, NULL */
    const char *mc_name[XT_MAX_SLOTS];      /* the node of a macrocell, NULL */
    /* arrivals from source s (0..n_slots-1 a pad, n_slots + m the output
     * of register m) in ps, -1 for none: at the sum of a macrocell and at
     * its combinational output */
    int *d_max, *d_min, *c_max, *c_min;
    unsigned char *state;
} XTiming;

/* Build the model of a configuration for a speed grade (0 the fastest);
 * the names may be set afterwards. 0 and err if the device has no such
 * grade. */
int xc95_timing_build(XTiming *t, const Xc95Config *cfg, int grade, char *err, size_t err_size);
void xc95_timing_free(XTiming *t);

/* The delay of term pt of macrocell m into a sum, with hops macrocells
 * of export chain before it (0: its own sum). */
int xc95_timing_term(const XTiming *t, int m, int pt, int hops);

/* The delay of set or reset term pt (2 or 3) of macrocell m. On the
 * XC9500 such a term is a term like those of the sum and has their delay,
 * in high performance or low power as the term is; the XC9500XL has a
 * delay of its own for it. */
int xc95_timing_sr_term(const XTiming *t, int m, int pt);

/* The path delay section of the fit report. */
void xc95_timing_report(FILE *fp, XTiming *t);

/* The longest path in ps: the latest arrival at an output pin, or with the
 * setup time at the data of a register; -1 for none. */
int xc95_timing_worst(XTiming *t);

/* Name of a source of the arrival arrays: the signal at a pad (or its
 * pin), or the register. */
const char *xc95_timing_source(const XTiming *t, int s, char *buf, size_t size);

#endif
