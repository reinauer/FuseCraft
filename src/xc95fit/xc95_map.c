/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, LinCUPL team
 *
 * xc95_map.c - map a netlist to XC9500XL and XC9500 macrocells.
 *
 * 1. Latches become combinational nodes that hold their value through
 *    their own feedback.
 * 2. Buried nodes nothing reads are removed. Collapsing: a combinational
 *    node is substituted into the functions
 *    that use it, nodes before their users, when every result still fits
 *    one macrocell: at most opt->pterms product terms in its cheapest
 *    form and at most opt->inputs inputs. A control input takes a
 *    collapsed function only if it stays one product term. A node that
 *    drives a pin stays and is substituted as well; a node that uses its
 *    own value is never substituted. With opt->density a node is
 *    substituted only when the macrocells its users need, counted as one
 *    per five product terms, do not grow. A pin that only buffers or
 *    inverts a register or a latch no other node reads takes that node
 *    over.
 * 3. A buried node with an output enable (XC9500, gated: it reads 1
 *    while the enable is off) keeps the enable only where that is one
 *    product term and its function then takes fewer terms than
 *    f | !oe; otherwise it becomes that function. Without the XC9500
 *    interconnect every such node does.
 *    Controls: a clock, reset, set or output enable that is a single pin
 *    is a candidate for a global net, one that is one product term uses
 *    the macrocell's control term, anything else gets a node of its own.
 *    A clock enable of more than one term, or with both reset and set on
 *    product terms, is folded into the data: D = CE & D | !CE & Q; so is
 *    one whose folded form takes no more terms than the data and the
 *    enable's own term.
 * 4. The form of each function, the one with the fewest product terms
 *    (the first of equals in this order): the sum or its complement
 *    (the macrocell's inverter); the same XORed with a single product
 *    term (the XOR term), the term being a single input or a term of the
 *    plain sum; for a register the same for T = D ^ Q. A node that holds
 *    its own value gets a cover without glitches instead (map_holding).
 * 5. A function that still does not fit is split: an XOR of inputs
 *    (f = x1 ^ .. ^ xk ^ g) into XOR nodes of up to four inputs, a
 *    function of too many inputs by moving the less used inputs into
 *    nodes, anything else by expansion around the input that best
 *    divides its terms. The parts are mapped like the other nodes.
 *    Then a function that reads all the inputs of a combinational node,
 *    and those only through the node's value, reads the node instead,
 *    where that takes fewer terms and no path gets more levels than the
 *    longest one has (resubstitution).
 * 6. Global nets: per kind the candidates used most (the design's
 *    requests first, then by name); the others use product terms.
 * 7. XC9500: a combinational node whose function is a single product
 *    term of macrocell outputs becomes a wired AND of the interconnect
 *    (xc95_uim.c), which needs no macrocell.
 * 8. The check: every function of the mapped netlist, built back from
 *    its product terms, is compared with the design's, both expanded
 *    through their combinational nodes down to pins and registers.
 *
 * All orders are those of the netlist, so the result does not depend on
 * anything but the design and the options.
 */
#include "xc95_net.h"
#include "xc95_min.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SUPPORT 4096
#define XOR_GROUP 4
#define MAX_XOR_CUBES 8
#define XOR_PAIR_INPUTS 32   /* functions whose XOR term may be a common part */
#define XOR_CANDIDATES (2 * MAX_XOR_CUBES * (MAX_XOR_CUBES + 1))

typedef struct {
    int *v;
    int n, cap;
} IntList;

typedef struct {
    XNet *net;
    const XMapOptions *opt;
    XMapStats *st;
    int added;
    int *support;           /* scratch */
    IntList ctl_nodes;      /* the nodes made for controls */
} Map;

static void *xmalloc(size_t n)
{
    void *p = calloc(n ? n : 1, 1);
    if (!p) {
        fprintf(stderr, "xc95fit: out of memory\n");
        exit(2);
    }
    return p;
}

static void list_add(IntList *l, int v)
{
    for (int i = 0; i < l->n; i++)
        if (l->v[i] == v) return;
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 8;
        int *p = realloc(l->v, (size_t)l->cap * sizeof(int));
        if (!p) {
            fprintf(stderr, "xc95fit: out of memory\n");
            exit(2);
        }
        l->v = p;
    }
    l->v[l->n++] = v;
}

static int support_size(Map *m, XBdd f)
{
    return f < 2 ? 0 : xbdd_support(f, m->support, MAX_SUPPORT);
}

/* ---- forms ---- */

typedef struct {
    int terms;              /* product terms: the sum and the XOR term */
    int reg;                /* 0 comb, 1 D, 2 T */
    int inv;
    XBdd sum;               /* the function the sum gives (before inv) */
    XBdd xor_cube;          /* XBDD_FALSE for none */
} Form;

/* terms of g or !g, whichever has fewer, within max; -1 if neither */
static int plain_terms(XBdd g, int max, int *inv, XCover *tmp)
{
    int a = xc95_min_cover(g, max, tmp);
    int lim = a >= 0 ? a - 1 : max;
    int b = lim >= 0 ? xc95_min_cover(xbdd_not(g), lim, tmp) : -1;
    if (b >= 0 && (a < 0 || b < a)) {
        *inv = 1;
        return b;
    }
    *inv = 0;
    return a;
}

static int cube_of(const XCover *c, int i, XBdd *out)
{
    XBdd b = XBDD_TRUE;
    for (int k = c->start[i]; k < c->start[i + 1]; k++)
        b = xbdd_and(b, xbdd_lit(c->lit[k] >> 1, c->lit[k] & 1));
    *out = b;
    return b >= 0;
}

/* Candidates for the XOR term from a cover: its terms of two literals or
 * more, and with pairs the literals that two of them have in common (two
 * or more), each once; the first `fixed` candidates are the single
 * inputs. */
static void xor_candidates(const XCover *c, XBdd *cand, int *ncand, int fixed, int pairs)
{
    int n = c->n < MAX_XOR_CUBES ? c->n : MAX_XOR_CUBES;
    for (int i = 0; i < n; i++)
        for (int j = i; j < (pairs ? n : i + 1); j++) {
            int lits[64], nl = 0;
            for (int a = c->start[i]; a < c->start[i + 1]; a++) {
                int in_j = i == j;
                for (int b = c->start[j]; b < c->start[j + 1] && !in_j; b++) in_j = c->lit[b] == c->lit[a];
                if (in_j && nl < 64) lits[nl++] = c->lit[a];
            }
            if (nl < 2) continue;
            XBdd cube = XBDD_TRUE;
            for (int k = 0; k < nl; k++) cube = xbdd_and(cube, xbdd_lit(lits[k] >> 1, lits[k] & 1));
            if (cube < 0) continue;
            int seen = 0;
            for (int k = fixed; k < *ncand && !seen; k++) seen = cand[k] == cube;
            if (!seen && *ncand - fixed < XOR_CANDIDATES) cand[(*ncand)++] = cube;
        }
}

/* The best form of target (the next value, or the comb value) within max
 * terms; own is the node's variable for a register, -1 otherwise.
 * Returns the terms, or -1 if no form fits. */
static int best_form(Map *m, XBdd target, int own, int max, Form *best)
{
    XCover tmp, plain;
    xcover_init(&tmp);
    xcover_init(&plain);
    best->terms = -1;
    for (int t = 0; t < (own >= 0 ? 2 : 1); t++) {
        XBdd g = t ? xbdd_xor(target, xbdd_var(own)) : target;
        if (g < 0) continue;
        int reg = own < 0 ? 0 : t ? 2 : 1;
        int limit = best->terms >= 0 ? best->terms - 1 : max;
        int inv;
        if (limit < 0) break;
        int n = plain_terms(g, limit, &inv, &tmp);
        if (n >= 0) {
            *best = (Form){ n, reg, inv, inv ? xbdd_not(g) : g, XBDD_FALSE };
            xcover_copy(&plain, &tmp);
        }
        /* the XOR term: a single input, a term of the sum of either
         * polarity, or the literals two such terms have in common */
        int nsup = support_size(m, g);
        int *sup = xmalloc((size_t)(nsup < MAX_SUPPORT ? nsup : MAX_SUPPORT) * sizeof(int) + 1);
        memcpy(sup, m->support, (size_t)(nsup < MAX_SUPPORT ? nsup : MAX_SUPPORT) * sizeof(int));
        XBdd *cand = xmalloc(((size_t)(nsup < MAX_SUPPORT ? nsup : 0) + XOR_CANDIDATES) * sizeof(XBdd));
        int ncand = 0;
        for (int c = 0; c < nsup && nsup < MAX_SUPPORT; c++) cand[ncand++] = xbdd_var(sup[c]);
        int fixed = nsup < MAX_SUPPORT ? nsup : 0;
        if (n >= 0) xor_candidates(&plain, cand, &ncand, fixed, nsup <= XOR_PAIR_INPUTS);
        if (n >= 0 && nsup <= XOR_PAIR_INPUTS && xc95_min_cover(inv ? g : xbdd_not(g), 4 * n + 4, &tmp) > 0)
            xor_candidates(&tmp, cand, &ncand, fixed, 1);
        for (int c = 0; c < ncand; c++) {
            limit = (best->terms >= 0 ? best->terms - 1 : max) - 1;
            if (limit < 0) break;
            XBdd cube = cand[c];
            XBdd h = xbdd_xor(g, cube);
            /* a quick look first: the irredundant covers of both polarities */
            int quick = limit + 2 + limit / 4;
            int qa = xbdd_isop(h, quick, &tmp), qb = xbdd_isop(xbdd_not(h), quick, &tmp);
            if (qa < 0 && qb < 0) continue;
            int k = plain_terms(h, limit, &inv, &tmp);
            if (k >= 0)
                *best = (Form){ k + 1, reg, inv, inv ? xbdd_not(h) : h, cube };
        }
        free(cand);
        free(sup);
    }
    xcover_free(&tmp);
    xcover_free(&plain);
    return best->terms;
}

