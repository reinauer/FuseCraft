/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * max7_timing.c - the delays of a design fitted into a MAX 7000; see
 * max7_timing.h.
 *
 * Arrival times are found for one source at a time: an input pin (time
 * 0 at the pin) or a register (time 0 at its clock input). They go
 * through the PIA, product terms and combinational cells, and end at
 * output pins, register data and clock enables, array clocks and the
 * sources of output enables.
 */
#include "max7_timing.h"

#include <stdlib.h>
#include <string.h>

#include "max7000.h"

enum {
    T_IN, T_IO, T_SEXP, T_PEXP, T_LAD, T_IOE, T_OD1, T_OD3, T_ZX1, T_ZX3, T_SU, T_RD, T_COMB, T_IC, T_EN,
    T_GLOB, T_PIA, T_CH, T_CL, T_ACH, T_ACL, T_LPA, T_COUNT
};

/* The internal timing parameters of the MAX 7000 data sheet (tables 28,
 * 30, 32, 34, 36 and 38 of version 6.6), with the clock high and low
 * times of its external parameters, in 0.1 ns. The data sheet has no
 * EPM7512AE or B: theirs are the delays of the Verilog netlists MAX+PLUS
 * II writes for their fits (tLAD its AND and XOR gates, tIC its array clock
 * AND gate and delay, tEN its clock enable gate and the difference of its
 * enable and data setup). fanout: tPIA grows by fanout/100 ns for each
 * LAB beyond the first that a signal reaches, rounded up to 0.1 ns.
 * family: the start of the names of the parts the entry is for, all where
 * NULL. LPA, the low-power adder, is -1 where the delays do not give
 * it (the EPM7512AE and B). */
typedef struct {
    const char *family;
    unsigned cells;
    const char *grade;
    int fanout;
    short t[T_COUNT];
} Grade;

