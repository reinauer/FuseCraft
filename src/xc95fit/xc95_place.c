/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_place.c - place a mapped netlist on an XC9500XL device.
 *
 * 1. Pins. Locked pins take their pads; a lock on a pin that is not an
 *    I/O pin of the package is an error. The global clock, set/reset and
 *    output enable signals take the pads of their global nets; one locked
 *    on another pin, or whose global pin the package does not bond,
 *    becomes a product term of every macrocell that uses it. A signal
 *    takes one pin: used as several global nets that come from different
 *    pins, it keeps the pin it gets first and its other nets become
 *    product terms. A pin whose
 *    block cannot read the inputs of all pins locked there is split: its
 *    logic goes to a new buried node, the pin only buffers it.
 * 2. Function blocks. The nodes go to the blocks one by one, the largest
 *    first: to the block that has room (18 macrocells, 90 product terms,
 *    54 inputs, a free pad for an output pin, and an arrangement of its
 *    macrocells that gives every sum its terms) and gains the fewest new
 *    inputs, then the least crowded. Spread, they go to the block that is
 *    least used afterwards (the largest share of its macrocells, product
 *    terms or inputs), then the one that gains the fewest new inputs.
 *    Then blocks whose export chains reach farther than their functions
 *    need give a node to another block in use, or swap two, where the
 *    chains get shorter: first where no block gains an input, then where
 *    each keeps some inputs free, if that brings the farthest lender of
 *    the device nearer (balance; main.c keeps the latter only if the
 *    slowest path gets faster).
 * 3. Macrocells. In each block the pins are placed first, the functions
 *    that borrow terms where a run of free macrocells lies next to them,
 *    the rest where they fit. A macrocell's terms serve its control
 *    inputs first (term 0 the clock, 1 the output enable, 2 the reset or
 *    clock enable, 3 the set or clock enable, 4 the XOR input), then its
 *    sum; a sum with more terms takes them through the export chains,
 *    which carry terms one way around the block (alloc_block). When that
 *    falls short, macrocells of the block swap places until it fits.
 * 4. Routing. Every block input selects one of a few sources (a pad or a
 *    macrocell output); the signals a block reads are matched to its
 *    inputs. Input pins without a lock go where the matching works; when
 *    a block still lacks inputs, sources move: inputs to other pads,
 *    buried nodes to other macrocells of their block.
 *
 * When a node finds no block, the placement records it and the most terms
 * a block that could read it has free; xc95_place_split then moves that
 * many terms of its sum into a new buried node for the next attempt.
 *
 * Everything depends only on the netlist and the seed.
 */
#include "xc95_place.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PT_CAP (XC95_MCS * XC95_PTS)
#define MAX_OPT 8
#define REPAIR_STEPS 4000
#define ARRANGE_STEPS 400

typedef struct {
    int spec;               /* special terms used, bit p */
    int ce_pt3;             /* the clock enable takes term 3 */
    int k;                  /* cubes of the sum */
    int pts;                /* all terms */
    int width;              /* macrocells its terms take at least */
    int *in, n_in;          /* the signals it reads through the block inputs */
    int lock;               /* the macrocell of its pin, -1 */
    int fb;                 /* its block, -1 */
} NInfo;

typedef struct {
    XNet *net;
    const XMapStats *st;
    XPlace *pl;
    const Xc95Device *d;
    const Xc95Package *pkg;
    int n_slots, n_fbs, n_imux;
    int xc9500;             /* macrocells reach every block input */
    NInfo *ni;
    int slot_pin[XC95_SLOTS];
    unsigned char n_opt[2][XC95_SLOTS];
    unsigned char opt[2][XC95_SLOTS][MAX_OPT];
    int fb_nodes[XC95_MAX_FBS], fb_width[XC95_MAX_FBS], fb_pts[XC95_MAX_FBS];
    int fb_nin[XC95_MAX_FBS];
    char *fb_in;            /* n_fbs x n_sig: the block reads the signal */
    int unmatched[XC95_MAX_FBS];
    unsigned rng;
    int deficit;            /* terms the last allocation could not give */
    int hops;               /* the hops of its chains (see chain_hops) */
    int max_hop;            /* the farthest lender of any of its functions */
    int spread;             /* nodes to the least used blocks */
    int balance;            /* move nodes between blocks for shorter chains */
    int widen;              /* ... also where blocks gain inputs */
    char *err;
    size_t err_size;
} P;

static void *xalloc(size_t n)
{
    void *p = calloc(1, n ? n : 1);
    if (!p) {
        fprintf(stderr, "xc95fit: out of memory\n");
        exit(2);
    }
    return p;
}

static unsigned rnd(P *p)
{
    p->rng = p->rng * 1103515245u + 12345u;
    return p->rng >> 8;
}

static int popcount(int v)
{
    int n = 0;
    for (; v; v &= v - 1) n++;
    return n;
}

static int fail(P *p, int status, const char *fmt, const char *a, const char *b)
{
    snprintf(p->err, p->err_size, fmt, a, b);
    return status;
}

/* ---- the node's needs ---- */

static const XCover *special_cover(const XNode *n, int which)
{
    return which < 0 ? &n->xor_pt : &n->c[which].pt;
}

static void add_cover_inputs(const XCover *c, int *list, int *n, char *seen)
{
    for (int i = 0; i < xcover_lits(c); i++) {
        int s = c->lit[i] >> 1;
        if (!seen[s]) {
            seen[s] = 1;
            list[(*n)++] = s;
        }
    }
}

static int node_info(P *p, int i)
{
    XNode *n = &p->net->node[i];
    NInfo *ni = &p->ni[i];
    free(ni->in);
    memset(ni, 0, sizeof(*ni));
    ni->lock = -1;
    ni->fb = -1;
    if (n->dead) return 1;
    int spec = 0;
    if (n->c[XC_CLK].kind == XCT_PT) spec |= 1;
    if (n->c[XC_OE].kind == XCT_PT) spec |= 2;
    if (n->c[XC_AR].kind == XCT_PT) spec |= 4;
    if (n->c[XC_AP].kind == XCT_PT) spec |= 8;
    if (n->c[XC_CE].kind == XCT_PT) {
        if (!(spec & 4)) spec |= 4;
        else if (!(spec & 8)) {
            spec |= 8;
            ni->ce_pt3 = 1;
        } else {
            return 0;
        }
    }
    if (n->has_xor) spec |= 16;
    ni->spec = spec;
    ni->k = n->sum.n;
    ni->pts = ni->k + popcount(spec);
    int own = XC95_PTS - popcount(spec), extra = ni->k - own;
    ni->width = extra > 0 ? 1 + (extra + XC95_PTS - 1) / XC95_PTS : 1;
    int n_sig = p->net->n_sig, cnt = 0;
    char *seen = xalloc((size_t)n_sig);
    int *list = xalloc((size_t)n_sig * sizeof(int));
    add_cover_inputs(&n->sum, list, &cnt, seen);
    if (n->has_xor) add_cover_inputs(&n->xor_pt, list, &cnt, seen);
    for (int k = 0; k < XC_COUNT; k++)
        if (n->c[k].kind == XCT_PT) add_cover_inputs(&n->c[k].pt, list, &cnt, seen);
    free(seen);
    ni->in = list;
    ni->n_in = cnt;
    return 1;
}

/* ---- pins and global nets ---- */

static int pin_slot(P *p, const char *name, int pin, int *slot)
{
    char a[32];
    snprintf(a, sizeof(a), "%d", pin);
    if (pin < 1 || pin > p->pkg->n_pins)
        return fail(p, -1, "%s: pin %s is not a pin of the package", name, a);
    const Xc95Pin *q = &p->pkg->pins[pin - 1];
    if (q->kind == XC95_PAD_NC)
        return fail(p, -1, "%s: pin %s is not connected in the package", name, a);
    if (q->kind != XC95_PAD_IOB || q->mc < 0)
        return fail(p, -1, "%s: pin %s is not an I/O pin", name, a);
    *slot = q->mc;
    return 1;
}

static int take_pad(P *p, int slot, int sig)
{
    XSlot *s = &p->pl->slot[slot];
    if (s->pad_sig >= 0 && s->pad_sig != sig) {
        char a[32];
        snprintf(a, sizeof(a), "%d", p->slot_pin[slot]);
        snprintf(p->err, p->err_size, "%s and %s are both locked to pin %s",
                 p->net->sig[s->pad_sig].name, p->net->sig[sig].name, a);
        return -1;
    }
    s->pad_sig = sig;
    return 1;
}

/* A global net becomes a product term in every macrocell that uses it. */
static int demote(P *p, int sig, int ctl_a, int ctl_b, int lit_neg)
{
    XNet *net = p->net;
    for (int i = 0; i < net->n_node; i++) {
        XNode *n = &net->node[i];
        if (n->dead) continue;
        for (int k = 0; k < XC_COUNT; k++) {
            if ((k != ctl_a && k != ctl_b) || n->c[k].kind != XCT_GLOBAL || n->c[k].sig != sig)
                continue;
            int lit = 2 * sig + (lit_neg >= 0 ? lit_neg : 0);
            xcover_clear(&n->c[k].pt);
            xcover_add(&n->c[k].pt, &lit, 1);
            n->c[k].kind = XCT_PT;
            if (lit_neg >= 0) n->c[k].inv = 0;
        }
    }
    p->pl->demoted++;
    return 1;
}

static int global_ok(P *p, int sig, int pin, int slot)
{
    if (!pin) return 0;
    if (p->net->sig[sig].pin && p->net->sig[sig].pin != pin) return 0;
    /* a signal that already has its pin (another global net, a lock)
     * keeps it */
    if (p->pl->sig_slot[sig] >= 0 && p->pl->sig_slot[sig] != slot) return 0;
    const XSlot *s = &p->pl->slot[slot];
    return s->pad_sig < 0 || s->pad_sig == sig;
}

