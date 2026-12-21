/* SPDX-License-Identifier: BSD-2-Clause
 * Sequential evaluator for matrices lowered directly to the export graph.
 * Store Q and the last settled clock for each live storage element.
 */
#include "graph.h"
#include "../seq.h"
#include <stdlib.h>
#include <string.h>

typedef unsigned char level_t;
/* A loop level that went unknown because the loop did not settle (it
 * oscillates or races), kept while the loop holds it. */
#define UNSETTLED 'U'
/* GRAPH_LOOP_RACE: a cell of a loop whose level is not stored yet; it is
 * taken from the held levels of the loop's cut nets at its first settle. */
#define FRESH 'F'
/* Loops with at most this many unknown cut nets settle by trying both
 * levels of each, not by the gates' three-valued levels alone. */
#define EXACT_CUTS 10
/* Loops with at most this many cut nets are told apart in messages:
 * one without a settled level for the inputs oscillates. */
#define CLASSIFY_CUTS 12

typedef struct {
    graph_t graph;
    sim_truth_t pins;
    sim_seq_view_t view;
    unsigned *positions;
    unsigned count, *index;
    level_t *value, *pending;
    /* GRAPH_LOOP_STATE: the cut nets hold levels after the registers. */
    graph_loops_t loops;
    unsigned ncuts;
    level_t *feedback, *saved;
    unsigned *unknown;
    unsigned unsettled;          /* a cut net of a loop that did not settle, + 1 */
    /* GRAPH_LOOP_RACE: the cells of each loop that are not cut nets hold
     * levels after the cut nets, cells[first[k]..first[k + 1]) for loop
     * k; delay marks every cell of a loop, its cut nets included. */
    unsigned race, ncells, *cells, *first;
    unsigned char *delay;
    level_t *start;
} machine_t;

static const sim_truth_t *pins(const void *ctx) { return &((const machine_t *)ctx)->pins; }
static unsigned count(const void *ctx)
{
    const machine_t *m = ctx;
    return m->count + m->ncuts;
}
static size_t bytes(const void *ctx)
{
    const machine_t *m = ctx;
    return 1 + 2 * m->count + m->ncuts + m->ncells;
}

static void initial(void *ctx, level_t *state)
{
    machine_t *m = ctx;
    memset(state, 0, bytes(ctx));
    for (unsigned i = 0; i < m->count; i++)
        state[1+i] = m->graph.regs[m->index[i]].init;
    memset(state + 1 + 2 * m->count, SIM_SEQ_X, m->ncuts);
    memset(state + 1 + 2 * m->count + m->ncuts, FRESH, m->ncells);
}

static level_t invert(level_t a) { return a > 1 ? SIM_SEQ_X : !a; }

static level_t resolve(level_t select, level_t yes, level_t no)
{
    return select == 1 ? yes : !select || yes == no ? no : SIM_SEQ_X;
}

static level_t pad(const machine_t *m, unsigned pin)
{
    const pad_t *p = &m->graph.pins[pin];
    level_t data = m->value[p->drive];
    if (p->drain && data == 1) return SIM_SEQ_RELEASE;
    return resolve(m->value[p->enable], data, SIM_SEQ_RELEASE);
}

static int settle(machine_t *m, const level_t *drive, unsigned flags)
{
    const graph_t *g = &m->graph;
    level_t *v = m->value;
    for (unsigned pass = 0; pass <= g->count; pass++) {
        int changed = 0;
        for (unsigned i = 2; i < g->count; i++) {
            net_t n = g->nets[i];
            level_t x;
            switch (n.op) {
            case G_PAD:
                if (g->pins[n.a].output) {
                    x = pad(m, n.a);
                    if (x == SIM_SEQ_RELEASE)
                        x = (flags & SIM_SEQ_DRIVE_OUTPUTS) && !SIM_SEQ_UNDRIVEN_CODE(drive[n.a]) ?
                            drive[n.a] : g->pins[n.a].termination == 2 ? 1 :
                        g->pins[n.a].termination == 3 ? 0 : SIM_SEQ_X;
                } else x = drive[n.a];
                break;
            case G_NOT: x = invert(v[n.a]); break;
            case G_WIRE: x = v[n.a]; break;
            case G_AND: x = resolve(v[n.a], v[n.b], 0); break;
            case G_OR: x = resolve(v[n.a], 1, v[n.b]); break;
            case G_XOR: x = resolve(v[n.a], invert(v[n.b]), v[n.b]); break;
            default: continue;
            }
            if (x != v[i]) changed = 1;
            v[i] = x;
        }
        if (!changed) return 1;
    }
    return 0;
}

