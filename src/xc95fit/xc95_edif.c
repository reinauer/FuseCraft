/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, LinCUPL team
 *
 * xc95_edif.c - read an EDIF netlist of Yosys' internal gates.
 *
 * The shared reader (src/shared/edif.c) flattens the netlist; here every
 * gate becomes a combinational node of its own, so the mapping sees the
 * structure of the design (an XOR gate stays an XOR until the mapping
 * collapses it), and every flip-flop or latch a register node.
 *
 *   gates     $_BUF_ $_NOT_ $_AND_ $_NAND_ $_OR_ $_NOR_ $_XOR_ $_XNOR_
 *             $_ANDNOT_ $_ORNOT_ $_MUX_ $_NMUX_ $_AOI3_ $_OAI3_ $_AOI4_
 *             $_OAI4_, GND, VCC
 *   registers $_DFF_*, $_DFFE_*, $_DFFSR_*, $_DFFSRE_*, $_SDFF_*,
 *             $_SDFFE_*, $_SDFFCE_*, $_DLATCH_*, $_DLATCHSR_*
 *   pins      $_TBUF_ drives an output or bidirectional port with an
 *             output enable; reading a bidirectional port reads its pad
 *
 * The variable order of the functions follows the netlist from the
 * outputs back to the inputs, which puts inputs that meet in a gate next
 * to each other.
 */
#include "xc95_net.h"

#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "edif.h"

enum { D_NONE, D_GATE, D_REG, D_TBUF, D_PORT };

typedef struct {
    int driver;             /* D_* */
    EdFrame *frame;
    int sig;                /* the signal of the value, -1 not yet */
    int read_sig;           /* what readers see (the pad of a bidirectional port) */
    int port_out;           /* drives an output port: its EdTop, else NULL */
    EdTop *out;
    int visited;
} Wire;

typedef struct {
    EdRead *r;
    XNet *net;
    Wire *w;                /* by wire number */
    EdFrame **regs;
    int n_regs, cap_regs;
} Lower;

static Wire *info(Lower *l, EdWire *w)
{
    return &l->w[ed_root(w)->number];
}

static EdWire *pin_wire(Lower *l, EdFrame *f, const char *name, int optional)
{
    for (EdPort *p = f->view->ports; p; p = p->next) {
        if (!ed_ieq(p->name, name)) continue;
        if (p->width != 1) ed_error(l->r, p->node, "pin '%s' of '%s' is not one bit", name, f->view->model);
        EdWire *w = ed_root(f->wires[p->offset]);
        if (!w->connected) {
            if (optional) return NULL;
            ed_error(l->r, f->node, "unconnected pin '%s' on '%s'", name, f->name);
        }
        return w;
    }
    if (optional) return NULL;
    ed_error(l->r, f->node, "cell '%s' has no pin '%s'", f->view->model, name);
    return NULL;
}

/* ---- the cells ---- */

typedef struct {
    const char *model;
    const char *inputs[5];
    const char *output;
} GateType;

static const GateType gate_types[] = {
    { "$_BUF_", { "A" }, "Y" }, { "$_NOT_", { "A" }, "Y" },
    { "$_AND_", { "A", "B" }, "Y" }, { "$_NAND_", { "A", "B" }, "Y" },
    { "$_OR_", { "A", "B" }, "Y" }, { "$_NOR_", { "A", "B" }, "Y" },
    { "$_XOR_", { "A", "B" }, "Y" }, { "$_XNOR_", { "A", "B" }, "Y" },
    { "$_ANDNOT_", { "A", "B" }, "Y" }, { "$_ORNOT_", { "A", "B" }, "Y" },
    { "$_MUX_", { "A", "B", "S" }, "Y" }, { "$_NMUX_", { "A", "B", "S" }, "Y" },
    { "$_AOI3_", { "A", "B", "C" }, "Y" }, { "$_OAI3_", { "A", "B", "C" }, "Y" },
    { "$_AOI4_", { "A", "B", "C", "D" }, "Y" }, { "$_OAI4_", { "A", "B", "C", "D" }, "Y" },
    { "GND", { NULL }, NULL }, { "VCC", { NULL }, NULL },
    { "$_TBUF_", { "A", "E" }, "Y" },
};