static const Grade grades[] = {
    /*                       tIN tIO SEXP PEXP LAD IOE OD1 OD3 ZX1 ZX3 tSU tRD COMB tIC tEN GLOB PIA tCH tCL ACH ACL LPA */
    {NULL, 32, "-5", 0, {2, 2, 31, 9, 26, 7, 2, 52, 40, 90, 8, 12, 9, 27, 26, 16, 11, 20, 20, 25, 25, 120}},
    {NULL, 32, "-6", 0, {2, 2, 38, 11, 33, 8, 3, 53, 40, 90, 10, 16, 11, 34, 33, 14, 11, 25, 25, 25, 25, 100}},
    {NULL, 32, "-7", 0, {3, 3, 46, 14, 40, 10, 4, 54, 40, 90, 13, 19, 14, 42, 40, 17, 14, 30, 30, 30, 30, 100}},
    {NULL, 32, "-10", 0, {5, 5, 50, 8, 50, 20, 15, 55, 50, 90, 20, 20, 20, 50, 50, 10, 10, 40, 40, 40, 40, 110}},
    {NULL, 64, "-5", 10, {2, 2, 31, 9, 26, 7, 2, 52, 40, 90, 8, 12, 9, 27, 26, 16, 11, 20, 20, 25, 25, 120}},
    {NULL, 64, "-6", 10, {2, 2, 38, 11, 32, 8, 3, 53, 40, 90, 10, 16, 10, 33, 32, 19, 13, 25, 25, 25, 25, 110}},
    {NULL, 64, "-7", 0, {5, 5, 40, 8, 30, 20, 20, 70, 40, 90, 30, 10, 10, 30, 30, 10, 10, 30, 30, 30, 30, 100}},
    {NULL, 64, "-10", 0, {5, 5, 50, 8, 50, 20, 15, 55, 50, 90, 20, 20, 20, 50, 50, 10, 10, 40, 40, 40, 40, 110}},
    {NULL, 128, "-6", 10, {2, 2, 37, 11, 30, 7, 4, 54, 40, 90, 10, 14, 10, 31, 30, 20, 14, 30, 30, 30, 30, 110}},
    {NULL, 128, "-7", 0, {5, 5, 40, 8, 30, 20, 20, 70, 40, 90, 30, 10, 10, 30, 30, 10, 10, 30, 30, 30, 30, 100}},
    {NULL, 128, "-10", 0, {5, 5, 50, 8, 50, 20, 15, 55, 50, 90, 20, 20, 20, 50, 50, 10, 10, 40, 40, 40, 40, 110}},
    {NULL, 128, "-15", 0, {20, 20, 80, 10, 60, 30, 40, 80, 60, 100, 40, 10, 10, 60, 60, 10, 20, 50, 50, 60, 60, 130}},
    {NULL, 160, "-6", 10, {2, 2, 36, 10, 28, 7, 4, 54, 40, 90, 10, 13, 10, 29, 28, 20, 16, 30, 30, 30, 30, 110}},
    {NULL, 160, "-7", 10, {3, 3, 43, 13, 34, 9, 5, 55, 40, 90, 12, 16, 13, 35, 34, 24, 20, 30, 30, 30, 30, 100}},
    {NULL, 160, "-10", 0, {5, 5, 50, 8, 50, 20, 15, 55, 50, 90, 20, 20, 20, 50, 50, 10, 10, 40, 40, 40, 40, 110}},
    {NULL, 160, "-15", 0, {20, 20, 80, 10, 60, 30, 40, 80, 60, 100, 40, 10, 10, 60, 60, 10, 20, 50, 50, 60, 60, 130}},
    {NULL, 192, "-7", 10, {3, 3, 42, 12, 31, 9, 5, 55, 40, 90, 11, 14, 12, 32, 31, 25, 24, 30, 30, 30, 30, 100}},
    {NULL, 192, "-10", 0, {5, 5, 50, 8, 50, 20, 15, 55, 50, 90, 20, 20, 20, 50, 50, 10, 10, 40, 40, 40, 40, 110}},
    {NULL, 192, "-15", 0, {20, 20, 80, 10, 60, 30, 40, 70, 60, 100, 40, 10, 10, 60, 60, 10, 20, 50, 50, 60, 60, 130}},
    {NULL, 256, "-7", 10, {3, 3, 39, 11, 26, 8, 5, 55, 40, 90, 11, 11, 11, 29, 26, 28, 30, 30, 30, 30, 30, 100}},
    {NULL, 256, "-10", 0, {5, 5, 50, 8, 50, 20, 15, 55, 50, 90, 20, 20, 20, 50, 50, 10, 10, 40, 40, 40, 40, 110}},
    {NULL, 256, "-15", 0, {20, 20, 80, 10, 60, 30, 40, 80, 60, 100, 40, 10, 10, 60, 60, 10, 20, 50, 50, 60, 60, 130}},
    {"EPM7512AE", 512, "-7", 10, {7, 7, 27, 4, 22, 0, 10, 60, 40, 90, 21, 13, 6, 18, 10, 17, 30, 30, 30, 30, 30, -1}},
    {"EPM7512AE", 512, "-10", 10, {9, 9, 35, 5, 28, 0, 15, 65, 50, 100, 30, 17, 8, 23, 13, 22, 40, 40, 40, 40, 40, -1}},
    {"EPM7512AE", 512, "-12", 10, {10, 10, 44, 6, 35, 0, 17, 67, 50, 100, 35, 21, 10, 29, 17, 27, 48, 50, 50, 50, 50, -1}},
    {"EPM7512B", 512, "-5", 12, {3, 3, 15, 4, 17, 1, 9, 59, 28, 78, 15, 5, 2, 18, 15, 20, 24, 30, 30, 30, 30, -1}},
    {"EPM7512B", 512, "-7", 12, {3, 3, 21, 5, 23, 2, 12, 62, 38, 88, 20, 7, 3, 24, 20, 28, 34, 30, 30, 30, 30, -1}},
    {"EPM7512B", 512, "-10", 12, {5, 5, 27, 7, 30, 2, 16, 66, 50, 100, 26, 10, 4, 31, 26, 36, 45, 40, 40, 40, 40, -1}},
};

enum { NONE = -1 };

