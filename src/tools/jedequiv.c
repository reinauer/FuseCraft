/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Equivalence of two decoded fuse maps by matching their registers.
 *
 * Both maps are the export graphs csim -f evaluates. Every input pin is
 * a variable, and so is every register; a register stands for its
 * class, the registers assumed to hold the same value (each one
 * normalized by its power-up level, so that a register may match the
 * complement of another). Starting from one class for all registers
 * with a known power-up level, classes are split until the registers of
 * each class have the same clock and the same next value, reset and
 * preset as functions of the inputs and the classes. The classes then
 * hold at power-up and after every step, so two maps whose output pins
 * follow the same functions under them behave alike from power-up on,
 * for any number of inputs. The functions are binary decision diagrams.
 *
 * A combinational loop is cut at a feedback net (graph_find_loops), which
 * then holds the level the loop last settled at, as the graph model does
 * with GRAPH_LOOP_STATE. Such a net is matched like a register whose next
 * level is the one its loop settles at: the loop's function of the held
 * level, the inputs, the registers and the loops before it. Its power-up
 * level is unknown, so one held net of each map may share a class, and the
 * proof holds for every power-up level the two share. A loop settles as
 * the graph model settles it, computed in two rails (may be 0, may be 1)
 * per cut net; one that could oscillate or race for some inputs and held
 * levels it can keep (settled for some levels around it, as after a step
 * and, taken so, at power-up) has no next level: no proof.
 *
 * Two fits of one loop may read its cells in other numbers, so that the
 * maps cut it at different cells, whose held levels do not pair. Where
 * the held nets do not match, the right map is cut again at the cells of
 * the names the left one is cut at, and its held nets are paired by those
 * names (equiv_recut); only a proof counts from that try.
 */
#include "platform.h"
#include "jedequiv.h"
#include "jedrace.h"
#include "xc95_bdd.h"

#include "sim_seq.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define NODE_LIMIT 6000000u
/* Tried once where NODE_LIMIT is not enough (about 1 GB at most). */
#define NODE_LIMIT_LARGE 24000000u
#define MEMO_NONE (-2)
/* Pairings of held nets tried where simulation leaves a choice. */
#define PAIRING_ATTEMPTS 16u
#define MEMO_BUSY (-3)

typedef struct {
    const graph_t *g;
    int *reg_of_net;           /* net -> index into the register list, -1 */
    XBdd *memo;
    unsigned char *seen;       /* ordering walk */
    graph_loops_t loops;
    int *cut_of_net;           /* cut net -> index into the register list, -1 */
    int *loop_of_net;          /* net -> its loop, -1 outside loops */
    XBdd *held;                /* memo of loop nets from the held levels */
} side_t;

typedef struct {
    int side;
    unsigned index;            /* storage number in its graph */
    int phase;                 /* power-up level, the value that reads as 0 */
    int known;                 /* power-up level is 0 or 1 */
    int var;                   /* own variable */
    unsigned cls;
    XBdd sig[5];
    int latch, dual;
    int loop;                  /* a held net of a loop (index is the net) */
    XBdd next;                 /* its settled level, while a round lasts */
    int fresh;                 /* a variable for its level while its loop settles */
    XBdd race;                 /* where its loop does not settle (first cut only) */
    uint64_t reach;            /* the output pins that read it, hashed */
    uint64_t *seen, *high;     /* its simulated levels (held nets): known, 1; or NULL */
} reg_t;

typedef struct {
    side_t side[2];
    reg_t *regs;
    unsigned nregs;
    int *pin_var;              /* per pin, -1 until used */
    unsigned npins;
    int nvars;
    int *rep_var;              /* per class: the variable of its first member */
    unsigned nclasses;
    int loop, missing;
    const char *what;          /* the failing part, for the message */
    char why[192];
    /* With loops, a difference is held back for jedrace_confirm: its pin
     * and input levels (per pin, 0 or 1, 2 where any level will do). */
    unsigned char *held_inputs;
    unsigned held_pin;
    uint64_t *trace;           /* simulated levels of the held nets */
    unsigned words;            /* per held net and kind (known, level) */
    unsigned attempt;          /* pairing attempt: how ties are broken */
    size_t limit;              /* decision diagram nodes */
    int simulated;
    int by_pins;               /* last resort: pair held nets by output pins alone */
    int by_name;               /* recut: pair held nets by the names of their cells */
    int ties;                  /* the pairing chose among equal candidates */
} ctx_t;

static int var_of_class(const ctx_t *c, unsigned cls) { return c->rep_var[cls]; }

static int pin_variable(ctx_t *c, unsigned pin)
{
    if (pin > c->npins) return -1;
    if (c->pin_var[pin] < 0) c->pin_var[pin] = c->nvars++;
    return c->pin_var[pin];
}

/* Number the variables in the order a walk from the pins meets them, so
 * that the inputs of one function lie close together. */
static void order(ctx_t *c, int s, unsigned n)
{
    side_t *sd = &c->side[s];
    const graph_t *g = sd->g;
    /* An explicit stack keeps deep graphs off the C stack. */
    unsigned cap = 64, top = 0;
    unsigned *stack = malloc(cap * sizeof(*stack));
    if (!stack) return;
    stack[top++] = n;
    while (top) {
        n = stack[--top];
        if (n >= g->count || sd->seen[n]) continue;
        sd->seen[n] = 1;
        if (sd->cut_of_net[n] >= 0 && c->regs[sd->cut_of_net[n]].var < 0)
            c->regs[sd->cut_of_net[n]].var = c->nvars++;
        const net_t *x = &g->nets[n];
        unsigned next[6], k = 0;
        switch (x->op) {
        case G_PAD:
            pin_variable(c, x->a);
            if (x->a <= g->npins && g->pins[x->a].output) {
                next[k++] = g->pins[x->a].drive;
                next[k++] = g->pins[x->a].enable;
            }
            break;
        case G_STATE: {
            int r = sd->reg_of_net[n];
            if (r >= 0) {
                reg_t *reg = &c->regs[r];
                if (reg->var < 0) reg->var = c->nvars++;
                const storage_t *st = &g->regs[reg->index];
                next[k++] = st->data;
                next[k++] = st->clock;
                next[k++] = st->enable;
                next[k++] = st->clear;
                next[k++] = st->preset;
                next[k++] = st->sync_set;
            }
            break;
        }
        case G_NOT:
        case G_WIRE:
            next[k++] = x->a;
            break;
        case G_AND:
        case G_OR:
        case G_XOR:
            next[k++] = x->b;
            next[k++] = x->a;
            break;
        default:
            break;
        }
        for (unsigned i = 0; i < k; i++) {
            if (top == cap) {
                unsigned *p = realloc(stack, 2 * cap * sizeof(*stack));
                if (!p) {
                    free(stack);
                    return;
                }
                stack = p;
                cap *= 2;
            }
            stack[top++] = next[k - 1 - i];
        }
    }
    free(stack);
}

/* A net in the settled context (net), or with the cut nets of one loop
 * at their held levels (inside, while that loop's settled level is
 * computed). */
static XBdd net(ctx_t *c, int s, unsigned n);
static XBdd inside(ctx_t *c, int s, unsigned n, int loop);
static XBdd value(ctx_t *c, int s, unsigned n, int loop)
{
    return loop < 0 ? net(c, s, n) : inside(c, s, n, loop);
}