/* macrocells a function of so many terms takes, one per five */
static int mc_cost(int terms)
{
    return terms <= 5 ? 1 : (terms + 4) / 5;
}

/* ---- controls ---- */

/* one product term (cube) in positive or, if allowed, complemented form */
static int single_term(XBdd f, int allow_inv, XCover *out, int *inv)
{
    *inv = 0;
    if (xc95_min_cover(f, 1, out) == 1) return 1;
    if (allow_inv && xc95_min_cover(xbdd_not(f), 1, out) == 1) {
        *inv = 1;
        return 1;
    }
    return 0;
}

/* a single literal of a pin: its signal, *neg its polarity; -1 if not */
static int pin_literal(const XNet *net, XBdd f, int *neg)
{
    int v = xbdd_top(f);
    if (v < 0 || net->sig[v].kind != XS_PAD_IN) return -1;
    if (xbdd_low(f) == XBDD_FALSE && xbdd_high(f) == XBDD_TRUE) {
        *neg = 0;
        return v;
    }
    if (xbdd_low(f) == XBDD_TRUE && xbdd_high(f) == XBDD_FALSE) {
        *neg = 1;
        return v;
    }
    return -1;
}

static int collapsible_into_control(int k, XBdd f)
{
    XCover c;
    int inv, ok;
    xcover_init(&c);
    ok = f == XBDD_TRUE || f == XBDD_FALSE || single_term(f, k == XC_CLK || k == XC_OE, &c, &inv);
    xcover_free(&c);
    return ok;
}

/* ---- nodes ---- */

static int new_node(Map *m, const char *base, XBdd f)
{
    char name[300];
    XNet *net = m->net;
    do snprintf(name, sizeof(name), "%s$%d", base, ++m->added);
    while (xnet_find_sig(net, name) >= 0);
    int s = xnet_add_sig(net, name, XS_NODE);
    int n = xnet_add_node(net, s, XN_COMB);
    net->node[n].f = f;
    net->node[n].added = 1;
    net->node[n].orig_kind = XN_COMB;
    net->node[n].orig_f = XBDD_NONE;
    return n;
}

static int is_register(const XNode *n)
{
    return n->kind == XN_DFF || n->kind == XN_TFF;
}

/* the next value of a register as D */
static XBdd next_value(const XNode *n)
{
    XBdd d = n->kind == XN_TFF ? xbdd_xor(n->f, xbdd_var(n->sig)) : n->f;
    return d;
}

/* ---- 1. latches ---- */

static void latches(Map *m)
{
    XNet *net = m->net;
    for (int i = 0; i < net->n_node; i++) {
        XNode *n = &net->node[i];
        if (n->kind != XN_LATCH) continue;
        XBdd q = xbdd_var(n->sig), le = n->ctl[XC_LE], d = n->f;
        XBdd f = xbdd_or(xbdd_or(xbdd_and(le, d), xbdd_and(xbdd_not(le), q)), xbdd_and(d, q));
        if (n->ctl[XC_AP] != XBDD_NONE) f = xbdd_or(f, n->ctl[XC_AP]);
        if (n->ctl[XC_AR] != XBDD_NONE) f = xbdd_and(f, xbdd_not(n->ctl[XC_AR]));
        n->f = f;
        n->kind = XN_COMB;
        n->keep = 1;
        n->ctl[XC_LE] = n->ctl[XC_AR] = n->ctl[XC_AP] = XBDD_NONE;
    }
}

/* ---- 2. collapsing ---- */

static void node_fanin(Map *m, int i, IntList *l);

/* Count each live reader once, excluding a node's own feedback.
 * For a signal with just one reader, record which node it is. */
static void count_readers(Map *m, IntList *fanin, int *readers, int *reader)
{
    XNet *net = m->net;
    memset(readers, 0, (size_t)net->n_sig * sizeof(int));
    for (int i = 0; i < net->n_node; i++) {
        if (net->node[i].dead) continue;
        node_fanin(m, i, fanin);
        for (int k = 0; k < fanin->n; k++) {
            int s = fanin->v[k];
            if (net->sig[s].node == i) continue;
            readers[s]++;
            if (reader) reader[s] = i;
        }
    }
}

/* A buried node no other node reads has no effect: it goes, and with
 * it the nodes only it read. */
static void unused(Map *m, IntList *fanin, int *readers)
{
    XNet *net = m->net;
    for (int changed = 1; changed;) {
        changed = 0;
        count_readers(m, fanin, readers, NULL);
        for (int i = 0; i < net->n_node; i++) {
            XNode *n = &net->node[i];
            if (n->dead || n->pad || readers[n->sig]) continue;
            n->dead = 1;
            m->st->unused++;
            changed = 1;
        }
    }
}

static void order_visit(Map *m, int i, char *state, int *order, int *n_order, IntList *fanin)
{
    if (state[i]) return;
    state[i] = 1;
    for (int k = 0; k < fanin[i].n; k++) {
        int s = fanin[i].v[k], j = m->net->sig[s].node;
        if (m->net->sig[s].kind == XS_NODE && j >= 0 && j != i) order_visit(m, j, state, order, n_order, fanin);
    }
    order[(*n_order)++] = i;
}

static void node_fanin(Map *m, int i, IntList *l)
{
    const XNode *n = &m->net->node[i];
    l->n = 0;
    XBdd fs[XC_COUNT + 1];
    fs[0] = n->f;
    for (int k = 0; k < XC_COUNT; k++) fs[k + 1] = n->ctl[k];
    for (int k = 0; k <= XC_COUNT; k++) {
        if (fs[k] < 2) continue;
        int c = xbdd_support(fs[k], m->support, MAX_SUPPORT);
        for (int j = 0; j < c && j < MAX_SUPPORT; j++) list_add(l, m->support[j]);
    }
}

static int data_terms(Map *m, const XNode *n, XBdd f, int max)
{
    Form form;
    XBdd target = n->kind == XN_TFF ? xbdd_xor(f, xbdd_var(n->sig)) : f;
    return best_form(m, target, is_register(n) ? n->sig : -1, max, &form);
}