/* Does a node still use the signal as the global net of control a or b? */
static int global_used(P *p, int sig, int a, int b)
{
    for (int i = 0; i < p->net->n_node; i++) {
        const XNode *n = &p->net->node[i];
        if (n->dead) continue;
        if ((n->c[a].kind == XCT_GLOBAL && n->c[a].sig == sig) ||
            (n->c[b].kind == XCT_GLOBAL && n->c[b].sig == sig))
            return 1;
    }
    return 0;
}

/* ---- XC9500: global nets with their polarity ---- */

/* A global net of one polarity becomes a product term. */
static void demote_pol(P *p, int sig, int ctl, int inv)
{
    XNet *net = p->net;
    for (int i = 0; i < net->n_node; i++) {
        XNode *n = &net->node[i];
        if (n->dead || n->c[ctl].kind != XCT_GLOBAL || n->c[ctl].sig != sig || n->c[ctl].inv != inv)
            continue;
        int lit = 2 * sig + inv;
        xcover_clear(&n->c[ctl].pt);
        xcover_add(&n->c[ctl].pt, &lit, 1);
        n->c[ctl].kind = XCT_PT;
        n->c[ctl].inv = 0;
    }
    p->pl->demoted++;
}

static int global_used_pol(P *p, int sig, int ctl, int inv)
{
    for (int i = 0; i < p->net->n_node; i++) {
        const XNode *n = &p->net->node[i];
        if (!n->dead && n->c[ctl].kind == XCT_GLOBAL && n->c[ctl].sig == sig && n->c[ctl].inv == inv)
            return 1;
    }
    return 0;
}

/* The nets (signal and polarity) on the block clocks or output enables:
 * each signal on a global pin, each net on a multiplexer that can select
 * that pin. */
typedef struct {
    P *p;
    int n, sig[4], inv[4];      /* the nets */
    int n_pins, n_mux;
    const int *pin, *pin_mc;    /* package pin and macrocell of each global pin */
    const Xc95Field *mux;       /* the multiplexers */
    int first_value;            /* XC95_V_GCLK0 or XC95_V_GOE0 */
    int pin_of[4], mux_of[4];   /* the result per net */
    int pin_sig[4], mux_net[4];
} GNets;

static int gnets_try(GNets *g, int i)
{
    if (i == g->n) return 1;
    int s = g->sig[i];
    for (int k = 0; k < g->n_pins; k++) {
        int same = g->pin_sig[k] == s;
        if (!same) {
            int earlier = 0;
            for (int x = 0; x < i; x++) earlier |= g->sig[x] == s;
            if (earlier || g->pin_sig[k] >= 0 || !global_ok(g->p, s, g->pin[k], g->pin_mc[k]))
                continue;
        }
        for (int j = 0; j < g->n_mux; j++) {
            if (g->mux_net[j] >= 0 || xc95_field_choice(&g->mux[j], g->first_value + k) < 0) continue;
            if (!same) g->pin_sig[k] = s;
            g->mux_net[j] = i;
            g->pin_of[i] = k;
            g->mux_of[i] = j;
            if (gnets_try(g, i + 1)) return 1;
            g->mux_net[j] = -1;
            if (!same) g->pin_sig[k] = -1;
        }
    }
    return 0;
}

/* Place the nets, dropping the last ones until the rest fit; returns
 * how many are placed. */
static int gnets_place(GNets *g)
{
    int want = g->n;
    for (; g->n >= 0; g->n--) {
        for (int k = 0; k < 4; k++) g->pin_sig[k] = g->mux_net[k] = -1;
        if (gnets_try(g, 0)) break;
    }
    int placed = g->n;
    g->n = want;
    return placed;
}

static void globals_xc9500(P *p)
{
    XPlace *pl = p->pl;
    const XMapStats *st = p->st;
    const Xc95GlobalLayout *gl = &p->d->family->global;
    for (int g = 0; g < 2; g++) {
        int ctl = g ? XC_OE : XC_CLK;
        GNets z;
        memset(&z, 0, sizeof(z));
        z.p = p;
        int n_src = g ? st->n_gts : st->n_gck;
        for (int i = 0; i < n_src; i++) {
            int s = g ? st->gts[i] : st->gck[i], inv = g ? st->gts_inv[i] : st->gck_inv[i];
            if (!global_used_pol(p, s, ctl, inv)) continue;
            z.sig[z.n] = s;
            z.inv[z.n++] = inv;
        }
        z.n_pins = g ? p->d->n_goe : 3;
        z.pin = g ? p->pkg->goe : p->pkg->gclk;
        z.pin_mc = g ? p->d->goe_mc : p->d->gclk_mc;
        z.mux = g ? gl->foe_mux : gl->fclk_mux;
        z.n_mux = g ? p->d->n_goe : 3;
        z.first_value = g ? XC95_V_GOE0 : XC95_V_GCLK0;
        int placed = gnets_place(&z);
        for (int i = 0; i < z.n; i++) {
            if (i >= placed) {
                demote_pol(p, z.sig[i], ctl, z.inv[i]);
                continue;
            }
            int k = z.pin_of[i], j = z.mux_of[i], s = z.sig[i];
            int *sigs = g ? pl->gts_sig : pl->gck_sig;
            sigs[k] = s;
            pl->sig_slot[s] = z.pin_mc[k];
            pl->slot[z.pin_mc[k]].pad_sig = s;
            if (g) {
                pl->foe_goe[j] = k;
                pl->foe_inv[j] = z.inv[i];
            } else {
                pl->fclk_gck[j] = k;
                pl->fclk_inv[j] = z.inv[i];
            }
        }
    }
}

static void globals(P *p)
{
    XPlace *pl = p->pl;
    const XMapStats *st = p->st;
    for (int i = 0; i < st->n_gck && !p->xc9500; i++) {
        int s = st->gck[i], k;
        if (!global_used(p, s, XC_CLK, XC_CLK)) continue;
        for (k = 0; k < 3; k++)
            if (pl->gck_sig[k] < 0 && global_ok(p, s, p->pkg->gclk[k], p->d->gclk_mc[k])) break;
        if (k == 3) {
            demote(p, s, XC_CLK, XC_CLK, -1);
            continue;
        }
        pl->gck_sig[k] = s;
        pl->sig_slot[s] = p->d->gclk_mc[k];
        pl->slot[p->d->gclk_mc[k]].pad_sig = s;
    }
    if (st->gsr >= 0 && global_used(p, st->gsr, XC_AR, XC_AP)) {
        int s = st->gsr;
        if (global_ok(p, s, p->pkg->gsr, p->d->gsr_mc)) {
            pl->gsr_sig = s;
            pl->gsr_inv = st->gsr_inv;
            pl->sig_slot[s] = p->d->gsr_mc;
            pl->slot[p->d->gsr_mc].pad_sig = s;
        } else {
            demote(p, s, XC_AR, XC_AP, st->gsr_inv);
        }
    }
    if (p->xc9500) {
        globals_xc9500(p);
        return;
    }
    for (int i = 0; i < st->n_gts; i++) {
        int s = st->gts[i], k;
        if (!global_used(p, s, XC_OE, XC_OE)) continue;
        for (k = 0; k < p->d->n_goe; k++)
            if (pl->gts_sig[k] < 0 && global_ok(p, s, p->pkg->goe[k], p->d->goe_mc[k])) break;
        if (k == p->d->n_goe) {
            demote(p, s, XC_OE, XC_OE, -1);
            continue;
        }
        pl->gts_sig[k] = s;
        pl->sig_slot[s] = p->d->goe_mc[k];
        pl->slot[p->d->goe_mc[k]].pad_sig = s;
    }
}

/* ---- pins whose block cannot read all their inputs ---- */

/* Move the logic of pad node i into a new buried node; the pad's
 * macrocell only buffers it. */
static void buffer_node(XNet *net, int i)
{
    char name[300];
    snprintf(name, sizeof(name), "%s_BUF", net->sig[net->node[i].sig].name);
    while (xnet_find_sig(net, name) >= 0) strncat(name, "_", sizeof(name) - strlen(name) - 1);
    int s = xnet_add_sig(net, name, XS_NODE);
    int b = xnet_add_node(net, s, net->node[i].kind);
    XNode *n = &net->node[i], *m = &net->node[b];
    *m = *n;                    /* the covers move over */
    m->sig = s;
    m->pad = 0;
    m->added = 1;
    m->absorbed = m->absorbed_by = 0;
    xcover_init(&m->c[XC_OE].pt);
    m->c[XC_OE].kind = XCT_NONE;
    m->c[XC_OE].inv = 0;
    m->ctl[XC_OE] = XBDD_NONE;
    net->sig[s].fanout = 1;
    XCtl oe = n->c[XC_OE];
    xcover_init(&n->sum);
    xcover_init(&n->xor_pt);
    for (int k = 0; k < XC_COUNT; k++) {
        xcover_init(&n->c[k].pt);
        n->c[k].kind = XCT_NONE;
        n->c[k].inv = 0;
    }
    n->c[XC_OE] = oe;
    int lit = 2 * s;
    xcover_add(&n->sum, &lit, 1);
    n->reg = 0;
    n->inv = 0;
    n->has_xor = 0;
    n->init = 0;
}

/* inputs of the locked pad nodes of a block */
static int locked_inputs(P *p, int fb, char *seen, int *list, int *widest)
{
    XNet *net = p->net;
    int n = 0, best = 0;
    *widest = -1;
    for (int i = 0; i < net->n_node; i++) {
        XNode *x = &net->node[i];
        int slot;
        if (x->dead || !x->pad || !net->sig[x->sig].pin) continue;
        if (pin_slot(p, "", net->sig[x->sig].pin, &slot) <= 0 || slot / XC95_MCS != fb) continue;
        int cnt = 0, before = n;
        add_cover_inputs(&x->sum, list, &n, seen);
        if (x->has_xor) add_cover_inputs(&x->xor_pt, list, &n, seen);
        for (int k = 0; k < XC_COUNT; k++)
            if (x->c[k].kind == XCT_PT) add_cover_inputs(&x->c[k].pt, list, &n, seen);
        cnt = n - before + xcover_lits(&x->sum);
        if (xcover_lits(&x->sum) > 1 && cnt > best) {
            best = cnt;
            *widest = i;
        }
    }
    for (int k = 0; k < n; k++) seen[list[k]] = 0;
    return n;
}

