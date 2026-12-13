/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, LinCUPL team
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
