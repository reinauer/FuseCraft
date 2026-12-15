/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, LinCUPL team
 *
 * max7_fit.c - fit a mapped netlist into a MAX 7000S device.
 *
 * 1. Every live node gets its cell setting: the D or T register or
 *    combinational cell, the clock (the first global clock GCLK1, the
 *    second one, which is GCLK2 or GCLK1 inverted for the whole device,
 *    or a product term), the clear (the global clear GCLRn or a product
 *    term), the preset (a product term), the XOR term and the inversion.
 *    Only the settings the MAX 7000 reader of jedsim decodes are used. A
 *    setting gives the sum some of the five product terms of the cell
 *    (the others carry controls); a sum with more terms takes all five
 *    terms of up to three cells below it in the same LAB (parallel
 *    expanders), which then do nothing else. A global control whose pin
 *    is not that of the global net becomes a product term; a form that
 *    no setting takes is turned into a plain sum.
 * 2. Pins. An output pin takes the cell behind it; an input pin takes its
 *    pad, or is a dedicated input. Pins the design leaves open take free
 *    pads.
 * 3. LABs. The nodes go to the LAB that gains the fewest PIA inputs and
 *    has a free run of cells for the node and its lenders, the largest
 *    first; a LAB reads at most 36 signals. Failing that, a node goes
 *    where it overfills a LAB least, and step 4 moves nodes out again.
 * 4. Cells and routing. Every PIA line of a LAB selects one of a few
 *    sources (pins and cell outputs), the global output enables likewise.
 *    The signals of each LAB are matched to its lines and the output
 *    enables to the global enables; an enable can also come from a cell
 *    that repeats its signal. Where that falls short, buried nodes move
 *    to other cells and LABs and open pins to other pads until
 *    everything is routed. The caller can help a fit that fails: a node
 *    behind a pin may get its sum from another cell (max7_split), an
 *    enable from a cell that repeats it (max7_oe_buffer), and a register
 *    with a preset no setting takes may hold its complement with a
 *    clear (max7_unfold).
 * 5. The configuration: settings, terms (each literal on the line that
 *    carries its signal), lines, enables and pads.
 *
 * max7_fit_check reads the written POF back with the MAX 7000 reader and
 * compares every cell and pin with the netlist.
 *
 * Everything depends only on the netlist and the seed.
 */
#include "max7_fit.h"

#include <stdlib.h>
#include <string.h>

#include "max7000.h"
#include "sim_equations.h"
#include "xc95_min.h"

enum { CK_NONE, CK_G1, CK_G2, CK_PT };
enum { AR_NONE, AR_GCLR, AR_PT };
enum { MAX_DONORS = 3, DONOR_MODE = 0x10a0, REPAIR_STEPS = 6000 };

/* ---- cell settings ---- */

typedef struct {
    unsigned mode;
    int reg;                /* 0 combinational, 1 D, 2 T */
    int rows;               /* bit r: row r is part of the sum */
    int nrows;
    int xor1;               /* row 1 is the XOR input */
    int inv;                /* the cell inverts its sum (the register: its data) */
    int ck, ce, ar, ap;     /* row 3: clock or clock enable; row 2 clear; row 4 preset */
} Profile;

static Profile g_prof[256];
static int g_nprof;

static void profiles(void)
{
    if (g_nprof) return;
    for (unsigned mode = 0; mode < 0x2000 && g_nprof < 256; mode++) {
        if (!max7_known_mode(mode, 1) || mode == 0x102f) continue;
        if ((mode & 0x182) == 0x80) continue;           /* lends its terms */
        if (mode & 0x80) continue;                       /* direct or empty */
        if ((mode & ~0x200u) == 0x43c) continue;
        Profile p = {0};
        p.mode = mode;
        p.reg = mode & 0x400 ? 0 : mode & 0x100 ? 2 : 1;
        p.xor1 = (mode & 2) != 0;
        p.inv = (mode & 0x200) && !(mode & 2);
        if (p.xor1 && !(mode & 0x200)) continue;
        static const unsigned row_bit[5] = {1, 2, 4, 8, 0x10};
        for (int r = 0; r < 5; r++)
            if (!(mode & row_bit[r])) p.rows |= 1 << r;
        for (int r = 0; r < 5; r++) p.nrows += (p.rows >> r) & 1;
        if (p.reg) {
            p.ck = mode & 0x20 ? CK_PT : mode & 0x1000 ? CK_G1 : CK_G2;
            p.ce = !(mode & 0x20) && (mode & 8);
            p.ar = mode & 0x40 ? AR_GCLR : mode & 4 ? AR_PT : AR_NONE;
            p.ap = (mode & 0x10) != 0;
        }
        g_prof[g_nprof++] = p;
    }
}

/* ---- the fitting state ---- */

typedef struct {
    int live;
    int reg, inv, xor;
    int ck, ar, ap;         /* CK_*, AR_*, 0/1 */
    XCover ck_pt, ar_pt, ap_pt;
    int oe_sig, oe_neg;     /* the output enable, -1 none */
    int k;                  /* cubes of the sum */
    const Profile *p;
    int donors;
    int pin;                /* the pin it drives, 0 none */
    int lock;               /* the cell of that pin, -1 */
    int cell;               /* its cell, -1 */
    int lab;
    int *in, n_in;          /* the signals it reads through the PIA */
} NI;

typedef struct {
    XNet *net;
    const max7_part_t *part;
    const M7Options *opt;
    M7Fit *fit;
    int n, labs, width;
    NI *ni;
    int cell_node[M7_CELLS];    /* the node of a cell (its sum), -1 */
    int cell_lend[M7_CELLS];    /* the node a cell lends its terms to, -1 */
    int cell_out[M7_CELLS];     /* the node that drives the cell's pin, -1 */
    int jtag_slot[4];
    int *sig_pin;               /* per signal: pin (input pins, readbacks), 0 */
    int *slot_in;               /* per pad slot: the input signal on it, -1 */
    int *lab_cnt;               /* [lab * n_sig + sig]: readers in the LAB */
    int lab_in[M7_CELLS / 16];  /* distinct signals the LAB reads */
    int second;                 /* the second clock: 0 unused, 1 GCLK2, 2 GCLK1 inverted */
    /* routing */
    int *src_line;              /* per LAB line: the signal on it, -1 */
    int oe_sig[M7_OES], oe_neg[M7_OES], n_oe;
    int oe_line[M7_OES];        /* the global enable of OE pair i, -1 */
    int *oe_alt[M7_OES], n_alt[M7_OES]; /* the signals that carry OE pair i: itself and the cells repeating it */
    int oe_via[M7_OES];         /* the one of them that drives its global enable */

    unsigned rnd;
} F;

static void *xalloc(size_t n)
{
    void *p = calloc(n ? n : 1, 1);
    if (!p) {
        fprintf(stderr, "max7fit: out of memory\n");
        exit(2);
    }
    return p;
}

static unsigned rnd(F *f)
{
    f->rnd = f->rnd * 1103515245u + 12345u;
    return (f->rnd >> 16) & 0x7fff;
}

static int msg(F *f, const char *fmt, const char *a, int b)
{
    snprintf(f->fit->message, sizeof(f->fit->message), fmt, a, b);
    return 0;
}

static const char *sig_name(const F *f, int s) { return f->net->sig[s].name; }

static int lab_of(int cell) { return cell / 16; }

/* the pin of a signal read through the PIA (an input pin or the pad of an
 * output pin), 0 for a node output */
static int read_pin(F *f, int s)
{
    const XSig *x = &f->net->sig[s];
    if (x->kind == XS_PAD_IN) return f->sig_pin[s];
    if (x->kind == XS_PAD_READ) return x->node >= 0 ? f->ni[x->node].pin : 0;
    return 0;
}

/* the PIA source of a signal: its pin, -(cell + 1), or 0 if not placed */
static int source(F *f, int s)
{
    const XSig *x = &f->net->sig[s];
    if (x->kind == XS_NODE) {
        int c = x->node >= 0 ? f->ni[x->node].cell : -1;
        return c >= 0 ? -(c + 1) : 0;
    }
    return read_pin(f, s);
}

/* A second source of a node behind an output pin that is always driven
 * the way the cell drives it: the pin, 0 if there is none */
static int pin_source(F *f, int s)
{
    const XSig *x = &f->net->sig[s];
    if (x->kind != XS_NODE || x->node < 0) return 0;
    const NI *ni = &f->ni[x->node];
    const XNode *n = &f->net->node[x->node];
    if (!ni->live || ni->cell < 0 || !ni->pin || !n->pad) return 0;
    if (n->c[XC_OE].kind != XCT_NONE || max7_listed(f->opt->drains, x->name)) return 0;
    return ni->pin;
}