static XBdd state_value(ctx_t *c, const reg_t *r)
{
    XBdd v = xbdd_var(var_of_class(c, r->cls));
    return r->phase ? xbdd_not(v) : v;
}

/* The pad of an output pin: the drive while enabled and not released
 * by an open drain, else whatever drives the pin from outside. */
static XBdd released(ctx_t *c, int s, unsigned pin, XBdd *data, int loop)
{
    const graph_t *g = c->side[s].g;
    const pad_t *p = &g->pins[pin];
    *data = value(c, s, p->drive, loop);
    XBdd off = xbdd_not(value(c, s, p->enable, loop));
    if (p->drain) off = xbdd_or(off, *data);
    return off;
}

/* The function of net n's own gate, its operands in context loop. */
static XBdd gate(ctx_t *c, int s, unsigned n, int loop)
{
    side_t *sd = &c->side[s];
    const graph_t *g = sd->g;
    const net_t *x = &g->nets[n];
    XBdd r = XBDD_FAIL;
    switch (x->op) {
    case G_CONST: r = x->a ? XBDD_TRUE : XBDD_FALSE; break;
    case G_WIRE: r = value(c, s, x->a, loop); break;
    case G_NOT: r = xbdd_not(value(c, s, x->a, loop)); break;
    case G_AND: r = xbdd_and(value(c, s, x->a, loop), value(c, s, x->b, loop)); break;
    case G_OR: r = xbdd_or(value(c, s, x->a, loop), value(c, s, x->b, loop)); break;
    case G_XOR: r = xbdd_xor(value(c, s, x->a, loop), value(c, s, x->b, loop)); break;
    case G_PAD: {
        int v = pin_variable(c, x->a);
        if (v < 0) {
            c->missing = 1;
            break;
        }
        XBdd outside = xbdd_var(v);
        if (g->pins[x->a].output) {
            XBdd data, off = released(c, s, x->a, &data, loop);
            r = xbdd_ite(off, outside, data);
        } else
            r = outside;
        break;
    }
    case G_STATE: {
        int k = sd->reg_of_net[n];
        if (k < 0) c->missing = 1;
        else r = state_value(c, &c->regs[k]);
        break;
    }
    default:
        c->missing = 1;
        break;
    }
    return r;
}

/* f with the level b of each cut net j of a loop replaced by what that
 * net may hold: 1 where may1[j], 0 where may0[j] (an existential choice). */
static XBdd choose_levels(const reg_t *const *cut, unsigned k, XBdd f, const XBdd *may0,
                          const XBdd *may1)
{
    for (unsigned j = 0; j < k && f >= 0; j++)
        f = xbdd_or(xbdd_and(xbdd_cofactor(f, cut[j]->fresh, 1), may1[j]),
                    xbdd_and(xbdd_cofactor(f, cut[j]->fresh, 0), may0[j]));
    return f;
}

/* The levels a loop settles at from its held levels, as the graph model
 * computes them, in two rails per cut net (may be 0, may be 1): first
 * towards unknown wherever a level changes, then to what the gates give.
 * Where a net may be both, the loop oscillates or races (race of the
 * first cut). The settled level of each cut net goes to its next. */
static int settle_loop(ctx_t *c, int s, int loop)
{
    side_t *sd = &c->side[s];
    const graph_loop_t *l = &sd->loops.loops[loop];
    unsigned k = l->ncuts;
    /* Per call: settling a loop settles the loops before it first. */
    const reg_t **cut = malloc(k * sizeof(*cut));
    XBdd *f = malloc(5 * k * sizeof(*f)), *may0 = f + k, *may1 = may0 + k, *next = may1 + k;
    if (!cut || !f) {
        free(cut);
        free(f);
        return 0;
    }
    for (unsigned j = 0; j < k; j++) {
        reg_t *r = &c->regs[sd->cut_of_net[sd->loops.cuts[l->cut + j]]];
        cut[j] = r;
        r->next = MEMO_BUSY;
    }
    int ok = 0;
    /* The held levels the loop could keep, settled for some levels around
     * it: those it holds after any step, and at power-up. */
    XBdd keep = XBDD_TRUE;
    /* The gates of each cut net, its loop's cut nets at levels of their own. */
    for (unsigned j = 0; j < k; j++) {
        XBdd g = gate(c, s, cut[j]->index, loop);
        keep = xbdd_and(keep, xbdd_not(xbdd_xor(g, state_value(c, cut[j]))));
        for (unsigned i = 0; i < k && g >= 0; i++)
            g = xbdd_compose(g, var_of_class(c, cut[i]->cls), xbdd_lit(cut[i]->fresh, cut[i]->phase));
        if (g < 0) goto done;
        f[j] = g;
    }
    for (unsigned j = 0; j < k; j++) {
        may1[j] = state_value(c, cut[j]);
        may0[j] = xbdd_not(may1[j]);
    }
    for (int phase = 0; phase < 2; phase++) {
        int changed = 1;
        for (unsigned round = 0; changed && round <= k + 1; round++) {
            changed = 0;
            for (unsigned j = 0; j < k; j++) {
                XBdd one = choose_levels(cut, k, f[j], may0, may1);
                XBdd zero = choose_levels(cut, k, xbdd_not(f[j]), may0, may1);
                if (one < 0 || zero < 0) goto done;
                if (!phase) {
                    one = xbdd_or(one, may1[j]);
                    zero = xbdd_or(zero, may0[j]);
                }
                next[2 * j] = zero;
                next[2 * j + 1] = one;
            }
            for (unsigned j = 0; j < k; j++) {
                if (next[2 * j] != may0[j] || next[2 * j + 1] != may1[j]) changed = 1;
                may0[j] = next[2 * j];
                may1[j] = next[2 * j + 1];
            }
        }
        if (changed) {
            for (unsigned j = 0; j < k; j++) may0[j] = may1[j] = XBDD_TRUE;
            break;
        }
    }
    XBdd race = XBDD_FALSE;
    for (unsigned j = 0; j < k; j++) race = xbdd_or(race, xbdd_and(may0[j], may1[j]));
    if (race < 0) goto done;
    if (race != XBDD_FALSE && keep >= 0) {
        /* Held levels that no step leaves (such as both sides of a
         * cross-coupled latch high once its inputs are released) do not
         * occur: keep them out. */
        int n = xbdd_support(keep, NULL, 0), *vars = n > 0 ? malloc(n * sizeof(*vars)) : NULL;
        if (vars) {
            xbdd_support(keep, vars, n);
            for (int i = 0; i < n && keep >= 0; i++) {
                unsigned j = 0;
                while (j < k && var_of_class(c, cut[j]->cls) != vars[i]) j++;
                if (j == k)
                    keep = xbdd_or(xbdd_cofactor(keep, vars[i], 0), xbdd_cofactor(keep, vars[i], 1));
            }
            free(vars);
            if (keep >= 0) race = xbdd_and(race, keep);
        }
        if (race < 0) goto done;
    }
    for (unsigned j = 0; j < k; j++) ((reg_t *)cut[j])->next = may1[j];
    ((reg_t *)cut[0])->race = race;
    ok = 1;
done:
    if (!ok)
        for (unsigned j = 0; j < k; j++) ((reg_t *)cut[j])->next = XBDD_FAIL;
    free(cut);
    free(f);
    return ok;
}