static void collapse(Map *m)
{
    XNet *net = m->net;
    int nn = net->n_node;
    IntList *fanin = xmalloc((size_t)nn * sizeof(IntList));
    IntList *users = xmalloc((size_t)net->n_sig * sizeof(IntList));
    char *state = xmalloc((size_t)nn);
    int *order = xmalloc((size_t)nn * sizeof(int)), n_order = 0;
    for (int i = 0; i < nn; i++) {
        node_fanin(m, i, &fanin[i]);
        for (int k = 0; k < fanin[i].n; k++) list_add(&users[fanin[i].v[k]], i);
    }
    for (int i = 0; i < nn; i++) order_visit(m, i, state, order, &n_order, fanin);

    for (int oi = 0; oi < n_order; oi++) {
        int i = order[oi];
        XNode *n = &net->node[i];
        if (n->kind != XN_COMB || n->keep || n->dead) continue;
        if (n->f >= 2 && xbdd_depends(n->f, n->sig)) continue;
        if (n->pad && m->opt->density) continue;
        IntList *u = &users[n->sig];
        XBdd value = xc95_node_value(n);
        int ok = u->n > 0 && value >= 0, before = 0, after = 0;
        if (m->opt->density) before = mc_cost(data_terms(m, n, n->f, 1000));
        XBdd *nf = xmalloc((size_t)(u->n + 1) * (XC_COUNT + 1) * sizeof(XBdd));
        for (int k = 0; k < u->n && ok; k++) {
            XNode *x = &net->node[u->v[k]];
            if (u->v[k] == i || x->dead) {
                ok = u->v[k] != i;
                continue;
            }
            XBdd *r = nf + (size_t)k * (XC_COUNT + 1);
            r[0] = xbdd_compose(x->f, n->sig, value);
            if (r[0] < 0) { ok = 0; break; }
            if (r[0] != x->f) {
                int t = data_terms(m, x, r[0], m->opt->pterms);
                if (t < 0 || support_size(m, r[0]) > m->opt->inputs) ok = 0;
                else if (m->opt->density) {
                    before += mc_cost(data_terms(m, x, x->f, 1000));
                    after += mc_cost(t);
                }
            }
            for (int c = 0; c < XC_COUNT && ok; c++) {
                r[c + 1] = x->ctl[c];
                if (x->ctl[c] < 2) continue;
                r[c + 1] = xbdd_compose(x->ctl[c], n->sig, value);
                if (r[c + 1] < 0 || (r[c + 1] != x->ctl[c] && !collapsible_into_control(c, r[c + 1])))
                    ok = 0;
            }
        }
        if (ok && m->opt->density && after > before) ok = 0;
        if (ok) {
            for (int k = 0; k < u->n; k++) {
                int j = u->v[k];
                XNode *x = &net->node[j];
                if (x->dead) continue;
                XBdd *r = nf + (size_t)k * (XC_COUNT + 1);
                x->f = r[0];
                for (int c = 0; c < XC_COUNT; c++) x->ctl[c] = r[c + 1];
                for (int q = 0; q < fanin[i].n; q++) list_add(&users[fanin[i].v[q]], j);
                node_fanin(m, j, &fanin[j]);
            }
            u->n = 0;
            if (!n->pad) {
                n->dead = 1;
                m->st->collapsed++;
            }
        }
        free(nf);
    }
    for (int i = 0; i < nn; i++) free(fanin[i].v);
    for (int i = 0; i < net->n_sig; i++) free(users[i].v);
    free(fanin);
    free(users);
    free(state);
    free(order);
}

/* A pad node that only buffers or inverts a node no other node reads
 * (y = n or y = !n, n a register or a combinational node that holds its
 * own value) takes that node's logic over, so the pair needs one
 * macrocell: holding !n, the data is inverted, reset and set change
 * places and the power-up value is the complement. */
static void absorb(Map *m, IntList *fanin, int *readers)
{
    XNet *net = m->net;
    int nn = net->n_node;
    int *reader = xmalloc((size_t)net->n_sig * sizeof(int));
    count_readers(m, fanin, readers, reader);
    for (int i = 0; i < nn; i++) {
        XNode *y = &net->node[i];
        if (y->dead || !y->pad || y->keep || y->kind != XN_COMB || y->f < 2) continue;
        if (xbdd_low(y->f) > 1 || xbdd_high(y->f) > 1) continue;    /* not a literal */
        int s = xbdd_top(y->f), inv = xbdd_high(y->f) == XBDD_FALSE;
        int j = net->sig[s].kind == XS_NODE ? net->sig[s].node : -1;
        if (j < 0 || j == i || readers[s] != 1 || reader[s] != i) continue;
        XNode *n = &net->node[j];
        if (n->dead || n->pad || n->added) continue;
        int holds = n->kind == XN_COMB && n->f >= 2 && xbdd_depends(n->f, n->sig);
        if (!is_register(n) && !holds) continue;
        /* the node's value is now y ^ inv */
        XBdd as = xbdd_lit(y->sig, inv), f = xbdd_compose(n->f, n->sig, as);
        XBdd ctl[XC_COUNT];
        int ok = f >= 0;
        for (int k = 0; k < XC_COUNT && ok; k++) {
            ctl[k] = n->ctl[k] < 2 ? n->ctl[k] : xbdd_compose(n->ctl[k], n->sig, as);
            ok = ctl[k] != XBDD_FAIL;
        }
        if (!ok) continue;
        if (inv && n->kind != XN_TFF) f = xbdd_not(f);  /* T toggles either way */
        if (f < 0) continue;
        if (inv) {
            XBdd t = ctl[XC_AR];
            ctl[XC_AR] = ctl[XC_AP];
            ctl[XC_AP] = t;
            int g = n->global_req[XC_AR];
            n->global_req[XC_AR] = n->global_req[XC_AP];
            n->global_req[XC_AP] = g;
        }
        y->kind = n->kind;
        y->f = f;
        for (int k = 0; k < XC_COUNT; k++) {
            if (k == XC_OE) continue;
            y->ctl[k] = ctl[k];
            y->global_req[k] = n->global_req[k];
        }
        y->init = n->init ^ inv;
        y->absorbed = j + 1;
        y->absorbed_inv = inv;
        n->absorbed_by = i + 1;
        n->dead = 1;
        m->st->collapsed++;
    }
    free(reader);
}

/* ---- 3. controls ---- */

/* a control as a candidate for a global net or a product term, or a node */
static void control(Map *m, int i, int k)
{
    XNet *net = m->net;
    XNode *n = &net->node[i];
    XBdd f = n->ctl[k];
    XCtl *c = &n->c[k];
    int inv, neg;
    c->kind = XCT_NONE;
    c->inv = 0;
    xcover_clear(&c->pt);
    if (f == XBDD_NONE) return;
    if ((k == XC_AR || k == XC_AP) && f == XBDD_FALSE) return;
    if ((k == XC_OE || k == XC_CE) && f == XBDD_TRUE) return;
    int s = k != XC_CE && !(k == XC_OE && n->gated) ? pin_literal(net, f, &neg) : -1;
    if (s >= 0) {
        c->kind = XCT_GLOBAL;       /* a candidate; decided in globals() */
        c->sig = s;
        c->inv = neg;
        return;
    }
    if (single_term(f, (k == XC_CLK || k == XC_OE) && !m->opt->xc9500, &c->pt, &inv)) {
        c->kind = XCT_PT;
        c->inv = inv;
        return;
    }
    if (k == XC_CE) return;         /* folded by the caller */
    /* a node made for an equal control, or its complement, serves this
     * one too */
    int node = -1, lit_neg = 0;
    XBdd nf = xbdd_not(f);
    for (int x = 0; x < m->ctl_nodes.n && node < 0; x++) {
        XBdd g = net->node[m->ctl_nodes.v[x]].f;
        if (g == f || g == nf) {
            node = m->ctl_nodes.v[x];
            lit_neg = g == nf;
        }
    }
    if (node < 0) {
        static const char *const names[] = { "clk", "ce", "ar", "ap", "oe", "le" };
        char base[300];
        snprintf(base, sizeof(base), "%s.%s", net->sig[n->sig].name, names[k]);
        node = new_node(m, base, f);
        list_add(&m->ctl_nodes, node);
        m->st->control_nodes++;
    }
    n = &net->node[i];
    c = &n->c[k];
    int lit = 2 * net->node[node].sig + lit_neg;
    xcover_clear(&c->pt);
    xcover_add(&c->pt, &lit, 1);
    c->kind = XCT_PT;
    n->ctl[k] = xbdd_lit(net->node[node].sig, lit_neg);
}

static void controls(Map *m, int i)
{
    XNode *n = &m->net->node[i];
    if (!is_register(n)) {
        for (int k = 0; k < XC_COUNT; k++)
            if (k != XC_OE) n->ctl[k] = XBDD_NONE;
    }
    for (int k = 0; k < XC_COUNT; k++)
        if (k != XC_LE) control(m, i, k);
    n = &m->net->node[i];
    if (n->ctl[XC_CE] != XBDD_NONE && n->ctl[XC_CE] != XBDD_TRUE) {
        int both = n->c[XC_AR].kind == XCT_PT && n->c[XC_AP].kind == XCT_PT;
        if (n->c[XC_CE].kind != XCT_PT || n->c[XC_CE].inv || both || m->opt->xc9500) {
            /* fold the clock enable into the data */
            XBdd q = xbdd_var(n->sig), ce = n->ctl[XC_CE];
            if (n->kind == XN_TFF) n->f = xbdd_and(ce, n->f);
            else n->f = xbdd_ite(ce, n->f, q);
            n->ctl[XC_CE] = XBDD_NONE;
            n->c[XC_CE].kind = XCT_NONE;
            xcover_clear(&n->c[XC_CE].pt);
        }
    }
}