static void split_locked(P *p)
{
    XNet *net = p->net;
    for (int fb = 0; fb < p->n_fbs; fb++) {
        for (;;) {
            char *seen = xalloc((size_t)net->n_sig);
            int *list = xalloc((size_t)net->n_sig * sizeof(int)), widest;
            int n = locked_inputs(p, fb, seen, list, &widest);
            free(seen);
            free(list);
            if (n <= p->n_imux - 4 || widest < 0) break;
            buffer_node(net, widest);
            p->pl->split++;
        }
    }
}

/* ---- function blocks ---- */

static int fb_new_inputs(P *p, int fb, const NInfo *ni)
{
    const char *in = p->fb_in + (size_t)fb * p->net->n_sig;
    int n = 0;
    for (int i = 0; i < ni->n_in; i++) n += !in[ni->in[i]];
    return n;
}

static int fb_free_pads(P *p, int fb)
{
    int n = 0;
    for (int j = 0; j < XC95_MCS; j++) {
        const XSlot *s = &p->pl->slot[fb * XC95_MCS + j];
        n += p->slot_pin[fb * XC95_MCS + j] && s->pad_sig < 0;
    }
    return n;
}

static void fb_add(P *p, int fb, int i)
{
    NInfo *ni = &p->ni[i];
    char *in = p->fb_in + (size_t)fb * p->net->n_sig;
    ni->fb = fb;
    p->fb_nodes[fb]++;
    p->fb_width[fb] += ni->width;
    p->fb_pts[fb] += ni->pts;
    for (int k = 0; k < ni->n_in; k++)
        if (!in[ni->in[k]]) {
            in[ni->in[k]] = 1;
            p->fb_nin[fb]++;
        }
}

typedef struct {
    int node, key1, key2, key3;
} Order;

static int arrange_block(P *p, int fb);

/* Take the nodes out of the macrocells of a block. */
static void clear_block(P *p, int fb)
{
    for (int j = 0; j < XC95_MCS; j++) {
        XSlot *s = &p->pl->slot[fb * XC95_MCS + j];
        if (s->node >= 0) {
            p->pl->node_slot[s->node] = -1;
            if (p->net->node[s->node].pad) s->pad_sig = -1;
        }
        s->node = -1;
        for (int t = 0; t < XC95_PTS; t++) s->use[t] = XT_NONE;
    }
}

static void fb_remove(P *p, int fb, int i)
{
    NInfo *ni = &p->ni[i];
    ni->fb = -1;
    p->fb_nodes[fb]--;
    p->fb_width[fb] -= ni->width;
    p->fb_pts[fb] -= ni->pts;
    /* the inputs again from the nodes that stay */
    char *in = p->fb_in + (size_t)fb * p->net->n_sig;
    memset(in, 0, (size_t)p->net->n_sig);
    p->fb_nin[fb] = 0;
    for (int k = 0; k < p->net->n_node; k++) {
        if (p->ni[k].fb != fb) continue;
        for (int l = 0; l < p->ni[k].n_in; l++)
            if (!in[p->ni[k].in[l]]) {
                in[p->ni[k].in[l]] = 1;
                p->fb_nin[fb]++;
            }
    }
}

static int order_cmp(const void *a, const void *b)
{
    const Order *x = a, *y = b;
    if (x->key1 != y->key1) return y->key1 - x->key1;
    if (x->key2 != y->key2) return y->key2 - x->key2;
    if (x->key3 != y->key3) return y->key3 - x->key3;
    return x->node - y->node;
}

static int partition(P *p, int seed)
{
    XNet *net = p->net;
    int n = 0;
    Order *ord = xalloc((size_t)net->n_node * sizeof(Order));
    for (int i = 0; i < net->n_node; i++) {
        if (net->node[i].dead) continue;
        NInfo *ni = &p->ni[i];
        if (ni->lock >= 0) {
            fb_add(p, ni->lock / XC95_MCS, i);
            continue;
        }
        Order o = { i, ni->width, ni->n_in, net->node[i].pad };
        if (seed % 4 == 1) o = (Order){ i, ni->n_in, ni->width, 0 };
        else if (seed % 4 == 2) o = (Order){ i, net->node[i].pad, ni->width, ni->n_in };
        else if (seed % 4 == 3) o = (Order){ i, ni->width, (int)(rnd(p) & 1023), 0 };
        ord[n++] = o;
    }
    qsort(ord, (size_t)n, sizeof(Order), order_cmp);
    for (int fb = 0; fb < p->n_fbs; fb++)
        if (p->fb_nodes[fb] && !arrange_block(p, fb)) {
            free(ord);
            char a[32];
            snprintf(a, sizeof(a), "%d", fb + 1);
            return fail(p, 0, "the pins locked in function block %s do not fit its macrocells%s", a, "");
        }
    for (int o = 0; o < n; o++) {
        int i = ord[o].node;
        NInfo *ni = &p->ni[i];
        int pad = net->node[i].pad, best = -1, cost_of[XC95_MAX_FBS];
        for (int fb = 0; fb < p->n_fbs; fb++) {
            cost_of[fb] = -1;
            if (p->fb_nodes[fb] >= XC95_MCS ||
                p->fb_pts[fb] + ni->pts > PT_CAP)
                continue;
            if (pad && fb_free_pads(p, fb) <= 0) continue;
            int add = fb_new_inputs(p, fb, ni), total = p->fb_nin[fb] + add;
            if (total > p->n_imux) continue;
            if (p->spread) {
                /* the largest share of the block in use afterwards, per mille */
                int mcs = (p->fb_width[fb] + ni->width) * 1000 / XC95_MCS;
                int pts = (p->fb_pts[fb] + ni->pts) * 1000 / PT_CAP;
                int ins = total * 1000 / p->n_imux;
                int load = mcs > pts ? mcs : pts;
                cost_of[fb] = (load > ins ? load : ins) * 64 + add;
                continue;
            }
            int crowd = total > 30 ? (total - 30) * 8 : 0;
            cost_of[fb] = add * 16 + crowd + p->fb_width[fb];
        }
        /* the cheapest block whose macrocells take it */
        for (;;) {
            int fb = -1;
            for (int b = 0; b < p->n_fbs; b++)
                if (cost_of[b] >= 0 && (fb < 0 || cost_of[b] < cost_of[fb])) fb = b;
            if (fb < 0) break;
            cost_of[fb] = -1;
            XSlot saved[XC95_MCS];
            memcpy(saved, &p->pl->slot[fb * XC95_MCS], sizeof(saved));
            fb_add(p, fb, i);
            clear_block(p, fb);
            if (arrange_block(p, fb)) {
                best = fb;
                break;
            }
            /* back to the arrangement without it */
            fb_remove(p, fb, i);
            clear_block(p, fb);
            memcpy(&p->pl->slot[fb * XC95_MCS], saved, sizeof(saved));
            for (int j = 0; j < XC95_MCS; j++)
                if (saved[j].node >= 0) p->pl->node_slot[saved[j].node] = fb * XC95_MCS + j;
        }
        if (best < 0) {
            /* the most terms a block with room for its inputs has free,
             * if the device has a macrocell and a term to spare */
            int nodes = 0, pts = 0;
            for (int k = 0; k < net->n_node; k++)
                if (!net->node[k].dead) {
                    nodes++;
                    pts += p->ni[k].pts;
                }
            if (nodes < p->n_slots && pts < p->n_fbs * PT_CAP) p->pl->fail_node = i;
            for (int fb = 0; fb < p->n_fbs && p->pl->fail_node >= 0; fb++) {
                int room = PT_CAP - p->fb_pts[fb];
                if (p->fb_nodes[fb] < XC95_MCS && p->fb_nin[fb] + fb_new_inputs(p, fb, ni) <= p->n_imux &&
                    room > p->pl->fail_room)
                    p->pl->fail_room = room;
            }
            free(ord);
            return fail(p, 0, "%s does not fit in any function block%s",
                        net->sig[net->node[i].sig].name, "");
        }
    }
    free(ord);
    return 1;
}

/* ---- macrocells and product terms ---- */

static int own_capacity(const NInfo *ni)
{
    return XC95_PTS - popcount(ni->spec);
}

/* Spread the terms of every macrocell of the block.
 *
 * A macrocell whose function needs more terms than it has takes them
 * from the macrocells next to it, on one side or on both: the chain from
 * below ends in its upward import, the chain from above in its downward
 * import, and every macrocell on a chain passes on what reaches it and
 * adds its spare terms.  A macrocell sends its chain one way only, so
 * the run of macrocells between two such consumers is split: the lower
 * part lends to the consumer below, the upper part to the one above.
 * The splits are chosen so that the consumers reach their terms in the
 * fewest hops (the sum over the consumers of the farthest lender).
 *
 * When no split gives every function its terms, the terms flow in one
 * direction around the block instead: a macrocell passes on what reaches
 * it and adds its spare terms, or, if its function needs more terms
 * than it has, takes in everything that reaches it (at most the cubes it
 * lacks plus the ones it would rather give its own terms to) and sends
 * its own spare terms on.  One flow up or down the ring, started after
 * each macrocell that needs terms, is tried until one gives every
 * function its terms; p->deficit is the fewest terms still missing. */
typedef struct {
    int need[XC95_MCS], k[XC95_MCS], spare[XC95_MCS];
    int f[XC95_MCS], give[XC95_MCS], to[XC95_MCS], on_path[XC95_MCS];
} Flow;

/* the chains of a block, by macrocell */
typedef struct {
    int f_up[XC95_MCS], f_down[XC95_MCS];   /* terms taken from below, from above */
    int give[XC95_MCS], to[XC95_MCS];       /* terms lent, and to which macrocell */
    unsigned char chained[XC95_MCS], down[XC95_MCS];
} Chains;