/* The level a held net settles at: its loop settled, with everything
 * before the loop settled too. */
static XBdd settled(ctx_t *c, int s, reg_t *r)
{
    if (r->next == MEMO_BUSY) {
        c->loop = 1;
        return XBDD_FAIL;
    }
    if (r->next == MEMO_NONE && !settle_loop(c, s, c->side[s].loop_of_net[r->index]))
        return XBDD_FAIL;
    return r->next;
}

static XBdd inside(ctx_t *c, int s, unsigned n, int loop)
{
    side_t *sd = &c->side[s];
    if (n >= sd->g->count) {
        c->missing = 1;
        return XBDD_FAIL;
    }
    if (sd->loop_of_net[n] != loop) return net(c, s, n);
    if (sd->cut_of_net[n] >= 0) return state_value(c, &c->regs[sd->cut_of_net[n]]);
    if (sd->held[n] == MEMO_BUSY) {
        c->loop = 1;
        return XBDD_FAIL;
    }
    if (sd->held[n] != MEMO_NONE) return sd->held[n];
    sd->held[n] = MEMO_BUSY;
    sd->held[n] = gate(c, s, n, loop);
    return sd->held[n];
}

static XBdd net(ctx_t *c, int s, unsigned n)
{
    side_t *sd = &c->side[s];
    const graph_t *g = sd->g;
    if (n >= g->count) {
        c->missing = 1;
        return XBDD_FAIL;
    }
    if (sd->cut_of_net[n] >= 0) return settled(c, s, &c->regs[sd->cut_of_net[n]]);
    if (sd->memo[n] == MEMO_BUSY) {
        c->loop = 1;
        return XBDD_FAIL;
    }
    if (sd->memo[n] != MEMO_NONE) return sd->memo[n];
    sd->memo[n] = MEMO_BUSY;
    XBdd r = gate(c, s, n, -1);
    sd->memo[n] = r;
    return r;
}

/* The behaviour of a register, normalized by its power-up level: the
 * clock; when an asynchronous control is active, and the level it sets;
 * the level an edge loads otherwise. Each part matters only where the
 * parts before it allow, and is cut down to that, so that equal
 * behaviour gives equal diagrams. */
static int signature(ctx_t *c, reg_t *r)
{
    if (r->loop) {
        /* Always open: the next level is the settled one. */
        XBdd next = settled(c, r->side, r);
        if (r->phase) next = xbdd_not(next);
        r->sig[0] = XBDD_TRUE;
        r->sig[1] = r->sig[2] = r->sig[4] = XBDD_FALSE;
        r->sig[3] = next;
        r->latch = r->dual = 0;
        return next >= 0;
    }
    const graph_t *g = c->side[r->side].g;
    const storage_t *st = &g->regs[r->index];
    int s = r->side;
    XBdd q = state_value(c, r);         /* the raw level */
    XBdd clock = net(c, s, st->clock);
    XBdd data = net(c, s, st->data);
    if (st->toggle) data = xbdd_xor(data, q);
    data = xbdd_ite(net(c, s, st->enable), data, q);
    if (st->sync_set) data = xbdd_or(net(c, s, st->sync_set), data);
    XBdd clear = st->clear ? net(c, s, st->clear) : XBDD_FALSE;
    XBdd preset = st->preset ? net(c, s, st->preset) : XBDD_FALSE;
    if (!st->reset_first && st->clear && st->preset &&
        xbdd_and(clear, preset) != XBDD_FALSE) {
        c->what = "a register whose reset and preset can be active together";
        return 0;
    }
    XBdd active = xbdd_or(clear, preset);
    XBdd level = xbdd_not(clear);       /* reset first */
    if (r->phase) {
        level = xbdd_not(level);
        data = xbdd_not(data);
    }
    /* An edge loads while the clock is high; a latch is open then. */
    XBdd care = st->dual ? xbdd_not(active) : xbdd_and(xbdd_not(active), clock);
    r->sig[0] = clock;
    r->sig[1] = active;
    r->sig[2] = xbdd_and(active, level);
    r->sig[3] = xbdd_and(care, data);
    r->sig[4] = XBDD_FALSE;
    r->latch = st->latch;
    r->dual = st->dual;
    for (int i = 0; i < 4; i++)
        if (r->sig[i] < 0) return 0;
    return 1;
}

static int same(const reg_t *a, const reg_t *b)
{
    return a->loop == b->loop && a->latch == b->latch && a->dual == b->dual &&
           !memcmp(a->sig, b->sig, sizeof(a->sig));
}

static void reset_memo(ctx_t *c)
{
    for (int s = 0; s < 2; s++)
        for (unsigned i = 0; i < c->side[s].g->count; i++)
            c->side[s].memo[i] = c->side[s].held[i] = MEMO_NONE;
    for (unsigned r = 0; r < c->nregs; r++) c->regs[r].next = MEMO_NONE;
}

/* Whether a proof that stopped because the diagrams outgrew the node
 * limit may start again with the larger one. */
static int larger(ctx_t *c)
{
    if (c->why[0] || c->loop || c->missing || !xbdd_full() || c->limit >= NODE_LIMIT_LARGE)
        return 0;
    c->limit = NODE_LIMIT_LARGE;
    return 1;
}

static void fail_reason(ctx_t *c, char *error, size_t size)
{
    if (c->why[0]) snprintf(error, size, "%s", c->why);
    else if (c->loop) snprintf(error, size, "a combinational loop");
    else if (c->missing) snprintf(error, size, "unresolved logic");
    else if (xbdd_full()) snprintf(error, size, "the functions grow too large");
    else snprintf(error, size, "%s", c->what ? c->what : "an unsupported register");
}

/* One assignment that makes f true, as pin levels; registers are named
 * by their map and storage number. Returns 1 if f depends on no register. */
static int witness(const ctx_t *c, XBdd f, FILE *out, unsigned char *levels)
{
    int combinational = 1;
    for (XBdd x = f; x > XBDD_TRUE;) {
        int v = xbdd_top(x);
        for (unsigned r = 0; r < c->nregs; r++)
            if (var_of_class(c, c->regs[r].cls) == v) combinational = 0;
        x = xbdd_low(x) != XBDD_FALSE ? xbdd_low(x) : xbdd_high(x);
    }
    if (!combinational || (!out && !levels)) return combinational;
    if (out) fputs("Inputs:", out);
    int any = 0;
    for (unsigned p = 1; p <= c->npins; p++) {
        if (levels) levels[p] = 2;
        if (c->pin_var[p] < 0) continue;
        int value = 0;
        for (XBdd x = f; x > XBDD_TRUE;) {
            int v = xbdd_top(x);
            XBdd next = xbdd_low(x) != XBDD_FALSE ? xbdd_low(x) : xbdd_high(x);
            if (v == c->pin_var[p]) value = next == xbdd_high(x) && next != xbdd_low(x);
            x = next;
        }
        if (levels) levels[p] = (unsigned char)value;
        if (out) fprintf(out, " P%u=%d", p, value);
        any = 1;
    }
    if (out) fputs(any ? "\n" : " (none)\n", out);
    return 1;
}