static void add_in(NI *n, int s, int cap)
{
    for (int i = 0; i < n->n_in; i++)
        if (n->in[i] == s) return;
    if (n->n_in < cap) n->in[n->n_in++] = s;
}

static void cover_in(NI *n, const XCover *c, int cap)
{
    for (int i = 0; i < xcover_lits(c); i++) add_in(n, c->lit[i] >> 1, cap);
}

/* ---- 1. settings ---- */

static void literal_cover(XCover *c, int sig, int neg)
{
    int lit = 2 * sig + neg;
    xcover_clear(c);
    xcover_add(c, &lit, 1);
}

/* the signal and polarity of an output enable, 0 if it is not one literal */
static int oe_literal(const XCtl *oe, int *sig, int *neg)
{
    if (oe->kind == XCT_GLOBAL) {
        *sig = oe->sig;
        *neg = oe->inv;
        return 1;
    }
    if (oe->kind == XCT_PT && !oe->inv && oe->pt.n == 1 && oe->pt.start[1] == 1) {
        *sig = oe->pt.lit[0] >> 1;
        *neg = oe->pt.lit[0] & 1;
        return 1;
    }
    return 0;
}

/* the polarities (bit 0 as it is, bit 1 complemented) in which each
 * signal is an output enable */
static char *oe_polarities(const XNet *net)
{
    char *pol = xalloc((size_t)net->n_sig + 1);
    for (int i = 0; i < net->n_node; i++) {
        const XNode *n = &net->node[i];
        int sig, neg;
        if (!n->dead && n->pad && oe_literal(&n->c[XC_OE], &sig, &neg)) pol[sig] |= (char)(1 << neg);
    }
    return pol;
}

int max7_oe_buffer(XNet *net, int sig)
{
    char name[300];
    snprintf(name, sizeof(name), "%s$oe", net->sig[sig].name);
    if (xnet_find_sig(net, name) >= 0) return 0;
    int b = xnet_add_sig(net, name, XS_NODE);
    int node = xnet_add_node(net, b, XN_COMB);
    XNode *n = &net->node[node];
    n->f = xbdd_var(sig);
    n->added = 1;
    xcover_init(&n->sum);
    xcover_init(&n->xor_pt);
    literal_cover(&n->sum, sig, 0);
    return 1;
}

/* A pin reaches one global enable only, and so does a cell on most of
 * them; an enable used in both polarities takes two. A combinational
 * cell that repeats the signal gives the second source. */
void max7_oe_buffers(XNet *net)
{
    int n_sig = net->n_sig;
    char *pol = oe_polarities(net);
    for (int s = 0; s < n_sig; s++)
        if (pol[s] == 3) max7_oe_buffer(net, s);
    free(pol);
}

/* node i is a combinational cell whose output repeats signal sig */
static int repeats(const XNode *n, int sig)
{
    return !n->dead && n->kind == XN_COMB && !n->inv && !n->has_xor && n->sum.n == 1 &&
           n->sum.start[1] == 1 && n->sum.lit[0] == 2 * sig;
}

/* the signals that can drive OE pair v: the signal itself and the cells
 * that repeat it */
static void oe_alternatives(F *f, int v)
{
    XNet *net = f->net;
    int s = f->oe_sig[v];
    f->oe_alt[v] = xalloc((size_t)(net->n_node + 1) * sizeof(int));
    f->oe_alt[v][f->n_alt[v]++] = s;
    for (int i = 0; i < net->n_node; i++)
        if (f->ni[i].live && net->node[i].sig != s && repeats(&net->node[i], s))
            f->oe_alt[v][f->n_alt[v]++] = net->node[i].sig;
}


/* a control as a product term: c->pt, or the literal of a global net */
static int control_pt(F *f, const XNode *n, int k, XCover *out)
{
    const XCtl *c = &n->c[k];
    if (c->kind == XCT_GLOBAL) {
        literal_cover(out, c->sig, c->inv);
        return 1;
    }
    if (c->kind == XCT_PT) {
        if (c->inv) return msg(f, "%s: a control is the complement of a product term", sig_name(f, n->sig), 0);
        xcover_copy(out, &c->pt);
        return 1;
    }
    return 1;
}

static int choose(F *f, int i)
{
    NI *ni = &f->ni[i];
    const Profile *best = NULL;
    int best_d = 0, best_score = 0;
    for (int j = 0; j < g_nprof; j++) {
        const Profile *p = &g_prof[j];
        if (p->reg != ni->reg || p->inv != ni->inv || (ni->xor && !p->xor1)) continue;
        if (ni->reg) {
            if (p->ck != ni->ck) continue;
            if (ni->ar == AR_GCLR ? p->ar != AR_GCLR : ni->ar == AR_PT ? p->ar != AR_PT : p->ar == AR_GCLR)
                continue;
            if (ni->ap && !p->ap) continue;
        }
        int d = ni->k > p->nrows ? (ni->k - p->nrows + 4) / 5 : 0;
        if (d > MAX_DONORS) continue;
        /* fewest lenders, then fewest controls kept idle, then most terms */
        int idle = (p->xor1 && !ni->xor) + (p->ce) + (p->ar && !ni->ar) + (p->ap && !ni->ap);
        int score = d * 1000 + idle * 10 - p->nrows;
        if (!best || score < best_score) {
            best = p;
            best_d = d;
            best_score = score;
        }
    }
    ni->p = best;
    ni->donors = best_d;
    return best != NULL;
}

/* the form of node i as a plain sum (no inversion, no XOR term) */
static int flatten(F *f, int i)
{
    XNode *n = &f->net->node[i];
    XBdd v = xcover_bdd(&n->sum);
    if (n->inv) v = xbdd_not(v);
    if (n->has_xor) v = xbdd_xor(v, xcover_bdd(&n->xor_pt));
    XCover c;
    xcover_init(&c);
    int k = v < 0 ? -1 : xc95_min_cover(v, 5 + 5 * MAX_DONORS, &c);
    if (k < 0) {
        xcover_free(&c);
        return 0;
    }
    xcover_copy(&n->sum, &c);
    xcover_free(&c);
    n->inv = 0;
    n->has_xor = 0;
    xcover_clear(&n->xor_pt);
    f->ni[i].inv = 0;
    f->ni[i].xor = 0;
    f->ni[i].k = n->sum.n;
    return 1;
}

static int settings(F *f, int i)
{
    XNet *net = f->net;
    XNode *n = &net->node[i];
    NI *ni = &f->ni[i];
    const unsigned short *ded = f->part->pads->dedicated;
    ni->reg = n->reg;
    ni->inv = n->inv;
    ni->xor = n->has_xor;
    ni->k = n->sum.n;
    ni->oe_sig = -1;
    if (n->reg && n->init) {
        /* it powers up low all the same; the signal of a register that
         * holds the complement of a node is that node's */
        char name[300];
        size_t len = strlen(sig_name(f, n->sig)), have = strlen(f->fit->init_names);
        snprintf(name, sizeof(name), "%s", sig_name(f, n->sig));
        if (len > 4 && !strcmp(name + len - 4, "$reg")) name[len - 4] = 0;
        f->fit->init_high++;
        snprintf(f->fit->init_names + have, sizeof(f->fit->init_names) - have, "%s%s", have ? " " : "", name);
    }
    if (n->gated) return msg(f, "%s: a buried node with an output enable", sig_name(f, n->sig), 0);
    if (n->c[XC_CE].kind != XCT_NONE)
        return msg(f, "%s: a clock enable that is not folded into the data", sig_name(f, n->sig), 0);
    if (n->reg) {
        const XCtl *c = &n->c[XC_CLK];
        if (c->kind == XCT_NONE) return msg(f, "%s: a register without a clock", sig_name(f, n->sig), 0);
        ni->ck = CK_PT;
        if (c->kind == XCT_GLOBAL) {
            int pin = f->sig_pin[c->sig];
            if (pin == ded[3] && !c->inv) ni->ck = CK_G1;
            else if (pin == ded[3] && (!f->second || f->second == 2)) {
                ni->ck = CK_G2;
                f->second = 2;
            } else if (pin == ded[0] && !c->inv && (!f->second || f->second == 1)) {
                ni->ck = CK_G2;
                f->second = 1;
            }
        }
        if (ni->ck == CK_PT && !control_pt(f, n, XC_CLK, &ni->ck_pt)) return 0;
        c = &n->c[XC_AR];
        ni->ar = c->kind == XCT_NONE ? AR_NONE : AR_PT;
        if (c->kind == XCT_GLOBAL && f->sig_pin[c->sig] == ded[1] && c->inv) ni->ar = AR_GCLR;
        if (ni->ar == AR_PT && !control_pt(f, n, XC_AR, &ni->ar_pt)) return 0;
        ni->ap = n->c[XC_AP].kind != XCT_NONE;
        if (ni->ap && !control_pt(f, n, XC_AP, &ni->ap_pt)) return 0;
    }
    if (n->pad && n->c[XC_OE].kind != XCT_NONE) {
        if (!oe_literal(&n->c[XC_OE], &ni->oe_sig, &ni->oe_neg))
            return msg(f, "%s: an output enable that is not a single signal", sig_name(f, n->sig), 0);
    }
    /* a setting; failing that the clock and clear on product terms, then
     * a plain sum */
    for (int attempt = 0; attempt < 4; attempt++) {
        if (choose(f, i)) return 1;
        if (attempt == 0 && ni->reg && (ni->ck == CK_G1 || ni->ck == CK_G2)) {
            ni->ck = CK_PT;
            if (!control_pt(f, n, XC_CLK, &ni->ck_pt)) return 0;
        } else if (attempt <= 1 && ni->reg && ni->ar == AR_GCLR) {
            ni->ar = AR_PT;
            if (!control_pt(f, n, XC_AR, &ni->ar_pt)) return 0;
        } else if ((ni->inv || ni->xor) && !flatten(f, i)) {
            break;
        }
    }
    if (!ni->p) {
        if (ni->k > 5 + 5 * MAX_DONORS)
            return msg(f, "%s: a sum of %d product terms; at most 20 fit one cell with its lenders",
                       sig_name(f, n->sig), ni->k);
    {
        /* a register with a preset may hold its complement with a reset */
        if (ni->reg && ni->ap && n->c[XC_AR].kind == XCT_NONE) f->fit->unfold = i;
        return msg(f, "%s: no cell setting takes this combination of controls", sig_name(f, n->sig), 0);
    }
    }
    return 1;
}