typedef struct {
    const XNet *net;
    const M7Fit *fit;
    const M7Config *cfg;
    const Grade *g;
    int src;                /* the source: an input signal, or a register node (-(node + 1)) */
    int *arr;               /* per node: the arrival at the output of a combinational cell */
    char *state;            /* per node: 0 not seen, 1 being evaluated, 2 done */
    unsigned *labs;         /* per signal: the LABs whose PIA lines select it (bit l: LAB l) */
} T;

static void *xalloc(size_t n)
{
    void *p = calloc(1, n ? n : 1);
    if (!p) {
        fprintf(stderr, "max7fit: out of memory\n");
        exit(2);
    }
    return p;
}

static int grade_fits(const Grade *g, const max7_part_t *part)
{
    return g->cells == part->cells && (!g->family || !strncmp(part->order, g->family, strlen(g->family)));
}

int max7_speed_grades(const max7_part_t *part, const char **names, int max)
{
    int n = 0;
    for (size_t k = 0; k < sizeof(grades) / sizeof(*grades); k++)
        if (grade_fits(&grades[k], part)) {
            if (n < max) names[n] = grades[k].grade;
            n++;
        }
    return n;
}

static const Grade *find_grade(const max7_part_t *part, const char *grade)
{
    for (size_t k = 0; k < sizeof(grades) / sizeof(*grades); k++)
        if (grade_fits(&grades[k], part) && !strcmp(grades[k].grade, grade)) return &grades[k];
    return NULL;
}

static int later(int a, int b) { return a > b ? a : b; }

static int cell_of(const T *t, int i) { return i >= 0 ? t->fit->node_cell[i] : -1; }

/* tLPA where node i (a cell, or a shared expander) runs at low power;
 * the data sheet adds it to tLAD, tSEXP, tIC, tEN and tACL */
static int lpa(const T *t, int i)
{
    return i >= 0 && t->fit->node_low && t->fit->node_low[i] && t->g->t[T_LPA] > 0 ? t->g->t[T_LPA] : 0;
}

static int is_reg(const T *t, int i)
{
    int c = cell_of(t, i);
    return c >= 0 && t->net->node[i].reg;
}

/* the shared expander node of signal s, -1 */
static int exp_node(const T *t, int s)
{
    const XSig *x = &t->net->sig[s];
    if (x->kind != XS_NODE || x->node < 0 || !t->fit->node_exp) return -1;
    return t->fit->node_exp[x->node] & M7_EXP_NODE ? x->node : -1;
}

/* the delay from the pin of input signal s to its PIA output */
static int pin_in(const T *t, int s)
{
    int pin = t->fit->sig_pin[s];
    return t->g->t[max7_pin_dedicated(t->cfg->part, pin) >= 0 ? T_IN : T_IO];
}

static int pia(const T *t, int s)
{
    int n = 0;
    for (unsigned m = t->labs[s]; m; m &= m - 1) n++;
    return t->g->t[T_PIA] + (n > 1 ? (t->g->fanout * (n - 1) + 9) / 10 : 0);
}

static int comb_out(T *t, int i);

/* signal s is read in the LABs of mask: through the PIA, or the inputs
 * of the expander it is (and of the expanders that one reads) */
static void exp_labs(T *t, int s, unsigned mask, int depth)
{
    int j = exp_node(t, s);
    if (j < 0) {
        t->labs[s] |= mask;
        return;
    }
    for (int m = 0; depth <= 8 && m < t->net->node[j].sum.start[1]; m++)
        exp_labs(t, t->net->node[j].sum.lit[m] >> 1, mask, depth + 1);
}

/* the arrival of literal lit at the logic array; a shared expander reads
 * its term's literals, and adds tSEXP where its complement is read as
 * the expander (a term that reads the node itself takes the literals) */
