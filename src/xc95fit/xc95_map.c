/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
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
 *    per five product terms, do not grow. With opt->expanders a buried
 *    node of one product term, or its complement (a MAX 7000 shared
 *    expander, which needs no macrocell), is substituted only where its
 *    users need no more macrocells and no more terms. opt->cell_rows
 *    counts the macrocells of a function by the terms its sum may use
 *    beside the controls, a node that holds its value by its holding
 *    cover; then a substitution that saves no macrocell must not add
 *    terms either. A pin that only buffers or inverts a register or a
 *    latch no other node reads takes that node over; with
 *    opt->pad_takes any node, the other readers reading the pin's node
 *    instead (the first or the last pad that buffers it; where the last
 *    cannot take it, the last of the others that can).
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
 *    enable's own term (with opt->cell_rows: only where that saves a
 *    macrocell). opt->ce_term keeps a single-term clock enable on the
 *    XC9500 too.
 * 4. The form of each function, the one with the fewest product terms
 *    (the first of equals in this order): the sum or its complement
 *    (the macrocell's inverter); the same XORed with a single product
 *    term (the XOR term), the term being a single input or a term of the
 *    plain sum; for a register the same for T = D ^ Q (not with an XOR
 *    term under opt->t_plain). With opt->cell_rows the XOR term may also
 *    be any two literals of a small function, a term of a sum longer
 *    than opt->pterms or the literals that all terms of the function or
 *    of its complement share, and a form without XOR term is taken where
 *    it needs no more macrocells. A node that holds its own value gets a
 *    cover without glitches instead (map_holding); with opt->cell_rows a
 *    node the design numbers (XSig.number) keeps its own form where that
 *    takes fewer macrocells.
 * 5. A function that still does not fit is split: an XOR of inputs
 *    (f = x1 ^ .. ^ xk ^ g) into XOR nodes of up to four inputs, a
 *    function of too many inputs by moving the less used inputs into
 *    nodes, a function of a few inputs and of a function g of the
 *    others alone (such as a carry) by making g a node, shared by the
 *    functions that read the same g (bound_split()), anything else by
 *    expansion around the input that best divides its terms. The parts
 *    are mapped like the other nodes.
 *    Then a function that reads all the inputs of a combinational node,
 *    and those only through the node's value, reads the node instead,
 *    where that takes fewer terms and no path gets more levels than the
 *    longest one has (resubstitution).
 * 6. Global nets: per kind the candidates used most (the design's
 *    requests first, then by name); the others use product terms.
 * 7. XC9500: a combinational node whose function is a single product
 *    term of macrocell outputs becomes a wired AND of the interconnect
 *    (xc95_uim.c), which needs no macrocell. With opt->wired_reads a
 *    term that reads several macrocell outputs nothing else reads takes
 *    their wired AND on one block input.
 * 8. The check: every function of the mapped netlist, built back from
 *    its product terms, is compared with the design's, first with the
 *    combinational nodes the mapping kept read as signals on both sides
 *    (each is checked itself), and where they differ so, both expanded
 *    through their combinational nodes down to pins and registers.
 *
 * All orders are those of the netlist, so the result does not depend on
 * anything but the design and the options.
 */
#include "xc95_net.h"
#include "xc95_min.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SUPPORT 4096
#define XOR_GROUP 4
#define MAX_XOR_CUBES 8
#define XOR_LIT_PAIRS 10    /* functions whose XOR term may be any two literals */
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
    XBdd *bound_f;          /* the functions of the nodes bound_split() made */
    int *bound_sig;
    int n_bound, cap_bound;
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

static int cube_or_complement(XBdd f);

/* signal s is a shared expander (opt->expander_inputs): a buried
 * combinational node of one product term or its complement that does
 * not read itself */
static int expander_sig(Map *m, int s)
{
    const XNet *net = m->net;
    if (!m->opt->expander_inputs || net->sig[s].kind != XS_NODE || net->sig[s].node < 0) return 0;
    const XNode *n = &net->node[net->sig[s].node];
    XBdd v = n->f;
    return !n->dead && !n->pad && n->kind == XN_COMB && v >= 2 && n->ctl[XC_OE] == XBDD_NONE &&
           !xbdd_depends(v, s) && cube_or_complement(v);
}

/* the inputs of f a macrocell reads: its support, with
 * opt->expander_inputs a shared expander counting as the inputs of its
 * term (a MAX 7000 LAB reads those, not the expander) */
static int input_count(Map *m, XBdd f)
{
    int n = support_size(m, f);
    if (!m->opt->expander_inputs || n > MAX_SUPPORT) return n;
    int *sup = xmalloc((size_t)n * sizeof(int) + 1);
    memcpy(sup, m->support, (size_t)n * sizeof(int));
    IntList all = { NULL, 0, 0 };
    for (int i = 0; i < n; i++) {
        if (!expander_sig(m, sup[i])) {
            list_add(&all, sup[i]);
            continue;
        }
        const XNode *x = &m->net->node[m->net->sig[sup[i]].node];
        int k = support_size(m, x->f);
        for (int j = 0; j < k && j < MAX_SUPPORT; j++) list_add(&all, m->support[j]);
    }
    int count = all.n;
    if (n > m->opt->inputs && count <= m->opt->inputs) m->st->expander_choices++;
    free(all.v);
    free(sup);
    return count;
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
static int form_cells(Map *m, const XNode *n, const Form *form);

static int best_form(Map *m, XBdd target, int own, int max, Form *best, const XNode *node)
{
    XCover tmp, plain;
    xcover_init(&tmp);
    xcover_init(&plain);
    best->terms = -1;
    /* the forms without an XOR term: with opt->cell_rows one of them is
     * taken where it needs no more macrocells than the form of fewest
     * terms */
    Form flat[2];
    int n_flat = 0;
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
            flat[n_flat++] = *best;
            xcover_copy(&plain, &tmp);
        }
        /* the XOR term: a single input, a term of the sum of either
         * polarity, or the literals two such terms have in common */
        int nsup = support_size(m, g);
        int *sup = xmalloc((size_t)(nsup < MAX_SUPPORT ? nsup : MAX_SUPPORT) * sizeof(int) + 1);
        memcpy(sup, m->support, (size_t)(nsup < MAX_SUPPORT ? nsup : MAX_SUPPORT) * sizeof(int));
        int wide = m->opt->cell_rows != NULL;
        XBdd *cand = xmalloc(((size_t)(nsup < MAX_SUPPORT ? nsup : 0) + XOR_CANDIDATES + 2 +
                              (wide && nsup <= XOR_LIT_PAIRS ? 2 * (size_t)nsup * (size_t)nsup : 0)) *
                             sizeof(XBdd));
        int ncand = 0;
        for (int c = 0; c < nsup && nsup < MAX_SUPPORT; c++) cand[ncand++] = xbdd_var(sup[c]);
        int fixed = nsup < MAX_SUPPORT ? nsup : 0;
        if (reg == 2 && m->opt->t_plain) ncand = 0;
        if (n >= 0 && ncand) xor_candidates(&plain, cand, &ncand, fixed, nsup <= XOR_PAIR_INPUTS);
        if (n >= 0 && ncand && nsup <= XOR_PAIR_INPUTS && xc95_min_cover(inv ? g : xbdd_not(g), 4 * n + 4, &tmp) > 0)
            xor_candidates(&tmp, cand, &ncand, fixed, 1);
        if (wide && ncand) {
            /* with opt->cell_rows (MAX 7000) also from the terms of a sum
             * longer than max, and any two literals of a small function */
            if (n < 0 && nsup <= XOR_PAIR_INPUTS)
                for (int pol = 0; pol < 2; pol++)
                    if (xbdd_isop(pol ? xbdd_not(g) : g, 4 * max + 4, &tmp) > 0)
                        xor_candidates(&tmp, cand, &ncand, fixed, 1);
            if (nsup <= XOR_LIT_PAIRS)
                for (int a = 0; a < nsup; a++)
                    for (int b = a + 1; b < nsup; b++)
                        for (int pol = 0; pol < 4; pol++) {
                            XBdd cube = xbdd_and(xbdd_lit(sup[a], pol & 1), xbdd_lit(sup[b], pol >> 1));
                            if (cube >= 0) cand[ncand++] = cube;
                        }
        }
        if (wide && ncand && nsup < MAX_SUPPORT) {
            /* with opt->cell_rows also the literals that every term of g,
             * or of its complement, has: g = c & !h is the XOR of c and
             * c & h, whose terms may be few where those of g are many */
            for (int pol = 0; pol < 2; pol++) {
                XBdd f = pol ? xbdd_not(g) : g, cube = XBDD_TRUE;
                int lits = 0;
                for (int a = 0; a < nsup && cube >= 0; a++) {
                    for (int neg = 0; neg < 2; neg++)
                        if (xbdd_and(f, xbdd_lit(sup[a], !neg)) == XBDD_FALSE) {
                            cube = xbdd_and(cube, xbdd_lit(sup[a], neg));
                            lits++;
                            break;
                        }
                }
                /* a single literal is a candidate already */
                if (cube >= 0 && lits > 1) cand[ncand++] = cube;
            }
        }
        /* with opt->expander_inputs also a shared expander and any other
         * literal, as the term the MAX 7000 XOR input reads: a wider
         * function reads expanders where a narrow one reads their inputs */
        int pair_from = ncand, from_pair = 0;
        if (m->opt->expander_inputs && ncand && nsup > XOR_LIT_PAIRS && nsup <= XOR_PAIR_INPUTS) {
            int xs[XOR_PAIR_INPUTS], nx = 0;
            for (int a = 0; a < nsup; a++)
                if (expander_sig(m, sup[a])) xs[nx++] = a;
            if (nx) {
                XBdd *more = xmalloc((size_t)(ncand + 4 * nx * nsup) * sizeof(XBdd));
                memcpy(more, cand, (size_t)ncand * sizeof(XBdd));
                free(cand);
                cand = more;
                for (int a = 0; a < nx; a++)
                    for (int b = 0; b < nsup; b++) {
                        int k;
                        for (k = 0; k < a && xs[k] != b; k++) {}
                        if (b == xs[a] || k < a) continue;      /* each pair once */
                        for (int pol = 0; pol < 4; pol++) {
                            XBdd cube = xbdd_and(xbdd_lit(sup[xs[a]], pol & 1), xbdd_lit(sup[b], pol >> 1));
                            if (cube >= 0) cand[ncand++] = cube;
                        }
                    }
            }
        }
        for (int c = 0; c < ncand; c++) {
            limit = (best->terms >= 0 ? best->terms - 1 : max) - 1;
            if (limit < 0) break;
            XBdd cube = cand[c];
            XBdd h = xbdd_xor(g, cube);
            /* a quick look first: the irredundant covers of both polarities */
            int quick = limit + 2 + limit / 4;
            int qa = xbdd_isop(h, quick, &tmp), qb = xbdd_isop(xbdd_not(h), quick, &tmp);
            if (qa < 0 && qb < 0) continue;
            int k;
            if (m->opt->xor_plain) {
                inv = 0;
                k = xc95_min_cover(h, limit, &tmp);
            } else
                k = plain_terms(h, limit, &inv, &tmp);
            if (k >= 0) {
                *best = (Form){ k + 1, reg, inv, inv ? xbdd_not(h) : h, cube };
                from_pair = c >= pair_from;
            }
        }
        if (from_pair) m->st->expander_choices++;
        free(cand);
        free(sup);
    }
    xcover_free(&tmp);
    xcover_free(&plain);
    if (node && m->opt->cell_rows && best->terms >= 0) {
        int cells = form_cells(m, node, best);
        for (int k = 0; k < n_flat; k++)
            if (flat[k].terms != best->terms || flat[k].reg != best->reg || flat[k].xor_cube != best->xor_cube) {
                int c = form_cells(m, node, &flat[k]);
                if (c < cells) {
                    *best = flat[k];
                    cells = c;
                }
            }
    }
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
    return best_form(m, target, is_register(n) ? n->sig : -1, max, &form, n);
}