static const GateType *gate_type(const char *model)
{
    for (size_t i = 0; i < sizeof(gate_types) / sizeof(gate_types[0]); i++)
        if (!strcmp(model, gate_types[i].model) || ed_ieq(model, gate_types[i].model)) return &gate_types[i];
    return NULL;
}

/* the output pin of a constant cell */
static const char *const_output(EdFrame *f)
{
    static const char *const names[] = { "Y", "G", "P", "Q" };
    for (size_t i = 0; i < 4; i++)
        for (EdPort *p = f->view->ports; p; p = p->next)
            if (ed_ieq(p->name, names[i])) return names[i];
    return "Y";
}

/* a Yosys register: its pins and options */
typedef struct {
    int latch;
    int clk_neg;
    const char *reset_pin, *set_pin, *enable_pin;
    int reset_neg, set_neg, enable_neg;
    int reset_value;        /* the value a single reset pin loads */
    int sync;               /* the reset is synchronous ($_SDFF*) */
    int sync_ce;            /* $_SDFFCE: the enable also gates the reset */
} RegType;

static int pn(int c)
{
    return c == 'P' || c == 'N';
}

static int reg_type(const char *m, RegType *t)
{
    static const struct {
        const char *name;
        int latch, format;
    } types[] = {
        { "$_DFF_", 0, 0 }, { "$_DFFE_", 0, 1 }, { "$_DFFSR_", 0, 2 }, { "$_DFFSRE_", 0, 3 },
        { "$_DLATCH_", 1, 0 }, { "$_DLATCHSR_", 1, 2 }, { "$_SDFF_", 0, 4 },
        { "$_SDFFE_", 0, 5 }, { "$_SDFFCE_", 0, 6 },
    };
    memset(t, 0, sizeof(*t));
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        size_t len = strlen(types[i].name);
        if (strncmp(m, types[i].name, len)) continue;
        const char *s = m + len;
        size_t n = strlen(s);
        if (!n || s[n - 1] != '_') return 0;
        n--;
        int format = types[i].format, enable = 0, reset = 0, separate = 0;
        if (format == 0 && n == 3) reset = 1;
        else if (format == 1) { enable = 1; reset = n == 4; }
        else if (format == 2 || format == 3) { separate = 1; enable = format == 3; }
        else if (format >= 4) { reset = 1; enable = format != 4; }
        if (n != (size_t)(1 + 2 * (reset || separate) + enable) || !pn(s[0]) ||
            (reset && (!pn(s[1]) || (s[2] != '0' && s[2] != '1'))) ||
            (separate && (!pn(s[1]) || !pn(s[2]))) || (enable && !pn(s[n - 1])))
            return 0;
        t->latch = types[i].latch;
        t->clk_neg = s[0] == 'N';
        if (reset) {
            t->reset_pin = "R";
            t->reset_neg = s[1] == 'N';
            t->reset_value = s[2] == '1';
            t->sync = format >= 4;
            t->sync_ce = format == 6;
        }
        if (separate) {
            t->set_pin = "S";
            t->reset_pin = "R";
            t->set_neg = s[1] == 'N';
            t->reset_neg = s[2] == 'N';
        }
        if (enable) {
            t->enable_pin = "E";
            t->enable_neg = s[n - 1] == 'N';
        }
        return 1;
    }
    return 0;
}

/* ---- signals in the order of the netlist ---- */

static int make_sig(Lower *l, EdWire *w, const char *name, int kind)
{
    char buf[64];
    if (!name) {
        snprintf(buf, sizeof(buf), "_n%d", ed_root(w)->number);
        name = buf;
    }
    return xnet_add_sig(l->net, name, kind);
}

static void visit(Lower *l, EdWire *w);