static int lit_arrival(T *t, int lit, int depth)
{
    int s = lit >> 1, j = exp_node(t, s);
    if (j >= 0) {
        if (depth > 8) return NONE;
        const XCover *c = &t->net->node[j].sum;
        int a = NONE;
        for (int k = 0; k < c->start[1]; k++) a = later(a, lit_arrival(t, c->lit[k], depth + 1));
        int pos = (t->fit->node_exp[j] & M7_EXP_POS) != 0;
        int as_term = pos ? !(lit & 1) : (lit & 1);
        if (a != NONE && !as_term && c->start[1] > 1) a += t->g->t[T_SEXP] + lpa(t, j);
        return a;
    }
    const XSig *x = &t->net->sig[s];
    if (x->kind == XS_PAD_IN || x->kind == XS_PAD_READ) return t->src == s ? pin_in(t, s) + pia(t, s) : NONE;
    if (x->kind != XS_NODE || x->node < 0 || cell_of(t, x->node) < 0) return NONE;
    if (is_reg(t, x->node)) return t->src == -(x->node + 1) ? t->g->t[T_RD] + pia(t, s) : NONE;
    int a = comb_out(t, x->node);
    return a == NONE ? NONE : a + pia(t, s);
}

/* the latest arrival of the literals of a cover */
static int cover_arrival(T *t, const XCover *c)
{
    int a = NONE;
    for (int k = 0; c && k < xcover_lits(c); k++) a = later(a, lit_arrival(t, c->lit[k], 0));
    return a;
}

/* the rows a cell setting gives the sum (bit r clear: row r) */
static int sum_rows(unsigned mode)
{
    int n = 0;
    for (int r = 0; r < 5; r++) n += !(mode & (1u << r));
    return n;
}

/* the arrival of the sum of node i at its cell's OR gate: a term from
 * the d-th cell below that lends it terms passes d cells (tPEXP each) */
static int sum_arrival(T *t, int i)
{
    const XNode *n = &t->net->node[i];
    int cell = cell_of(t, i), donors = t->fit->node_donors[i];
    if (cell < 0) return NONE;      /* not placed */
    int own = sum_rows(t->cfg->cell[cell].mode), a = NONE;
    for (int k = 0; k < n->sum.n; k++) {
        int d = 0, left = k - own;
        for (int l = 1; l <= donors && left >= 0; l++) {
            d = l;
            left -= 5 - (int)(t->cfg->cell[cell - l].mode & 1);
        }
        int at = NONE;
        for (int q = n->sum.start[k]; q < n->sum.start[k + 1]; q++) at = later(at, lit_arrival(t, n->sum.lit[q], 0));
        if (n->sum.start[k] == n->sum.start[k + 1] && t->src == -(i + 1)) at = 0;
        if (at != NONE) a = later(a, at + t->g->t[T_LAD] + lpa(t, i) + d * t->g->t[T_PEXP]);
    }
    if (n->has_xor) {
        int x = cover_arrival(t, &n->xor_pt);
        if (x != NONE) a = later(a, x + t->g->t[T_LAD] + lpa(t, i));
    }
    return a;
}

/* the arrival at the output of combinational node i */
static int comb_out(T *t, int i)
{
    if (t->state[i] == 2) return t->arr[i];
    if (t->state[i] == 1) return NONE;      /* a loop */
    t->state[i] = 1;
    int a = sum_arrival(t, i);
    if (a != NONE) a += t->g->t[T_COMB];
    t->arr[i] = a;
    t->state[i] = 2;
    return a;
}

/* the control of register i as a product term, or the literal of its
 * global net; NULL where there is none */
static const XCover *control(const XNode *n, int k, XCover *lit)
{
    const XCtl *c = &n->c[k];
    if (c->kind == XCT_PT) return &c->pt;
    if (c->kind != XCT_GLOBAL) return NULL;
    lit->n = 1;
    lit->start[0] = 0;
    lit->start[1] = 1;
    lit->lit[0] = 2 * c->sig + (c->inv ? 1 : 0);
    return lit;
}

/* the arrival of the clock of register i, NONE where it does not come
 * from the source */
static int clock_arrival(T *t, int i)
{
    const XNode *n = &t->net->node[i];
    int cell = cell_of(t, i);
    if (cell < 0) return NONE;      /* not placed */
    unsigned mode = t->cfg->cell[cell].mode;
    if (!(mode & 0x20)) {
        /* a global clock: its dedicated pin */
        const XCtl *c = &n->c[XC_CLK];
        return c->kind == XCT_GLOBAL && t->src == c->sig ? t->g->t[T_IN] + t->g->t[T_GLOB] : NONE;
    }
    int starts[2] = {0, 2};
    int lits[1];
    XCover one = {0};
    one.start = starts;
    one.lit = lits;
    int a = cover_arrival(t, control(n, XC_CLK, &one));
    return a == NONE ? NONE : a + t->g->t[T_IC] + lpa(t, i);
}

