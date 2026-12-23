/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Combinational loops of an export graph: the strongly connected
 * components of its nets, where a net depends on the operands of its
 * gate and the pad of an output pin on its drive and enable (storage is
 * a source). Each loop is cut at feedback nets until the rest is
 * acyclic; a cut net then holds the level it last settled at, as a
 * level-sensitive latch does. Explicit stacks keep large graphs off the
 * C stack.
 */
#include "graph.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned operands(const graph_t *g, unsigned n, unsigned out[2])
{
    const net_t *x = &g->nets[n];
    unsigned k = 0, m = 0;
    switch (x->op) {
    case G_WIRE:
    case G_NOT:
        out[k++] = x->a;
        break;
    case G_AND:
    case G_OR:
    case G_XOR:
        out[k++] = x->a;
        out[k++] = x->b;
        break;
    case G_PAD:
        if (x->a && x->a <= g->npins && g->pins[x->a].output) {
            out[k++] = g->pins[x->a].drive;
            out[k++] = g->pins[x->a].enable;
        }
        break;
    default:
        break;
    }
    for (unsigned i = 0; i < k; i++)
        if (out[i] < g->count) out[m++] = out[i];
    return m;
}

typedef struct {
    const graph_t *g;
    const unsigned *tag;         /* the nets of one search share a tag */
    unsigned want;
    const unsigned char *cut;    /* a cut net does not read its operands */
    const unsigned char *prefer; /* nets to cut first, or NULL */
    unsigned *index, *low;       /* zero: not visited in this search */
    unsigned char *onstack;
    unsigned *stack, *frame, *edge;
    unsigned counter;
} search_t;

static int member(const search_t *s, unsigned n) { return s->tag[n] == s->want; }

/* Tarjan's algorithm over the nets in list[0..count) that carry the tag:
 * the components go to out[] in dependency order (operands first), each
 * starting at an offset written to start[]. Returns the component count. */
static unsigned components(search_t *s, const unsigned *list, unsigned count, unsigned *out,
                           unsigned *start)
{
    unsigned emitted = 0, ncomp = 0, sp = 0;
    for (unsigned i = 0; i < count; i++) {
        unsigned root = list[i];
        if (!member(s, root) || s->index[root]) continue;
        unsigned depth = 0;
        s->frame[depth] = root;
        s->edge[depth++] = 0;
        s->index[root] = s->low[root] = ++s->counter;
        s->stack[sp++] = root;
        s->onstack[root] = 1;
        while (depth) {
            unsigned v = s->frame[depth - 1], ops[2];
            unsigned k = s->cut && s->cut[v] ? 0 : operands(s->g, v, ops);
            if (s->edge[depth - 1] < k) {
                unsigned w = ops[s->edge[depth - 1]++];
                if (!member(s, w)) continue;
                if (!s->index[w]) {
                    s->index[w] = s->low[w] = ++s->counter;
                    s->stack[sp++] = w;
                    s->onstack[w] = 1;
                    s->frame[depth] = w;
                    s->edge[depth++] = 0;
                } else if (s->onstack[w] && s->index[w] < s->low[v]) {
                    s->low[v] = s->index[w];
                }
                continue;
            }
            depth--;
            if (s->low[v] == s->index[v]) {
                start[ncomp++] = emitted;
                unsigned w;
                do {
                    w = s->stack[--sp];
                    s->onstack[w] = 0;
                    out[emitted++] = w;
                } while (w != v);
            }
            if (depth) {
                unsigned p = s->frame[depth - 1];
                if (s->low[v] < s->low[p]) s->low[p] = s->low[v];
            }
        }
    }
    start[ncomp] = emitted;
    return ncomp;
}

static int cyclic(const search_t *s, const unsigned *nets, unsigned n)
{
    if (n > 1) return 1;
    unsigned ops[2], k = s->cut && s->cut[nets[0]] ? 0 : operands(s->g, nets[0], ops);
    for (unsigned i = 0; i < k; i++)
        if (ops[i] == nets[0]) return 1;
    return 0;
}