/* ---- 2. pins ---- */

static int is_jtag_slot(F *f, int slot)
{
    if (!f->opt->jtag) return 0;
    for (int k = 0; k < 4; k++)
        if (f->jtag_slot[k] == slot) return 1;
    return 0;
}

static int pins(F *f)
{
    XNet *net = f->net;
    const max7_part_t *p = f->part;
    for (int s = 0; s < net->n_sig; s++) {
        XSig *x = &net->sig[s];
        if (x->kind != XS_PAD_IN || !x->pin) continue;
        int pin = x->pin;
        if (max7_pin_dedicated(p, pin) >= 0) {
            f->sig_pin[s] = pin;
            continue;
        }
        int cell = max7_pin_cell(p, pin), slot = max7_pad_slot(p, cell);
        if (cell < 0) return msg(f, "%s: pin %d is not an input or I/O pin of the package", x->name, pin);
        if (is_jtag_slot(f, slot))
            return msg(f, "%s: pin %d belongs to the JTAG port (PROPERTY ALTERA { jtag = off; } frees it)",
                       x->name, pin);
        if (f->slot_in[slot] >= 0) return msg(f, "%s: pin %d is taken twice", x->name, pin);
        f->slot_in[slot] = s;
        f->sig_pin[s] = pin;
    }
    for (int i = 0; i < net->n_node; i++) {
        XNode *n = &net->node[i];
        NI *ni = &f->ni[i];
        if (!ni->live || !n->pad) continue;
        int pin = net->sig[n->sig].pin;
        if (!pin) continue;
        int cell = max7_pin_cell(p, pin), slot = max7_pad_slot(p, cell);
        if (cell < 0) return msg(f, "%s: pin %d is not an I/O pin of the package", net->sig[n->sig].name, pin);
        if (is_jtag_slot(f, slot))
            return msg(f, "%s: pin %d belongs to the JTAG port (PROPERTY ALTERA { jtag = off; } frees it)",
                       net->sig[n->sig].name, pin);
        if (f->slot_in[slot] >= 0 || f->cell_out[cell] >= 0)
            return msg(f, "%s: pin %d is taken twice", net->sig[n->sig].name, pin);
        f->cell_out[cell] = i;
        ni->pin = pin;
        ni->lock = cell;
    }
    /* input pins the design leaves open that are global clocks, the
     * global clear or output enables: the dedicated inputs */
    const unsigned short *ded = p->pads->dedicated;
    int *use = xalloc((size_t)net->n_sig * 5 * sizeof(int));
    for (int i = 0; i < net->n_node; i++) {
        const XNode *n = &net->node[i];
        if (!f->ni[i].live) continue;
        const XCtl *c = &n->c[XC_CLK];
        if (n->reg && c->kind == XCT_GLOBAL) use[c->sig * 5 + (c->inv ? 1 : 0)]++;
        c = &n->c[XC_AR];
        if (n->reg && c->kind == XCT_GLOBAL && c->inv) use[c->sig * 5 + 2]++;
        c = &n->c[XC_OE];
        if (n->pad && c->kind == XCT_GLOBAL) use[c->sig * 5 + 3 + (c->inv ? 1 : 0)]++;
    }
    /* GCLK1 (a clock, also inverted as the second clock), GCLRn, OE1,
     * then GCLK2/OE2 for another clock or enable */
    static const int role_pin[4] = {3, 1, 2, 0};
    for (int r = 0; r < 4; r++) {
        int pin = ded[role_pin[r]];
        int taken = 0;
        for (int s = 0; s < net->n_sig; s++) taken |= f->sig_pin[s] == pin;
        if (taken) continue;
        int best = -1, best_n = 0;
        for (int s = 0; s < net->n_sig; s++) {
            if (net->sig[s].kind != XS_PAD_IN || f->sig_pin[s]) continue;
            const int *u = &use[s * 5];
            /* a dedicated enable input reaches one global enable: the
             * enable of one polarity only */
            int oe = u[3] && u[4] ? 0 : u[3] + u[4];
            int n = r == 0 ? u[0] + u[1] : r == 1 ? u[2] : r == 2 ? oe : u[3] + u[4] ? oe : u[0] + u[1];
            if (n > best_n) {
                best = s;
                best_n = n;
            }
        }
        if (best >= 0) f->sig_pin[best] = pin;
    }
    free(use);
    return 1;
}

static int pad_free(F *f, int cell, int self)
{
    int slot = max7_pad_slot(f->part, cell);
    if (slot < 0 || !max7_slot_pin(f->part, slot) || is_jtag_slot(f, slot)) return 0;
    return f->slot_in[slot] < 0 && (f->cell_out[cell] < 0 || f->cell_out[cell] == self);
}

/* input pins the design leaves open: free pads, the last first, then the
 * dedicated inputs */
static int open_inputs(F *f)
{
    XNet *net = f->net;
    const max7_part_t *p = f->part;
    for (int s = 0; s < net->n_sig; s++) {
        XSig *x = &net->sig[s];
        if (x->kind != XS_PAD_IN || f->sig_pin[s]) continue;
        int found = -1;
        for (int c = (int)p->cells - 1; c >= 0 && found < 0; c--)
            if (pad_free(f, c, -2)) found = max7_pad_slot(p, c);
        if (found >= 0) {
            f->slot_in[found] = s;
            f->sig_pin[s] = max7_slot_pin(p, found);
            continue;
        }
        for (int k = 0; k < 4 && !f->sig_pin[s]; k++) {
            int pin = p->pads->dedicated[k], taken = 0;
            for (int t = 0; t < net->n_sig; t++) taken |= f->sig_pin[t] == pin;
            if (!taken) f->sig_pin[s] = pin;
        }
        if (!f->sig_pin[s]) return msg(f, "%s: no free pin is left", x->name, 0);
    }
    return 1;
}

/* ---- 3. LABs ---- */

static int run_free(F *f, int cell, int donors, int self)
{
    if (cell - donors < lab_of(cell) * 16) return 0;
    for (int c = cell - donors; c <= cell; c++) {
        if (c < cell && f->cell_out[c] >= 0) return 0;      /* a lender drives no pin */
        if (c == cell && f->cell_out[c] >= 0 && f->cell_out[c] != self) return 0;
        if (f->cell_node[c] >= 0 && f->cell_node[c] != self) return 0;
        if (f->cell_lend[c] >= 0 && f->cell_lend[c] != self) return 0;
    }
    return 1;
}