/* the arrival of the data and clock enable of register i */
static int data_arrival(T *t, int i)
{
    const XNode *n = &t->net->node[i];
    int a = sum_arrival(t, i);
    if (n->c[XC_CE].kind == XCT_PT) {
        int e = cover_arrival(t, &n->c[XC_CE].pt);
        if (e != NONE) a = later(a, e + t->g->t[T_EN] + lpa(t, i));
    }
    return a;
}

static void begin(T *t, int src)
{
    t->src = src;
    memset(t->state, 0, (size_t)t->net->n_node + 1);
}

static int out_delay(const T *t, int i, int enable)
{
    int slot = max7_pad_slot(t->cfg->part, cell_of(t, i));
    int slow = slot >= 0 && t->cfg->pad[slot].slow;
    return t->g->t[enable ? (slow ? T_ZX3 : T_ZX1) : (slow ? T_OD3 : T_OD1)];
}

/* the arrival of the output enable of pad node i at its pad, NONE: from
 * a dedicated input (OE1, OE2) tIN + tGLOB; from an I/O pin or a cell
 * through the PIA, then tIOE */
static int enable_arrival(T *t, int i)
{
    int slot = max7_pad_slot(t->cfg->part, cell_of(t, i));
    if (slot < 0) return NONE;
    int k = t->cfg->pad[slot].oe;
    if (k < 0 || k >= (int)max7_enables(t->cfg->part) || t->cfg->oe[k] < 0) return NONE;
    int src = max7_enable_route(t->cfg->part, (unsigned)k, (unsigned)t->cfg->oe[k]);
    const short *g = t->g->t;
    for (int s = 0; s < t->net->n_sig && src > 0; s++) {
        const XSig *x = &t->net->sig[s];
        if ((x->kind != XS_PAD_IN && x->kind != XS_PAD_READ) || t->fit->sig_pin[s] != src) continue;
        if (t->src != s) return NONE;
        if (max7_pin_dedicated(t->cfg->part, src) >= 0) return g[T_IN] + g[T_GLOB];
        return g[T_IO] + g[T_PIA] + g[T_IOE];
    }
    for (int j = 0; j < t->net->n_node && src < 0; j++)
        if (cell_of(t, j) == -src - 1) {
            int a = is_reg(t, j) ? (t->src == -(j + 1) ? g[T_RD] : NONE) : comb_out(t, j);
            return a == NONE ? NONE : a + g[T_PIA] + g[T_IOE];
        }
    return NONE;
}

static void take(M7Path *p, int value, int from, int to, int clock)
{
    if (value != NONE && value > p->value) {
        p->value = value;
        p->from = from;
        p->to = to;
        p->clock = clock;
    }
}

static int is_input(const XNet *net, int s) { return net->sig[s].kind == XS_PAD_IN || net->sig[s].kind == XS_PAD_READ; }

