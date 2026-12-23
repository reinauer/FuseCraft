/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Decode XC9500XL and XC9500 fuse maps. The device tables (src/xc95fit) give the
 * position of every fuse, the sources of the block input multiplexers and
 * the pins of each package; the logic of every macrocell is rebuilt from
 * the fuses into a graph of gates and registers that is simulated like
 * the ATF150x maps (jed150x.c), read back as equations and compared.
 *
 * A macrocell: five product terms over the 54 (XC9500: 36) inputs of its
 * function block; each term goes to the sum, to the export chain towards the
 * neighbouring macrocells, or to its special function (term 0 clock,
 * 1 output enable, 2 reset or clock enable, 3 set or clock enable, 4 the
 * second XOR input). The sum, XORed with term 4 and an optional
 * inversion, is the D or T input of the flip-flop or the combinational
 * output. Clock, set/reset and output enable come from product terms or
 * from the global pins.
 *
 * XC9500: a block input reads a pad, the local feedback of a macrocell of
 * its block or the wired AND of the interconnect outputs of the
 * macrocells its fuses select; an interconnect output is the macrocell
 * output gated by its own output enable (high when off) and optionally
 * inverted. The global clocks and output enables select a pin each and
 * may invert it; the pad's output enable is off, on or that of the
 * macrocell. An unused block input reads 0.
 *
 * Combinational feedback: a loop of logic (a latch built from gates)
 * runs through a block input or a global output enable. Every such
 * source reads its value through a hold node; in a design with a loop a
 * hold gives the value of the previous evaluation, and the logic is
 * evaluated again until no hold changes, starting from the values of the
 * previous step. A latch keeps its level that way; a loop that finds no
 * stable value (a ring oscillator) reads X, as does one whose start is
 * unknown (an unwritten latch after power-up).
 */
#include "sim.h"
#include "seq.h"
#include "equations.h"
#include "export/graph.h"
#include <ctype.h>
#include "../xc95fit/xc95_dev.h"

enum { X_MAX_NODES = 200000, X_MAX_DEPTH = 4096, X_MAX_EVENTS = 256,
       X_MAX_MCS = XC95_MAX_FBS * XC95_MCS, X_MAX_HOLDS = XC95_MAX_FBS * XC95_MAX_IMUX + 4 };
/* X_HOLD: a source of the logic read through a hold (see above) */
enum { X_CONST, X_WIRE, X_NOT, X_AND, X_OR, X_XOR, X_PAD, X_STATE, X_INVALID, X_HOLD };
/* What an invalid node stands for (b of the node), for the message. */
enum { BAD_SOURCE = 1, BAD_PAD, BAD_SETTING, BAD_IBUF };

typedef struct {
    int op, a, b;
    uint8_t value, color, used;
    /* a hold: its level, and whether it found no stable value; any
     * node: whether its value depends on such a hold */
    uint8_t held, oscillating, unstable;
} xnode_t;

typedef struct {
    uint8_t q, init, previous_clock, used, toggle, iob_gnd, comb;
    int fb, mc, pin;
    int pt[XC95_PTS], special[XC95_PTS], alloc[XC95_PTS];
    int sum, xor_out, state, out, data, clock, enable, clear, preset, oe;
    int uim_out;                /* XC9500: the output into the wired AND */
} xmc_t;

typedef struct {
    const Xc95Device *device;
    const Xc95Package *package;
    const uint8_t *fuses;
    int n_mcs, keeper, sequential, evaluation_failed, nnodes;
    size_t slots;
    int *pin_sym, *pin_mc, *pad;
    uint8_t *input_used, *output_used, *drive, *keep, *unstable;
    uint8_t *levels, *internal, *stimulus;
    int imux[XC95_MAX_FBS][XC95_MAX_IMUX];
    int fclk[3], foe[4], fsr;
    int loops, nholds, holds[X_MAX_HOLDS];  /* combinational feedback */
    xmc_t mc[X_MAX_MCS];
    xnode_t *nodes;
} xdevice_t;

static xdevice_t *chip;

/* The decoder and each persistent simulator own separate pin vectors.
 * Keep the aligned integer arrays first, followed by eight byte arrays. */
static size_t pin_bytes(size_t slots)
{
    return slots * (3 * sizeof(int) + 8);
}

static void bind_vectors(xdevice_t *x, int *base)
{
    size_t n = x->slots;
    x->pin_sym = base;
    x->pin_mc = base + n;
    x->pad = base + 2*n;
    x->input_used = (uint8_t *)(base + 3*n);
    x->output_used = x->input_used + n;
    x->drive = x->output_used + n;
    x->keep = x->drive + n;
    x->unstable = x->keep + n;
    x->levels = x->unstable + n;
    x->internal = x->levels + n;
    x->stimulus = x->internal + n;
}

int jed95_wide(void)
{
    return chip && chip->slots > SIM_TRUTH_PINS;
}

static void bad(const char *detail);

static int xc9500(void) { return chip->device->family->id == XC95_FAMILY_XC9500; }

/* "XC9500XL", "XC9500" for the messages */
static const char *family_label(void) { return xc9500() ? "XC9500" : "XC9500XL"; }

/* a message with the family's name */
static void bad_family(const char *detail)
{
    char text[200];
    snprintf(text, sizeof(text), "%s %s", family_label(), detail);
    bad(text);
}

int jed95_active(void) { return chip != NULL; }
void jed95_reset(void) { chip = NULL; }

static void bad(const char *detail)
{
    fatal_error(ERR_JEDEC_DEVICE, detail);
}

static int node(int op, int a, int b)
{
    if (chip->nnodes == X_MAX_NODES) bad_family("logic graph is too large");
    int n = chip->nnodes++;
    chip->nodes[n].op = op;
    chip->nodes[n].a = a;
    chip->nodes[n].b = b;
    return n;
}

static int invalid(int what, int where)
{
    return node(X_INVALID, where, what);
}

static int invert(int a)
{
    if (a < 2) return 1 - a;
    if (chip->nodes[a].op == X_NOT) return chip->nodes[a].a;
    return node(X_NOT, a, 0);
}

static int gate(int op, int a, int b)
{
    if (op == X_AND) {
        if (!a || !b) return 0;
        if (a == 1) return b;
        if (b == 1 || a == b) return a;
    } else if (op == X_OR) {
        if (a == 1 || b == 1) return 1;
        if (!a) return b;
        if (!b || a == b) return a;
    } else {
        if (a == b) return 0;
        if (!a) return b;
        if (!b) return a;
        if (a == 1) return invert(b);
        if (b == 1) return invert(a);
    }
    return node(op, a, b);
}

static void wire(int n, int target)
{
    chip->nodes[n].op = X_WIRE;
    chip->nodes[n].a = target;
}

static const Xc95FamilyDesc *family(void) { return chip->device->family; }

/* The hold node of a source; one per source. */
static int hold(int source)
{
    if (source < 2) return source;
    for (int i = 0; i < chip->nholds; i++)
        if (chip->nodes[chip->holds[i]].a == source) return chip->holds[i];
    if (chip->nholds == X_MAX_HOLDS) bad_family("logic graph is too large");
    int n = node(X_HOLD, source, 0);
    chip->nodes[n].held = LV_UNKNOWN;
    chip->holds[chip->nholds++] = n;
    return n;
}

static int mc_value(const Xc95Field *field, const xmc_t *m)
{
    return xc95_field_value(chip->fuses, chip->device, field, m->fb, m->mc);
}

static int mc_flag(const Xc95Field *field, const xmc_t *m)
{
    return xc95_field_bits(chip->fuses, chip->device, field, m->fb, m->mc) != 0;
}

static int block_flag(const Xc95Field *field, int fb)
{
    return xc95_field_bits(chip->fuses, chip->device, field, fb, -1) != 0;
}

/* The pad of macrocell mc, read by the input buffer. */
static int iob_pad(int mc)
{
    for (int p = 1; p <= chip->package->n_pins; p++)
        if (chip->pin_mc[p] == mc) return chip->pad[p];
    /* A pad that this package does not bond floats. */
    return invalid(BAD_PAD, mc);
}

static int global_pad(int pin)
{
    return pin ? chip->pad[pin] : invalid(BAD_PAD, -1);
}

/* XC9500: the pad of macrocell mc as the interconnect reads it; on the
 * XC95288 only through its input buffer fuses. */
static int uim_pad(int mc)
{
    const Xc95Device *d = chip->device;
    if (d->n_ibuf) {
        for (int copy = 0; copy < 2; copy++) {
            long f = xc95_ibuf_fuse(d, mc, copy);
            if (f < 0 || chip->fuses[f]) return invalid(BAD_IBUF, mc);
        }
    }
    return iob_pad(mc);
}

/* XC9500: the wired AND of block input im of block fb */
static int wired_and(int fb, int im)
{
    const Xc95Device *d = chip->device;
    int result = 1;
    for (int src = 0; src < d->n_fbs; src++)
        for (int mc = 0; mc < XC95_MCS; mc++)
            if (chip->fuses[xc95_uim_fuse(d, fb, im, src, mc)])
                result = gate(X_AND, result, chip->mc[src * XC95_MCS + mc].uim_out);
    return result;
}