/* ---- 5. splitting ---- */

static XBdd cofactor_set(XBdd f, const int *vars, int n, int value)
{
    for (int i = 0; i < n && f >= 0; i++) f = xbdd_cofactor(f, vars[i], value);
    return f;
}

/* f = x1 ^ .. ^ xk ^ g: the inputs x (into xs), their number */
static int xor_inputs(Map *m, XBdd f, int *xs)
{
    int n = support_size(m, f), k = 0;
    if (n > MAX_SUPPORT) return 0;
    int *sup = xmalloc((size_t)n * sizeof(int) + 1);
    memcpy(sup, m->support, (size_t)n * sizeof(int));
    for (int i = 0; i < n; i++) {
        XBdd lo = xbdd_cofactor(f, sup[i], 0), hi = xbdd_cofactor(f, sup[i], 1);
        if (lo >= 0 && hi == xbdd_not(lo)) xs[k++] = sup[i];
    }
    free(sup);
    return k;
}

static int count_terms(Map *m, XBdd f, int max)
{
    Form form;
    return best_form(m, f, -1, max, &form);
}

/* Split the data function of node i, which does not fit. Returns 0 if
 * it cannot be split. */
static int split(Map *m, int i)
{
    XNet *net = m->net;
    XNode *n = &net->node[i];
    int reg = is_register(n);
    XBdd f = reg ? next_value(n) : n->f;
    int own = n->sig;
    char base[300];
    snprintf(base, sizeof(base), "%s", net->sig[n->sig].name);
    int nsup = support_size(m, f);
    if (nsup > MAX_SUPPORT || f < 0) return 0;
    int *xs = xmalloc((size_t)nsup * sizeof(int) + 1);

    /* an XOR of inputs: groups of up to four into nodes */
    int nx = xor_inputs(m, f, xs), k = 0;
    if (reg) {          /* Q itself is the T flip-flop's business */
        for (int a = 0; a < nx; a++)
            if (xs[a] != own) xs[k++] = xs[a];
        nx = k;
    }
    if (nx >= 3) {
        int group = nx > XOR_GROUP ? XOR_GROUP : nx - 1;
        XBdd p = XBDD_FALSE;
        for (int a = 0; a < group; a++) p = xbdd_xor(p, xbdd_var(xs[a]));
        XBdd rest = cofactor_set(f, xs, group, 0);
        int node = new_node(m, base, p);
        m->st->split_nodes++;
        n = &net->node[i];
        XBdd nf = xbdd_xor(rest, xbdd_var(net->node[node].sig));
        if (n->kind == XN_TFF) nf = xbdd_xor(nf, xbdd_var(own));
        n->f = nf;
        free(xs);
        return nf >= 0;
    }

    /* too many inputs: the inputs in the fewest terms go to nodes */
    XCover cover;
    xcover_init(&cover);
    if (nsup > m->opt->inputs && xc95_min_cover(f, 4 * m->opt->pterms, &cover) > 0) {
        int *sup = xmalloc((size_t)nsup * sizeof(int));
        int *count = xmalloc((size_t)nsup * sizeof(int));
        support_size(m, f);
        memcpy(sup, m->support, (size_t)nsup * sizeof(int));
        for (int c = 0; c < cover.n; c++)
            for (int l = cover.start[c]; l < cover.start[c + 1]; l++)
                for (int s = 0; s < nsup; s++)
                    if (sup[s] == cover.lit[l] >> 1) count[s]++;
        /* move the least used inputs (the last of equals) until it fits */
        char *moved = xmalloc((size_t)nsup);
        int n_moved = 0, done = 0;
        while (!done && n_moved < nsup) {
            int pick = -1;
            for (int s = 0; s < nsup; s++)
                if (!moved[s] && (pick < 0 || count[s] <= count[pick])) pick = s;
            moved[pick] = 1;
            n_moved++;
            /* groups: the cubes by their part over the kept inputs */
            int groups = 0, kept = nsup - n_moved;
            for (int c = 0; c < cover.n; c++) {
                int first = 1;
                for (int d = 0; d < c && first; d++) {
                    int same = 1;
                    for (int s = 0; s < nsup && same; s++) {
                        if (moved[s]) continue;
                        int lc = -1, ld = -1;
                        for (int l = cover.start[c]; l < cover.start[c + 1]; l++)
                            if (cover.lit[l] >> 1 == sup[s]) lc = cover.lit[l];
                        for (int l = cover.start[d]; l < cover.start[d + 1]; l++)
                            if (cover.lit[l] >> 1 == sup[s]) ld = cover.lit[l];
                        same = lc == ld;
                    }
                    first = !same;
                }
                groups += first;
            }
            done = kept + groups <= m->opt->inputs && groups <= cover.n && kept > 0;
        }
        if (!done) {
            free(moved);
            free(count);
            free(sup);
            xcover_clear(&cover);
            goto expansion;
        }
        /* f = sum over groups of (kept part) & g(moved inputs) */
        XBdd nf = XBDD_FALSE;
        char *used = xmalloc((size_t)cover.n);
        for (int c = 0; c < cover.n; c++) {
            if (used[c]) continue;
            XBdd kept_part = XBDD_TRUE, g = XBDD_FALSE;
            for (int l = cover.start[c]; l < cover.start[c + 1]; l++) {
                int s = 0;
                while (sup[s] != cover.lit[l] >> 1) s++;
                if (!moved[s]) kept_part = xbdd_and(kept_part, xbdd_lit(cover.lit[l] >> 1, cover.lit[l] & 1));
            }
            for (int d = c; d < cover.n; d++) {
                XBdd kd = XBDD_TRUE, md = XBDD_TRUE;
                for (int l = cover.start[d]; l < cover.start[d + 1]; l++) {
                    int s = 0;
                    while (sup[s] != cover.lit[l] >> 1) s++;
                    XBdd lit = xbdd_lit(cover.lit[l] >> 1, cover.lit[l] & 1);
                    if (moved[s]) md = xbdd_and(md, lit);
                    else kd = xbdd_and(kd, lit);
                }
                if (kd == kept_part) {
                    used[d] = 1;
                    g = xbdd_or(g, md);
                }
            }
            XBdd part = g;
            if (g >= 2 && !(xbdd_low(g) <= 1 && xbdd_high(g) <= 1)) {
                int node = new_node(m, base, g);
                m->st->split_nodes++;
                part = xbdd_var(net->node[node].sig);
            }
            nf = xbdd_or(nf, xbdd_and(kept_part, part));
        }
        free(used);
        free(moved);
        free(count);
        free(sup);
        xcover_free(&cover);
        free(xs);
        n = &net->node[i];
        if (n->kind == XN_TFF) nf = xbdd_xor(nf, xbdd_var(own));
        n->f = nf;
        return nf >= 0;
    }
expansion:
    xcover_free(&cover);

    /* expansion around the input that divides the terms best */
    int pick = -1, pick_cost = INT_MAX;
    nsup = support_size(m, f);
    memcpy(xs, m->support, (size_t)nsup * sizeof(int));
    for (int s = 0; s < nsup; s++) {
        if (reg && xs[s] == own) continue;
        int a = count_terms(m, xbdd_cofactor(f, xs[s], 0), 4 * m->opt->pterms);
        int b = count_terms(m, xbdd_cofactor(f, xs[s], 1), 4 * m->opt->pterms);
        int cost = (a < 0 ? 8 * m->opt->pterms : a) + (b < 0 ? 8 * m->opt->pterms : b);
        if (cost < pick_cost) {
            pick_cost = cost;
            pick = xs[s];
        }
    }
    free(xs);
    if (pick < 0) return 0;
    XBdd parts[2];
    for (int v = 0; v < 2; v++) {
        XBdd g = xbdd_cofactor(f, pick, v);
        XCover one;
        xcover_init(&one);
        if (g >= 2 && xc95_min_cover(g, 1, &one) != 1) {
            int node = new_node(m, base, g);
            m->st->split_nodes++;
            g = xbdd_var(net->node[node].sig);
        }
        xcover_free(&one);
        parts[v] = g;
    }
    XBdd nf = xbdd_ite(xbdd_var(pick), parts[1], parts[0]);
    n = &net->node[i];
    if (n->kind == XN_TFF) nf = xbdd_xor(nf, xbdd_var(own));
    n->f = nf;
    return nf >= 0;
}

/* ---- 4. forms ---- */

static void store_form(Map *m, int i, const Form *form)
{
    XNode *n = &m->net->node[i];
    n->reg = form->reg;
    n->inv = form->inv;
    xc95_min_cover(form->sum, 1 << 20, &n->sum);
    n->has_xor = form->xor_cube != XBDD_FALSE;
    xcover_clear(&n->xor_pt);
    if (n->has_xor) xc95_min_cover(form->xor_cube, 1, &n->xor_pt);
    (void)m;
}