#define FAR (XC95_MCS * XC95_MCS)

typedef struct {
    const Flow *w;
    int n, cons[XC95_MCS], len[XC95_MCS];
} Near;

/* macrocell t of gap g, the run of macrocells above consumer g */
static int gap_mc(const Near *z, int g, int t)
{
    return (z->cons[g] + 1 + t) % XC95_MCS;
}

/* Hops consumer i needs when the gap below it gives the consumer below
 * its first sb macrocells and the gap above gives it its first sa. */
static int near_hops(const Near *z, int i, int sb, int sa)
{
    int below = (i + z->n - 1) % z->n, nb = z->len[below] - sb, have = 0;
    int need = z->w->need[z->cons[i]];
    for (int h = 1; h < XC95_MCS; h++) {
        if (h <= sa) have += z->w->spare[gap_mc(z, i, h - 1)];
        if (h <= nb) have += z->w->spare[gap_mc(z, below, z->len[below] - h)];
        if (have >= need) return h;
        if (h >= sa && h >= nb) break;
    }
    return FAR;
}

static int near_try(const Flow *w, Chains *c)
{
    Near z;
    z.w = w;
    z.n = 0;
    memset(c, 0, sizeof(*c));
    for (int j = 0; j < XC95_MCS; j++) {
        c->to[j] = -1;
        if (w->need[j] > 0) z.cons[z.n++] = j;
    }
    if (!z.n) return 0;
    for (int g = 0; g < z.n; g++)
        z.len[g] = (z.cons[(g + 1) % z.n] - z.cons[g] - 1 + XC95_MCS) % XC95_MCS;
    if (z.n == 1) z.len[0] = XC95_MCS - 1;
    /* split[g]: the first split[g] macrocells of gap g lend to consumer g,
     * the rest to consumer g + 1; dp over the consumers for every split
     * of the last gap */
    int best = FAR, split[XC95_MCS];
    int last = z.n - 1;
    for (int sl = 0; sl <= z.len[last]; sl++) {
        if (z.n == 1) {
            int h = near_hops(&z, 0, sl, sl);
            if (h < best) {
                best = h;
                split[0] = sl;
            }
            continue;
        }
        int cost[XC95_MCS][XC95_MCS], from[XC95_MCS][XC95_MCS];
        for (int i = 0; i < last; i++)
            for (int s = 0; s <= z.len[i]; s++) {
                cost[i][s] = FAR;
                from[i][s] = 0;
                int lo = i ? 0 : sl, hi = i ? z.len[i - 1] : sl;
                for (int sb = lo; sb <= hi; sb++) {
                    int prev = i ? cost[i - 1][sb] : 0;
                    if (prev >= FAR) continue;
                    int h = near_hops(&z, i, sb, s);
                    if (h < FAR && prev + h < cost[i][s]) {
                        cost[i][s] = prev + h;
                        from[i][s] = sb;
                    }
                }
            }
        for (int sb = 0; sb <= z.len[last - 1]; sb++) {
            if (cost[last - 1][sb] >= FAR) continue;
            int h = near_hops(&z, last, sb, sl);
            if (h >= FAR || cost[last - 1][sb] + h >= best) continue;
            best = cost[last - 1][sb] + h;
            split[last] = sl;
            split[last - 1] = sb;
            for (int i = last - 1; i > 0; i--) split[i - 1] = from[i][split[i]];
        }
    }
    if (best >= FAR) return -1;
    /* the lenders, nearest first, alternately above and below */
    for (int i = 0; i < z.n; i++) {
        int j = z.cons[i], below = (i + z.n - 1) % z.n;
        int sa = split[i], nb = z.len[below] - split[below], left = w->need[j];
        int far_up = 0, far_down = 0;
        for (int h = 1; left > 0 && h < XC95_MCS; h++)
            for (int side = 0; side < 2 && left > 0; side++) {
                int m;
                if (side == 0 && h <= sa) m = gap_mc(&z, i, h - 1);
                else if (side == 1 && h <= nb) m = gap_mc(&z, below, z.len[below] - h);
                else continue;
                int g = w->spare[m] < left ? w->spare[m] : left;
                if (!g) continue;
                c->give[m] = g;
                c->to[m] = j;
                left -= g;
                if (side) {
                    c->f_up[j] += g;
                    far_down = h;
                } else {
                    c->f_down[j] += g;
                    far_up = h;
                }
            }
        if (left > 0) return -1;
        for (int h = 1; h <= far_up; h++) {
            int m = (j + h) % XC95_MCS;
            c->chained[m] = 1;
            c->down[m] = 1;
        }
        for (int h = 1; h <= far_down; h++) c->chained[(j - h + XC95_MCS) % XC95_MCS] = 1;
    }
    return best;
}

static int flow_try(Flow *w, int start)
{
    int deficit = 0, seg[XC95_MCS], ns = 0, give_cap[XC95_MCS];
    for (int j = 0; j < XC95_MCS; j++) {
        w->f[j] = w->give[j] = w->on_path[j] = 0;
        w->to[j] = -1;
    }
    for (int step = 0; step < XC95_MCS; step++) {
        int j = (start + step) % XC95_MCS;
        if (w->need[j] <= 0) {
            seg[ns] = j;
            give_cap[ns++] = w->spare[j];
            continue;
        }
        int avail = 0;
        for (int a = 0; a < ns; a++) avail += give_cap[a];
        int f = avail < w->k[j] ? avail : w->k[j];
        if (f < w->need[j]) {
            deficit += w->need[j] - f;
            f = 0;          /* no import: the segment passes on unused */
        }
        w->f[j] = f;
        /* the nearest give first */
        int left = f, far = -1;
        for (int a = ns - 1; a >= 0 && left; a--) {
            int g = give_cap[a] < left ? give_cap[a] : left;
            if (!g) continue;
            w->give[seg[a]] = g;
            w->to[seg[a]] = j;
            left -= g;
            far = a;
        }
        for (int a = far < 0 ? ns : far; a < ns; a++) w->on_path[seg[a]] = 1;
        ns = 0;
        seg[ns] = j;            /* its own spare terms go on */
        give_cap[ns++] = f ? f - w->need[j] : 0;
    }
    return deficit;
}

/* the sum over the consumers of the hops to their farthest lender */
static int chain_hops(const Chains *c)
{
    int far[XC95_MCS] = { 0 }, total = 0;
    for (int m = 0; m < XC95_MCS; m++) {
        if (c->to[m] < 0 || !c->give[m]) continue;
        int h = c->down[m] ? (m - c->to[m] + XC95_MCS) % XC95_MCS : (c->to[m] - m + XC95_MCS) % XC95_MCS;
        if (h > far[c->to[m]]) far[c->to[m]] = h;
    }
    for (int j = 0; j < XC95_MCS; j++) total += far[j];
    return total;
}

/* the farthest lender of any consumer */
static int chain_max(const Chains *c)
{
    int far = 0;
    for (int m = 0; m < XC95_MCS; m++) {
        if (c->to[m] < 0 || !c->give[m]) continue;
        int h = c->down[m] ? (m - c->to[m] + XC95_MCS) % XC95_MCS : (c->to[m] - m + XC95_MCS) % XC95_MCS;
        if (h > far) far = h;
    }
    return far;
}

/* the best one-way flow, as chains; the fewest terms missing */
static int flow_chains(Flow *w, int n_cons, Chains *c)
{
    int best = -1, best_dir = 0, best_start = 0;
    Flow mirror, *use = w;
    for (int j = 0; j < XC95_MCS; j++) {
        int m = XC95_MCS - 1 - j;
        mirror.need[m] = w->need[j];
        mirror.k[m] = w->k[j];
        mirror.spare[m] = w->spare[j];
    }
    /* up (0) or down (1) the block, from each start */
    for (int dir = 0; dir < 2 && best != 0; dir++) {
        Flow *x = dir ? &mirror : w;
        for (int st = 0; st < XC95_MCS && best != 0; st++) {
            int prev = (st + XC95_MCS - 1) % XC95_MCS;
            if (n_cons && x->need[prev] <= 0) continue;
            if (!n_cons && st) break;
            int d = flow_try(x, st);
            if (best < 0 || d < best) {
                best = d;
                best_dir = dir;
                best_start = st;
            }
        }
    }
    if (best) return best;
    if (n_cons) {
        use = best_dir ? &mirror : w;
        flow_try(use, best_start);
    }
    /* back to macrocell numbers */
    memset(c, 0, sizeof(*c));
    for (int j = 0; j < XC95_MCS; j++) {
        int m = best_dir ? XC95_MCS - 1 - j : j;
        int f = n_cons ? use->f[m] : 0, t = n_cons ? use->to[m] : -1;
        if (best_dir) c->f_down[j] = f;
        else c->f_up[j] = f;
        c->give[j] = n_cons ? use->give[m] : 0;
        c->to[j] = t < 0 ? -1 : best_dir ? XC95_MCS - 1 - t : t;
        if ((n_cons && use->on_path[m]) || c->give[j]) {
            c->chained[j] = 1;
            c->down[j] = (unsigned char)best_dir;
        }
    }
    return 0;
}