/* XC9500: a global clock or output enable: the pin its multiplexer
 * selects, perhaps inverted */
static int global_mux(const Xc95Field *mux, const Xc95Field *inv)
{
    int v = xc95_field_value(chip->fuses, chip->device, mux, 0, -1), pin;
    if (v == XC95_V_NONE) return 0;
    if (v >= XC95_V_GCLK0 && v <= XC95_V_GCLK2) pin = chip->package->gclk[v - XC95_V_GCLK0];
    else if (v >= XC95_V_GOE0 && v <= XC95_V_GOE3) pin = chip->package->goe[v - XC95_V_GOE0];
    else return invalid(BAD_SETTING, -1);
    int n = global_pad(pin);
    return block_flag(inv, 0) ? invert(n) : n;
}

static void routing(void)
{
    const Xc95Device *d = chip->device;
    const Xc95GlobalLayout *g = &family()->global;
    for (int fb = 0; fb < d->n_fbs; fb++) {
        for (int im = 0; im < family()->n_imux; im++) {
            int mc, kind = xc95_imux_source(chip->fuses, d, fb, im, &mc);
            chip->imux[fb][im] = kind == XC95_SRC_IOB ? hold(xc9500() ? uim_pad(mc) : iob_pad(mc)) :
                                 kind == XC95_SRC_MC ? hold(chip->mc[mc].out) :
                                 kind == XC95_SRC_FBK ? hold(chip->mc[mc].out) :
                                 kind == XC95_SRC_UIM ? hold(wired_and(fb, im)) :
                                 kind == XC95_SRC_NONE && xc9500() ? 0 :
                                 invalid(BAD_SOURCE, fb * 64 + im);
        }
    }
    for (int i = 0; i < 3; i++)
        chip->fclk[i] = xc9500() ? global_mux(&g->fclk_mux[i], &g->fclk_inv[i]) :
                        block_flag(&g->fclk_enable[i], 0) ? global_pad(chip->package->gclk[i]) : 0;
    /* An output enable pin may read a pad that this enable drives. */
    for (int i = 0; i < 4; i++)
        chip->foe[i] = i >= d->n_goe ? 0 :
                       hold(xc9500() ? global_mux(&g->foe_mux[i], &g->foe_inv[i]) :
                            block_flag(&g->foe_enable[i], 0) ? global_pad(chip->package->goe[i]) : 0);
    chip->fsr = global_pad(chip->package->gsr);
    if (block_flag(&g->fsr_inv, 0)) chip->fsr = invert(chip->fsr);
}

static int product(int fb, int mc, int pt)
{
    int result = 1;
    for (int im = 0; im < family()->n_imux; im++) {
        long t = xc95_pt_fuse(chip->device, fb, mc, pt, im, 1);
        long c = xc95_pt_fuse(chip->device, fb, mc, pt, im, 0);
        if (chip->fuses[t] && chip->fuses[c]) return 0;
        if (chip->fuses[t]) result = gate(X_AND, result, chip->imux[fb][im]);
        if (chip->fuses[c]) result = gate(X_AND, result, invert(chip->imux[fb][im]));
    }
    return result;
}

/* Product term export within one block. EXPORT_SUM of a macrocell is the
 * OR of its exported terms and of the chains it re-exports; the chains
 * may form a ring, so the sums are the OR of every term reachable along
 * the chain links (the least fixed point of the ring). */
static void export_sums(int fb, int *export_sum)
{
    const Xc95McLayout *l = &family()->mc;
    int up[XC95_MCS], down[XC95_MCS], dir[XC95_MCS];
    int enable = block_flag(&family()->block.export_enable, fb);
    for (int j = 0; j < XC95_MCS; j++) {
        const xmc_t *m = &chip->mc[fb * XC95_MCS + j];
        up[j] = mc_value(&l->import_up_alloc, m);
        down[j] = mc_value(&l->import_down_alloc, m);
        dir[j] = mc_value(&l->export_chain_dir, m);
    }
    for (int j = 0; j < XC95_MCS; j++) {
        uint8_t seen[XC95_MCS] = {0};
        int stack[XC95_MCS], n = 0, sum = 0;
        stack[n++] = j;
        seen[j] = 1;
        while (n) {
            int k = stack[--n];
            const xmc_t *m = &chip->mc[fb * XC95_MCS + k];
            for (int p = 0; p < XC95_PTS; p++)
                if (m->alloc[p] == XC95_V_EXPORT) sum = gate(X_OR, sum, m->pt[p]);
            int below = (k + XC95_MCS - 1) % XC95_MCS, above = (k + 1) % XC95_MCS;
            /* IMPORT_CHAIN_UP: the chain of the macrocell below, if it
             * exports upwards (macrocell 0 only with EXPORT_ENABLE). */
            if (up[k] == XC95_V_EXPORT && dir[below] == XC95_V_UP && (enable || below != 0) &&
                !seen[below]) {
                seen[below] = 1;
                stack[n++] = below;
            }
            if (down[k] == XC95_V_EXPORT && dir[above] == XC95_V_DOWN && !seen[above]) {
                seen[above] = 1;
                stack[n++] = above;
            }
        }
        export_sum[j] = sum;
    }
}

static void macrocells(int fb)
{
    const Xc95McLayout *l = &family()->mc;
    int enabled = block_flag(&family()->block.enable, fb);
    for (int j = 0; j < XC95_MCS; j++) {
        xmc_t *m = &chip->mc[fb * XC95_MCS + j];
        for (int p = 0; p < XC95_PTS; p++) {
            /* A block that is not enabled has its product terms off;
             * they read 1. */
            m->pt[p] = enabled ? product(fb, j, p) : 1;
            m->alloc[p] = mc_value(&l->pt_alloc[p], m);
            m->special[p] = m->alloc[p] == XC95_V_SPECIAL ? m->pt[p] : 0;
        }
    }
    int export_sum[XC95_MCS];
    export_sums(fb, export_sum);
    for (int j = 0; j < XC95_MCS; j++) {
        xmc_t *m = &chip->mc[fb * XC95_MCS + j];
        int sum = 0;
        for (int p = 0; p < XC95_PTS; p++)
            if (m->alloc[p] == XC95_V_SUM) sum = gate(X_OR, sum, m->pt[p]);
        if (mc_value(&l->import_up_alloc, m) == XC95_V_SUM)
            sum = gate(X_OR, sum, export_sum[(j + XC95_MCS - 1) % XC95_MCS]);
        if (mc_value(&l->import_down_alloc, m) == XC95_V_SUM)
            sum = gate(X_OR, sum, export_sum[(j + 1) % XC95_MCS]);
        wire(m->sum, sum);
        int x = gate(X_XOR, m->sum, m->special[4]);
        if (mc_flag(&l->inv, m)) x = invert(x);
        wire(m->xor_out, x);

        int mode = mc_value(&l->reg_mode, m);
        m->toggle = mode == XC95_V_TFF;
        m->data = mode < 0 ? invalid(BAD_SETTING, m->fb * XC95_MCS + m->mc) : m->xor_out;
        int clock;
        switch (mc_value(&l->clk_mux, m)) {
        case XC95_V_PT: clock = m->special[0]; break;
        case XC95_V_FCLK0: clock = chip->fclk[0]; break;
        case XC95_V_FCLK1: clock = chip->fclk[1]; break;
        case XC95_V_FCLK2: clock = chip->fclk[2]; break;
        default: clock = invalid(BAD_SETTING, m->fb * XC95_MCS + m->mc); break;
        }
        if (l->clk_inv.n_bits && mc_flag(&l->clk_inv, m)) clock = invert(clock);
        m->clock = clock;
        int ce = l->ce_mux.n_bits ? mc_value(&l->ce_mux, m) : XC95_V_NONE;
        m->enable = ce == XC95_V_NONE ? 1 : ce == XC95_V_PT2 ? m->special[2] :
                    ce == XC95_V_PT3 ? m->special[3] :
                    invalid(BAD_SETTING, m->fb * XC95_MCS + m->mc);
        /* A term used as clock enable is not also the reset or set. */
        int rst = mc_value(&l->rst_mux, m), set = mc_value(&l->set_mux, m);
        m->clear = rst == XC95_V_FSR ? chip->fsr : ce == XC95_V_PT2 ? 0 : m->special[2];
        m->preset = set == XC95_V_FSR ? chip->fsr : ce == XC95_V_PT3 ? 0 : m->special[3];
        m->init = (uint8_t)mc_flag(&l->reg_init, m);
        m->comb = mc_value(&l->out_mux, m) == XC95_V_COMB;
        wire(m->out, m->comb ? m->xor_out : m->state);
        int oe;
        switch (mc_value(&l->oe_mux, m)) {
        case XC95_V_PT: oe = m->special[1]; break;
        case XC95_V_FOE0: oe = chip->foe[0]; break;
        case XC95_V_FOE1: oe = chip->foe[1]; break;
        case XC95_V_FOE2: oe = chip->foe[2]; break;
        case XC95_V_FOE3: oe = chip->foe[3]; break;
        default: oe = invalid(BAD_SETTING, m->fb * XC95_MCS + m->mc); break;
        }
        if (mc_flag(&l->oe_inv, m)) oe = invert(oe);
        m->oe = oe;
        if (xc9500()) {
            /* the output enables of the pad and of the interconnect
             * output: off, on or that of the macrocell */
            int sel[2], *target[2] = { &m->oe, &sel[1] };
            const Xc95Field *mux[2] = { &l->iob_oe_mux, &l->uim_oe_mux };
            for (int k = 0; k < 2; k++) {
                int v = mc_value(mux[k], m);
                *target[k] = v == XC95_V_GND ? 0 : v == XC95_V_VCC ? 1 : v == XC95_V_OE_MUX ? oe :
                             invalid(BAD_SETTING, m->fb * XC95_MCS + m->mc);
            }
            /* off: high, which leaves the wired AND to the others */
            int u = gate(X_OR, gate(X_AND, sel[1], m->out), invert(sel[1]));
            if (mc_flag(&l->uim_out_inv, m)) u = invert(u);
            wire(m->uim_out, u);
        }
        m->iob_gnd = (uint8_t)mc_flag(&l->iob_gnd, m);
    }
}

