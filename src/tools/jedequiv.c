/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, LinCUPL team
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
 */
#include "platform.h"
#include "jedequiv.h"
#include "xc95_bdd.h"

#include <stdlib.h>
#include <string.h>

#define NODE_LIMIT 6000000u
#define MEMO_NONE (-2)
#define MEMO_BUSY (-3)

typedef struct {
    const graph_t *g;
    int *reg_of_net;           /* net -> index into the register list, -1 */
    XBdd *memo;
    unsigned char *seen;       /* ordering walk */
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

static XBdd net(ctx_t *c, int s, unsigned n);

static XBdd state_value(ctx_t *c, const reg_t *r)
{
    XBdd v = xbdd_var(var_of_class(c, r->cls));
    return r->phase ? xbdd_not(v) : v;
}

/* The pad of an output pin: the drive while enabled and not released
 * by an open drain, else whatever drives the pin from outside. */
static XBdd released(ctx_t *c, int s, unsigned pin, XBdd *data)
{
    const graph_t *g = c->side[s].g;
    const pad_t *p = &g->pins[pin];
    *data = net(c, s, p->drive);
    XBdd off = xbdd_not(net(c, s, p->enable));
    if (p->drain) off = xbdd_or(off, *data);
    return off;
}

static XBdd net(ctx_t *c, int s, unsigned n)
{
    side_t *sd = &c->side[s];
    const graph_t *g = sd->g;
    if (n >= g->count) {
        c->missing = 1;
        return XBDD_FAIL;
    }
    if (sd->memo[n] == MEMO_BUSY) {
        c->loop = 1;
        return XBDD_FAIL;
    }
    if (sd->memo[n] != MEMO_NONE) return sd->memo[n];
    sd->memo[n] = MEMO_BUSY;
    const net_t *x = &g->nets[n];
    XBdd r = XBDD_FAIL;
    switch (x->op) {
    case G_CONST: r = x->a ? XBDD_TRUE : XBDD_FALSE; break;
    case G_WIRE: r = net(c, s, x->a); break;
    case G_NOT: r = xbdd_not(net(c, s, x->a)); break;
    case G_AND: r = xbdd_and(net(c, s, x->a), net(c, s, x->b)); break;
    case G_OR: r = xbdd_or(net(c, s, x->a), net(c, s, x->b)); break;
    case G_XOR: r = xbdd_xor(net(c, s, x->a), net(c, s, x->b)); break;
    case G_PAD: {
        int v = pin_variable(c, x->a);
        if (v < 0) {
            c->missing = 1;
            break;
        }
        XBdd outside = xbdd_var(v);
        if (g->pins[x->a].output) {
            XBdd data, off = released(c, s, x->a, &data);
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
    return a->latch == b->latch && a->dual == b->dual && !memcmp(a->sig, b->sig, sizeof(a->sig));
}

static void reset_memo(ctx_t *c)
{
    for (int s = 0; s < 2; s++)
        for (unsigned i = 0; i < c->side[s].g->count; i++) c->side[s].memo[i] = MEMO_NONE;
}

static void fail_reason(ctx_t *c, char *error, size_t size)
{
    if (c->loop) snprintf(error, size, "a combinational loop");
    else if (c->missing) snprintf(error, size, "unresolved logic");
    else if (xbdd_full()) snprintf(error, size, "the functions grow too large");
    else snprintf(error, size, "%s", c->what ? c->what : "an unsupported register");
}

/* One assignment that makes f true, as pin levels; registers are named
 * by their map and storage number. Returns 1 if f depends on no register. */
static int witness(const ctx_t *c, XBdd f, FILE *out)
{
    int combinational = 1;
    for (XBdd x = f; x > XBDD_TRUE;) {
        int v = xbdd_top(x);
        for (unsigned r = 0; r < c->nregs; r++)
            if (var_of_class(c, c->regs[r].cls) == v) combinational = 0;
        x = xbdd_low(x) != XBDD_FALSE ? xbdd_low(x) : xbdd_high(x);
    }
    if (!combinational || !out) return combinational;
    fputs("Inputs:", out);
    int any = 0;
    for (unsigned p = 1; p <= c->npins; p++) {
        if (c->pin_var[p] < 0) continue;
        int value = 0;
        for (XBdd x = f; x > XBDD_TRUE;) {
            int v = xbdd_top(x);
            XBdd next = xbdd_low(x) != XBDD_FALSE ? xbdd_low(x) : xbdd_high(x);
            if (v == c->pin_var[p]) value = next == xbdd_high(x) && next != xbdd_low(x);
            x = next;
        }
        fprintf(out, " P%u=%d", p, value);
        any = 1;
    }
    fputs(any ? "\n" : " (none)\n", out);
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
        if (oa) off[0] = released(c, 0, p, &data[0]);
        if (ob) off[1] = released(c, 1, p, &data[1]);
        XBdd diff = xbdd_or(xbdd_xor(off[0], off[1]),
                            xbdd_and(xbdd_not(off[0]), xbdd_xor(data[0], data[1])));
        if (diff < 0) {
            fail_reason(c, error, size);
            return 2;
        }
        st->outputs++;
        if (diff == XBDD_FALSE) continue;
        if (witness(c, diff, NULL)) {
            if (out) fprintf(out, "Not equivalent: P%u differs\n", p);
            witness(c, diff, out);
            return 1;
        }
        snprintf(error, size, "P%u is not proven: the registers it reads do not match", p);
        return 2;
    }
    return 0;
}

int jedequiv_graphs(const graph_t *a, const graph_t *b, const jed_ignore_t *ignore,
                    jedequiv_stats_t *stats, FILE *out, char *error, size_t size)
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
    c.side[0].g = a;
    c.side[1].g = b;
    c.npins = a->npins;
    int result = 2;
    c.pin_var = malloc((c.npins + 1) * sizeof(*c.pin_var));
    c.regs = calloc(a->nregs + b->nregs + 1, sizeof(*c.regs));
    c.rep_var = malloc((a->nregs + b->nregs + 1) * sizeof(*c.rep_var));
    if (!c.pin_var || !c.regs || !c.rep_var) goto oom;
    for (unsigned p = 0; p <= c.npins; p++) c.pin_var[p] = -1;
    for (int s = 0; s < 2; s++) {
        side_t *sd = &c.side[s];
        const graph_t *g = sd->g;
        sd->reg_of_net = malloc(g->count * sizeof(int));
        sd->memo = malloc(g->count * sizeof(XBdd));
        sd->seen = calloc(g->count, 1);
        if (!sd->reg_of_net || !sd->memo || !sd->seen) goto oom;
        for (unsigned i = 0; i < g->count; i++) sd->reg_of_net[i] = -1;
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
    /* One class for every register with a known power-up level. */
    unsigned first_known = c.nregs;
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
    for (unsigned r = 0; r < c.nregs; r++)
        if (!c.regs[r].known) c.regs[r].cls = c.nclasses++;
    unsigned *rep = malloc((c.nregs + 1) * sizeof(*rep));
    unsigned *fresh = malloc((c.nregs + 1) * sizeof(*fresh));
    if (!rep || !fresh) {
        free(rep);
        free(fresh);
        goto oom;
    }
    for (;;) {
        /* The class variable is that of its member met first. */
        for (unsigned k = 0; k < c.nclasses; k++) c.rep_var[k] = -1;
        for (unsigned r = 0; r < c.nregs; r++) {
            int *v = &c.rep_var[c.regs[r].cls];
            if (*v < 0 || c.regs[r].var < *v) *v = c.regs[r].var;
        }
        xbdd_init(NODE_LIMIT);
        reset_memo(&c);
        stats->rounds++;
        for (unsigned r = 0; r < c.nregs; r++) {
            if (!signature(&c, &c.regs[r])) {
                fail_reason(&c, error, size);
                free(rep);
                free(fresh);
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
        if (stable) break;
    }
    free(rep);
    free(fresh);
    /* The classes did not change in the last round, so its diagrams
     * describe them. */
    for (unsigned k = 0; k < c.nclasses; k++) {
        int sides = 0;
        for (unsigned r = 0; r < c.nregs; r++)
            if (c.regs[r].cls == k) sides |= 1 << c.regs[r].side;
        if (sides == 3) stats->matched++;
    }
    result = compare_pins(&c, ignore, stats, out, error, size);
    for (unsigned p = 1; p <= c.npins; p++)
        if (c.pin_var[p] >= 0) stats->inputs++;
    goto done;
oom:
    snprintf(error, size, "out of memory");
done:
    xbdd_done();
    for (int s = 0; s < 2; s++) {
        free(c.side[s].reg_of_net);
        free(c.side[s].memo);
        free(c.side[s].seen);
    }
    free(c.pin_var);
    free(c.regs);
    free(c.rep_var);
    return result;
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
        int loaded = sim_load_export(&g[i], paths[i], library, device, 0, &e, NULL, NULL, why, sizeof(why));
        jed4k_graph_oscillator(0);
        if (!loaded) {
            snprintf(error, size, "%s: %s", paths[i], why);
            if (i) graph_free(&g[0]);
            return 2;
        }
    }
    int result = jedequiv_graphs(&g[0], &g[1], ignore, stats, out, error, size);
    graph_free(&g[0]);
    graph_free(&g[1]);
    return result;
}
