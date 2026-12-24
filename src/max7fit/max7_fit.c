/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * max7_fit.c - fit a mapped netlist into a MAX 7000S, AE or B device.
 *
 * 1. Every live node gets its cell setting: the D or T register or
 *    combinational cell, the clock (the first global clock GCLK1, the
 *    second one, which is GCLK2 or GCLK1 inverted for the whole device,
 *    or a product term), the clear (the global clear GCLRn or a product
 *    term), the preset (a product term), the XOR term and the inversion.
 *    Only the settings the MAX 7000 reader of jedsim decodes for the
 *    family are used (on AE and B fewer than on S), and on AE and B a
 *    register that starts at 1 powers up high. A
 *    setting gives the sum some of the five product terms of the cell
 *    (the others carry controls: a clock enable takes the term of a
 *    product-term clock, so it needs a global clock); a sum with more
 *    terms takes all five terms of up to three cells below it in the
 *    same LAB (parallel expanders), which then do nothing else. A global
 *    control whose pin is not that of the global net becomes a product
 *    term; a clock enable that no setting takes is folded into the data;
 *    a form that no setting takes is turned into a plain sum.
 *    Shared expanders: a buried combinational node of one product term,
 *    or its complement, gets no cell of its own. Each LAB that reads its
 *    complement holds the term in row 0 of one of its cells (a cell whose
 *    setting leaves row 0 to it, a lender with a term to spare, or a
 *    free cell, which then holds nothing else); a term that reads the
 *    node itself takes its literals. The term of an expander may read
 *    other expanders, which its LAB then holds too. The term adds the expander's delay
 *    to the logic that reads it. Where the signals of the term overfill
 *    a LAB, or a LAB has no row 0 left for an expander that reads
 *    others, the caller makes the node a cell again (fit->no_exp).
 * 2. Pins. An output pin takes the cell behind it; an input pin takes its
 *    pad, or is a dedicated input. Pins the design leaves open take free
 *    pads.
 * 3. LABs. The LABs whose pins read the most signals (from 28) first
 *    take the nodes that add the fewest. Then the nodes go to the LAB
 *    that gains the fewest PIA inputs and has a free run of cells for the
 *    node and its lenders and cells for its shared expanders, the largest
 *    first; a LAB reads at most 36 signals. Failing that, a node goes
 *    where it overfills a LAB least, and step 4 moves nodes out again.
 * 4. Cells and routing. Every PIA line of a LAB selects one of a few
 *    sources (pins and cell outputs), the global output enables likewise.
 *    The signals of each LAB are matched to its lines and the output
 *    enables to the global enables; an enable can also come from a cell
 *    that repeats its signal. On the EPM7128S each line pairs with a line
 *    of the LAB across the die and either line can carry the other's
 *    selection, so the two LABs are matched together. Where that falls
 *    short, buried nodes move to other cells and LABs and open pins to
 *    other pads: a random search that now and then takes a worse
 *    placement (annealing), in more rounds while it gets closer. Where
 *    that falls short too, the search starts again from the first
 *    placement, after three steps. Nodes leave a LAB that reads more
 *    than 36 signals, and the source of an enable that no global enable
 *    reaches goes to a cell one reaches. Which cell of its LAB a node
 *    takes decides the lines its signal can use, so the nodes move within
 *    their LABs, and open pins to other pads: the best single move while
 *    one gives more signals a line, then the search with moves within the
 *    LABs only. The search with all moves follows where signals are
 *    still without a line, and the better of the two placements stays.
 *    The caller can help a fit that fails: a node behind a pin may get
 *    its sum, or the terms its cell cannot hold, from another cell
 *    (max7_split), an enable from a cell that repeats it
 *    (max7_oe_buffer), and a register with a preset no setting takes may
 *    hold its complement with a clear (max7_unfold).
 * 5. The configuration: settings, terms (each literal on the line that
 *    carries its signal), lines, enables and pads.
 *
 * max7_fit_check reads the written POF back with the MAX 7000 reader and
 * compares every cell and pin with the netlist.
 *
 * Everything depends only on the netlist and the seed.
 */
#include "max7_fit.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "bits.h"
#include "max7000.h"
#include "max7_timing.h"
#include "sim_equations.h"
#include "xc95_min.h"

enum { CK_NONE, CK_G1, CK_G2, CK_PT };
enum { AR_NONE, AR_GCLR, AR_PT };
enum { MAX_DONORS = 3, EXP_MODE = 0x102f, REPAIR_STEPS = 30000, REPAIR_ROUNDS = 10, FILL_FROM = 28, REPAIR_CLOSE = 3,
       PAIR_DEPTH = 6, PAIR_BUDGET = 20000, PAIR_BUDGET_REPAIR = 1000,
       SRC_PINS = 512 };

/* ---- cell settings ---- */

typedef struct {
    unsigned mode;
    int reg;                /* 0 combinational, 1 D, 2 T */
    int rows;               /* bit r: row r is part of the sum */
    int nrows;
    int xor1;               /* row 1 is the XOR input */
    int inv;                /* the cell inverts its sum (the register: its data) */
    int ck, ce, ar, ap;     /* row 3: clock or clock enable; row 2 clear; row 4 preset */
    int late;               /* a setting fits of all three families have shown
                             * (max7_attested_mode) that max7fit was not first
                             * checked with: only with M7Options.late */
} Profile;

static Profile g_prof[256];
static int g_nprof, g_family;

/* The cell settings the reader decodes for the family ('S', 'A' for AE
 * or 'B') of a part. */
