/* SPDX-License-Identifier: BSD-2-Clause
 * Sequential evaluator for matrices lowered directly to the export graph.
 * Store Q and the last settled clock for each live storage element.
 */
#include "graph.h"
#include "../seq.h"
#include <stdlib.h>
#include <string.h>

typedef unsigned char level_t;
typedef struct {
    graph_t graph;
    sim_truth_t pins;
    sim_seq_view_t view;
    unsigned *positions;
    unsigned count, *index;
    level_t *value, *pending;
} machine_t;

static const sim_truth_t *pins(const void *ctx) { return &((const machine_t *)ctx)->pins; }
static unsigned count(const void *ctx) { return ((const machine_t *)ctx)->count; }
static size_t bytes(const void *ctx) { return 1 + 2 * count(ctx); }

static void initial(void *ctx, level_t *state)
{
    machine_t *m = ctx;
    memset(state, 0, bytes(ctx));
    for (unsigned i = 0; i < m->count; i++)
        state[1+i] = m->graph.regs[m->index[i]].init;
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

/* Load physical Q without evaluating storage controls. Settle the
 * wires once so the next vector observes the correct clock history. */
void graph_preload_cycle(unsigned char *state) { state[0] = 2; }

static int step(void *ctx, const level_t *state, level_t *next, const level_t *drive,
                unsigned flags, level_t *outputs, level_t *status, char *error, size_t size)
{
    machine_t *m = ctx;
    const graph_t *g = &m->graph;
    level_t *v = m->value;
    memcpy(next, state, bytes(m));
    level_t *q = next + 1, *previous = q + m->count;
    int stable = 0;
    for (unsigned pass = 0; pass <= 2 * m->count + 1; pass++) {
        memset(v, SIM_SEQ_X, g->count);
        v[0] = 0;
        v[1] = 1;
        for (unsigned i = 0; i < m->count; i++) v[g->regs[m->index[i]].q] = q[i];
        if (!settle(m, drive, flags)) break;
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
    return 1;
}

static void destroy(void *ctx)
{
    machine_t *m = ctx;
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
    if (index >= m->count) return 0;
    const storage_t *r = &m->graph.regs[m->index[index]];
    snprintf(name, size, "Q%u", r->q);
    *powerup = r->init == SIM_SEQ_X ? SIM_SEQ_X : '0' + r->init;
    return 1;
}

static int preload(void *ctx, level_t *state, unsigned index, int value)
{
    if (index >= count(ctx)) return 0;
    state[1+index] = (level_t)value;
    return 1;
}

static int read_q(const void *ctx, const level_t *state, unsigned index)
{
    if (index >= count(ctx)) return 0;
    return state[1+index] == SIM_SEQ_X ? SIM_SEQ_X : '0' + state[1+index];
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

sim_seq_model_t *graph_sequence(graph_t *g, unsigned *binding, char *error, size_t size)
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
    sim_seq_set_combinational(model, !m->count && !feedback, m->count ? "storage" : "pad feedback");
    m->graph = *g;
    memset(g, 0, sizeof(*g));
    return model;
fail:
    if (m) destroy(m);
    snprintf(error, size, "out of memory building graph simulator");
    return NULL;
}