/* A node that holds its own value q (a latch) changes without a glitch
 * only if the terms that keep it do not hand over through q: the part
 * that does not depend on q, f(q=0) & f(q=1), as terms without q, and q
 * with the terms of f(q=1). The same holds for the complement through
 * the macrocell's inverter, with !q and !f(q=0); the smaller is taken.
 * Returns 1 if stored, 0 if the node is no such node, -1 if neither
 * cover fits. */
static int holding_cover(Map *m, XBdd f, int q, int neg, XCover *out)
{
    XBdd f0 = xbdd_cofactor(f, q, 0), f1 = xbdd_cofactor(f, q, 1);
    XBdd hold = neg ? f0 : f1, both = xbdd_and(f0, f1);
    if (f0 < 0 || f1 < 0 || both < 0) return -1;
    XCover a, b;
    xcover_init(&a);
    xcover_init(&b);
    int na = xc95_min_cover(both, m->opt->pterms, &a);
    int nb = na < 0 ? -1 : xc95_min_cover(hold, m->opt->pterms + na, &b);
    int r = -1;
    if (nb >= 0) {
        xcover_copy(out, &a);
        for (int c = 0; c < b.n; c++) {
            XBdd cube;
            if (!cube_of(&b, c, &cube) || xbdd_and(cube, xbdd_not(both)) == XBDD_FALSE)
                continue;       /* the terms without q hold it already */
            int lits[MAX_SUPPORT + 1], k = 0, has_q = 0;
            for (int x = b.start[c]; x < b.start[c + 1] && k < MAX_SUPPORT; x++) {
                lits[k++] = b.lit[x];
                has_q |= b.lit[x] >> 1 == q;
            }
            if (!has_q) lits[k++] = 2 * q + neg;
            xcover_add(out, lits, k);
        }
        r = out->n <= m->opt->pterms ? out->n : -1;
    }
    xcover_free(&a);
    xcover_free(&b);
    return r;
}

static int map_holding(Map *m, int i)
{
    XNode *n = &m->net->node[i];
    int q = n->sig;
    if (is_register(n) || n->f < 2 || !xbdd_depends(n->f, q)) return 0;
    XBdd f0 = xbdd_cofactor(n->f, q, 0), f1 = xbdd_cofactor(n->f, q, 1);
    if (f0 < 0 || f1 < 0 || xbdd_and(f0, xbdd_not(f1)) != XBDD_FALSE) return 0;
    if (support_size(m, n->f) > m->opt->inputs) return -1;
    XCover pos, neg;
    xcover_init(&pos);
    xcover_init(&neg);
    int tp = holding_cover(m, n->f, q, 0, &pos);
    int tn = holding_cover(m, xbdd_not(n->f), q, 1, &neg);
    int r = -1;
    if (tp >= 0 || tn >= 0) {
        int inv = tn >= 0 && (tp < 0 || tn < tp);
        n->reg = 0;
        n->inv = inv;
        n->has_xor = 0;
        xcover_clear(&n->xor_pt);
        xcover_copy(&n->sum, inv ? &neg : &pos);
        r = 1;
    }
    xcover_free(&pos);
    xcover_free(&neg);
    return r;
}

static int map_node(Map *m, int i)
{
    XNode *n = &m->net->node[i];
    int reg = is_register(n);
    XBdd target = reg ? next_value(n) : n->f;
    Form form;
    if (target < 0) return 0;
    int held = map_holding(m, i);
    if (held) return held > 0;
    if (reg && n->c[XC_CE].kind == XCT_PT) {
        /* a clock enable on its product term, or folded into the data
         * when that takes no more terms: the folded form leaves the term
         * free for reset or set */
        XBdd q = xbdd_var(n->sig), ce = n->ctl[XC_CE];
        XBdd f = n->kind == XN_TFF ? xbdd_and(ce, n->f) : xbdd_ite(ce, n->f, q);
        XBdd folded = n->kind == XN_TFF ? xbdd_xor(f, q) : f;
        Form a, b;
        int ta = best_form(m, target, n->sig, m->opt->pterms, &a);
        int tb = folded < 0 ? -1 : best_form(m, folded, n->sig, ta >= 0 ? ta + 1 : m->opt->pterms, &b);
        if (tb >= 0 && support_size(m, folded) <= m->opt->inputs) {
            n->f = f;
            n->ctl[XC_CE] = XBDD_NONE;
            n->c[XC_CE].kind = XCT_NONE;
            xcover_clear(&n->c[XC_CE].pt);
        }
    }
    for (int round = 0; round < 1000; round++) {
        n = &m->net->node[i];
        target = reg ? next_value(n) : n->f;
        int t = best_form(m, target, reg ? n->sig : -1, m->opt->pterms, &form);
        if (t >= 0 && support_size(m, target) <= m->opt->inputs) {
            store_form(m, i, &form);
            return 1;
        }
        if (!split(m, i)) return 0;
    }
    return 0;
}

/* A gated node keeps its output enable on the interconnect (XC9500) only
 * where that takes fewer terms, the enable's term included, than its
 * value as a plain function, f | !oe; it is one otherwise. */
static void gate_choice(Map *m, int i)
{
    XNode *n = &m->net->node[i];
    if (!n->gated) return;
    XBdd oe = n->ctl[XC_OE], plain = xc95_node_value(n);
    XCover c;
    int inv, keep = 0;
    xcover_init(&c);
    int single = oe >= 2 && single_term(oe, 0, &c, &inv);
    xcover_free(&c);
    if (single && plain >= 0 && n->f >= 0 && !(n->f >= 2 && xbdd_depends(n->f, n->sig))) {
        Form a, b;
        int tg = best_form(m, n->f, -1, m->opt->pterms, &a);
        int tp = tg >= 0 ? best_form(m, plain, -1, tg + 1, &b) : 0;
        keep = tg >= 0 && tp < 0;
    }
    if (!keep) xc95_ungate(n);
}

/* ---- 5b. resubstitution ---- */

#define RESUB_INPUTS 64     /* functions of more inputs are left as they are */

/* f with the variables vars taken out: their OR (all: AND) over both values */
static XBdd quantify(XBdd f, const int *vars, int n, int all)
{
    for (int k = 0; k < n && f >= 0; k++) {
        XBdd a = xbdd_cofactor(f, vars[k], 0), b = xbdd_cofactor(f, vars[k], 1);
        if (a < 0 || b < 0) return -1;
        f = all ? xbdd_and(a, b) : xbdd_or(a, b);
    }
    return f;
}

/* f as a function of g (the variable gv) and the variables outside xs,
 * the support of g, or -1 if f reads xs other than through g */
static XBdd through(XBdd f, XBdd g, int gv, const int *xs, int nx)
{
    XBdd ng = xbdd_not(g);
    XBdd on = quantify(xbdd_and(g, f), xs, nx, 0), on_all = quantify(xbdd_or(ng, f), xs, nx, 1);
    if (on < 0 || on != on_all) return -1;
    XBdd off = quantify(xbdd_and(ng, f), xs, nx, 0), off_all = quantify(xbdd_or(g, f), xs, nx, 1);
    if (off < 0 || off != off_all) return -1;
    return xbdd_ite(xbdd_var(gv), on, off);
}

/* the combinational node whose value signal s is, -1 */
static int comb_node(const XNet *net, int s)
{
    if (net->sig[s].kind != XS_NODE) return -1;
    int j = net->sig[s].node;
    if (j < 0 || net->node[j].dead || is_register(&net->node[j]) || net->node[j].kind != XN_COMB ||
        net->node[j].gated)
        return -1;
    if (net->node[j].f < 2 || xbdd_depends(net->node[j].f, s)) return -1;
    return j;
}

typedef struct {
    int **sup, *n_sup;      /* per node: the signals its function reads */
    int *level;             /* combinational nodes from a pin or register */
    int *height;            /* combinational nodes after it to a pin or register */
    int depth;              /* the most levels of any path */
} Levels;

static int level_of(const XNet *net, Levels *v, int i)
{
    if (v->level[i] >= 0) return v->level[i];
    v->level[i] = 1;        /* against loops */
    int l = 0;
    for (int k = 0; k < v->n_sup[i]; k++) {
        int j = comb_node(net, v->sup[i][k]);
        if (j >= 0 && j != i) {
            int x = level_of(net, v, j);
            if (x > l) l = x;
        }
    }
    return v->level[i] = l + 1;
}