static void reachable(int n, int depth)
{
    xnode_t *v = &chip->nodes[n];
    if (v->used) return;
    if (depth > X_MAX_DEPTH) bad_family("combinational routing is too deep");
    v->used = 1;
    switch (v->op) {
    case X_INVALID: {
        char text[200];
        const char *f = family_label();
        if (v->b == BAD_SOURCE)
            snprintf(text, sizeof(text), "%s block FB%d input %d is used but selects no source", f,
                     v->a / 64 + 1, v->a % 64);
        else if (v->b == BAD_PAD && v->a >= 0)
            snprintf(text, sizeof(text), "%s macrocell FB%d_%d is read through a pad "
                     "that this package does not bond", f, v->a / XC95_MCS + 1, v->a % XC95_MCS + 1);
        else if (v->b == BAD_PAD)
            snprintf(text, sizeof(text), "%s global pin is used but not bonded in this package", f);
        else if (v->b == BAD_IBUF)
            snprintf(text, sizeof(text), "%s pad of macrocell FB%d_%d is read but its input buffer "
                     "is not connected", f, v->a / XC95_MCS + 1, v->a % XC95_MCS + 1);
        else if (v->a < 0)
            snprintf(text, sizeof(text), "%s global net has an undefined setting", f);
        else
            snprintf(text, sizeof(text), "%s macrocell FB%d_%d has an undefined setting", f,
                     v->a / XC95_MCS + 1, v->a % XC95_MCS + 1);
        bad(text);
        break;
    }
    case X_PAD:
        chip->input_used[v->a] = 1;
        break;
    case X_STATE: {
        xmc_t *m = &chip->mc[v->a];
        m->used = 1;
        chip->sequential = 1;
        reachable(m->data, depth + 1);
        reachable(m->clock, depth + 1);
        reachable(m->enable, depth + 1);
        reachable(m->clear, depth + 1);
        reachable(m->preset, depth + 1);
        break;
    }
    case X_CONST: break;
    default:
        reachable(v->a, depth + 1);
        if (v->op != X_WIRE && v->op != X_NOT && v->op != X_HOLD) reachable(v->b, depth + 1);
    }
}

/* Whether the logic that the outputs and registers read has a loop:
 * a depth-first search along the edges that value() follows, through
 * the holds, that meets a node on its own path. */
static int find_loop(int n, int depth)
{
    xnode_t *v = &chip->nodes[n];
    if (v->color == 2 || depth > X_MAX_DEPTH) return 0;
    if (v->color == 1) return 1;
    v->color = 1;
    int loop = 0;
    switch (v->op) {
    case X_PAD: {
        int p = v->a, mc = chip->pin_mc[p];
        if (mc >= 0 && chip->output_used[p] && !chip->mc[mc].iob_gnd)
            loop = find_loop(chip->mc[mc].oe, depth + 1) || find_loop(chip->mc[mc].out, depth + 1);
        break;
    }
    case X_WIRE: case X_NOT: case X_HOLD:
        loop = find_loop(v->a, depth + 1);
        break;
    case X_AND: case X_OR: case X_XOR:
        loop = find_loop(v->a, depth + 1) || find_loop(v->b, depth + 1);
        break;
    default: break;
    }
    v->color = 2;
    return loop;
}

/* Keep the holds that the logic reads; find out whether it has a loop. */
static void find_loops(void)
{
    int n = 0;
    for (int i = 0; i < chip->nholds; i++)
        if (chip->nodes[chip->holds[i]].used) chip->holds[n++] = chip->holds[i];
    chip->nholds = n;
    for (int i = 0; i < chip->nnodes && !chip->loops; i++)
        if (chip->nodes[i].used) chip->loops = find_loop(i, 0);
    for (int i = 0; i < chip->nnodes; i++) chip->nodes[i].color = 0;
}

/* The package from the name: a -d name, the .pld's device or the part in
 * the fuse map's note ("N DEVICE XC95144XL-10-TQ100"). */
static const Xc95Package *package_for(const Xc95Device *d, const char *name)
{
    const Xc95Package *p = NULL;
    if (!name || !*name) return NULL;
    if (xc95_device_by_name(name, &p) != d) return NULL;
    return p;
}

int jed95_name_matches(const char *name, unsigned nfuses, unsigned pins)
{
    const Xc95Package *p = NULL;
    const Xc95Device *d = name && *name ? xc95_device_by_name(name, &p) : NULL;
    return d && p && (unsigned)d->n_fuses == nfuses && (!pins || pins == (unsigned)p->n_pins);
}

int jed95_same_package(const char *name)
{
    return !*name || package_for(chip->device, name) == chip->package;
}

int jed95_ball_pin(const char *name)
{
    if (!chip || !chip->package->balls) return 0;
    if (!strncasecmp(name, "BALL_", 5)) name += 5;
    else if ((name[0] == 'P' || name[0] == 'p') && isdigit((unsigned char)name[1]))
        return 0; /* P<n> remains the numeric JEDEC vector position. */
    for (int p = 1; p <= chip->package->n_pins; p++)
        if (!strcasecmp(name, chip->package->pins[p - 1].name)) return p;
    return 0;
}

