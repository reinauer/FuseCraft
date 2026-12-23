/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Decode ispMACH 4000 fuse maps. The device tables (src/lc4k) give the
 * position of every fuse, the sources of the GLB input multiplexers and
 * the pins of each package; the logic is rebuilt from the fuses into a
 * graph of gates and storage elements that is simulated, read back as
 * equations and compared like the XC9500 maps (jed95.c).
 *
 * A GLB: 36 inputs, each selecting a macrocell feedback, a pad, a clock
 * or a dedicated input pin; 83 product terms over them, five per
 * macrocell and three shared ones (initialisation, clock and output
 * enable of the block). The logic terms of macrocell n form its cluster;
 * the cluster goes to the allocator of macrocell n-2, n-1, n or n+1 (none
 * past the ends of the block). An allocator ORs the clusters it gets and,
 * with SuperWIDE steering, the output of the allocator four below; it
 * feeds its macrocell or the allocator four above (around the block). A
 * term that serves a macrocell control is not a logic term: term 0 as the
 * XOR input, 1 as the clock, 2 as clock enable or asynchronous
 * initialisation, 3 as initialisation, 4 as output enable.
 *
 * The macrocell XORs the allocator output with term 0 and may invert it;
 * the result, or the pad of its I/O cell (input register), is the D or T
 * input of a flip-flop or the input of a latch (transparent while its
 * clock is high), or the combinational output. The register powers up in
 * its initialisation state; the initialisation term forces that state,
 * term 2 the other one. The feedback into the GLB inputs is the
 * combinational output or the register.
 *
 * An I/O cell takes macrocell (b + k) % 16 of its block through the
 * output routing pool, b being its own macrocell n except on the 160-I/O
 * LC4256 (Lc4kDie.orp_base), macrocell n directly or the 5-term cluster of
 * macrocell n (true or inverted, not on the ZE); its output enable is a
 * global one, term 4 of the routed macrocell, on or off. The global
 * output enables are pins or lines of the OE bus, which the shared output
 * enable terms of the blocks drive. On the ZE an input can be held while
 * the block input enable (the shared output enable term of a block) is
 * low: a latch transparent while it is high.
 *
 * A setting the decoder cannot represent (an OE bus line that no block or
 * several blocks drive, a routed output enable whose term is not one, the
 * ZE oscillator and timer outputs, a GLB input that selects nothing) is
 * an invalid node: reported only when the outputs read it.
 *
 * Combinational feedback (a latch built from gates) is evaluated as in
 * jed95.c: every source of the GLB inputs and the global output enables
 * reads its value through a hold, and the logic is evaluated again until
 * no hold changes.
 */
#include "sim.h"
#include "seq.h"
#include "equations.h"
#include "export/graph.h"
#include <ctype.h>
#include "../lc4k/lc4k_dev.h"

enum { X_MAX_NODES = 400000, X_MAX_DEPTH = 4096, X_MAX_EVENTS = 256, X_PINS = 256,
       X_MAX_REGS = 2 * LC4K_MAX_CELLS + LC4K_MAX_INPUTS,
       X_MAX_HOLDS = LC4K_MAX_GLBS * LC4K_GIS + 8 };
enum { X_CONST, X_WIRE, X_NOT, X_AND, X_OR, X_XOR, X_PAD, X_STATE, X_INVALID, X_HOLD };
/* What an invalid node stands for (b of the node), for the message. */
enum { BAD_SOURCE = 1, BAD_PAD, BAD_SETTING, BAD_BUS, BAD_OE, BAD_OSC };
/* ZE: the positions after the package pins */
enum { X_OSCOUT, X_TIMEROUT, X_DYNOSCDIS, X_TIMERRES, X_OSC_POSITIONS };
static const char *const osc_names[X_OSC_POSITIONS] = {"OSCOUT", "TIMEROUT", "DYNOSCDIS", "TIMERRES"};
/* termination of a pad */
enum { TERM_NONE, TERM_KEEPER, TERM_UP, TERM_DOWN };

typedef struct {
    int op, a, b;
    uint8_t value, color, used;
    uint8_t held, oscillating, unstable;
} xnode_t;

/* A storage element: a macrocell register or (ZE) an input hold latch. */
typedef struct {
    uint8_t q, init, previous_clock, used, toggle, latch;
    int cell;                   /* the macrocell, or -1 */
    int pin;                    /* an input hold latch: its pin */
    int state, data, clock, enable, clear, preset;
} xreg_t;

typedef struct {
    uint8_t comb;
    int pt[5], cluster, sum, xor_out, out, fb, pt4oe;
} xmc_t;

typedef struct {
    int out, oe, source;        /* source: the macrocell routed as it is, else -1 */
    uint8_t drain, active;
} xio_t;

typedef struct {
    const Lc4kDevice *device;
    const Lc4kDie *die;
    const Lc4kPackage *package;
    const uint8_t *fuses;
    int n_cells, n_regs, sequential, evaluation_failed, nnodes;
    size_t slots;
    int *pin_sym, *pin_cell, *pad, *read;
    uint8_t *input_used, *output_used, *drive, *keep, *unstable;
    uint8_t *levels, *internal, *stimulus, *termination;
    int gi[LC4K_MAX_GLBS][LC4K_GIS];
    int bclk[LC4K_MAX_GLBS][4], goe[4];
    int cell_pin[LC4K_MAX_CELLS], input_pin[LC4K_MAX_INPUTS];
    int mc_pin[LC4K_MAX_CELLS]; /* the output pin named after the macrocell */
    int loops, nholds, holds[X_MAX_HOLDS];
    /* ZE: the oscillator and timer, at the positions after the package
     * pins (osc_base + 1 + X_OSCOUT ...); osc_base is 0 without them.
     * osc_in: the macrocell outputs that drive DYNOSCDIS and TIMERRES. */
    int osc_base, osc_in[2];
    unsigned long osc_divider;
    xmc_t mc[LC4K_MAX_CELLS];
    xio_t io[LC4K_MAX_CELLS];
    xreg_t reg[X_MAX_REGS];
    xnode_t *nodes;
} xdevice_t;

static xdevice_t *chip;
/* The equations leave open drain to the pad (a project carries it as
 * the I/O type), instead of OE = OE & !output. */
static int g_native_drain;

void jed4k_native_drain(int on) { g_native_drain = on; }

/* jed4k_graph() keeps the oscillator, as pins after the package. */
static int g_graph_oscillator;

void jed4k_graph_oscillator(int on) { g_graph_oscillator = on; }

/* jed4k_graph() keeps combinational hold loops, as loops of the graph. */
static int g_graph_loops;

void jed4k_graph_loops(int on) { g_graph_loops = on; }

static size_t pin_bytes(size_t slots)
{
    return slots * (4 * sizeof(int) + 9);
}

static void bind_vectors(xdevice_t *x, int *base)
{
    size_t n = x->slots;
    x->pin_sym = base;
    x->pin_cell = base + n;
    x->pad = base + 2*n;
    x->read = base + 3*n;
    x->input_used = (uint8_t *)(base + 4*n);
    x->output_used = x->input_used + n;
    x->drive = x->output_used + n;
    x->keep = x->drive + n;
    x->unstable = x->keep + n;
    x->levels = x->unstable + n;
    x->internal = x->levels + n;
    x->stimulus = x->internal + n;
    x->termination = x->stimulus + n;
}

int jed4k_wide(void)
{
    return chip && chip->slots > SIM_TRUTH_PINS;
}

int jed4k_active(void) { return chip != NULL; }
void jed4k_reset(void) { chip = NULL; }

static void bad(const char *detail)
{
    fatal_error(ERR_JEDEC_DEVICE, detail);
}