static int alloc_block(P *p, int fb)
{
    XPlace *pl = p->pl;
    XNet *net = p->net;
    int base = fb * XC95_MCS;
    Flow w;
    Chains c;
    int own_use[XC95_MCS], n_cons = 0;
    for (int j = 0; j < XC95_MCS; j++) {
        XSlot *s = &pl->slot[base + j];
        for (int t = 0; t < XC95_PTS; t++) {
            s->use[t] = XT_NONE;
            s->term_node[t] = -1;
            s->term_cube[t] = 0;
        }
        s->up_sum = s->down_sum = s->dir_down = s->chained = s->ce_pt3 = 0;
        if (s->node < 0) {
            w.need[j] = w.k[j] = 0;
            w.spare[j] = XC95_PTS;
            continue;
        }
        const NInfo *ni = &p->ni[s->node];
        w.k[j] = ni->k;
        w.need[j] = ni->k - own_capacity(ni);
        w.spare[j] = w.need[j] < 0 ? -w.need[j] : 0;
        n_cons += w.need[j] > 0;
    }
    p->deficit = 0;
    p->hops = near_try(&w, &c);
    if (p->hops < 0) {
        p->deficit = flow_chains(&w, n_cons, &c);
        if (p->deficit) return 0;
        p->hops = chain_hops(&c);
    }
    p->max_hop = chain_max(&c);
    for (int j = 0; j < XC95_MCS; j++) {
        XSlot *s = &pl->slot[base + j];
        own_use[j] = s->node >= 0 ? w.k[j] - c.f_up[j] - c.f_down[j] : 0;
        s->up_sum = c.f_up[j] > 0;
        s->down_sum = c.f_down[j] > 0;
        s->chained = c.chained[j];
        s->dir_down = c.down[j];
    }
    /* the terms: controls, the own sum, then the exported cubes */
    int next_cube[XC95_MCS];
    for (int j = 0; j < XC95_MCS; j++) {
        XSlot *s = &pl->slot[base + j];
        next_cube[j] = 0;
        if (s->node < 0) continue;
        const NInfo *ni = &p->ni[s->node];
        s->ce_pt3 = (unsigned char)ni->ce_pt3;
        for (int t = 0; t < XC95_PTS; t++) {
            if (!(ni->spec >> t & 1)) continue;
            s->use[t] = XT_SPECIAL;
            s->term_node[t] = s->node;
            s->term_cube[t] = t == 0 ? XC_CLK : t == 1 ? XC_OE :
                              t == 2 ? (net->node[s->node].c[XC_CE].kind == XCT_PT && !ni->ce_pt3 ?
                                        XC_CE : XC_AR) :
                              t == 3 ? (ni->ce_pt3 ? XC_CE : XC_AP) : -1;
        }
        for (int t = 0; t < XC95_PTS && next_cube[j] < own_use[j]; t++) {
            if (s->use[t] != XT_NONE) continue;
            s->use[t] = XT_SUM;
            s->term_node[t] = s->node;
            s->term_cube[t] = next_cube[j]++;
        }
    }
    for (int j = 0; j < XC95_MCS; j++) {
        if (c.to[j] < 0 || !c.give[j]) continue;
        XSlot *s = &pl->slot[base + j];
        int cj = c.to[j], n = pl->slot[base + cj].node, left = c.give[j];
        for (int t = 0; t < XC95_PTS && left; t++) {
            if (s->use[t] != XT_NONE) continue;
            s->use[t] = XT_EXPORT;
            s->term_node[t] = n;
            s->term_cube[t] = next_cube[cj]++;
            left--;
        }
        if (left) return 0;
    }
    for (int j = 0; j < XC95_MCS; j++) {
        int n = pl->slot[base + j].node;
        if (n >= 0 && next_cube[j] != p->ni[n].k) {
            p->deficit = 1;
            return 0;
        }
    }
    return 1;
}

/* May node i (or nothing, -1) go to macrocell j of its block? */
static int slot_takes(P *p, int slot, int i)
{
    if (i < 0) return 1;
    if (p->ni[i].lock >= 0) return p->ni[i].lock == slot;
    if (!p->net->node[i].pad) return 1;
    const XSlot *s = &p->pl->slot[slot];
    return p->slot_pin[slot] && (s->pad_sig < 0 || (s->node >= 0 && p->net->node[s->node].pad));
}

static void swap_slots(P *p, int a, int b)
{
    XPlace *pl = p->pl;
    int na = pl->slot[a].node, nb = pl->slot[b].node;
    int pa = na >= 0 && p->net->node[na].pad, pb = nb >= 0 && p->net->node[nb].pad;
    if (pa) pl->slot[a].pad_sig = -1;
    if (pb) pl->slot[b].pad_sig = -1;
    pl->slot[a].node = nb;
    pl->slot[b].node = na;
    if (na >= 0) {
        pl->node_slot[na] = b;
        if (pa) pl->slot[b].pad_sig = p->net->node[na].sig;
    }
    if (nb >= 0) {
        pl->node_slot[nb] = a;
        if (pb) pl->slot[a].pad_sig = p->net->node[nb].sig;
    }
}

/* Move the nodes of a block around until their terms fit. */
static int improve_block(P *p, int fb, int steps)
{
    int base = fb * XC95_MCS, cur = p->deficit;
    for (int step = 0; step < steps; step++) {
        int a = base + (int)(rnd(p) % XC95_MCS), b = base + (int)(rnd(p) % XC95_MCS);
        int na = p->pl->slot[a].node, nb = p->pl->slot[b].node;
        if (a == b || (na < 0 && nb < 0)) continue;
        if (!slot_takes(p, b, na) || !slot_takes(p, a, nb)) continue;
        swap_slots(p, a, b);
        if (alloc_block(p, fb)) return 1;
        if (p->deficit <= cur) {
            cur = p->deficit;
        } else {
            swap_slots(p, a, b);
        }
    }
    alloc_block(p, fb);
    return 0;
}

/* the length of the run of free macrocells around j */
static int free_run(P *p, int fb, int j, const unsigned char *reserved)
{
    int run = 0;
    for (int step = 1; step < XC95_MCS; step++) {
        int i = (j + step) % XC95_MCS;
        if (p->pl->slot[fb * XC95_MCS + i].node >= 0 || reserved[i]) break;
        run++;
    }
    for (int step = 1; step < XC95_MCS - run; step++) {
        int i = (j - step + XC95_MCS) % XC95_MCS;
        if (p->pl->slot[fb * XC95_MCS + i].node >= 0 || reserved[i]) break;
        run++;
    }
    return run;
}

static void put_node(P *p, int i, int slot)
{
    p->pl->slot[slot].node = i;
    p->pl->node_slot[i] = slot;
    if (p->net->node[i].pad) p->pl->slot[slot].pad_sig = p->net->node[i].sig;
}

static void reserve(P *p, int fb, int j, int count, unsigned char *reserved)
{
    for (int step = 1; step < XC95_MCS && count > 0; step++) {
        int i = (j + step) % XC95_MCS;
        if (p->pl->slot[fb * XC95_MCS + i].node >= 0 || reserved[i]) break;
        reserved[i] = 1;
        count--;
    }
    for (int step = 1; step < XC95_MCS && count > 0; step++) {
        int i = (j - step + XC95_MCS) % XC95_MCS;
        if (p->pl->slot[fb * XC95_MCS + i].node >= 0 || reserved[i]) break;
        reserved[i] = 1;
        count--;
    }
}

static int arrange_block(P *p, int fb)
{
    XNet *net = p->net;
    int base = fb * XC95_MCS;
    unsigned char reserved[XC95_MCS] = { 0 };
    Order *ord = xalloc((size_t)net->n_node * sizeof(Order));
    int n = 0;
    for (int i = 0; i < net->n_node; i++) {
        NInfo *ni = &p->ni[i];
        if (net->node[i].dead || ni->fb != fb) continue;
        if (ni->lock >= 0) {
            put_node(p, i, ni->lock);
            if (ni->width > 1) reserve(p, fb, ni->lock % XC95_MCS, ni->width - 1, reserved);
            continue;
        }
        /* pins first, then the larger needs */
        ord[n++] = (Order){ i, net->node[i].pad, ni->width, ni->n_in };
    }
    qsort(ord, (size_t)n, sizeof(Order), order_cmp);
    for (int o = 0; o < n; o++) {
        int i = ord[o].node, pad = net->node[i].pad, width = p->ni[i].width;
        int best = -1, best_run = 0;
        for (int pass = 0; pass < 2 && best < 0; pass++) {
            for (int j = 0; j < XC95_MCS; j++) {
                const XSlot *s = &p->pl->slot[base + j];
                if (s->node >= 0 || (pass == 0 && reserved[j])) continue;
                if (pad && (!p->slot_pin[base + j] || s->pad_sig >= 0)) continue;
                int run = free_run(p, fb, j, reserved);
                /* a large function wants a long run, a small one a short */
                int better = best < 0 || (width > 1 ? run > best_run : run < best_run);
                if (better) {
                    best = j;
                    best_run = run;
                }
            }
        }
        if (best < 0) {
            free(ord);
            return 0;
        }
        put_node(p, i, base + best);
        reserved[best] = 0;
        if (width > 1) reserve(p, fb, best, width - 1, reserved);
    }
    free(ord);
    if (alloc_block(p, fb)) return 1;
    return improve_block(p, fb, ARRANGE_STEPS);
}

/* ---- balance ---- */

#define BALANCE_TRIALS 2000
#define BALANCE_ROOM 20     /* block inputs left free when a move adds some */

/* The chains of a block as one number: its farthest lender first, then
 * the hops of all its chains. */
static int block_chains(P *p, int fb, int *max_hop)
{
    *max_hop = 0;
    if (!p->fb_nodes[fb]) return 0;
    if (!alloc_block(p, fb)) {
        *max_hop = XC95_MCS;
        return XC95_MCS * XC95_MCS;
    }
    *max_hop = p->max_hop;
    return p->hops;
}

/* the farthest lender the functions of a block need at least: each takes
 * whole macrocells from both sides */
static int block_least_hop(P *p, int fb)
{
    int least = 0;
    for (int i = 0; i < p->net->n_node; i++) {
        const NInfo *ni = &p->ni[i];
        if (p->net->node[i].dead || ni->fb != fb) continue;
        int need = ni->k - own_capacity(ni);
        if (need <= 0) continue;
        int lenders = (need + XC95_PTS - 1) / XC95_PTS, h = (lenders + 1) / 2;
        if (h > least) least = h;
    }
    return least;
}

/* may node i (-1: none) go to block fb? room < 0: if the block reads its
 * inputs already; else if the block then reads at most room inputs
 * less than it can */