static void visit_frame_inputs(Lower *l, EdFrame *f, const GateType *g, const RegType *t)
{
    if (g) {
        for (int i = 0; i < 5 && g->inputs[i]; i++) visit(l, pin_wire(l, f, g->inputs[i], 0));
        return;
    }
    const char *pins[] = { "D", t->latch ? "E" : "C", t->enable_pin, t->reset_pin, t->set_pin };
    for (int i = 0; i < 5; i++)
        if (pins[i]) visit(l, pin_wire(l, f, pins[i], 0));
}

static void visit(Lower *l, EdWire *wire)
{
    Wire *w = info(l, wire);
    if (w->visited) return;
    w->visited = 1;
    const char *name = w->out ? w->out->name : NULL;
    switch (w->driver) {
    case D_NONE:
        ed_error(l->r, NULL, "net %d is read but not driven", ed_root(wire)->number);
        break;
    case D_PORT:
        break;              /* made with the ports */
    case D_GATE:
    case D_TBUF: {
        const GateType *g = gate_type(w->frame->view->model);
        visit_frame_inputs(l, w->frame, g, NULL);
        w->sig = make_sig(l, wire, name, XS_NODE);
        break;
    }
    case D_REG:
        w->sig = make_sig(l, wire, name, XS_NODE);
        if (l->n_regs == l->cap_regs) {
            l->cap_regs = l->cap_regs ? l->cap_regs * 2 : 32;
            l->regs = realloc(l->regs, (size_t)l->cap_regs * sizeof(EdFrame *));
            if (!l->regs) exit(2);
        }
        l->regs[l->n_regs++] = w->frame;
        break;
    }
    if (w->read_sig < 0) w->read_sig = w->sig;
}

static XBdd in(Lower *l, EdFrame *f, const char *pin)
{
    Wire *w = info(l, pin_wire(l, f, pin, 0));
    return xbdd_var(w->read_sig);
}

static XBdd gate_function(Lower *l, EdFrame *f, const char *m)
{
    XBdd a, b, c, d;
    if (ed_ieq(m, "GND")) return XBDD_FALSE;
    if (ed_ieq(m, "VCC")) return XBDD_TRUE;
    a = in(l, f, "A");
    if (!strcmp(m, "$_BUF_") || !strcmp(m, "$_TBUF_")) return a;
    if (!strcmp(m, "$_NOT_")) return xbdd_not(a);
    if (!strcmp(m, "$_MUX_") || !strcmp(m, "$_NMUX_")) {
        XBdd r = xbdd_ite(in(l, f, "S"), in(l, f, "B"), a);
        return m[2] == 'N' ? xbdd_not(r) : r;
    }
    b = in(l, f, "B");
    if (!strcmp(m, "$_AND_")) return xbdd_and(a, b);
    if (!strcmp(m, "$_NAND_")) return xbdd_not(xbdd_and(a, b));
    if (!strcmp(m, "$_OR_")) return xbdd_or(a, b);
    if (!strcmp(m, "$_NOR_")) return xbdd_not(xbdd_or(a, b));
    if (!strcmp(m, "$_XOR_")) return xbdd_xor(a, b);
    if (!strcmp(m, "$_XNOR_")) return xbdd_not(xbdd_xor(a, b));
    if (!strcmp(m, "$_ANDNOT_")) return xbdd_and(a, xbdd_not(b));
    if (!strcmp(m, "$_ORNOT_")) return xbdd_or(a, xbdd_not(b));
    c = in(l, f, "C");
    int and_first = m[2] == 'A';
    XBdd left = and_first ? xbdd_and(a, b) : xbdd_or(a, b);
    XBdd right = c;
    if (m[5] == '4') {
        d = in(l, f, "D");
        right = and_first ? xbdd_and(c, d) : xbdd_or(c, d);
    }
    return xbdd_not(and_first ? xbdd_or(left, right) : xbdd_and(left, right));
}

