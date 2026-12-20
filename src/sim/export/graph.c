/* SPDX-License-Identifier: BSD-2-Clause */
#include "../sim.h"
#include "../classic.h"
#include "../flash370.h"
#include "../ultra37k.h"
#include "../isplsi.h"
#include "../xc7300.h"
#include "../max9000.h"
#include "../max5lab.h"
#include "../max7000.h"
#include "../coolrunner2.h"
#include "graph.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

void graph_free(graph_t *g)
{
    free(g->nets);
    free(g->pins);
    free(g->regs);
    memset(g, 0, sizeof(*g));
}

void graph_init(graph_t *g, const char *device, unsigned nodes, unsigned pins, unsigned regs)
{
    snprintf(g->device, sizeof(g->device), "%s", device);
    g->capacity = g->count = nodes;
    g->npins = pins;
    g->nregs = regs;
    g->nsignals = 0;
    g->timer_divider = 0;
    g->nets = calloc(nodes, sizeof(*g->nets));
    g->pins = calloc(pins + 1, sizeof(*g->pins));
    g->regs = calloc(regs + 1, sizeof(*g->regs));
    if (!g->nets || !g->pins || !g->regs)
        fatal_error(ERR_OUT_OF_MEMORY, "decoded logic");
    g->nets[0].op = g->nets[1].op = G_CONST;
    g->nets[1].a = 1;
}

void graph_pin(graph_t *g, unsigned pin, const char *label, int input, int output)
{
    pad_t *p = &g->pins[pin];
    p->input |= input;
    p->output |= output;
    if (!label || !*label) snprintf(p->name, sizeof(p->name), "P%u", pin);
    else snprintf(p->name, sizeof(p->name), "%s", label);
}

static unsigned gate(graph_t *g, enum gate op, unsigned a, unsigned b)
{
    if (op == G_NOT && a < 2) return !a;
    if (op == G_OR && !a) return b;
    if (op == G_AND && a == 1) return b;
    if (g->count == g->capacity) {
        if (g->capacity >= 4000000) fatal_error(ERR_JEDEC_DEVICE, "export graph too large");
        unsigned n = g->capacity * 2;
        net_t *p = realloc(g->nets, (size_t)n * sizeof(*p));
        if (!p) fatal_error(ERR_OUT_OF_MEMORY, "logic gates");
        g->nets = p;
        g->capacity = n;
    }
    g->nets[g->count] = (net_t){op, a, b};
    return g->count++;
}

/* Literals in the CUPL view use declared polarity. Nets in the graph
 * always refer to physical levels, even for active-low names. */
static unsigned expression(graph_t *g, const sim_equations_t *e, const sim_eq_equation_t *q)
{
    unsigned result = 0;
    for (unsigned k = 0; k < q->ngroups; k++) {
        const sim_eq_sum_t *s = &q->group[k];
        unsigned sum = 0;
        for (unsigned i = 0; i < s->nterms; i++) {
            const sim_eq_term_t *t = &s->terms[i];
            unsigned product = 1;
            for (unsigned j = 0; j < t->nliterals; j++) {
                sim_eq_literal_t l = t->literals[j];
                unsigned v = l.signal + 2;
                if (l.negated ^ e->signals[l.signal].low) v = gate(g, G_NOT, v, 0);
                product = gate(g, G_AND, product, v);
            }
            sum = gate(g, G_OR, sum, product);
        }
        result = k ? gate(g, G_XOR, result, sum) : sum;
    }
    return result;
}

static int is_data(const char *x)
{
    return !*x || !strcmp(x,"d") || !strcmp(x,"t") || !strcmp(x,"l");
}

/* The ball of a pin of a grid package, as the decoder of the device
 * names it; empty for a numbered package. */
static void pad_ball(const char *device, unsigned pin, char *ball, size_t size)
{
    if (!strcmp(device, "ep1810pga")) classic_ball(pin, ball, size);
    else if (!strncmp(device, "epm5", 4)) max5lab_ball(device, pin, ball, size);
    else if (!strncmp(device, "epm7", 4)) max7_ball(device, pin, ball, size);
    else if (!strncmp(device, "epm9320", 7)) max9_ball(device, pin, ball, size);
    else if (!strncmp(device, "xc73", 4)) xc73_ball(device, pin, ball, size);
    else if (!strncmp(device, "isplsi", 6)) lsi_ball(device, pin, ball, size);
    else if (!strncmp(device, "cy7c37", 6)) flash370_ball(device, pin, ball, size);
    else if (!strncmp(device, "cy37", 4)) ultra37k_ball(device, pin, ball, size);
    else if (!strncmp(device, "xc2c", 4)) cr2_ball(device, pin, ball, size);
}