static int inputs_room(P *p, int fb, int i, int room)
{
    if (i < 0) return 1;
    int add = fb_new_inputs(p, fb, &p->ni[i]);
    return room < 0 ? add == 0 : p->fb_nin[fb] + add <= p->n_imux - room;
}

static void save_block(P *p, int fb, XSlot *saved)
{
    memcpy(saved, &p->pl->slot[fb * XC95_MCS], XC95_MCS * sizeof(XSlot));
}

/* after clear_block of every block that changed */
static void restore_block(P *p, int fb, const XSlot *saved)
{
    memcpy(&p->pl->slot[fb * XC95_MCS], saved, XC95_MCS * sizeof(XSlot));
    for (int j = 0; j < XC95_MCS; j++)
        if (saved[j].node >= 0) p->pl->node_slot[saved[j].node] = fb * XC95_MCS + j;
}

/* Move node i of block a to block b, and node j of b (-1: none) to a,
 * if both blocks then take their functions with chains that are shorter
 * together: a lower farthest lender of the two, or the same and fewer
 * hops. 1 if it did. */
static int balance_try(P *p, int a, int b, int i, int j, int before, int room)
{
    XSlot sa[XC95_MCS], sb[XC95_MCS];
    const NInfo *ni = &p->ni[i], *nj = j >= 0 ? &p->ni[j] : NULL;
    if (p->fb_nodes[b] + (j < 0) > XC95_MCS) return 0;
    if (p->fb_pts[b] + ni->pts - (nj ? nj->pts : 0) > PT_CAP) return 0;
    if (nj && p->fb_pts[a] - ni->pts + nj->pts > PT_CAP) return 0;
    if (!inputs_room(p, b, i, room) || !inputs_room(p, a, j, room)) return 0;
    save_block(p, a, sa);
    save_block(p, b, sb);
    fb_remove(p, a, i);
    if (j >= 0) fb_remove(p, b, j);
    fb_add(p, b, i);
    if (j >= 0) fb_add(p, a, j);
    clear_block(p, a);
    clear_block(p, b);
    int ok = 0;
    if (arrange_block(p, a) && arrange_block(p, b)) {
        int ma, mb, ha = block_chains(p, a, &ma), hb = block_chains(p, b, &mb);
        int after = (ma > mb ? ma : mb) * 4096 + ha + hb;
        ok = after < before;
    }
    if (ok) return 1;
    fb_remove(p, b, i);
    if (j >= 0) fb_remove(p, a, j);
    fb_add(p, a, i);
    if (j >= 0) fb_add(p, b, j);
    clear_block(p, a);
    clear_block(p, b);
    restore_block(p, a, sa);
    restore_block(p, b, sb);
    alloc_block(p, a);
    alloc_block(p, b);
    return 0;
}

/* Blocks whose chains reach farther than their functions need give
 * nodes to other blocks in use, or swap them: no new block. A function
 * whose terms come over long chains is slower by a hop for every
 * macrocell they pass; a block filled to its last terms leaves its large
 * sums no lenders nearby. First where every block keeps the inputs it
 * reads (room -1), then where a block may read new inputs as long as
 * room of its inputs stay free. */
static void balance(P *p, int room)
{
    XNet *net = p->net;
    int trials = 0;
    char done[XC95_MAX_FBS] = { 0 };
    int *list = xalloc((size_t)net->n_node * sizeof(int));
    while (trials < BALANCE_TRIALS) {
        /* the block whose chains reach farthest beyond their need */
        int a = -1, a_max = 0;
        for (int fb = 0; fb < p->n_fbs; fb++) {
            int m;
            if (done[fb] || !p->fb_nodes[fb]) continue;
            block_chains(p, fb, &m);
            if (m > block_least_hop(p, fb) && (a < 0 || m > a_max)) {
                a = fb;
                a_max = m;
            }
        }
        if (a < 0) break;
        int n = 0;
        for (int i = 0; i < net->n_node; i++)
            if (!net->node[i].dead && p->ni[i].fb == a && p->ni[i].lock < 0) list[n++] = i;
        /* the larger functions first */
        for (int x = 1; x < n; x++)
            for (int y = x; y > 0 && p->ni[list[y]].pts > p->ni[list[y - 1]].pts; y--) {
                int t = list[y];
                list[y] = list[y - 1];
                list[y - 1] = t;
            }
        int moved = 0;
        for (int x = 0; x < n && !moved && trials < BALANCE_TRIALS; x++) {
            int i = list[x];
            for (int b = 0; b < p->n_fbs && !moved && trials < BALANCE_TRIALS; b++) {
                if (b == a || !p->fb_nodes[b]) continue;
                int ma, mb, ha = block_chains(p, a, &ma), hb = block_chains(p, b, &mb);
                int before = (ma > mb ? ma : mb) * 4096 + ha + hb;
                trials++;
                if (balance_try(p, a, b, i, -1, before, room)) {
                    moved = 1;
                    break;
                }
                for (int j = 0; j < net->n_node && !moved && trials < BALANCE_TRIALS; j++) {
                    if (net->node[j].dead || p->ni[j].fb != b || p->ni[j].lock >= 0) continue;
                    if (p->ni[j].pts >= p->ni[i].pts) continue;
                    trials++;
                    if (balance_try(p, a, b, i, j, before, room)) moved = 1;
                }
            }
        }
        if (!moved) done[a] = 1;
    }
    free(list);
}

/* the farthest lender of any block */
static int farthest(P *p)
{
    int far = 0;
    for (int fb = 0; fb < p->n_fbs; fb++) {
        int m;
        block_chains(p, fb, &m);
        if (m > far) far = m;
    }
    return far;
}

/* Balance without new inputs; then, if widen, with new inputs, kept only
 * if that brings the farthest lender of the whole device nearer. */
static void balance_all(P *p)
{
    XNet *net = p->net;
    balance(p, -1);
    if (!p->widen) return;
    int far = farthest(p);
    size_t n_in = (size_t)p->n_fbs * (size_t)net->n_sig;
    XSlot *slot = xalloc(sizeof(p->pl->slot));
    int *node_slot = xalloc((size_t)(net->n_node + 1) * sizeof(int));
    int *fb_of = xalloc((size_t)(net->n_node + 1) * sizeof(int));
    char *fb_in = xalloc(n_in);
    int fb_nodes[XC95_MAX_FBS], fb_width[XC95_MAX_FBS], fb_pts[XC95_MAX_FBS], fb_nin[XC95_MAX_FBS];
    memcpy(slot, p->pl->slot, sizeof(p->pl->slot));
    memcpy(node_slot, p->pl->node_slot, (size_t)net->n_node * sizeof(int));
    for (int i = 0; i < net->n_node; i++) fb_of[i] = p->ni[i].fb;
    memcpy(fb_in, p->fb_in, n_in);
    memcpy(fb_nodes, p->fb_nodes, sizeof(fb_nodes));
    memcpy(fb_width, p->fb_width, sizeof(fb_width));
    memcpy(fb_pts, p->fb_pts, sizeof(fb_pts));
    memcpy(fb_nin, p->fb_nin, sizeof(fb_nin));
    balance(p, BALANCE_ROOM);
    if (farthest(p) >= far) {
        memcpy(p->pl->slot, slot, sizeof(p->pl->slot));
        memcpy(p->pl->node_slot, node_slot, (size_t)net->n_node * sizeof(int));
        for (int i = 0; i < net->n_node; i++) p->ni[i].fb = fb_of[i];
        memcpy(p->fb_in, fb_in, n_in);
        memcpy(p->fb_nodes, fb_nodes, sizeof(fb_nodes));
        memcpy(p->fb_width, fb_width, sizeof(fb_width));
        memcpy(p->fb_pts, fb_pts, sizeof(fb_pts));
        memcpy(p->fb_nin, fb_nin, sizeof(fb_nin));
        for (int fb = 0; fb < p->n_fbs; fb++) alloc_block(p, fb);
    } else {
        p->pl->widened = 1;
    }
    free(slot);
    free(node_slot);
    free(fb_of);
    free(fb_in);
}

/* ---- routing ---- */

/* The source a signal is read from: kind and macrocell, or -1. */
static int source(P *p, int s, int *kind)
{
    const XSig *sig = &p->net->sig[s];
    if (sig->kind == XS_PAD_IN) {
        *kind = 0;
        return p->pl->sig_slot[s];
    }
    *kind = sig->kind == XS_PAD_READ ? 0 : 1;
    if (sig->kind == XS_WAND) return p->xc9500 ? 0 : -1;    /* any block input */
    return sig->node >= 0 ? p->pl->node_slot[sig->node] : -1;
}

/* the signals the terms of the block read */
static int block_signals(P *p, int fb, int *list, char *seen)
{
    XNet *net = p->net;
    int n = 0;
    for (int j = 0; j < XC95_MCS; j++) {
        const XSlot *s = &p->pl->slot[fb * XC95_MCS + j];
        for (int t = 0; t < XC95_PTS; t++) {
            if (s->use[t] == XT_NONE) continue;
            const XNode *x = &net->node[s->term_node[t]];
            if (s->use[t] == XT_SPECIAL) {
                add_cover_inputs(special_cover(x, s->term_cube[t]), list, &n, seen);
                continue;
            }
            const XCover *c = &x->sum;
            int cube = s->term_cube[t];
            for (int l = c->start[cube]; l < c->start[cube + 1]; l++) {
                int sg = c->lit[l] >> 1;
                if (!seen[sg]) {
                    seen[sg] = 1;
                    list[n++] = sg;
                }
            }
        }
    }
    for (int i = 0; i < n; i++) seen[list[i]] = 0;
    return n;
}