int jed95_load(const uint8_t *fuses, unsigned nfuses, unsigned pins,
               const char *name, const char *note, int counted)
{
    /* the devices of this fuse count: the XC95216 and the XC95288XL share
     * one, the name or the pin count tells them apart */
    const Xc95Device *ds[4], *d = NULL, *named;
    const Xc95Package *p = NULL;
    int n = xc95_devices_by_fuses(nfuses, ds, 4);
    if (!n) return 0;
    const char *label = ds[0]->family->id == XC95_FAMILY_XC9500 ? "XC9500" : "XC9500XL";
    char text[200];
    if (name && *name) {
        named = xc95_device_by_name(name, &p);
        for (int i = 0; i < n && named; i++)
            if (ds[i] == named) d = named;
        if (!d) {
            snprintf(text, sizeof(text), "%s device name disagrees with QF fuse count", label);
            bad(text);
        }
        if (!p) {
            snprintf(text, sizeof(text), "unknown %s package; give the device with its package, "
                     "as xc95144xltq100", label);
            bad(text);
        }
    } else if (note && *note && (named = xc95_device_by_name(note, &p)) != NULL && p &&
               (unsigned)named->n_fuses == nfuses) {
        /* the part the fuse map names */
        d = named;
    } else {
        int candidates = 0;
        for (int k = 0; k < n; k++)
            for (int i = 0; i < ds[k]->n_packages; i++)
                if ((unsigned)ds[k]->packages[i].n_pins == pins) {
                    d = ds[k];
                    p = &ds[k]->packages[i];
                    candidates++;
                }
        if (candidates != 1) {
            snprintf(text, sizeof(text), "%s package is ambiguous; specify the device explicitly",
                     n > 1 ? "XC9500 or XC9500XL" : label);
            bad(text);
        }
    }
    label = d->family->id == XC95_FAMILY_XC9500 ? "XC9500" : "XC9500XL";
    if (pins && pins != (unsigned)p->n_pins) {
        snprintf(text, sizeof(text), "%s package disagrees with QP pin count", label);
        bad(text);
    }
    if (p->n_pins < 1 || p->n_pins > UINT16_MAX || (!counted && p->n_pins >= SIM_TRUTH_PINS)) {
        snprintf(text, sizeof(text), "%s package has more pins than the simulator supports", label);
        bad(text);
    }
    chip = alloc_tracked(sizeof(*chip), "XC9500 decoder");
    memset(chip, 0, sizeof(*chip));
    chip->slots = (size_t)p->n_pins + 1;
    size_t bytes = pin_bytes(chip->slots);
    bind_vectors(chip, alloc_tracked(bytes, "XC9500 pin vectors"));
    memset(chip->pin_sym, 0, bytes);
    chip->nodes = alloc_tracked(X_MAX_NODES * sizeof(*chip->nodes), "XC9500 logic");
    memset(chip->nodes, 0, X_MAX_NODES * sizeof(*chip->nodes));
    chip->device = d;
    chip->package = p;
    chip->fuses = fuses;
    chip->n_mcs = d->n_fbs * XC95_MCS;
    node(X_CONST, LV_LOW, 0);
    node(X_CONST, LV_HIGH, 0);
    for (int pin = 0; pin <= p->n_pins; pin++) chip->pin_mc[pin] = chip->pin_sym[pin] = -1;
    for (int pin = 1; pin <= p->n_pins; pin++) {
        const Xc95Pin *q = &p->pins[pin - 1];
        if (q->kind != XC95_PAD_IOB) continue;
        chip->pad[pin] = node(X_PAD, pin, 0);
        chip->pin_mc[pin] = q->mc;
    }
    for (int i = 0; i < chip->n_mcs; i++) {
        xmc_t *m = &chip->mc[i];
        m->fb = i / XC95_MCS;
        m->mc = i % XC95_MCS;
        m->sum = node(X_WIRE, 0, 0);
        m->xor_out = node(X_WIRE, 0, 0);
        m->out = node(X_WIRE, 0, 0);
        m->uim_out = node(X_WIRE, 0, 0);
        m->state = node(X_STATE, i, 0);
    }
    for (int pin = 1; pin <= p->n_pins; pin++)
        if (chip->pin_mc[pin] >= 0) chip->mc[chip->pin_mc[pin]].pin = pin;
    chip->keeper = xc95_field_value(fuses, d, &family()->global.term_mode, 0, -1) == XC95_V_KEEPER;
    routing();
    for (int fb = 0; fb < d->n_fbs; fb++) macrocells(fb);
    for (int i = 0; i < chip->n_mcs; i++) {
        xmc_t *m = &chip->mc[i];
        if (!m->pin) continue;
        if (m->iob_gnd) {
            chip->output_used[m->pin] = 1;
        } else if (m->oe != 0) {
            chip->output_used[m->pin] = 1;
            reachable(m->out, 0);
            reachable(m->oe, 0);
        }
    }
    find_loops();
    snprintf(g_device_name, sizeof(g_device_name), "%s%s", d->name, p->name);
    jed_device_view(p->n_pins, chip->pad, chip->sequential);
    return 1;
}

void jed95_symbols(void)
{
    for (int i = 2; i < g_nsyms; i++) {
        int p = g_syms[i].pin;
        if (p < 1 || p > chip->package->n_pins) continue;
        chip->pin_sym[p] = i;
        g_syms[i].flags &= 0x10;
        if (chip->output_used[p]) g_syms[i].flags |= 0x40;
        if (chip->input_used[p]) g_syms[i].flags |= 0x80;
    }
}

void jed95_bind(void)
{
    jed_bind_pads(chip->output_used);
}

static void clear_cache(void);
static void observe(uint8_t *pins, uint8_t *nodes);
static void settle_loops(void);

void jed95_powerup(void)
{
    if (!chip) return;
    memset(chip->keep, LV_UNKNOWN, chip->slots);
    memset(chip->drive, LV_HIGHZ, chip->slots);
    for (int i = 0; i < chip->n_mcs; i++) {
        chip->mc[i].q = chip->mc[i].init ? LV_HIGH : LV_LOW;
        chip->mc[i].previous_clock = LV_UNKNOWN;
    }
    /* A loop starts unknown. */
    for (int i = 0; i < chip->nholds; i++) {
        chip->nodes[chip->holds[i]].held = LV_UNKNOWN;
        chip->nodes[chip->holds[i]].oscillating = 0;
    }
    settle_loops();
    observe(chip->levels, chip->internal);
}

static int not_level(int a)
{
    return a == LV_LOW ? LV_HIGH : a == LV_HIGH ? LV_LOW : LV_UNKNOWN;
}

static int value(int id, int depth);

static int output_value(const xmc_t *m, int depth)
{
    if (m->iob_gnd) return LV_LOW;
    int enable = value(m->oe, depth + 1);
    if (enable == LV_LOW) return LV_HIGHZ;
    if (enable != LV_HIGH) return LV_UNKNOWN;
    return value(m->out, depth + 1);
}

static int value(int id, int depth)
{
    xnode_t *n = &chip->nodes[id];
    int a, b, result = LV_UNKNOWN;
    if (n->color == 2) return n->value;
    if (n->color == 1) return LV_UNKNOWN;
    if (depth > X_MAX_DEPTH) {
        chip->evaluation_failed = 1;
        return LV_UNKNOWN;
    }
    n->color = 1;
    n->unstable = 0;
    switch (n->op) {
    case X_CONST: result = n->a; break;
    case X_STATE: result = chip->mc[n->a].q; break;
    case X_HOLD:
        if (chip->loops) {
            result = n->held;
            n->unstable = n->oscillating;
        } else {
            result = value(n->a, depth + 1);
            n->unstable = chip->nodes[n->a].unstable;
        }
        break;
    case X_PAD: {
        int p = n->a, external = chip->drive[p];
        int mc = chip->pin_mc[p];
        result = mc >= 0 && chip->output_used[p] ?
                 output_value(&chip->mc[mc], depth + 1) : LV_HIGHZ;
        if (mc >= 0 && chip->output_used[p])
            n->unstable = chip->nodes[chip->mc[mc].oe].unstable |
                          chip->nodes[chip->mc[mc].out].unstable;
        if (result == LV_HIGHZ) {
            result = external;
            if (result == LV_HIGHZ) result = chip->keeper ? chip->keep[p] : LV_UNKNOWN;
        } else if ((external == LV_LOW || external == LV_HIGH) && external != result) {
            result = LV_UNKNOWN;
        }
        break;
    }
    case X_WIRE: result = value(n->a, depth + 1); n->unstable = chip->nodes[n->a].unstable; break;
    case X_NOT:
        result = not_level(value(n->a, depth + 1));
        n->unstable = chip->nodes[n->a].unstable;
        break;
    case X_AND:
    case X_OR:
    case X_XOR:
        a = value(n->a, depth + 1);
        b = value(n->b, depth + 1);
        n->unstable = chip->nodes[n->a].unstable | chip->nodes[n->b].unstable;
        if (n->op == X_AND) {
            if (a == LV_LOW || b == LV_LOW) result = LV_LOW;
            else if (a == LV_HIGH && b == LV_HIGH) result = LV_HIGH;
        } else if (n->op == X_OR) {
            if (a == LV_HIGH || b == LV_HIGH) result = LV_HIGH;
            else if (a == LV_LOW && b == LV_LOW) result = LV_LOW;
        } else if ((a == LV_LOW || a == LV_HIGH) && (b == LV_LOW || b == LV_HIGH)) {
            result = a == b ? LV_LOW : LV_HIGH;
        }
        break;
    default: break;
    }
    n->value = (uint8_t)result;
    n->color = 2;
    return result;
}

static void clear_cache(void)
{
    for (int i = 0; i < chip->nnodes; i++) chip->nodes[i].color = 0;
}

/* Evaluate the logic again until no hold changes; all holds take their
 * new values together, as if every block input had the same delay. A
 * path without a loop passes at most every hold once, so a design that
 * has not settled after that many rounds oscillates: from then on a hold
 * that changes again reads X and stays X, which ends within as many
 * rounds more. */
static void settle_loops(void)
{
    uint8_t next[X_MAX_HOLDS];
    if (!chip->loops) {
        clear_cache();
        return;
    }
    int bound = chip->nholds + 2;
    for (int round = 0; round <= 2 * bound; round++) {
        int changed = 0, oscillating = round >= bound;
        clear_cache();
        for (int i = 0; i < chip->nholds; i++)
            next[i] = (uint8_t)value(chip->nodes[chip->holds[i]].a, 0);
        for (int i = 0; i < chip->nholds; i++) {
            xnode_t *h = &chip->nodes[chip->holds[i]];
            if (next[i] == h->held) continue;
            if (oscillating) {
                changed |= h->held != LV_UNKNOWN;
                h->held = LV_UNKNOWN;
                h->oscillating = 1;
            } else {
                changed = 1;
                h->held = next[i];
                h->oscillating = 0;
            }
        }
        if (!changed) break;
    }
    clear_cache();
}

/* Snapshot all inputs of the flip-flops before changing any of them;
 * derived clocks are evaluated again until no event is pending. Reset
 * has priority over set. */