/* The level of one net from the levels of its operands. */
static level_t evaluate(const machine_t *m, unsigned i, const level_t *drive, unsigned flags)
{
    const graph_t *g = &m->graph;
    const level_t *v = m->value;
    net_t n = g->nets[i];
    level_t x;
    switch (n.op) {
    case G_PAD:
        if (g->pins[n.a].output) {
            x = pad(m, n.a);
            if (x == SIM_SEQ_RELEASE)
                x = (flags & SIM_SEQ_DRIVE_OUTPUTS) && !SIM_SEQ_UNDRIVEN_CODE(drive[n.a]) ?
                    drive[n.a] : g->pins[n.a].termination == 2 ? 1 :
                g->pins[n.a].termination == 3 ? 0 : SIM_SEQ_X;
        } else x = drive[n.a];
        return x;
    case G_NOT: return invert(v[n.a]);
    case G_WIRE: return v[n.a];
    case G_AND: return resolve(v[n.a], v[n.b], 0);
    case G_OR: return resolve(v[n.a], 1, v[n.b]);
    case G_XOR: return resolve(v[n.a], invert(v[n.b]), v[n.b]);
    default: return v[i];
    }
}

/* The nets of a loop from the levels its cut nets hold. */
static void propagate(machine_t *m, const graph_loop_t *loop, const level_t *drive, unsigned flags)
{
    const graph_loops_t *l = &m->loops;
    for (unsigned k = loop->first; k < loop->end; k++) {
        unsigned i = l->order[k];
        if (!l->is_cut[i]) m->value[i] = evaluate(m, i, drive, flags);
    }
}

static level_t meet(level_t a, level_t b) { return a == b ? a : SIM_SEQ_X; }

/* The levels the gates of a loop give its cut nets (feedback[]), trying
 * both levels of each unknown cut net when there are few. */
static void feedback(machine_t *m, const graph_loop_t *loop, const level_t *drive, unsigned flags)
{
    const unsigned *cuts = m->loops.cuts + loop->cut;
    level_t *v = m->value, *f = m->feedback;
    unsigned nx = 0;
    for (unsigned k = 0; k < loop->ncuts; k++)
        if (v[cuts[k]] > 1) m->unknown[nx++] = cuts[k];
    if (!nx || nx > EXACT_CUTS) {
        propagate(m, loop, drive, flags);
        for (unsigned k = 0; k < loop->ncuts; k++) f[k] = evaluate(m, cuts[k], drive, flags);
        return;
    }
    for (unsigned a = 0; a < 1u << nx; a++) {
        for (unsigned j = 0; j < nx; j++) v[m->unknown[j]] = (level_t)((a >> j) & 1);
        propagate(m, loop, drive, flags);
        for (unsigned k = 0; k < loop->ncuts; k++) {
            level_t x = evaluate(m, cuts[k], drive, flags);
            f[k] = a ? meet(f[k], x) : x;
        }
    }
    for (unsigned j = 0; j < nx; j++) v[m->unknown[j]] = SIM_SEQ_X;
}

/* Settle one loop from the levels held[] of its cut nets. Returns 1 if
 * a cut net ends unknown although it held a known level and its inputs
 * gave known levels: the loop oscillates or races. */