/* the macrocells node n takes for function f, and in *terms the product
 * terms: with opt->cell_rows those of the sum the macrocell of its best
 * form holds, and five more per macrocell that lends its terms; -1 if
 * f has more than max terms */
static int holding_cover(Map *m, XBdd f, int q, int neg, XCover *out);

/* A node the design numbers for a macrocell (XSig.number, max7fit's
 * recovered fits), itself or through the pad that took it over */
static int numbered_node(const Map *m, const XNode *n)
{
    const XNet *net = m->net;
    int number = net->sig[n->sig].number;
    if (number <= 0 && n->absorbed) number = net->sig[net->node[n->absorbed - 1].sig].number;
    return number > 0;
}

/* the macrocells of f in its best form, as if it held nothing */
static int plain_cells(Map *m, const XNode *n, XBdd f, int max, int *terms)
{
    Form form;
    XBdd target = n->kind == XN_TFF ? xbdd_xor(f, xbdd_var(n->sig)) : f;
    int t = best_form(m, target, is_register(n) ? n->sig : -1, max, &form, n);
    *terms = t;
    return t < 0 ? -1 : form_cells(m, n, &form);
}

static int node_cost(Map *m, const XNode *n, XBdd f, int max, int *terms)
{
    if (m->opt->cell_rows && !is_register(n) && f >= 2 && xbdd_depends(f, n->sig)) {
        /* a node that holds its value takes the terms of its holding
         * cover (map_holding) */
        XBdd f0 = xbdd_cofactor(f, n->sig, 0), f1 = xbdd_cofactor(f, n->sig, 1);
        if (f0 >= 0 && f1 >= 0 && xbdd_and(f0, xbdd_not(f1)) == XBDD_FALSE) {
            XCover c;
            xcover_init(&c);
            int tp = holding_cover(m, f, n->sig, 0, &c);
            int tn = holding_cover(m, xbdd_not(f), n->sig, 1, &c);
            xcover_free(&c);
            int t = tp < 0 ? tn : tn < 0 || tp < tn ? tp : tn;
            Form form = { t, 0, 0, f, XBDD_FALSE };
            int cells = t < 0 || t > max ? -1 : form_cells(m, n, &form);
            /* a numbered node keeps its own cover where that takes fewer
             * macrocells (map_holding) */
            if (numbered_node(m, n)) {
                int pt, pc = plain_cells(m, n, f, max, &pt);
                if (pc >= 0 && (cells < 0 || pc < cells)) {
                    *terms = pt;
                    return pc;
                }
            }
            *terms = t;
            return cells;
        }
    }
    return plain_cells(m, n, f, max, terms);
}

/* the macrocells node n takes in a form */
static int form_cells(Map *m, const XNode *n, const Form *form)
{
    if (!m->opt->cell_rows) return mc_cost(form->terms);
    int xor = form->xor_cube != XBDD_FALSE, sum = form->terms - xor;
    int rows = m->opt->cell_rows(m->opt->cell_rows_ctx, m->net, n, form->reg, form->inv, xor);
    if (rows < 1) rows = 1;
    return sum <= rows ? 1 : 1 + (sum - rows + 4) / 5;
}

/* f is one product term or the complement of one */
static int cube_or_complement(XBdd f)
{
    for (int pass = 0; pass < 2; pass++, f = xbdd_not(f)) {
        XBdd g = f;
        while (g >= 2) g = xbdd_low(g) == XBDD_FALSE ? xbdd_high(g) : xbdd_high(g) == XBDD_FALSE ? xbdd_low(g) : -1;
        if (g == XBDD_TRUE && f != XBDD_TRUE) return 1;
    }
    return 0;
}