static int height_of(const XNet *net, Levels *v, int i, int **readers, int *n_readers)
{
    if (v->height[i] >= 0) return v->height[i];
    v->height[i] = 0;
    int h = 0;
    if (comb_node(net, net->node[i].sig) == i)
        for (int k = 0; k < n_readers[i]; k++) {
            int r = readers[i][k];
            if (comb_node(net, net->node[r].sig) != r) continue;
            int x = 1 + height_of(net, v, r, readers, n_readers);
            if (x > h) h = x;
        }
    return v->height[i] = h;
}

static void levels(Map *m, Levels *v)
{
    XNet *net = m->net;
    int n = net->n_node;
    int **readers = xmalloc((size_t)n * sizeof(int *)), *n_readers = xmalloc((size_t)n * sizeof(int));
    for (int i = 0; i < n; i++) {
        v->level[i] = v->height[i] = -1;
        free(v->sup[i]);
        v->sup[i] = NULL;
        v->n_sup[i] = 0;
        const XNode *x = &net->node[i];
        if (x->dead) continue;
        XBdd f = is_register(x) ? next_value(x) : x->f;
        int ns = support_size(m, f);
        if (ns > MAX_SUPPORT) ns = 0;
        v->sup[i] = xmalloc((size_t)(ns + 1) * sizeof(int));
        memcpy(v->sup[i], m->support, (size_t)ns * sizeof(int));
        v->n_sup[i] = ns;
    }
    for (int i = 0; i < n; i++)
        for (int k = 0; k < v->n_sup[i]; k++) {
            int s = v->sup[i][k], j = net->sig[s].kind == XS_NODE ? net->sig[s].node : -1;
            if (j < 0 || j == i) continue;
            readers[j] = realloc(readers[j], (size_t)(n_readers[j] + 1) * sizeof(int));
            if (!readers[j]) exit(2);
            readers[j][n_readers[j]++] = i;
        }
    v->depth = 0;
    for (int i = 0; i < n; i++) {
        if (net->node[i].dead || comb_node(net, net->node[i].sig) != i) continue;
        int d = level_of(net, v, i) + height_of(net, v, i, readers, n_readers);
        if (d > v->depth) v->depth = d;
    }
    for (int i = 0; i < n; i++) free(readers[i]);
    free(readers);
    free(n_readers);
}

/* does node j read signal s, through combinational nodes? */
static int reads(const XNet *net, const Levels *v, int j, int s, char *seen)
{
    if (seen[j]) return 0;
    seen[j] = 1;
    for (int k = 0; k < v->n_sup[j]; k++) {
        int t = v->sup[j][k];
        if (t == s) return 1;
        int c = comb_node(net, t);
        if (c >= 0 && reads(net, v, c, s, seen)) return 1;
    }
    return 0;
}

/* the terms of node i as mapped: its sum and XOR term */
static int node_terms(const XNode *n)
{
    return n->sum.n + n->has_xor;
}

/* Every function that reads all the inputs of another combinational
 * node, and those only through that node's value, may read the node
 * instead: f(x, y) = h(g(x), y). It does where h takes fewer terms and
 * no path gets more combinational nodes than the longest one has. */
static void resubstitute(Map *m)
{
    XNet *net = m->net;
    int n = net->n_node;
    Levels v;
    v.sup = xmalloc((size_t)n * sizeof(int *));
    v.n_sup = xmalloc((size_t)n * sizeof(int));
    v.level = xmalloc((size_t)n * sizeof(int));
    v.height = xmalloc((size_t)n * sizeof(int));
    char *seen = xmalloc((size_t)n), *in = xmalloc((size_t)net->n_sig);
    levels(m, &v);
    for (int i = 0; i < n; i++) {
        XNode *x = &net->node[i];
        if (x->dead || x->kind == XN_LATCH || node_terms(x) < 3) continue;
        if (!is_register(x) && comb_node(net, x->sig) != i) continue;
        if (v.n_sup[i] > RESUB_INPUTS) continue;
        for (;;) {
            x = &net->node[i];
            int reg = is_register(x), cur = node_terms(x), best_g = -1;
            Form best;
            XBdd best_f = -1;
            for (int k = 0; k < v.n_sup[i]; k++) in[v.sup[i][k]] = 1;
            for (int g = 0; g < n; g++) {
                if (g == i || comb_node(net, net->node[g].sig) != g || v.n_sup[g] < 2) continue;
                if (in[net->node[g].sig]) continue;
                int all = 1;
                for (int k = 0; k < v.n_sup[g] && all; k++) all = in[v.sup[g][k]];
                if (!all) continue;
                /* no longer paths, no loop */
                int h = reg ? 0 : v.height[i] < 0 ? 0 : v.height[i];
                if (v.level[g] + 1 + h > v.depth) continue;
                memset(seen, 0, (size_t)n);
                if (reads(net, &v, g, x->sig, seen)) continue;
                XBdd f = through(x->f, net->node[g].f, net->node[g].sig, v.sup[g], v.n_sup[g]);
                if (f < 0) continue;
                XBdd old = x->f;
                x->f = f;
                XBdd target = reg ? next_value(x) : f;
                Form form;
                int limit = (best_g >= 0 ? best.terms : cur) - 1;
                int t = limit >= 0 && target >= 0 ? best_form(m, target, reg ? x->sig : -1, limit, &form) : -1;
                x->f = old;
                if (t >= 0 && t < cur && (best_g < 0 || t < best.terms)) {
                    best = form;
                    best_g = g;
                    best_f = f;
                }
            }
            for (int k = 0; k < v.n_sup[i]; k++) in[v.sup[i][k]] = 0;
            if (best_g < 0) break;
            x->f = best_f;
            store_form(m, i, &best);
            levels(m, &v);
        }
    }
    for (int i = 0; i < n; i++) free(v.sup[i]);
    free(v.sup);
    free(v.n_sup);
    free(v.level);
    free(v.height);
    free(seen);
    free(in);
}

/* ---- 6. global nets ---- */

typedef struct {
    int sig, inv, users, req;
} Cand;

static int cand_cmp(const XNet *net, const Cand *a, const Cand *b)
{
    if (a->req != b->req) return b->req - a->req;
    if (a->users != b->users) return b->users - a->users;
    int c = strcmp(net->sig[a->sig].name, net->sig[b->sig].name);
    return c ? c : a->inv - b->inv;
}

static void choose(const XNet *net, Cand *c, int n, int keep)
{
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && cand_cmp(net, &c[j], &c[j - 1]) < 0; j--) {
            Cand t = c[j];
            c[j] = c[j - 1];
            c[j - 1] = t;
        }
    (void)keep;
}

static void globals(Map *m)
{
    XNet *net = m->net;
    XMapStats *st = m->st;
    Cand *cand = xmalloc((size_t)(net->n_sig * 2 + 1) * sizeof(Cand));
    int kinds[3][2] = { { XC_CLK, -1 }, { XC_AR, XC_AP }, { XC_OE, -1 } };
    for (int g = 0; g < 3; g++) {
        int nc = 0;
        for (int i = 0; i < net->n_node; i++) {
            XNode *n = &net->node[i];
            if (n->dead) continue;
            for (int q = 0; q < 2; q++) {
                int k = kinds[g][q];
                if (k < 0 || n->c[k].kind != XCT_GLOBAL) continue;
                /* a reset and a set share the global net with one polarity;
                 * clocks and output enables are inverted per macrocell, on
                 * the XC9500 per global net */
                int inv = g == 1 || m->opt->xc9500 ? n->c[k].inv : 0, j;
                for (j = 0; j < nc && !(cand[j].sig == n->c[k].sig && cand[j].inv == inv); j++) {}
                if (j == nc) cand[nc++] = (Cand){ n->c[k].sig, inv, 0, 0 };
                cand[j].users++;
                cand[j].req |= n->global_req[k];
            }
        }
        choose(net, cand, nc, 0);
        int limit = g == 0 ? m->opt->n_gck : g == 1 ? 1 : m->opt->n_gts;
        if (g == 0) {
            st->n_gck = nc < limit ? nc : limit;
            for (int j = 0; j < st->n_gck; j++) {
                st->gck[j] = cand[j].sig;
                st->gck_inv[j] = cand[j].inv;
            }
        } else if (g == 1) {
            st->gsr = nc ? cand[0].sig : -1;
            st->gsr_inv = nc ? cand[0].inv : 0;
        } else {
            st->n_gts = nc < limit ? nc : limit;
            for (int j = 0; j < st->n_gts; j++) {
                st->gts[j] = cand[j].sig;
                st->gts_inv[j] = cand[j].inv;
            }
        }
        /* the users of the others get a product term */
        for (int i = 0; i < net->n_node; i++) {
            XNode *n = &net->node[i];
            if (n->dead) continue;
            for (int q = 0; q < 2; q++) {
                int k = kinds[g][q];
                if (k < 0 || n->c[k].kind != XCT_GLOBAL) continue;
                int on = 0;
                int x = m->opt->xc9500;
                if (g == 0)
                    for (int j = 0; j < st->n_gck; j++)
                        on |= st->gck[j] == n->c[k].sig && (!x || st->gck_inv[j] == n->c[k].inv);
                if (g == 1) on = st->gsr == n->c[k].sig && st->gsr_inv == n->c[k].inv;
                if (g == 2)
                    for (int j = 0; j < st->n_gts; j++)
                        on |= st->gts[j] == n->c[k].sig && (!x || st->gts_inv[j] == n->c[k].inv);
                if (on) continue;
                int lit = 2 * n->c[k].sig + n->c[k].inv;
                n->c[k].kind = XCT_PT;
                n->c[k].inv = 0;
                xcover_clear(&n->c[k].pt);
                xcover_add(&n->c[k].pt, &lit, 1);
            }
        }
    }
    free(cand);
}