/* Whether the nets of one loop (tagged mark) have no cycle left. */
static int acyclic(search_t *s, const unsigned *nets, unsigned n, unsigned *sub, unsigned *start,
                   unsigned mark)
{
    for (unsigned i = 0; i < n; i++) s->index[nets[i]] = 0;
    s->want = mark;
    unsigned parts = components(s, nets, n, sub, start);
    for (unsigned k = 0; k < parts; k++)
        if (cyclic(s, sub + start[k], start[k + 1] - start[k])) return 0;
    return 1;
}

static unsigned rank(enum gate op)
{
    switch (op) {
    case G_WIRE: return 4;
    case G_PAD: return 3;
    case G_NOT: return 2;
    default: return 1;
    }
}

/* The feedback net of a cyclic component: the one that most of its
 * other nets read, as the output of a macrocell is; then a signal (a
 * wire, a pad, an inversion) before a gate; then the lowest number,
 * which in graphs built from equations is the signal of the cell. */
static unsigned choose(const search_t *s, const unsigned *nets, unsigned n, unsigned *fan)
{
    for (unsigned i = 0; i < n; i++) {
        unsigned ops[2], k = s->cut[nets[i]] ? 0 : operands(s->g, nets[i], ops);
        for (unsigned j = 0; j < k; j++)
            if (member(s, ops[j])) fan[ops[j]]++;
    }
    /* Only the nets of this part compete. */
    unsigned best = nets[0];
    for (unsigned i = 1; i < n; i++) {
        unsigned c = nets[i];
        int pc = s->prefer && s->prefer[c], pb = s->prefer && s->prefer[best];
        if (pc != pb) {
            if (pc) best = c;
        } else if (fan[c] != fan[best]) {
            if (fan[c] > fan[best]) best = c;
        } else if (rank(s->g->nets[c].op) != rank(s->g->nets[best].op)) {
            if (rank(s->g->nets[c].op) > rank(s->g->nets[best].op)) best = c;
        } else if (c < best) {
            best = c;
        }
    }
    for (unsigned i = 0; i < n; i++) {
        unsigned ops[2], k = operands(s->g, nets[i], ops);
        fan[nets[i]] = 0;
        for (unsigned j = 0; j < k; j++) fan[ops[j]] = 0;
    }
    return best;
}

void graph_loops_free(graph_loops_t *l)
{
    free(l->order);
    free(l->cuts);
    free(l->loops);
    free(l->is_cut);
    memset(l, 0, sizeof(*l));
}

int graph_find_loops(const graph_t *g, graph_loops_t *l) { return graph_find_loops_prefer(g, l, NULL); }