static int settle_loop(machine_t *m, const graph_loop_t *loop, level_t *held,
                       const level_t *drive, unsigned flags)
{
    const unsigned *cuts = m->loops.cuts + loop->cut;
    level_t *v = m->value, *f = m->feedback;
    int known = 1, changed = 1;
    for (unsigned k = 0; k < loop->ncuts; k++) {
        v[cuts[k]] = held[k] == UNSETTLED ? SIM_SEQ_X : held[k];
        if (v[cuts[k]] > 1) known = 0;
    }
    /* Towards unknown wherever a level changes ... */
    for (unsigned round = 0; changed && round <= loop->ncuts + 1; round++) {
        feedback(m, loop, drive, flags);
        changed = 0;
        for (unsigned k = 0; k < loop->ncuts; k++) {
            if (!round && f[k] > 1) known = 0;
            level_t x = meet(v[cuts[k]], f[k]);
            if (x != v[cuts[k]]) changed = 1;
            v[cuts[k]] = x;
        }
    }
    /* ... then to the levels the gates give from there. */
    changed = 1;
    for (unsigned round = 0; changed && round <= loop->ncuts + 1; round++) {
        feedback(m, loop, drive, flags);
        changed = 0;
        for (unsigned k = 0; k < loop->ncuts; k++) {
            if (f[k] != v[cuts[k]]) changed = 1;
            v[cuts[k]] = f[k];
        }
    }
    int unsettled = 0;
    for (unsigned k = 0; k < loop->ncuts; k++) {
        if (changed) v[cuts[k]] = SIM_SEQ_X;
        int lost = v[cuts[k]] > 1 && (known || held[k] == UNSETTLED);
        if (lost && !m->unsettled) m->unsettled = cuts[k] + 1;
        unsettled |= lost;
        held[k] = v[cuts[k]] > 1 ? (lost ? UNSETTLED : SIM_SEQ_X) : v[cuts[k]];
    }
    propagate(m, loop, drive, flags);
    return unsettled;
}

/* GRAPH_LOOP_RACE: the nets of a loop that are no cell, from the levels
 * of its cells. */
static void between(machine_t *m, const graph_loop_t *loop, const level_t *drive, unsigned flags)
{
    const graph_loops_t *l = &m->loops;
    for (unsigned k = loop->first; k < loop->end; k++) {
        unsigned i = l->order[k];
        if (!m->delay[i]) m->value[i] = evaluate(m, i, drive, flags);
    }
}

/* GRAPH_LOOP_RACE: settle loop number index with every cell (cut nets,
 * signals, pads) as state, from the levels they held before (held[] for
 * the cut nets, kept[] for the other cells): three-valued settling
 * (Eichelberger). First every cell goes towards unknown where its gate
 * gives another level, until nothing changes; then each takes what its
 * gate gives, until nothing changes. A cell that ends at a known level
 * ends there in every order in which the cells switch, and each cell
 * stands for any delay; one that ends unknown although it held a known
 * level depends on that order (a race) or never settles. Other nets of
 * the loop follow their cells at once, as a cell evaluates its logic. */