static int compare_pins(ctx_t *c, const jed_ignore_t *ignore, jedequiv_stats_t *st, FILE *out,
                        char *error, size_t size)
{
    const graph_t *a = c->side[0].g, *b = c->side[1].g;
    for (unsigned p = 1; p <= c->npins; p++) {
        int oa = a->pins[p].output, ob = b->pins[p].output;
        if ((!oa && !ob) || jed_ignored(ignore, p)) continue;
        XBdd off[2] = {XBDD_TRUE, XBDD_TRUE}, data[2] = {XBDD_FALSE, XBDD_FALSE};
        if (oa) off[0] = released(c, 0, p, &data[0], -1);
        if (ob) off[1] = released(c, 1, p, &data[1], -1);
        XBdd diff = xbdd_or(xbdd_xor(off[0], off[1]),
                            xbdd_and(xbdd_not(off[0]), xbdd_xor(data[0], data[1])));
        if (diff < 0) {
            fail_reason(c, error, size);
            return 2;
        }
        st->outputs++;
        if (diff == XBDD_FALSE) continue;
        if (witness(c, diff, NULL, NULL)) {
            if (c->held_inputs) {
                c->held_pin = p;
                witness(c, diff, NULL, c->held_inputs);
                return 1;
            }
            if (out) fprintf(out, "Not equivalent: P%u differs\n", p);
            witness(c, diff, out, NULL);
            return 1;
        }
        snprintf(error, size, "P%u is not proven: the registers it reads do not match", p);
        return 2;
    }
    return 0;
}

/* Before the first round, with all held nets in one class: each held
 * net of the right map takes the polarity under which it behaves like
 * one of the left map, as a fit may hold the complement of a level. */
static int align_phases(ctx_t *c)
{
    for (unsigned k = 0; k < c->nclasses; k++) c->rep_var[k] = -1;
    for (unsigned r = 0; r < c->nregs; r++) {
        int *v = &c->rep_var[c->regs[r].cls];
        if (*v < 0 || c->regs[r].var < *v) *v = c->regs[r].var;
    }
    xbdd_init(c->limit);
    reset_memo(c);
    for (unsigned r = 0; r < c->nregs; r++)
        if (c->regs[r].loop && !c->regs[r].side && !signature(c, &c->regs[r])) return 0;
    for (unsigned r = 0; r < c->nregs; r++) {
        reg_t *x = &c->regs[r];
        if (!x->loop || !x->side) continue;
        for (int phase = 0; phase < 2; phase++) {
            x->phase = phase;
            reset_memo(c);
            if (!signature(c, x)) return 0;
            for (unsigned l = 0; l < c->nregs; l++) {
                const reg_t *y = &c->regs[l];
                if (y->loop && !y->side && same(x, y)) goto next;
            }
        }
        x->phase = 0;
    next:;
    }
    reset_memo(c);
    return 1;
}

/* The output pins whose logic reads each held net before any other
 * held net, hashed into reach: a hint for pairing held nets that behave
 * alike, such as two latches of the same function at different pins. */
static int reach_pins(ctx_t *c, int s)
{
    side_t *sd = &c->side[s];
    const graph_t *g = sd->g;
    unsigned *mark = calloc(g->count ? g->count : 1, sizeof(*mark));
    unsigned *stack = malloc((g->count + 2) * sizeof(*stack));
    if (!mark || !stack) {
        free(mark);
        free(stack);
        return 0;
    }
    for (unsigned p = 1; p <= g->npins; p++) {
        if (!g->pins[p].output) continue;
        uint64_t bit = (uint64_t)p * UINT64_C(0x9E3779B97F4A7C15);
        bit ^= bit >> 29;
        unsigned top = 0;
        unsigned roots[2] = {g->pins[p].drive, g->pins[p].enable};
        for (int i = 0; i < 2; i++)
            if (roots[i] < g->count && mark[roots[i]] != p) {
                mark[roots[i]] = p;
                stack[top++] = roots[i];
            }
        while (top) {
            unsigned n = stack[--top];
            if (sd->cut_of_net[n] >= 0) {
                c->regs[sd->cut_of_net[n]].reach += bit;
                continue;
            }
            const net_t *x = &g->nets[n];
            unsigned next[2], k = 0;
            switch (x->op) {
            case G_NOT:
            case G_WIRE: next[k++] = x->a; break;
            case G_AND:
            case G_OR:
            case G_XOR: next[k++] = x->a; next[k++] = x->b; break;
            default: break;
            }
            for (unsigned i = 0; i < k; i++)
                if (next[i] < g->count && mark[next[i]] != p) {
                    mark[next[i]] = p;
                    stack[top++] = next[i];
                }
        }
    }
    free(mark);
    free(stack);
    return 1;
}

/* Simulated levels of the held nets: both maps stepped from power-up with
 * the same random input sequences, each loop held at its cut nets as
 * jedcompare --sequential steps it. Held nets that behave alike agree
 * wherever both are known (up to a polarity); that guides the pairing
 * of held nets, as simulation guides register correspondence. */
#define SIG_SEQUENCES 48u
#define SIG_STEPS 40u

static uint64_t sig_random(uint64_t *x)
{
    uint64_t z = (*x += UINT64_C(0x9E3779B97F4A7C15));
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    return z ^ (z >> 31);
}

static sim_seq_model_t *held_model(const graph_t *g)
{
    graph_t copy = *g;
    char error[128];
    copy.nets = malloc((g->count ? g->count : 1) * sizeof(*copy.nets));
    copy.pins = malloc(((size_t)g->npins + 1) * sizeof(*copy.pins));
    copy.regs = malloc(((size_t)g->nregs + 1) * sizeof(*copy.regs));
    if (!copy.nets || !copy.pins || !copy.regs) {
        graph_free(&copy);
        return NULL;
    }
    memcpy(copy.nets, g->nets, g->count * sizeof(*copy.nets));
    memcpy(copy.pins, g->pins, ((size_t)g->npins + 1) * sizeof(*copy.pins));
    memcpy(copy.regs, g->regs, ((size_t)g->nregs + 1) * sizeof(*copy.regs));
    copy.capacity = copy.count;
    sim_seq_model_t *m = graph_sequence_ex(&copy, NULL, GRAPH_LOOP_STATE, error, sizeof(error));
    if (!m) graph_free(&copy);
    return m;
}