static int advance(int pass)
{
    uint8_t next_state[X_MAX_MCS];
    chip->evaluation_failed = 0;
    for (int event = 0; event < X_MAX_EVENTS; event++) {
        int changed = 0;
        settle_loops();
        for (int i = 0; i < chip->n_mcs; i++) {
            xmc_t *m = &chip->mc[i];
            int result = m->q;
            if (m->used) {
                int reset = value(m->clear, 0), preset = value(m->preset, 0);
                int clock = value(m->clock, 0), enable = value(m->enable, 0);
                int data = value(m->data, 0);
                if (m->toggle)
                    data = data == LV_LOW ? m->q : data == LV_HIGH ? not_level(m->q) : LV_UNKNOWN;
                if (reset == LV_HIGH) result = LV_LOW;
                else if (preset == LV_HIGH && reset == LV_LOW) result = LV_HIGH;
                else if (reset != LV_LOW || preset != LV_LOW) result = LV_UNKNOWN;
                else if (pass > 1 && clock != LV_LOW && m->previous_clock != LV_HIGH) {
                    if (clock == LV_HIGH && m->previous_clock == LV_LOW && enable == LV_HIGH)
                        result = data;
                    else if (enable != LV_LOW && data != result) result = LV_UNKNOWN;
                }
                if (pass > 1 || m->previous_clock == LV_UNKNOWN)
                    m->previous_clock = (uint8_t)clock;
            }
            next_state[i] = (uint8_t)result;
            if (result != m->q) changed = 1;
        }
        for (int i = 0; i < chip->n_mcs; i++) chip->mc[i].q = next_state[i];
        if (!changed) break;
        if (event == X_MAX_EVENTS - 1) return 0;
    }
    clear_cache();
    return !chip->evaluation_failed;
}

static void observe(uint8_t *pins, uint8_t *nodes)
{
    for (int p = 1; p <= chip->package->n_pins; p++) {
        int mc = chip->pin_mc[p];
        int result = chip->pad[p] ? value(chip->pad[p], 0) : LV_UNKNOWN;
        if (result == LV_LOW || result == LV_HIGH) chip->keep[p] = (uint8_t)result;
        nodes[p] = (uint8_t)result;
        chip->unstable[p] = 0;
        if (chip->output_used[p]) {
            const xmc_t *m = &chip->mc[mc];
            nodes[p] = (uint8_t)(m->iob_gnd ? LV_LOW : value(m->out, 0));
            result = output_value(m, 0);
            chip->unstable[p] = result == LV_UNKNOWN && !m->iob_gnd &&
                                (chip->nodes[m->oe].unstable || chip->nodes[m->out].unstable);
        }
        pins[p] = (uint8_t)result;
    }
}

static int transition(const uint8_t *drive, int pass, uint8_t *pins, uint8_t *nodes)
{
    memcpy(chip->drive, drive, chip->slots);
    if (!advance(pass)) return 0;
    observe(pins, nodes);
    return !chip->evaluation_failed;
}

void jed95_step(int pass)
{
    if (!chip) return;
    uint8_t *pins = chip->levels, *nodes = chip->internal, *drive = chip->stimulus;
    memset(drive, LV_HIGHZ, chip->slots);
    for (int i = 0; i < g_value_count; i++) {
        const order_t *o = &g_order[i];
        int p = o->sym->pin;
        if (p < 1 || p > chip->package->n_pins) continue;
        if (pass == 0 && chip->pin_mc[p] >= 0 && chip->mc[chip->pin_mc[p]].used) {
            xmc_t *m = &chip->mc[chip->pin_mc[p]];
            if (o->value == T_VAL_0 || o->value == T_VAL_1 || o->value == T_VAL_X)
                m->q = o->value == T_VAL_X ? LV_UNKNOWN :
                       o->value == T_VAL_1 ? LV_HIGH : LV_LOW;
            continue;
        }
        if (pass == 0 && chip->output_used[p] &&
            (o->value == T_VAL_0 || o->value == T_VAL_1))
            bad_family("preload value targets a macrocell without active storage");
        if (o->value == T_VAL_C || o->value == T_VAL_K)
            drive[p] = g_sig_value[o->sym_index];
        else if (o->value == T_VAL_0 || o->value == T_VAL_1 || o->value == T_VAL_R)
            drive[p] = g_vec_level[o->sym_index];
        else if (o->value == T_VAL_X)
            drive[p] = LV_UNKNOWN;
    }
    if (pass == 0) {
        /* A preload loads storage without clocking it. */
        memcpy(chip->drive, drive, chip->slots);
        settle_loops();
        for (int i = 0; i < chip->n_mcs; i++)
            if (chip->mc[i].used)
                chip->mc[i].previous_clock = (uint8_t)value(chip->mc[i].clock, 0);
        observe(pins, nodes);
    } else if (!transition(drive, pass, pins, nodes)) {
        bad_family("register/control feedback did not settle");
    }
    if (chip->evaluation_failed) bad_family("combinational routing is too deep");
    for (int p = 1; p <= chip->package->n_pins; p++) {
        int sym = chip->pin_sym[p];
        if (sym < 0) continue;
        g_node_level[sym] = nodes[p];
        g_sig_out[sym] = chip->output_used[p] ? pins[p] : LV_NONE;
        g_sig_value[sym] = pins[p];
    }
}

/* Registers or a loop of logic: the outputs need not follow the inputs. */
int jed95_sequential(void) { return chip && (chip->sequential || chip->loops); }

void jed95_truth_pins(sim_truth_t *table)
{
    table->npins = (unsigned)chip->package->n_pins;
    snprintf(table->device, sizeof(table->device), "%s", g_device_name);
    for (unsigned p = 1; p <= table->npins; p++) {
        if (chip->output_used[p]) {
            table->role[p] = SIM_PIN_OUTPUT;
            table->outputs[table->noutputs++] = p;
        } else if (chip->pad[p]) {
            table->role[p] = SIM_PIN_INPUT;
            if (chip->input_used[p]) table->inputs[table->ninputs++] = p;
        }
    }
}

void jed95_clock_pins(uint8_t *pins)
{
    for (int i = 0; i < chip->n_mcs; i++) {
        const xmc_t *m = &chip->mc[i];
        if (!m->used) continue;
        int n = m->clock;
        while (n >= 2 && (chip->nodes[n].op == X_WIRE || chip->nodes[n].op == X_NOT ||
                          chip->nodes[n].op == X_HOLD))
            n = chip->nodes[n].a;
        if (n >= 2 && chip->nodes[n].op == X_PAD) pins[chip->nodes[n].a] = 1;
    }
}

/* -------------------------------------------------------------------------
 * Sequential model for jedcompare: the decoded graph, retained after the
 * compiler phase releases its allocations.
 * ------------------------------------------------------------------------- */
typedef struct {
    xdevice_t device;
    sim_truth_t pins;
    sim_seq_view_t view;
    unsigned *positions;
    uint8_t powerup[X_MAX_MCS];
} xseq_t;

static const sim_seq_ops_t xseq_ops;

sim_seq_model_t *jed95_seq_copy(char *error, size_t size)
{
    xseq_t *model = calloc(1, sizeof(*model));
    if (!model) {
        snprintf(error, size, "out of memory for sequential model");
        return NULL;
    }
    model->device = *chip;
    size_t bytes = (size_t)chip->nnodes * sizeof(*chip->nodes);
    model->device.nodes = malloc(bytes);
    size_t n = chip->slots;
    int *vectors = malloc(pin_bytes(n));
    model->positions = calloc(n, 2*sizeof(unsigned) + 1);
    if (!model->device.nodes || !vectors || !model->positions) {
        free(vectors);
        free(model->positions);
        free(model->device.nodes);
        free(model);
        snprintf(error, size, "out of memory for sequential logic graph");
        return NULL;
    }
    memcpy(model->device.nodes, chip->nodes, bytes);
    model->device.fuses = NULL;
    memcpy(vectors, chip->pin_sym, pin_bytes(n));
    bind_vectors(&model->device, vectors);
    if (!jed95_wide()) jed95_truth_pins(&model->pins);
    else snprintf(model->pins.device, sizeof(model->pins.device), "%s", g_device_name);
    unsigned *inputs = model->positions, *outputs = inputs + n;
    uint8_t *role = (uint8_t *)(outputs + n);
    model->view = (sim_seq_view_t){model->pins.device, (unsigned)n-1, 0, 0, role, inputs, outputs};
    for (unsigned p = 1; p < n; p++) {
        if (chip->output_used[p]) {
            role[p] = SIM_PIN_OUTPUT;
            outputs[model->view.noutputs++] = p;
        } else if (chip->pad[p]) {
            role[p] = SIM_PIN_INPUT;
            if (chip->input_used[p]) inputs[model->view.ninputs++] = p;
        }
    }
    xdevice_t *saved = chip;
    chip = &model->device;
    jed95_powerup();
    for (int i = 0; i < chip->n_mcs; i++) model->powerup[i] = chip->mc[i].q;
    chip = saved;
    sim_seq_model_t *result = sim_seq_create_n(model, &xseq_ops, &model->view);
    if (result && chip->package->balls)
        for (unsigned p = 1; p < n; p++)
            sim_seq_set_ball(result, p, chip->package->pins[p-1].name);
    if (!result) {
        free(model->device.nodes);
        free(model->device.pin_sym);
        free(model->positions);
        free(model);
        snprintf(error, size, "out of memory for sequential model");
    }
    return result;
}