static void settle_race(machine_t *m, unsigned index, level_t *held, level_t *kept,
                        const level_t *drive, unsigned flags)
{
    const graph_loop_t *loop = &m->loops.loops[index];
    const unsigned *cuts = m->loops.cuts + loop->cut, *cells = m->cells + m->first[index];
    unsigned ncells = m->first[index + 1] - m->first[index], total = loop->ncuts + ncells;
    level_t *v = m->value, *start = m->start, *f = m->start + total;
    int fresh = 0;
    for (unsigned k = 0; k < loop->ncuts; k++)
        v[cuts[k]] = held[k] == UNSETTLED ? SIM_SEQ_X : held[k];
    for (unsigned j = 0; j < ncells; j++) fresh |= kept[j] == FRESH;
    if (fresh) {
        /* Not stored yet: as the cut nets' levels give them. */
        propagate(m, loop, drive, flags);
        for (unsigned j = 0; j < ncells; j++)
            if (kept[j] == FRESH) kept[j] = v[cells[j]];
    }
    for (unsigned j = 0; j < ncells; j++) v[cells[j]] = kept[j] == UNSETTLED ? SIM_SEQ_X : kept[j];
#define CELL(k) ((k) < loop->ncuts ? cuts[k] : cells[(k) - loop->ncuts])
    int known = 1;
    for (unsigned k = 0; k < total; k++) {
        start[k] = v[CELL(k)];
        if (start[k] > 1) known = 0;
    }
    for (int phase = 0; phase < 2; phase++) {
        int changed = 1;
        for (unsigned round = 0; changed && round <= total + 1; round++) {
            between(m, loop, drive, flags);
            for (unsigned k = 0; k < total; k++) {
                f[k] = evaluate(m, CELL(k), drive, flags);
                /* The levels around the loop are known if its gates give
                 * known levels from the known levels it held. */
                if (!phase && !round && f[k] > 1) known = 0;
            }
            changed = 0;
            for (unsigned k = 0; k < total; k++) {
                level_t x = phase ? f[k] : meet(v[CELL(k)], f[k]);
                if (x != v[CELL(k)]) changed = 1;
                v[CELL(k)] = x;
            }
        }
        if (changed)
            for (unsigned k = 0; k < total; k++) v[CELL(k)] = SIM_SEQ_X;
    }
    between(m, loop, drive, flags);
    int lost = 0;
    for (unsigned k = 0; k < total; k++) {
        int was = k < loop->ncuts ? held[k] : kept[k - loop->ncuts];
        if (v[CELL(k)] > 1 && (known || was == UNSETTLED)) lost = 1;
    }
    if (lost && !m->unsettled) {
        /* Named by a cut net that lost its level, else by the first. */
        unsigned name = cuts[0];
        for (unsigned k = loop->ncuts; k-- > 0;)
            if (v[cuts[k]] > 1) name = cuts[k];
        m->unsettled = name + 1;
    }
    for (unsigned k = 0; k < total; k++) {
        level_t x = v[CELL(k)];
        if (x > 1 && lost) x = UNSETTLED;
        if (k < loop->ncuts) held[k] = x;
        else kept[k - loop->ncuts] = x;
    }
#undef CELL
}

/* All nets in dependency order, each loop settled from held[]. */
static void settle_loops(machine_t *m, level_t *held, const level_t *drive, unsigned flags)
{
    const graph_loops_t *l = &m->loops;
    unsigned next = 0;
    m->unsettled = 0;
    for (unsigned k = 0; k < l->count;) {
        if (next < l->nloops && l->loops[next].first == k) {
            const graph_loop_t *loop = &l->loops[next++];
            if (m->race)
                settle_race(m, next - 1, held + loop->cut, held + m->ncuts + m->first[next - 1],
                            drive, flags);
            else
                settle_loop(m, loop, held + loop->cut, drive, flags);
            k = loop->end;
            continue;
        }
        unsigned i = l->order[k++];
        if (i >= 2) m->value[i] = evaluate(m, i, drive, flags);
    }
}

/* Whether the loop of a cut net has no settled level at all for the
 * current levels around it (it oscillates); 0 if it has one or more (a
 * race) or is too large to tell. Leaves the settled levels in place. */