int max7_timing(const XNet *net, const M7Fit *fit, const M7Config *cfg, const char *grade, M7Timing *out)
{
    const Grade *g = find_grade(cfg->part, grade);
    if (!g) return 0;
    memset(out, 0, sizeof(*out));
    snprintf(out->grade, sizeof(out->grade), "%s", grade);
    M7Path none = {NONE, -1, -1, -1};
    out->tpd = out->tsu = out->tco = out->tpzx = none;
    int n_node = net->n_node, n_sig = net->n_sig;
    T t = {net, fit, cfg, g, 0, NULL, NULL, NULL};
    t.arr = xalloc(((size_t)n_node + 1) * sizeof(int));
    t.state = xalloc((size_t)n_node + 1);
    t.labs = xalloc(((size_t)n_sig + 1) * sizeof(*t.labs));
    /* the LABs that select each signal: those of the cells that read it,
     * through the shared expanders they hold too */
    for (int i = 0; i < n_node; i++) {
        int cell = cell_of(&t, i);
        if (cell < 0) continue;
        const XNode *n = &net->node[i];
        const XCover *covers[XC_COUNT + 2] = {&n->sum, n->has_xor ? &n->xor_pt : NULL};
        for (int k = 0; k < XC_COUNT; k++) covers[k + 2] = n->c[k].kind == XCT_PT ? &n->c[k].pt : NULL;
        if (n->reg && n->c[XC_CLK].kind == XCT_GLOBAL && (cfg->cell[cell].mode & 0x20))
            t.labs[n->c[XC_CLK].sig] |= 1u << (cell / 16);
        for (int q = 0; q < XC_COUNT + 2; q++)
            for (int l = 0; covers[q] && l < xcover_lits(covers[q]); l++) {
                exp_labs(&t, covers[q]->lit[l] >> 1, 1u << (cell / 16), 0);
            }
    }
    /* the clock pins: per register the clock pin signal that reaches it */
    int *clk_pin = xalloc(((size_t)n_node + 1) * sizeof(int));
    int *clk_at = xalloc(((size_t)n_node + 1) * sizeof(int));
    for (int i = 0; i < n_node; i++) clk_pin[i] = -1;
    for (int s = 0; s < n_sig; s++) {
        if (!is_input(net, s)) continue;
        begin(&t, s);
        for (int i = 0; i < n_node; i++) {
            if (!is_reg(&t, i)) continue;
            int c = clock_arrival(&t, i);
            if (c != NONE && (clk_pin[i] < 0 || c < clk_at[i])) {
                clk_pin[i] = s;
                clk_at[i] = c;
            }
        }
    }
    /* from every input pin: tPD, tSU, tPZX */
    for (int s = 0; s < n_sig; s++) {
        if (!is_input(net, s)) continue;
        begin(&t, s);
        for (int i = 0; i < n_node; i++) {
            if (cell_of(&t, i) < 0) continue;
            const XNode *n = &net->node[i];
            if (n->pad) {
                int e = enable_arrival(&t, i);
                if (e != NONE) take(&out->tpzx, e + out_delay(&t, i, 1), s, n->sig, -1);
            }
            if (!n->reg) {
                if (n->pad) {
                    int a = comb_out(&t, i);
                    if (a != NONE) take(&out->tpd, a + out_delay(&t, i, 0), s, n->sig, -1);
                }
            } else if (clk_pin[i] >= 0) {
                int d = data_arrival(&t, i);
                if (d != NONE) take(&out->tsu, d + g->t[T_SU] - clk_at[i], s, n->sig, clk_pin[i]);
            }
        }
    }
    /* from every register: tCO, fMAX */
    for (int r = 0; r < n_node; r++) {
        if (!is_reg(&t, r) || clk_pin[r] < 0) continue;
        begin(&t, -(r + 1));
        for (int i = 0; i < n_node; i++) {
            if (cell_of(&t, i) < 0) continue;
            const XNode *n = &net->node[i];
            if (n->pad && (i == r || !n->reg)) {
                int a = i == r ? g->t[T_RD] : comb_out(&t, i);
                if (a != NONE) take(&out->tco, clk_at[r] + a + out_delay(&t, i, 0), clk_pin[r], n->sig, clk_pin[r]);
            }
            if (n->pad) {
                int e = enable_arrival(&t, i);
                if (e != NONE)
                    take(&out->tco, clk_at[r] + e + out_delay(&t, i, 1), clk_pin[r], n->sig, clk_pin[r]);
            }
            if (!is_reg(&t, i) || clk_pin[i] != clk_pin[r]) continue;
            int d = data_arrival(&t, i);
            if (d == NONE) continue;
            int k;
            for (k = 0; k < out->n_clock && out->fmax[k].clock != clk_pin[r]; k++) {}
            if (k == out->n_clock) {
                if (k == (int)(sizeof(out->fmax) / sizeof(*out->fmax))) continue;
                out->fmax[k] = none;
                out->fmax[k].clock = clk_pin[r];
                out->n_clock++;
            }
            int global = !(cfg->cell[cell_of(&t, i)].mode & 0x20);
            int floor = global ? g->t[T_CH] + g->t[T_CL] : g->t[T_ACH] + g->t[T_ACL] + lpa(&t, i);
            int period = clk_at[r] + d + g->t[T_SU] - clk_at[i];
            take(&out->fmax[k], period > floor ? period : floor, net->node[r].sig, net->node[i].sig, clk_pin[r]);
        }
    }
    free(clk_pin);
    free(clk_at);
    free(t.arr);
    free(t.state);
    free(t.labs);
    return 1;
}