static const sim_truth_t *xseq_pins(const void *context)
{
    const xseq_t *model = context;
    return &model->pins;
}

static size_t xseq_size(const void *context)
{
    const xseq_t *model = context;
    size_t size = 1;  /* whether initial input settling has happened */
    for (int i = 0; i < model->device.n_mcs; i++)
        if (model->device.mc[i].used) size += 2;
    if (model->device.keeper)
        for (int p = 1; p <= model->device.package->n_pins; p++)
            if (model->device.pad[p]) size++;
    if (model->device.loops) size += (size_t)model->device.nholds;
    return size;
}

static void save_state(unsigned char *state, int initialized)
{
    *state++ = (unsigned char)initialized;
    for (int i = 0; i < chip->n_mcs; i++) {
        if (!chip->mc[i].used) continue;
        *state++ = chip->mc[i].q;
        *state++ = chip->mc[i].previous_clock;
    }
    if (chip->keeper)
        for (int p = 1; p <= chip->package->n_pins; p++)
            if (chip->pad[p]) *state++ = chip->keep[p];
    if (chip->loops)
        for (int i = 0; i < chip->nholds; i++) {
            const xnode_t *h = &chip->nodes[chip->holds[i]];
            *state++ = (unsigned char)(h->held | (h->oscillating ? 0x80 : 0));
        }
}

static void xseq_initial(void *context, unsigned char *state)
{
    xseq_t *model = context;
    xdevice_t *saved = chip;
    chip = &model->device;
    jed95_powerup();
    save_state(state, 0);
    chip = saved;
}

static int drive_level(int code)
{
    return code == SIM_SEQ_X ? LV_UNKNOWN :
           SIM_SEQ_UNDRIVEN_CODE(code) ? LV_HIGHZ :
           code ? LV_HIGH : LV_LOW;
}

static int xseq_step(void *context, const unsigned char *state,
                     unsigned char *next, const unsigned char *inputs,
                     unsigned flags, unsigned char *outputs,
                     unsigned char *status, char *error, size_t size)
{
    xseq_t *model = context;
    xdevice_t *saved = chip;
    int success = 0;
    chip = &model->device;
    uint8_t *pins = chip->levels, *nodes = chip->internal, *drive = chip->stimulus;
    state++;  /* initial settling: the same model either way */
    for (int i = 0; i < chip->n_mcs; i++) {
        if (!chip->mc[i].used) continue;
        chip->mc[i].q = *state++;
        chip->mc[i].previous_clock = *state++;
    }
    memset(drive, LV_HIGHZ, chip->slots);
    memset(chip->keep, LV_UNKNOWN, chip->slots);
    if (chip->keeper)
        for (int p = 1; p <= chip->package->n_pins; p++)
            if (chip->pad[p]) chip->keep[p] = *state++;
    if (chip->loops)
        for (int i = 0; i < chip->nholds; i++, state++) {
            xnode_t *h = &chip->nodes[chip->holds[i]];
            h->held = *state & 0x7f;
            h->oscillating = (*state & 0x80) != 0;
        }
    for (unsigned i = 0; i < model->view.ninputs; i++) {
        unsigned p = model->view.inputs[i];
        drive[p] = (uint8_t)drive_level(inputs[p]);
    }
    if (flags & SIM_SEQ_DRIVE_OUTPUTS)
        for (unsigned i = 0; i < model->view.noutputs; i++) {
            unsigned p = model->view.outputs[i];
            drive[p] = (uint8_t)drive_level(inputs[p]);
        }
    if (!transition(drive, 1, pins, nodes) || !transition(drive, 2, pins, nodes)) {
        snprintf(error, size, "register/control feedback did not settle");
        goto done;
    }
    if (chip->evaluation_failed) {
        snprintf(error, size, "combinational routing is too deep");
        goto done;
    }
    memset(outputs, 0, chip->slots);
    for (unsigned i = 0; i < model->view.noutputs; i++) {
        unsigned p = model->view.outputs[i];
        switch (pins[p]) {
        case LV_LOW: outputs[p] = '0'; break;
        case LV_HIGH: outputs[p] = '1'; break;
        case LV_HIGHZ: outputs[p] = 'Z'; break;
        default: outputs[p] = 'X'; break;
        }
        if (chip->unstable[p]) status[p] |= SIM_SEQ_UNSTABLE;
    }
    save_state(next, 1);
    success = 1;
done:
    chip = saved;
    return success;
}

static void xseq_free(void *context)
{
    xseq_t *model = context;
    if (model) {
        free(model->device.nodes);
        free(model->device.pin_sym);
        free(model->positions);
        free(model);
    }
}

static unsigned xseq_storage_count(const void *context)
{
    const xseq_t *model = context;
    unsigned count = 0;
    for (int i = 0; i < model->device.n_mcs; i++) count += model->device.mc[i].used != 0;
    return count;
}

static int xseq_storage(const void *context, unsigned index, char *name,
                        size_t size, unsigned char *powerup)
{
    const xseq_t *model = context;
    for (int i = 0; i < model->device.n_mcs; i++) {
        if (!model->device.mc[i].used || index--) continue;
        snprintf(name, size, "FB%d_%d", i / XC95_MCS + 1, i % XC95_MCS + 1);
        int level = model->powerup[i];
        *powerup = level == LV_LOW ? '0' : level == LV_HIGH ? '1' : 'X';
        return 1;
    }
    return 0;
}

static int xseq_set_storage(void *context, unsigned char *state, unsigned index, int value)
{
    const xseq_t *model = context;
    if (index >= xseq_storage_count(model)) return 0;
    state[1 + 2 * index] = (unsigned char)(value == SIM_SEQ_X ? LV_UNKNOWN :
                                           value ? LV_HIGH : LV_LOW);
    return 1;
}

static int xseq_storage_value(const void *context, const unsigned char *state, unsigned index)
{
    const xseq_t *model = context;
    if (index >= xseq_storage_count(model)) return 0;
    int level = state[1 + 2 * index];
    return level == LV_LOW ? '0' : level == LV_HIGH ? '1' : 'X';
}

/* Every byte after the first holds a level (a loop's level with its
 * oscillation flag in bit 7). */
static int xseq_unknown(const void *context, const unsigned char *state, unsigned char *unknown)
{
    size_t n = xseq_size(context);
    int count = 0;
    unknown[0] = 0;
    for (size_t i = 1; i < n; i++) {
        unknown[i] = (state[i] & 0x7f) == LV_UNKNOWN;
        count += unknown[i];
    }
    return count;
}

/* The layout of save_state(). */
static int xseq_keepers(const void *context, unsigned *pin)
{
    const xseq_t *model = context;
    const xdevice_t *d = &model->device;
    size_t at = 1;
    int count = 0;
    memset(pin, 0, xseq_size(context) * sizeof(*pin));
    for (int i = 0; i < d->n_mcs; i++)
        if (d->mc[i].used) at += 2;
    if (d->keeper)
        for (int p = 1; p <= d->package->n_pins; p++)
            if (d->pad[p]) {
                pin[at++] = (unsigned)p;
                count++;
            }
    return count;
}

static const sim_seq_ops_t xseq_ops = {
    xseq_pins, xseq_size, xseq_initial, xseq_step, xseq_free,
    xseq_storage_count, xseq_storage, xseq_set_storage, xseq_storage_value, xseq_unknown,
    xseq_keepers
};

/* -------------------------------------------------------------------------
 * Equations: the graph read back as sums of products. A macrocell is
 * named after its pin when the pin is an output, else FBn_m (a buried
 * node); a register's Q and a combinational macrocell output are
 * literals, and a pin read through its pad is .io.
 * ------------------------------------------------------------------------- */
enum { EQ95_PRODUCTS = 4096 };
enum { LEAF_NONE, LEAF_Q, LEAF_OUT };

typedef struct {
    unsigned n;
    sim_eq_literal_t *l;
} xprod_t;

typedef struct {
    xprod_t *p;
    unsigned n;
} xsop_t;

typedef struct {
    sim_equations_t *e;
    uint8_t *leaf;
    int *leaf_mc;
    uint8_t need_q[X_MAX_MCS], need_out[X_MAX_MCS];
    uint8_t done_q[X_MAX_MCS], done_out[X_MAX_MCS];
    int overflow;
} xwalk_t;

static void sop_free(xsop_t *s)
{
    for (unsigned i = 0; i < s->n; i++) free(s->p[i].l);
    free(s->p);
    s->p = NULL;
    s->n = 0;
}