static void bad_family(const char *detail)
{
    char text[200];
    snprintf(text, sizeof(text), "LC4000 %s", detail);
    bad(text);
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

static int mcv(int field, int cell) { return lc4k_mc_value(chip->fuses, chip->die, field, cell); }
static int iov(int field, int cell) { return lc4k_io_value(chip->fuses, chip->die, field, cell); }
static int glbv(int field, int glb) { return lc4k_glb_value(chip->fuses, chip->die, field, glb); }
static int globalv(int field) { return lc4k_global_value(chip->fuses, chip->die, field); }

static int selector(int value, unsigned choices)
{
    if (value < 0 || (unsigned)value >= choices)
        bad_family("configuration field is missing or out of range");
    return value;
}

static int termination(int raw)
{
    static const uint8_t term[] = {
        [LC4K_PULL_PULLUP] = TERM_UP, [LC4K_PULL_PULLDOWN] = TERM_DOWN,
        [LC4K_PULL_KEEPER] = TERM_KEEPER, [LC4K_PULL_FLOAT] = TERM_NONE
    };
    unsigned pull = chip->die->pull[selector(raw, sizeof(chip->die->pull))];
    return term[selector((int)pull, sizeof(term))];
}

/* Macrocell names: "A_M3" (equations), as in the cell names of the
 * device's documentation. */
static void mc_name(int cell, char *out, size_t size)
{
    int glb = cell / LC4K_MCS;
    snprintf(out, size, "%c%s_M%d", 'A' + glb % 16, glb >= 16 ? "X" : "", cell % LC4K_MCS);
}

static int new_reg(int cell, int pin)
{
    if (chip->n_regs == X_MAX_REGS) bad_family("logic graph is too large");
    int r = chip->n_regs++;
    xreg_t *g = &chip->reg[r];
    g->cell = cell;
    g->pin = pin;
    g->state = node(X_STATE, r, 0);
    return r;
}

/* ZE: the input hold of a pin, if it is on: a latch that is
 * transparent while the input enable of its block is high. */
static int guarded(int pin, int value, int on, int glb)
{
    if (!on) return value;
    int r = new_reg(-1, pin);
    xreg_t *g = &chip->reg[r];
    g->latch = 1;
    g->init = LV_UNKNOWN;
    g->data = value;
    g->clock = -glb - 1;        /* resolved once the shared terms exist */
    g->enable = 1;
    g->clear = g->preset = 0;
    return g->state;
}

/* The value a pad gives the logic. */
static int pad_read(int pin)
{
    return pin ? chip->read[pin] : 0;
}

static int cell_pad(int cell)
{
    int p = chip->cell_pin[cell];
    return p ? pad_read(p) : invalid(BAD_PAD, cell);
}

static int input_pad(int input)
{
    int p = chip->input_pin[input];
    return p ? pad_read(p) : invalid(BAD_PAD, LC4K_MAX_CELLS + input);
}

static int source_node(int src, int glb, int gi)
{
    if (src < 0 || src == LC4K_SRC_NONE) return invalid(BAD_SOURCE, glb * 64 + gi);
    int n = src & ~LC4K_SRC_KIND;
    switch (src & LC4K_SRC_KIND) {
    case LC4K_SRC_MC: return hold(chip->mc[n].fb);
    case LC4K_SRC_IO: return hold(cell_pad(n));
    case LC4K_SRC_CLK: return input_pad(n);
    case LC4K_SRC_IN: return input_pad(4 + n);
    default: return invalid(BAD_SOURCE, glb * 64 + gi);
    }
}

static int product(int glb, int pt)
{
    int result = 1;
    for (int gi = 0; gi < LC4K_GIS; gi++) {
        int t = !chip->fuses[lc4k_pt_fuse(chip->die, glb, pt, gi, 0)];
        int c = !chip->fuses[lc4k_pt_fuse(chip->die, glb, pt, gi, 1)];
        if (t && c) return 0;
        if (t) result = gate(X_AND, result, chip->gi[glb][gi]);
        if (c) result = gate(X_AND, result, invert(chip->gi[glb][gi]));
    }
    return result;
}

/* the block clocks of a GLB from the clock pins and the polarity fields */
static void block_clocks(int glb)
{
    int clk[4];
    for (int i = 0; i < 4; i++) clk[i] = input_pad(i);
    for (int pair = 0; pair < 2; pair++) {
        int a = clk[2 * pair], b = clk[2 * pair + 1];
        int v = glbv(pair ? LC4K_GF_BCLK23 : LC4K_GF_BCLK01, glb);
        int *out = chip->bclk[glb] + 2 * pair;
        /* each block clock: its pin, or the other pin inverted */
        out[0] = v & 1 ? a : invert(b);
        out[1] = v & 2 ? b : invert(a);
    }
}

/* Clusters, steering and SuperWIDE of one GLB: the allocator output of
 * each macrocell. */
static void allocators(int glb, int *sum)
{
    int direct[LC4K_MCS], wide[LC4K_MCS];
    for (int n = 0; n < LC4K_MCS; n++) direct[n] = 0;
    for (int n = 0; n < LC4K_MCS; n++) {
        int cell = glb * LC4K_MCS + n;
        static const int offset[4] = { -2, 0, 1, -1 };
        int target = n + offset[selector(mcv(LC4K_MF_CLUSTER, cell), 4)];
        if (target >= 0 && target < LC4K_MCS)
            direct[target] = gate(X_OR, direct[target], chip->mc[cell].cluster);
        wide[n] = mcv(LC4K_MF_WIDE, glb * LC4K_MCS + n) == 0;
    }
    for (int n = 0; n < LC4K_MCS; n++) {
        /* the allocators that pass their output on to n, four apart; a
         * ring of four that all pass on feeds none */
        int total = direct[n], k = n;
        for (int step = 0; step < 3; step++) {
            k = (k + LC4K_MCS - 4) % LC4K_MCS;
            if (!wide[k]) break;
            total = gate(X_OR, total, direct[k]);
        }
        sum[n] = wide[n] ? 0 : total;
    }
}

static void macrocells(int glb)
{
    const Lc4kDie *die = chip->die;
    int shared_init = product(glb, LC4K_PT_INIT), shared_clock = product(glb, LC4K_PT_CLOCK);
    if (!glbv(LC4K_GF_CLK_POL, glb)) shared_clock = invert(shared_clock);
    if (!glbv(LC4K_GF_INIT_POL, glb)) shared_init = invert(shared_init);
    for (int n = 0; n < LC4K_MCS; n++) {
        int cell = glb * LC4K_MCS + n;
        xmc_t *m = &chip->mc[cell];
        for (int k = 0; k < 5; k++) m->pt[k] = product(glb, 5 * n + k);
        int clock_src = mcv(LC4K_MF_CLOCK, cell), ce_src = mcv(LC4K_MF_CE, cell);
        int xor_pt0 = mcv(LC4K_MF_PT0_XOR, cell) == 0;
        int async = mcv(LC4K_MF_ASYNC, cell) == 0;
        int init_pt3 = mcv(LC4K_MF_INIT_SOURCE, cell) == 0;
        int oe_pt4 = mcv(LC4K_MF_PT4_OE, cell) == 0;
        int control[5] = { xor_pt0, clock_src == 4 || clock_src == 5,
                           ce_src <= 1 || async, init_pt3, oe_pt4 };
        int cluster = 0;
        for (int k = 0; k < 5; k++)
            if (!control[k]) cluster = gate(X_OR, cluster, m->pt[k]);
        m->cluster = cluster;
        m->pt4oe = oe_pt4 ? m->pt[4] : invalid(BAD_OE, cell);
    }
    int sum[LC4K_MCS];
    allocators(glb, sum);
    for (int n = 0; n < LC4K_MCS; n++) {
        int cell = glb * LC4K_MCS + n;
        xmc_t *m = &chip->mc[cell];
        xreg_t *r = &chip->reg[cell];
        wire(m->sum, sum[n]);
        int x = mcv(LC4K_MF_PT0_XOR, cell) == 0 ? gate(X_XOR, sum[n], m->pt[0]) : sum[n];
        if (mcv(LC4K_MF_INVERT, cell)) x = invert(x);
        wire(m->xor_out, x);
        int func = mcv(LC4K_MF_FUNC, cell);
        m->comb = func == 0;
        r->latch = func == 1;
        r->toggle = func == 2;
        r->data = lc4k_has_io(die, cell) && mcv(LC4K_MF_INPUT_REG, cell) == 0 ?
                  cell_pad(cell) : m->xor_out;
        int clock, clock_source = selector(mcv(LC4K_MF_CLOCK, cell), 8);
        switch (clock_source) {
        case 0: case 1: case 2: case 3: clock = chip->bclk[glb][clock_source]; break;
        case 4: clock = m->pt[1]; break;
        case 5: clock = invert(m->pt[1]); break;
        case 6: clock = shared_clock; break;
        default: clock = 0; break;
        }
        r->clock = clock;
        switch (mcv(LC4K_MF_CE, cell)) {
        case 0: r->enable = m->pt[2]; break;
        case 1: r->enable = invert(m->pt[2]); break;
        case 2: r->enable = shared_clock; break;
        default: r->enable = 1; break;
        }
        int set = mcv(LC4K_MF_INIT_STATE, cell) == 0;
        r->init = set ? LV_HIGH : LV_LOW;
        int init = mcv(LC4K_MF_INIT_SOURCE, cell) == 0 ? m->pt[3] : shared_init;
        int other = mcv(LC4K_MF_ASYNC, cell) == 0 ? m->pt[2] : 0;
        r->preset = set ? init : other;
        r->clear = set ? other : init;
        wire(m->out, m->comb ? m->xor_out : r->state);
    }
}

/* The OE bus line k: the shared output enable term of the one block
 * that drives it. */
static int oe_bus(int k, const int *shared_oe)
{
    int driver = -1, count = 0;
    for (int glb = 0; glb < chip->die->n_glbs; glb++)
        if (glbv(LC4K_GF_OE_BUS0 + k, glb) == 0) {
            driver = glb;
            count++;
        }
    return count == 1 ? shared_oe[driver] : invalid(BAD_BUS, k * 2 + (count > 1));
}

static void global_enables(const int *shared_oe)
{
    const Lc4kDie *die = chip->die;
    for (int i = 0; i < 4; i++) {
        int n;
        if (die->n_glbs == 2)
            n = i < 2 ? oe_bus(i, shared_oe) : cell_pad(die->goe_cell[i - 2]);
        else if (i < 2)
            n = globalv(LC4K_XF_GOE_SRC0 + i) ? oe_bus(i, shared_oe) : cell_pad(die->goe_cell[i]);
        else
            n = oe_bus(i, shared_oe);
        if (!globalv(LC4K_XF_GOE_POL0 + i)) n = invert(n);
        chip->goe[i] = hold(n);
    }
}

static void io_cells(void)
{
    const Lc4kDie *die = chip->die;
    for (int cell = 0; cell < chip->n_cells; cell++) {
        if (!lc4k_has_io(die, cell)) continue;
        xio_t *io = &chip->io[cell];
        int glb = cell / LC4K_MCS, n = cell % LC4K_MCS;
        int route = selector(iov(LC4K_IF_ORP, cell), 8);
        int routed = glb * LC4K_MCS + (die->orp_base[n] + route) % LC4K_MCS;
        int mode = die->ze ? 2 : selector(iov(LC4K_IF_ORP_MODE, cell), 4);
        io->source = mode == 2 ? routed : mode == 3 ? cell : -1;
        io->out = mode == 0 ? chip->mc[cell].cluster :
                  mode == 1 ? invert(chip->mc[cell].cluster) :
                  mode == 2 ? chip->mc[routed].out : chip->mc[cell].out;
        int oe = selector(iov(LC4K_IF_OE, cell), 8);
        io->oe = oe < 4 ? chip->goe[oe] : oe == 4 ? chip->mc[routed].pt4oe :
                 oe == 5 ? invert(chip->mc[routed].pt4oe) : oe == 6 ? 1 : 0;
        io->drain = iov(LC4K_IF_DRIVE, cell) == 0;
    }
}

static void reachable(int n, int depth);

static void reach_reg(xreg_t *r, int depth)
{
    if (r->used) return;
    r->used = 1;
    chip->sequential = 1;
    reachable(r->data, depth + 1);
    reachable(r->clock, depth + 1);
    reachable(r->enable, depth + 1);
    reachable(r->clear, depth + 1);
    reachable(r->preset, depth + 1);
}

static void reachable(int n, int depth)
{
    xnode_t *v = &chip->nodes[n];
    if (v->used) return;
    if (depth > X_MAX_DEPTH) bad_family("combinational routing is too deep");
    v->used = 1;
    switch (v->op) {
    case X_INVALID: {
        char text[200], cell[16];
        if (v->a >= 0 && v->a < LC4K_MAX_CELLS) mc_name(v->a, cell, sizeof(cell));
        else cell[0] = 0;
        if (v->b == BAD_SOURCE)
            snprintf(text, sizeof(text), "GLB %c input %d is used but selects no single source",
                     'A' + v->a / 64 % 16, v->a % 64);
        else if (v->b == BAD_PAD && v->a < LC4K_MAX_CELLS)
            snprintf(text, sizeof(text), "pad of %s is read but this package does not bond it", cell);
        else if (v->b == BAD_PAD)
            snprintf(text, sizeof(text), "%s%d is read but this package does not bond it",
                     v->a - LC4K_MAX_CELLS < 4 ? "CLK" : "IN",
                     v->a - LC4K_MAX_CELLS < 4 ? v->a - LC4K_MAX_CELLS : v->a - LC4K_MAX_CELLS - 4);
        else if (v->b == BAD_BUS)
            snprintf(text, sizeof(text), "OE bus line %d is used but %s", v->a / 2,
                     v->a % 2 ? "several blocks drive it" : "no block drives it");
        else if (v->b == BAD_OE)
            snprintf(text, sizeof(text), "output enable from %s is used but its term 4 is not "
                     "an output enable", cell);
        else if (v->b == BAD_OSC)
            snprintf(text, sizeof(text), "timer output (feedback of %s) is used but no timer "
                     "divider is set", cell);
        else
            snprintf(text, sizeof(text), "%s has an undefined setting", cell);
        bad_family(text);
        break;
    }
    case X_PAD:
        chip->input_used[v->a] = 1;
        break;
    case X_STATE:
        reach_reg(&chip->reg[v->a], depth);
        break;
    case X_CONST: break;
    default:
        reachable(v->a, depth + 1);
        if (v->op != X_WIRE && v->op != X_NOT && v->op != X_HOLD) reachable(v->b, depth + 1);
    }
}

static int find_loop(int n, int depth)
{
    xnode_t *v = &chip->nodes[n];
    if (v->color == 2 || depth > X_MAX_DEPTH) return 0;
    if (v->color == 1) return 1;
    v->color = 1;
    int loop = 0;
    switch (v->op) {
    case X_PAD: {
        int p = v->a, cell = chip->pin_cell[p];
        if (cell >= 0 && chip->output_used[p])
            loop = find_loop(chip->io[cell].oe, depth + 1) || find_loop(chip->io[cell].out, depth + 1);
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

static void device_view(void)
{
    int count = chip->package->n_pins;
    size_t header = DL_SECTIONS * DL_SECTION_HEADER_SIZE;
    size_t pins = header + 152, size = pins + count * DEV_PIN_REC_SIZE;
    uint8_t *record = alloc_tracked(size, "LC4000 device");
    wr32(record + DEV_SEC_HEADER * DL_SECTION_HEADER_SIZE + 8, (uint32_t)header);
    wr16(record + DEV_SEC_HEADER * DL_SECTION_HEADER_SIZE + 4, 1);
    wr32(record + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 8, (uint32_t)pins);
    wr16(record + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)count);
    record[header + 8] = (uint8_t)count;
    wr16(record + header + 0x19, chip->sequential ? 1 : 0);
    for (int p = 1; p <= count; p++) {
        uint8_t *pin = record + pins + (p - 1) * DEV_PIN_REC_SIZE;
        wr16(pin + 2, (uint16_t)p);
        if (chip->pad[p]) pin[5] = 16;
    }
    use_device_image(record, size);
}

int jed4k_name_matches(const char *name, unsigned nfuses, unsigned pins)
{
    const Lc4kPackage *p = NULL;
    const Lc4kDevice *d = name && *name ? lc4k_device_by_part(name, nfuses, pins, &p) : NULL;
    return d && p && (!pins || pins == (unsigned)p->n_pins);
}

int jed4k_same_package(const char *name)
{
    const Lc4kPackage *p = NULL;
    if (!*name) return 1;
    const Lc4kDevice *d = lc4k_device_by_name(name, (unsigned long)lc4k_n_fuses(chip->die), &p);
    return d && d->die == chip->die && p == chip->package;
}

int jed4k_ball_pin(const char *name)
{
    if (!chip || !chip->package->balls) return 0;
    if (!strncasecmp(name, "BALL_", 5)) name += 5;
    else if ((name[0] == 'P' || name[0] == 'p') && isdigit((unsigned char)name[1]))
        return 0;
    for (int p = 1; p <= chip->package->n_pins; p++)
        if (!strcasecmp(name, chip->package->pins[p - 1].name)) return p;
    return 0;
}

/* The device of a fuse map: the -d name, else the part the map names,
 * else the only part of the fuse count with a package of QP pins. A part
 * named without its package takes the package of QP pins. */
static const Lc4kDevice *choose(unsigned nfuses, unsigned pins, const char *name, const char *note,
                                const char *design, const Lc4kPackage **package)
{
    const Lc4kDie *dies[8];
    int n = lc4k_dies_by_fuses(nfuses, dies, 8);
    const Lc4kDevice *d = NULL;
    char header[64];
    if (!n) return NULL;
    if (name && *name) {
        d = lc4k_device_by_part(name, nfuses, pins, package);
        if (!d) {
            if (lc4k_device_by_name(name, 0, package)) bad_family("device name disagrees with QF fuse count");
            bad_family("device name is not an ispMACH 4000 part of this fuse count; give it as "
                       "lc4064ze-tq100 or LC4064ZE-TN100");
        }
    } else if ((note && *note && (d = lc4k_device_by_part(note, nfuses, pins, package)) != NULL) ||
               ((lc4k_named_part(note, header, sizeof(header)) ||
                 lc4k_named_part(design, header, sizeof(header))) &&
                (d = lc4k_device_by_part(header, nfuses, pins, package)) != NULL)) {
        /* the part the fuse map names */
    } else {
        int candidates = 0;
        for (int i = 0; i < lc4k_n_devices; i++) {
            const Lc4kDevice *x = &lc4k_devices[i];
            if ((unsigned long)lc4k_n_fuses(x->die) != nfuses) continue;
            for (int k = 0; k < x->n_packages; k++)
                if (pins && (unsigned)x->packages[k].n_pins == pins) {
                    /* the parts of one die and package are the same map */
                    if (!d || d->die != x->die || strcmp((*package)->name, x->packages[k].name))
                        candidates++;
                    d = x;
                    *package = &x->packages[k];
                }
        }
        if (candidates != 1) bad_family("device is ambiguous; give it as lc4064ze-tq100 or LC4064ZE-TN100");
    }
    /* a part named without its package: the package of QP pins */
    for (int k = 0; d && !*package && pins && k < d->n_packages; k++)
        if ((unsigned)d->packages[k].n_pins == pins) *package = &d->packages[k];
    if (!*package) bad_family("package unknown; give the device with its package, as lc4064ze-tq100");
    return d;
}

static void setup_pins(void)
{
    const Lc4kDie *die = chip->die;
    const Lc4kPackage *p = chip->package;
    int global_term = die->ze ? TERM_NONE : termination(globalv(LC4K_XF_PULL));
    for (size_t pin = 0; pin < chip->slots; pin++) chip->pin_cell[pin] = chip->pin_sym[pin] = -1;
    for (int pin = 1; pin <= p->n_pins; pin++) {
        const Lc4kPin *q = &p->pins[pin - 1];
        if (q->kind == LC4K_PAD_IO) {
            chip->pad[pin] = node(X_PAD, pin, 0);
            chip->pin_cell[pin] = q->index;
            if (!q->input_only) chip->cell_pin[q->index] = pin;
            else if (!chip->cell_pin[q->index]) chip->cell_pin[q->index] = pin;
            chip->termination[pin] = die->ze ? termination(iov(LC4K_IF_PULL, q->index)) : global_term;
        } else if (q->kind == LC4K_PAD_CLK || q->kind == LC4K_PAD_IN) {
            int input = q->kind == LC4K_PAD_CLK ? q->index : 4 + q->index;
            chip->pad[pin] = node(X_PAD, pin, 0);
            chip->input_pin[input] = pin;
            chip->termination[pin] = die->ze ?
                termination(lc4k_input_value(chip->fuses, die, LC4K_INF_PULL, input)) : global_term;
        }
    }
    /* what the logic reads of each pad; on the ZE through its hold */
    for (int pin = 1; pin <= p->n_pins; pin++) {
        const Lc4kPin *q = &p->pins[pin - 1];
        if (!chip->pad[pin]) continue;
        int on = 0, glb = 0;
        if (die->ze && q->kind == LC4K_PAD_IO) {
            on = iov(LC4K_IF_POWER_GUARD, q->index) == 0;
            glb = q->index / LC4K_MCS;
        } else if (die->ze) {
            int input = q->kind == LC4K_PAD_CLK ? q->index : 4 + q->index;
            on = lc4k_input_value(chip->fuses, die, LC4K_INF_POWER_GUARD, input) == 0;
            glb = die->inputs[input].glb;
        }
        chip->read[pin] = guarded(pin, chip->pad[pin], on, glb);
    }
}

int jed4k_load(const uint8_t *fuses, unsigned nfuses, unsigned pins, const char *name,
               const char *note, const char *design, int counted)
{
    const Lc4kPackage *p = NULL;
    const Lc4kDevice *d = choose(nfuses, pins, name, note, design, &p);
    if (!d) return 0;
    if (pins && pins != (unsigned)p->n_pins) bad_family("package disagrees with QP pin count");
    if (p->n_pins < 1 || p->n_pins > UINT16_MAX || (!counted && p->n_pins >= SIM_TRUTH_PINS))
        bad_family("package has more pins than the simulator supports");
    const Lc4kDie *die = d->die;
    chip = alloc_tracked(sizeof(*chip), "LC4000 decoder");
    memset(chip, 0, sizeof(*chip));
    chip->slots = (size_t)p->n_pins + 1 + (die->osc_cell >= 0 ? X_OSC_POSITIONS : 0);
    size_t bytes = pin_bytes(chip->slots);
    bind_vectors(chip, alloc_tracked(bytes, "LC4000 pin vectors"));
    memset(chip->pin_sym, 0, bytes);
    chip->nodes = alloc_tracked(X_MAX_NODES * sizeof(*chip->nodes), "LC4000 logic");
    memset(chip->nodes, 0, X_MAX_NODES * sizeof(*chip->nodes));
    chip->device = d;
    chip->die = die;
    chip->package = p;
    chip->fuses = fuses;
    chip->n_cells = die->n_glbs * LC4K_MCS;
    node(X_CONST, LV_LOW, 0);
    node(X_CONST, LV_HIGH, 0);
    /* the macrocell registers first: register r of macrocell r */
    for (int i = 0; i < chip->n_cells; i++) {
        xmc_t *m = &chip->mc[i];
        new_reg(i, 0);
        m->sum = node(X_WIRE, 0, 0);
        m->xor_out = node(X_WIRE, 0, 0);
        m->out = node(X_WIRE, 0, 0);
        m->fb = m->out;
    }
    setup_pins();
    /* ZE: the oscillator and timer outputs replace a feedback each */
    int osc_used = 0;
    if (die->osc_cell >= 0) {
        static const unsigned long dividers[4] = {128, 1048576, 1024, 0};
        chip->osc_base = p->n_pins;
        chip->osc_divider = dividers[globalv(LC4K_XF_OSC_DIV) & 3];
        if (globalv(LC4K_XF_OSC_OUT) == 0) {
            int pos = chip->osc_base + 1 + X_OSCOUT;
            chip->mc[die->osc_cell].fb = chip->pad[pos] = node(X_PAD, pos, 0);
            osc_used = 1;
        }
        if (globalv(LC4K_XF_OSC_TIMER_OUT) == 0) {
            int pos = chip->osc_base + 1 + X_TIMEROUT;
            chip->pad[pos] = node(X_PAD, pos, 0);
            chip->mc[die->timer_cell].fb = chip->osc_divider ? chip->pad[pos] :
                                           invalid(BAD_OSC, die->timer_cell);
            osc_used = 1;
        }
    }
    for (int glb = 0; glb < die->n_glbs; glb++)
        for (int gi = 0; gi < LC4K_GIS; gi++)
            chip->gi[glb][gi] = source_node(lc4k_gi_source(fuses, die, glb, gi), glb, gi);
    int shared_oe[LC4K_MAX_GLBS];
    for (int glb = 0; glb < die->n_glbs; glb++) {
        block_clocks(glb);
        shared_oe[glb] = product(glb, LC4K_PT_OE);
        macrocells(glb);
    }
    for (int r = chip->n_cells; r < chip->n_regs; r++)
        if (chip->reg[r].clock < 0) chip->reg[r].clock = shared_oe[-chip->reg[r].clock - 1];
    global_enables(shared_oe);
    io_cells();
    for (int cell = 0; cell < chip->n_cells; cell++) {
        const xio_t *io = &chip->io[cell];
        int pin = chip->cell_pin[cell];
        if (!lc4k_has_io(die, cell) || !pin || p->pins[pin - 1].input_only || io->oe == 0) continue;
        chip->output_used[pin] = 1;
        reachable(io->out, 0);
        reachable(io->oe, 0);
    }
    /* the macrocells of the oscillator and the timer drive its inputs */
    if (osc_used && globalv(LC4K_XF_OSC_ENABLE) == 0)
        chip->osc_in[0] = chip->mc[die->osc_cell].out;
    if (osc_used && globalv(LC4K_XF_OSC_RESET) == 0)
        chip->osc_in[1] = chip->mc[die->timer_cell].out;
    for (int k = 0; k < 2; k++) {
        if (!chip->osc_in[k]) continue;
        chip->output_used[chip->osc_base + 1 + X_DYNOSCDIS + k] = 1;
        reachable(chip->osc_in[k], 0);
    }
    /* time runs with the oscillator: no truth table */
    for (int k = 0; k < X_OSC_POSITIONS && chip->osc_base; k++)
        if (chip->input_used[chip->osc_base + 1 + k] || chip->output_used[chip->osc_base + 1 + k])
            chip->sequential = 1;
    /* name a macrocell after the first pin that shows it as it is */
    for (int pin = 1; pin <= p->n_pins; pin++) {
        int cell = chip->pin_cell[pin];
        if (cell < 0 || !chip->output_used[pin]) continue;
        int src = chip->io[cell].source;
        if (src >= 0 && !chip->mc_pin[src]) chip->mc_pin[src] = pin;
    }
    find_loops();
    char text[48];
    lc4k_part_name(d, p, text, sizeof(text));
    snprintf(g_device_name, sizeof(g_device_name), "%s", text);
    if (!jed4k_wide()) device_view();
    return 1;
}

void jed4k_symbols(void)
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

void jed4k_bind(void)
{
    for (int i = 0; i < g_nsyms; i++) {
        cell_t *c = &g_cells[i];
        int p = g_syms[i].pin;
        c->number = (uint16_t)p;
        c->clock_enable = -1;
        c->true_out = c->true_fb = 1;
        c->node_type = -1;
        c->bound = 1;
        c->kind = p > 0 && chip->output_used[p] ? 3 : 1;
        g_feedback_sym[i] = (uint16_t)i;
    }
}

static void clear_cache(void);
static void observe(uint8_t *pins, uint8_t *nodes);
static void settle_loops(void);

void jed4k_powerup(void)
{
    if (!chip) return;
    memset(chip->keep, LV_UNKNOWN, chip->slots);
    memset(chip->drive, LV_HIGHZ, chip->slots);
    for (int i = 0; i < chip->n_regs; i++) {
        chip->reg[i].q = chip->reg[i].init;
        chip->reg[i].previous_clock = LV_UNKNOWN;
    }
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

static int output_value(int cell, int depth)
{
    const xio_t *io = &chip->io[cell];
    int enable = value(io->oe, depth + 1);
    if (enable == LV_LOW) return LV_HIGHZ;
    int level = value(io->out, depth + 1);
    if (io->drain) {
        /* open drain: only a low is driven */
        if (level == LV_HIGH) return LV_HIGHZ;
        if (level == LV_LOW && enable == LV_HIGH) return LV_LOW;
        return LV_UNKNOWN;
    }
    if (enable != LV_HIGH) return LV_UNKNOWN;
    return level;
}

static int undriven(int p)
{
    switch (chip->termination[p]) {
    case TERM_KEEPER: return chip->keep[p];
    case TERM_UP: return LV_HIGH;
    case TERM_DOWN: return LV_LOW;
    default: return LV_UNKNOWN;
    }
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
    case X_STATE: result = chip->reg[n->a].q; break;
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
        int cell = chip->pin_cell[p];
        result = cell >= 0 && chip->output_used[p] ? output_value(cell, depth + 1) : LV_HIGHZ;
        if (cell >= 0 && chip->output_used[p])
            n->unstable = chip->nodes[chip->io[cell].oe].unstable |
                          chip->nodes[chip->io[cell].out].unstable;
        if (result == LV_HIGHZ) {
            result = external;
            if (result == LV_HIGHZ) result = undriven(p);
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

/* Snapshot the inputs of all storage before changing any; derived clocks
 * are evaluated again until no event is pending. The initialisation and
 * the asynchronous term asserted together give X. */
static int advance(int pass)
{
    uint8_t next_state[X_MAX_REGS];
    chip->evaluation_failed = 0;
    for (int event = 0; event < X_MAX_EVENTS; event++) {
        int changed = 0;
        settle_loops();
        for (int i = 0; i < chip->n_regs; i++) {
            xreg_t *m = &chip->reg[i];
            int result = m->q;
            if (m->used) {
                int reset = value(m->clear, 0), preset = value(m->preset, 0);
                int clock = value(m->clock, 0), enable = value(m->enable, 0);
                int data = value(m->data, 0);
                if (m->toggle)
                    data = data == LV_LOW ? m->q : data == LV_HIGH ? not_level(m->q) : LV_UNKNOWN;
                if (reset == LV_HIGH && preset == LV_LOW) result = LV_LOW;
                else if (preset == LV_HIGH && reset == LV_LOW) result = LV_HIGH;
                else if (reset != LV_LOW || preset != LV_LOW) result = LV_UNKNOWN;
                else if (m->latch) {
                    if (clock == LV_HIGH && enable == LV_HIGH) result = data;
                    else if (clock != LV_LOW && enable != LV_LOW && data != result)
                        result = LV_UNKNOWN;
                } else if (pass > 1 && clock != LV_LOW && m->previous_clock != LV_HIGH) {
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
        for (int i = 0; i < chip->n_regs; i++) chip->reg[i].q = next_state[i];
        if (!changed) break;
        if (event == X_MAX_EVENTS - 1) return 0;
    }
    clear_cache();
    return !chip->evaluation_failed;
}

static void observe(uint8_t *pins, uint8_t *nodes)
{
    for (int p = chip->package->n_pins + 1; p < (int)chip->slots; p++) {
        int k = p - chip->osc_base - 1 - X_DYNOSCDIS;
        int id = k >= 0 && chip->output_used[p] ? chip->osc_in[k] : chip->pad[p];
        int result = id ? value(id, 0) : LV_UNKNOWN;
        nodes[p] = pins[p] = (uint8_t)result;
        chip->unstable[p] = id && chip->nodes[id].unstable;
    }
    for (int p = 1; p <= chip->package->n_pins; p++) {
        int cell = chip->pin_cell[p];
        int result = chip->pad[p] ? value(chip->pad[p], 0) : LV_UNKNOWN;
        if (result == LV_LOW || result == LV_HIGH) chip->keep[p] = (uint8_t)result;
        nodes[p] = (uint8_t)result;
        chip->unstable[p] = 0;
        if (chip->output_used[p]) {
            const xio_t *io = &chip->io[cell];
            nodes[p] = (uint8_t)value(io->out, 0);
            int driven = output_value(cell, 0);
            result = driven;
            chip->unstable[p] = driven == LV_UNKNOWN &&
                                (chip->nodes[io->oe].unstable || chip->nodes[io->out].unstable);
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

/* the register that a preload of pin p writes: that of the macrocell
 * named after the pin */
static xreg_t *pin_reg(int p)
{
    int cell = chip->pin_cell[p];
    if (cell < 0 || !chip->output_used[p]) return NULL;
    int src = chip->io[cell].source;
    if (src < 0 || chip->mc_pin[src] != p || !chip->reg[src].used) return NULL;
    return &chip->reg[src];
}

void jed4k_step(int pass)
{
    uint8_t pins[X_PINS + 1] = {0}, nodes[X_PINS + 1] = {0}, drive[X_PINS + 1];
    if (!chip) return;
    memset(drive, LV_HIGHZ, sizeof(drive));
    for (int i = 0; i < g_value_count; i++) {
        const order_t *o = &g_order[i];
        int p = o->sym->pin;
        if (p < 1 || p > chip->package->n_pins) continue;
        xreg_t *r = pass == 0 ? pin_reg(p) : NULL;
        if (r) {
            if (o->value == T_VAL_0 || o->value == T_VAL_1 || o->value == T_VAL_X)
                r->q = o->value == T_VAL_X ? LV_UNKNOWN : o->value == T_VAL_1 ? LV_HIGH : LV_LOW;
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
        memcpy(chip->drive, drive, chip->slots);
        settle_loops();
        for (int i = 0; i < chip->n_regs; i++)
            if (chip->reg[i].used)
                chip->reg[i].previous_clock = (uint8_t)value(chip->reg[i].clock, 0);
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

int jed4k_sequential(void) { return chip && (chip->sequential || chip->loops); }

void jed4k_truth_pins(sim_truth_t *table)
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

void jed4k_clock_pins(uint8_t *pins)
{
    for (int i = 0; i < chip->n_regs; i++) {
        const xreg_t *m = &chip->reg[i];
        if (!m->used || m->latch) continue;
        int n = m->clock;
        while (n >= 2 && (chip->nodes[n].op == X_WIRE || chip->nodes[n].op == X_NOT ||
                          chip->nodes[n].op == X_HOLD))
            n = chip->nodes[n].a;
        if (n >= 2 && chip->nodes[n].op == X_PAD) pins[chip->nodes[n].a] = 1;
    }
}

/* -------------------------------------------------------------------------
 * Sequential model for jedcompare.
 * ------------------------------------------------------------------------- */
typedef struct {
    xdevice_t device;
    sim_truth_t pins;
    sim_seq_view_t view;
    unsigned *positions;
    uint8_t powerup[X_MAX_REGS];
} xseq_t;

static const sim_seq_ops_t xseq_ops;

sim_seq_model_t *jed4k_seq_copy(char *error, size_t size)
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
    if (!jed4k_wide()) jed4k_truth_pins(&model->pins);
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
    jed4k_powerup();
    for (int i = 0; i < chip->n_regs; i++) model->powerup[i] = chip->reg[i].q;
    chip = saved;
    sim_seq_model_t *result = sim_seq_create_n(model, &xseq_ops, &model->view);
    if (result && chip->package->balls)
        for (int p = 1; p <= chip->package->n_pins; p++)
            sim_seq_set_ball(result, (unsigned)p, chip->package->pins[p-1].name);
    if (result && chip->osc_base) {
        unsigned pos[X_OSC_POSITIONS] = {0};
        for (int k = 0; k < X_OSC_POSITIONS; k++) {
            unsigned p = (unsigned)(chip->osc_base + 1 + k);
            if (!role[p]) continue;
            pos[k] = p;
            if (!sim_seq_set_pin_name(result, p, osc_names[k], 0)) {
                sim_seq_free(result);
                snprintf(error, size, "out of memory for sequential model");
                return NULL;
            }
        }
        sim_seq_oscillator_t osc = {pos[X_OSCOUT], pos[X_TIMEROUT], pos[X_DYNOSCDIS],
                                    pos[X_TIMERRES], chip->osc_divider};
        sim_seq_set_oscillator(result, &osc);
    }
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
    size_t size = 1;
    for (int i = 0; i < model->device.n_regs; i++)
        if (model->device.reg[i].used) size += 2;
    for (int p = 1; p <= model->device.package->n_pins; p++)
        if (model->device.pad[p] && model->device.termination[p] == TERM_KEEPER) size++;
    if (model->device.loops) size += (size_t)model->device.nholds;
    return size;
}

static void save_state(unsigned char *state, int initialized)
{
    *state++ = (unsigned char)initialized;
    for (int i = 0; i < chip->n_regs; i++) {
        if (!chip->reg[i].used) continue;
        *state++ = chip->reg[i].q;
        *state++ = chip->reg[i].previous_clock;
    }
    for (int p = 1; p <= chip->package->n_pins; p++)
        if (chip->pad[p] && chip->termination[p] == TERM_KEEPER) *state++ = chip->keep[p];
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
    jed4k_powerup();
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
    state++;
    for (int i = 0; i < chip->n_regs; i++) {
        if (!chip->reg[i].used) continue;
        chip->reg[i].q = *state++;
        chip->reg[i].previous_clock = *state++;
    }
    memset(drive, LV_HIGHZ, chip->slots);
    memset(chip->keep, LV_UNKNOWN, chip->slots);
    for (int p = 1; p <= chip->package->n_pins; p++)
        if (chip->pad[p] && chip->termination[p] == TERM_KEEPER) chip->keep[p] = *state++;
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
    for (int i = 0; i < model->device.n_regs; i++) count += model->device.reg[i].used != 0;
    return count;
}

static void reg_name(const xdevice_t *x, int r, char *name, size_t size)
{
    const xreg_t *g = &x->reg[r];
    char cell[16];
    if (g->cell >= 0) {
        mc_name(g->cell, name, size);
        return;
    }
    const Lc4kPin *q = &x->package->pins[g->pin - 1];
    if (q->kind == LC4K_PAD_IO) {
        mc_name(q->index, cell, sizeof(cell));
        snprintf(name, size, "%s_PG", cell);
    } else {
        snprintf(name, size, "%s%d_PG", q->kind == LC4K_PAD_CLK ? "CLK" : "IN", q->index);
    }
}

static int xseq_storage(const void *context, unsigned index, char *name,
                        size_t size, unsigned char *powerup)
{
    const xseq_t *model = context;
    for (int i = 0; i < model->device.n_regs; i++) {
        if (!model->device.reg[i].used || index--) continue;
        reg_name(&model->device, i, name, size);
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
    for (int i = 0; i < d->n_regs; i++)
        if (d->reg[i].used) at += 2;
    for (int p = 1; p <= d->package->n_pins; p++)
        if (d->pad[p] && d->termination[p] == TERM_KEEPER) {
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
 * Equations: the graph read back as sums of products. A macrocell that a
 * pin shows as it is takes the pin's name, else it is node A_M3; an
 * output pin fed by a 5-term path or by a macrocell named after another
 * pin is an equation of its own. An input hold latch (ZE) is node
 * A_M3_PG or CLK0_PG.
 * ------------------------------------------------------------------------- */
enum { EQ4K_PRODUCTS = 4096 };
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
    int *leaf_index;
    uint8_t need_q[X_MAX_REGS], need_out[LC4K_MAX_CELLS];
    uint8_t done_q[X_MAX_REGS], done_out[LC4K_MAX_CELLS];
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
    if (s->n >= EQ4K_PRODUCTS) {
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

/* the macrocell named after an output pin, or -1 */
static int pin_mc(int pin)
{
    int cell = chip->pin_cell[pin];
    if (cell < 0 || !chip->output_used[pin]) return -1;
    int src = chip->io[cell].source;
    return src >= 0 && chip->mc_pin[src] == pin ? src : -1;
}

static int registered_low(int pin, int low, int named)
{
    int cell = pin_mc(pin);
    if (named || cell < 0) return low;
    if (!chip->mc[cell].comb && chip->reg[cell].init == LV_HIGH) return 1;
    return low;
}

/* A node whose register powers up high. cupl and machfitr start every
 * node low, so the PLD writer complements it (sim_max7_complement). */
static unsigned node_signal(xwalk_t *w, const char *name, const xreg_t *r)
{
    unsigned y = eq_signal(w->e, name, "", 0, SIM_EQ_NODE, 0, 0);
    if (r && r->used && r->init == LV_HIGH) w->e->signals[y].initial = 1;
    return y;
}

static unsigned mc_signal(xwalk_t *w, int cell)
{
    char name[40];
    int low, named, pin = chip->mc_pin[cell];
    if (pin) {
        pin_name(pin, name, sizeof(name), &low, &named);
        low = registered_low(pin, low, named);
        return eq_signal(w->e, name, "", (unsigned)pin, SIM_EQ_OUTPUT, low, named);
    }
    mc_name(cell, name, sizeof(name));
    return node_signal(w, name, chip->mc[cell].comb ? NULL : &chip->reg[cell]);
}

static unsigned pad_signal(xwalk_t *w, int pin)
{
    char name[40];
    int low, named;
    if (pin > chip->package->n_pins)
        return eq_signal(w->e, osc_names[pin - chip->osc_base - 1], "", 0, SIM_EQ_NODE, 0, 0);
    pin_name(pin, name, sizeof(name), &low, &named);
    if (chip->output_used[pin]) {
        if (pin_mc(pin) >= 0) {
            mc_signal(w, pin_mc(pin));
            low = registered_low(pin, low, named);
        }
        return eq_signal(w->e, name, "io", (unsigned)pin, SIM_EQ_OUTPUT, low, named);
    }
    return eq_signal(w->e, name, "", (unsigned)pin, SIM_EQ_INPUT, low, named);
}

static unsigned q_signal(xwalk_t *w, int r)
{
    const xreg_t *g = &chip->reg[r];
    char name[40];
    if (g->cell < 0) {
        reg_name(chip, r, name, sizeof(name));
        return node_signal(w, name, g);
    }
    if (chip->mc_pin[g->cell] && chip->mc[g->cell].comb) {
        char cell[24];
        mc_name(g->cell, cell, sizeof(cell));
        snprintf(name, sizeof(name), "%sQ", cell);
        eq_note(w->e, "A register behind a combinational output is shown as node A_MnQ.");
        return node_signal(w, name, g);
    }
    return mc_signal(w, g->cell);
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
    int k = w->leaf_index[id];
    switch (w->leaf[id]) {
    case LEAF_Q:
        w->need_q[k] = 1;
        return sop_literal(w, q_signal(w, k), negated);
    case LEAF_OUT:
        if (!chip->mc[k].comb) {
            w->need_q[k] = 1;
            return sop_literal(w, q_signal(w, k), negated);
        }
        w->need_out[k] = 1;
        return sop_literal(w, mc_signal(w, k), negated);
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
    w->e->equations[index].negated =
        (unsigned char)(negated ^ (main && w->e->signals[signal].low));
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

static void storage_equations(xwalk_t *w, int r)
{
    const xreg_t *m = &chip->reg[r];
    unsigned q = q_signal(w, r);
    equation(w, q, m->latch ? "l" : m->toggle ? "t" : "d", m->data, 1);
    equation(w, q, m->latch ? "le" : "ck", m->clock, 0);
    if (!constant_node(m->enable, 1)) equation(w, q, "ce", m->enable, 0);
    int low = w->e->signals[q].low;
    if (!constant_node(m->clear, 0)) equation(w, q, low ? "ap" : "ar", m->clear, 0);
    if (!constant_node(m->preset, 0)) equation(w, q, low ? "ar" : "ap", m->preset, 0);
}

void jed4k_equations(sim_equations_t *e)
{
    xwalk_t *w = alloc_tracked(sizeof(*w), "equations");
    memset(w, 0, sizeof(*w));
    w->e = e;
    w->leaf = alloc_tracked((size_t)chip->nnodes, "equations");
    w->leaf_index = alloc_tracked((size_t)chip->nnodes * sizeof(int), "equations");
    memset(w->leaf, LEAF_NONE, (size_t)chip->nnodes);
    for (int i = 0; i < chip->n_regs; i++) {
        w->leaf[chip->reg[i].state] = LEAF_Q;
        w->leaf_index[chip->reg[i].state] = i;
    }
    for (int i = 0; i < chip->n_cells; i++) {
        w->leaf[chip->mc[i].out] = LEAF_OUT;
        w->leaf_index[chip->mc[i].out] = i;
    }
    e->npins = (unsigned)chip->package->n_pins;
    snprintf(e->device, sizeof(e->device), "%s", g_device_name);
    for (int p = 1; p <= chip->package->n_pins; p++)
        if (chip->input_used[p] && !chip->output_used[p]) pad_signal(w, p);
    for (int p = 1; p <= chip->package->n_pins; p++) {
        if (!chip->output_used[p]) continue;
        const xio_t *io = &chip->io[chip->pin_cell[p]];
        int cell = pin_mc(p);
        unsigned y;
        if (cell >= 0) {
            y = mc_signal(w, cell);
            if (!chip->mc[cell].comb) {
                w->need_q[cell] = 1;
                e->signals[y].role = SIM_EQ_REGISTERED;
            } else {
                equation(w, y, "", chip->mc[cell].xor_out, 1);
                w->done_out[cell] = 1;
            }
        } else {
            char name[40];
            int low, named;
            pin_name(p, name, sizeof(name), &low, &named);
            y = eq_signal(e, name, "", (unsigned)p, SIM_EQ_OUTPUT, low, named);
            equation(w, y, "", io->out, 1);
        }
        if (io->drain && !g_native_drain) {
            /* an open-drain output drives only its low level */
            unsigned index = e->nequations;
            eq_note(e, "An open-drain output is shown with OE = OE & !output.");
            eq_equation(e, y, "oe");
            w->overflow = 0;
            add_sop(w, index, 0, sop_and(expand(w, io->oe, 0, 0), expand(w, io->out, 1, 0), w));
            if (w->overflow) e->equations[index].truncated = 1;
        } else if (!constant_node(io->oe, 1)) {
            equation(w, y, "oe", io->oe, 0);
        }
    }
    for (int k = 0; k < 2; k++) {
        if (!chip->osc_in[k]) continue;
        unsigned y = eq_signal(e, osc_names[X_DYNOSCDIS + k], "", 0, SIM_EQ_NODE, 0, 0);
        e->signals[y].keep = 1;
        equation(w, y, "", chip->osc_in[k], 1);
    }
    for (int k = 0; k < X_OSC_POSITIONS && chip->osc_base; k++) {
        int p = chip->osc_base + 1 + k;
        if (!chip->input_used[p] && !chip->output_used[p]) continue;
        char text[160];
        snprintf(text, sizeof(text), "OSCOUT and TIMEROUT are the outputs of the oscillator and "
                 "timer (TIMER_DIV = %lu), DYNOSCDIS and TIMERRES its inputs.", chip->osc_divider);
        eq_note(e, text);
        if (chip->osc_divider)
            snprintf(e->property, sizeof(e->property), "LATTICE { TIMER_DIV = %lu }", chip->osc_divider);
        break;
    }
    for (int changed = 1; changed;) {
        changed = 0;
        for (int i = 0; i < chip->n_regs; i++)
            if (w->need_q[i] && !w->done_q[i]) {
                w->done_q[i] = changed = 1;
                storage_equations(w, i);
            }
        for (int i = 0; i < chip->n_cells; i++)
            if (w->need_out[i] && !w->done_out[i]) {
                w->done_out[i] = changed = 1;
                equation(w, mc_signal(w, i), "", chip->mc[i].xor_out, 1);
            }
    }
}

/* Export the live gates for the portable formats. */
/* The device options of the map: the zero hold time and the termination
 * of all pins (per pin on the ZE), and per used pin the input threshold,
 * and on an output pin the slew rate and open drain. */
void jed4k_options(sim_options_t *o)
{
    static const char *const pull[] = {
        [LC4K_PULL_PULLUP] = "pull-up", [LC4K_PULL_PULLDOWN] = "pull-down",
        [LC4K_PULL_KEEPER] = "keeper", [LC4K_PULL_FLOAT] = "float"
    };
    const Lc4kDie *die = chip->die;
    const Lc4kPackage *package = chip->package;
    snprintf(o->family, sizeof(o->family), "ispmach4000");
    sim_option_add(o, "zero-hold", "%s", globalv(LC4K_XF_ZERO_HOLD) ? "off" : "on");
    if (!die->ze)
        sim_option_add(o, "termination", "%s", pull[die->pull[globalv(LC4K_XF_PULL) & 3] & 3]);
    for (int pin = 1; pin <= package->n_pins; pin++) {
        const Lc4kPin *q = &package->pins[pin - 1];
        int out = q->kind == LC4K_PAD_IO && chip->output_used[pin];
        if (!out && !chip->input_used[pin]) continue;
        int input = q->kind == LC4K_PAD_CLK ? q->index : 4 + q->index, threshold, term;
        if (q->kind == LC4K_PAD_IO) {
            threshold = iov(LC4K_IF_THRESHOLD, q->index);
            term = die->ze ? iov(LC4K_IF_PULL, q->index) : 0;
        } else if (q->kind == LC4K_PAD_CLK || q->kind == LC4K_PAD_IN) {
            threshold = lc4k_input_value(chip->fuses, die, LC4K_INF_THRESHOLD, input);
            term = die->ze ? lc4k_input_value(chip->fuses, die, LC4K_INF_PULL, input) : 0;
        } else {
            continue;
        }
        char key[40];
        if (out) {
            snprintf(key, sizeof(key), "pin %d slew", pin);
            sim_option_add(o, key, "%s", iov(LC4K_IF_SLEW, q->index) ? "slow" : "fast");
            snprintf(key, sizeof(key), "pin %d open-drain", pin);
            sim_option_add(o, key, "%s", iov(LC4K_IF_DRIVE, q->index) ? "off" : "on");
        }
        snprintf(key, sizeof(key), "pin %d threshold", pin);
        sim_option_add(o, key, "%s", threshold ? "low" : "high");
        if (die->ze) {
            snprintf(key, sizeof(key), "pin %d termination", pin);
            sim_option_add(o, key, "%s", pull[die->pull[term & 3] & 3]);
        }
    }
}

void jed4k_graph(graph_t *g)
{
    static const enum gate kind[] = {
        [X_CONST] = G_CONST, [X_WIRE] = G_WIRE, [X_NOT] = G_NOT,
        [X_AND] = G_AND, [X_OR] = G_OR, [X_XOR] = G_XOR,
        [X_PAD] = G_PAD, [X_STATE] = G_STATE, [X_HOLD] = G_WIRE
    };
    static const int termination[] = { [TERM_NONE] = 0, [TERM_KEEPER] = 1, [TERM_UP] = 2,
                                       [TERM_DOWN] = 3 };
    if (chip->loops && !g_graph_loops) bad("portable export cannot represent a combinational hold loop");
    int osc = 0;
    for (int k = 0; k < X_OSC_POSITIONS && chip->osc_base; k++)
        if (chip->input_used[chip->osc_base + 1 + k] || chip->output_used[chip->osc_base + 1 + k])
            osc = 1;
    if (osc && !g_graph_oscillator) bad("portable export cannot represent the oscillator and timer");
    unsigned npins = (unsigned)chip->package->n_pins;
    graph_init(g, g_device_name, chip->nnodes, osc ? npins + X_OSC_POSITIONS : npins, chip->n_regs);
    for (int i = 2; i < chip->nnodes; i++) {
        const xnode_t *n = &chip->nodes[i];
        if (!n->used) continue;
        if (n->op == X_INVALID) bad("invalid live logic source");
        g->nets[i] = (net_t){kind[n->op], (unsigned)n->a, (unsigned)n->b};
    }
    /* The oscillator and timer outputs are inputs here; the outputs of
     * the macrocells that stop the oscillator and reset the timer are
     * always enabled. */
    for (unsigned pin = npins + 1; pin <= g->npins; pin++) {
        int k = (int)(pin - npins - 1);
        if (!chip->input_used[pin] && !chip->output_used[pin]) continue;
        graph_pin(g, pin, osc_names[k], chip->input_used[pin], chip->output_used[pin]);
        g->pins[pin].named = 1;
        if (k == X_TIMEROUT && chip->input_used[pin]) g->timer_divider = chip->osc_divider;
        if (!g->pins[pin].output) continue;
        g->pins[pin].drive = (unsigned)chip->osc_in[k - X_DYNOSCDIS];
        g->pins[pin].enable = 1;
    }
    for (unsigned pin = 1; pin <= npins; pin++) {
        if (!chip->input_used[pin] && !chip->output_used[pin]) continue;
        int low = 0;
        const char *label = jedec_pin_name(pin, &low);
        if (chip->package->balls)
            snprintf(g->pins[pin].ball, sizeof(g->pins[pin].ball), "%s", chip->package->pins[pin-1].name);
        g->pins[pin].named = label != NULL;
        g->pins[pin].label_low = low;
        graph_pin(g, pin, label, chip->input_used[pin], chip->output_used[pin]);
        pad_t *p = &g->pins[pin];
        p->termination = termination[chip->termination[pin]];
        if (!p->output) continue;
        const xio_t *io = &chip->io[chip->pin_cell[pin]];
        p->drive = (unsigned)io->out;
        p->enable = (unsigned)io->oe;
        p->drain = io->drain;
        /* The bypass modes drive the pad from the cluster of its own cell. */
        mc_name(io->source >= 0 ? io->source : chip->pin_cell[pin], p->cell, sizeof(p->cell));
    }
    /* The supply and unconnected pins of the package table. */
    static const char *const supply[] = {
        [LC4K_PAD_GND] = "GND", [LC4K_PAD_GNDIO] = "GNDIO", [LC4K_PAD_VCC] = "VCC",
        [LC4K_PAD_VCCIO] = "VCCIO"
    };
    for (unsigned pin = 1; pin <= npins; pin++) {
        const Lc4kPin *x = &chip->package->pins[pin - 1];
        pad_t *p = &g->pins[pin];
        if (p->input || p->output) continue;
        if (x->kind == LC4K_PAD_NC) p->nc = 1;
        else if (x->kind < sizeof(supply) / sizeof(*supply) && supply[x->kind]) p->power = supply[x->kind];
        else continue;
        if (chip->package->balls) snprintf(p->ball, sizeof(p->ball), "%s", x->name);
    }
    g->package_known = 1;
    for (int i = 0; i < chip->n_regs; i++) {
        const xreg_t *m = &chip->reg[i];
        if (!m->used) continue;
        g->regs[i] = (storage_t){
            .q = (unsigned)m->state, .data = (unsigned)m->data, .clock = (unsigned)m->clock,
            .enable = (unsigned)m->enable, .clear = (unsigned)m->clear,
            .preset = (unsigned)m->preset, .toggle = m->toggle, .latch = m->latch,
            /* A ZE input hold latch has no power-up level. */
            .init = m->init == LV_UNKNOWN ? SIM_SEQ_X : m->init == LV_HIGH, .reset_first = 1
        };
        if (m->cell >= 0) mc_name(m->cell, g->regs[i].cell, sizeof(g->regs[i].cell));
        else snprintf(g->regs[i].cell, sizeof(g->regs[i].cell), "IN%d", m->pin);
    }
}