static void lab_add(F *f, int lab, int i, int dir)
{
    NI *ni = &f->ni[i];
    int n_sig = f->net->n_sig;
    for (int k = 0; k < ni->n_in; k++) {
        int *c = &f->lab_cnt[lab * n_sig + ni->in[k]];
        if (dir > 0 && (*c)++ == 0) f->lab_in[lab]++;
        if (dir < 0 && --(*c) == 0) f->lab_in[lab]--;
    }
}

/* a node that drives a pin the design leaves open */
static int open_pad(F *f, int i) { return f->net->node[i].pad && f->ni[i].lock < 0; }

static void put_node(F *f, int i, int cell)
{
    NI *ni = &f->ni[i];
    if (open_pad(f, i)) {
        f->cell_out[cell] = i;
        ni->pin = max7_slot_pin(f->part, max7_pad_slot(f->part, cell));
    }
    ni->cell = cell;
    ni->lab = lab_of(cell);
    f->cell_node[cell] = i;
    for (int d = 1; d <= ni->donors; d++) f->cell_lend[cell - d] = i;
    lab_add(f, ni->lab, i, 1);
}

static void take_node(F *f, int i)
{
    NI *ni = &f->ni[i];
    int cell = ni->cell;
    lab_add(f, ni->lab, i, -1);
    if (open_pad(f, i)) {
        f->cell_out[cell] = -1;
        ni->pin = 0;
    }
    f->cell_node[cell] = -1;
    for (int d = 1; d <= ni->donors; d++) f->cell_lend[cell - d] = -1;
    ni->cell = -1;
}

static int new_inputs(F *f, int lab, int i)
{
    NI *ni = &f->ni[i];
    int n = 0;
    for (int k = 0; k < ni->n_in; k++) n += f->lab_cnt[lab * f->net->n_sig + ni->in[k]] == 0;
    return n;
}

/* a cell of the LAB for node i, preferring cells without a pad, then
 * cells whose pad nothing uses; -1 if there is none */
static int free_cell(F *f, int lab, int i)
{
    int best = -1, best_score = 0;
    for (int c = lab * 16; c < lab * 16 + 16; c++) {
        if (!run_free(f, c, f->ni[i].donors, i)) continue;
        if (open_pad(f, i) ? !pad_free(f, c, i) : f->cell_out[c] >= 0) continue;
        int slot = max7_pad_slot(f->part, c);
        int score = slot < 0 ? 0 : f->slot_in[slot] >= 0 ? 1 : 2;
        score = score * 64 + (int)(rnd(f) % 64);
        if (best < 0 || score < best_score) {
            best = c;
            best_score = score;
        }
    }
    return best;
}

static int order_weight(F *f, int i)
{
    return open_pad(f, i) * 10000 + f->ni[i].donors * 100 + f->ni[i].n_in;
}

static int place_labs(F *f)
{
    XNet *net = f->net;
    int *order = xalloc((size_t)net->n_node * sizeof(int)), n = 0;
    /* nodes behind pins first: their cells are given */
    for (int i = 0; i < net->n_node; i++) {
        NI *ni = &f->ni[i];
        if (!ni->live || ni->lock < 0) continue;
        if (!run_free(f, ni->lock, ni->donors, i)) {
            free(order);
            f->fit->split = i;
            return msg(f, "%s: the cells below its pin, which would lend it product terms, are taken",
                       net->sig[net->node[i].sig].name, 0);
        }
        put_node(f, i, ni->lock);
        if (f->lab_in[ni->lab] > M7_LINES) {
            /* the pin of the LAB that reads the most signals gets its sum
             * from a cell elsewhere */
            int widest = -1;
            for (int c = ni->lab * 16; c < ni->lab * 16 + 16; c++) {
                int j = f->cell_node[c];
                if (j >= 0 && f->ni[j].n_in > 1 && (widest < 0 || f->ni[j].n_in > f->ni[widest].n_in))
                    widest = j;
            }
            f->fit->split = widest;
            free(order);
            return msg(f, "%s: its LAB reads more than 36 signals", net->sig[net->node[i].sig].name, 0);
        }
    }
    for (int i = 0; i < net->n_node; i++)
        if (f->ni[i].live && f->ni[i].lock < 0) order[n++] = i;
    for (int a = 1; a < n; a++)
        for (int b = a; b > 0 && order_weight(f, order[b - 1]) < order_weight(f, order[b]); b--) {
            int t = order[b];
            order[b] = order[b - 1];
            order[b - 1] = t;
        }
    for (int k = 0; k < n; k++) {
        int i = order[k], best = -1, best_score = 0, best_cell = -1;
        int over = -1, over_score = 0, over_cell = -1;
        for (int lab = 0; lab < f->labs; lab++) {
            int cell = free_cell(f, lab, i);
            if (cell < 0) continue;
            int add = new_inputs(f, lab, i);
            if (f->lab_in[lab] + add > f->opt->lab_cap) {
                /* failing all, the LAB it overfills least; repair moves
                 * nodes until the signals fit */
                int by = f->lab_in[lab] + add - f->opt->lab_cap;
                if (over < 0 || by < over_score) {
                    over = lab;
                    over_score = by;
                    over_cell = cell;
                }
                continue;
            }
            int used = 0;
            for (int c = lab * 16; c < lab * 16 + 16; c++) used += f->cell_node[c] >= 0 || f->cell_lend[c] >= 0;
            int after = f->lab_in[lab] + add;
            int score = add * 8 + (after > f->opt->lab_cap - 4 ? (after - f->opt->lab_cap + 4) * 16 : 0) + used;
            if (best < 0 || score < best_score) {
                best = lab;
                best_score = score;
                best_cell = cell;
            }
        }
        if (best < 0 && over >= 0) {
            best = over;
            best_cell = over_cell;
        }
        if (best < 0) {
            free(order);
            return msg(f, "%s: no LAB has room for it (cells, or the 36 signals a LAB reads)",
                       net->sig[net->node[i].sig].name, 0);
        }
        put_node(f, i, best_cell);
    }
    free(order);
    return 1;
}

/* ---- 4. routing ---- */

#define M7_NEED (M7_LINES * 4)
typedef struct {
    int n;
    int sig[M7_NEED];
    int src[M7_NEED], alt[M7_NEED];  /* its sources: the cell or pin, the pin of an output */
} Need;

static void lab_need(F *f, int lab, Need *nd)
{
    int n_sig = f->net->n_sig;
    nd->n = 0;
    for (int s = 0; s < n_sig && nd->n < M7_NEED; s++)
        if (f->lab_cnt[lab * n_sig + s] > 0) {
            nd->sig[nd->n] = s;
            nd->src[nd->n] = source(f, s);
            nd->alt[nd->n] = pin_source(f, s);
            nd->n++;
        }
}

static int augment(F *f, const Need *nd, int v, int *line_of, int *at_line, char *seen)
{
    for (int l = 0; l < M7_LINES; l++) {
        int ok = 0;
        for (int j = 0; j < f->width && !ok; j++) {
            int r = max7_route(f->part, l, j);
            ok = (nd->src[v] && r == nd->src[v]) || (nd->alt[v] && r == nd->alt[v]);
        }
        if (!ok || seen[l]) continue;
        seen[l] = 1;
        if (at_line[l] < 0 || augment(f, nd, at_line[l], line_of, at_line, seen)) {
            at_line[l] = v;
            line_of[v] = l;
            return 1;
        }
    }
    return 0;
}

/* the signals of the LAB that find no line; with store, the lines */
static int route_lab(F *f, int lab, int store)
{
    Need nd;
    lab_need(f, lab, &nd);
    int line_of[M7_NEED], at_line[M7_LINES], missing = 0;
    for (int l = 0; l < M7_LINES; l++) at_line[l] = -1;
    for (int v = 0; v < nd.n; v++) {
        char seen[M7_LINES] = {0};
        line_of[v] = -1;
        if (!augment(f, &nd, v, line_of, at_line, seen)) missing++;
    }
    if (store)
        for (int l = 0; l < M7_LINES; l++)
            f->src_line[lab * M7_LINES + l] = at_line[l] >= 0 ? nd.sig[at_line[l]] : -1;
    return missing;
}

/* the position of global enable k that one of the signals of OE pair v
 * reaches (that signal in *via), -1 */
static int oe_position(F *f, int v, int k, int *via)
{
    for (int a = 0; a < f->n_alt[v]; a++) {
        int src = source(f, f->oe_alt[v][a]);
        if (!src) continue;
        for (int j = 0; j < f->width; j++)
            if (max7_enable_route(f->part, (unsigned)k, (unsigned)j) == src) {
                if (via) *via = f->oe_alt[v][a];
                return j;
            }
    }
    return -1;
}