static int augment(P *p, int v, const int *list, int *im_of, int *sig_at, char *visited)
{
    int kind, src = source(p, list[v], &kind);
    if (src < 0) return 0;
    /* XC9500: a macrocell reaches every input through the interconnect */
    int every = p->xc9500 && kind == 1;
    int n_opt = every ? p->n_imux : p->n_opt[kind][src];
    for (int o = 0; o < n_opt; o++) {
        int im = every ? o : p->opt[kind][src][o];
        if (visited[im]) continue;
        visited[im] = 1;
        if (sig_at[im] < 0 || augment(p, sig_at[im], list, im_of, sig_at, visited)) {
            sig_at[im] = v;
            im_of[v] = im;
            return 1;
        }
    }
    return 0;
}

/* Match the signals of the block to its inputs; the number left over.
 * With store, the result goes into the placement. */
static int match_block(P *p, int fb, int store)
{
    int n_sig = p->net->n_sig;
    int *list = xalloc((size_t)n_sig * sizeof(int));
    char *seen = xalloc((size_t)n_sig);
    int n = block_signals(p, fb, list, seen);
    int sig_at[XC95_MAX_IMUX], *im_of = xalloc((size_t)(n + 1) * sizeof(int));
    for (int im = 0; im < XC95_MAX_IMUX; im++) sig_at[im] = -1;
    int left = 0;
    for (int v = 0; v < n; v++) {
        char visited[XC95_MAX_IMUX] = { 0 };
        im_of[v] = -1;
        if (!augment(p, v, list, im_of, sig_at, visited)) left++;
    }
    if (store)
        for (int im = 0; im < XC95_MAX_IMUX; im++)
            p->pl->imux_sig[fb][im] = sig_at[im] >= 0 ? list[sig_at[im]] : -1;
    free(list);
    free(seen);
    free(im_of);
    return left;
}

static int total_unmatched(P *p)
{
    int t = 0;
    for (int fb = 0; fb < p->n_fbs; fb++) t += p->unmatched[fb];
    return t;
}

/* the blocks that read the signal */
static int readers(P *p, int s, int *fbs)
{
    int n = 0;
    for (int fb = 0; fb < p->n_fbs; fb++)
        if (p->fb_in[(size_t)fb * p->net->n_sig + s]) fbs[n++] = fb;
    return n;
}

static int pad_free_for_input(P *p, int slot)
{
    const XSlot *s = &p->pl->slot[slot];
    return p->slot_pin[slot] && s->pad_sig < 0 &&
           (s->node < 0 || !p->net->node[s->node].pad);
}

/* Change of the left-over inputs when signal s moves to its current
 * source: the blocks that read it are matched again. */
static int rematch(P *p, const int *fbs, int n, int *old)
{
    int delta = 0;
    for (int k = 0; k < n; k++) {
        if (old) old[k] = p->unmatched[fbs[k]];
        int u = match_block(p, fbs[k], 0);
        delta += u - p->unmatched[fbs[k]];
        p->unmatched[fbs[k]] = u;
    }
    return delta;
}

static void place_input(P *p, int s)
{
    int fbs[XC95_MAX_FBS], n = readers(p, s, fbs), old[XC95_MAX_FBS];
    int best = -1, best_delta = 0;
    for (int slot = 0; slot < p->n_slots; slot++) {
        if (!pad_free_for_input(p, slot)) continue;
        p->pl->sig_slot[s] = slot;
        int delta = rematch(p, fbs, n, old);
        for (int k = 0; k < n; k++) p->unmatched[fbs[k]] = old[k];
        if (best < 0 || delta < best_delta) {
            best = slot;
            best_delta = delta;
            if (delta <= -n) break;     /* every reader got it */
        }
    }
    p->pl->sig_slot[s] = best;
    if (best >= 0) {
        p->pl->slot[best].pad_sig = s;
        rematch(p, fbs, n, NULL);
    }
}

/* Move a source of a block that lacks inputs; 1 if that helped. */
static int repair_step(P *p)
{
    XNet *net = p->net;
    int bad[XC95_MAX_FBS], nbad = 0;
    for (int fb = 0; fb < p->n_fbs; fb++)
        if (p->unmatched[fb]) bad[nbad++] = fb;
    if (!nbad) return 0;
    int fb = bad[rnd(p) % (unsigned)nbad];
    int *list = xalloc((size_t)net->n_sig * sizeof(int));
    char *seen = xalloc((size_t)net->n_sig);
    int n = block_signals(p, fb, list, seen), ok = 0;
    free(seen);
    int s = list[rnd(p) % (unsigned)n];
    free(list);
    const XSig *sig = &net->sig[s];
    int fbs[XC95_MAX_FBS], nr, old[XC95_MAX_FBS];
    if (sig->kind == XS_PAD_IN && !sig->pin && p->pl->sig_slot[s] >= 0 &&
        p->pl->gsr_sig != s) {
        for (int g = 0; g < 3; g++) if (p->pl->gck_sig[g] == s) return 0;
        for (int g = 0; g < 4; g++) if (p->pl->gts_sig[g] == s) return 0;
        /* an input pin to another pad */
        int from = p->pl->sig_slot[s], to = (int)(rnd(p) % (unsigned)p->n_slots);
        if (!pad_free_for_input(p, to)) return 0;
        p->pl->slot[from].pad_sig = -1;
        p->pl->sig_slot[s] = to;
        p->pl->slot[to].pad_sig = s;
        nr = readers(p, s, fbs);
        if (rematch(p, fbs, nr, old) < 0) return 1;
        for (int k = 0; k < nr; k++) p->unmatched[fbs[k]] = old[k];
        p->pl->slot[to].pad_sig = -1;
        p->pl->sig_slot[s] = from;
        p->pl->slot[from].pad_sig = s;
        return 0;
    }
    if (sig->kind != XS_NODE || sig->node < 0) return 0;
    int i = sig->node;
    if (net->node[i].pad || p->ni[i].lock >= 0) return 0;
    /* a buried node to another macrocell of its block, or swapped */
    int from = p->pl->node_slot[i], hb = from / XC95_MCS;
    int to = hb * XC95_MCS + (int)(rnd(p) % XC95_MCS);
    if (to == from) return 0;
    int other = p->pl->slot[to].node;
    if (other >= 0 && (net->node[other].pad || p->ni[other].lock >= 0)) return 0;
    p->pl->slot[from].node = other;
    p->pl->slot[to].node = i;
    p->pl->node_slot[i] = to;
    if (other >= 0) p->pl->node_slot[other] = from;
    if (alloc_block(p, hb)) {
        int all[XC95_MAX_FBS], na = 0;
        for (int b = 0; b < p->n_fbs; b++) {
            int r = b == hb || p->fb_in[(size_t)b * net->n_sig + net->node[i].sig] ||
                    (other >= 0 && p->fb_in[(size_t)b * net->n_sig + net->node[other].sig]);
            if (r) all[na++] = b;
        }
        if (rematch(p, all, na, old) < 0) ok = 1;
        else
            for (int k = 0; k < na; k++) p->unmatched[all[k]] = old[k];
    }
    if (!ok) {
        p->pl->slot[to].node = other;
        p->pl->slot[from].node = i;
        p->pl->node_slot[i] = from;
        if (other >= 0) p->pl->node_slot[other] = to;
        alloc_block(p, hb);
    }
    return ok;
}

/* ---- shorter chains ---- */

static int movable(P *p, int slot)
{
    int i = p->pl->slot[slot].node;
    return i < 0 || (!p->net->node[i].pad && p->ni[i].lock < 0);
}

/* Swap macrocells a and b of block fb if that shortens its chains and
 * every block still gets its inputs; 1 if it did. */
static int try_swap(P *p, int fb, int a, int b)
{
    XNet *net = p->net;
    int na = p->pl->slot[a].node, nb = p->pl->slot[b].node;
    swap_slots(p, a, b);
    if (alloc_block(p, fb)) {
        int all[XC95_MAX_FBS], old[XC95_MAX_FBS], n = 0;
        for (int k = 0; k < p->n_fbs; k++) {
            const char *in = p->fb_in + (size_t)k * net->n_sig;
            if (k == fb || (na >= 0 && in[net->node[na].sig]) || (nb >= 0 && in[net->node[nb].sig]))
                all[n++] = k;
        }
        rematch(p, all, n, old);
        if (!total_unmatched(p)) return 1;
        for (int k = 0; k < n; k++) p->unmatched[all[k]] = old[k];
    }
    swap_slots(p, a, b);
    alloc_block(p, fb);
    return 0;
}

/* Move the functions of each block so that the terms they borrow come
 * from as near as the block allows: the swap that saves the most hops
 * first, as long as one does. */
static void shorten_chains(P *p)
{
    for (int fb = 0; fb < p->n_fbs; fb++) {
        int base = fb * XC95_MCS;
        if (!alloc_block(p, fb) || !p->hops) continue;
        for (int cur = p->hops; cur > 0;) {
            int cand[XC95_MCS * XC95_MCS][3], n = 0;
            for (int a = base; a < base + XC95_MCS; a++)
                for (int b = a + 1; b < base + XC95_MCS; b++) {
                    if ((p->pl->slot[a].node < 0 && p->pl->slot[b].node < 0) ||
                        !movable(p, a) || !movable(p, b))
                        continue;
                    swap_slots(p, a, b);
                    if (alloc_block(p, fb) && p->hops < cur) {
                        cand[n][0] = p->hops;
                        cand[n][1] = a;
                        cand[n++][2] = b;
                    }
                    swap_slots(p, a, b);
                }
            alloc_block(p, fb);
            int done = 0;
            for (int h = 0; h < cur && !done; h++)
                for (int k = 0; k < n && !done; k++)
                    if (cand[k][0] == h && try_swap(p, fb, cand[k][1], cand[k][2])) {
                        cur = h;
                        done = 1;
                    }
            if (!done) break;
        }
    }
}

/* ---- the whole ---- */

static void name_part(XPlace *pl)
{
    snprintf(pl->part, sizeof(pl->part), "%s-%s", pl->device->name,
             pl->package ? pl->package->name : "");
}