static void simulate_held(ctx_t *c)
{
    sim_seq_model_t *m[2] = {NULL, NULL};
    unsigned char *state[2] = {NULL, NULL}, *next[2] = {NULL, NULL};
    unsigned char *drive = malloc((size_t)c->npins + 1), *out = malloc((size_t)c->npins + 1);
    unsigned char *status = malloc((size_t)c->npins + 1);
    unsigned *inputs = malloc(((size_t)c->npins + 1) * sizeof(*inputs)), ninputs = 0;
    unsigned nheld = 0;
    for (unsigned r = 0; r < c->nregs; r++) nheld += c->regs[r].loop;
    c->words = (SIG_SEQUENCES * SIG_STEPS + 63) / 64;
    c->trace = calloc((size_t)nheld * 2 * c->words + 1, sizeof(*c->trace));
    if (!drive || !out || !status || !inputs || !c->trace) goto fail;
    for (int s = 0; s < 2; s++) {
        m[s] = held_model(c->side[s].g);
        if (!m[s] || sim_seq_loop_count(m[s]) != c->side[s].loops.ncuts) goto fail;
        state[s] = calloc(1, sim_seq_state_size(m[s]) + 1);
        next[s] = calloc(1, sim_seq_state_size(m[s]) + 1);
        if (!state[s] || !next[s]) goto fail;
        sim_seq_view_t view;
        sim_seq_view(m[s], &view);
        if (view.npins != c->npins) goto fail;
        for (unsigned i = 0; i < view.ninputs; i++) {
            unsigned j = 0;
            while (j < ninputs && inputs[j] != view.inputs[i]) j++;
            if (j == ninputs) inputs[ninputs++] = view.inputs[i];
        }
    }
    /* Each held net's two rows of bits, in register order. */
    unsigned row = 0;
    for (unsigned r = 0; r < c->nregs; r++) {
        if (!c->regs[r].loop) continue;
        c->regs[r].seen = c->trace + (size_t)row * 2 * c->words;
        c->regs[r].high = c->regs[r].seen + c->words;
        row++;
    }
    uint64_t rng = UINT64_C(0x6A09E667F3BCC909);
    char error[256];
    for (unsigned q = 0; q < SIG_SEQUENCES; q++) {
        /* Each sequence starts from random levels and flips each input
         * with its own rate, from every step to every 32nd, so that
         * levels are held as well as written. */
        unsigned rate = 1u << (sig_random(&rng) % 6);
        for (int s = 0; s < 2; s++) sim_seq_initial(m[s], state[s]);
        memset(drive, 0, (size_t)c->npins + 1);
        for (unsigned j = 0; j < ninputs; j++) drive[inputs[j]] = (unsigned char)(sig_random(&rng) & 1);
        for (unsigned t = 0; t < SIG_STEPS; t++) {
            unsigned bit = q * SIG_STEPS + t;
            for (unsigned j = 0; t && j < ninputs; j++)
                if (sig_random(&rng) % (2 * rate) == 0) drive[inputs[j]] ^= 1;
            for (int s = 0; s < 2; s++) {
                if (!sim_seq_step_n(m[s], state[s], next[s], drive, SIM_SEQ_ALLOW_UNKNOWN, out,
                                    status, (size_t)c->npins + 1, error, sizeof(error)))
                    goto fail;
                memcpy(state[s], next[s], sim_seq_state_size(m[s]));
            }
            for (unsigned r = 0; r < c->nregs; r++) {
                reg_t *x = &c->regs[r];
                if (!x->loop) continue;
                const graph_loops_t *l = &c->side[x->side].loops;
                unsigned k = 0;
                while (k < l->ncuts && l->cuts[k] != x->index) k++;
                unsigned n = sim_seq_storage_count(m[x->side]);
                int v = sim_seq_storage_value(m[x->side], state[x->side], n - l->ncuts + k);
                if (v != '0' && v != '1') continue;
                x->seen[bit / 64] |= UINT64_C(1) << (bit % 64);
                if (v == '1') x->high[bit / 64] |= UINT64_C(1) << (bit % 64);
            }
        }
    }
    goto done;
fail:
    for (unsigned r = 0; r < c->nregs; r++) c->regs[r].seen = c->regs[r].high = NULL;
done:
    for (int s = 0; s < 2; s++) {
        free(state[s]);
        free(next[s]);
        if (m[s]) sim_seq_free(m[s]);
    }
    free(drive);
    free(out);
    free(status);
    free(inputs);
}

/* How well two held nets agree in simulation with the polarity flip
 * between them: -1 if they disagree once, else the steps where both are
 * known (both -0 without simulated levels). */
static long agree(const ctx_t *c, const reg_t *x, const reg_t *y, int flip)
{
    if (!x->seen || !y->seen) return 0;
    long both = 0;
    uint64_t mask = flip ? ~UINT64_C(0) : 0;
    for (unsigned w = 0; w < c->words; w++) {
        uint64_t k = x->seen[w] & y->seen[w];
        if (k & (x->high[w] ^ y->high[w] ^ mask)) return -1;
        for (uint64_t b = k; b; b &= b - 1) both++;
    }
    return both;
}

/* The order of equal candidates in a later pairing attempt. */
static uint64_t tie(const ctx_t *c, unsigned i, unsigned j)
{
    uint64_t x = ((uint64_t)c->attempt << 40) ^ ((uint64_t)i << 20) ^ j;
    return c->attempt ? sig_random(&x) : 0;
}

/* Before the first round: each held net of the right map takes the left
 * one it agrees with best in simulation (and that polarity), the two in a
 * class of their own; the rest stay in the class of held nets. Equal
 * candidates go by the output pins that read them, then (in a later
 * attempt) in another order. Returns 0 without simulated levels. */
static int pair_by_simulation(ctx_t *c, unsigned held)
{
    int any = 0;
    for (unsigned r = 0; r < c->nregs; r++)
        if (c->regs[r].loop && c->regs[r].seen) any = 1;
    if (!any) return 0;
    unsigned char *taken = calloc(c->nregs + 1, 1);
    if (!taken) return 0;
    for (;;) {
        /* The best agreeing pair left, so strong matches go first. */
        long best = 0;
        unsigned bx = 0, by = 0;
        int bflip = 0;
        for (unsigned i = 0; i < c->nregs; i++) {
            const reg_t *x = &c->regs[i];
            if (!x->loop || x->side || taken[i]) continue;
            for (unsigned j = 0; j < c->nregs; j++) {
                const reg_t *y = &c->regs[j];
                if (!y->loop || !y->side || taken[j]) continue;
                for (int flip = 0; flip < 2; flip++) {
                    long a = agree(c, x, y, flip);
                    if (a <= 0 || a < best) continue;
                    if (a == best) {
                        int was = c->regs[bx].reach == c->regs[by].reach;
                        int is = x->reach == y->reach;
                        c->ties = 1;
                        if (is < was || (is == was && tie(c, i, j) >= tie(c, bx, by))) continue;
                    }
                    best = a;
                    bx = i;
                    by = j;
                    bflip = flip;
                }
            }
        }
        if (best <= 0) break;
        taken[bx] = taken[by] = 1;
        c->regs[bx].cls = c->regs[by].cls = c->nclasses++;
        c->regs[by].phase = c->regs[bx].phase ^ bflip;
    }
    free(taken);
    (void)held;
    return 1;
}

/* Before the first round, cut alike (equiv_recut): each held net of the
 * right map in a class of its own with the left one of its name. */
static void pair_by_name(ctx_t *c)
{
    char x[64], y[64];
    for (unsigned i = 0; i < c->nregs; i++) {
        if (!c->regs[i].loop || c->regs[i].side) continue;
        graph_net_name(c->side[0].g, c->regs[i].index, x, sizeof(x));
        if (!strncmp(x, "net ", 4)) continue;
        for (unsigned j = 0; j < c->nregs; j++) {
            if (!c->regs[j].loop || !c->regs[j].side || c->regs[j].cls != c->regs[i].cls) continue;
            graph_net_name(c->side[1].g, c->regs[j].index, y, sizeof(y));
            if (strcmp(x, y)) continue;
            c->regs[i].cls = c->regs[j].cls = c->nclasses++;
            break;
        }
    }
}