static int oe_augment(F *f, int v, int *at, char *seen)
{
    for (int k = 0; k < M7_OES; k++) {
        if (seen[k] || oe_position(f, v, k, NULL) < 0) continue;
        seen[k] = 1;
        if (at[k] < 0 || oe_augment(f, at[k], at, seen)) {
            at[k] = v;
            f->oe_line[v] = k;
            return 1;
        }
    }
    return 0;
}

static int route_oe(F *f)
{
    int at[M7_OES], missing = 0;
    for (int k = 0; k < M7_OES; k++) at[k] = -1;
    for (int v = 0; v < f->n_oe; v++) {
        char seen[M7_OES] = {0};
        f->oe_line[v] = -1;
        if (!oe_augment(f, v, at, seen)) missing++;
    }
    return missing;
}

static int unrouted(F *f)
{
    int m = route_oe(f) * 4;
    for (int lab = 0; lab < f->labs; lab++) m += route_lab(f, lab, 0);
    return m;
}

/* the message of a fit that cannot be routed: the signals of the first
 * LAB, or the enables, that find no line */
static void unrouted_message(F *f)
{
    char list[160] = "";
    for (int lab = 0; lab < f->labs && !list[0]; lab++) {
        Need nd;
        int line_of[M7_NEED], at_line[M7_LINES];
        lab_need(f, lab, &nd);
        for (int l = 0; l < M7_LINES; l++) at_line[l] = -1;
        for (int v = 0; v < nd.n; v++) {
            char seen[M7_LINES] = {0};
            line_of[v] = -1;
            if (!augment(f, &nd, v, line_of, at_line, seen)) {
                size_t len = strlen(list);
                snprintf(list + len, sizeof(list) - len, "%s%s", len ? ", " : "", sig_name(f, nd.sig[v]));
            }
        }
        if (list[0]) {
            char head[200];
            snprintf(head, sizeof(head), "LAB %c reads %d signals; no PIA line is left for %%s", 'A' + lab, nd.n);
            msg(f, head, list, 0);
        }
    }
    if (list[0]) return;
    route_oe(f);
    for (int v = 0; v < f->n_oe; v++)
        if (f->oe_line[v] < 0) {
            size_t len = strlen(list);
            snprintf(list + len, sizeof(list) - len, "%s%s%s", len ? ", " : "", f->oe_neg[v] ? "!" : "",
                     sig_name(f, f->oe_sig[v]));
        }
    msg(f, "no global output enable is left for %s", list, 0);
}

/* move node i to another free cell of its LAB, or an open input pin to
 * another pad; 1 if something moved (old place in *undo) */
static int movable_node(F *f, int i) { return i >= 0 && f->ni[i].live && f->ni[i].lock < 0; }

static int repair(F *f)
{
    XNet *net = f->net;
    int best = unrouted(f);
    int *open_in = xalloc((size_t)net->n_sig * sizeof(int)), n_open = 0;
    for (int s = 0; s < net->n_sig; s++)
        if (net->sig[s].kind == XS_PAD_IN && !net->sig[s].pin &&
            max7_pin_dedicated(f->part, f->sig_pin[s]) < 0)
            open_in[n_open++] = s;
    int *mov = xalloc((size_t)net->n_node * sizeof(int)), n_mov = 0;
    for (int i = 0; i < net->n_node; i++)
        if (movable_node(f, i)) mov[n_mov++] = i;
    for (int step = 0; step < REPAIR_STEPS && best > 0 && (n_mov || n_open); step++) {
        if (n_mov && (!n_open || rnd(f) % 4)) {
            int i = mov[rnd(f) % (unsigned)n_mov];
            NI *ni = &f->ni[i];
            int old = ni->cell, lab = ni->lab;
            /* another cell of the LAB or of another one, or a swap with a
             * node of the same lenders */
            int c = rnd(f) % 2 ? lab * 16 + (int)(rnd(f) % 16) : (int)(rnd(f) % f->part->cells);
            if (c == old) continue;
            int other = f->cell_node[c];
            if (other >= 0 && (!movable_node(f, other) || f->ni[other].donors != ni->donors)) continue;
            if (other >= 0) take_node(f, other);
            take_node(f, i);
            if (other >= 0 && open_pad(f, i) != open_pad(f, other)) {
                put_node(f, other, c);
                put_node(f, i, old);
                continue;
            }
            if (run_free(f, c, ni->donors, i) && (open_pad(f, i) ? pad_free(f, c, i) : f->cell_out[c] < 0) &&
                (other < 0 || (run_free(f, old, ni->donors, other)))) {
                put_node(f, i, c);
                if (other >= 0) put_node(f, other, old);
                int now = unrouted(f);
                if (now <= best) {
                    best = now;
                    continue;
                }
                take_node(f, i);
                if (other >= 0) take_node(f, other);
            }
            put_node(f, i, old);
            if (other >= 0) put_node(f, other, c);
        } else {
            int s = open_in[rnd(f) % (unsigned)n_open];
            int old_pin = f->sig_pin[s];
            int old_slot = max7_pad_slot(f->part, max7_pin_cell(f->part, old_pin));
            int c = (int)(rnd(f) % f->part->cells), slot = max7_pad_slot(f->part, c);
            if (slot < 0 || !max7_slot_pin(f->part, slot) || is_jtag_slot(f, slot) || f->slot_in[slot] >= 0 ||
                f->cell_out[c] >= 0)
                continue;
            f->slot_in[old_slot] = -1;
            f->slot_in[slot] = s;
            f->sig_pin[s] = max7_slot_pin(f->part, slot);
            int now = unrouted(f);
            if (now <= best) {
                best = now;
                continue;
            }
            f->slot_in[slot] = -1;
            f->slot_in[old_slot] = s;
            f->sig_pin[s] = old_pin;
        }
    }
    free(open_in);
    free(mov);
    return best;
}

/* ---- 5. the configuration ---- */

static int line_of(F *f, int lab, int s)
{
    for (int l = 0; l < M7_LINES; l++)
        if (f->src_line[lab * M7_LINES + l] == s) return l;
    return -1;
}

static int put_cube(F *f, int lab, const XCover *c, int cube, M7Row *row)
{
    memset(row, 0, sizeof(*row));
    row->present = 1;
    for (int k = c->start[cube]; k < c->start[cube + 1]; k++) {
        int s = c->lit[k] >> 1, neg = c->lit[k] & 1;
        int l = line_of(f, lab, s);
        if (l < 0) return msg(f, "%s: a signal without a PIA line", sig_name(f, s), 0);
        unsigned char want = neg ? M7_LIT_FALSE : M7_LIT_TRUE;
        if (row->lit[l] && row->lit[l] != want) {
            row->present = 0;       /* both polarities: the term is false */
            return 1;
        }
        row->lit[l] = want;
    }
    return 1;
}

static int position(F *f, int l, int src)
{
    for (int j = 0; j < f->width; j++)
        if (max7_route(f->part, l, j) == src) return j;
    return -1;
}

int max7_listed(const char *list, const char *name)
{
    size_t n = strlen(name);
    for (const char *p = list; p && *p;) {
        p += strspn(p, " \t,");
        size_t k = strcspn(p, " \t,");
        if (k == n && !strncmp(p, name, n)) return 1;
        p += k;
    }
    return 0;
}