static void sop_push(xwalk_t *w, xsop_t *s, const sim_eq_literal_t *l, unsigned n)
{
    if (s->n >= EQ95_PRODUCTS) {
        w->overflow = 1;
        return;
    }
    if (!s->p || !(s->n & (s->n - 1))) {
        xprod_t *grown = realloc(s->p, (size_t)(s->n ? s->n * 2 : 1) * sizeof(*grown));
        if (!grown) fatal_error(ERR_OUT_OF_MEMORY, "equations");
        s->p = grown;
    }
    xprod_t *p = &s->p[s->n++];
    p->n = n;
    p->l = malloc((n ? n : 1) * sizeof(*p->l));
    if (!p->l) fatal_error(ERR_OUT_OF_MEMORY, "equations");
    if (n) memcpy(p->l, l, n * sizeof(*l));
}

static xsop_t sop_constant(xwalk_t *w, int one)
{
    xsop_t r = {NULL, 0};
    if (one) sop_push(w, &r, NULL, 0);
    return r;
}

static xsop_t sop_or(xsop_t a, xsop_t b, xwalk_t *w)
{
    for (unsigned i = 0; i < b.n; i++) sop_push(w, &a, b.p[i].l, b.p[i].n);
    sop_free(&b);
    return a;
}

static xsop_t sop_and(xsop_t a, xsop_t b, xwalk_t *w)
{
    xsop_t r = {NULL, 0};
    sim_eq_literal_t *buffer = NULL;
    size_t capacity = 0;
    for (unsigned i = 0; i < a.n && !w->overflow; i++) {
        for (unsigned j = 0; j < b.n && !w->overflow; j++) {
            const xprod_t *x = &a.p[i], *y = &b.p[j];
            unsigned n = 0;
            int contradiction = 0;
            if (capacity < x->n + y->n + 1) {
                capacity = (x->n + y->n + 1) * 2;
                buffer = realloc(buffer, capacity * sizeof(*buffer));
                if (!buffer) fatal_error(ERR_OUT_OF_MEMORY, "equations");
            }
            for (unsigned k = 0; k < x->n; k++) buffer[n++] = x->l[k];
            for (unsigned k = 0; k < y->n && !contradiction; k++) {
                int seen = 0;
                for (unsigned m = 0; m < x->n; m++) {
                    if (x->l[m].signal != y->l[k].signal) continue;
                    if (x->l[m].negated != y->l[k].negated) contradiction = 1;
                    seen = 1;
                }
                if (!seen) buffer[n++] = y->l[k];
            }
            if (!contradiction) sop_push(w, &r, buffer, n);
        }
    }
    free(buffer);
    sop_free(&a);
    sop_free(&b);
    return r;
}

static void pin_name(int pin, char *name, size_t size, int *low, int *named)
{
    int sym = chip->pin_sym[pin];
    *low = 0;
    const char *label = jedec_pin_name((unsigned)pin, low);
    *named = label != NULL;
    if (!*named) *low = 0;
    if (label && sym < 0) snprintf(name, size, "%s", label);
    else if (sym >= 0) snprintf(name, size, "%s", g_syms[sym].name);
    else snprintf(name, size, "P%d", pin);
}

/* A registered output without a .pld name whose register powers up 1 is
 * described as active low: as the complement of a register that powers
 * up 0, as a design's registers do. */
static int registered_low(int pin, int low, int named)
{
    if (named || chip->pin_mc[pin] < 0) return low;
    const xmc_t *m = &chip->mc[chip->pin_mc[pin]];
    if (!m->comb && m->init) return 1;
    return low;
}

static unsigned mc_signal(xwalk_t *w, int mc)
{
    const xmc_t *m = &chip->mc[mc];
    char name[40];
    int low, named;
    if (m->pin && chip->output_used[m->pin] && !m->iob_gnd) {
        pin_name(m->pin, name, sizeof(name), &low, &named);
        low = registered_low(m->pin, low, named);
        return eq_signal(w->e, name, "", (unsigned)m->pin, SIM_EQ_OUTPUT, low, named);
    }
    snprintf(name, sizeof(name), "FB%d_%d", m->fb + 1, m->mc + 1);
    return eq_signal(w->e, name, "", 0, SIM_EQ_NODE, 0, 0);
}

static unsigned pad_signal(xwalk_t *w, int pin)
{
    char name[40];
    int low, named;
    pin_name(pin, name, sizeof(name), &low, &named);
    if (chip->output_used[pin]) {
        /* The pad of an output pin: the pin read back. */
        if (!chip->mc[chip->pin_mc[pin]].iob_gnd) {
            mc_signal(w, chip->pin_mc[pin]);
            low = registered_low(pin, low, named);
        }
        return eq_signal(w->e, name, "io", (unsigned)pin, SIM_EQ_OUTPUT, low, named);
    }
    return eq_signal(w->e, name, "", (unsigned)pin, SIM_EQ_INPUT, low, named);
}

/* The register of a macrocell with a combinational output has no CUPL
 * name of its own. */
static unsigned q_signal(xwalk_t *w, int mc)
{
    const xmc_t *m = &chip->mc[mc];
    if (m->pin && chip->output_used[m->pin] && m->comb) {
        char name[40];
        snprintf(name, sizeof(name), "FB%d_%dQ", m->fb + 1, m->mc + 1);
        eq_note(w->e, "A register behind a combinational output is shown as node FBn_mQ.");
        return eq_signal(w->e, name, "", 0, SIM_EQ_NODE, 0, 0);
    }
    return mc_signal(w, mc);
}

static xsop_t sop_literal(xwalk_t *w, unsigned signal, int negated)
{
    xsop_t r = {NULL, 0};
    sim_eq_literal_t l;
    l.signal = signal;
    l.negated = (unsigned char)((negated != 0) ^ w->e->signals[signal].low);
    sop_push(w, &r, &l, 1);
    return r;
}

static xsop_t expand(xwalk_t *w, int id, int negated, int depth)
{
    const xnode_t *n = &chip->nodes[id];
    xsop_t none = {NULL, 0};
    if (depth > X_MAX_DEPTH) bad_family("combinational routing is too deep");
    if (w->overflow) return none;
    int mc = w->leaf_mc[id];
    switch (w->leaf[id]) {
    case LEAF_Q:
        w->need_q[mc] = 1;
        return sop_literal(w, q_signal(w, mc), negated);
    case LEAF_OUT:
        if (!chip->mc[mc].comb) {
            w->need_q[mc] = 1;
            return sop_literal(w, q_signal(w, mc), negated);
        }
        w->need_out[mc] = 1;
        return sop_literal(w, mc_signal(w, mc), negated);
    default: break;
    }
    switch (n->op) {
    case X_CONST: return sop_constant(w, (n->a == LV_HIGH) ^ (negated != 0));
    case X_WIRE:
    case X_HOLD: return expand(w, n->a, negated, depth + 1);
    case X_NOT: return expand(w, n->a, !negated, depth + 1);
    case X_PAD: return sop_literal(w, pad_signal(w, n->a), negated);
    case X_STATE:
        w->need_q[n->a] = 1;
        return sop_literal(w, q_signal(w, n->a), negated);
    case X_AND:
    case X_OR:
        if ((n->op == X_AND) != (negated != 0))
            return sop_and(expand(w, n->a, negated, depth + 1),
                           expand(w, n->b, negated, depth + 1), w);
        return sop_or(expand(w, n->a, negated, depth + 1),
                      expand(w, n->b, negated, depth + 1), w);
    case X_XOR: {
        xsop_t x = sop_and(expand(w, n->a, 0, depth + 1),
                           expand(w, n->b, !negated, depth + 1), w);
        xsop_t y = sop_and(expand(w, n->a, 1, depth + 1),
                           expand(w, n->b, negated, depth + 1), w);
        return sop_or(x, y, w);
    }
    default:
        bad_family("logic graph has an invalid node");
        return none;
    }
}

static void add_sop(xwalk_t *w, unsigned index, int group, xsop_t s)
{
    for (unsigned i = 0; i < s.n; i++)
        eq_add_term(w->e, &w->e->equations[index], group, s.p[i].l, s.p[i].n, 0);
    sop_free(&s);
}

/* lhs.ext = node; an XOR at the top stays two groups. For the value of
 * a macrocell (main) an inversion at the top moves to the left and the
 * polarity of the pin applies; controls keep theirs on the right. */
static void equation(xwalk_t *w, unsigned signal, const char *ext, int id, int main)
{
    unsigned index = w->e->nequations;
    int negated = 0;
    eq_equation(w->e, signal, ext);
    w->overflow = 0;
    while (w->leaf[id] == LEAF_NONE &&
           (chip->nodes[id].op == X_WIRE || chip->nodes[id].op == X_HOLD ||
            (main && chip->nodes[id].op == X_NOT))) {
        negated ^= chip->nodes[id].op == X_NOT;
        id = chip->nodes[id].a;
    }
    /* An active-low signal is the complement of its register: its D input
     * is complemented with it, but it toggles when the register does. */
    int complement = main && strcmp(ext, "t") && w->e->signals[signal].low;
    w->e->equations[index].negated = (unsigned char)(negated ^ complement);
    if (w->leaf[id] == LEAF_NONE && chip->nodes[id].op == X_XOR) {
        int a = chip->nodes[id].a, b = chip->nodes[id].b;
        w->e->equations[index].ngroups = 2;
        add_sop(w, index, 0, expand(w, a, 0, 0));
        add_sop(w, index, 1, expand(w, b, 0, 0));
    } else {
        add_sop(w, index, 0, expand(w, id, 0, 0));
    }
    if (w->overflow) w->e->equations[index].truncated = 1;
}