void graph_package_pins(graph_t *g)
{
    if (g->package_known || !g->npins) return;
    unsigned char *kind = calloc(g->npins + 1, 1);
    if (!kind) fatal_error(ERR_OUT_OF_MEMORY, "package pins");
    if (device_package_kinds(g->device, g->npins, kind)) {
        for (unsigned i = 1; i <= g->npins; i++) {
            pad_t *p = &g->pins[i];
            if (p->input || p->output || !kind[i]) continue;
            p->power = kind[i] == 2 ? "GND" : kind[i] == 3 ? "VCC" : kind[i] == 4 ? "VEE" : NULL;
            p->nc = kind[i] == 19;
            pad_ball(g->device, i, p->ball, sizeof(p->ball));
        }
    }
    free(kind);
}

void graph_from_equations(graph_t *g, const sim_equations_t *e)
{
    graph_init(g, e->device, 2 + e->nsignals, e->npins, e->nsignals);
    g->nsignals = e->nsignals;
    for (unsigned i = 0; i < e->nsignals; i++) {
        const sim_eq_signal_t *s = &e->signals[i];
        if (s->unused) continue;
        int pad = s->pin && s->pin <= e->npins;
        if (s->ext[0] && strcmp(s->ext, "io"))
            fatal_error(ERR_JEDEC_DEVICE, "unsupported feedback selector in HDL export");
        if (pad) {
            int input = s->role == SIM_EQ_INPUT || s->ext[0];
            graph_pin(g, s->pin, s->name, input, !input);
            pad_ball(e->device, s->pin, g->pins[s->pin].ball, sizeof(g->pins[s->pin].ball));
            if (s->termination) g->pins[s->pin].termination = s->termination;
            if (s->drain) g->pins[s->pin].drain = 1;
            if (s->slow) g->pins[s->pin].slow = 1;
            g->pins[s->pin].named = s->named;
            g->pins[s->pin].label_low = s->low;
            if (input) g->nets[i+2] = (net_t){G_PAD, s->pin, 0};
            else {
                g->pins[s->pin].drive = i + 2;
                g->pins[s->pin].enable = 1;
            }
        }
        /* A buried node the decoder named is the cell that holds it. */
        if (!pad && !s->named && s->role == SIM_EQ_NODE)
            snprintf(g->regs[i].cell, sizeof(g->regs[i].cell), "%s", s->name);
        g->regs[i].enable = 1;
        g->regs[i].reset_first = strncmp(e->device, "epm5", 4) && strncmp(e->device, "epm9320", 7);
    }
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *q = &e->equations[i];
        const sim_eq_signal_t *s = &e->signals[q->signal];
        if (s->unused) continue;
        if (q->truncated) fatal_error(ERR_JEDEC_DEVICE, "truncated product list");
        unsigned id = q->signal + 2;
        const char *x = q->ext;
        unsigned v = expression(g, e, q);
        int negative = q->negated ^ (is_data(x) && s->low);
        storage_t *r = &g->regs[q->signal];
        if (!*x) {
            g->nets[id] = (net_t){negative ? G_NOT : G_WIRE, v, 0};
        } else if (is_data(x)) {
            unsigned state = gate(g, G_STATE, q->signal, 0);
            g->nets[id] = (net_t){negative ? G_NOT : G_WIRE, state, 0};
            r->q = state;
            r->dual = s->dual;
            r->init = s->initial;
            r->data = v;
            r->toggle = !strcmp(x,"t");
            r->latch = !strcmp(x,"l");
            if (q->clock >= 0 && !r->clock)
                r->clock = q->clock_falling ? gate(g, G_NOT, q->clock + 2, 0) : (unsigned)q->clock + 2;
        } else {
            if (negative) v = gate(g, G_NOT, v, 0);
            if (!strcmp(x,"ck") || !strcmp(x,"le")) r->clock = v;
            else if (!strcmp(x,"ce")) r->enable = v;
            else if (!strcmp(x,"ar")) r->clear = v;
            else if (!strcmp(x,"ap")) r->preset = v;
            else if (!strcmp(x,"sp")) r->sync_set = v;
            else if (!strcmp(x,"oe") && s->pin && s->pin <= e->npins)
                g->pins[s->pin].enable = v;
            else fatal_error(ERR_JEDEC_DEVICE, "unsupported control in HDL export");
        }
    }
    for (unsigned i = 0; i < e->nsignals; i++) {
        if (e->signals[i].unused) continue;
        if (!g->nets[i+2].op) fatal_error(ERR_JEDEC_DEVICE, "unresolved logic in HDL export");
        if (g->regs[i].q && !g->regs[i].clock) {
            /* An explicit low product-term clock is a valid tie-off. */
            int fixed = 0;
            for (unsigned k = 0; k < e->nequations; k++)
                if (e->equations[k].signal == i && (!strcmp(e->equations[k].ext, "ck") ||
                    !strcmp(e->equations[k].ext, "le"))) fixed = 1;
            if (!fixed) fatal_error(ERR_JEDEC_DEVICE, "unresolved storage clock in HDL export");
        }
    }
}