static int configure(F *f, M7Config *cfg)
{
    XNet *net = f->net;
    const max7_part_t *p = f->part;
    max7_cfg_init(cfg, p);
    cfg->jtag = (unsigned char)f->opt->jtag;
    cfg->second_inverted = f->second != 1;
    for (int lab = 0; lab < f->labs; lab++) {
        route_lab(f, lab, 1);
        for (int l = 0; l < M7_LINES; l++) {
            int s = f->src_line[lab * M7_LINES + l];
            int j = s < 0 ? -1 : position(f, l, source(f, s));
            if (s >= 0 && j < 0 && pin_source(f, s)) j = position(f, l, pin_source(f, s));
            cfg->line[lab][l] = j;
        }
    }
    route_oe(f);
    for (int v = 0; v < f->n_oe; v++) {
        int k = f->oe_line[v];
        if (k < 0) return msg(f, "%s: no global output enable can take this signal", sig_name(f, f->oe_sig[v]), 0);
        cfg->oe[k] = oe_position(f, v, k, &f->oe_via[v]);
        cfg->oe_inv[k] = (unsigned char)f->oe_neg[v];
    }
    for (int i = 0; i < net->n_node; i++) {
        NI *ni = &f->ni[i];
        XNode *n = &net->node[i];
        if (!ni->live) continue;
        int lab = ni->lab, cell = ni->cell;
        M7Cell *mc = &cfg->cell[cell];
        mc->mode = ni->p->mode;
        memset(mc->row, 0, sizeof(mc->row));
        /* the sum: the cell's own rows, then the lenders' */
        int cube = 0;
        for (int r = 0; r < 5 && cube < n->sum.n; r++)
            if ((ni->p->rows >> r) & 1)
                if (!put_cube(f, lab, &n->sum, cube++, &mc->row[r])) return 0;
        for (int d = 1; d <= ni->donors; d++) {
            M7Cell *lc = &cfg->cell[cell - d];
            lc->mode = DONOR_MODE;
            memset(lc->row, 0, sizeof(lc->row));
            for (int r = 0; r < 5 && cube < n->sum.n; r++)
                if (!put_cube(f, lab, &n->sum, cube++, &lc->row[r])) return 0;
        }
        if (cube < n->sum.n) return msg(f, "%s: product terms left over", sig_name(f, n->sig), 0);
        if (ni->xor && !put_cube(f, lab, &n->xor_pt, 0, &mc->row[1])) return 0;
        if (ni->reg) {
            if (ni->ck == CK_PT && !put_cube(f, lab, &ni->ck_pt, 0, &mc->row[3])) return 0;
            if (ni->p->ce) {
                memset(&mc->row[3], 0, sizeof(M7Row));
                mc->row[3].present = 1;     /* always enabled */
            }
            if (ni->ar == AR_PT && !put_cube(f, lab, &ni->ar_pt, 0, &mc->row[2])) return 0;
            if (ni->ap && !put_cube(f, lab, &ni->ap_pt, 0, &mc->row[4])) return 0;
        }
        if (ni->pin) {
            int slot = max7_pad_slot(p, cell);
            M7Pad *pad = &cfg->pad[slot];
            pad->oe = M7_PAD_ON;
            pad->slow = (unsigned char)f->opt->slow;
            pad->drain = (unsigned char)max7_listed(f->opt->drains, sig_name(f, n->sig));
            if (ni->oe_sig >= 0)
                for (int v = 0; v < f->n_oe; v++)
                    if (f->oe_sig[v] == ni->oe_sig && f->oe_neg[v] == ni->oe_neg) pad->oe = f->oe_line[v];
        }
    }
    if (f->opt->jtag) {
        for (int k = 0; k < 4; k++) cfg->pad[f->jtag_slot[k]].oe = k == 3 ? M7_PAD_JTAG_OUT : M7_PAD_JTAG_IN;
    }
    return 1;
}

/* ---- the fit ---- */

int max7_fit(XNet *net, const XMapStats *st, const max7_part_t *part, const M7Options *opt,
             M7Config *cfg, M7Fit *fit)
{
    (void)st;
    profiles();
    memset(fit, 0, sizeof(*fit));
    fit->split = fit->oe_buffer = fit->unfold = -1;
    if (part->order[7] != 'S') {
        snprintf(fit->message, sizeof(fit->message), "%s: only the S family can be fitted", part->order);
        return -1;
    }
    F f;
    memset(&f, 0, sizeof(f));
    f.net = net;
    f.part = part;
    f.opt = opt;
    f.fit = fit;
    f.labs = (int)part->cells / 16;
    f.width = (int)max7_route_width(part);
    f.rnd = 0x5eed1234u + (unsigned)opt->seed * 7919u;
    f.ni = xalloc((size_t)(net->n_node ? net->n_node : 1) * sizeof(NI));
    f.sig_pin = xalloc((size_t)net->n_sig * sizeof(int) + sizeof(int));
    f.slot_in = xalloc(M7_PADS * sizeof(int));
    f.lab_cnt = xalloc((size_t)f.labs * (size_t)net->n_sig * sizeof(int) + sizeof(int));
    f.src_line = xalloc((size_t)f.labs * M7_LINES * sizeof(int));
    for (int s = 0; s < M7_PADS; s++) f.slot_in[s] = -1;
    for (int c = 0; c < M7_CELLS; c++) f.cell_node[c] = f.cell_lend[c] = f.cell_out[c] = -1;
    max7_jtag_slots(part, f.jtag_slot);
    int result = 0;
    /* the pad a pin reads back belongs to the node of the pin */
    for (int s = 0; s < net->n_sig; s++) {
        XSig *x = &net->sig[s];
        size_t len = strlen(x->name);
        if (x->kind != XS_PAD_READ || x->node >= 0 || len < 5) continue;
        char base[256];
        snprintf(base, sizeof(base), "%.*s", (int)(len - 4), x->name);
        int t = xnet_find_sig(net, base);
        if (t >= 0 && net->sig[t].kind == XS_NODE) x->node = net->sig[t].node;
    }
    for (int i = 0; i < net->n_node; i++) {
        NI *ni = &f.ni[i];
        ni->live = !net->node[i].dead;
        ni->cell = ni->lock = -1;
        ni->oe_sig = -1;
        xcover_init(&ni->ck_pt);
        xcover_init(&ni->ar_pt);
        xcover_init(&ni->ap_pt);
    }
    if (!pins(&f)) goto done;
    for (int i = 0; i < net->n_node; i++)
        if (f.ni[i].live && !settings(&f, i)) goto done;
    /* the inputs of every node, and the output enables */
    for (int i = 0; i < net->n_node; i++) {
        NI *ni = &f.ni[i];
        XNode *n = &net->node[i];
        if (!ni->live) continue;
        int cap = 64 + xcover_lits(&n->sum) + xcover_lits(&n->xor_pt) + xcover_lits(&ni->ck_pt) +
                  xcover_lits(&ni->ar_pt) + xcover_lits(&ni->ap_pt);
        ni->in = xalloc((size_t)cap * sizeof(int));
        cover_in(ni, &n->sum, cap);
        if (ni->xor) cover_in(ni, &n->xor_pt, cap);
        if (ni->ck == CK_PT) cover_in(ni, &ni->ck_pt, cap);
        if (ni->ar == AR_PT) cover_in(ni, &ni->ar_pt, cap);
        if (ni->ap) cover_in(ni, &ni->ap_pt, cap);
        if (ni->n_in > M7_LINES) {
            msg(&f, "%s: reads more than the 36 signals of a LAB", net->sig[n->sig].name, 0);
            goto done;
        }
        if (ni->oe_sig >= 0) {
            int v;
            for (v = 0; v < f.n_oe && !(f.oe_sig[v] == ni->oe_sig && f.oe_neg[v] == ni->oe_neg); v++) {}
            if (v == f.n_oe) {
                if (f.n_oe == M7_OES) {
                    msg(&f, "%s: more than six different output enables", net->sig[n->sig].name, 0);
                    goto done;
                }
                f.oe_sig[f.n_oe] = ni->oe_sig;
                f.oe_neg[f.n_oe++] = ni->oe_neg;
            }
        }
    }
    for (int v = 0; v < f.n_oe; v++) oe_alternatives(&f, v);
    if (!place_labs(&f) || !open_inputs(&f)) goto done;
    if (repair(&f) > 0) {
        /* an enable whose pin reaches no free global enable may come
         * from a cell that repeats it */
        if (route_oe(&f))
            for (int v = 0; v < f.n_oe && fit->oe_buffer < 0; v++) {
                int s = f.oe_sig[v];
                if (f.oe_line[v] < 0 && net->sig[s].kind == XS_PAD_IN) {
                    char name[300];
                    snprintf(name, sizeof(name), "%s$oe", net->sig[s].name);
                    if (xnet_find_sig(net, name) < 0) fit->oe_buffer = s;
                }
            }
        unrouted_message(&f);
        goto done;
    }
    if (!configure(&f, cfg)) goto done;
    result = 1;
done:
    if (result || 1) {
        fit->node_cell = xalloc((size_t)(net->n_node + 1) * sizeof(int));
        fit->node_donors = xalloc((size_t)(net->n_node + 1) * sizeof(int));
        fit->node_mode = xalloc((size_t)(net->n_node + 1) * sizeof(int));
        fit->sig_pin = xalloc((size_t)(net->n_sig + 1) * sizeof(int));
        fit->cell_of_node_count = net->n_node;
        for (int i = 0; i < net->n_node; i++) {
            fit->node_cell[i] = f.ni[i].live ? f.ni[i].cell : -1;
            fit->node_donors[i] = f.ni[i].donors;
            fit->node_mode[i] = f.ni[i].p ? (int)f.ni[i].p->mode : 0;
            if (f.ni[i].live && f.ni[i].cell >= 0) {
                fit->cells += 1 + f.ni[i].donors;
                fit->donors += f.ni[i].donors;
                fit->pterms += net->node[i].sum.n + f.ni[i].xor + (f.ni[i].ck == CK_PT) +
                               (f.ni[i].ar == AR_PT) + f.ni[i].ap;
            }
        }
        for (int s = 0; s < net->n_sig; s++) {
            fit->sig_pin[s] = f.sig_pin[s];
            if (net->sig[s].kind != XS_PAD_IN && net->sig[s].node >= 0) fit->sig_pin[s] = f.ni[net->sig[s].node].pin;
        }
        fit->labs = f.labs;
        for (int lab = 0; lab < f.labs; lab++) fit->inputs[lab] = f.lab_in[lab];
        fit->oe_used = f.n_oe;
        fit->gclk2 = f.second;
        for (int i = 0; i < net->n_node; i++) {
            fit->gclk1 |= f.ni[i].live && f.ni[i].reg && f.ni[i].ck == CK_G1;
            fit->gclr |= f.ni[i].live && f.ni[i].reg && f.ni[i].ar == AR_GCLR;
        }
    }
    for (int i = 0; i < net->n_node; i++) {
        free(f.ni[i].in);
        xcover_free(&f.ni[i].ck_pt);
        xcover_free(&f.ni[i].ar_pt);
        xcover_free(&f.ni[i].ap_pt);
    }
    free(f.ni);
    free(f.sig_pin);
    free(f.slot_in);
    free(f.lab_cnt);
    free(f.src_line);
    for (int v = 0; v < f.n_oe; v++) free(f.oe_alt[v]);
    return result;
}