/* After a stable round: a class with more than one held net of a map
 * would assume that they power up alike. Keep one of each map, the pair
 * read by the same output pins where there is one, and pair the others
 * likewise in classes of their own. Returns 1 if it split, -1 when out
 * of memory. */
static int split_held(ctx_t *c)
{
    int split = 0;
    unsigned n = c->nclasses, *left = malloc((c->nregs + 1) * sizeof(*left));
    unsigned *right = malloc((c->nregs + 1) * sizeof(*right));
    if (!left || !right) {
        free(left);
        free(right);
        return -1;
    }
    for (unsigned k = 0; k < n; k++) {
        unsigned nl = 0, nr = 0;
        for (unsigned r = 0; r < c->nregs; r++) {
            const reg_t *x = &c->regs[r];
            if (x->cls != k || !x->loop) continue;
            if (x->side) right[nr++] = r;
            else left[nl++] = r;
        }
        if (nl <= 1 && nr <= 1) continue;
        split = 1;
        for (unsigned i = 0; i < nl; i++) {
            reg_t *x = &c->regs[left[i]];
            unsigned cls = i ? c->nclasses++ : k, pick = nr;
            long best = 0;
            for (unsigned j = 0; j < nr; j++) {
                if (right[j] == UINT_MAX) continue;
                const reg_t *y = &c->regs[right[j]];
                long a = c->by_pins ? 0 : agree(c, x, y, x->phase ^ y->phase);
                if (a > best) {
                    best = a;
                    pick = j;
                }
            }
            for (unsigned j = 0; j < nr && pick == nr; j++)
                if (right[j] != UINT_MAX && c->regs[right[j]].reach == x->reach) pick = j;
            for (unsigned j = 0; j < nr && pick == nr; j++)
                if (right[j] != UINT_MAX) pick = j;
            x->cls = cls;
            if (pick < nr) {
                c->regs[right[pick]].cls = cls;
                right[pick] = UINT_MAX;
            }
        }
        for (unsigned j = 0; j < nr; j++)
            if (right[j] != UINT_MAX) c->regs[right[j]].cls = nl || j ? c->nclasses++ : k;
    }
    free(left);
    free(right);
    return split;
}

/* Every loop settles: its function never inverts the held level (which
 * would oscillate). The diagrams are those of the last round. A loop
 * that does not settle with the registers at their power-up levels does
 * so at the first step for some power-up level of the loops: out gets
 * one such input assignment and the held levels, named as the
 * sequential mode names them. */
static int settles(ctx_t *c, FILE *out)
{
    for (unsigned r = 0; r < c->nregs; r++) {
        reg_t *x = &c->regs[r];
        if (!x->loop || x->next < 0) continue;
        side_t *sd = &c->side[x->side];
        const graph_loop_t *l = &sd->loops.loops[sd->loop_of_net[x->index]];
        if (sd->loops.cuts[l->cut] != x->index || x->race == XBDD_FALSE) continue;
        XBdd start = x->race;
        for (unsigned i = 0; i < c->nregs && start > XBDD_FALSE; i++)
            if (c->regs[i].known) start = xbdd_cofactor(start, var_of_class(c, c->regs[i].cls), 0);
        char name[64];
        graph_net_name(sd->g, x->index, name, sizeof(name));
        const char *what = l->ncuts > 1 ? "oscillate or race" : "oscillate";
        if (start <= XBDD_FALSE) {
            snprintf(c->why, sizeof(c->why), "%s: the combinational loop through %s can %s",
                     x->side ? "right" : "left", name, what);
            return 0;
        }
        snprintf(c->why, sizeof(c->why), "%s: the combinational loop through %s can %s at the "
                 "first step, for some power-up levels of the loops (below)",
                 x->side ? "right" : "left", name, what);
        if (!out) return 0;
        /* One path to true: a variable off the path may take either level. */
        fputs("Does not settle from power-up with inputs:", out);
        int any = 0;
        for (unsigned p = 1; p <= c->npins; p++) {
            if (c->pin_var[p] < 0 || !xbdd_depends(start, c->pin_var[p])) continue;
            int value = 0;
            for (XBdd f = start; f > XBDD_TRUE;) {
                XBdd next = xbdd_low(f) != XBDD_FALSE ? xbdd_low(f) : xbdd_high(f);
                if (xbdd_top(f) == c->pin_var[p]) value = next == xbdd_high(f) && next != xbdd_low(f);
                f = next;
            }
            fprintf(out, " P%u=%d", p, value);
            any = 1;
        }
        fputs(any ? "\n" : " (any)\n", out);
        fprintf(out, "Held levels of the %s map:", x->side ? "right" : "left");
        any = 0;
        for (unsigned i = 0; i < c->nregs; i++) {
            const reg_t *y = &c->regs[i];
            int v = var_of_class(c, y->cls);
            if (!y->loop || y->side != x->side || !xbdd_depends(start, v)) continue;
            int value = 0;
            for (XBdd f = start; f > XBDD_TRUE;) {
                XBdd next = xbdd_low(f) != XBDD_FALSE ? xbdd_low(f) : xbdd_high(f);
                if (xbdd_top(f) == v) value = next == xbdd_high(f) && next != xbdd_low(f);
                f = next;
            }
            fprintf(out, " L%u=%d", y->index, value ^ y->phase);
            any = 1;
        }
        fputs(any ? "\n" : " (any)\n", out);
        return 0;
    }
    return 1;
}

/* jedequiv_graphs(); with held (npins + 1 bytes), a difference between
 * maps with combinational loops is not printed but returned in held[]
 * and *held_pin, as compare_pins() keeps it. */