/* ---- 7. the check ---- */

typedef struct {
    Map *m;
    XBdd *memo;             /* per signal: the expanded value, or -3 not yet */
    char *busy;
    int mapped;             /* expanding the mapped side */
    int failed;
} Expand;

static XBdd cover_value(const XCover *c)
{
    return xcover_bdd(c);
}

/* the value of a combinational node as its macrocell gives it */
static XBdd mapped_value(const XNode *n)
{
    XBdd v = cover_value(&n->sum);
    if (n->inv) v = xbdd_not(v);
    if (n->has_xor) v = xbdd_xor(v, cover_value(&n->xor_pt));
    if (n->gated && n->c[XC_OE].kind == XCT_PT)
        v = xbdd_or(v, xbdd_not(cover_value(&n->c[XC_OE].pt)));
    return v;
}

static XBdd mapped_next(const XNode *n)
{
    XBdd v = mapped_value(n), q = xbdd_var(n->sig);
    if (n->reg == 2) v = xbdd_xor(v, q);
    if (n->c[XC_CE].kind == XCT_PT) v = xbdd_ite(cover_value(&n->c[XC_CE].pt), v, q);
    return v;
}

static XBdd expand(Expand *e, XBdd f);

static XBdd expand_sig(Expand *e, int s)
{
    XNet *net = e->m->net;
    XSig *sig = &net->sig[s];
    if (sig->kind == XS_WAND && e->mapped) {
        /* the AND of its macrocell outputs */
        XBdd r = XBDD_TRUE;
        for (int l = 0; l < xcover_lits(&sig->wand) && r >= 0; l++) {
            int m = sig->wand.lit[l] >> 1;
            XBdd v = expand_sig(e, m);
            if (v < 0) return XBDD_FAIL;
            r = xbdd_and(r, sig->wand.lit[l] & 1 ? xbdd_not(v) : v);
        }
        return r;
    }
    if ((sig->kind != XS_NODE && sig->kind != XS_WAND) || sig->node < 0) return xbdd_var(s);
    const XNode *n = &net->node[sig->node];
    if (!e->mapped && n->dead && n->absorbed_by)
        return xbdd_lit(net->node[n->absorbed_by - 1].sig, net->node[n->absorbed_by - 1].absorbed_inv);
    int comb = e->mapped ? !n->dead && !is_register(n) : n->orig_kind == XN_COMB;
    if (e->mapped && n->dead) {
        e->failed = 1;      /* a collapsed node is still used */
        return XBDD_FAIL;
    }
    if (!comb) return xbdd_var(s);
    XBdd f = e->mapped ? mapped_value(n) : n->orig_f;
    if (f >= 2 && xbdd_depends(f, s)) return xbdd_var(s);   /* holds itself */
    if (e->memo[s] != -3) return e->memo[s];
    if (e->busy[s]) {
        e->failed = 1;      /* a loop through several nodes */
        return XBDD_FAIL;
    }
    e->busy[s] = 1;
    XBdd r = expand(e, f);
    e->busy[s] = 0;
    e->memo[s] = r;
    return r;
}

static XBdd expand(Expand *e, XBdd f)
{
    if (f < 2) return f;
    int n = xbdd_support(f, e->m->support, MAX_SUPPORT);
    if (n > MAX_SUPPORT) return XBDD_FAIL;
    int *sup = xmalloc((size_t)n * sizeof(int) + 1);
    memcpy(sup, e->m->support, (size_t)n * sizeof(int));
    for (int i = 0; i < n && f >= 0; i++) {
        int s = sup[i];
        XBdd v = expand_sig(e, s);
        if (v < 0) {
            f = XBDD_FAIL;
            break;
        }
        if (v != xbdd_var(s)) f = xbdd_compose(f, s, v);
    }
    free(sup);
    return f;
}

static XBdd mapped_ctl(const Map *m, const XNode *n, int k)
{
    const XCtl *c = &n->c[k];
    XBdd f;
    if (c->kind == XCT_NONE) return k == XC_AR || k == XC_AP ? XBDD_FALSE : XBDD_TRUE;
    if (c->kind == XCT_GLOBAL && (k == XC_AR || k == XC_AP))
        return xbdd_lit(c->sig, m->st->gsr_inv);
    f = c->kind == XCT_GLOBAL ? xbdd_var(c->sig) : cover_value(&c->pt);
    return c->inv ? xbdd_not(f) : f;
}

static XBdd orig_ctl(const XNode *n, int k)
{
    XBdd f = n->orig_ctl[k];
    if (f == XBDD_NONE) return k == XC_AR || k == XC_AP ? XBDD_FALSE : XBDD_TRUE;
    return f;
}

static int same(Expand *a, Expand *b, XBdd fa, XBdd fb)
{
    XBdd x = expand(a, fa), y = expand(b, fb);
    if (x < 0 || y < 0) return -1;
    return x == y;
}

static int check(Map *m, char *what, size_t size)
{
    XNet *net = m->net;
    Expand a = { m, NULL, NULL, 0, 0 }, b = { m, NULL, NULL, 1, 0 };
    a.memo = xmalloc((size_t)net->n_sig * sizeof(XBdd));
    b.memo = xmalloc((size_t)net->n_sig * sizeof(XBdd));
    a.busy = xmalloc((size_t)net->n_sig);
    b.busy = xmalloc((size_t)net->n_sig);
    for (int s = 0; s < net->n_sig; s++) a.memo[s] = b.memo[s] = -3;
    int bad = 0;
    for (int i = 0; i < net->n_node && !bad; i++) {
        const XNode *n = &net->node[i];
        if (n->added || (n->dead && !n->pad)) continue;
        const char *name = net->sig[n->sig].name;
        /* the logic of the node: its own, or that of the node it took over */
        const XNode *o = n->absorbed ? &net->node[n->absorbed - 1] : n;
        int inv = n->absorbed ? n->absorbed_inv : 0;
        int r = 1;
        if (n->absorbed) r = same(&a, &b, n->orig_f, xbdd_var(n->sig));
        if (r == 1 && (o->orig_kind == XN_DFF || o->orig_kind == XN_TFF)) {
            XBdd q = xbdd_var(o->sig), d = o->orig_kind == XN_TFF ? xbdd_xor(o->orig_f, q) : o->orig_f;
            if (o->orig_ctl[XC_CE] != XBDD_NONE) d = xbdd_ite(o->orig_ctl[XC_CE], d, q);
            if (inv) d = xbdd_not(d);
            r = same(&a, &b, d, mapped_next(n));
            if (r == 1) r = same(&a, &b, orig_ctl(o, XC_CLK), mapped_ctl(m, n, XC_CLK));
            if (r == 1) r = same(&a, &b, orig_ctl(o, XC_AR), mapped_ctl(m, n, inv ? XC_AP : XC_AR));
            if (r == 1) r = same(&a, &b, orig_ctl(o, XC_AP), mapped_ctl(m, n, inv ? XC_AR : XC_AP));
        } else if (r == 1) {
            XBdd f = o->orig_f;
            if (inv) f = xbdd_not(f);
            r = same(&a, &b, f, mapped_value(n));
        }
        if (r == 1 && n->pad) r = same(&a, &b, orig_ctl(n, XC_OE), mapped_ctl(m, n, XC_OE));
        a.failed = b.failed = 0;
        if (r == 1) m->st->checked++;
        else if (r < 0) m->st->unchecked++;
        else {
            snprintf(what, size, "%s", name);
            bad = 1;
        }
    }
    free(a.memo);
    free(b.memo);
    free(a.busy);
    free(b.busy);
    return !bad;
}