static int constant_node(int id, int value)
{
    while (chip->nodes[id].op == X_WIRE || chip->nodes[id].op == X_HOLD) id = chip->nodes[id].a;
    return id == value;
}

static void storage_equations(xwalk_t *w, int mc)
{
    const xmc_t *m = &chip->mc[mc];
    unsigned q = q_signal(w, mc);
    equation(w, q, m->toggle ? "t" : "d", m->data, 1);
    equation(w, q, "ck", m->clock, 0);
    if (!constant_node(m->enable, 1)) equation(w, q, "ce", m->enable, 0);
    /* The reset of an active-low register sets the signal: its preset. */
    int low = w->e->signals[q].low;
    if (!constant_node(m->clear, 0)) equation(w, q, low ? "ap" : "ar", m->clear, 0);
    if (!constant_node(m->preset, 0)) equation(w, q, low ? "ar" : "ap", m->preset, 0);
}

void jed95_equations(sim_equations_t *e)
{
    xwalk_t *w = alloc_tracked(sizeof(*w), "equations");
    memset(w, 0, sizeof(*w));
    w->e = e;
    w->leaf = alloc_tracked((size_t)chip->nnodes, "equations");
    w->leaf_mc = alloc_tracked((size_t)chip->nnodes * sizeof(int), "equations");
    memset(w->leaf, LEAF_NONE, (size_t)chip->nnodes);
    for (int i = 0; i < chip->n_mcs; i++) {
        const xmc_t *m = &chip->mc[i];
        w->leaf[m->state] = LEAF_Q;
        w->leaf[m->out] = LEAF_OUT;
        w->leaf_mc[m->state] = w->leaf_mc[m->out] = i;
    }
    e->npins = (unsigned)chip->package->n_pins;
    snprintf(e->device, sizeof(e->device), "%s", g_device_name);
    for (int p = 1; p <= chip->package->n_pins; p++)
        if (chip->input_used[p] && !chip->output_used[p]) pad_signal(w, p);
    for (int i = 0; i < chip->n_mcs; i++) {
        const xmc_t *m = &chip->mc[i];
        if (!m->pin || !chip->output_used[m->pin]) continue;
        if (m->iob_gnd) {
            unsigned y = pad_signal(w, m->pin);
            unsigned index = e->nequations;
            eq_equation(e, y, "");
            add_sop(w, index, 0, sop_constant(w, 0));
            eq_note(e, "A programmed-ground pin is shown as an output of 0.");
            continue;
        }
        unsigned y = mc_signal(w, i);
        if (!m->comb) {
            w->need_q[i] = 1;
            e->signals[y].role = SIM_EQ_REGISTERED;
        } else {
            equation(w, y, "", m->xor_out, 1);
            w->done_out[i] = 1;
        }
        if (!constant_node(m->oe, 1)) equation(w, y, "oe", m->oe, 0);
    }
    for (int changed = 1; changed;) {
        changed = 0;
        for (int i = 0; i < chip->n_mcs; i++) {
            const xmc_t *m = &chip->mc[i];
            if (w->need_q[i] && !w->done_q[i]) {
                w->done_q[i] = changed = 1;
                storage_equations(w, i);
            }
            if (w->need_out[i] && !w->done_out[i]) {
                w->done_out[i] = changed = 1;
                equation(w, mc_signal(w, i), "", m->xor_out, 1);
            }
        }
    }
}

/* The device options of the map: user code, protection, termination
 * and the slew rate and power mode of each output pin. */
void jed95_options(sim_options_t *o)
{
    const Xc95FamilyDesc *f = family();
    const Xc95Device *d = chip->device;
    int read = 0, write = 0;
    snprintf(o->family, sizeof(o->family), "%s", f->name);
    for (int fb = 0; fb < d->n_fbs; fb++) {
        if (xc95_field_bits(chip->fuses, d, &f->block.read_prot, fb, -1)) read = 1;
        if (f->block.read_prot_b.n_bits && xc95_field_bits(chip->fuses, d, &f->block.read_prot_b, fb, -1))
            read = 1;
        if (xc95_field_bits(chip->fuses, d, &f->block.write_prot, fb, -1)) write = 1;
    }
    sim_option_add(o, "read-protection", "%s", read ? "on" : "off");
    sim_option_add(o, "write-protection", "%s", write ? "on" : "off");
    sim_option_add(o, "user-code", "0x%08X",
                   (unsigned)xc95_field_bits(chip->fuses, d, &f->global.usercode, 0, -1));
    if (f->global.term_mode.n_bits) sim_option_add(o, "termination", "%s", chip->keeper ? "keeper" : "float");
    for (int pin = 1; pin <= chip->package->n_pins; pin++) {
        if (chip->pin_mc[pin] < 0 || !chip->output_used[pin]) continue;
        const xmc_t *m = &chip->mc[chip->pin_mc[pin]];
        char key[40];
        int slew = xc95_field_value(chip->fuses, d, &f->mc.iob_slew, m->fb, m->mc);
        snprintf(key, sizeof(key), "pin %d slew", pin);
        sim_option_add(o, key, "%s", slew == XC95_V_SLOW ? "slow" : "fast");
        snprintf(key, sizeof(key), "pin %d power", pin);
        sim_option_add(o, key, "%s",
                       xc95_field_bits(chip->fuses, d, &f->mc.sum_hp, m->fb, m->mc) ? "standard" : "low");
    }
}

/* Export the live gates before the diagnostic equation walker expands
 * them into products. Unused configuration bits do not create logic. */
void jed95_graph(graph_t *g)
{
    static const enum gate kind[] = {
        [X_CONST] = G_CONST, [X_WIRE] = G_WIRE, [X_NOT] = G_NOT,
        [X_AND] = G_AND, [X_OR] = G_OR, [X_XOR] = G_XOR,
        [X_PAD] = G_PAD, [X_STATE] = G_STATE, [X_HOLD] = G_WIRE
    };
    if (chip->loops) bad("portable export cannot represent a combinational hold loop");

    int count = chip->n_mcs;
    graph_init(g, g_device_name, chip->nnodes, chip->package->n_pins, count);
    for (int i = 2; i < chip->nnodes; i++) {
        const xnode_t *n = &chip->nodes[i];
        if (!n->used) continue;
        if (n->op == X_INVALID) bad("invalid live logic source");
        g->nets[i] = (net_t){kind[n->op], (unsigned)n->a, (unsigned)n->b};
    }
    for (unsigned pin = 1; pin <= g->npins; pin++) {
        if (!chip->input_used[pin] && !chip->output_used[pin]) continue;
        int low = 0;
        const char *label = jedec_pin_name(pin, &low);
        if (chip->package->balls)
            snprintf(g->pins[pin].ball, sizeof(g->pins[pin].ball), "%s", chip->package->pins[pin-1].name);
        g->pins[pin].named = label != NULL;
        g->pins[pin].label_low = low;
        graph_pin(g, pin, label, chip->input_used[pin], chip->output_used[pin]);
        pad_t *p = &g->pins[pin];
        p->termination = chip->keeper;
        if (!p->output) continue;
        const xmc_t *m = &chip->mc[chip->pin_mc[pin]];
        p->drive = m->iob_gnd ? 0 : m->out;
        p->enable = m->iob_gnd ? 1 : m->oe;
        snprintf(p->cell, sizeof(p->cell), "FB%d_%d", m->fb + 1, m->mc + 1);
    }
    /* The supply and unconnected pins of the package table. */
    static const char *const supply[] = {
        [XC95_PAD_GND] = "GND", [XC95_PAD_VCCINT] = "VCCINT", [XC95_PAD_VCCIO] = "VCCIO"
    };
    for (unsigned pin = 1; pin <= g->npins; pin++) {
        const Xc95Pin *x = &chip->package->pins[pin - 1];
        pad_t *p = &g->pins[pin];
        if (p->input || p->output) continue;
        if (x->kind == XC95_PAD_NC) p->nc = 1;
        else if (x->kind < sizeof(supply) / sizeof(*supply) && supply[x->kind]) p->power = supply[x->kind];
        else continue;
        if (chip->package->balls) snprintf(p->ball, sizeof(p->ball), "%s", x->name);
    }
    g->package_known = 1;
    for (int i = 0; i < count; i++) {
        const xmc_t *m = &chip->mc[i];
        if (!m->used) continue;
        g->regs[i] = (storage_t){
            .q = m->state, .data = m->data, .clock = m->clock, .enable = m->enable,
            .clear = m->clear, .preset = m->preset, .toggle = m->toggle,
            .init = m->init, .reset_first = 1
        };
        snprintf(g->regs[i].cell, sizeof(g->regs[i].cell), "FB%d_%d", m->fb + 1, m->mc + 1);
    }
}