static int equiv(const graph_t *a, const graph_t *b, const jed_ignore_t *ignore,
                 jedequiv_stats_t *stats, FILE *out, char *error, size_t size,
                 unsigned char *held, unsigned *held_pin, int recut)
{
    jedequiv_stats_t local;
    if (!stats) stats = &local;
    memset(stats, 0, sizeof(*stats));
    if (a->timer_divider && b->timer_divider && a->timer_divider != b->timer_divider) {
        if (out) fprintf(out, "Different oscillator timers: TIMER_DIV %lu versus %lu\n", a->timer_divider,
                         b->timer_divider);
        return 1;
    }
    if (a->npins != b->npins) {
        snprintf(error, size, "the packages differ (%u and %u pins)", a->npins, b->npins);
        return 2;
    }
    ctx_t c;
    memset(&c, 0, sizeof(c));
    c.limit = NODE_LIMIT;
    c.side[0].g = a;
    c.side[1].g = b;
    c.npins = a->npins;
    int result = 2;
    unsigned *rep = NULL, *fresh = NULL;
    if (!graph_find_loops(a, &c.side[0].loops)) goto oom;
    if (!recut) {
        if (!graph_find_loops(b, &c.side[1].loops)) goto oom;
    } else {
        /* The right map cut where the left one is, at the cells of the
         * same names, as far as its loops allow. */
        const graph_loops_t *l = &c.side[0].loops;
        unsigned char *prefer = calloc(b->count + 1, 1);
        char (*names)[64] = malloc(((size_t)l->ncuts + 1) * sizeof(*names));
        if (!prefer || !names) {
            free(prefer);
            free(names);
            goto oom;
        }
        for (unsigned k = 0; k < l->ncuts; k++) graph_net_name(a, l->cuts[k], names[k], sizeof(names[k]));
        for (unsigned n = 0; n < b->count; n++) {
            char name[64];
            graph_net_name(b, n, name, sizeof(name));
            if (!strncmp(name, "net ", 4)) continue;
            for (unsigned k = 0; k < l->ncuts && !prefer[n]; k++) prefer[n] = !strcmp(name, names[k]);
        }
        int found = graph_find_loops_prefer(b, &c.side[1].loops, prefer);
        free(prefer);
        free(names);
        if (!found) goto oom;
        /* The simulation that pairs held nets cuts as csim does: pair
         * them by name instead. */
        c.simulated = 1;
        c.by_pins = 1;
        c.by_name = 1;
    }
    unsigned total = a->nregs + b->nregs + c.side[0].loops.ncuts + c.side[1].loops.ncuts + 1;
    c.pin_var = malloc((c.npins + 1) * sizeof(*c.pin_var));
    c.regs = calloc(total, sizeof(*c.regs));
    c.rep_var = malloc(total * sizeof(*c.rep_var));
    if (!c.pin_var || !c.regs || !c.rep_var) goto oom;
    for (unsigned p = 0; p <= c.npins; p++) c.pin_var[p] = -1;
    for (int s = 0; s < 2; s++) {
        side_t *sd = &c.side[s];
        const graph_t *g = sd->g;
        sd->reg_of_net = malloc(g->count * sizeof(int));
        sd->memo = malloc(g->count * sizeof(XBdd));
        sd->seen = calloc(g->count, 1);
        sd->cut_of_net = malloc(g->count * sizeof(int));
        sd->loop_of_net = malloc(g->count * sizeof(int));
        sd->held = malloc(g->count * sizeof(XBdd));
        if (!sd->reg_of_net || !sd->memo || !sd->seen || !sd->cut_of_net || !sd->loop_of_net ||
            !sd->held)
            goto oom;
        for (unsigned i = 0; i < g->count; i++)
            sd->reg_of_net[i] = sd->cut_of_net[i] = sd->loop_of_net[i] = -1;
        const graph_loops_t *l = &sd->loops;
        for (unsigned k = 0; k < l->nloops; k++) {
            const graph_loop_t *loop = &l->loops[k];
            for (unsigned i = loop->first; i < loop->end; i++) sd->loop_of_net[l->order[i]] = (int)k;
        }
        for (unsigned k = 0; k < l->ncuts; k++) {
            reg_t *r = &c.regs[c.nregs];
            r->side = s;
            r->index = l->cuts[k];
            r->loop = 1;
            r->var = -1;
            sd->cut_of_net[l->cuts[k]] = (int)c.nregs++;
            stats->loops[s]++;
        }
        for (unsigned i = 0; i < g->nregs; i++) {
            const storage_t *st = &g->regs[i];
            if (!st->q || st->q >= g->count || g->nets[st->q].op != G_STATE) continue;
            reg_t *r = &c.regs[c.nregs];
            r->side = s;
            r->index = i;
            r->known = st->init == 0 || st->init == 1;
            r->phase = st->init == 1;
            r->var = -1;
            sd->reg_of_net[st->q] = (int)c.nregs++;
            stats->registers[s]++;
        }
    }
    for (int s = 0; s < 2; s++)
        if (c.side[s].loops.ncuts && !reach_pins(&c, s)) goto oom;
    /* Variables in walk order from the output pins, then the rest. */
    for (int s = 0; s < 2; s++) {
        const graph_t *g = c.side[s].g;
        for (unsigned p = 1; p <= g->npins; p++) {
            if (!g->pins[p].output) continue;
            order(&c, s, g->pins[p].drive);
            order(&c, s, g->pins[p].enable);
        }
    }
    for (unsigned r = 0; r < c.nregs; r++)
        if (c.regs[r].var < 0) c.regs[r].var = c.nvars++;
    /* Variables for the levels of held nets while their loops settle. */
    for (unsigned r = 0; r < c.nregs; r++)
        if (c.regs[r].loop) c.regs[r].fresh = c.nvars++;

    if (c.why[0]) {
        fail_reason(&c, error, size);
        goto done;
    }
    rep = malloc((c.nregs + 1) * sizeof(*rep));
    fresh = malloc((c.nregs + 1) * sizeof(*fresh));
    if (!rep || !fresh) goto oom;
    unsigned first_known, loops;
retry:
    /* One class for every register with a known power-up level, one for
     * the held nets of loops. */
    first_known = loops = c.nregs;
    for (unsigned r = 0; r < c.nregs; r++)
        if (c.regs[r].loop) c.regs[r].phase = 0;
    c.nclasses = 0;
    for (unsigned r = 0; r < c.nregs; r++) {
        if (c.regs[r].known) {
            if (first_known == c.nregs) {
                first_known = r;
                c.nclasses++;
            }
            c.regs[r].cls = 0;
        }
    }
    for (unsigned r = 0; r < c.nregs; r++) {
        if (!c.regs[r].loop) continue;
        if (loops == c.nregs) loops = c.nclasses++;
        c.regs[r].cls = loops;
    }
    for (unsigned r = 0; r < c.nregs; r++)
        if (!c.regs[r].known && !c.regs[r].loop) c.regs[r].cls = c.nclasses++;
    if (loops < c.nregs && !align_phases(&c)) {
        if (larger(&c)) goto retry;
        fail_reason(&c, error, size);
        goto done;
    }
    if (loops < c.nregs) {
        if (!c.simulated) simulate_held(&c);
        c.simulated = 1;
        if (c.by_name) pair_by_name(&c);
        else if (!c.by_pins) pair_by_simulation(&c, loops);
    }
    for (;;) {
        /* The class variable is that of its member met first. */
        for (unsigned k = 0; k < c.nclasses; k++) c.rep_var[k] = -1;
        for (unsigned r = 0; r < c.nregs; r++) {
            int *v = &c.rep_var[c.regs[r].cls];
            if (*v < 0 || c.regs[r].var < *v) *v = c.regs[r].var;
        }
        xbdd_init(c.limit);
        reset_memo(&c);
        stats->rounds++;
        for (unsigned r = 0; r < c.nregs; r++) {
            if (!signature(&c, &c.regs[r])) {
                if (larger(&c)) goto retry;
                fail_reason(&c, error, size);
                goto done;
            }
        }
        /* Split each class by behaviour. */
        unsigned n = 0;
        for (unsigned r = 0; r < c.nregs; r++) {
            unsigned k = 0;
            for (; k < n; k++) {
                const reg_t *o = &c.regs[rep[k]];
                if (o->cls == c.regs[r].cls && same(o, &c.regs[r])) break;
            }
            if (k == n) rep[n++] = r;
            fresh[r] = k;
        }
        int stable = n == c.nclasses;
        for (unsigned r = 0; r < c.nregs; r++) c.regs[r].cls = fresh[r];
        c.nclasses = n;
        /* Held nets start at levels of their own: a class holds at most
         * one of each map. */
        if (stable) {
            int split = split_held(&c);
            if (split < 0) goto oom;
            if (split) stable = 0;
        }
        if (stable) break;
    }
    /* The classes did not change in the last round, so its diagrams
     * describe them. */
    if (!settles(&c, out)) {
        fail_reason(&c, error, size);
        goto done;
    }
    for (unsigned k = 0; k < c.nclasses; k++) {
        int sides = 0;
        for (unsigned r = 0; r < c.nregs; r++)
            if (c.regs[r].cls == k) sides |= 1 << c.regs[r].side;
        if (sides == 3) stats->matched++;
    }
    if (held && (c.side[0].loops.ncuts || c.side[1].loops.ncuts)) c.held_inputs = held;
    stats->outputs = 0;
    result = compare_pins(&c, ignore, stats, out, error, size);
    if (result == 2 && larger(&c)) {
        stats->matched = 0;
        goto retry;
    }
    if (result == 2 && c.ties && c.attempt + 1 < PAIRING_ATTEMPTS &&
        strstr(error, "the registers it reads do not match")) {
        /* Another pairing of held nets that agree equally well. */
        c.attempt++;
        c.ties = 0;
        stats->matched = 0;
        goto retry;
    }
    if (result == 2 && c.simulated && !c.by_pins &&
        strstr(error, "the registers it reads do not match")) {
        /* Last, the held nets paired by the output pins that read them. */
        c.by_pins = 1;
        c.attempt = 0;
        c.ties = 0;
        stats->matched = 0;
        goto retry;
    }
    if (held_pin) *held_pin = c.held_pin;
    for (unsigned p = 1; p <= c.npins; p++)
        if (c.pin_var[p] >= 0) stats->inputs++;
    goto done;
oom:
    snprintf(error, size, "out of memory");
done:
    free(rep);
    free(fresh);
    xbdd_done();
    for (int s = 0; s < 2; s++) {
        free(c.side[s].reg_of_net);
        free(c.side[s].memo);
        free(c.side[s].seen);
        free(c.side[s].cut_of_net);
        free(c.side[s].loop_of_net);
        free(c.side[s].held);
        graph_loops_free(&c.side[s].loops);
    }
    free(c.pin_var);
    free(c.regs);
    free(c.rep_var);
    free(c.trace);
    return result;
}