/* collapse with at most pterms terms per function, or for density */
static void collapse(Map *m, int pterms, int density)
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
        if (n->pad && density) continue;
        IntList *u = &users[n->sig];
        XBdd value = xc95_node_value(n);
        int ok = u->n > 0 && value >= 0, before = 0, after = 0;
        /* a shared expander needs no macrocell of its own: collapsed only
         * where its readers need no more macrocells and no more terms */
        int expander = m->opt->expanders && !n->pad && value >= 2 && cube_or_complement(value);
        int weigh = density || expander, before_t = 0, after_t = 0, t0;
        if (density && !expander) {
            before = node_cost(m, n, n->f, 1000, &t0);
            before_t = t0;
        }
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
                int t, c = node_cost(m, x, r[0], pterms, &t);
                if (c < 0 || input_count(m, r[0]) > m->opt->inputs) ok = 0;
                else if (weigh) {
                    before += node_cost(m, x, x->f, 1000, &t0);
                    before_t += t0;
                    after += c;
                    after_t += t;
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
        /* with opt->cell_rows (MAX 7000) a collapse that saves no
         * macrocell must not take more terms either: a sum over five
         * terms needs the cells below it */
        if (ok && weigh &&
            (after > before || ((expander || m->opt->cell_rows) && after == before && after_t > before_t)))
            ok = 0;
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
    /* with opt->pad_takes 2, pads that left a node to a later pad; they
     * try again, the last first, where no later pad took it (as one that
     * a numbered node does not name, or a register whose complement
     * would power up high) */
    int *deferred = xmalloc((size_t)nn * sizeof(int) + 1);
    int n_deferred = 0;
    count_readers(m, fanin, readers, reader);
    for (int q = 0; q < nn + n_deferred; q++) {
        int retry = q >= nn;
        int i = retry ? deferred[nn + n_deferred - 1 - q] : q;
        XNode *y = &net->node[i];
        if (y->dead || !y->pad || y->keep || y->kind != XN_COMB || y->f < 2) continue;
        if (xbdd_low(y->f) > 1 || xbdd_high(y->f) > 1) continue;    /* not a literal */
        int s = xbdd_top(y->f), inv = xbdd_high(y->f) == XBDD_FALSE;
        int j = net->sig[s].kind == XS_NODE ? net->sig[s].node : -1;
        /* with opt->pad_takes any node, whatever reads it: they read
         * the pad node instead */
        int shared = m->opt->pad_takes && j >= 0 && readers[s] > 1;
        if (shared && !retry) {
            /* the first or the last of the pads that buffer it */
            int later = 0;
            for (int k = i + 1; k < nn && !later; k++) {
                const XNode *z = &net->node[k];
                later = !z->dead && z->pad && !z->keep && z->kind == XN_COMB && z->f >= 2 && xbdd_low(z->f) <= 1 &&
                        xbdd_high(z->f) <= 1 && xbdd_top(z->f) == s;
            }
            if (later && m->opt->pad_takes == 2) {
                deferred[n_deferred++] = i;
                continue;
            }
            if (later) m->st->pad_choices++;
        }
        if (j < 0 || j == i || (!shared && (readers[s] != 1 || reader[s] != i))) continue;
        XNode *n = &net->node[j];
        if (n->dead || n->pad || n->added) continue;
        /* a node the design numbers for a macrocell keeps it: the pad
         * takes it only where that is the pad's own */
        int number = net->sig[n->sig].number;
        if (number > 0 && (!m->opt->pin_cell || m->opt->pin_cell(m->opt->cell_rows_ctx, net->sig[y->sig].pin) !=
                                                    number - m->opt->node_base - 1))
            continue;
        int holds = n->kind == XN_COMB && n->f >= 2 && xbdd_depends(n->f, n->sig);
        if (!is_register(n) && !holds && !m->opt->pad_takes) continue;
        /* the node's value is now y ^ inv */
        XBdd as = xbdd_lit(y->sig, inv), f = xbdd_compose(n->f, n->sig, as);
        XBdd ctl[XC_COUNT];
        int ok = f >= 0;
        for (int k = 0; k < XC_COUNT && ok; k++) {
            ctl[k] = n->ctl[k] < 2 ? n->ctl[k] : xbdd_compose(n->ctl[k], n->sig, as);
            ok = ctl[k] != XBDD_FAIL;
        }
        if (!ok) continue;
        /* the complement of a register that starts at 0 starts at 1,
         * which a device whose registers power up low cannot give */
        if (m->opt->init_low && n->kind != XN_COMB && (n->init ^ inv)) continue;
        if (inv && n->kind != XN_TFF) f = xbdd_not(f);  /* T toggles either way */
        if (f < 0) continue;
        if (shared) {
            /* the other readers, rewired */
            int bad = 0;
            for (int r = 0; r < nn && !bad; r++) {
                XNode *x = &net->node[r];
                if (x->dead || r == i || r == j) continue;
                bad = x->f >= 2 && xbdd_depends(x->f, n->sig) && xbdd_compose(x->f, n->sig, as) < 0;
                for (int k = 0; k < XC_COUNT && !bad; k++)
                    bad = x->ctl[k] >= 2 && xbdd_depends(x->ctl[k], n->sig) && xbdd_compose(x->ctl[k], n->sig, as) < 0;
            }
            if (bad) continue;
            for (int r = 0; r < nn; r++) {
                XNode *x = &net->node[r];
                if (x->dead || r == i || r == j) continue;
                if (x->f >= 2) x->f = xbdd_compose(x->f, n->sig, as);
                for (int k = 0; k < XC_COUNT; k++)
                    if (x->ctl[k] >= 2) x->ctl[k] = xbdd_compose(x->ctl[k], n->sig, as);
            }
        }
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
    free(deferred);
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
    if (single_term(f, (k == XC_CLK || k == XC_OE) && !m->opt->xc9500, &c->pt, &inv) &&
        !(k == XC_OE && m->opt->oe_literal && c->pt.start[1] - c->pt.start[0] > 1)) {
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
        if (n->c[XC_CE].kind != XCT_PT || n->c[XC_CE].inv || both || (m->opt->xc9500 && !m->opt->ce_term)) {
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
    return best_form(m, f, -1, max, &form, NULL);
}

/* The input split() expands a function around, by the function's hash
 * (xbdd_hash()), the register's own variable (-1 for a combinational
 * node) and the most terms of a function. The table lasts for the whole
 * run: a fit maps the design once per set of options (main.c) and
 * splits the same functions each time; choosing the input is the
 * costly part of a split. */
typedef struct {
    uint64_t hash;
    int own, pterms, pick;
    int used;
    int no_bound;           /* bound_split() found nothing */
    int no_terms;           /* term_split() found nothing */
} SplitPick;

static SplitPick *g_picks;
static size_t g_picks_size, g_picks_used;

static size_t pick_slot(const SplitPick *t, size_t size, uint64_t hash, int own, int pterms)
{
    uint64_t key = hash ^ ((uint64_t)(unsigned)own << 32 | (unsigned)pterms) * 0x9e3779b97f4a7c15u;
    size_t h = (size_t)(key ^ key >> 29) & (size - 1);
    while (t[h].used && !(t[h].hash == hash && t[h].own == own && t[h].pterms == pterms))
        h = (h + 1) & (size - 1);
    return h;
}

/* the entry of the key; a new one (pick -1) if there is none */
static SplitPick *split_pick(uint64_t hash, int own, int pterms)
{
    if (g_picks_used * 2 >= g_picks_size) {
        size_t size = g_picks_size ? g_picks_size * 2 : 1024;
        SplitPick *t = calloc(size, sizeof(SplitPick));
        if (!t) {
            fprintf(stderr, "xc95fit: out of memory\n");
            exit(2);
        }
        for (size_t i = 0; i < g_picks_size; i++)
            if (g_picks[i].used)
                t[pick_slot(t, size, g_picks[i].hash, g_picks[i].own, g_picks[i].pterms)] = g_picks[i];
        free(g_picks);
        g_picks = t;
        g_picks_size = size;
    }
    SplitPick *e = &g_picks[pick_slot(g_picks, g_picks_size, hash, own, pterms)];
    if (!e->used) {
        *e = (SplitPick){ hash, own, pterms, -1, 1, 0, 0 };
        g_picks_used++;
    }
    return e;
}

/* A function that does not fit may be one of a few inputs and of a
 * function g of the others (the bound inputs) alone: f = g ? h1 : h0,
 * h0 and h1 not reading the bound inputs (a simple disjoint
 * decomposition). Then g becomes a node, and f reads it in place of the
 * bound inputs. A carry is such a g of the low bits of an adder, a test
 * for zero of the bits it tests. The bound inputs grow from none, two at
 * a time (one at a time also, once there are two), while f has at most
 * two cofactors over them; of the sets on the way, the one whose g and
 * f take the fewest terms in all is taken. The register's own variable
 * is never bound. */
#define BOUND_INPUTS 32     /* functions of more inputs are not looked at */

typedef struct {
    int n;
    XBdd cof[4];            /* the distinct cofactors over the bound inputs */
    XBdd sel[4];            /* the values of the bound inputs that give each */
} Classes;

/* c with input v bound as well, into out; 0 if that gives more than max
 * cofactors */
static int bind(const Classes *c, int v, int max, Classes *out)
{
    Classes r;
    r.n = 0;
    for (int k = 0; k < c->n; k++)
        for (int b = 0; b < 2; b++) {
            XBdd h = xbdd_cofactor(c->cof[k], v, b), s = xbdd_and(c->sel[k], xbdd_lit(v, !b));
            if (h < 0 || s < 0) return 0;
            int j = 0;
            while (j < r.n && r.cof[j] != h) j++;
            if (j == r.n) {
                if (r.n == max) return 0;
                r.cof[r.n] = h;
                r.sel[r.n++] = XBDD_FALSE;
            }
            r.sel[j] = xbdd_or(r.sel[j], s);
            if (r.sel[j] < 0) return 0;
        }
    *out = r;
    return 1;
}

/* The decomposition of f (own: the register's variable, else -1), the
 * node's value read through variable var: g into *g, f reading var in
 * place of g into *nf. Returns 0 if there is none. */
static int bound_split(Map *m, XBdd f, int own, int var, XBdd *g, XBdd *nf)
{
    int nsup = support_size(m, f);
    if (nsup > BOUND_INPUTS || nsup < 3) return 0;
    int sup[BOUND_INPUTS];
    char bound[BOUND_INPUTS] = { 0 };
    memcpy(sup, m->support, (size_t)nsup * sizeof(int));
    Classes c = { 1, { f }, { XBDD_TRUE } };
    int n_bound = 0, best_cost = INT_MAX, over = 8 * m->opt->pterms;
    for (;;) {
        Classes next;
        int found = 0;
        for (int a = 0; a < nsup && !found; a++) {
            Classes one;
            if (bound[a] || sup[a] == own || !bind(&c, sup[a], 4, &one)) continue;
            if (n_bound >= 2 && one.n <= 2) {
                next = one;
                bound[a] = 1;
                n_bound++;
                found = 1;
                break;
            }
            for (int b = a + 1; b < nsup && !found; b++)
                if (!bound[b] && sup[b] != own && bind(&one, sup[b], 2, &next)) {
                    bound[a] = bound[b] = 1;
                    n_bound += 2;
                    found = 1;
                }
        }
        if (!found) break;
        c = next;
        if (c.n != 2 || n_bound >= nsup) continue;
        XBdd sel = c.sel[1];
        if (xbdd_low(sel) <= 1 && xbdd_high(sel) <= 1) continue;     /* a literal */
        int tg = count_terms(m, sel, m->opt->pterms);
        if (tg < 0) continue;
        XBdd h = xbdd_ite(xbdd_var(var), c.cof[1], c.cof[0]);
        Form form;
        int th = h < 0 ? -1 : best_form(m, h, own, m->opt->pterms, &form, NULL);
        int cost = tg + (th < 0 ? over : th);
        if (h >= 0 && cost < best_cost) {
            best_cost = cost;
            *g = sel;
            *nf = h;
        }
    }
    return best_cost < INT_MAX;
}

/* A split of g, a function of nsup inputs, by its inputs (split()):
 * from a cover of g the least used inputs (the last of equals) move out
 * until the rest fits a function's inputs and there are at most
 * max_groups groups; the terms are grouped by their part over the kept
 * inputs, and each group reads the sum of its parts over the moved
 * inputs. g = the sum over the groups of kept[k] & moved[k]; nodes
 * counts the moved parts that need a node of their own. Returns 0 if g
 * has no such split. */
typedef struct {
    int n, nodes;
    XBdd *kept, *moved;
} InputSplit;

static int input_split(Map *m, XBdd g, int nsup, int max_groups, InputSplit *out)
{
    XCover cover;
    xcover_init(&cover);
    out->n = out->nodes = 0;
    out->kept = out->moved = NULL;
    if (xc95_min_cover(g, 4 * m->opt->pterms, &cover) <= 0 || support_size(m, g) != nsup) {
        xcover_free(&cover);
        return 0;
    }
    int *sup = xmalloc((size_t)nsup * sizeof(int));
    int *count = xmalloc((size_t)nsup * sizeof(int));
    memcpy(sup, m->support, (size_t)nsup * sizeof(int));
    for (int c = 0; c < cover.n; c++)
        for (int l = cover.start[c]; l < cover.start[c + 1]; l++)
            for (int s = 0; s < nsup; s++)
                if (sup[s] == cover.lit[l] >> 1) count[s]++;
    /* move the least used inputs until it fits */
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
        done = kept + groups <= m->opt->inputs && groups <= cover.n && groups <= max_groups && kept > 0;
    }
    if (done) {
        out->kept = xmalloc((size_t)cover.n * sizeof(XBdd));
        out->moved = xmalloc((size_t)cover.n * sizeof(XBdd));
        char *used = xmalloc((size_t)cover.n);
        for (int c = 0; c < cover.n; c++) {
            if (used[c]) continue;
            XBdd kept_part = XBDD_TRUE, part = XBDD_FALSE;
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
                    part = xbdd_or(part, md);
                }
            }
            out->nodes += part >= 2 && !(xbdd_low(part) <= 1 && xbdd_high(part) <= 1);
            out->kept[out->n] = kept_part;
            out->moved[out->n++] = part;
        }
        free(used);
    }
    free(moved);
    free(count);
    free(sup);
    xcover_free(&cover);
    return done;
}

