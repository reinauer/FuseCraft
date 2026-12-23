/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_uim.c - the XC9500 interconnect in the mapping: wired ANDs.
 *
 * Each block input of the XC9500 can read the AND of any set of
 * macrocell outputs (the wired AND of the interconnect), each output
 * true or, with the macrocell's interconnect inversion, complemented; a
 * gated node puts its value there only while its output enable is on.
 * A buried combinational node whose function, as mapped, is an AND of
 * the outputs of other macrocells is not needed then: its signal becomes
 * a wired AND of those outputs (XS_WAND), which its readers take on one
 * block input, and its macrocell and terms are saved. Its readers get the
 * value one macrocell earlier, through the same interconnect delay. A
 * wired AND that would read another one takes its outputs instead.
 *
 * A macrocell drives every block input it reaches through the
 * interconnect in one polarity, so all wired ANDs must agree on it; a
 * node that would need the other polarity stays. A gated node takes part
 * only in its true polarity.
 *
 * Where the blocks run out of inputs (xc95_wired_reads), a term that
 * reads several macrocell outputs takes their wired AND on one block
 * input instead of one input each; the term stays. That needs every
 * term that reads one of those outputs to read all of them, in the same
 * polarities, so that the wired AND replaces them everywhere and no
 * block reads more signals than before.
 */
#include "xc95_net.h"

#include <stdlib.h>
#include <string.h>

XBdd xc95_node_value(const XNode *n)
{
    if (!n->gated || n->f < 0 || n->ctl[XC_OE] < 0) return n->f;
    return xbdd_or(n->f, xbdd_not(n->ctl[XC_OE]));
}

void xc95_ungate(XNode *n)
{
    if (!n->gated) return;
    XBdd v = xc95_node_value(n);
    if (v >= 0) n->f = v;
    n->ctl[XC_OE] = XBDD_NONE;
    n->global_req[XC_OE] = 0;
    n->gated = 0;
}

/* Is node i a candidate: a buried combinational node without controls
 * whose mapped form is one product term of macrocell outputs, or the
 * complement of a sum of single ones (its literals in c)? The form
 * decides, so the functions are never expanded. */
static int candidate(const XNet *net, int i, XCover *c)
{
    const XNode *n = &net->node[i];
    if (n->dead || n->pad || n->keep || n->gated || n->reg || n->kind != XN_COMB || n->has_xor) return 0;
    for (int k = 0; k < XC_COUNT; k++)
        if (n->c[k].kind != XCT_NONE) return 0;
    const XCover *sum = &n->sum;
    int lits[64], k = 0;
    if (!n->inv) {
        if (sum->n != 1 || xcover_lits(sum) > 64) return 0;
        for (int l = 0; l < xcover_lits(sum); l++) lits[k++] = sum->lit[l];
    } else {
        if (sum->n > 64) return 0;
        for (int t = 0; t < sum->n; t++) {
            if (sum->start[t + 1] - sum->start[t] != 1) return 0;
            lits[k++] = sum->lit[sum->start[t]] ^ 1;
        }
    }
    if (k == 0) return 0;
    for (int l = 0; l < k; l++) {
        const XSig *s = &net->sig[lits[l] >> 1];
        if ((s->kind != XS_NODE && s->kind != XS_WAND) || lits[l] >> 1 == n->sig) return 0;
    }
    xcover_clear(c);
    xcover_add(c, lits, k);
    return 1;
}