static void put_ns(FILE *fp, int v)
{
    if (v < 0) fprintf(fp, "%7s", "-");
    else fprintf(fp, "%5d.%d", v / 10, v % 10);
}

static void put_mhz(FILE *fp, int period)
{
    if (period <= 0) fprintf(fp, "%7s", "-");
    else fprintf(fp, "%7.1f", 10000.0 / period);
}

static const char *name(const XNet *net, int s) { return s >= 0 ? net->sig[s].name : "?"; }

void max7_timing_report(FILE *fp, const XNet *net, const M7Fit *fit, const M7Config *cfg)
{
    const max7_part_t *p = cfg->part;
    const char *names[8];
    int n = max7_speed_grades(p, names, 8);
    if (!n) return;
    const char *dash = strchr(cfg->device, '-');
    const char *grade = dash && find_grade(p, dash) ? dash : names[n - 1];
    M7Timing t;
    if (!max7_timing(net, fit, cfg, grade, &t)) return;
    fprintf(fp, "\nTiming (%s) at speed grade %s%s\n\n",
            find_grade(p, grade)->family ? "the MAX 7000 data sheet model, MAX+PLUS II's delays"
                                         : "the MAX 7000 data sheet model",
            grade,
            dash && find_grade(p, dash) ? "" : dash ? ", the slowest: the device names an unknown grade"
                                                    : ", the slowest: the device names none");
    struct {
        const char *what;
        const M7Path *path;
    } rows[] = {{"tPD ", &t.tpd}, {"tSU ", &t.tsu}, {"tCO ", &t.tco}, {"tPZX", &t.tpzx}};
    if (fit->low_cells && find_grade(p, grade)->t[T_LPA] < 0)
        fprintf(fp, "The low-power adder tLPA of this part is not known: low-power cells are timed as turbo "
                    "cells.\n\n");
    for (size_t k = 0; k < sizeof(rows) / sizeof(*rows); k++) {
        const M7Path *q = rows[k].path;
        if (q->value < 0) continue;
        fprintf(fp, "%s  ", rows[k].what);
        put_ns(fp, q->value);
        fprintf(fp, " ns   %s -> %s", name(net, q->from), name(net, q->to));
        if (q == &t.tsu) fprintf(fp, " (clock %s)", name(net, q->clock));
        fprintf(fp, "\n");
    }
    for (int k = 0; k < t.n_clock; k++) {
        fprintf(fp, "fMAX  ");
        put_mhz(fp, t.fmax[k].value);
        fprintf(fp, " MHz  clock %s: %s -> %s, ", name(net, t.fmax[k].clock), name(net, t.fmax[k].from),
                name(net, t.fmax[k].to));
        put_ns(fp, t.fmax[k].value);
        fprintf(fp, " ns\n");
    }
    fprintf(fp, "\nGrade   tPD/ns  tSU/ns  tCO/ns  fMAX/MHz\n");
    for (int k = 0; k < n; k++) {
        M7Timing u;
        if (!max7_timing(net, fit, cfg, names[k], &u)) continue;
        int worst = 0;
        for (int c = 0; c < u.n_clock; c++)
            if (u.fmax[c].value > worst) worst = u.fmax[c].value;
        fprintf(fp, "%-6s", names[k]);
        put_ns(fp, u.tpd.value);
        fprintf(fp, " ");
        put_ns(fp, u.tsu.value);
        fprintf(fp, " ");
        put_ns(fp, u.tco.value);
        fprintf(fp, "  ");
        put_mhz(fp, worst);
        fprintf(fp, "\n");
    }
}