/* equiv(); where the held nets of the two maps do not pair, the right
 * map cut again at the cells the left one is cut at: two fits of one
 * loop may read its cells in other numbers, so that each map cuts it at
 * another cell. Only a proof counts from that try. */
static int equiv_recut(const graph_t *a, const graph_t *b, const jed_ignore_t *ignore,
                       jedequiv_stats_t *stats, FILE *out, char *error, size_t size,
                       unsigned char *held, unsigned *held_pin)
{
    int result = equiv(a, b, ignore, stats, out, error, size, held, held_pin, 0);
    if (result != 2 || !strstr(error, "the registers it reads do not match")) return result;
    jedequiv_stats_t again;
    char why[256];
    if (equiv(a, b, ignore, &again, NULL, why, sizeof(why), NULL, NULL, 1) == 0) {
        if (stats) *stats = again;
        error[0] = '\0';
        return 0;
    }
    return result;
}

/* A difference of maps with combinational loops that depends on no
 * register or held level, found at the input levels held[] (2: any): it
 * must hold for every order in which the cells of a loop switch too,
 * stepped once from power-up with those levels. */
static int confirm_inputs(const char *const paths[2], const char *library, const char *device,
                          const jed_ignore_t *ignore, const unsigned char *held, unsigned npins,
                          unsigned pin, FILE *out, char *error, size_t size)
{
    unsigned *inputs = malloc(((size_t)npins + 1) * sizeof(*inputs));
    unsigned char *levels = malloc((size_t)npins + 1);
    unsigned n = 0, found = pin;
    int left = 0, right = 0, result = 2;
    char why[512];
    if (!inputs || !levels) {
        snprintf(error, size, "out of memory");
        goto done;
    }
    for (unsigned p = 1; p <= npins; p++) {
        if (held[p] > 1) continue;
        inputs[n] = p;
        levels[n++] = held[p];
    }
    why[0] = '\0';
    unsigned none[2] = {0, 0};
    result = jedrace_confirm(paths, library, device, ignore, NULL, none, inputs, n, levels, 1, 1,
                             &found, &left, &right, why, sizeof(why));
    if (result == 1 || result < 0) {
        if (out) {
            fprintf(out, "Not equivalent: P%u differs\n", found);
            fputs("Inputs:", out);
            for (unsigned i = 0; i < n; i++) fprintf(out, " P%u=%u", inputs[i], levels[i]);
            fputs(n ? "\n" : " (none)\n", out);
        }
        result = 1;
    } else if (result == 0) {
        snprintf(error, size, "race: P%u differs for the inputs below with each combinational "
                 "loop held at its cut nets, but not for every order in which the cells of a "
                 "loop switch: %s", pin, why);
        if (out) {
            fputs("Inputs:", out);
            for (unsigned i = 0; i < n; i++) fprintf(out, " P%u=%u", inputs[i], levels[i]);
            fputs(n ? "\n" : " (none)\n", out);
        }
        result = 2;
    } else {
        snprintf(error, size, "P%u differs with each combinational loop held at its cut nets; "
                 "stepping it again with every cell of the loops as state failed: %s", pin, why);
    }
done:
    free(inputs);
    free(levels);
    return result;
}

int jedequiv_graphs(const graph_t *a, const graph_t *b, const jed_ignore_t *ignore,
                    jedequiv_stats_t *stats, FILE *out, char *error, size_t size)
{
    return equiv_recut(a, b, ignore, stats, out, error, size, NULL, NULL);
}

int jedequiv_files(const char *left, const char *right, const char *library,
                   const char *device, const jed_ignore_t *ignore, jedequiv_stats_t *stats,
                   FILE *out, char *error, size_t size)
{
    graph_t g[2];
    sim_equations_t e;
    char why[256];
    const char *paths[2] = {left, right};
    memset(g, 0, sizeof(g));
    for (int i = 0; i < 2; i++) {
        /* The ZE oscillator outputs are free inputs, as in the other modes. */
        jed4k_graph_oscillator(1);
        jed4k_graph_loops(1);
        int loaded = sim_load_export(&g[i], paths[i], library, device, 0, &e, NULL, NULL, why, sizeof(why));
        jed4k_graph_oscillator(0);
        jed4k_graph_loops(0);
        if (!loaded) {
            snprintf(error, size, "%s: %s", paths[i], why);
            if (i) graph_free(&g[0]);
            return 2;
        }
    }
    unsigned npins = g[0].npins;
    unsigned char *held = calloc((size_t)npins + 1, 1);
    unsigned pin = 0;
    int result = held ? equiv_recut(&g[0], &g[1], ignore, stats, out, error, size, held, &pin) : 2;
    if (!held) snprintf(error, size, "out of memory");
    graph_free(&g[0]);
    graph_free(&g[1]);
    if (result == 1 && pin)
        result = confirm_inputs(paths, library, device, ignore, held, npins, pin, out, error,
                                size);
    free(held);
    return result;
}