static void lower_register(Lower *l, EdFrame *f)
{
    RegType t;
    reg_type(f->view->model, &t);
    EdWire *qw = pin_wire(l, f, "Q", 0);
    Wire *w = info(l, qw);
    int node = xnet_add_node(l->net, w->sig, t.latch ? XN_LATCH : XN_DFF);
    XNode *n = &l->net->node[node];
    XBdd q = xbdd_var(w->sig), dd = in(l, f, "D");
    XBdd clk = in(l, f, t.latch ? "E" : "C");
    if (t.clk_neg) clk = xbdd_not(clk);
    XBdd en = t.enable_pin ? in(l, f, t.enable_pin) : XBDD_NONE;
    if (en != XBDD_NONE && t.enable_neg) en = xbdd_not(en);
    XBdd rst = t.reset_pin ? in(l, f, t.reset_pin) : XBDD_NONE;
    if (rst != XBDD_NONE && t.reset_neg) rst = xbdd_not(rst);
    XBdd set = t.set_pin ? in(l, f, t.set_pin) : XBDD_NONE;
    if (set != XBDD_NONE && t.set_neg) set = xbdd_not(set);
    if (t.latch) {
        n->ctl[XC_LE] = clk;
    } else {
        n->ctl[XC_CLK] = clk;
    }
    if (t.sync) {
        XBdd value = t.reset_value ? XBDD_TRUE : XBDD_FALSE;
        if (t.sync_ce) {
            dd = xbdd_ite(rst, value, dd);
            n->ctl[XC_CE] = en;
        } else {
            if (en != XBDD_NONE) dd = xbdd_ite(en, dd, q);
            dd = xbdd_ite(rst, value, dd);
        }
    } else {
        if (en != XBDD_NONE) {
            if (t.latch) n->ctl[XC_LE] = xbdd_and(clk, en);
            else n->ctl[XC_CE] = en;
        }
        if (t.set_pin) {
            n->ctl[XC_AR] = rst;
            n->ctl[XC_AP] = set;
        } else if (rst != XBDD_NONE) {
            n->ctl[t.reset_value ? XC_AP : XC_AR] = rst;
        }
    }
    n->f = dd;
    n->pad = w->out != NULL;
}