int xc95_wired_and(XNet *net, XMapStats *st)
{
    int nn = net->n_node;
    signed char *pol = malloc((size_t)nn + 1);   /* per node: -1 not driven yet, 0 true, 1 inverted */
    char *pending = calloc((size_t)nn + 1, 1);
    int *lits = malloc(((size_t)net->n_sig * 2 + 1) * sizeof(int));
    if (!pol || !pending || !lits) exit(2);
    memset(pol, -1, (size_t)nn + 1);
    XCover c;
    xcover_init(&c);
    for (int i = 0; i < nn; i++) pending[i] = (char)candidate(net, i, &c);
    int made = 0;
    for (int progress = 1; progress;) {
        progress = 0;
        for (int i = 0; i < nn; i++) {
            if (!pending[i]) continue;
            if (!candidate(net, i, &c)) {
                pending[i] = 0;
                continue;
            }
            /* the nodes it reads first: they may become wired ANDs */
            int wait = 0;
            for (int l = 0; l < xcover_lits(&c) && !wait; l++) {
                const XSig *s = &net->sig[c.lit[l] >> 1];
                wait = s->kind == XS_NODE && s->node >= 0 && s->node != i && pending[s->node];
            }
            if (wait) continue;
            pending[i] = 0;
            progress = 1;
            /* the macrocell outputs, a wired AND it reads in its place */
            int n = 0, ok = 1;
            for (int l = 0; l < xcover_lits(&c) && ok; l++) {
                int s = c.lit[l] >> 1, neg = c.lit[l] & 1;
                const XSig *sig = &net->sig[s];
                if (sig->kind == XS_WAND) {
                    if (neg) ok = 0;
                    for (int k = 0; ok && k < xcover_lits(&sig->wand); k++) lits[n++] = sig->wand.lit[k];
                    continue;
                }
                const XNode *m = sig->node >= 0 ? &net->node[sig->node] : NULL;
                if (!m || m->dead || sig->node == i || (neg && m->gated)) ok = 0;
                else lits[n++] = c.lit[l];
            }
            /* each output once, in one polarity, as the others need it */
            for (int a = 0; a < n && ok; a++) {
                int node = net->sig[lits[a] >> 1].node, neg = lits[a] & 1;
                if (pol[node] >= 0 && pol[node] != neg) ok = 0;
                for (int b = 0; b < a && ok; b++)
                    if (lits[b] >> 1 == lits[a] >> 1) ok = lits[b] == lits[a];
            }
            if (!ok) continue;
            XNode *w = &net->node[i];
            XSig *sig = &net->sig[w->sig];
            xcover_clear(&sig->wand);
            int k = 0;
            for (int a = 0; a < n; a++) {
                int dup = 0;
                for (int b = 0; b < a && !dup; b++) dup = lits[b] == lits[a];
                if (dup) continue;
                lits[k++] = lits[a];
                pol[net->sig[lits[a] >> 1].node] = (signed char)(lits[a] & 1);
            }
            xcover_add(&sig->wand, lits, k);
            sig->kind = XS_WAND;
            w->dead = 1;
            st->wired++;
            st->wired_mcs++;
            st->wired_pts += w->sum.n + w->has_xor;
            made++;
        }
    }
    xcover_free(&c);
    free(pol);
    free(pending);
    free(lits);
    return made;
}

/* ---- terms that read a wired AND ---- */

typedef struct {
    XCover *c;              /* the cover of a function or control */
    int cube;
    int reader;             /* its node */
    int at, n;              /* its macrocell outputs: lits[at..at + n) */
    int group;              /* the wired AND it reads, -1 */
} RCube;