static int oscillates(machine_t *m, unsigned net, const level_t *drive, unsigned flags)
{
    const graph_loops_t *l = &m->loops;
    const graph_loop_t *loop = NULL;
    for (unsigned i = 0; i < l->nloops && !loop; i++)
        for (unsigned k = 0; k < l->loops[i].ncuts; k++)
            if (l->cuts[l->loops[i].cut + k] == net) loop = &l->loops[i];
    if (!loop || loop->ncuts > CLASSIFY_CUTS) return 0;
    const unsigned *cuts = l->cuts + loop->cut;
    for (unsigned k = 0; k < loop->ncuts; k++) m->saved[k] = m->value[cuts[k]];
    int found = 0;
    for (unsigned a = 0; a < 1u << loop->ncuts && !found; a++) {
        for (unsigned k = 0; k < loop->ncuts; k++) m->value[cuts[k]] = (level_t)((a >> k) & 1);
        propagate(m, loop, drive, flags);
        found = 1;
        for (unsigned k = 0; k < loop->ncuts; k++)
            if (evaluate(m, cuts[k], drive, flags) != m->value[cuts[k]]) found = 0;
    }
    for (unsigned k = 0; k < loop->ncuts; k++) m->value[cuts[k]] = m->saved[k];
    propagate(m, loop, drive, flags);
    return !found;
}

/* Load physical Q without evaluating storage controls. Settle the
 * wires once so the next vector observes the correct clock history. */
void graph_preload_cycle(unsigned char *state) { state[0] = 2; }

/* Whether a net reads one of the marked cut nets, through gates and pads. */
static int reaches(machine_t *m, unsigned root, const unsigned char *marked, unsigned char *seen,
                   unsigned *stack)
{
    const graph_t *g = &m->graph;
    unsigned sp = 0, found = 0;
    if (root >= g->count) return 0;
    stack[sp++] = root;
    seen[root] = 1;
    while (sp && !found) {
        unsigned n = stack[--sp], ops[2], k = 0;
        if (marked[n]) {
            found = 1;
            break;
        }
        net_t x = g->nets[n];
        switch (x.op) {
        case G_WIRE: case G_NOT: ops[k++] = x.a; break;
        case G_AND: case G_OR: case G_XOR: ops[k++] = x.a; ops[k++] = x.b; break;
        case G_PAD:
            if (g->pins[x.a].output) {
                ops[k++] = g->pins[x.a].drive;
                ops[k++] = g->pins[x.a].enable;
            }
            break;
        default: break;
        }
        for (unsigned j = 0; j < k; j++) {
            if (ops[j] >= g->count || seen[ops[j]]) continue;
            seen[ops[j]] = 1;
            stack[sp++] = ops[j];
        }
    }
    return (int)found;
}

/* Outputs left unknown by a loop that did not settle: unsettled, and
 * without SIM_SEQ_ALLOW_UNKNOWN an error that names the loop. */
static int unsettled_outputs(machine_t *m, const level_t *held, const level_t *drive,
                             unsigned flags, level_t *outputs, level_t *status, char *error,
                             size_t size)
{
    const graph_t *g = &m->graph;
    unsigned first = 0;
    for (unsigned k = 0; k < m->ncuts && !first; k++)
        if (held[k] == UNSETTLED) first = m->loops.cuts[k] + 1;
    for (unsigned j = 0; j < m->ncells && !first; j++)
        if (held[m->ncuts + j] == UNSETTLED) first = m->cells[j] + 1;
    if (!first) return 1;
    unsigned char *marked = calloc(g->count, 2);
    unsigned *stack = malloc((size_t)g->count * sizeof(*stack));
    if (!marked || !stack) {
        free(marked);
        free(stack);
        snprintf(error, size, "out of memory");
        return 0;
    }
    unsigned char *seen = marked + g->count;
    for (unsigned k = 0; k < m->ncuts; k++)
        if (held[k] == UNSETTLED) marked[m->loops.cuts[k]] = 1;
    for (unsigned j = 0; j < m->ncells; j++)
        if (held[m->ncuts + j] == UNSETTLED) marked[m->cells[j]] = 1;
    unsigned pin = 0;
    for (unsigned i = 0; i < m->view.noutputs; i++) {
        unsigned p = m->view.outputs[i];
        if (outputs[p] != SIM_SEQ_X) continue;
        memset(seen, 0, g->count);
        if (!reaches(m, g->pins[p].drive, marked, seen, stack) &&
            !reaches(m, g->pins[p].enable, marked, seen, stack))
            continue;
        status[p] |= SIM_SEQ_UNSTABLE;
        if (!pin) pin = p;
    }
    free(marked);
    free(stack);
    if (!pin || (flags & SIM_SEQ_ALLOW_UNKNOWN)) return 1;
    char name[64];
    unsigned net = m->unsettled ? m->unsettled - 1 : first - 1;
    graph_net_name(g, net, name, sizeof(name));
    if (!m->unsettled)
        snprintf(error, size, "P%u is indeterminate: the combinational loop through %s did not "
                 "settle at an earlier step and holds an unknown level", pin, name);
    else
        snprintf(error, size, "P%u is indeterminate: the combinational loop through %s %s", pin,
                 name, oscillates(m, net, drive, flags) ? "oscillates" :
                 "has no single settled level (a race)");
    return 0;
}