/* ---- the whole ---- */

void xc95_map_defaults(XMapOptions *opt)
{
    opt->pterms = 36;
    opt->inputs = 54;
    opt->density = 0;
    opt->n_gck = 3;
    opt->n_gts = 4;
    opt->check = 1;
    opt->interconnect = 1;
}

int xc95_map(XNet *net, const XMapOptions *opt, XMapStats *st)
{
    Map m = { net, opt, st, 0, xmalloc(MAX_SUPPORT * sizeof(int)), { NULL, 0, 0 } };
    memset(st, 0, sizeof(*st));
    st->gsr = -1;
    latches(&m);
    for (int i = 0; i < net->n_node; i++) {
        XNode *n = &net->node[i];
        /* only the XC9500 interconnect gates a node */
        if (!opt->interconnect || !opt->xc9500) xc95_ungate(n);
        n->orig_kind = n->kind;
        n->orig_f = xc95_node_value(n);
        for (int k = 0; k < XC_COUNT; k++) n->orig_ctl[k] = n->ctl[k];
    }
    /* A fan-in list contains each signal at most once. */
    IntList fanin = { xmalloc((size_t)net->n_sig * sizeof(int)), 0, net->n_sig };
    int *readers = xmalloc((size_t)net->n_sig * sizeof(int));
    unused(&m, &fanin, readers);
    collapse(&m);
    absorb(&m, &fanin, readers);
    free(readers);
    free(fanin.v);
    int ok = 1;
    for (int i = 0; i < net->n_node && ok; i++) {
        if (net->node[i].dead) continue;
        gate_choice(&m, i);
        controls(&m, i);
        if (!map_node(&m, i)) {
            fprintf(stderr, "xc95fit: %s: the logic of %s %s\n", net->source,
                    net->sig[net->node[i].sig].name,
                    xbdd_full() ? "is too large to work with" : "cannot be mapped");
            ok = 0;
        }
    }
    if (ok) resubstitute(&m);
    if (ok) globals(&m);
    if (ok && opt->interconnect && opt->xc9500) xc95_wired_and(net, st);
    for (int i = 0; i < net->n_node && ok; i++) {
        const XNode *n = &net->node[i];
        if (n->dead) continue;
        st->macrocells++;
        st->gated += n->gated;
        st->registers += n->reg != 0;
        st->sum_terms += n->sum.n;
        st->xor_terms += n->has_xor;
        for (int k = 0; k < XC_COUNT; k++) st->control_terms += n->c[k].kind == XCT_PT;
    }
    st->pterms = st->sum_terms + st->xor_terms + st->control_terms;
    if (ok && opt->check) {
        char what[300];
        if (!check(&m, what, sizeof(what))) {
            fprintf(stderr, "xc95fit: %s: internal error: the mapped logic of %s differs from the "
                    "design\n", net->source, what);
            ok = 0;
        }
    }
    free(m.support);
    free(m.ctl_nodes.v);
    return ok;
}

/* ---- output ---- */

static void write_cube(FILE *fp, const XNet *net, const XCover *c, int i)
{
    if (c->start[i] == c->start[i + 1]) {
        fputs("1", fp);
        return;
    }
    for (int l = c->start[i]; l < c->start[i + 1]; l++)
        fprintf(fp, "%s%s%s", l > c->start[i] ? " & " : "", c->lit[l] & 1 ? "!" : "",
                net->sig[c->lit[l] >> 1].name);
}

static void write_ctl(FILE *fp, const XNet *net, const XMapStats *st, const XNode *n, int k)
{
    static const char *const names[] = { "clk", "ce", "ar", "ap", "oe" };
    const XCtl *c = &n->c[k];
    if (c->kind == XCT_NONE) return;
    fprintf(fp, "    %s ", names[k]);
    if (c->kind == XCT_GLOBAL) {
        const char *g = k == XC_CLK ? "gck" : k == XC_OE ? "gts" : "gsr";
        fprintf(fp, "%s %s", g, net->sig[c->sig].name);
        (void)st;
    } else {
        fputs("pt ", fp);
        write_cube(fp, net, &c->pt, 0);
    }
    fprintf(fp, "%s\n", c->inv ? " inv" : "");
}

void xc95_map_write(FILE *fp, const XNet *net, const XMapStats *st)
{
    fprintf(fp, "# xc95fit mapped netlist of %s\n", net->source ? net->source : "");
    if (net->device[0]) fprintf(fp, "device %s\n", net->device);
    for (int s = 0; s < net->n_sig; s++) {
        const XSig *sig = &net->sig[s];
        if (sig->kind == XS_PAD_IN) {
            int used = 0;
            for (int i = 0; i < net->n_node && !used; i++) {
                const XNode *n = &net->node[i];
                if (n->dead) continue;
                for (int c = 0; c < xcover_lits(&n->sum) && !used; c++) used = n->sum.lit[c] >> 1 == s;
                for (int c = 0; n->has_xor && c < xcover_lits(&n->xor_pt); c++) used |= n->xor_pt.lit[c] >> 1 == s;
                for (int k = 0; k < XC_COUNT; k++) {
                    used |= n->c[k].kind == XCT_GLOBAL && n->c[k].sig == s;
                    for (int c = 0; n->c[k].kind == XCT_PT && c < xcover_lits(&n->c[k].pt); c++)
                        used |= n->c[k].pt.lit[c] >> 1 == s;
                }
            }
            fprintf(fp, "input %s", sig->name);
            if (sig->pin) fprintf(fp, " pin %d", sig->pin);
            fprintf(fp, "%s\n", used ? "" : " unused");
        } else if (sig->kind == XS_PAD_READ) {
            fprintf(fp, "padread %s\n", sig->name);
        } else if (sig->kind == XS_WAND) {
            fprintf(fp, "wand %s = ", sig->name);
            write_cube(fp, net, &sig->wand, 0);
            fputc('\n', fp);
        }
    }
    for (int j = 0; j < st->n_gck; j++)
        fprintf(fp, "global gck %s%s\n", net->sig[st->gck[j]].name, st->gck_inv[j] ? " inv" : "");
    if (st->gsr >= 0) fprintf(fp, "global gsr %s%s\n", net->sig[st->gsr].name, st->gsr_inv ? " inv" : "");
    for (int j = 0; j < st->n_gts; j++)
        fprintf(fp, "global gts %s%s\n", net->sig[st->gts[j]].name, st->gts_inv[j] ? " inv" : "");
    for (int i = 0; i < net->n_node; i++) {
        const XNode *n = &net->node[i];
        if (n->dead) continue;
        const XSig *sig = &net->sig[n->sig];
        fprintf(fp, "mc %s %s", sig->name, n->reg == 0 ? "comb" : n->reg == 1 ? "d" : "t");
        if (n->pad) {
            fprintf(fp, " pad");
            if (sig->pin) fprintf(fp, " pin %d", sig->pin);
        }
        if (n->out_inv) fprintf(fp, " outinv");
        if (n->gated) fprintf(fp, " gated");
        if (n->reg && n->init) fprintf(fp, " init");
        fprintf(fp, " terms %d\n", n->sum.n + n->has_xor);
        fprintf(fp, "    sum%s", n->inv ? " inv" : "");
        if (!n->sum.n) fputs(" 0", fp);
        for (int c = 0; c < n->sum.n; c++) {
            fputs(c ? " | " : " ", fp);
            write_cube(fp, net, &n->sum, c);
        }
        fputc('\n', fp);
        if (n->has_xor) {
            fputs("    xor ", fp);
            write_cube(fp, net, &n->xor_pt, 0);
            fputc('\n', fp);
        }
        for (int k = 0; k < XC_LE; k++) write_ctl(fp, net, st, n, k);
        if (n->absorbed)
            fprintf(fp, "    takes %s%s\n", n->absorbed_inv ? "!" : "",
                    net->sig[net->node[n->absorbed - 1].sig].name);
    }
    fprintf(fp, "# macrocells %d, registers %d, product terms %d (sum %d, xor %d, control %d)\n",
            st->macrocells, st->registers, st->pterms, st->sum_terms, st->xor_terms,
            st->control_terms);
    fprintf(fp, "# unused %d, collapsed %d, split nodes %d, control nodes %d, checked %d, unchecked %d\n",
            st->unused, st->collapsed, st->split_nodes, st->control_nodes, st->checked, st->unchecked);
    if (st->wired || st->gated)
        fprintf(fp, "# wired ANDs %d (saving %d macrocells, %d product terms), gated nodes %d\n", st->wired,
                st->wired_mcs, st->wired_pts, st->gated);
}