int max7_split(XNet *net, int i)
{
    if (i < 0 || i >= net->n_node || net->node[i].dead) return 0;
    char name[300];
    snprintf(name, sizeof(name), "%s$sum", net->sig[net->node[i].sig].name);
    if (xnet_find_sig(net, name) >= 0) return 0;
    int s = xnet_add_sig(net, name, XS_NODE);
    int k = xnet_add_node(net, s, XN_COMB);
    XNode *n = &net->node[i], *m = &net->node[k];
    xcover_init(&m->sum);
    xcover_init(&m->xor_pt);
    xcover_copy(&m->sum, &n->sum);
    m->inv = n->inv;
    m->has_xor = n->has_xor;
    if (n->has_xor) xcover_copy(&m->xor_pt, &n->xor_pt);
    XBdd v = xcover_bdd(&m->sum);
    if (m->inv) v = xbdd_not(v);
    if (m->has_xor) v = xbdd_xor(v, xcover_bdd(&m->xor_pt));
    m->f = v;
    m->added = 1;
    m->keep = 1;
    literal_cover(&n->sum, s, 0);
    n->inv = 0;
    n->has_xor = 0;
    xcover_clear(&n->xor_pt);
    return 1;
}

int max7_unfold(XNet *net, int i)
{
    if (i < 0 || i >= net->n_node || net->node[i].dead || !net->node[i].reg) return 0;
    if (net->node[i].c[XC_AP].kind == XCT_NONE || net->node[i].c[XC_AR].kind != XCT_NONE) return 0;
    char name[300];
    snprintf(name, sizeof(name), "%s$reg", net->sig[net->node[i].sig].name);
    if (xnet_find_sig(net, name) >= 0) return 0;
    int s = xnet_add_sig(net, name, XS_NODE);
    int k = xnet_add_node(net, s, net->node[i].kind);
    XNode *n = &net->node[i], *m = &net->node[k];
    /* the complement of a D register takes the complement of its data; a
     * T register toggles both alike */
    m->reg = n->reg;
    m->sum = n->sum;
    m->inv = n->reg == 1 ? !n->inv : n->inv;
    m->has_xor = n->has_xor;
    m->xor_pt = n->xor_pt;
    m->f = n->reg == 1 ? xbdd_not(n->f) : n->f;
    m->init = !n->init;
    m->added = 1;
    m->keep = 1;
    for (int c = 0; c < XC_COUNT; c++) {
        int from = c == XC_AR ? XC_AP : c == XC_AP ? XC_AR : c;
        if (c == XC_OE) continue;
        m->c[c] = n->c[from];
        m->ctl[c] = n->ctl[from];
    }
    m->c[XC_OE].kind = XCT_NONE;
    xcover_init(&m->c[XC_OE].pt);
    m->ctl[XC_OE] = XBDD_NONE;
    for (int c = 0; c < XC_COUNT; c++) {
        if (c == XC_OE) continue;
        n->c[c].kind = XCT_NONE;
        xcover_init(&n->c[c].pt);
        n->ctl[c] = XBDD_NONE;
    }
    n->kind = XN_COMB;
    n->reg = 0;
    n->init = 0;
    xcover_init(&n->sum);
    xcover_init(&n->xor_pt);
    literal_cover(&n->sum, s, 0);
    n->inv = 1;
    n->has_xor = 0;
    n->f = xbdd_not(xbdd_var(s));
    return 1;
}

void max7_fit_free(M7Fit *fit)
{
    free(fit->node_cell);
    free(fit->node_donors);
    free(fit->node_mode);
    free(fit->sig_pin);
    memset(fit, 0, sizeof(*fit));
}

/* ---- the check ---- */

typedef struct {
    const sim_equations_t *e;
    const XNet *net;
    int *var;               /* per decoded signal: the netlist signal, -1 */
} Check;

static XBdd sum_bdd(const Check *k, const sim_eq_sum_t *s, int *bad)
{
    XBdd v = XBDD_FALSE;
    for (unsigned t = 0; t < s->nterms; t++) {
        XBdd p = XBDD_TRUE;
        for (unsigned l = 0; l < s->terms[t].nliterals; l++) {
            const sim_eq_literal_t *lit = &s->terms[t].literals[l];
            int x = k->var[lit->signal];
            if (x < 0) {
                *bad = 1;
                return XBDD_FALSE;
            }
            p = xbdd_and(p, xbdd_lit(x, lit->negated));
        }
        v = xbdd_or(v, p);
    }
    return v;
}

static XBdd eq_bdd(const Check *k, const sim_eq_equation_t *q, int *bad)
{
    XBdd v = sum_bdd(k, &q->group[0], bad);
    if (q->ngroups == 2) v = xbdd_xor(v, sum_bdd(k, &q->group[1], bad));
    return q->negated ? xbdd_not(v) : v;
}

static const sim_eq_equation_t *find_eq(const sim_equations_t *e, unsigned s, const char *ext)
{
    for (unsigned i = 0; i < e->nequations; i++)
        if (e->equations[i].signal == s && !strcmp(e->equations[i].ext, ext)) return &e->equations[i];
    return NULL;
}

static int find_sig(const sim_equations_t *e, const char *name, const char *ext)
{
    for (unsigned i = 0; i < e->nsignals; i++)
        if (!strcmp(e->signals[i].name, name) && !strcmp(e->signals[i].ext, ext)) return (int)i;
    return -1;
}

static XBdd ctl_bdd(const XCtl *c)
{
    if (c->kind == XCT_GLOBAL) return xbdd_lit(c->sig, c->inv);
    if (c->kind == XCT_PT) {
        XBdd v = xcover_bdd(&c->pt);
        return c->inv ? xbdd_not(v) : v;
    }
    return XBDD_NONE;
}

/* v with the cells the reader leaves out replaced by what they repeat */
static XBdd inline_cells(const XNet *net, const XBdd *inl, XBdd v)
{
    for (int round = 0; round < 4; round++)
        for (int n = 0; n < net->n_node; n++)
            if (inl[n] != XBDD_NONE) v = xbdd_compose(v, net->node[n].sig, inl[n]);
    return v;
}