static int step(void *ctx, const level_t *state, level_t *next, const level_t *drive,
                unsigned flags, level_t *outputs, level_t *status, char *error, size_t size)
{
    machine_t *m = ctx;
    const graph_t *g = &m->graph;
    level_t *v = m->value;
    memcpy(next, state, bytes(m));
    level_t *q = next + 1, *previous = q + m->count, *held = previous + m->count;
    int stable = 0;
    for (unsigned pass = 0; pass <= 2 * m->count + 1; pass++) {
        memset(v, SIM_SEQ_X, g->count);
        v[0] = 0;
        v[1] = 1;
        for (unsigned i = 0; i < m->count; i++) v[g->regs[m->index[i]].q] = q[i];
        if (m->ncuts) settle_loops(m, held, drive, flags);
        else if (!settle(m, drive, flags)) break;
        stable = 1;
        for (unsigned i = 0; i < m->count; i++) {
            const storage_t *r = &g->regs[m->index[i]];
            level_t clk = v[r->clock];
            if (next[0] == 2) {
                previous[i] = clk;
                continue;
            }
            level_t edge = r->latch ? clk : next[0] ? resolve(previous[i], 0, clk) : 0;
            if (next[0] && r->dual)
                edge = resolve(previous[i], invert(clk), clk);
            level_t data = v[r->data];
            if (r->toggle) data = resolve(data, invert(q[i]), q[i]);
            data = resolve(v[r->enable], data, q[i]);
            level_t x = resolve(edge, resolve(v[r->sync_set], 1, data), q[i]);
            x = resolve(v[r->preset], 1, x);
            level_t cleared = r->reset_first ? 0 : resolve(v[r->preset], SIM_SEQ_X, 0);
            x = resolve(v[r->clear], cleared, x);
            previous[i] = clk;
            m->pending[i] = x;
            if (x != q[i]) stable = 0;
        }
        if (stable) break;
        memcpy(q, m->pending, m->count);
    }
    next[0] = 1;
    for (unsigned i = 0; i < m->view.noutputs; i++) {
        unsigned p = m->view.outputs[i];
        level_t x = pad(m, p);
        outputs[p] = x <= 1 ? '0' + x : x;
        if (!stable) {
            status[p] |= SIM_SEQ_UNSTABLE;
            outputs[p] = SIM_SEQ_X;
        }
    }
    if (!stable && !(flags & SIM_SEQ_ALLOW_UNKNOWN)) {
        snprintf(error, size, "%s did not settle", g->device);
        return 0;
    }
    return !stable || !m->ncuts || unsettled_outputs(m, held, drive, flags, outputs, status,
                                                     error, size);
}

static void destroy(void *ctx)
{
    machine_t *m = ctx;
    graph_loops_free(&m->loops);
    free(m->cells);
    free(m->first);
    free(m->delay);
    free(m->start);
    free(m->feedback);
    free(m->saved);
    free(m->unknown);
    graph_free(&m->graph);
    free(m->value);
    free(m->pending);
    free(m->positions);
    free(m->index);
    free(m);
}