static int lit_cmp(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static int same_outputs(const int *lits, const RCube *a, const RCube *b)
{
    return a->n == b->n && !memcmp(lits + a->at, lits + b->at, (size_t)a->n * sizeof(int));
}

int xc95_wired_reads(XNet *net, XMapStats *st)
{
    int nn = net->n_node, ns = net->n_sig;
    /* the terms, with the macrocell outputs each reads, sorted */
    int n_cube = 0, n_lit = 0;
    for (int i = 0; i < nn; i++) {
        const XNode *n = &net->node[i];
        if (n->dead) continue;
        n_cube += n->sum.n + n->has_xor;
        n_lit += xcover_lits(&n->sum) + (n->has_xor ? xcover_lits(&n->xor_pt) : 0);
        for (int k = 0; k < XC_COUNT; k++)
            if (n->c[k].kind == XCT_PT) {
                n_cube++;
                n_lit += xcover_lits(&n->c[k].pt);
            }
    }
    RCube *rc = calloc((size_t)n_cube + 1, sizeof(RCube));
    int *lits = malloc(((size_t)n_lit + 1) * sizeof(int));
    int *first = malloc(((size_t)ns + 1) * sizeof(int));      /* per signal: the first term that reads it */
    char *bad = calloc((size_t)ns + 1, 1);                     /* read where no wired AND can take it */
    signed char *pol = malloc((size_t)nn + 1);                 /* as in xc95_wired_and() */
    if (!rc || !lits || !first || !bad || !pol) exit(2);
    memset(pol, -1, (size_t)nn + 1);
    for (int s = 0; s < ns; s++) {
        first[s] = -1;
        const XSig *sig = &net->sig[s];
        if (sig->kind != XS_WAND) continue;
        for (int l = 0; l < xcover_lits(&sig->wand); l++) {
            int node = net->sig[sig->wand.lit[l] >> 1].node;
            if (node >= 0) pol[node] = (signed char)(sig->wand.lit[l] & 1);
        }
    }
    int k = 0, used = 0;
    for (int i = 0; i < nn; i++) {
        XNode *n = &net->node[i];
        if (n->dead) continue;
        XCover *covers[2 + XC_COUNT];
        int nc = 0;
        covers[nc++] = &n->sum;
        if (n->has_xor) covers[nc++] = &n->xor_pt;
        for (int c = 0; c < XC_COUNT; c++)
            if (n->c[c].kind == XCT_PT) covers[nc++] = &n->c[c].pt;
        for (int c = 0; c < nc; c++)
            for (int t = 0; t < covers[c]->n; t++) {
                RCube *r = &rc[k];
                r->c = covers[c];
                r->cube = t;
                r->reader = i;
                r->at = used;
                r->group = -1;
                for (int l = covers[c]->start[t]; l < covers[c]->start[t + 1]; l++) {
                    int lit = covers[c]->lit[l], s = lit >> 1;
                    const XSig *sig = &net->sig[s];
                    if (sig->kind != XS_NODE) continue;
                    const XNode *m = sig->node >= 0 ? &net->node[sig->node] : NULL;
                    /* a macrocell output that can join a wired AND */
                    if (!m || m->dead || s == n->sig || ((lit & 1) && m->gated) ||
                        (pol[sig->node] >= 0 && pol[sig->node] != (lit & 1)))
                        bad[s] = 1;
                    else
                        lits[used++] = lit;
                }
                r->n = used - r->at;
                qsort(lits + r->at, (size_t)r->n, sizeof(int), lit_cmp);
                k++;
            }
    }
    /* an output can join only if every term that reads it reads the same
     * outputs in the same polarities: then the wired AND takes the place
     * of all of them wherever they are read */
    for (int t = 0; t < k; t++)
        for (int l = 0; l < rc[t].n; l++) {
            int s = lits[rc[t].at + l] >> 1;
            if (first[s] < 0) first[s] = t;
            else if (!same_outputs(lits, &rc[first[s]], &rc[t])) bad[s] = 1;
        }
    /* even a term whose output is not read as such cannot hold it twice */
    for (int t = 0; t < k; t++)
        for (int l = 1; l < rc[t].n; l++)
            if (lits[rc[t].at + l] >> 1 == lits[rc[t].at + l - 1] >> 1) bad[lits[rc[t].at + l] >> 1] = 1;
    int made = 0;
    for (int t = 0; t < k; t++) {
        RCube *r = &rc[t];
        if (r->n < 2) continue;
        int ok = 1;
        for (int l = 0; l < r->n && ok; l++) ok = !bad[lits[r->at + l] >> 1];
        if (!ok) continue;
        int f = first[lits[r->at] >> 1];
        if (f != t) {
            r->group = rc[f].group;
            continue;
        }
        char name[300];
        const char *base = net->sig[net->node[r->reader].sig].name;
        snprintf(name, sizeof(name), "%s$and", base);
        for (int u = 2; xnet_find_sig(net, name) >= 0; u++) snprintf(name, sizeof(name), "%s$and%d", base, u);
        int s = xnet_add_sig(net, name, XS_WAND);
        xcover_add(&net->sig[s].wand, lits + r->at, r->n);
        for (int l = 0; l < r->n; l++)
            pol[net->sig[lits[r->at + l] >> 1].node] = (signed char)(lits[r->at + l] & 1);
        r->group = s;
        st->wired_reads++;
        made++;
    }
    /* the terms read the wired ANDs in place of their outputs */
    int *cube = malloc(((size_t)n_lit + 2) * sizeof(int));
    XCover nc;
    xcover_init(&nc);
    for (int t = 0; t < k;) {
        XCover *c = rc[t].c;
        int any = 0, u = t;
        for (; u < k && rc[u].c == c; u++) any |= rc[u].group >= 0;
        if (any) {
            xcover_clear(&nc);
            for (int v = t; v < u; v++) {
                int m = 0, g = rc[v].group;
                for (int l = c->start[rc[v].cube]; l < c->start[rc[v].cube + 1]; l++) {
                    int lit = c->lit[l];
                    if (g >= 0 && net->sig[lit >> 1].kind == XS_NODE &&
                        bsearch(&lit, lits + rc[v].at, (size_t)rc[v].n, sizeof(int), lit_cmp))
                        continue;
                    cube[m++] = lit;
                }
                if (g >= 0) cube[m++] = 2 * g;
                xcover_add(&nc, cube, m);
            }
            xcover_copy(c, &nc);
        }
        t = u;
    }
    xcover_free(&nc);
    free(cube);
    free(rc);
    free(lits);
    free(first);
    free(bad);
    free(pol);
    return made;
}