int max7_fit_check(const char *path, const XNet *net, const M7Fit *fit, const max7_part_t *part,
                   char *err, size_t size)
{
    sim_equations_t e;
    char error[300];
    if (!sim_jed_equations(path, NULL, part->name, 0, &e, error, sizeof(error))) {
        snprintf(err, size, "the written POF does not read back: %s", error);
        return 0;
    }
    Check k = {&e, net, xalloc((e.nsignals + 1) * sizeof(int))};
    int ok = 1;
    /* the decoded signals as netlist signals */
    for (unsigned i = 0; i < e.nsignals; i++) {
        const sim_eq_signal_t *s = &e.signals[i];
        k.var[i] = -1;
        unsigned num;
        if (s->name[0] == 'P' && sscanf(s->name + 1, "%u", &num) == 1) {
            for (int x = 0; x < net->n_sig; x++) {
                int kind = net->sig[x].kind;
                if (fit->sig_pin[x] != (int)num) continue;
                if (!strcmp(s->ext, "io") ? kind == XS_PAD_READ : kind == XS_PAD_IN) k.var[i] = x;
            }
            /* the pin of an output that is always driven reads as its node */
            for (int x = 0; x < net->n_sig && k.var[i] < 0 && !strcmp(s->ext, "io"); x++)
                if (fit->sig_pin[x] == (int)num && net->sig[x].kind == XS_NODE) k.var[i] = x;
        } else if (!strncmp(s->name, "LC", 2) && sscanf(s->name + 2, "%u", &num) == 1) {
            for (int n = 0; n < net->n_node; n++)
                if (fit->node_cell[n] == (int)num - 1) {
                    const XNode *nd = &net->node[n];
                    size_t len = strlen(net->sig[nd->sig].name);
                    /* a cell repeating a signal for an enable reads as the signal */
                    int buf = nd->added && len > 3 && !strcmp(net->sig[nd->sig].name + len - 3, "$oe");
                    k.var[i] = buf ? nd->sum.lit[0] >> 1 : nd->sig;
                }
        }
    }
    /* The reader leaves out a combinational cell that only repeats a
     * signal or a constant and reads that where the cell is used. */
    XBdd *inl = xalloc((size_t)(net->n_node + 1) * sizeof(XBdd));
    for (int n = 0; n < net->n_node; n++) {
        const XNode *nd = &net->node[n];
        int cell = fit->node_cell[n];
        inl[n] = XBDD_NONE;
        if (cell < 0 || nd->reg) continue;
        char name[16];
        snprintf(name, sizeof(name), "LC%d", cell + 1);
        int s = find_sig(&e, name, "");
        if (s >= 0 && find_eq(&e, (unsigned)s, "")) continue;
        XBdd v = xcover_bdd(&nd->sum);
        if (nd->inv) v = xbdd_not(v);
        if (nd->has_xor) v = xbdd_xor(v, xcover_bdd(&nd->xor_pt));
        inl[n] = v;
    }
    for (int n = 0; n < net->n_node && ok; n++) {
        const XNode *nd = &net->node[n];
        int cell = fit->node_cell[n];
        if (cell < 0 || inl[n] != XBDD_NONE) continue;
        char name[16];
        snprintf(name, sizeof(name), "LC%d", cell + 1);
        int s = find_sig(&e, name, "");
        const char *ext = nd->reg == 0 ? "" : nd->reg == 2 ? "t" : "d";
        const sim_eq_equation_t *q = s >= 0 ? find_eq(&e, (unsigned)s, ext) : NULL;
        int bad = 0;
        XBdd want = xcover_bdd(&nd->sum);
        if (nd->inv) want = xbdd_not(want);
        if (nd->has_xor) want = xbdd_xor(want, xcover_bdd(&nd->xor_pt));
        want = inline_cells(net, inl, want);
        XBdd got = q ? eq_bdd(&k, q, &bad) : XBDD_FALSE;
        if ((!q && want != XBDD_FALSE) || bad || got != want) {
            snprintf(err, size, "%s (cell %d) reads back as different logic", net->sig[nd->sig].name, cell + 1);
            ok = 0;
            break;
        }
        if (nd->reg) {
            static const char *const exts[] = {"ck", "ar", "ap"};
            static const int ctls[] = {XC_CLK, XC_AR, XC_AP};
            for (int c = 0; c < 3 && ok; c++) {
                const sim_eq_equation_t *cq = find_eq(&e, (unsigned)s, exts[c]);
                XBdd w = ctl_bdd(&nd->c[ctls[c]]);
                w = w == XBDD_NONE ? XBDD_FALSE : inline_cells(net, inl, w);
                XBdd g = cq ? eq_bdd(&k, cq, &bad) : XBDD_FALSE;
                if (bad || g != w) {
                    snprintf(err, size, "%s (cell %d): its %s reads back as different logic",
                             net->sig[nd->sig].name, cell + 1, exts[c]);
                    ok = 0;
                }
            }
            const sim_eq_equation_t *ce = find_eq(&e, (unsigned)s, "ce");
            if (ok && ce && eq_bdd(&k, ce, &bad) != XBDD_TRUE) {
                snprintf(err, size, "%s (cell %d) reads back with a clock enable", net->sig[nd->sig].name,
                         cell + 1);
                ok = 0;
            }
        }
    }
    for (int n = 0; n < net->n_node && ok; n++) {
        const XNode *nd = &net->node[n];
        int bad = 0;
        char name[16];
        if (fit->node_cell[n] >= 0 && nd->pad) {
            int pin = fit->sig_pin[nd->sig];
            snprintf(name, sizeof(name), "P%d", pin);
            int ps = find_sig(&e, name, "");
            const sim_eq_equation_t *pq = ps >= 0 ? find_eq(&e, (unsigned)ps, "") : NULL;
            const sim_eq_equation_t *oq = ps >= 0 ? find_eq(&e, (unsigned)ps, "oe") : NULL;
            XBdd w = ctl_bdd(&nd->c[XC_OE]);
            w = w == XBDD_NONE ? XBDD_TRUE : inline_cells(net, inl, w);
            XBdd g = oq ? eq_bdd(&k, oq, &bad) : XBDD_TRUE;
            XBdd v = inline_cells(net, inl, xbdd_var(nd->sig));
            if (!pq || eq_bdd(&k, pq, &bad) != v || bad || g != w) {
                snprintf(err, size, "pin %d (%s) reads back as different logic", pin, net->sig[nd->sig].name);
                ok = 0;
            }
        }
    }
    free(k.var);
    free(inl);
    sim_equations_free(&e);
    return ok;
}

/* ---- the report ---- */

void max7_fit_report(FILE *fp, const XNet *net, const M7Fit *fit, const M7Config *cfg,
                     const char *design)
{
    const max7_part_t *p = cfg->part;
    int regs = 0;
    for (int i = 0; i < net->n_node; i++) regs += fit->node_cell[i] >= 0 && net->node[i].reg;
    fprintf(fp, "max7fit fit report for %s\n\n", design);
    fprintf(fp, "Device: %s (%s), JTAG port %s\n\n", cfg->device, p->name, cfg->jtag ? "on" : "off");
    fprintf(fp, "Logic: %d macrocells, %d registers, %d product terms\n", fit->cells, regs, fit->pterms);
    fprintf(fp, "Logic cells          %d/%u (%d lending their product terms)\n", fit->cells, p->cells,
            fit->donors);
    fprintf(fp, "Global clocks        GCLK1 %s, second clock %s\n", fit->gclk1 ? "used" : "unused",
            fit->gclk2 == 1 ? "GCLK2" : fit->gclk2 == 2 ? "GCLK1 inverted" : "unused");
    fprintf(fp, "Global clear         %s\n", fit->gclr ? "used" : "unused");
    fprintf(fp, "Global enables       %d/6\n", fit->oe_used);
    if (fit->init_high) fprintf(fp, "Power-up at 1, not 0 %s\n", fit->init_names);
    fprintf(fp, "\n");
    fprintf(fp, "LAB  cells  PIA inputs\n");
    for (int lab = 0; lab < fit->labs; lab++) {
        int used = 0;
        for (int c = lab * 16; c < lab * 16 + 16; c++) used += cfg->cell[c].mode != M7_IDLE;
        fprintf(fp, "%c    %5d  %d/36\n", 'A' + lab, used, fit->inputs[lab]);
    }
    fprintf(fp, "\nSignal                           Pin  Cell   Setting\n");
    for (int i = 0; i < net->n_node; i++) {
        if (fit->node_cell[i] < 0) continue;
        const XNode *n = &net->node[i];
        char pin[16] = "-";
        if (n->pad) snprintf(pin, sizeof(pin), "%d", fit->sig_pin[n->sig]);
        fprintf(fp, "%-32s %4s  LC%-4d %04x", net->sig[n->sig].name, pin, fit->node_cell[i] + 1,
                (unsigned)fit->node_mode[i]);
        if (fit->node_donors[i])
            fprintf(fp, ", terms of LC%d..LC%d", fit->node_cell[i] + 1 - fit->node_donors[i], fit->node_cell[i]);
        fprintf(fp, "\n");
    }
    for (int s = 0; s < net->n_sig; s++)
        if (net->sig[s].kind == XS_PAD_IN)
            fprintf(fp, "%-32s %4d  input\n", net->sig[s].name, fit->sig_pin[s]);
}