static int describe(const void *ctx, unsigned index, char *name, size_t size, level_t *powerup)
{
    const machine_t *m = ctx;
    if (index >= count(ctx)) return 0;
    if (index >= m->count) {
        snprintf(name, size, "L%u", m->loops.cuts[index - m->count]);
        *powerup = SIM_SEQ_X;
        return 1;
    }
    const storage_t *r = &m->graph.regs[m->index[index]];
    snprintf(name, size, "Q%u", r->q);
    *powerup = r->init == SIM_SEQ_X ? SIM_SEQ_X : '0' + r->init;
    return 1;
}

/* Registers are state[1..count], loop levels after the clocks. */
static unsigned offset(const machine_t *m, unsigned index)
{
    return index < m->count ? 1 + index : 1 + m->count + index;
}

static int preload(void *ctx, level_t *state, unsigned index, int value)
{
    if (index >= count(ctx)) return 0;
    state[offset(ctx, index)] = (level_t)value;
    return 1;
}

static int read_q(const void *ctx, const level_t *state, unsigned index)
{
    if (index >= count(ctx)) return 0;
    level_t x = state[offset(ctx, index)];
    return x > 1 ? SIM_SEQ_X : '0' + x;
}

/* The first byte says whether inputs have settled; Q and the clock
 * history are levels. */
static int unknown(const void *ctx, const level_t *state, unsigned char *mask)
{
    size_t n = bytes(ctx);
    int count = 0;
    mask[0] = 0;
    for (size_t i = 1; i < n; i++) {
        mask[i] = state[i] == SIM_SEQ_X;
        count += mask[i];
    }
    return count;
}

/* The graph keeps no pin levels. */
static int keepers(const void *ctx, unsigned *pin)
{
    memset(pin, 0, bytes(ctx) * sizeof(*pin));
    return 0;
}

/* GRAPH_LOOP_RACE: the cells of each loop. In a graph built from
 * equations a cell is a signal (a macrocell, an expander, a pad) and
 * evaluates its logic at once; elsewhere every net of a loop is one. Cut
 * nets and pads are cells too. */
static int race_cells(machine_t *m, const graph_t *g)
{
    const graph_loops_t *l = &m->loops;
    unsigned largest = 0;
    m->race = 1;
    m->delay = calloc(g->count + 1, 1);
    m->first = calloc(l->nloops + 1, sizeof(*m->first));
    m->cells = malloc((g->count + 1) * sizeof(*m->cells));
    if (!m->delay || !m->first || !m->cells) return 0;
    for (unsigned k = 0; k < l->nloops; k++) {
        const graph_loop_t *loop = &l->loops[k];
        m->first[k] = m->ncells;
        for (unsigned i = loop->first; i < loop->end; i++) {
            unsigned n = l->order[i];
            int signal = g->nsignals ? n >= 2 && n - 2 < g->nsignals : 1;
            if (l->is_cut[n]) m->delay[n] = 1;
            else if (signal || g->nets[n].op == G_PAD) {
                m->delay[n] = 1;
                m->cells[m->ncells++] = n;
            }
        }
        unsigned total = loop->ncuts + m->ncells - m->first[k];
        if (total > largest) largest = total;
    }
    m->first[l->nloops] = m->ncells;
    m->start = malloc(2 * (size_t)largest + 1);
    return m->start != NULL;
}

sim_seq_model_t *graph_sequence(graph_t *g, unsigned *binding, char *error, size_t size)
{
    return graph_sequence_ex(g, binding, 0, error, size);
}