int graph_find_loops_prefer(const graph_t *g, graph_loops_t *l, const unsigned char *prefer)
{
    memset(l, 0, sizeof(*l));
    unsigned n = g->count;
    search_t s;
    memset(&s, 0, sizeof(s));
    s.g = g;
    s.prefer = prefer;
    unsigned *tag = calloc(n + 1, sizeof(*tag));
    unsigned *list = malloc((n + 1) * sizeof(*list));
    unsigned *comp = malloc((n + 1) * sizeof(*comp));
    unsigned *start = malloc((n + 2) * sizeof(*start));
    unsigned *sub = malloc((n + 1) * sizeof(*sub));
    unsigned *substart = malloc((n + 2) * sizeof(*substart));
    unsigned *fan = calloc(n + 1, sizeof(*fan));
    s.index = calloc(n + 1, sizeof(*s.index));
    s.low = calloc(n + 1, sizeof(*s.low));
    s.onstack = calloc(n + 1, 1);
    s.stack = malloc((n + 1) * sizeof(*s.stack));
    s.frame = malloc((n + 1) * sizeof(*s.frame));
    s.edge = malloc((n + 1) * sizeof(*s.edge));
    l->order = malloc((n + 1) * sizeof(*l->order));
    l->cuts = malloc((n + 1) * sizeof(*l->cuts));
    l->loops = malloc((n + 1) * sizeof(*l->loops));
    l->is_cut = calloc(n + 1, 1);
    int ok = 0;
    if (!tag || !list || !comp || !start || !sub || !substart || !fan || !s.index || !s.low ||
        !s.onstack || !s.stack || !s.frame || !s.edge || !l->order || !l->cuts || !l->loops ||
        !l->is_cut)
        goto done;
    s.tag = tag;
    s.cut = l->is_cut;
    /* Tag 1: every live net; a component of its own gets tag 2 + k. */
    unsigned live = 0;
    for (unsigned i = 0; i < n; i++) {
        if (g->nets[i].op == G_UNUSED) continue;
        tag[i] = 1;
        list[live++] = i;
    }
    s.want = 1;
    unsigned ncomp = components(&s, list, live, comp, start);
    for (unsigned c = 0; c < ncomp; c++) {
        unsigned *nets = comp + start[c], size = start[c + 1] - start[c];
        if (!cyclic(&s, nets, size)) {
            l->order[l->count++] = nets[0];
            continue;
        }
        /* Cut until no cyclic part is left, one net per cyclic part and
         * round, then order the nets with the cut nets as sources. */
        graph_loop_t *loop = &l->loops[l->nloops];
        loop->cut = l->ncuts;
        unsigned mark = 2 + c;
        for (;;) {
            for (unsigned i = 0; i < size; i++) {
                tag[nets[i]] = mark;
                s.index[nets[i]] = 0;
            }
            s.want = mark;
            unsigned nsub = components(&s, nets, size, sub, substart), found = 0;
            for (unsigned k = 0; k < nsub; k++) {
                unsigned *part = sub + substart[k], psize = substart[k + 1] - substart[k];
                if (!cyclic(&s, part, psize)) continue;
                unsigned cut = choose(&s, part, psize, fan);
                l->is_cut[cut] = 1;
                l->cuts[l->ncuts++] = cut;
                found = 1;
            }
            if (!found) {
                /* A cut that later cuts made redundant (such as an
                 * expander that only reads a cut cell) would hold a level
                 * of its own: take it back, the latest first. */
                for (unsigned k = l->ncuts; k-- > loop->cut;) {
                    unsigned net = l->cuts[k];
                    l->is_cut[net] = 0;
                    if (!acyclic(&s, nets, size, sub, substart, mark)) {
                        l->is_cut[net] = 1;
                        continue;
                    }
                    memmove(l->cuts + k, l->cuts + k + 1, (l->ncuts - k - 1) * sizeof(*l->cuts));
                    l->ncuts--;
                }
                for (unsigned i = 0; i < size; i++) s.index[nets[i]] = 0;
                nsub = components(&s, nets, size, sub, substart);
                loop->first = l->count;
                for (unsigned k = 0; k < nsub; k++) l->order[l->count++] = sub[substart[k]];
                loop->end = l->count;
                break;
            }
        }
        loop->ncuts = l->ncuts - loop->cut;
        l->nloops++;
    }
    ok = 1;
done:
    free(tag);
    free(list);
    free(comp);
    free(start);
    free(sub);
    free(substart);
    free(fan);
    free(s.index);
    free(s.low);
    free(s.onstack);
    free(s.stack);
    free(s.frame);
    free(s.edge);
    if (!ok) graph_loops_free(l);
    return ok;
}

void graph_net_name(const graph_t *g, unsigned net, char *name, size_t size)
{
    for (unsigned p = 1; p <= g->npins; p++) {
        if (g->pins[p].output && g->pins[p].drive == net) {
            snprintf(name, size, "%s", g->pins[p].name);
            return;
        }
    }
    if (net < g->count && g->nets[net].op == G_PAD && g->nets[net].a <= g->npins) {
        snprintf(name, size, "%s", g->pins[g->nets[net].a].name);
        return;
    }
    if (net >= 2 && net - 2 < g->nsignals && net - 2 < g->nregs && g->regs[net - 2].cell[0]) {
        snprintf(name, size, "%s", g->regs[net - 2].cell);
        return;
    }
    snprintf(name, size, "net %u", net);
}