static void profiles(const max7_part_t *part)
{
    int family = part->order[7];
    if (g_nprof && g_family == family) return;
    g_nprof = 0;
    g_family = family;
    for (unsigned mode = 0; mode < 0x2000 && g_nprof < 256; mode++) {
        int late = !max7_known_mode(mode, family);
        if ((late && !max7_attested_mode(mode)) || mode == 0x102f) continue;
        if ((mode & 0x182) == 0x80) continue;           /* lends its terms */
        if (mode & 0x80) continue;                       /* direct or empty */
        if ((mode & ~0x200u) == 0x43c) continue;
        Profile p = {0};
        p.mode = mode;
        p.late = late;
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

/* The setting of a cell that lends its terms (all five, or rows 1-4
 * when row 0 holds a shared expander) to the cell above: the first one
 * of MAX+PLUS II's fits of the family (0x10a0 on S, 0x16a0 on AE and
 * B, which differ only in bits a lending cell does not use); 0 for
 * none. */
static unsigned donor_mode(const max7_part_t *part, int host)
{
    static const unsigned modes[] = {0x10a0, 0x16a0};
    for (size_t i = 0; i < sizeof(modes) / sizeof(*modes); i++)
        if (max7_known_mode(modes[i] | (unsigned)host, part->order[7])) return modes[i] | (unsigned)host;
    return 0;
}

/* the dedicated input (0..3) that control f, a pin or its complement
 * (*neg), may come from: its pin's, or any for a pin yet free; -1 for
 * none, -2 for any */
static int ctl_input(const max7_part_t *part, const XNet *net, XBdd f, int *neg)
{
    int v = f >= 2 ? xbdd_top(f) : -1;
    if (v < 0 || net->sig[v].kind != XS_PAD_IN) return -1;
    XBdd lo = xbdd_low(f), hi = xbdd_high(f);
    if (!((lo == XBDD_FALSE && hi == XBDD_TRUE) || (lo == XBDD_TRUE && hi == XBDD_FALSE))) return -1;
    *neg = lo == XBDD_TRUE;
    if (!net->sig[v].pin) return -2;
    return max7_pin_dedicated(part, net->sig[v].pin);
}

int max7_cell_rows(const void *part, const XNet *net, const XNode *n, int reg, int inv, int xor_term)
{
    profiles(part);
    int g1 = 0, g2 = 0, ar = AR_NONE, ap = 0, ce = 0, best = 0;
    if (reg) {
        XBdd r = n->ctl[XC_AR], p = n->ctl[XC_AP], e = n->ctl[XC_CE];
        int neg, d = ctl_input(part, net, n->ctl[XC_CLK], &neg);
        /* GCLK1, also inverted as the second clock; GCLK2 */
        g1 = (d == M7_GCLK1 || d == -2) && !neg;
        g2 = d == -2 || (d == M7_GCLK1 && neg) || (d == M7_OE2_GCLK2 && !neg);
        d = r == XBDD_NONE || r == XBDD_FALSE ? -3 : ctl_input(part, net, r, &neg);
        ar = d == -3 ? AR_NONE : (d == M7_GCLRN || d == -2) && neg ? AR_GCLR : AR_PT;
        ap = p != XBDD_NONE && p != XBDD_FALSE;
        ce = (g1 || g2) && e != XBDD_NONE && e != XBDD_TRUE;
    }
    for (int j = 0; j < g_nprof; j++) {
        const Profile *p = &g_prof[j];
        if (p->late || p->reg != reg || p->inv != inv || (xor_term && !p->xor1)) continue;
        if (reg) {
            /* a clear on the global net may take a term instead */
            if (p->ck == CK_G1 ? !g1 : p->ck == CK_G2 ? !g2 : g1 || g2) continue;
            if (ce && !p->ce) continue;
            if (ar == AR_PT ? p->ar != AR_PT : ar == AR_GCLR ? p->ar == AR_NONE : p->ar == AR_GCLR) continue;
            if (ap && !p->ap) continue;
        }
        if (p->nrows > best) best = p->nrows;
    }
    return best;
}

/* ---- the fitting state ---- */

typedef struct {
    int live;
    int reg, inv, xor;
    int ck, ar, ap;         /* CK_*, AR_*, 0/1 */
    XCover ck_pt, ar_pt, ap_pt, ce_pt;
    int ce;                 /* a clock enable on its product term (row 3) */
    int oe_sig, oe_neg;     /* the output enable, -1 none */
    int k;                  /* cubes of the sum */
    const Profile *p;
    int donors;
    int pin;                /* the pin it drives, 0 none */
    int lock;               /* the cell of that pin, -1 */
    int cell;               /* its cell, -1 */
    int lab;
    int *in, n_in;          /* the signals it reads through the PIA */
    int *xin, n_xin;        /* the shared expanders its terms read */
    const Profile *ph;      /* a setting that leaves row 0 to a shared expander, NULL */
    /* a shared expander: a buried combinational node of one product term,
     * or its complement, with no cell of its own. Every LAB that reads
     * its complement holds the term in row 0 of a cell (the expander,
     * the complement of the term); terms that read the node as the term
     * itself take its literals. */
    int exp;
    int exp_pos;            /* the node is the term (1) or its complement (0) */
    int *cube, n_cube;      /* the term, as literals of signals that are not expanders */
} NI;

typedef struct {
    XNet *net;
    const max7_part_t *part;
    const M7Options *opt;
    M7Fit *fit;
    int n, labs, width;
    int enables;                /* the global output enables of the part: 6, or 10 */
    int late;                   /* the second try (M7Options.late), or numbered
                                 * nodes: the settings of max7_attested_mode
                                 * too, and the deeper search of pair lines */
    NI *ni;
    int cell_node[M7_CELLS];    /* the node of a cell (its sum), -1 */
    int cell_lend[M7_CELLS];    /* the node a cell lends its terms to, -1 */
    int cell_out[M7_CELLS];     /* the node that drives the cell's pin, -1 */
    int jtag_slot[4];
    int *sig_pin;               /* per signal: pin (input pins, readbacks), 0 */
    int *slot_in;               /* per pad slot: the input signal on it, -1 */
    uint64_t *src_lines;        /* by source + M7_CELLS (see source()): the PIA
                                 * lines whose selections carry it */
    int *lab_cnt;               /* [lab * n_sig + sig]: readers in the LAB */
    int lab_in[M7_LABS];        /* distinct signals the LAB reads */
    int *lab_xcnt;              /* [lab * n_node + node]: readers of the shared expander in the LAB */
    int lab_xn[M7_LABS];        /* distinct shared expanders the LAB holds */
    int *exp_host;              /* [lab * n_node + node]: the cell holding the expander, -1 */
    int host_of[M7_CELLS];      /* the expander node a cell holds in row 0, -1 */
    int second;                 /* the second clock: 0 unused, 1 GCLK2, 2 GCLK1 inverted */
    int lab_miss[M7_LABS];      /* repair(): the signals of a LAB (or pair) without a line */
    int fill_order[M7_LABS];
    int in_lab;                 /* repair(): nodes move within their LAB only */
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

/* ---- shared expanders ---- */

/* the shared expander node of signal s, -1 */
static int exp_node(const F *f, int s)
{
    const XSig *x = &f->net->sig[s];
    return x->kind == XS_NODE && x->node >= 0 && f->ni[x->node].exp ? x->node : -1;
}

/* literal lit of expander node j is its term (not the complement) */
static int as_term(const NI *nj, int lit) { return nj->exp_pos ? !(lit & 1) : (lit & 1); }

static int exp_out(const F *f, int lit);

/* add literal lit to the term lits[0..*n) with the literals of the
 * expanders it reads as their terms (and a single literal as its
 * complement): 0 if it needs an expander, or the term is false. A term
 * read so keeps the outputs of the expanders it reads (depth > 0), which
 * the LAB holds. */
static int term_lit(const F *f, int lit, int *lits, int *n, int cap, int depth)
{
    int j = exp_node(f, lit >> 1);
    if (j < 0 || (depth > 0 && exp_out(f, lit) >= 0)) {
        for (int k = 0; k < *n; k++) {
            if (lits[k] == lit) return 1;
            if (lits[k] == (lit ^ 1)) return 0;
        }
        if (*n >= cap) return 0;
        lits[(*n)++] = lit;
        return 1;
    }
    const XCover *c = &f->net->node[j].sum;
    if (depth > 8) return 0;
    if (as_term(&f->ni[j], lit)) {
        for (int k = 0; k < c->start[1]; k++)
            if (!term_lit(f, c->lit[k], lits, n, cap, depth + 1)) return 0;
        return 1;
    }
    return c->start[1] == 1 && term_lit(f, c->lit[0] ^ 1, lits, n, cap, depth + 1);
}

/* literal lit reads the output of a shared expander (the complement of
 * its term), which only the expander's line gives: its node, else -1 */
static int exp_out(const F *f, int lit)
{
    int j = exp_node(f, lit >> 1);
    if (j < 0 || as_term(&f->ni[j], lit)) return -1;
    return f->net->node[j].sum.start[1] == 1 ? -1 : j;
}

/* the term of expander node j: literals of signals that are not
 * expanders, and the outputs of other expanders of its LAB, which the
 * logic array gives every term, the expanders' own too. 0 if it reads
 * itself, or more expanders in a row than a LAB could hold. */
static int exp_cube(F *f, int j)
{
    NI *nj = &f->ni[j];
    const XCover *c = &f->net->node[j].sum;
    int buf[M7_LINES], n = 0;
    for (int k = 0; k < c->start[1]; k++) {
        int lit = c->lit[k], x = exp_out(f, lit);
        if ((lit >> 1) == f->net->node[j].sig) return 0;
        if (x >= 0) {
            int q;
            for (q = 0; q < n && buf[q] != lit; q++) {}
            if (q == n) {
                if (n >= M7_LINES) return 0;
                buf[n++] = lit;
            }
            continue;
        }
        if (!term_lit(f, lit, buf, &n, M7_LINES, 0)) return 0;
    }
    free(nj->cube);
    nj->cube = xalloc((size_t)(n + 1) * sizeof(int));
    memcpy(nj->cube, buf, (size_t)n * sizeof(int));
    nj->n_cube = n;
    return n > 0;
}

/* expander j reads no expander that reads it in turn, nor more of them
 * in a row than depth allows */
static int exp_chain_ok(const F *f, int j, int top, int depth)
{
    const NI *nj = &f->ni[j];
    for (int k = 0; k < nj->n_cube; k++) {
        int x = exp_out(f, nj->cube[k]);
        if (x < 0) continue;
        if (x == top || depth >= 8 || !exp_chain_ok(f, x, top, depth + 1)) return 0;
    }
    return 1;
}

/* buried combinational nodes of one product term, or its complement,
 * that are no output enable: shared expanders, as long as none reads
 * itself through others */
static void choose_expanders(F *f, const char *demoted)
{
    XNet *net = f->net;
    char *oe = xalloc((size_t)net->n_sig + 1);
    for (int v = 0; v < f->n_oe; v++)
        for (int a = 0; a < f->n_alt[v]; a++) oe[f->oe_alt[v][a]] = 1;
    for (int i = 0; i < net->n_node; i++) {
        const XNode *n = &net->node[i];
        NI *ni = &f->ni[i];
        ni->exp = f->opt->expanders && ni->live && !n->pad && ni->lock < 0 && !ni->reg && n->kind == XN_COMB && !n->has_xor &&
                  n->sum.n == 1 && n->sum.start[1] > 0 && !oe[n->sig] && !(demoted && demoted[i]);
        ni->exp_pos = !n->inv;
    }
    free(oe);
    for (int changed = 1; changed;) {
        changed = 0;
        for (int i = 0; i < net->n_node; i++)
            if (f->ni[i].exp && !exp_cube(f, i)) {
                f->ni[i].exp = 0;
                changed = 1;
            }
        for (int i = 0; i < net->n_node && !changed; i++)
            if (f->ni[i].exp && !exp_chain_ok(f, i, i, 0)) {
                f->ni[i].exp = 0;
                changed = 1;
            }
    }
}

static void add_xin(NI *n, int j, int cap)
{
    for (int k = 0; k < n->n_xin; k++)
        if (n->xin[k] == j) return;
    if (n->n_xin < cap) n->xin[n->n_xin++] = j;
}

/* the signals the term of expander j reads through the PIA, and the
 * expanders it reads, which the LAB holds too */
static void exp_in(F *f, NI *n, int j, int cap, int depth)
{
    const NI *nj = &f->ni[j];
    for (int k = 0; k < nj->n_cube && depth <= 8; k++) {
        int x = exp_out(f, nj->cube[k]);
        if (x < 0) {
            add_in(n, nj->cube[k] >> 1, cap);
            continue;
        }
        add_xin(n, x, cap);
        exp_in(f, n, x, cap, depth + 1);
    }
}

/* the signals a cover reads through the PIA, and the expanders it reads */
static void cover_in(F *f, NI *n, const XCover *c, int cap)
{
    for (int i = 0; i < xcover_lits(c); i++) {
        int lit = c->lit[i], j = exp_node(f, lit >> 1);
        if (j < 0) {
            add_in(n, lit >> 1, cap);
            continue;
        }
        exp_in(f, n, j, cap, 0);
        int one[M7_LINES], m = 0;
        if (term_lit(f, lit, one, &m, M7_LINES, 0)) continue;
        add_xin(n, j, cap);
    }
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

/* profile p gives node i its function and controls */
static int takes(const NI *ni, const Profile *p)
{
    if (p->reg != ni->reg || p->inv != ni->inv || (ni->xor && !p->xor1)) return 0;
    if (ni->reg) {
        if (p->ck != ni->ck || (ni->ce && !p->ce)) return 0;
        if (ni->ar == AR_GCLR ? p->ar != AR_GCLR : ni->ar == AR_PT ? p->ar != AR_PT : p->ar == AR_GCLR)
            return 0;
        if (ni->ap && !p->ap) return 0;
    }
    return 1;
}

/* the setting of node i that leaves row 0 free for a shared expander,
 * with no more lenders than its own setting */
static void choose_host(F *f, int i)
{
    NI *ni = &f->ni[i];
    int best_score = 0;
    ni->ph = NULL;
    if (!ni->p) return;
    for (int j = 0; j < g_nprof; j++) {
        const Profile *p = &g_prof[j];
        /* a setting max7fit was not first checked with only if it is
         * the node's own, or for the fit that keeps the expanders a
         * numbered design shares (M7Options.expander_inputs) */
        if (!(p->mode & 1) || !takes(ni, p) || p->nrows + 5 * ni->donors < ni->k ||
            (p->late && p != ni->p && !(f->late && f->opt->expander_inputs)))
            continue;
        int idle = (p->xor1 && !ni->xor) + (p->ce) + (p->ar && !ni->ar) + (p->ap && !ni->ap);
        int score = (p != ni->p) * 1000 + idle * 10 - p->nrows;
        if (!ni->ph || score < best_score) {
            ni->ph = p;
            best_score = score;
        }
    }
}

/* the shared expanders node i (placed with its lenders) can hold: row 0
 * of its own cell and of lenders whose terms it can spare */
static int node_hosts(const NI *ni)
{
    int rows = (ni->ph ? ni->ph->nrows : ni->p->nrows) + 5 * ni->donors;
    int spare = rows - ni->k;
    return (ni->ph != NULL) + (spare < ni->donors ? spare : ni->donors);
}

/* The setting of node i: the fewest lenders, then the fewest controls
 * kept idle, then the most terms. With M7Options.late a setting max7fit
 * was not first checked with (Profile.late) serves a node that no first
 * one takes, or one that it takes with fewer lenders; without, such a
 * node counts in M7Fit.late_useful. */
static int choose(F *f, int i)
{
    NI *ni = &f->ni[i];
    const Profile *best[2] = {NULL, NULL};
    int best_d[2] = {0, 0}, best_score[2] = {0, 0};
    for (int j = 0; j < g_nprof; j++) {
        const Profile *p = &g_prof[j];
        if (!takes(ni, p)) continue;
        int d = ni->k > p->nrows ? (ni->k - p->nrows + 4) / 5 : 0;
        if (d > MAX_DONORS) continue;
        int idle = (p->xor1 && !ni->xor) + (p->ce) + (p->ar && !ni->ar) + (p->ap && !ni->ap);
        int score = d * 1000 + idle * 10 - p->nrows;
        if (!best[p->late] || score < best_score[p->late]) {
            best[p->late] = p;
            best_d[p->late] = d;
            best_score[p->late] = score;
        }
    }
    /* a later setting where none of the first takes the node or where
     * it needs fewer lenders */
    int late = best[1] && (!best[0] || best_d[1] < best_d[0]);
    if (late && !f->late) {
        f->fit->late_useful++;
        late = 0;
    }
    ni->p = best[late];
    ni->donors = best_d[late];
    return ni->p != NULL;
}

/* the form of node i as a plain sum (no inversion, no XOR term); with
 * fold_ce, its clock enable folded into the data */
static int flatten(F *f, int i, int fold_ce)
{
    XNode *n = &f->net->node[i];
    XBdd v = xcover_bdd(&n->sum);
    if (n->inv) v = xbdd_not(v);
    if (n->has_xor) v = xbdd_xor(v, xcover_bdd(&n->xor_pt));
    if (fold_ce) {
        XBdd ce = xcover_bdd(&f->ni[i].ce_pt);
        v = n->reg == 2 ? xbdd_and(ce, v) : xbdd_ite(ce, v, xbdd_var(n->sig));
    }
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
    if (fold_ce) {
        n->c[XC_CE].kind = XCT_NONE;
        xcover_clear(&n->c[XC_CE].pt);
        n->ctl[XC_CE] = XBDD_NONE;
        f->ni[i].ce = 0;
    }
    return 1;
}

static int settings(F *f, int i)
{
    XNet *net = f->net;
    XNode *n = &net->node[i];
    NI *ni = &f->ni[i];
    int gclk1 = max7_dedicated_pin(f->part, M7_GCLK1);
    ni->reg = n->reg;
    ni->inv = n->inv;
    ni->xor = n->has_xor;
    ni->k = n->sum.n;
    ni->oe_sig = -1;
    if (n->reg && n->init && f->part->order[7] == 'S' && n->c[XC_AP].kind != XCT_NONE &&
        n->c[XC_AR].kind == XCT_NONE) {
        /* a register with a preset that has to start at 1 holds its
         * complement with a clear, which starts at 0 */
        f->fit->unfold = i;
        return msg(f, "%s: has to power up high", sig_name(f, n->sig), 0);
    }
    if (n->reg && n->init && f->part->order[7] == 'S') {
        /* S registers power up low all the same (AE and B registers
         * power up high); the signal of a register that holds the
         * complement of a node is that node's */
        char name[300];
        size_t len = strlen(sig_name(f, n->sig)), have = strlen(f->fit->init_names);
        snprintf(name, sizeof(name), "%s", sig_name(f, n->sig));
        if (len > 4 && !strcmp(name + len - 4, "$reg")) name[len - 4] = 0;
        f->fit->init_high++;
        snprintf(f->fit->init_names + have, sizeof(f->fit->init_names) - have, "%s%s", have ? " " : "", name);
    }
    if (n->gated) return msg(f, "%s: a buried node with an output enable", sig_name(f, n->sig), 0);
    ni->ce = 0;
    if (n->c[XC_CE].kind != XCT_NONE) {
        if (!n->reg || n->c[XC_CE].kind != XCT_PT || n->c[XC_CE].inv || n->c[XC_CE].pt.n != 1)
            return msg(f, "%s: a clock enable that is not one product term", sig_name(f, n->sig), 0);
        ni->ce = 1;
        xcover_copy(&ni->ce_pt, &n->c[XC_CE].pt);
    }
    if (n->reg) {
        const XCtl *c = &n->c[XC_CLK];
        if (c->kind == XCT_NONE) return msg(f, "%s: a register without a clock", sig_name(f, n->sig), 0);
        ni->ck = CK_PT;
        if (c->kind == XCT_GLOBAL) {
            int pin = f->sig_pin[c->sig];
            if (pin == gclk1 && !c->inv) ni->ck = CK_G1;
            else if (pin == gclk1 && (!f->second || f->second == 2)) {
                ni->ck = CK_G2;
                f->second = 2;
            } else if (pin == max7_dedicated_pin(f->part, M7_OE2_GCLK2) && !c->inv &&
                       (!f->second || f->second == 1)) {
                ni->ck = CK_G2;
                f->second = 1;
            }
        }
        if (ni->ck == CK_PT && !control_pt(f, n, XC_CLK, &ni->ck_pt)) return 0;
        c = &n->c[XC_AR];
        ni->ar = c->kind == XCT_NONE ? AR_NONE : AR_PT;
        if (c->kind == XCT_GLOBAL && f->sig_pin[c->sig] == max7_dedicated_pin(f->part, M7_GCLRN) && c->inv)
            ni->ar = AR_GCLR;
        if (ni->ar == AR_PT && !control_pt(f, n, XC_AR, &ni->ar_pt)) return 0;
        ni->ap = n->c[XC_AP].kind != XCT_NONE;
        if (ni->ap && !control_pt(f, n, XC_AP, &ni->ap_pt)) return 0;
        /* the clock enable takes the row of a product-term clock */
        if (ni->ce && ni->ck == CK_PT && !flatten(f, i, 1))
            return msg(f, "%s: its clock enable does not fold into the data", sig_name(f, n->sig), 0);
    }
    if (n->pad && n->c[XC_OE].kind != XCT_NONE) {
        if (!oe_literal(&n->c[XC_OE], &ni->oe_sig, &ni->oe_neg))
            return msg(f, "%s: an output enable that is not a single signal", sig_name(f, n->sig), 0);
    }
    /* a setting; failing that the clock enable folded into the data,
     * the clock and clear on product terms, then a plain sum */
    for (int step = 0; step < 5; step++) {
        if (choose(f, i)) {
            choose_host(f, i);
            return 1;
        }
        if (step <= 1 && ni->ce) {
            if (!flatten(f, i, 1)) break;
        } else if (step <= 2 && ni->reg && (ni->ck == CK_G1 || ni->ck == CK_G2)) {
            ni->ck = CK_PT;
            if (!control_pt(f, n, XC_CLK, &ni->ck_pt)) return 0;
        } else if (step <= 3 && ni->reg && ni->ar == AR_GCLR) {
            ni->ar = AR_PT;
            if (!control_pt(f, n, XC_AR, &ni->ar_pt)) return 0;
        } else if ((ni->inv || ni->xor) && !flatten(f, i, 0)) {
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
    static const int role_pin[4] = {M7_GCLK1, M7_GCLRN, M7_OE1, M7_OE2_GCLK2};
    for (int r = 0; r < 4; r++) {
        int pin = max7_dedicated_pin(p, role_pin[r]);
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

/* Buried nodes the design numbers take the cells of their numbers:
 * node n is cell n - node_base (the cells counted from 1, LAB A first),
 * like a pin they stay there. 0 (fit->message) for a number that is no
 * cell of the part or a cell taken twice. */
static int numbered_cells(F *f)
{
    XNet *net = f->net;
    int owner[M7_CELLS];
    for (int c = 0; c < M7_CELLS; c++) owner[c] = -1;
    for (int i = 0; i < net->n_node; i++)
        if (f->ni[i].live && f->ni[i].lock >= 0) owner[f->ni[i].lock] = i;
    for (int i = 0; i < net->n_node; i++) {
        NI *ni = &f->ni[i];
        const XNode *n = &net->node[i];
        int number = net->sig[n->sig].number;
        if (!ni->live || n->pad || number <= 0) continue;
        int cell = number - f->opt->node_base - 1;
        if (cell < 0 || cell >= (int)f->part->cells) {
            snprintf(f->fit->message, sizeof(f->fit->message), "%s: node %d is no cell of the %s (nodes %d to %d)",
                     sig_name(f, n->sig), number, f->part->order, f->opt->node_base + 1,
                     f->opt->node_base + (int)f->part->cells);
            return 0;
        }
        if (owner[cell] >= 0) {
            snprintf(f->fit->message, sizeof(f->fit->message), "%s: node %d is the cell of %s too",
                     sig_name(f, n->sig), number, sig_name(f, net->node[owner[cell]].sig));
            return 0;
        }
        owner[cell] = i;
        ni->lock = cell;
        f->fit->numbered++;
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
    int n_sig = f->net->n_sig, n_node = f->net->n_node;
    for (int k = 0; k < ni->n_in; k++) {
        int *c = &f->lab_cnt[lab * n_sig + ni->in[k]];
        if (dir > 0 && (*c)++ == 0) f->lab_in[lab]++;
        if (dir < 0 && --(*c) == 0) f->lab_in[lab]--;
    }
    for (int k = 0; k < ni->n_xin; k++) {
        int *c = &f->lab_xcnt[lab * n_node + ni->xin[k]];
        if (dir > 0 && (*c)++ == 0) f->lab_xn[lab]++;
        if (dir < 0 && --(*c) == 0) f->lab_xn[lab]--;
    }
}

/* the shared expanders the cells of the LAB can hold: row 0 of a cell
 * whose node or lender spares it, or a cell that holds nothing else */
static int lab_hosts(F *f, int lab)
{
    int n = 0;
    for (int c = lab * 16; c < lab * 16 + 16; c++) {
        int i = f->cell_node[c];
        if (i >= 0) n += node_hosts(&f->ni[i]);
        else if (f->cell_lend[c] < 0 && f->cell_out[c] < 0) n++;
    }
    return n;
}

/* the shared expanders of the LAB that find no cell */
static int host_deficit(F *f, int lab)
{
    int d = f->lab_xn[lab] - lab_hosts(f, lab);
    return d > 0 ? d : 0;
}

/* the shared expanders node i would add to the LAB */
static int new_expanders(F *f, int lab, int i)
{
    NI *ni = &f->ni[i];
    int n = 0;
    for (int k = 0; k < ni->n_xin; k++) n += f->lab_xcnt[lab * f->net->n_node + ni->xin[k]] == 0;
    return n;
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

/* The terms node i behind a pin keeps in its own cell when the others
 * come from another cell, one of its terms reading that: as many as the
 * cell holds less one, those whose signals the other pins of its LAB read
 * already, or none. */
static unsigned long long split_terms(F *f, int i)
{
    NI *ni = &f->ni[i];
    const XCover *sum = &f->net->node[i].sum;
    if (!ni->p || ni->xor || ni->k <= ni->p->nrows || sum->n > 64 || ni->p->nrows < 2) return 0;
    int lab = lab_of(ni->lock), n_sig = f->net->n_sig;
    char *has = xalloc((size_t)n_sig);
    for (int j = 0; j < f->net->n_node; j++)
        if (j != i && f->ni[j].live && !f->ni[j].exp && f->ni[j].lock >= 0 && lab_of(f->ni[j].lock) == lab)
            for (int k = 0; k < f->ni[j].n_in; k++) has[f->ni[j].in[k]] = 1;
    unsigned long long keep = 0;
    for (int n = 0; n < ni->p->nrows - 1; n++) {
        int best = -1, best_new = 0;
        for (int c = 0; c < sum->n; c++) {
            if (keep >> c & 1) continue;
            int fresh = 0;
            for (int l = sum->start[c]; l < sum->start[c + 1]; l++) fresh += !has[sum->lit[l] >> 1];
            if (best < 0 || fresh < best_new) {
                best = c;
                best_new = fresh;
            }
        }
        if (best < 0) break;
        keep |= 1ull << best;
        for (int l = sum->start[best]; l < sum->start[best + 1]; l++) has[sum->lit[l] >> 1] = 1;
    }
    free(has);
    return keep;
}

static int place_labs(F *f)
{
    XNet *net = f->net;
    int *order = xalloc((size_t)net->n_node * sizeof(int)), n = 0;
    /* nodes behind pins first, then the buried nodes the design numbers:
     * their cells are given */
    for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < net->n_node; i++) {
        NI *ni = &f->ni[i];
        if (!ni->live || ni->exp || ni->lock < 0 || (ni->pin != 0) == pass) continue;
        if (!run_free(f, ni->lock, ni->donors, i)) {
            free(order);
            if (pass)
                return msg(f, "%s: the cells below its node, which would lend it product terms, are taken",
                           net->sig[net->node[i].sig].name, 0);
            f->fit->split = i;
            f->fit->split_keep = split_terms(f, i);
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
                if (j >= 0 && f->ni[j].pin && f->ni[j].n_in > 1 && (widest < 0 || f->ni[j].n_in > f->ni[widest].n_in))
                    widest = j;
            }
            f->fit->split = widest;
            free(order);
            return msg(f, "%s: its LAB reads more than 36 signals", net->sig[net->node[i].sig].name, 0);
        }
    }
    /* the LABs whose pins read many signals first take the nodes that
     * add the fewest, the most crowded first */
    for (int pass = 0; pass < f->labs; pass++) {
        int lab = -1;
        for (int l = 0; l < f->labs; l++) {
            int seen = 0;
            for (int q = 0; q < pass && !seen; q++) seen = f->fill_order[q] == l;
            if (!seen && f->lab_in[l] >= FILL_FROM && (lab < 0 || f->lab_in[l] > f->lab_in[lab])) lab = l;
        }
        if (lab < 0) break;
        f->fill_order[pass] = lab;
        for (;;) {
            int best = -1, best_add = 0, best_cell = -1;
            for (int i = 0; i < net->n_node; i++) {
                NI *ni = &f->ni[i];
                if (!ni->live || ni->exp || ni->lock >= 0 || ni->cell >= 0 || !ni->n_in) continue;
                int add = new_inputs(f, lab, i);
                if (f->lab_in[lab] + add > M7_LINES || (best >= 0 && add >= best_add)) continue;
                int xn = f->lab_xn[lab] + new_expanders(f, lab, i);
                if (xn - (lab_hosts(f, lab) - 1 - ni->donors + node_hosts(ni)) > 0) continue;
                int cell = free_cell(f, lab, i);
                if (cell < 0) continue;
                best = i;
                best_add = add;
                best_cell = cell;
            }
            if (best < 0) break;
            put_node(f, best, best_cell);
        }
    }
    for (int i = 0; i < net->n_node; i++)
        if (f->ni[i].live && !f->ni[i].exp && f->ni[i].lock < 0 && f->ni[i].cell < 0) order[n++] = i;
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
            /* the expanders of the LAB after it, and the cells to hold them */
            int xn = f->lab_xn[lab] + new_expanders(f, lab, i);
            int xdef = xn - (lab_hosts(f, lab) - 1 - f->ni[i].donors + node_hosts(&f->ni[i]));
            if (f->lab_in[lab] + add > f->opt->lab_cap || xdef > 0) {
                /* failing all, the LAB it overfills least; repair moves
                 * nodes until the signals fit */
                int by = (f->lab_in[lab] + add > f->opt->lab_cap ? f->lab_in[lab] + add - f->opt->lab_cap : 0) +
                         (xdef > 0 ? xdef : 0);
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

/* the PIA lines that can carry source src (0: none) */
static uint64_t lines_of(const F *f, int src)
{
    return src && src >= -M7_CELLS && src < SRC_PINS ? f->src_lines[src + M7_CELLS] : 0;
}

static int augment(F *f, const Need *nd, int v, int *line_of, int *at_line, char *seen)
{
    uint64_t reach = lines_of(f, nd->src[v]) | lines_of(f, nd->alt[v]);
    for (int l = 0; l < M7_LINES; l++) {
        if (!(reach >> l & 1) || seen[l]) continue;
        seen[l] = 1;
        if (at_line[l] < 0 || augment(f, nd, at_line[l], line_of, at_line, seen)) {
            at_line[l] = v;
            line_of[v] = l;
            return 1;
        }
    }
    return 0;
}

/* the signals of the LAB that find no line (in miss, if given); with
 * store, the lines */
static int route_lab(F *f, int lab, int store, Need *nd, char *miss)
{
    lab_need(f, lab, nd);
    int line_of[M7_NEED], at_line[M7_LINES], missing = 0;
    for (int l = 0; l < M7_LINES; l++) at_line[l] = -1;
    for (int v = 0; v < nd->n; v++) {
        char seen[M7_LINES] = {0};
        line_of[v] = -1;
        if (miss) miss[v] = 0;
        if (!augment(f, nd, v, line_of, at_line, seen)) {
            missing++;
            if (miss) miss[v] = 1;
        }
    }
    if (store)
        for (int l = 0; l < M7_LINES; l++)
            f->src_line[lab * M7_LINES + l] = at_line[l] >= 0 ? nd->sig[at_line[l]] : -1;
    return missing;
}

/* ---- the partner lines of the larger dies ----
 *
 * On the EPM7128S each line of a LAB pairs with a line of the LAB on the
 * other side of the die (A with H, B with G, ...), and either line can
 * take the selection of the other instead of its own. A pair of lines
 * has two selections, and each of the two lines carries one of them. */

static const unsigned char paired_line[36] = {9,  11, 10, 13, 12, 15, 14, 17, 16, 1,  0,  3,
                                              2,  5,  4,  7,  6,  8,  28, 27, 30, 29, 32, 31,
                                              34, 33, 35, 18, 20, 19, 22, 21, 24, 23, 26, 25};

static int partners(const F *f) { return f->part->cells >= 128; }

/* the LAB opposite lab, whose lines pair with its lines; the 256-cell
 * die keeps the low two LAB bits (A with M, E with I, ...) */
static int partner_lab(const F *f, int lab) { return f->labs == 16 ? lab ^ 12 : f->labs - 1 - lab; }

typedef struct {
    Need nd[2];                 /* side 0: the LAB, side 1: its partner */
    uint64_t reach[2][M7_NEED]; /* the lines whose own selection can carry the signal */
    int at[2][M7_LINES];        /* by pair q (line q of side 0, paired_line[q] of side 1): the signal index */
    int pair_of[2][M7_NEED];    /* the pair of a signal index, -1 */
} Pair;

static uint64_t reach_lines(F *f, const Need *nd, int v)
{
    return lines_of(f, nd->src[v]) | lines_of(f, nd->alt[v]);
}

/* the line of pair q on a side */
static int side_line(int side, int q) { return side ? paired_line[q] : q; }

/* pair q can carry signal x on side 0 and y on side 1 (-1 none) */
static int pair_ok(const Pair *p, int q, int x, int y)
{
    uint64_t a = (uint64_t)1 << q, b = (uint64_t)1 << paired_line[q];
    if (x < 0 && y < 0) return 1;
    if (y < 0) return (p->reach[0][x] & (a | b)) != 0;
    if (x < 0) return (p->reach[1][y] & (a | b)) != 0;
    if ((p->reach[0][x] & a) && (p->reach[1][y] & b)) return 1;     /* each its own */
    if ((p->reach[0][x] & b) && (p->reach[1][y] & a)) return 1;     /* both the other's */
    return p->nd[0].sig[x] == p->nd[1].sig[y] && (p->reach[0][x] & (a | b));    /* one for both */
}

static int pair_augment(Pair *p, int side, int v, char seen[2][M7_LINES], int depth)
{
    if (depth > 2 * M7_LINES) return 0;
    for (int q = 0; q < M7_LINES; q++) {
        uint64_t both = ((uint64_t)1 << q) | ((uint64_t)1 << paired_line[q]);
        if (seen[side][q] || !(p->reach[side][v] & both)) continue;
        int u = p->at[side][q], w = p->at[!side][q];
        int x = side ? w : v, y = side ? v : w;
        seen[side][q] = 1;
        if (u < 0 && pair_ok(p, q, x, y)) {
            p->at[side][q] = v;
            p->pair_of[side][v] = q;
            return 1;
        }
        int at[2][M7_LINES], pair_of[2][M7_NEED];
        memcpy(at, p->at, sizeof(at));
        memcpy(pair_of, p->pair_of, sizeof(pair_of));
        /* the signal there moves, and with it the one on the partner
         * line if the two cannot share the pair */
        int ok = pair_ok(p, q, x, y);
        p->at[side][q] = v;
        p->pair_of[side][v] = q;
        if (u >= 0) p->pair_of[side][u] = -1;
        if (!ok) {
            p->at[!side][q] = -1;
            p->pair_of[!side][w] = -1;
            if (!pair_ok(p, q, side ? -1 : v, side ? v : -1)) ok = -1;
        }
        if (ok >= 0 && (u < 0 || pair_augment(p, side, u, seen, depth + 1)) &&
            (ok || pair_augment(p, !side, w, seen, depth + 1)))
            return 1;
        memcpy(p->at, at, sizeof(at));
        memcpy(p->pair_of, pair_of, sizeof(pair_of));
    }
    return 0;
}

/* The undo log of deep_augment: the entries of Pair.at and pair_of it
 * changed, with their old values. */
enum { UNDO_MAX = 2048 };
typedef struct {
    int n;
    int *where[UNDO_MAX];
    int old[UNDO_MAX];
} Undo;

static int undo_set(Undo *u, int *where, int value)
{
    if (u->n == UNDO_MAX) return 0;
    u->where[u->n] = where;
    u->old[u->n++] = *where;
    *where = value;
    return 1;
}

static void undo_to(Undo *u, int mark)
{
    while (u->n > mark) {
        u->n--;
        *u->where[u->n] = u->old[u->n];
    }
}

/* Signal v of a side to a pair, moving the signals there to other pairs
 * (depth: how many moves deep), each pair at most once on the path;
 * budget counts the pairs tried. */
static int deep_augment(Pair *p, int side, int v, int depth, int *budget, char path[2][M7_LINES], Undo *u)
{
    for (int q = 0; q < M7_LINES; q++) {
        uint64_t both = ((uint64_t)1 << q) | ((uint64_t)1 << paired_line[q]);
        if (path[side][q] || !(p->reach[side][v] & both)) continue;
        if (--*budget < 0) return 0;
        int was = p->at[side][q], w = p->at[!side][q];
        int x = side ? w : v, y = side ? v : w;
        int ok = pair_ok(p, q, x, y);
        int mark = u->n;
        if (was < 0 && ok) {
            if (!undo_set(u, &p->at[side][q], v) || !undo_set(u, &p->pair_of[side][v], q)) {
                undo_to(u, mark);
                return 0;
            }
            return 1;
        }
        if (!depth || (!ok && !pair_ok(p, q, side ? -1 : v, side ? v : -1))) continue;
        int done = undo_set(u, &p->at[side][q], v) && undo_set(u, &p->pair_of[side][v], q) &&
                   (was < 0 || undo_set(u, &p->pair_of[side][was], -1)) &&
                   (ok || (undo_set(u, &p->at[!side][q], -1) && undo_set(u, &p->pair_of[!side][w], -1)));
        path[side][q] = 1;
        done = done && (was < 0 || deep_augment(p, side, was, depth - 1, budget, path, u)) &&
               (ok || deep_augment(p, !side, w, depth - 1, budget, path, u));
        path[side][q] = 0;
        if (done) return 1;
        undo_to(u, mark);
    }
    return 0;
}

/* the signals in order matched to pairs: those that find none (in
 * miss, if given) */
static int pair_match(Pair *p, const int *order, int n, char miss[2][M7_NEED])
{
    int missing = 0;
    for (int k = 0; k < n; k++) {
        int side = order[k] / M7_NEED, v = order[k] % M7_NEED;
        char seen[2][M7_LINES] = {{0}};
        if (miss) miss[side][v] = 0;
        if (!pair_augment(p, side, v, seen, 0)) {
            missing++;
            if (miss) miss[side][v] = 1;
        }
    }
    return missing;
}

/* the signals of lab and its partner that find no line (in miss[side],
 * if given); with store, the lines, their selections and the lines that
 * take their partner's. budget: the pairs the deeper search may try. */
static int route_pair(F *f, int lab, int store, Pair *p, char miss[2][M7_NEED], int budget)
{
    int labs[2] = {lab, partner_lab(f, lab)}, missing = 0;
    for (int side = 0; side < 2; side++) {
        lab_need(f, labs[side], &p->nd[side]);
        for (int v = 0; v < p->nd[side].n; v++) {
            p->reach[side][v] = reach_lines(f, &p->nd[side], v);
            p->pair_of[side][v] = -1;
        }
        for (int q = 0; q < M7_LINES; q++) p->at[side][q] = -1;
    }
    /* the signals with the fewest lines first */
    int order[2 * M7_NEED], n = 0;
    for (int side = 0; side < 2; side++)
        for (int v = 0; v < p->nd[side].n; v++) order[n++] = side * M7_NEED + v;
    for (int a = 1; a < n; a++)
        for (int b = a; b > 0; b--) {
            int x = order[b - 1], y = order[b];
            if (fusecraft_popcount64(p->reach[x / M7_NEED][x % M7_NEED]) <=
                fusecraft_popcount64(p->reach[y / M7_NEED][y % M7_NEED]))
                break;
            order[b - 1] = y;
            order[b] = x;
        }
    missing = pair_match(p, order, n, miss);
    /* the augmenting search above visits each pair once per signal and
     * can miss a matching that takes them all: a deeper search for the
     * signals left out, within a budget of pairs tried */
    if (missing && budget > 0) {
        static Undo u;
        for (int k = 0; k < n && budget > 0; k++) {
            int side = order[k] / M7_NEED, v = order[k] % M7_NEED;
            if (p->pair_of[side][v] >= 0) continue;
            char path[2][M7_LINES] = {{0}};
            u.n = 0;
            if (deep_augment(p, side, v, PAIR_DEPTH, &budget, path, &u)) {
                missing--;
                if (miss) miss[side][v] = 0;
            }
        }
    }
    if (store)
        for (int side = 0; side < 2; side++)
            for (int q = 0; q < M7_LINES; q++) {
                int v = p->at[side][q];
                f->src_line[labs[side] * M7_LINES + side_line(side, q)] = v >= 0 ? p->nd[side].sig[v] : -1;
            }
    return missing;
}

/* the signals of a LAB that find no line, all LABs */
static int route_all(F *f)
{
    int m = 0;
    for (int lab = 0; lab < f->labs; lab++) {
        if (partners(f) && lab < f->labs / 2) {
            Pair p;
            int miss = route_pair(f, lab, 0, &p, NULL, f->late ? PAIR_BUDGET : 0);
            /* the deeper search of a second try might route them */
            if (miss && !f->late) f->fit->late_useful++;
            m += miss;
        } else if (!partners(f)) {
            Need nd;
            m += route_lab(f, lab, 0, &nd, NULL);
        }
    }
    return m;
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
    for (int k = 0; k < f->enables; k++) {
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
    for (int k = 0; k < f->enables; k++) at[k] = -1;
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
    m += route_all(f);
    for (int lab = 0; lab < f->labs; lab++) m += 2 * host_deficit(f, lab);
    return m;
}

/* the message of a fit that cannot be routed: the signals of the first
 * LAB, or the enables, that find no line */
/* the shared expander read in the LAB whose term reads signal s (any,
 * for s < 0) and the most signals: one to make a cell, -1 */
static int exp_in_lab(F *f, int lab, int s)
{
    XNet *net = f->net;
    int best = -1;
    for (int c = lab * 16; c < lab * 16 + 16; c++) {
        int i = f->cell_node[c];
        if (i < 0) continue;
        const NI *ni = &f->ni[i];
        const XNode *n = &net->node[i];
        const XCover *covers[6] = {&n->sum, ni->xor ? &n->xor_pt : NULL, ni->ck == CK_PT ? &ni->ck_pt : NULL,
                                   ni->ar == AR_PT ? &ni->ar_pt : NULL, ni->ap ? &ni->ap_pt : NULL,
                                   ni->ce ? &ni->ce_pt : NULL};
        for (int q = 0; q < 6; q++)
            for (int k = 0; covers[q] && k < xcover_lits(covers[q]); k++) {
                int j = exp_node(f, covers[q]->lit[k] >> 1), has = s < 0;
                if (j < 0) continue;
                for (int m = 0; m < f->ni[j].n_cube && !has; m++) has = (f->ni[j].cube[m] >> 1) == s;
                if (has && (best < 0 || f->ni[j].n_cube > f->ni[best].n_cube)) best = j;
            }
    }
    return best;
}

/* the shared expander held in the LAB that reads the most others, -1
 * for none */
static int exp_chained_in_lab(F *f, int lab)
{
    int best = -1, most = 0;
    for (int j = 0; j < f->net->n_node; j++) {
        if (!f->ni[j].exp || !f->lab_xcnt[lab * f->net->n_node + j]) continue;
        int n = 0;
        for (int k = 0; k < f->ni[j].n_cube; k++) n += exp_out(f, f->ni[j].cube[k]) >= 0;
        if (n > most) {
            best = j;
            most = n;
        }
    }
    return best;
}

static void unrouted_message(F *f)
{
    char list[160] = "";
    for (int lab = 0; lab < f->labs && !list[0]; lab++) {
        if (partners(f) && lab >= f->labs / 2) continue;
        static Pair p;
        char miss[2][M7_NEED];
        int sides = 1;
        if (partners(f)) {
            route_pair(f, lab, 0, &p, miss, f->late ? PAIR_BUDGET : 0);
            sides = 2;
        } else
            route_lab(f, lab, 0, &p.nd[0], miss[0]);
        for (int side = 0; side < sides && !list[0]; side++) {
            int at = side ? partner_lab(f, lab) : lab;
            const Need *nd = &p.nd[side];
            for (int v = 0; v < nd->n; v++) {
                if (!miss[side][v]) continue;
                /* a shared expander that brings the signal to the LAB, or
                 * else any, may be better a cell */
                if (f->fit->no_exp < 0) f->fit->no_exp = exp_in_lab(f, at, nd->sig[v]);
                if (f->fit->no_exp < 0) f->fit->no_exp = exp_in_lab(f, at, -1);
                size_t len = strlen(list);
                snprintf(list + len, sizeof(list) - len, "%s%s", len ? ", " : "", sig_name(f, nd->sig[v]));
            }
            if (list[0]) {
                char head[200], name[4];
                snprintf(head, sizeof(head), "LAB %s reads %d signals; no PIA line is left for %%s",
                         max7_lab_name(at, name), nd->n);
                msg(f, head, list, 0);
            }
        }
    }
    if (list[0]) return;
    for (int lab = 0; lab < f->labs; lab++)
        if (host_deficit(f, lab)) {
            char name[4];
            /* an expander that reads others of the LAB may be better a
             * cell: their LAB need not be this one */
            if (f->fit->no_exp < 0) f->fit->no_exp = exp_chained_in_lab(f, lab);
            snprintf(f->fit->message, sizeof(f->fit->message),
                     "LAB %s needs %d shared expanders; no cell is left for %d of them", max7_lab_name(lab, name),
                     f->lab_xn[lab], host_deficit(f, lab));
            return;
        }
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
static int movable_node(F *f, int i) { return i >= 0 && f->ni[i].live && !f->ni[i].exp && f->ni[i].lock < 0; }

/* the routing of LAB lab (on the larger dies: of its pair) again */
static void route_again(F *f, int lab)
{
    if (partners(f)) {
        int a = lab < f->labs / 2 ? lab : partner_lab(f, lab);
        static Pair p;
        f->lab_miss[a] = route_pair(f, a, 0, &p, NULL, f->late ? PAIR_BUDGET_REPAIR : 0);
        f->lab_miss[partner_lab(f, a)] = 0;
    } else {
        Need nd;
        f->lab_miss[lab] = route_lab(f, lab, 0, &nd, NULL);
    }
}

/* the LABs whose routing node i's place changes: its own, and those
 * reading its signal */
static unsigned touched_labs(F *f, int i)
{
    unsigned m = 0;
    if (i < 0) return 0;
    int s = f->net->node[i].sig;
    if (f->ni[i].cell >= 0) m |= 1u << f->ni[i].lab;
    for (int lab = 0; lab < f->labs; lab++)
        if (f->lab_cnt[lab * f->net->n_sig + s]) m |= 1u << lab;
    return m;
}

/* what repair() minimizes: the signals and enables without a line
 * first, then the signals LABs read near their 36 lines; dirty: the
 * LABs to route again (all: ~0u) */
static int repair_cost(F *f, int *miss, unsigned dirty)
{
    for (int lab = 0; lab < f->labs; lab++)
        if (dirty >> lab & 1) route_again(f, lab);
    *miss = route_oe(f) * 4;
    for (int lab = 0; lab < f->labs; lab++) *miss += f->lab_miss[lab] + 2 * host_deficit(f, lab);
    int cost = *miss * 64;
    for (int lab = 0; lab < f->labs; lab++)
        if (f->lab_in[lab] > M7_LINES - 4) cost += f->lab_in[lab] - (M7_LINES - 4);
    return cost;
}

/* node i to cell c, swapped with the node there if that has the same
 * lenders; 1 if made (*undo_* to take it back) */
static int move_node_to(F *f, int i, int c, int *undo_other, int *undo_cell)
{
    NI *ni = &f->ni[i];
    int old = ni->cell;
    if (c == old) return 0;
    int other = f->cell_node[c];
    if (other >= 0 && (!movable_node(f, other) || f->ni[other].donors != ni->donors)) return 0;
    if (other >= 0 && open_pad(f, i) != open_pad(f, other)) return 0;
    if (other >= 0) take_node(f, other);
    take_node(f, i);
    if (run_free(f, c, ni->donors, i) && (open_pad(f, i) ? pad_free(f, c, i) : f->cell_out[c] < 0) &&
        (other < 0 || run_free(f, old, ni->donors, other))) {
        put_node(f, i, c);
        if (other >= 0) put_node(f, other, old);
        *undo_other = other;
        *undo_cell = old;
        return 1;
    }
    put_node(f, i, old);
    if (other >= 0) put_node(f, other, c);
    return 0;
}

/* a random move: node i to another cell of its LAB or of the device */
static int move_node(F *f, int i, int *undo_other, int *undo_cell)
{
    int c = f->in_lab || rnd(f) % 2 ? f->ni[i].lab * 16 + (int)(rnd(f) % 16) : (int)(rnd(f) % f->part->cells);
    return move_node_to(f, i, c, undo_other, undo_cell);
}

static void unmove_node(F *f, int i, int other, int old)
{
    int c = f->ni[i].cell;
    if (other >= 0) take_node(f, other);
    take_node(f, i);
    put_node(f, i, old);
    if (other >= 0) put_node(f, other, c);
}

/* an open input to the free pad of cell c; 1 if moved (old pin in *undo) */
static int move_input_to(F *f, int s, int c, int *undo)
{
    int old_pin = f->sig_pin[s];
    int old_slot = max7_pad_slot(f->part, max7_pin_cell(f->part, old_pin));
    int slot = max7_pad_slot(f->part, c);
    if (slot < 0 || !max7_slot_pin(f->part, slot) || is_jtag_slot(f, slot) || f->slot_in[slot] >= 0 ||
        f->cell_out[c] >= 0)
        return 0;
    f->slot_in[old_slot] = -1;
    f->slot_in[slot] = s;
    f->sig_pin[s] = max7_slot_pin(f->part, slot);
    *undo = old_pin;
    return 1;
}

/* an open input to another free pad, at random */
static int move_input(F *f, int s, int *undo)
{
    return move_input_to(f, s, (int)(rnd(f) % f->part->cells), undo);
}

static void unmove_input(F *f, int s, int old_pin)
{
    int slot = max7_pad_slot(f->part, max7_pin_cell(f->part, f->sig_pin[s]));
    f->slot_in[slot] = -1;
    f->slot_in[max7_pad_slot(f->part, max7_pin_cell(f->part, old_pin))] = s;
    f->sig_pin[s] = old_pin;
}

/* an input the design leaves open, on an I/O pad: it can move to another */
static int open_input(F *f, int s)
{
    const XSig *x = &f->net->sig[s];
    return x->kind == XS_PAD_IN && !x->pin && f->sig_pin[s] && max7_pin_dedicated(f->part, f->sig_pin[s]) < 0;
}

/* what pack_labs() minimizes: the output enables no global enable
 * reaches (each weighs as much as 16 signals: other nodes can leave a
 * LAB, but few cells reach an enable), the signals beyond the 36 lines
 * of a LAB and the shared expanders no cell of their LAB holds (in
 * *over), then the signals LABs read near their lines */
static int pack_cost(F *f, int *over)
{
    int near = 0;
    *over = route_oe(f) * 16;
    for (int lab = 0; lab < f->labs; lab++) {
        if (f->lab_in[lab] > M7_LINES) *over += f->lab_in[lab] - M7_LINES;
        *over += host_deficit(f, lab);
        if (f->lab_in[lab] > M7_LINES - 4) near += f->lab_in[lab] - (M7_LINES - 4);
    }
    return *over * 256 + near;
}

/* A LAB that reads more signals than it has lines, or holds more shared
 * expanders than its cells can, gives nodes to other LABs, and a node
 * that is the source of an output enable no global enable reaches goes
 * to a cell one reaches: each step makes the move of such a node to a
 * free cell (of another LAB, for the first), or its swap with the node
 * there, that leaves the fewest signals without a line, until no move
 * takes one off. */
static void pack_labs(F *f)
{
    int over, cost = pack_cost(f, &over);
    char *enable = xalloc((size_t)f->net->n_sig);
    for (int v = 0; v < f->n_oe; v++)
        for (int a = 0; a < f->n_alt[v]; a++) enable[f->oe_alt[v][a]] = 1;
    while (over > 0) {
        int best_i = -1, best_c = -1, best_cost = cost, oe = route_oe(f);
        for (int i = 0; i < f->net->n_node; i++) {
            if (!movable_node(f, i) || f->ni[i].cell < 0) continue;
            int lab = f->ni[i].lab, en = oe && enable[f->net->node[i].sig];
            if (f->lab_in[lab] <= M7_LINES && !host_deficit(f, lab) && !en) continue;
            for (int c = 0; c < (int)f->part->cells; c++) {
                int a, b, o;
                if ((lab_of(c) == lab && !en) || !move_node_to(f, i, c, &a, &b)) continue;
                int now = pack_cost(f, &o);
                unmove_node(f, i, a, b);
                if (now < best_cost) {
                    best_cost = now;
                    best_i = i;
                    best_c = c;
                }
            }
        }
        if (best_i < 0) break;
        int a, b;
        move_node_to(f, best_i, best_c, &a, &b);
        cost = pack_cost(f, &over);
    }
    free(enable);
}

/* the LABs that read signal s */
static unsigned reading_labs(F *f, int s)
{
    unsigned m = 0;
    for (int lab = 0; lab < f->labs; lab++)
        if (f->lab_cnt[lab * f->net->n_sig + s]) m |= 1u << lab;
    return m;
}

/* The LABs keep their nodes; which cell of its LAB a node takes, and
 * which pad an open input, decides on which PIA lines its signal can be
 * selected. Each step makes the best move of a node to another cell of
 * its LAB (swapped with the node there), or of an open input to another
 * pad, among the signals the LABs read that miss a line (on the
 * EPM7128S: the two LABs of a pair of partner LABs, whose lines are
 * matched together), until no move gives more signals a line. */
static void route_cells(F *f)
{
    int n_sig = f->net->n_sig, saved[M7_LABS];
    int miss, cost = repair_cost(f, &miss, ~0u);
    char *cand = xalloc((size_t)n_sig);
    while (miss > 0) {
        memset(cand, 0, (size_t)n_sig);
        for (int lab = 0; lab < f->labs; lab++) {
            if (!f->lab_miss[lab]) continue;
            unsigned labs = 1u << lab | (partners(f) ? 1u << partner_lab(f, lab) : 0);
            for (int l = 0; l < f->labs; l++)
                for (int s = 0; (labs >> l & 1) && s < n_sig; s++)
                    if (f->lab_cnt[l * n_sig + s]) cand[s] = 1;
        }
        int best_s = -1, best_c = -1, best_cost = cost;
        for (int s = 0; s < n_sig; s++) {
            if (!cand[s]) continue;
            const XSig *x = &f->net->sig[s];
            int i = x->kind == XS_NODE ? x->node : -1;
            int node = i >= 0 && movable_node(f, i) && f->ni[i].cell >= 0;
            if (!node && !open_input(f, s)) continue;
            int from = node ? f->ni[i].lab * 16 : 0, to = node ? from + 16 : (int)f->part->cells;
            for (int c = from; c < to; c++) {
                int a = -1, b = -1, m;
                unsigned dirty = node ? touched_labs(f, i) : reading_labs(f, s);
                memcpy(saved, f->lab_miss, sizeof(saved));
                if (node ? !move_node_to(f, i, c, &a, &b) : !move_input_to(f, s, c, &a)) continue;
                if (node) dirty |= touched_labs(f, a);
                int now = repair_cost(f, &m, dirty);
                if (node) unmove_node(f, i, a, b);
                else unmove_input(f, s, a);
                memcpy(f->lab_miss, saved, sizeof(saved));
                if (now < best_cost) {
                    best_cost = now;
                    best_s = s;
                    best_c = c;
                }
            }
        }
        if (best_s < 0) break;
        int i = f->net->sig[best_s].kind == XS_NODE ? f->net->sig[best_s].node : -1, a, b;
        if (i >= 0 && movable_node(f, i)) move_node_to(f, i, best_c, &a, &b);
        else move_input_to(f, best_s, best_c, &a);
        cost = repair_cost(f, &miss, ~0u);
    }
    free(cand);
}

/* the inputs without a pin of their own on an I/O pad, which repair()
 * moves: their number */
static int open_ins(F *f, int *open_in)
{
    int n = 0;
    for (int s = 0; s < f->net->n_sig; s++)
        if (f->net->sig[s].kind == XS_PAD_IN && !f->net->sig[s].pin &&
            max7_pin_dedicated(f->part, f->sig_pin[s]) < 0)
            open_in[n++] = s;
    return n;
}

/* the cells of the nodes and the pins of the inputs */
typedef struct {
    int *cell, *pin;
} Placement;

static void save_placement(F *f, Placement *p)
{
    if (!p->cell) p->cell = xalloc((size_t)(f->net->n_node + 1) * sizeof(int));
    if (!p->pin) p->pin = xalloc((size_t)(f->net->n_sig + 1) * sizeof(int));
    for (int i = 0; i < f->net->n_node; i++) p->cell[i] = f->ni[i].cell;
    for (int s = 0; s < f->net->n_sig; s++) p->pin[s] = f->sig_pin[s];
}

/* back to placement p of the nodes and open inputs that repair() moves */
static void load_placement(F *f, const Placement *p)
{
    XNet *net = f->net;
    int *open_in = xalloc((size_t)net->n_sig * sizeof(int)), n_open = open_ins(f, open_in);
    int *mov = xalloc((size_t)net->n_node * sizeof(int)), n_mov = 0;
    for (int i = 0; i < net->n_node; i++)
        if (movable_node(f, i)) mov[n_mov++] = i;
    for (int k = 0; k < n_mov; k++)
        if (f->ni[mov[k]].cell >= 0) take_node(f, mov[k]);
    for (int k = 0; k < n_open; k++) {
        int s = open_in[k];
        f->slot_in[max7_pad_slot(f->part, max7_pin_cell(f->part, f->sig_pin[s]))] = -1;
    }
    for (int k = 0; k < n_open; k++) {
        int s = open_in[k];
        f->sig_pin[s] = p->pin[s];
        f->slot_in[max7_pad_slot(f->part, max7_pin_cell(f->part, p->pin[s]))] = s;
    }
    for (int k = 0; k < n_mov; k++) put_node(f, mov[k], p->cell[mov[k]]);
    free(open_in);
    free(mov);
}

static void free_placement(Placement *p)
{
    free(p->cell);
    free(p->pin);
}

/* Nodes not behind a pin, and inputs without a pin of their own, move
 * until every signal has a line: a random search that takes a worse
 * placement now and then, less often as it goes on (annealing), and
 * ends with the best one it saw. The number of signals without a line
 * is returned. */
static int repair(F *f)
{
    XNet *net = f->net;
    int miss, cost = repair_cost(f, &miss, ~0u), best = miss, best_cost = cost;
    int saved[M7_LABS];
    int *open_in = xalloc((size_t)net->n_sig * sizeof(int)), n_open = open_ins(f, open_in);
    int *mov = xalloc((size_t)net->n_node * sizeof(int)), n_mov = 0;
    for (int i = 0; i < net->n_node; i++)
        if (movable_node(f, i)) mov[n_mov++] = i;
    Placement kept = {0};
    save_placement(f, &kept);
    /* a first round cooling from 32 to 1/2; while only a few signals
     * miss a line, or the last round got closer, more rounds from 8 */
    int round_start = best;
    for (int round = 0, step = 0; round < REPAIR_ROUNDS && best > 0 && (n_mov || n_open);
         step = step + 1 < REPAIR_STEPS ? step + 1 : (round++, 0)) {
        if (round && step == 0) {
            if (f->opt->quick || (best > REPAIR_CLOSE && best >= round_start)) break;
            round_start = best;
        }
        double t0 = round ? 8.0 : 32.0, t = t0 * pow(0.5 / t0, (double)step / REPAIR_STEPS);
        int node = n_mov && (!n_open || rnd(f) % 4), i = -1, s = -1, a = 0, b = 0;
        unsigned dirty = ~0u;
        memcpy(saved, f->lab_miss, sizeof(saved));
        if (node) {
            i = mov[rnd(f) % (unsigned)n_mov];
            /* mostly a node of a LAB that reads more than its lines */
            for (int tries = 0; tries < 8 && rnd(f) % 4 && f->lab_in[f->ni[i].lab] <= M7_LINES; tries++)
                i = mov[rnd(f) % (unsigned)n_mov];
            dirty = touched_labs(f, i);
            if (!move_node(f, i, &a, &b)) continue;
            dirty |= touched_labs(f, i) | touched_labs(f, a);
            if (a >= 0) dirty |= 1u << lab_of(b);
        } else {
            s = open_in[rnd(f) % (unsigned)n_open];
            if (!move_input(f, s, &a)) continue;
        }
        int now_miss, now = repair_cost(f, &now_miss, dirty);
        if (now <= cost || (double)(rnd(f) % 10000) / 10000.0 < exp((cost - now) / t)) {
            cost = now;
            if (now_miss < best || (now_miss == best && now < best_cost)) {
                best = now_miss;
                best_cost = now;
                for (int k = 0; k < n_mov; k++) kept.cell[mov[k]] = f->ni[mov[k]].cell;
                for (int k = 0; k < n_open; k++) kept.pin[open_in[k]] = f->sig_pin[open_in[k]];
            }
            continue;
        }
        if (node) unmove_node(f, i, a, b);
        else unmove_input(f, s, a);
        memcpy(f->lab_miss, saved, sizeof(saved));
    }
    /* back to the best placement */
    load_placement(f, &kept);
    best = unrouted(f);
    free_placement(&kept);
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

/* a term of the literals lits[0..n): each on the line of its signal; a
 * shared expander node as the literals of its term, or as the expander
 * the LAB holds */
static int put_lits(F *f, int lab, const int *lits, int n, M7Row *row)
{
    memset(row, 0, sizeof(*row));
    row->present = 1;
    for (int k = 0; k < n; k++) {
        int s = lits[k] >> 1, neg = lits[k] & 1, j = exp_node(f, s);
        if (j >= 0) {
            int buf[M7_LINES], m = 0;
            if (term_lit(f, lits[k], buf, &m, M7_LINES, 0)) {
                for (int q = 0; q < m && row->present; q++) {
                    int x = exp_node(f, buf[q] >> 1);
                    if (x >= 0) {       /* the output of an expander its term reads */
                        int host = f->exp_host[lab * f->net->n_node + x];
                        if (host < 0) return msg(f, "%s: a shared expander its LAB does not hold", sig_name(f, buf[q] >> 1), 0);
                        row->expander |= (uint16_t)(1u << (host % 16));
                        continue;
                    }
                    int l = line_of(f, lab, buf[q] >> 1);
                    unsigned char want = buf[q] & 1 ? M7_LIT_FALSE : M7_LIT_TRUE;
                    if (l < 0) return msg(f, "%s: a signal without a PIA line", sig_name(f, buf[q] >> 1), 0);
                    if (row->lit[l] && row->lit[l] != want) row->present = 0;
                    row->lit[l] = want;
                }
            } else {
                int host = f->exp_host[lab * f->net->n_node + j];
                if (host < 0) return msg(f, "%s: a shared expander its LAB does not hold", sig_name(f, s), 0);
                row->expander |= (uint16_t)(1u << (host % 16));
            }
            if (!row->present) return 1;
            continue;
        }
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

static int put_cube(F *f, int lab, const XCover *c, int cube, M7Row *row)
{
    return put_lits(f, lab, c->lit + c->start[cube], c->start[cube + 1] - c->start[cube], row);
}

/* the cells that hold the shared expanders of each LAB: row 0 of cells
 * whose setting leaves it free, of cells that can change to such a
 * setting, of lenders whose terms their node can spare, then cells
 * that hold nothing else */
static int place_expanders(F *f)
{
    int n_node = f->net->n_node;
    for (int c = 0; c < M7_CELLS; c++) f->host_of[c] = -1;
    for (int k = 0; k < f->labs * n_node; k++) f->exp_host[k] = -1;
    for (int lab = 0; lab < f->labs; lab++) {
        if (!f->lab_xn[lab]) continue;
        int slots[16], n_slots = 0;
        for (int pass = 0; pass < 4; pass++)
            for (int c = lab * 16; c < lab * 16 + 16; c++) {
                int i = f->cell_node[c];
                const NI *ni = i >= 0 ? &f->ni[i] : NULL;
                if (pass == 0 && ni && ni->ph && ni->ph == ni->p) slots[n_slots++] = c;
                if (pass == 1 && ni && ni->ph && ni->ph != ni->p) slots[n_slots++] = c;
                if (pass == 2 && ni && ni->donors) {
                    /* the lenders hold expanders while the terms fit */
                    int own = 0;
                    for (int q = 0; q < n_slots; q++) own |= slots[q] == c;
                    int left = (own ? ni->ph->nrows : ni->p->nrows) + 5 * ni->donors - ni->k;
                    for (int d = ni->donors; d >= 1 && left > 0; d--, left--) slots[n_slots++] = c - d;
                }
                if (pass == 3 && !ni && f->cell_lend[c] < 0 && f->cell_out[c] < 0) slots[n_slots++] = c;
            }
        int used = 0;
        for (int j = 0; j < n_node; j++) {
            if (!f->lab_xcnt[lab * n_node + j]) continue;
            if (used == n_slots) {
                char name[4];
                snprintf(f->fit->message, sizeof(f->fit->message), "LAB %s: no cell is left for the shared expander of %s",
                         max7_lab_name(lab, name), sig_name(f, f->net->node[j].sig));
                return 0;
            }
            f->host_of[slots[used]] = j;
            f->exp_host[lab * n_node + j] = slots[used++];
        }
    }
    return 1;
}

static int position(F *f, int l, int src)
{
    for (int j = 0; j < f->width; j++)
        if (max7_route(f->part, l, j) == src) return j;
    return -1;
}

/* the position of line l that selects signal s, -1 */
static int line_position(F *f, int l, int s)
{
    if (s < 0) return -1;
    int j = position(f, l, source(f, s));
    if (j < 0 && pin_source(f, s)) j = position(f, l, pin_source(f, s));
    return j;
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

int max7_low_power(const M7Options *opt, const char *name)
{
    if (opt->low_all) return 1;
    if (max7_listed(opt->low, name)) return 1;
    const char *dollar = strchr(name, '$');
    if (!dollar || dollar == name) return 0;
    char base[256];
    snprintf(base, sizeof(base), "%.*s", (int)(dollar - name), name);
    return max7_listed(opt->low, base);
}

static int configure(F *f, M7Config *cfg)
{
    XNet *net = f->net;
    const max7_part_t *p = f->part;
    max7_cfg_init(cfg, p);
    cfg->jtag = (unsigned char)f->opt->jtag;
    cfg->second_inverted = f->second != 1;
    for (int lab = 0; lab < f->labs; lab++) {
        if (partners(f)) {
            if (lab >= f->labs / 2) continue;
            static Pair pr;
            route_pair(f, lab, 1, &pr, NULL, f->late ? PAIR_BUDGET : 0);
            int other = partner_lab(f, lab);
            for (int q = 0; q < M7_LINES; q++) {
                int l = paired_line[q];
                int x = f->src_line[lab * M7_LINES + q], y = f->src_line[other * M7_LINES + l];
                int xq = line_position(f, q, x), xl = line_position(f, l, x);
                int yq = line_position(f, q, y), yl = line_position(f, l, y);
                if (x >= 0 && y >= 0 && x != y && !(xq >= 0 && yl >= 0)) {
                    /* both take the other's selection */
                    cfg->line[lab][q] = yq;
                    cfg->line[other][l] = xl;
                    cfg->take[lab][q] = cfg->take[other][l] = 1;
                } else if (x >= 0 && xq < 0) {
                    /* line q takes the selection of its partner */
                    cfg->line[other][l] = xl;
                    cfg->take[lab][q] = 1;
                } else if (y >= 0 && yl < 0) {
                    cfg->line[lab][q] = yq;
                    cfg->take[other][l] = 1;
                } else {
                    cfg->line[lab][q] = xq;
                    cfg->line[other][l] = y == x ? -1 : yl;
                    if (y >= 0 && y == x) cfg->take[other][l] = 1;
                }
            }
            continue;
        }
        Need nd;
        route_lab(f, lab, 1, &nd, NULL);
        for (int l = 0; l < M7_LINES; l++) cfg->line[lab][l] = line_position(f, l, f->src_line[lab * M7_LINES + l]);
    }
    route_oe(f);
    for (int v = 0; v < f->n_oe; v++) {
        int k = f->oe_line[v];
        if (k < 0) return msg(f, "%s: no global output enable can take this signal", sig_name(f, f->oe_sig[v]), 0);
        cfg->oe[k] = oe_position(f, v, k, &f->oe_via[v]);
        cfg->oe_inv[k] = (unsigned char)f->oe_neg[v];
    }
    if (!place_expanders(f)) return 0;
    for (int i = 0; i < net->n_node; i++) {
        NI *ni = &f->ni[i];
        XNode *n = &net->node[i];
        if (!ni->live || ni->exp) continue;
        int lab = ni->lab, cell = ni->cell;
        M7Cell *mc = &cfg->cell[cell];
        const Profile *pr = f->host_of[cell] >= 0 ? ni->ph : ni->p;
        mc->mode = pr->mode;
        mc->high = n->reg && n->init && f->part->order[7] != 'S';
        mc->low = (unsigned char)max7_low_power(f->opt, sig_name(f, n->sig));
        memset(mc->row, 0, sizeof(mc->row));
        /* the sum: the cell's own rows, then the lenders' (row 0 of a
         * lender that holds a shared expander excepted) */
        int cube = 0;
        for (int r = 0; r < 5 && cube < n->sum.n; r++)
            if ((pr->rows >> r) & 1)
                if (!put_cube(f, lab, &n->sum, cube++, &mc->row[r])) return 0;
        for (int d = 1; d <= ni->donors; d++) {
            M7Cell *lc = &cfg->cell[cell - d];
            int host = f->host_of[cell - d] >= 0;
            lc->mode = donor_mode(f->part, host);
            lc->low = mc->low;      /* its terms belong to the node */
            if (!lc->mode)
                return msg(f, "%s: a cell that holds a shared expander cannot lend product terms on this die",
                           sig_name(f, n->sig), 0);
            memset(lc->row, 0, sizeof(lc->row));
            for (int r = host; r < 5 && cube < n->sum.n; r++)
                if (!put_cube(f, lab, &n->sum, cube++, &lc->row[r])) return 0;
        }
        if (cube < n->sum.n) return msg(f, "%s: product terms left over", sig_name(f, n->sig), 0);
        if (ni->xor && !put_cube(f, lab, &n->xor_pt, 0, &mc->row[1])) return 0;
        if (ni->reg) {
            if (ni->ck == CK_PT && !put_cube(f, lab, &ni->ck_pt, 0, &mc->row[3])) return 0;
            if (pr->ce && ni->ce) {
                if (!put_cube(f, lab, &ni->ce_pt, 0, &mc->row[3])) return 0;
            } else if (pr->ce) {
                memset(&mc->row[3], 0, sizeof(M7Row));
                mc->row[3].present = 1;     /* always enabled */
            }
            if (ni->ar == AR_PT && !put_cube(f, lab, &ni->ar_pt, 0, &mc->row[2])) return 0;
            if (ni->ap && !put_cube(f, lab, &ni->ap_pt, 0, &mc->row[4])) return 0;
        }
        if (ni->pin) {
            int slot = max7_pad_slot(p, cell);
            if (slot < 0) return msg(f, "%s: placed in a cell without a pin", sig_name(f, n->sig), 0);
            M7Pad *pad = &cfg->pad[slot];
            pad->oe = M7_PAD_ON;
            pad->slow = (unsigned char)(f->opt->fast ? !max7_listed(f->opt->fast, sig_name(f, n->sig))
                                                     : f->opt->slow);
            pad->drain = (unsigned char)max7_listed(f->opt->drains, sig_name(f, n->sig));
            if (ni->oe_sig >= 0)
                for (int v = 0; v < f->n_oe; v++)
                    if (f->oe_sig[v] == ni->oe_sig && f->oe_neg[v] == ni->oe_neg) pad->oe = f->oe_line[v];
        }
    }
    /* the shared expanders: the term in row 0; a cell that holds nothing
     * else gets the setting of an expander alone */
    for (int c = 0; c < (int)p->cells; c++) {
        int j = f->host_of[c];
        if (j < 0) continue;
        M7Cell *mc = &cfg->cell[c];
        if (mc->mode == M7_IDLE) {
            mc->mode = EXP_MODE;
            mc->low = (unsigned char)max7_low_power(f->opt, sig_name(f, f->net->node[j].sig));
            memset(mc->row, 0, sizeof(mc->row));
        }
        if (!put_lits(f, lab_of(c), f->ni[j].cube, f->ni[j].n_cube, &mc->row[0])) return 0;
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
    memset(fit, 0, sizeof(*fit));
    fit->split = fit->oe_buffer = fit->unfold = fit->no_exp = -1;
    fit->split_keep = 0;
    if (!strchr("SAB", part->order[7])) {
        snprintf(fit->message, sizeof(fit->message), "%s: only the S, AE and B families can be fitted",
                 part->order);
        return -1;
    }
    profiles(part);
    F f;
    memset(&f, 0, sizeof(f));
    f.net = net;
    f.part = part;
    f.opt = opt;
    f.fit = fit;
    f.labs = (int)part->cells / 16;
    f.width = (int)max7_route_width(part);
    f.enables = (int)max7_enables(part);
    f.src_lines = xalloc((M7_CELLS + SRC_PINS) * sizeof(uint64_t));
    for (int l = 0; l < M7_LINES; l++)
        for (int j = 0; j < f.width; j++) {
            int r = max7_route(part, (unsigned)l, (unsigned)j);
            if (r && r >= -M7_CELLS && r < SRC_PINS) f.src_lines[r + M7_CELLS] |= (uint64_t)1 << l;
        }
    f.rnd = 0x5eed1234u + (unsigned)opt->seed * 7919u;
    f.ni = xalloc((size_t)(net->n_node ? net->n_node : 1) * sizeof(NI));
    f.sig_pin = xalloc((size_t)net->n_sig * sizeof(int) + sizeof(int));
    f.slot_in = xalloc(M7_PADS * sizeof(int));
    f.lab_cnt = xalloc((size_t)f.labs * (size_t)net->n_sig * sizeof(int) + sizeof(int));
    f.src_line = xalloc((size_t)f.labs * M7_LINES * sizeof(int));
    f.lab_xcnt = xalloc((size_t)f.labs * (size_t)net->n_node * sizeof(int) + sizeof(int));
    f.exp_host = xalloc((size_t)f.labs * (size_t)net->n_node * sizeof(int) + sizeof(int));
    for (int c = 0; c < M7_CELLS; c++) f.host_of[c] = -1;
    for (int s = 0; s < M7_PADS; s++) f.slot_in[s] = -1;
    for (int c = 0; c < M7_CELLS; c++) f.cell_node[c] = f.cell_lend[c] = f.cell_out[c] = -1;
    max7_jtag_slots(part, f.jtag_slot);
    int result = 0;
    char *demoted = NULL;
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
        xcover_init(&ni->ce_pt);
        xcover_init(&ni->ar_pt);
        xcover_init(&ni->ap_pt);
        /* a design that numbers its nodes for their cells comes from a
         * fit (jedsim --project) whose settings it may need */
        if (opt->node_base > 0 && ni->live && !net->node[i].pad && net->sig[net->node[i].sig].number > 0)
            f.late = 1;
    }
    f.late |= opt->late;
    if (!pins(&f)) goto done;
    for (int i = 0; i < net->n_node; i++)
        if (f.ni[i].live && !settings(&f, i)) goto done;
    if (opt->node_base > 0 && !numbered_cells(&f)) goto done;
    /* the output enables */
    for (int i = 0; i < net->n_node; i++) {
        NI *ni = &f.ni[i];
        XNode *n = &net->node[i];
        if (!ni->live) continue;
        if (ni->oe_sig >= 0) {
            int v;
            for (v = 0; v < f.n_oe && !(f.oe_sig[v] == ni->oe_sig && f.oe_neg[v] == ni->oe_neg); v++) {}
            if (v == f.n_oe) {
                if (f.n_oe == f.enables) {
                    msg(&f, f.enables == 6 ? "%s: more than six different output enables"
                                           : "%s: more than ten different output enables",
                        net->sig[n->sig].name, 0);
                    goto done;
                }
                f.oe_sig[f.n_oe] = ni->oe_sig;
                f.oe_neg[f.n_oe++] = ni->oe_neg;
            }
        }
    }
    for (int v = 0; v < f.n_oe; v++) oe_alternatives(&f, v);
    /* the shared expanders, and the inputs of every node; a node that
     * reads more than a LAB can through expanders reads the widest of
     * them from a cell */
    demoted = xalloc((size_t)net->n_node + 1);
    for (int i = 0; i < net->n_node; i++) demoted[i] = opt->cells && opt->cells[i];
    for (int again = 1; again;) {
        again = 0;
        choose_expanders(&f, demoted);
        for (int i = 0; i < net->n_node && !again; i++) {
            NI *ni = &f.ni[i];
            XNode *n = &net->node[i];
            free(ni->in);
            free(ni->xin);
            ni->in = ni->xin = NULL;
            ni->n_in = ni->n_xin = 0;
            if (!ni->live) continue;
            int lits = xcover_lits(&n->sum) + xcover_lits(&n->xor_pt) + xcover_lits(&ni->ck_pt) + xcover_lits(&ni->ce_pt) +
                       xcover_lits(&ni->ar_pt) + xcover_lits(&ni->ap_pt);
            int cap = 64 + lits * M7_LINES;
            ni->in = xalloc((size_t)cap * sizeof(int));
            ni->xin = xalloc((size_t)cap * sizeof(int));
            if (ni->exp) {
                exp_in(&f, ni, i, cap, 0);
                continue;
            }
            cover_in(&f, ni, &n->sum, cap);
            if (ni->xor) cover_in(&f, ni, &n->xor_pt, cap);
            if (ni->ck == CK_PT) cover_in(&f, ni, &ni->ck_pt, cap);
            if (ni->ce) cover_in(&f, ni, &ni->ce_pt, cap);
            if (ni->ar == AR_PT) cover_in(&f, ni, &ni->ar_pt, cap);
            if (ni->ap) cover_in(&f, ni, &ni->ap_pt, cap);
            if (ni->n_in > M7_LINES) {
                int widest = -1;
                for (int k = 0; k < ni->n_xin; k++)
                    if (widest < 0 || f.ni[ni->xin[k]].n_cube > f.ni[widest].n_cube) widest = ni->xin[k];
                for (int k = 0; k < xcover_lits(&n->sum) && widest < 0; k++) {
                    int j = exp_node(&f, n->sum.lit[k] >> 1);
                    if (j >= 0) widest = j;
                }
                if (widest >= 0) {
                    demoted[widest] = 1;
                    again = 1;
                    continue;
                }
                msg(&f, "%s: reads more than the 36 signals of a LAB", net->sig[n->sig].name, 0);
                goto done;
            }
        }
    }
    if (!place_labs(&f) || !open_inputs(&f)) goto done;
    /* the search from the first placement; where it falls short (and
     * the search is not cut short), the search again after packing the
     * LABs and routing the cells within them, which keeps the better of
     * the two */
    Placement placed = {0}, searched = {0};
    save_placement(&f, &placed);
    int rep = repair(&f);
    if (rep > 0 && !opt->quick) {
        save_placement(&f, &searched);
        load_placement(&f, &placed);
        pack_labs(&f);
        route_cells(&f);
        f.in_lab = 1;
        int again = repair(&f);
        f.in_lab = 0;
        if (again) again = repair(&f);
        if (again > rep) load_placement(&f, &searched);
        rep = unrouted(&f);
    }
    free_placement(&placed);
    free_placement(&searched);
    if (rep > 0) {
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
        fit->node_exp = xalloc((size_t)(net->n_node + 1) * sizeof(int));
        fit->node_exp_labs = xalloc((size_t)(net->n_node + 1) * sizeof(unsigned));
        fit->node_low = xalloc((size_t)net->n_node + 1);
        fit->sig_pin = xalloc((size_t)(net->n_sig + 1) * sizeof(int));
        fit->cell_of_node_count = net->n_node;
        for (int i = 0; i < net->n_node; i++) {
            fit->node_cell[i] = f.ni[i].live && !f.ni[i].exp ? f.ni[i].cell : -1;
            fit->node_donors[i] = f.ni[i].donors;
            fit->node_mode[i] = f.ni[i].p ? (int)f.ni[i].p->mode : 0;
            if (result && fit->node_cell[i] >= 0) {
                fit->node_mode[i] = (int)cfg->cell[fit->node_cell[i]].mode;
                fit->node_low[i] = cfg->cell[fit->node_cell[i]].low;
            }
            if (f.ni[i].live && f.ni[i].cell >= 0) {
                fit->cells += 1 + f.ni[i].donors;
                fit->donors += f.ni[i].donors;
                fit->late_cells += f.ni[i].p && f.ni[i].p->late;
                fit->pterms += net->node[i].sum.n + f.ni[i].xor + (f.ni[i].ck == CK_PT) + f.ni[i].ce +
                               (f.ni[i].ar == AR_PT) + f.ni[i].ap;
            }
            if (f.ni[i].live && f.ni[i].exp) fit->node_exp[i] = M7_EXP_NODE | (f.ni[i].exp_pos ? M7_EXP_POS : 0);
            for (int lab = 0; lab < f.labs && result && f.ni[i].exp; lab++)
                if (f.exp_host[lab * net->n_node + i] >= 0) {
                    fit->node_exp_labs[i] |= 1u << lab;
                    fit->expanders++;
                    fit->pterms++;
                    fit->lab_exp[lab]++;
                }
        }
        for (int c = 0; c < (int)part->cells && result; c++) {
            fit->exp_cells += f.host_of[c] >= 0 && f.cell_node[c] < 0 && f.cell_lend[c] < 0;
            if (f.host_of[c] >= 0 && cfg->cell[c].low) fit->node_low[f.host_of[c]] = 1;
            fit->low_cells += cfg->cell[c].mode != M7_IDLE && cfg->cell[c].low;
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
        free(f.ni[i].xin);
        free(f.ni[i].cube);
        xcover_free(&f.ni[i].ck_pt);
        xcover_free(&f.ni[i].ce_pt);
        xcover_free(&f.ni[i].ar_pt);
        xcover_free(&f.ni[i].ap_pt);
    }
    free(f.ni);
    free(f.sig_pin);
    free(f.slot_in);
    free(f.src_lines);
    free(f.lab_cnt);
    free(f.src_line);
    free(f.lab_xcnt);
    free(f.exp_host);
    free(demoted);
    for (int v = 0; v < f.n_oe; v++) free(f.oe_alt[v]);
    return result;
}

int max7_split(XNet *net, int i, unsigned long long keep)
{
    if (i < 0 || i >= net->n_node || net->node[i].dead) return 0;
    char name[300];
    snprintf(name, sizeof(name), "%s$sum", net->sig[net->node[i].sig].name);
    if (xnet_find_sig(net, name) >= 0) return 0;
    int s = xnet_add_sig(net, name, XS_NODE);
    int k = xnet_add_node(net, s, XN_COMB);
    XNode *n = &net->node[i], *m = &net->node[k];
    if (keep) {
        /* the node keeps its first terms and the inversion or XOR term
         * of its sum, the new one sums the others */
        XCover own, rest;
        xcover_init(&own);
        xcover_init(&rest);
        for (int c = 0; c < n->sum.n; c++)
            xcover_add(c < 64 && (keep >> c & 1) ? &own : &rest, n->sum.lit + n->sum.start[c], n->sum.start[c + 1] - n->sum.start[c]);
        int lit = 2 * s;
        xcover_add(&own, &lit, 1);
        xcover_init(&m->sum);
        xcover_init(&m->xor_pt);
        xcover_copy(&m->sum, &rest);
        m->f = xcover_bdd(&rest);
        m->added = 1;
        m->keep = 1;
        xcover_copy(&n->sum, &own);
        xcover_free(&own);
        xcover_free(&rest);
        return 1;
    }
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

void max7_declared_inputs(XNet *net, const max7_part_t *p, int jtag)
{
    int slots[4];
    max7_jtag_slots(p, slots);
    for (int s = 0; s < net->n_sig; s++) {
        XSig *x = &net->sig[s];
        if (x->kind != XS_PAD_IN || !x->pin) continue;
        int read = 0;
        for (int i = 0; i < net->n_node && !read; i++) {
            const XNode *n = &net->node[i];
            read = n->f >= 2 && xbdd_depends(n->f, s);
            for (int k = 0; k < XC_COUNT && !read; k++) read = n->ctl[k] >= 2 && xbdd_depends(n->ctl[k], s);
        }
        if (read) continue;
        int pin = x->pin, cell = max7_pin_cell(p, pin), slot = cell >= 0 ? max7_pad_slot(p, cell) : -1;
        int free = max7_pin_dedicated(p, pin) >= 0 || cell >= 0;
        for (int k = 0; k < 4 && jtag && slot >= 0; k++) free &= slots[k] != slot;
        for (int t = 0; t < net->n_sig && free; t++) free = t == s || net->sig[t].pin != pin;
        if (free) continue;
        /* no longer a pin: a signal without a node, which nothing reads
         * or places */
        x->kind = XS_NODE;
        x->node = -1;
    }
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
    free(fit->node_exp);
    free(fit->node_exp_labs);
    free(fit->node_low);
    free(fit->sig_pin);
    memset(fit, 0, sizeof(*fit));
}

/* ---- the check ---- */

typedef struct {
    const sim_equations_t *e;
    const XNet *net;
    int *var;               /* per decoded signal: the netlist signal, -1 */
    XBdd *val;              /* per decoded shared expander: its value, else XBDD_NONE */
} Check;

static XBdd sum_bdd(const Check *k, const sim_eq_sum_t *s, int *bad)
{
    XBdd v = XBDD_FALSE;
    for (unsigned t = 0; t < s->nterms; t++) {
        XBdd p = XBDD_TRUE;
        for (unsigned l = 0; l < s->terms[t].nliterals; l++) {
            const sim_eq_literal_t *lit = &s->terms[t].literals[l];
            if (k->val && k->val[lit->signal] != XBDD_NONE) {
                XBdd v = k->val[lit->signal];
                p = xbdd_and(p, lit->negated ? xbdd_not(v) : v);
                continue;
            }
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
    /* The placement search may have filled the BDD manager, and then
     * every function below would come out as XBDD_FAIL and differ. The
     * check builds its functions from the covers alone. */
    xbdd_init(xbdd_node_limit());
    Check k = {&e, net, xalloc((e.nsignals + 1) * sizeof(int)), NULL};
    int ok = 1;
    /* the decoded signals as netlist signals; the pin of an output that
     * is always driven reads as its node, which the checks below replace
     * by what it repeats where the reader leaves its cell out, as on the
     * design's side */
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
    /* the shared expanders: the complement of their term */
    XBdd *val = xalloc((e.nsignals + 1) * sizeof(XBdd));
    for (unsigned i = 0; i < e.nsignals; i++) val[i] = XBDD_NONE;
    /* an expander may read other expanders of its LAB: each once those
     * it reads have their values */
    k.val = val;
    for (int round = 0, left = 1; left && ok; round++) {
        left = 0;
        int done = 0;
        for (unsigned i = 0; i < e.nsignals && ok; i++) {
            if (strncmp(e.signals[i].name, "EXP", 3) || val[i] != XBDD_NONE) continue;
            const sim_eq_equation_t *q = find_eq(&e, i, "");
            int wait = 0;
            for (unsigned g = 0; q && g < q->ngroups && !wait; g++)
                for (unsigned t = 0; t < q->group[g].nterms && !wait; t++)
                    for (unsigned l = 0; l < q->group[g].terms[t].nliterals && !wait; l++) {
                        unsigned x = q->group[g].terms[t].literals[l].signal;
                        wait = !strncmp(e.signals[x].name, "EXP", 3) && val[x] == XBDD_NONE;
                    }
            if (wait && round < 16) {
                left = 1;
                continue;
            }
            int bad = 0;
            val[i] = q ? eq_bdd(&k, q, &bad) : XBDD_TRUE;
            done = 1;
            if (bad) {
                snprintf(err, size, "shared expander %s reads a signal the design does not have", e.signals[i].name);
                ok = 0;
            }
        }
        if (left && !done) round = 16;     /* a loop of expanders: read them as they are */
    }
    /* The reader leaves out a combinational cell that only repeats a
     * signal or a constant and reads that where the cell is used; a
     * shared expander has no cell, and its readers read its term. */
    XBdd *inl = xalloc((size_t)(net->n_node + 1) * sizeof(XBdd));
    for (int n = 0; n < net->n_node; n++) {
        const XNode *nd = &net->node[n];
        int cell = fit->node_cell[n];
        inl[n] = XBDD_NONE;
        if (fit->node_exp && fit->node_exp[n]) {
            XBdd v = xcover_bdd(&nd->sum);
            inl[n] = nd->inv ? xbdd_not(v) : v;
            continue;
        }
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
        XBdd got = q ? inline_cells(net, inl, eq_bdd(&k, q, &bad)) : XBDD_FALSE;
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
                XBdd g = cq ? inline_cells(net, inl, eq_bdd(&k, cq, &bad)) : XBDD_FALSE;
                if (bad || g != w) {
                    snprintf(err, size, "%s (cell %d): its %s reads back as different logic",
                             net->sig[nd->sig].name, cell + 1, exts[c]);
                    ok = 0;
                }
            }
            const sim_eq_equation_t *ce = find_eq(&e, (unsigned)s, "ce");
            XBdd wce = ctl_bdd(&nd->c[XC_CE]);
            wce = wce == XBDD_NONE ? XBDD_TRUE : inline_cells(net, inl, wce);
            if (ok && (ce ? inline_cells(net, inl, eq_bdd(&k, ce, &bad)) : XBDD_TRUE) != wce) {
                snprintf(err, size, "%s (cell %d) reads back with another clock enable", net->sig[nd->sig].name,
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
            XBdd g = oq ? inline_cells(net, inl, eq_bdd(&k, oq, &bad)) : XBDD_TRUE;
            XBdd v = inline_cells(net, inl, xbdd_var(nd->sig));
            if (!pq || inline_cells(net, inl, eq_bdd(&k, pq, &bad)) != v || bad || g != w) {
                snprintf(err, size, "pin %d (%s) reads back as different logic", pin, net->sig[nd->sig].name);
                ok = 0;
            }
        }
    }
    free(k.var);
    free(val);
    free(inl);
    sim_equations_free(&e);
    /* a full manager makes failed functions compare equal, or differ */
    if (xbdd_full()) {
        snprintf(err, size, "the read-back check needs more BDD nodes than it may use");
        ok = 0;
    }
    return ok;
}

/* ---- the report ---- */

/* node i reads a shared expander of its LAB: its logic takes the
 * expander's delay on top of its own */
static int reads_expander(const XNet *net, const M7Fit *fit, int i)
{
    if (!fit->node_exp || fit->node_cell[i] < 0) return 0;
    int lab = fit->node_cell[i] / 16;
    const XNode *n = &net->node[i];
    const XCover *covers[XC_COUNT + 2] = {&n->sum, n->has_xor ? &n->xor_pt : NULL};
    for (int k = 0; k < XC_COUNT; k++) covers[k + 2] = n->c[k].kind == XCT_PT ? &n->c[k].pt : NULL;
    for (int q = 0; q < XC_COUNT + 2; q++)
        for (int l = 0; covers[q] && l < xcover_lits(covers[q]); l++) {
            /* the complement of the term comes from the expander, the
             * term itself from its literals */
            int lit = covers[q]->lit[l];
            const XSig *sg = &net->sig[lit >> 1];
            if (sg->kind != XS_NODE || sg->node < 0 || !fit->node_exp[sg->node] ||
                !(fit->node_exp_labs[sg->node] >> lab & 1))
                continue;
            if ((lit & 1) == !!(fit->node_exp[sg->node] & M7_EXP_POS)) return 1;
        }
    return 0;
}

void max7_fit_report(FILE *fp, const XNet *net, const M7Fit *fit, const M7Config *cfg,
                     const char *design)
{
    const max7_part_t *p = cfg->part;
    int regs = 0;
    for (int i = 0; i < net->n_node; i++) regs += fit->node_cell[i] >= 0 && net->node[i].reg;
    fprintf(fp, "max7fit fit report for %s\n\n", design);
    fprintf(fp, "Device: %s (%s), JTAG port %s", cfg->device, p->name, cfg->jtag ? "on" : "off");
    /* a user code that is not erased */
    int s_die = p->order[7] == 'S';
    unsigned long mask = s_die ? 0xFFFFul : 0xFFFFFFFFul;
    if ((cfg->usercode & mask) != mask)
        fprintf(fp, ", user code %0*lX", s_die ? 4 : 8, (unsigned long)cfg->usercode & mask);
    fputs("\n\n", fp);
    fprintf(fp, "Logic: %d macrocells, %d registers, %d product terms\n", fit->cells, regs, fit->pterms);
    fprintf(fp, "Logic cells          %d/%u (%d lending their product terms)\n", fit->cells, p->cells,
            fit->donors);
    if (fit->expanders)
        fprintf(fp, "Shared expanders     %d (%d in cells that hold nothing else)\n", fit->expanders, fit->exp_cells);
    fprintf(fp, "Global clocks        GCLK1 %s, second clock %s\n", fit->gclk1 ? "used" : "unused",
            fit->gclk2 == 1 ? "GCLK2" : fit->gclk2 == 2 ? "GCLK1 inverted" : "unused");
    fprintf(fp, "Global clear         %s\n", fit->gclr ? "used" : "unused");
    fprintf(fp, "Global enables       %d/%u\n", fit->oe_used, max7_enables(p));
    if (fit->init_high) fprintf(fp, "Power-up at 1, not 0 %s\n", fit->init_names);
    if (fit->low_cells) fprintf(fp, "Low-power cells      %d (turbo bit off)\n", fit->low_cells);
    if (fit->late_cells)
        fprintf(fp, "Later cell settings  %d (shown by fits of S, AE and B parts)\n", fit->late_cells);
    fprintf(fp, "\n");
    fprintf(fp, "LAB  cells  PIA inputs  shared expanders\n");
    for (int lab = 0; lab < fit->labs; lab++) {
        int used = 0;
        char name[4];
        for (int c = lab * 16; c < lab * 16 + 16; c++) used += cfg->cell[c].mode != M7_IDLE;
        fprintf(fp, "%-4s %5d  %5d/36   %d\n", max7_lab_name(lab, name), used, fit->inputs[lab], fit->lab_exp[lab]);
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
        if (reads_expander(net, fit, i)) fprintf(fp, ", through a shared expander");
        if (fit->node_low[i]) fprintf(fp, ", low power");
        int slot = n->pad ? max7_pad_slot(p, fit->node_cell[i]) : -1;
        if (slot >= 0 && cfg->pad[slot].slow) fprintf(fp, ", slow slew");
        fprintf(fp, "\n");
    }
    /* the nodes that are shared expanders: the LABs that hold them (a
     * reader of the term itself takes its literals) */
    for (int i = 0; i < net->n_node; i++) {
        if (!fit->node_exp || !fit->node_exp[i]) continue;
        fprintf(fp, "%-32s %4s  shared expander", net->sig[net->node[i].sig].name, "-");
        int any = 0;
        char name[4];
        for (int lab = 0; lab < fit->labs; lab++)
            if (fit->node_exp_labs[i] >> lab & 1)
                fprintf(fp, "%s%s", any++ ? ", " : " in LAB ", max7_lab_name(lab, name));
        fprintf(fp, "%s\n", any ? "" : ", its literals only");
    }
    for (int s = 0; s < net->n_sig; s++)
        if (net->sig[s].kind == XS_PAD_IN)
            fprintf(fp, "%-32s %4d  input\n", net->sig[s].name, fit->sig_pin[s]);
    max7_timing_report(fp, net, fit, cfg);
}