/* a moved part of an input split that needs a node: neither a constant
 * nor a literal */
static int needs_node(XBdd part)
{
    return part >= 2 && !(xbdd_low(part) <= 1 && xbdd_high(part) <= 1);
}

/* A function whose inputs fit but whose terms do not: an input split
 * (input_split()) into at most pterms groups that leaves a single node,
 * which fits as it is, from the cover of f or of its complement, the one
 * with fewer terms in all. A wide comparator, the complement of one
 * term per differing bit, leaves the groups of the kept bits and one
 * node with the terms of the moved bits. Returns 0 if there is no such
 * split, else f reading the node (new, named after base) into *nf. */
static int term_split(Map *m, XBdd f, int nsup, const char *base, XBdd *nf)
{
    int best = -1, best_terms = INT_MAX;
    InputSplit by[2];
    for (int neg = 0; neg < 2; neg++) {
        if (!input_split(m, neg ? xbdd_not(f) : f, nsup, m->opt->pterms, &by[neg])) continue;
        int nodes = 0, terms = by[neg].n;
        for (int g = 0; g < by[neg].n; g++)
            if (needs_node(by[neg].moved[g])) {
                int t = count_terms(m, by[neg].moved[g], m->opt->pterms);
                nodes++;
                terms = t < 0 || terms == INT_MAX ? INT_MAX : terms + t;
            }
        if (nodes == 1 && terms < best_terms) {
            best = neg;
            best_terms = terms;
        }
    }
    XBdd r = XBDD_FALSE;
    for (int g = 0; best >= 0 && g < by[best].n; g++) {
        XBdd part = by[best].moved[g];
        if (needs_node(part)) {
            int node = new_node(m, base, part);
            m->st->split_nodes++;
            part = xbdd_var(m->net->node[node].sig);
        }
        r = xbdd_or(r, xbdd_and(by[best].kept[g], part));
    }
    for (int neg = 0; neg < 2; neg++) {
        free(by[neg].kept);
        free(by[neg].moved);
    }
    *nf = best == 1 ? xbdd_not(r) : r;
    return best >= 0;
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

    /* too many inputs: the inputs in the fewest terms go to nodes, from
     * the cover of f or of its complement, whichever makes fewer nodes */
    if (input_count(m, f) > m->opt->inputs) {
        nsup = support_size(m, f);
        InputSplit by[2];
        int ok[2], best = -1;
        for (int neg = 0; neg < 2; neg++) {
            ok[neg] = input_split(m, neg ? xbdd_not(f) : f, nsup, INT_MAX, &by[neg]);
            if (ok[neg] && (best < 0 || by[neg].nodes < by[best].nodes ||
                            (by[neg].nodes == by[best].nodes && by[neg].n < by[best].n)))
                best = neg;
        }
        XBdd nf = XBDD_FALSE;
        for (int g = 0; best >= 0 && g < by[best].n; g++) {
            XBdd part = by[best].moved[g];
            if (part >= 2 && !(xbdd_low(part) <= 1 && xbdd_high(part) <= 1)) {
                int node = new_node(m, base, part);
                m->st->split_nodes++;
                part = xbdd_var(net->node[node].sig);
            }
            nf = xbdd_or(nf, xbdd_and(by[best].kept[g], part));
        }
        for (int neg = 0; neg < 2; neg++)
            if (ok[neg]) {
                free(by[neg].kept);
                free(by[neg].moved);
            }
        if (best >= 0) {
            free(xs);
            if (best) nf = xbdd_not(nf);
            n = &net->node[i];
            if (n->kind == XN_TFF) nf = xbdd_xor(nf, xbdd_var(own));
            n->f = nf;
            return nf >= 0;
        }
    }

    /* expansion around the input that divides the terms best: the
     * fewest terms of both cofactors, a cofactor of more than cap terms
     * counting as over. The terms of a cofactor are looked for only up
     * to what could still beat the best input so far. An input chosen
     * for the same function before is taken again. */
    int pick = -1, pick_cost = INT_MAX;
    int cap = 4 * m->opt->pterms, over = 8 * m->opt->pterms;
    SplitPick *known = split_pick(xbdd_hash(f), reg ? own : -1, m->opt->pterms);

    /* a function of the other inputs and of a node of the bound ones,
     * the node shared by the functions that bind the same inputs */
    XBdd bg, bnf;
    int var = net->n_sig;
    if (known->pick < 0 && !known->no_bound) {
        if (bound_split(m, f, reg ? own : -1, var, &bg, &bnf)) {
            int sig = -1, neg = 0;
            for (int k = 0; k < m->n_bound && sig < 0; k++)
                if (m->bound_f[k] == bg || m->bound_f[k] == xbdd_not(bg)) {
                    sig = m->bound_sig[k];
                    neg = m->bound_f[k] != bg;
                }
            if (sig < 0) {
                int node = new_node(m, base, bg);
                m->st->split_nodes++;
                sig = net->node[node].sig;
                if (m->n_bound == m->cap_bound) {
                    m->cap_bound = m->cap_bound ? 2 * m->cap_bound : 16;
                    XBdd *bf = realloc(m->bound_f, (size_t)m->cap_bound * sizeof(XBdd));
                    int *bs = bf ? realloc(m->bound_sig, (size_t)m->cap_bound * sizeof(int)) : NULL;
                    if (!bf || !bs) {
                        fprintf(stderr, "xc95fit: out of memory\n");
                        exit(2);
                    }
                    m->bound_f = bf;
                    m->bound_sig = bs;
                }
                m->bound_f[m->n_bound] = bg;
                m->bound_sig[m->n_bound++] = sig;
            }
            XBdd nf = xbdd_compose(bnf, var, xbdd_lit(sig, neg));
            free(xs);
            n = &net->node[i];
            if (n->kind == XN_TFF) nf = xbdd_xor(nf, xbdd_var(own));
            n->f = nf;
            return nf >= 0;
        }
        known->no_bound = 1;
    }
    /* too many terms alone: the terms of the least used inputs into one
     * node */
    if (known->pick < 0 && !known->no_terms && input_count(m, f) <= m->opt->inputs) {
        nsup = support_size(m, f);
        XBdd nf;
        if (term_split(m, f, nsup, base, &nf)) {
            free(xs);
            n = &net->node[i];
            if (n->kind == XN_TFF) nf = xbdd_xor(nf, xbdd_var(own));
            n->f = nf;
            return nf >= 0;
        }
        known->no_terms = 1;
    }
    nsup = support_size(m, f);
    memcpy(xs, m->support, (size_t)nsup * sizeof(int));
    if (known->pick >= 0 && xbdd_depends(f, known->pick) && !(reg && known->pick == own)) {
        pick = known->pick;
        nsup = 0;
    }
    for (int s = 0; s < nsup; s++) {
        if (reg && xs[s] == own) continue;
        int limit = pick_cost - 1 < cap ? pick_cost - 1 : cap;
        int a = count_terms(m, xbdd_cofactor(f, xs[s], 0), limit);
        if (a < 0 && limit < cap) continue;
        if (a < 0) a = over;
        if (a >= pick_cost) continue;
        limit = pick_cost - 1 - a < cap ? pick_cost - 1 - a : cap;
        int b = count_terms(m, xbdd_cofactor(f, xs[s], 1), limit);
        if (b < 0 && limit < cap) continue;
        int cost = a + (b < 0 ? over : b);
        if (cost < pick_cost) {
            pick_cost = cost;
            pick = xs[s];
        }
    }
    free(xs);
    known->pick = pick;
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
    if (input_count(m, n->f) > m->opt->inputs) return -1;
    XCover pos, neg;
    xcover_init(&pos);
    xcover_init(&neg);
    int tp = holding_cover(m, n->f, q, 0, &pos);
    int tn = holding_cover(m, xbdd_not(n->f), q, 1, &neg);
    int r = -1;
    if (m->opt->cell_rows && numbered_node(m, n)) {
        /* A node the design numbers for a macrocell comes from a fit in
         * which that cell held the node's own cover, the terms of the
         * cells around it taken by other numbered nodes: where the cover
         * without glitches takes more macrocells, the node keeps its own
         * cover (and the glitches that fit had). */
        int t = tp < 0 ? tn : tn < 0 || tp < tn ? tp : tn, pt;
        Form form = { t, 0, 0, n->f, XBDD_FALSE };       /* as node_cost weighs it */
        int cells = t < 0 ? -1 : form_cells(m, n, &form);
        int pc = plain_cells(m, n, n->f, m->opt->pterms, &pt);
        if (pc >= 0 && (cells < 0 || pc < cells)) {
            xcover_free(&pos);
            xcover_free(&neg);
            return 0;
        }
    }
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
        int ta = best_form(m, target, n->sig, m->opt->pterms, &a, NULL);
        int tb = folded < 0 ? -1 : best_form(m, folded, n->sig, ta >= 0 ? ta + 1 : m->opt->pterms, &b, NULL);
        /* with opt->cell_rows only where that saves a macrocell: folded,
         * the data reads the register too */
        if (tb >= 0 && ta >= 0 && m->opt->cell_rows) {
            int kept = form_cells(m, n, &a);
            XBdd ce_was = n->ctl[XC_CE];
            n->ctl[XC_CE] = XBDD_NONE;
            if (form_cells(m, n, &b) >= kept) tb = -1;
            n->ctl[XC_CE] = ce_was;
        }
        if (tb >= 0 && input_count(m, folded) <= m->opt->inputs) {
            n->f = f;
            n->ctl[XC_CE] = XBDD_NONE;
            n->c[XC_CE].kind = XCT_NONE;
            xcover_clear(&n->c[XC_CE].pt);
        }
    }
    for (int round = 0; round < 1000; round++) {
        n = &m->net->node[i];
        target = reg ? next_value(n) : n->f;
        int t = best_form(m, target, reg ? n->sig : -1, m->opt->pterms, &form, n);
        if (t >= 0 && input_count(m, target) <= m->opt->inputs) {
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
        int tg = best_form(m, n->f, -1, m->opt->pterms, &a, NULL);
        int tp = tg >= 0 ? best_form(m, plain, -1, tg + 1, &b, NULL) : 0;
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
                int t = limit >= 0 && target >= 0 ? best_form(m, target, reg ? x->sig : -1, limit, &form, NULL) : -1;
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

/* ---- 5c. extraction ---- */

static void levels_init(Levels *v, int n)
{
    v->sup = xmalloc((size_t)n * sizeof(int *) + 1);
    v->n_sup = xmalloc((size_t)n * sizeof(int) + 1);
    v->level = xmalloc((size_t)n * sizeof(int) + 1);
    v->height = xmalloc((size_t)n * sizeof(int) + 1);
}

static void levels_free(Levels *v, int n)
{
    for (int i = 0; i < n; i++) free(v->sup[i]);
    free(v->sup);
    free(v->n_sup);
    free(v->level);
    free(v->height);
}

/* the most combinational nodes on any path */
static int comb_depth(Map *m)
{
    Levels v;
    int n = m->net->n_node;
    levels_init(&v, n);
    levels(m, &v);
    int d = v.depth;
    levels_free(&v, n);
    return d;
}

#define EXTRACT_COVER 128   /* covers of more terms are not divided */
#define EXTRACT_KERNELS 400 /* kernels taken from one cover */
#define EXTRACT_ROUNDS 256
#define EXTRACT_MIN_GAIN 2  /* terms a new node must save */
#define LIT_WORDS 2         /* literal sets: up to 128 literals of a cover */

typedef struct {
    uint64_t w[LIT_WORDS];
} LitSet;

static int lset_has(const LitSet *s, int i)
{
    return (int)((s->w[i >> 6] >> (i & 63)) & 1);
}

static int lset_lowest(const LitSet *s)
{
    for (int k = 0; k < LIT_WORDS; k++)
        if (s->w[k])
            for (int b = 0; b < 64; b++)
                if ((s->w[k] >> b) & 1) return 64 * k + b;
    return -1;
}

/* a divisor: a sum of terms (literals in ascending order) and its function */
typedef struct {
    XBdd g;
    XCover k;
    int first;              /* order found, for ties */
    int reuse;              /* a live node with this function, -1 */
    int reuse_neg;          /* ... that has its complement */
} Divisor;

typedef struct {
    Divisor *d;
    int n, cap;
    int *hash;              /* index + 1, open addressing */
    int hash_size;
} Divisors;

/* the divisor of function g, added with cover k if it is new */
static Divisor *divisor_add(Divisors *t, XBdd g, const XCover *k)
{
    if (2 * (t->n + 1) > t->hash_size) {
        int size = t->hash_size ? 2 * t->hash_size : 1024;
        int *h = xmalloc((size_t)size * sizeof(int));
        for (int i = 0; i < t->n; i++) {
            unsigned x = ((unsigned)t->d[i].g * 2654435761u) & (unsigned)(size - 1);
            while (h[x]) x = (x + 1) & (unsigned)(size - 1);
            h[x] = i + 1;
        }
        free(t->hash);
        t->hash = h;
        t->hash_size = size;
    }
    unsigned x = ((unsigned)g * 2654435761u) & (unsigned)(t->hash_size - 1);
    while (t->hash[x] && t->d[t->hash[x] - 1].g != g) x = (x + 1) & (unsigned)(t->hash_size - 1);
    if (t->hash[x]) return &t->d[t->hash[x] - 1];
    if (t->n == t->cap) {
        t->cap = t->cap ? 2 * t->cap : 256;
        Divisor *p = realloc(t->d, (size_t)t->cap * sizeof(Divisor));
        if (!p) {
            fprintf(stderr, "xc95fit: out of memory\n");
            exit(2);
        }
        t->d = p;
    }
    t->hash[x] = t->n + 1;
    Divisor *d = &t->d[t->n];
    d->g = g;
    d->first = t->n++;
    d->reuse = -1;
    d->reuse_neg = 0;
    xcover_init(&d->k);
    xcover_copy(&d->k, k);
    return d;
}

static void divisors_free(Divisors *t)
{
    for (int i = 0; i < t->n; i++) xcover_free(&t->d[i].k);
    free(t->d);
    free(t->hash);
    memset(t, 0, sizeof(*t));
}

typedef struct {
    const int *lit;         /* local literal -> literal (2 * signal + negative) */
    int n_lit;
    Divisors *table;
    int found;
    XCover tmp;
} KernelWalk;

/* The kernels of the cube-free sum f (n cubes over local literals) with
 * literals from j on: the quotients by the largest cubes common to two or
 * more of its cubes, recursively, and f itself. */
static void kernel_walk(KernelWalk *w, const LitSet *f, int n, int j)
{
    if (w->found >= EXTRACT_KERNELS) return;
    LitSet *q = xmalloc((size_t)n * sizeof(LitSet));
    for (int i = j; i < w->n_lit && w->found < EXTRACT_KERNELS; i++) {
        int cnt = 0;
        LitSet c;
        for (int a = 0; a < n; a++) {
            if (!lset_has(&f[a], i)) continue;
            if (!cnt++) c = f[a];
            else
                for (int k = 0; k < LIT_WORDS; k++) c.w[k] &= f[a].w[k];
        }
        if (cnt < 2 || lset_lowest(&c) < i) continue;
        int nq = 0;
        for (int a = 0; a < n; a++) {
            if (!lset_has(&f[a], i)) continue;
            for (int k = 0; k < LIT_WORDS; k++) q[nq].w[k] = f[a].w[k] & ~c.w[k];
            nq++;
        }
        kernel_walk(w, q, nq, i + 1);
    }
    free(q);
    if (n < 2 || w->found >= EXTRACT_KERNELS) return;
    xcover_clear(&w->tmp);
    XBdd g = XBDD_FALSE;
    for (int a = 0; a < n && g >= 0; a++) {
        int lits[128], nl = 0;
        XBdd cube = XBDD_TRUE;
        for (int i = 0; i < w->n_lit && cube >= 0; i++)
            if (lset_has(&f[a], i)) {
                lits[nl++] = w->lit[i];
                cube = xbdd_and(cube, xbdd_lit(w->lit[i] >> 1, w->lit[i] & 1));
            }
        xcover_add(&w->tmp, lits, nl);
        g = cube < 0 ? -1 : xbdd_or(g, cube);
    }
    if (g < 2) return;
    divisor_add(w->table, g, &w->tmp);
    w->found++;
}

static int by_lit(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

/* the cover with the literals of every term in ascending order */
static void sort_cover(XCover *c)
{
    for (int i = 0; i < c->n; i++)
        qsort(c->lit + c->start[i], (size_t)(c->start[i + 1] - c->start[i]), sizeof(int), by_lit);
}

/* the kernels of a sorted cover into the table */
static void cover_kernels(const XCover *c, Divisors *table)
{
    int lit[64 * LIT_WORDS], n_lit = 0;
    if (c->n < 2 || c->n > EXTRACT_COVER) return;
    for (int l = 0; l < xcover_lits(c); l++) {
        int k = 0;
        while (k < n_lit && lit[k] != c->lit[l]) k++;
        if (k == n_lit) {
            if (n_lit == 64 * LIT_WORDS) return;
            lit[n_lit++] = c->lit[l];
        }
    }
    qsort(lit, (size_t)n_lit, sizeof(int), by_lit);
    LitSet *f = xmalloc((size_t)c->n * sizeof(LitSet));
    for (int i = 0; i < c->n; i++)
        for (int l = c->start[i]; l < c->start[i + 1]; l++) {
            int k = 0;
            while (lit[k] != c->lit[l]) k++;
            f[i].w[k >> 6] |= 1ull << (k & 63);
        }
    /* cube-free: without the cube all terms have in common */
    LitSet common = f[0];
    for (int i = 1; i < c->n; i++)
        for (int k = 0; k < LIT_WORDS; k++) common.w[k] &= f[i].w[k];
    for (int i = 0; i < c->n; i++)
        for (int k = 0; k < LIT_WORDS; k++) f[i].w[k] &= ~common.w[k];
    KernelWalk w = { lit, n_lit, table, 0, { 0, NULL, NULL, 0, 0 } };
    xcover_init(&w.tmp);
    kernel_walk(&w, f, c->n, 0);
    xcover_free(&w.tmp);
    free(f);
}

/* is the sorted term b of y within the sorted term a of x */
static int term_within(const XCover *x, int a, const XCover *y, int b)
{
    int i = x->start[a], j = y->start[b];
    while (j < y->start[b + 1]) {
        while (i < x->start[a + 1] && x->lit[i] < y->lit[j]) i++;
        if (i == x->start[a + 1] || x->lit[i] != y->lit[j]) return 0;
        i++, j++;
    }
    return 1;
}

/* Algebraic division of the sorted cover f by the divisor k: the quotient
 * terms (f's terms with k's first term taken out, where every term of k
 * times it is a term of f and it shares no input with k) and which of
 * f's terms they cover. Returns the number of quotient terms. */
static int divide(const XCover *f, const XCover *k, char *covered, int *quot)
{
    int nq = 0;
    memset(covered, 0, (size_t)f->n);
    for (int a = 0; a < f->n; a++) {
        if (covered[a] || !term_within(f, a, k, 0)) continue;
        /* q = term a without k's first term; it must not read k's inputs */
        int q[128], n = 0, ok = 1;
        for (int i = f->start[a]; i < f->start[a + 1] && ok; i++) {
            int in_k0 = 0, var_k = 0;
            for (int j = k->start[0]; j < k->start[1]; j++) in_k0 |= k->lit[j] == f->lit[i];
            if (in_k0) continue;
            for (int j = 0; j < xcover_lits(k) && !var_k; j++) var_k = k->lit[j] >> 1 == f->lit[i] >> 1;
            if (var_k || n == 128) ok = 0;
            else q[n++] = f->lit[i];
        }
        if (!ok) continue;
        /* every q & k_j, j > 0, is a term of f */
        int match[128];
        match[0] = a;
        for (int j = 1; j < k->n && ok; j++) {
            int len = n + k->start[j + 1] - k->start[j], found = -1;
            for (int b = 0; b < f->n && found < 0; b++) {
                if (covered[b] || f->start[b + 1] - f->start[b] != len || !term_within(f, b, k, j)) continue;
                int all = 1;
                for (int x = 0; x < n && all; x++) {
                    all = 0;
                    for (int i = f->start[b]; i < f->start[b + 1] && !all; i++) all = f->lit[i] == q[x];
                }
                if (all) found = b;
            }
            if (found < 0 || j >= 128) ok = 0;
            else match[j] = found;
        }
        if (!ok) continue;
        for (int j = 0; j < k->n; j++) covered[match[j]] = 1;
        quot[nq++] = a;
    }
    return nq;
}

/* f divided by k with the quotient read through variable v (its
 * complement for neg): the terms of the quotient with v, and the
 * remainder */
static XBdd divided(const XCover *f, const XCover *k, const char *covered, const int *quot, int nq, int v, int neg)
{
    XBdd r = XBDD_FALSE;
    for (int a = 0; a < f->n && r >= 0; a++) {
        if (covered[a]) continue;
        XBdd t;
        if (!cube_of(f, a, &t)) return -1;
        r = xbdd_or(r, t);
    }
    for (int x = 0; x < nq && r >= 0; x++) {
        XBdd t = xbdd_lit(v, neg);
        int a = quot[x];
        for (int i = f->start[a]; i < f->start[a + 1] && t >= 0; i++) {
            int in_k0 = 0;
            for (int j = k->start[0]; j < k->start[1]; j++) in_k0 |= k->lit[j] == f->lit[i];
            if (!in_k0) t = xbdd_and(t, xbdd_lit(f->lit[i] >> 1, f->lit[i] & 1));
        }
        r = t < 0 ? -1 : xbdd_or(r, t);
    }
    return r;
}

typedef struct {
    int node;
    XBdd f;
    int terms;
} Use;

/* the terms of node i's function f in its best form, -1 above max */
static int function_terms(Map *m, int i, XBdd f, int max)
{
    return data_terms(m, &m->net->node[i], f, max);
}

/* Logic that several functions share becomes a node of its own. The
 * candidates are the kernels of the sums (what remains of a sum after
 * dividing it by a term common to two or more of its terms) and the
 * functions of the nodes collapsed into their readers. Each is weighed by
 * the terms its readers save, less its own: a reader whose sum divides
 * by the candidate reads the candidate's node instead of the terms it
 * covers. The best candidate is taken while it saves EXTRACT_MIN_GAIN
 * terms, or any term where a live node has that function already. New
 * nodes take part in the next rounds, so logic is extracted over several
 * levels. No path gets more combinational nodes than depth. Returns the
 * number of nodes made or reused. */
static int extract(Map *m, int depth)
{
    XNet *net = m->net;
    int made = 0, cap = net->n_node + EXTRACT_ROUNDS + 1;
    int *cost = xmalloc((size_t)cap * sizeof(int));
    int *plain_inv = xmalloc((size_t)cap * sizeof(int));
    char *dirty = xmalloc((size_t)cap);
    XCover *cov = xmalloc((size_t)cap * sizeof(XCover));
    Divisors *kern = xmalloc((size_t)cap * sizeof(Divisors));    /* per node, kept while it does not change */
    for (int i = 0; i < cap; i++) xcover_init(&cov[i]);
    memset(dirty, 1, (size_t)cap);
    IntList rejected = { NULL, 0, 0 };
    size_t budget = xbdd_node_limit() / 4 * 3;
    for (int round = 0; round < EXTRACT_ROUNDS && xbdd_nodes() < budget; round++) {
        int nn = net->n_node;
        Divisors table = { NULL, 0, 0, NULL, 0 };
        /* the functions that take part: those whose best form is their
         * plain sum or its complement */
        for (int i = 0; i < nn; i++) {
            XNode *n = &net->node[i];
            if (dirty[i]) {
                dirty[i] = 0;
                cost[i] = -1;
                xcover_clear(&cov[i]);
                divisors_free(&kern[i]);
                if (n->dead || n->f < 2 || (n->kind != XN_COMB && !is_register(n))) continue;
                if (n->kind == XN_COMB && xbdd_depends(n->f, n->sig)) continue;
                int t = function_terms(m, i, n->f, EXTRACT_COVER);
                if (t < 2 || plain_terms(n->f, t, &plain_inv[i], &cov[i]) != t ||
                    xc95_min_cover(plain_inv[i] ? xbdd_not(n->f) : n->f, t, &cov[i]) != t) {
                    xcover_clear(&cov[i]);
                    continue;
                }
                sort_cover(&cov[i]);
                cost[i] = t;
                cover_kernels(&cov[i], &kern[i]);
            }
            for (int k = 0; k < kern[i].n; k++) divisor_add(&table, kern[i].d[k].g, &kern[i].d[k].k);
        }
        /* the functions of collapsed nodes */
        XCover tmp;
        xcover_init(&tmp);
        for (int i = 0; i < nn; i++) {
            XNode *n = &net->node[i];
            if (!n->dead || n->pad || n->absorbed_by || n->kind != XN_COMB || n->f < 2) continue;
            XBdd value = xc95_node_value(n);
            if (value < 2 || xbdd_depends(value, n->sig) || xc95_min_cover(value, m->opt->pterms, &tmp) < 2)
                continue;
            sort_cover(&tmp);
            divisor_add(&table, value, &tmp);
        }
        xcover_free(&tmp);
        /* live nodes with a candidate's function serve as its node */
        for (int i = 0; i < nn; i++) {
            XNode *n = &net->node[i];
            if (cost[i] < 0 || n->kind != XN_COMB) continue;
            XBdd value = xc95_node_value(n);       /* what its readers get */
            for (int neg = 0; neg < 2 && value >= 0; neg++) {
                XBdd g = neg ? xbdd_not(value) : value;
                for (int d = 0; d < table.n; d++)
                    if (table.d[d].g == g && table.d[d].reuse < 0) {
                        table.d[d].reuse = i;
                        table.d[d].reuse_neg = neg;
                    }
            }
        }
        Levels lv;
        if (depth < INT_MAX) {
            levels_init(&lv, nn);
            levels(m, &lv);
        }
        /* each candidate by the terms its readers save */
        int v = net->n_sig;     /* the signal of a new node */
        int best_value = 0, best_d = -1, n_best = 0, best_own = 0;
        char *covered = xmalloc(EXTRACT_COVER + 1);
        int *quot = xmalloc((EXTRACT_COVER + 1) * sizeof(int));
        Use *uses = xmalloc((size_t)nn * sizeof(Use) + 1), *best = xmalloc((size_t)nn * sizeof(Use) + 1);
        char *lits = xmalloc((size_t)2 * net->n_sig + 2);
        for (int d = 0; d < table.n; d++) {
            Divisor *dv = &table.d[d];
            int seen = 0;
            for (int r = 0; r < rejected.n && !seen; r++) seen = rejected.v[r] == dv->g;
            if (seen) continue;
            int own = 0, inv;
            if (dv->reuse < 0) {
                own = plain_terms(dv->g, m->opt->pterms, &inv, NULL);
                if (own < 0 || support_size(m, dv->g) > m->opt->inputs) continue;
            }
            int save = 0, n_use = 0, glevel = 0;
            if (depth < INT_MAX && dv->reuse >= 0) glevel = lv.level[dv->reuse];
            for (int l = 0; depth < INT_MAX && dv->reuse < 0 && l < xcover_lits(&dv->k); l++) {
                int c = comb_node(net, dv->k.lit[l] >> 1);
                if (c >= 0 && lv.level[c] > glevel) glevel = lv.level[c];
            }
            if (dv->reuse < 0) glevel++;
            if (glevel > depth) continue;
            for (int l = 0; l < xcover_lits(&dv->k); l++) lits[dv->k.lit[l]] = 1;
            for (int i = 0; i < nn; i++) {
                if (cost[i] < dv->k.n || i == dv->reuse) continue;
                if (depth < INT_MAX && comb_node(net, net->node[i].sig) == i &&
                    glevel + 1 + (lv.height[i] > 0 ? lv.height[i] : 0) > depth)
                    continue;
                /* every literal of the divisor in the cover */
                int found = 0;
                for (int l = 0; l < xcover_lits(&cov[i]); l++)
                    if (lits[cov[i].lit[l]]) {
                        found++;
                        lits[cov[i].lit[l]] = 2;
                    }
                int all = 1;
                for (int l = 0; l < xcover_lits(&dv->k); l++) {
                    all &= lits[dv->k.lit[l]] == 2;
                }
                for (int l = 0; l < xcover_lits(&dv->k); l++) lits[dv->k.lit[l]] = 1;
                if (!all || !found) continue;
                int nq = divide(&cov[i], &dv->k, covered, quot);
                if (!nq) continue;
                int t = cost[i] - nq * (dv->k.n - 1);
                save += cost[i] - t;
                uses[n_use++] = (Use){ i, XBDD_FALSE, t };
            }
            for (int l = 0; l < xcover_lits(&dv->k); l++) lits[dv->k.lit[l]] = 0;
            int value = save - own - (dv->reuse < 0 ? EXTRACT_MIN_GAIN - 1 : 0);
            if (n_use && value > best_value) {
                best_value = value;
                best_d = d;
                best_own = own;
                n_best = n_use;
                memcpy(best, uses, (size_t)n_use * sizeof(Use));
            }
        }
        free(uses);
        free(lits);
        if (depth < INT_MAX) levels_free(&lv, nn);
        if (best_d < 0) {
            free(covered);
            free(quot);
            free(best);
            divisors_free(&table);
            break;
        }
        /* the readers in their best forms */
        Divisor *dv = &table.d[best_d];
        int var = dv->reuse >= 0 ? net->node[dv->reuse].sig : v;
        int save = 0, n_keep = 0;
        for (int u = 0; u < n_best; u++) {
            int i = best[u].node;
            int nq = divide(&cov[i], &dv->k, covered, quot);
            XBdd h = divided(&cov[i], &dv->k, covered, quot, nq, var, dv->reuse_neg);
            if (plain_inv[i]) h = xbdd_not(h);
            if (h < 0 || support_size(m, h) > m->opt->inputs) continue;
            int t = function_terms(m, i, h, cost[i] - 1);
            if (t < 0) continue;
            save += cost[i] - t;
            best[n_keep++] = (Use){ i, h, t };
        }
        n_best = n_keep;
        free(covered);
        free(quot);
        if (!n_best || save - best_own < (dv->reuse >= 0 ? 1 : EXTRACT_MIN_GAIN)) {
            list_add(&rejected, dv->g);
            free(best);
            divisors_free(&table);
            continue;
        }
        if (dv->reuse < 0) {
            /* the node, named after the reader that saves most */
            int first = 0;
            for (int u = 1; u < n_best; u++)
                if (cost[best[u].node] - best[u].terms > cost[best[first].node] - best[first].terms) first = u;
            char base[300];
            snprintf(base, sizeof(base), "%s", net->sig[net->node[best[first].node].sig].name);
            int node = new_node(m, base, dv->g);
            if (net->node[node].sig != v || node >= cap) {      /* cannot happen */
                free(best);
                divisors_free(&table);
                break;
            }
            net->node[node].keep = 2;       /* see shallow() */
            dirty[node] = 1;
            m->st->extracted++;
        }
        for (int u = 0; u < n_best; u++) {
            net->node[best[u].node].f = best[u].f;
            dirty[best[u].node] = 1;
        }
        made++;
        free(best);
        divisors_free(&table);
    }
    for (int i = 0; i < cap; i++) {
        xcover_free(&cov[i]);
        divisors_free(&kern[i]);
    }
    free(cov);
    free(kern);
    free(cost);
    free(plain_inv);
    free(dirty);
    free(rejected.v);
    return made;
}

/* Extracted nodes on paths longer than depth are collapsed again where
 * their readers take them, the deepest first. */
static void shallow(Map *m, int depth)
{
    XNet *net = m->net;
    for (int changed = 1; changed;) {
        changed = 0;
        Levels v;
        int n = net->n_node, pick = -1;
        levels_init(&v, n);
        levels(m, &v);
        for (int i = 0; i < n; i++) {
            XNode *x = &net->node[i];
            if (x->dead || x->keep != 2 || comb_node(net, x->sig) != i) continue;
            if (v.level[i] + v.height[i] <= depth) continue;
            if (pick < 0 || v.level[i] > v.level[pick]) pick = i;
        }
        levels_free(&v, n);
        if (pick < 0) break;
        net->node[pick].keep = 0;
        collapse(m, m->opt->pterms, m->opt->density);
        if (!net->node[pick].dead) net->node[pick].keep = 3;
        changed = 1;
    }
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
    int cut;                /* the nodes both sides keep stay signals */
} Expand;

/* a combinational node the mapping kept as it was named: in a check
 * with Expand.cut both sides read it as a signal, which its own check
 * proves the same */
static int kept_node(const XNode *n)
{
    return !n->dead && !n->added && !n->absorbed && !n->absorbed_by && !n->pad && !n->gated &&
           n->orig_kind == XN_COMB && !is_register(n);
}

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
    /* a node a pad took over is that pad, but for a plain combinational
     * one (opt->pad_takes), which expands like any other */
    if (!e->mapped && n->dead && n->absorbed_by &&
        (n->orig_kind != XN_COMB || (n->orig_f >= 2 && xbdd_depends(n->orig_f, s))))
        return xbdd_lit(net->node[n->absorbed_by - 1].sig, net->node[n->absorbed_by - 1].absorbed_inv);
    int comb = e->mapped ? !n->dead && !is_register(n) : n->orig_kind == XN_COMB;
    if (e->mapped && n->dead) {
        e->failed = 1;      /* a collapsed node is still used */
        return XBDD_FAIL;
    }
    if (!comb || (e->cut && kept_node(n))) return xbdd_var(s);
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

static int same_in(Expand *a, Expand *b, XBdd fa, XBdd fb)
{
    XBdd x = expand(a, fa), y = expand(b, fb);
    if (x < 0 || y < 0) return -1;
    return x == y;
}

/* The two sides compare first with the nodes both keep as signals (a[1]
 * and b[1]): where every node is the same so, the whole is, as each
 * node reads on both sides only nodes it read before. Where they differ
 * (a node reads another one it did not read before), they compare with
 * every combinational node expanded, which can take far longer. */
static int same(Expand *a, Expand *b, XBdd fa, XBdd fb)
{
    if (same_in(&a[1], &b[1], fa, fb) == 1) return 1;
    a[1].failed = b[1].failed = 0;
    return same_in(&a[0], &b[0], fa, fb);
}

static int check(Map *m, char *what, size_t size)
{
    XNet *net = m->net;
    Expand a[2] = { { m, NULL, NULL, 0, 0, 0 }, { m, NULL, NULL, 0, 0, 1 } };
    Expand b[2] = { { m, NULL, NULL, 1, 0, 0 }, { m, NULL, NULL, 1, 0, 1 } };
    for (int k = 0; k < 2; k++) {
        a[k].memo = xmalloc((size_t)net->n_sig * sizeof(XBdd));
        b[k].memo = xmalloc((size_t)net->n_sig * sizeof(XBdd));
        a[k].busy = xmalloc((size_t)net->n_sig);
        b[k].busy = xmalloc((size_t)net->n_sig);
        for (int s = 0; s < net->n_sig; s++) a[k].memo[s] = b[k].memo[s] = -3;
    }
    int bad = 0;
    for (int i = 0; i < net->n_node && !bad; i++) {
        const XNode *n = &net->node[i];
        if (n->added || (n->dead && !n->pad)) continue;
        const char *name = net->sig[n->sig].name;
        /* the logic of the node: its own, or that of the node it took over */
        const XNode *o = n->absorbed ? &net->node[n->absorbed - 1] : n;
        int inv = n->absorbed ? n->absorbed_inv : 0;
        int r = 1;
        if (n->absorbed) r = same(a, b, n->orig_f, xbdd_var(n->sig));
        if (r == 1 && (o->orig_kind == XN_DFF || o->orig_kind == XN_TFF)) {
            XBdd q = xbdd_var(o->sig), d = o->orig_kind == XN_TFF ? xbdd_xor(o->orig_f, q) : o->orig_f;
            if (o->orig_ctl[XC_CE] != XBDD_NONE) d = xbdd_ite(o->orig_ctl[XC_CE], d, q);
            if (inv) d = xbdd_not(d);
            r = same(a, b, d, mapped_next(n));
            if (r == 1) r = same(a, b, orig_ctl(o, XC_CLK), mapped_ctl(m, n, XC_CLK));
            if (r == 1) r = same(a, b, orig_ctl(o, XC_AR), mapped_ctl(m, n, inv ? XC_AP : XC_AR));
            if (r == 1) r = same(a, b, orig_ctl(o, XC_AP), mapped_ctl(m, n, inv ? XC_AR : XC_AP));
        } else if (r == 1) {
            XBdd f = o->orig_f;
            if (inv) f = xbdd_not(f);
            r = same(a, b, f, mapped_value(n));
        }
        if (r == 1 && n->pad) r = same(a, b, orig_ctl(n, XC_OE), mapped_ctl(m, n, XC_OE));
        a[0].failed = b[0].failed = a[1].failed = b[1].failed = 0;
        if (r == 1) m->st->checked++;
        else if (r < 0) m->st->unchecked++;
        else {
            snprintf(what, size, "%s", name);
            bad = 1;
        }
    }
    for (int k = 0; k < 2; k++) {
        free(a[k].memo);
        free(b[k].memo);
        free(a[k].busy);
        free(b[k].busy);
    }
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
    opt->wired_reads = 0;
    opt->extract = 0;
    opt->quiet = 0;
    opt->xor_plain = 0;
    opt->oe_literal = 0;
    opt->expanders = 0;
    opt->t_plain = 0;
    opt->cell_rows = NULL;
    opt->cell_rows_ctx = NULL;
    opt->pin_cell = NULL;
    opt->node_base = 0;
    opt->pad_takes = 0;
    opt->ce_term = 0;
    opt->init_low = 0;
    opt->expander_inputs = 0;
}

int xc95_map(XNet *net, const XMapOptions *opt, XMapStats *st)
{
    Map m = { net, opt, st, 0, xmalloc(MAX_SUPPORT * sizeof(int)), { NULL, 0, 0 }, NULL, NULL, 0, 0 };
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
    collapse(&m, opt->pterms, opt->density);
    absorb(&m, &fanin, readers);
    if (opt->extract) {
        /* take shared logic out and collapse what got small; no path may
         * get more than one node more than the longest one has, and for
         * speed extracted nodes on longer paths are collapsed again */
        int depth = opt->extract > 1 ? INT_MAX : comb_depth(&m);
        if (extract(&m, depth < INT_MAX ? depth + 1 : depth)) {
            collapse(&m, opt->pterms, opt->density);
            if (depth < INT_MAX && !opt->density) shallow(&m, depth);
        }
    }
    free(readers);
    free(fanin.v);
    int ok = 1;
    for (int i = 0; i < net->n_node && ok; i++) {
        if (net->node[i].dead) continue;
        gate_choice(&m, i);
        controls(&m, i);
        if (!map_node(&m, i)) {
            if (opt->quiet && xbdd_full())
                snprintf(st->message, sizeof(st->message), "the logic of %s is too large to work with",
                         net->sig[net->node[i].sig].name);
            else
                fprintf(stderr, "xc95fit: %s: the logic of %s %s\n", net->source,
                        net->sig[net->node[i].sig].name,
                        xbdd_full() ? "is too large to work with" : "cannot be mapped");
            ok = 0;
        }
    }
    /* with opt->expander_inputs each node keeps the inputs the design
     * gives it, as the fit it was recovered from read them */
    if (ok && !opt->expander_inputs) resubstitute(&m);
    if (ok) globals(&m);
    if (ok && opt->interconnect && opt->xc9500) xc95_wired_and(net, st);
    if (ok && opt->interconnect && opt->xc9500 && opt->wired_reads) xc95_wired_reads(net, st);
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
    free(m.bound_f);
    free(m.bound_sig);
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
    fprintf(fp, "# unused %d, collapsed %d, split nodes %d, control nodes %d, extracted %d, checked %d, "
            "unchecked %d\n", st->unused, st->collapsed, st->split_nodes, st->control_nodes, st->extracted,
            st->checked, st->unchecked);
    if (st->wired || st->gated)
        fprintf(fp, "# wired ANDs %d (saving %d macrocells, %d product terms), gated nodes %d\n", st->wired,
                st->wired_mcs, st->wired_pts, st->gated);
    if (st->wired_reads) fprintf(fp, "# wired ANDs read in place of macrocell outputs %d\n", st->wired_reads);
}