int xc95_place(XNet *net, const XMapStats *st, int seed, int flags, XPlace *pl, char *err,
               size_t err_size)
{
    P p;
    memset(&p, 0, sizeof(p));
    memset(pl, 0, sizeof(*pl));
    p.net = net;
    p.st = st;
    p.pl = pl;
    p.err = err;
    p.err_size = err_size;
    p.rng = 0x9e3779b9u * (unsigned)(seed + 1);
    p.spread = (flags & XC95_PLACE_SPREAD) != 0;
    p.balance = (flags & XC95_PLACE_BALANCE) != 0;
    p.widen = (flags & XC95_PLACE_WIDEN) != 0;
    const Xc95Package *pkg = NULL;
    p.d = xc95_device_by_name(net->device, &pkg);
    if (!p.d || !pkg)
        return fail(&p, -1, "'%s' is not an XC9500XL or XC9500 device with a package%s", net->device, "");
    p.xc9500 = p.d->family->id == XC95_FAMILY_XC9500;
    p.pkg = pkg;
    pl->device = p.d;
    pl->package = pkg;
    name_part(pl);
    pl->spread = p.spread;
    p.n_fbs = p.d->n_fbs;
    p.n_slots = pl->n_slots = p.d->n_fbs * XC95_MCS;
    p.n_imux = p.d->family->n_imux;
    pl->node_slot = xalloc((size_t)(net->n_node + 1) * sizeof(int));
    pl->sig_slot = xalloc((size_t)(net->n_sig + 1) * sizeof(int));
    for (int i = 0; i < net->n_node; i++) pl->node_slot[i] = -1;
    for (int s = 0; s < net->n_sig; s++) pl->sig_slot[s] = -1;
    for (int j = 0; j < XC95_SLOTS; j++) pl->slot[j].node = pl->slot[j].pad_sig = -1;
    for (int k = 0; k < 3; k++) pl->gck_sig[k] = -1;
    for (int k = 0; k < 4; k++) pl->gts_sig[k] = -1;
    for (int k = 0; k < 3; k++) pl->fclk_gck[k] = -1;
    for (int k = 0; k < 4; k++) pl->foe_goe[k] = -1;
    pl->gsr_sig = -1;
    pl->fail_node = -1;
    for (int pin = 1; pin <= pkg->n_pins; pin++)
        if (pkg->pins[pin - 1].kind == XC95_PAD_IOB && pkg->pins[pin - 1].mc >= 0)
            p.slot_pin[pkg->pins[pin - 1].mc] = pin;
    for (int im = 0; im < p.n_imux; im++) {
        const Xc95Imux *x = &p.d->imux[im];
        for (int c = 0; c < x->n_choices; c++) {
            int kind = x->choices[c].kind == XC95_SRC_IOB ? 0 :
                       x->choices[c].kind == XC95_SRC_MC ? 1 : -1;
            int mc = x->choices[c].mc;
            if (kind < 0 || mc >= p.n_slots || p.n_opt[kind][mc] == MAX_OPT) continue;
            p.opt[kind][mc][p.n_opt[kind][mc]++] = (unsigned char)im;
        }
    }
    /* the pad a pin reads back belongs to the node of the pin */
    for (int s = 0; s < net->n_sig; s++) {
        XSig *sig = &net->sig[s];
        size_t len = strlen(sig->name);
        if (sig->kind != XS_PAD_READ || sig->node >= 0 || len < 5) continue;
        char base[256];
        snprintf(base, sizeof(base), "%.*s", (int)(len - 4), sig->name);
        int t = xnet_find_sig(net, base);
        if (t >= 0 && net->sig[t].kind == XS_NODE) sig->node = net->sig[t].node;
    }
    int status = 1;
    p.ni = xalloc((size_t)(net->n_node + 1) * sizeof(NInfo));
    p.fb_in = xalloc((size_t)p.n_fbs * (size_t)net->n_sig);

    /* 1. locked pins */
    for (int s = 0; s < net->n_sig && status > 0; s++) {
        const XSig *sig = &net->sig[s];
        int slot;
        if (!sig->pin || sig->kind == XS_PAD_READ) continue;
        if (sig->kind == XS_NODE && (sig->node < 0 || !net->node[sig->node].pad)) continue;
        status = pin_slot(&p, sig->name, sig->pin, &slot);
        if (status > 0) status = take_pad(&p, slot, s);
        if (status > 0 && sig->kind == XS_PAD_IN) pl->sig_slot[s] = slot;
    }
    if (status > 0) globals(&p);
    if (status > 0) {
        int old_sigs = net->n_sig;
        split_locked(&p);
        pl->node_slot = realloc(pl->node_slot, (size_t)(net->n_node + 1) * sizeof(int));
        pl->sig_slot = realloc(pl->sig_slot, (size_t)(net->n_sig + 1) * sizeof(int));
        if (!pl->node_slot || !pl->sig_slot) exit(2);
        for (int i = 0; i < net->n_node; i++) pl->node_slot[i] = -1;
        for (int k = old_sigs; k < net->n_sig; k++) pl->sig_slot[k] = -1;
        p.ni = realloc(p.ni, (size_t)(net->n_node + 1) * sizeof(NInfo));
        memset(p.ni, 0, (size_t)(net->n_node + 1) * sizeof(NInfo));
        free(p.fb_in);
        p.fb_in = xalloc((size_t)p.n_fbs * (size_t)net->n_sig);
    }
    for (int i = 0; i < net->n_node && status > 0; i++) {
        if (!node_info(&p, i))
            status = fail(&p, -1, "%s: reset, set and clock enable all need product terms%s",
                          net->sig[net->node[i].sig].name, "");
        const XSig *sig = &net->sig[net->node[i].sig];
        if (status > 0 && !net->node[i].dead && net->node[i].pad && sig->pin)
            pin_slot(&p, sig->name, sig->pin, &p.ni[i].lock);
    }
    /* enough pads for every pin */
    if (status > 0) {
        int want = 0, have = 0;
        for (int i = 0; i < net->n_node; i++)
            want += !net->node[i].dead && net->node[i].pad && p.ni[i].lock < 0;
        for (int s = 0; s < net->n_sig; s++)
            want += net->sig[s].kind == XS_PAD_IN && pl->sig_slot[s] < 0 && net->sig[s].fanout;
        for (int j = 0; j < p.n_slots; j++) have += p.slot_pin[j] && pl->slot[j].pad_sig < 0;
        if (want > have) {
            char a[32], b[32];
            snprintf(a, sizeof(a), "%d", want);
            snprintf(b, sizeof(b), "%d", have);
            status = fail(&p, 0, "the design needs %s more pins, the package has %s free", a, b);
        }
    }
    /* 2. blocks, 3. macrocells */
    if (status > 0) status = partition(&p, seed);
    if (status > 0 && p.balance) balance_all(&p);
    /* 4. routing */
    if (status > 0) {
        for (int fb = 0; fb < p.n_fbs; fb++) p.unmatched[fb] = match_block(&p, fb, 0);
        int *ins = xalloc((size_t)net->n_sig * sizeof(int)), n_ins = 0;
        for (int s = 0; s < net->n_sig; s++) {
            int fbs[XC95_MAX_FBS];
            if (net->sig[s].kind == XS_PAD_IN && pl->sig_slot[s] < 0 && readers(&p, s, fbs))
                ins[n_ins++] = s;
        }
        /* the inputs read by the most blocks first */
        for (int a = 1; a < n_ins; a++) {
            int fa[XC95_MAX_FBS];
            for (int b = a; b > 0; b--) {
                int x = readers(&p, ins[b], fa), y = readers(&p, ins[b - 1], fa);
                if (x <= y) break;
                int t = ins[b];
                ins[b] = ins[b - 1];
                ins[b - 1] = t;
            }
        }
        for (int k = 0; k < n_ins; k++) place_input(&p, ins[k]);
        free(ins);
        for (int step = 0; step < REPAIR_STEPS && total_unmatched(&p); step++) repair_step(&p);
        if (total_unmatched(&p)) {
            for (int fb = 0; fb < p.n_fbs; fb++) {
                if (!p.unmatched[fb]) continue;
                char a[32], b[32];
                snprintf(a, sizeof(a), "%d", fb + 1);
                snprintf(b, sizeof(b), "%d", p.unmatched[fb]);
                status = fail(&p, 0, "function block %s cannot route %s of its inputs", a, b);
                break;
            }
        } else {
            shorten_chains(&p);
            for (int fb = 0; fb < p.n_fbs; fb++) match_block(&p, fb, 1);
        }
    }
    for (int i = 0; i < net->n_node; i++) free(p.ni[i].in);
    free(p.ni);
    free(p.fb_in);
    return status;
}

int xc95_place_split(XNet *net, int i, int room)
{
    if (i < 0 || net->node[i].dead) return 0;
    XNode *n = &net->node[i];
    int k = n->sum.n, moved = room < k - 1 ? room : k - 1;
    if (moved < 2) return 0;
    char name[300];
    snprintf(name, sizeof(name), "%s_PART", net->sig[n->sig].name);
    while (xnet_find_sig(net, name) >= 0) strncat(name, "_", sizeof(name) - strlen(name) - 1);
    int s = xnet_add_sig(net, name, XS_NODE);
    int h = xnet_add_node(net, s, XN_COMB);
    n = &net->node[i];          /* the nodes may have moved */
    XNode *m = &net->node[h];
    XCover keep, rest;
    xcover_init(&keep);
    xcover_init(&rest);
    for (int c = 0; c < k; c++)
        xcover_add(c < k - moved ? &keep : &rest, &n->sum.lit[n->sum.start[c]],
                   n->sum.start[c + 1] - n->sum.start[c]);
    int lit = 2 * s;
    xcover_add(&keep, &lit, 1);
    xcover_free(&n->sum);
    n->sum = keep;
    m->sum = rest;
    m->added = 1;
    m->reg = 0;
    m->inv = 0;
    net->sig[s].fanout = 1;
    return 1;
}

void xc95_place_free(XPlace *pl)
{
    free(pl->node_slot);
    free(pl->sig_slot);
    pl->node_slot = pl->sig_slot = NULL;
}