sim_seq_model_t *graph_sequence_ex(graph_t *g, unsigned *binding, unsigned flags,
                                   char *error, size_t size)
{
    static const sim_seq_ops_t ops = {
        pins, bytes, initial, step, destroy, count, describe, preload, read_q, unknown, keepers
    };
    machine_t *m = calloc(1, sizeof(*m));
    if (!m) goto fail;
    m->index = calloc(g->nregs + 1, sizeof(*m->index));
    m->value = malloc(g->count);
    m->pending = malloc(g->nregs + 1);
    if (!m->value || !m->index || !m->pending) goto fail;
    if (flags & GRAPH_LOOP_STATE) {
        if (!graph_find_loops(g, &m->loops)) goto fail;
        if (m->loops.ncuts) {
            m->ncuts = m->loops.ncuts;
            m->feedback = malloc(m->ncuts);
            m->saved = malloc(m->ncuts);
            m->unknown = malloc(m->ncuts * sizeof(*m->unknown));
            if (!m->feedback || !m->saved || !m->unknown) goto fail;
            if ((flags & GRAPH_LOOP_RACE) && !race_cells(m, g)) goto fail;
        } else {
            graph_loops_free(&m->loops);
        }
    }
    sim_truth_t *t = &m->pins;
    snprintf(t->device, sizeof(t->device), "%s", g->device);
    unsigned n = g->npins;
    if (!n || n > UINT16_MAX) goto fail;
    unsigned *inputs = t->inputs, *outputs = t->outputs;
    unsigned char *role = t->role;
    if (n >= SIM_TRUTH_PINS) {
        m->positions = calloc(n+1, 2*sizeof(unsigned)+1);
        if (!m->positions) goto fail;
        inputs = m->positions;
        outputs = inputs + n + 1;
        role = (unsigned char *)(outputs + n + 1);
    }
    int feedback = 0;
    for (unsigned p = 1; p <= n; p++) {
        if (g->pins[p].output) {
            role[p] = SIM_PIN_OUTPUT;
            outputs[t->noutputs++] = p;
            feedback |= g->pins[p].input;
        } else if (g->pins[p].input) {
            role[p] = SIM_PIN_INPUT;
            inputs[t->ninputs++] = p;
        }
    }
    t->npins = n;
    m->view = (sim_seq_view_t){t->device, n, t->ninputs, t->noutputs, role, inputs, outputs};
    sim_seq_model_t *model = sim_seq_create_n(m, &ops, &m->view);
    if (!model) goto fail;
    for (unsigned p = 1; p <= n; p++) {
        if (*g->pins[p].ball) sim_seq_set_ball(model, p, g->pins[p].ball);
        if (g->pins[p].termination == 2 || g->pins[p].termination == 3)
            sim_seq_set_pull(model, p, g->pins[p].termination == 2);
    }
    for (unsigned i = 0; i < g->nregs; i++) {
        if (!g->regs[i].q) continue;
        m->index[m->count++] = i;
        net_t clk = g->nets[g->regs[i].clock];
        if (clk.op == G_NOT) clk = g->nets[clk.a];
        if (clk.op == G_PAD) sim_seq_set_clock(model, clk.a);
    }
    for (unsigned p = 1; p <= g->npins; p++) {
        if (binding) binding[p] = 0;
        if (!g->pins[p].output) continue;
        unsigned id = g->pins[p].drive;
        /* Only cross buffers and polarity, never combinational logic
         * with more than one source. Stop on a wire feedback loop. */
        for (unsigned hops = 0; hops < g->count; hops++) {
            net_t wire = g->nets[id];
            if (wire.op != G_WIRE && wire.op != G_NOT) break;
            id = wire.a;
        }
        if (g->nets[id].op != G_STATE) continue;
        for (unsigned i = 0; i < m->count; i++) {
            if (g->regs[m->index[i]].q != id) continue;
            role[p] = SIM_PIN_REGISTER;
            if (binding) binding[p] = i+1;
            break;
        }
    }
    sim_seq_set_loops(model, m->ncuts);
    sim_seq_set_combinational(model, !m->count && !feedback && !m->ncuts,
                              m->count ? "storage" : m->ncuts ? "combinational loop" : "pad feedback");
    m->graph = *g;
    memset(g, 0, sizeof(*g));
    return model;
fail:
    if (m) destroy(m);
    snprintf(error, size, "out of memory building graph simulator");
    return NULL;
}