int xc95_read_edif(FILE *fp, const char *file, XNet *net)
{
    EdRead *r = calloc(1, sizeof(*r));
    Lower l = { r, net, NULL, NULL, 0, 0 };
    int ok = 0;
    if (!r) exit(2);
    ed_init(r, fp, file, stderr);
    r->max_ports = 1024;
    r->ports_error = "too many ports for an XC9500XL device";
    net->source = malloc(strlen(file) + 1);
    if (!net->source) exit(2);
    strcpy(net->source, file);
    if (setjmp(r->failed) == 0) {
        ed_load(r);
        l.w = calloc((size_t)r->nwires + 1, sizeof(Wire));
        if (!l.w) exit(2);
        for (int i = 0; i <= r->nwires; i++) l.w[i].sig = l.w[i].read_sig = -1;
        /* drivers */
        for (EdFrame *f = r->leaves; f; f = f->leaf_next) {
            const char *m = f->view->model;
            const GateType *g = gate_type(m);
            RegType t;
            const char *out;
            int kind;
            if (g) {
                out = g->output ? g->output : const_output(f);
                kind = !strcmp(g->model, "$_TBUF_") ? D_TBUF : D_GATE;
            } else if (reg_type(m, &t)) {
                out = "Q";
                kind = D_REG;
            } else {
                ed_error(r, f->node, "cell '%s' is not supported; synthesize to Yosys' internal "
                         "gates (abc -g simple)", m);
                return 0;
            }
            EdWire *ow = pin_wire(&l, f, out, 1);
            if (!ow) continue;  /* nothing reads it */
            Wire *w = info(&l, ow);
            if (w->driver != D_NONE) ed_error(r, f->node, "net %d has more than one driver", ow->number);
            w->driver = kind;
            w->frame = f;
        }
        /* ports */
        for (EdTop *p = r->ports; p; p = p->next) {
            Wire *w = &l.w[p->wire->number];
            if (p->direction == ED_INPUT) {
                if (w->driver != D_NONE) ed_error(r, p->node, "input port '%s' is driven", p->name);
                w->driver = D_PORT;
                w->sig = w->read_sig = xnet_add_sig(net, p->name, XS_PAD_IN);
            }
        }
        for (EdTop *p = r->ports; p; p = p->next) {
            Wire *w = &l.w[p->wire->number];
            if (p->direction == ED_INPUT) continue;
            if (p->direction == ED_INOUT && w->driver != D_TBUF)
                ed_error(r, p->node, "bidirectional port '%s' needs a tri-state driver", p->name);
            if (!w->out && (w->driver == D_GATE || w->driver == D_TBUF || w->driver == D_REG)) {
                w->out = p;
                if (p->direction == ED_INOUT) {
                    char name[300];
                    snprintf(name, sizeof(name), "%s.pin", p->name);
                    w->read_sig = xnet_add_sig(net, name, XS_PAD_READ);
                }
            }
        }
        /* signals, from the outputs back */
        for (EdTop *p = r->ports; p; p = p->next)
            if (p->direction != ED_INPUT) visit(&l, p->wire);
        for (int i = 0; i < l.n_regs; i++) {
            RegType t;
            reg_type(l.regs[i]->view->model, &t);
            visit_frame_inputs(&l, l.regs[i], NULL, &t);
        }
        /* nodes */
        for (int i = 1; i <= r->nwires; i++) {
            Wire *w = &l.w[i];
            if (!w->visited || (w->driver != D_GATE && w->driver != D_TBUF)) continue;
            int node = xnet_add_node(net, w->sig, XN_COMB);
            XNode *n = &net->node[node];
            n->f = gate_function(&l, w->frame, w->frame->view->model);
            n->pad = w->out != NULL;
            if (w->driver == D_TBUF) {
                if (!w->out)
                    ed_error(r, w->frame->node, "tri-state buffer '%s' does not drive a port",
                             w->frame->name);
                n->ctl[XC_OE] = in(&l, w->frame, "E");
            }
            if (n->f < 0) ed_error(r, w->frame->node, "the functions are too large");
        }
        for (int i = 0; i < l.n_regs; i++) lower_register(&l, l.regs[i]);
        /* output ports that share a net with another port or an input */
        for (EdTop *p = r->ports; p; p = p->next) {
            Wire *w = &l.w[p->wire->number];
            if (p->direction == ED_INPUT || w->out == p) continue;
            int s = xnet_add_sig(net, p->name, XS_NODE);
            int node = xnet_add_node(net, s, XN_COMB);
            net->node[node].f = xbdd_var(w->sig);
            net->node[node].pad = 1;
        }
        /* pins from the LOC, PIN or PIN_NUMBER property of a port */
        for (EdTop *p = r->ports; p; p = p->next) {
            for (EdNode *n = ed_arg(p->node, 2); n; n = n->next) {
                if (!ed_is(n, "property")) continue;
                const char *name = ed_name(r, ed_arg(n, 1), 1);
                if (strcasecmp(name, "LOC") && strcasecmp(name, "PIN") && strcasecmp(name, "PIN_NUMBER"))
                    continue;
                EdNode *value = ed_arg(ed_arg(n, 2), 1);
                const char *text = value && value->text ? value->text : "";
                char *end;
                long pin = strtol(text + (*text == 'P' || *text == 'p'), &end, 10);
                if (pin <= 0 || pin > 1000 || *end)
                    ed_error(r, n, "bad pin location '%s'", text);
                if (strchr(p->name, '['))
                    ed_error(r, n, "a pin location on the bus '%s'", p->name);
                int s = xnet_find_sig(net, p->name);
                if (s >= 0) net->sig[s].pin = (int)pin;
            }
        }
        ok = 1;
    }
    free(l.w);
    free(l.regs);
    ed_release(r);
    free(r);
    return ok;
}
