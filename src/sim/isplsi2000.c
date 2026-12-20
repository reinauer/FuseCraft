/* SPDX-License-Identifier: BSD-2-Clause
 * ispLSI 2000. Each twenty-column strip of the die holds one GLB above
 * the routing pool and one below, with their I/O cells at the edges.
 * A GLB has eighteen inputs, twenty products and four outputs; the
 * routing pool brings in the outputs of all GLBs and the pads, inputs
 * 16 and 17 can take the GLB's own outputs or a dedicated input. The
 * layouts come from devices/readback/isplsi2000 (tools/isplsi2000.py).
 */
#include "isplsi.h"
#include "equations.h"
#include "sim.h"
#include <ctype.h>

enum {
    GF_STEER = 0,           /* products 0, 4, 8, 12, 13 and 19 */
    GF_SUM = 6,             /* sum j takes group k: GF_SUM + 4 j + k */
    GF_OEPT = 22,
    GF_XOR = 23,
    GF_DATA = 27,
    GF_MODE = 31,
    GF_CNTL = 35,
    GF_CLOCK = 39,
    GF_CLEAR = 40,
    GF_LOCAL = 41,          /* inputs 16 and 17 */
    GF_COUNT = 43
};
enum { IF_ENABLE, IF_ROUTE, IF_POLARITY, IF_INPUT, IF_SLEW, IF_PULL, IF_DRAIN, IF_COUNT };
enum { DED_Y0, DED_Y1, DED_Y2, DED_GOE0, DED_GOE1, DED_RESET, DED_I0, DED_COUNT = 18 };

typedef struct {
    unsigned char n, pos[8][2];     /* offsets: rows from the origin, columns */
} lsi2_field_t;

typedef struct {
    unsigned short row, col;
    unsigned char up;
} lsi2_glb_t;

typedef struct {
    unsigned short row, col;
    unsigned char up, layout, group, output;
} lsi2_io_t;

typedef struct {
    unsigned short row, col;
} lsi2_pos_t;

typedef struct {
    unsigned short code;
    unsigned char a, b, c;
} lsi2_code_t;

typedef struct {
    unsigned char input, code, kind, source, megablocks;
} lsi2_local_t;

typedef struct {
    const char *name;
    unsigned rows, cols, nglb, nio, mbios, extra, enable, poolrow, blocks, subs;
    const lsi2_glb_t *glbs;
    const lsi2_io_t *ios;
    const unsigned char *rails;
    const lsi2_field_t *gfields;
    const lsi2_field_t (*ifields)[IF_COUNT];
    const unsigned char *pool, *sources;
    const lsi2_pos_t *dedicated;
    const lsi2_local_t *locals;
    unsigned nlocals;
    const lsi2_code_t *clocks;
    unsigned nclocks;
    const lsi2_code_t *oes;
    unsigned noes;
    const lsi2_code_t *polarity;
    unsigned npolarity;
    const lsi2_code_t *inputs;
    unsigned ninputs;
    const lsi2_code_t *selects;
    unsigned nselects;
    const lsi2_code_t *consts;
    unsigned nconsts;
    unsigned y1reset, y1row, y1col;  /* fuse intact while Y1 is the reset pin */
} lsi2_die_t;

typedef struct {
    const char *name, *prefix, *package, *speeds;
    unsigned die, pins, grid, drain;
    unsigned short dedicated[DED_COUNT];
    const unsigned short *bond;
} lsi2_package_t;

#include "isplsi2000_data.h"

#define NPACKAGES (sizeof(lsi2_packages) / sizeof(lsi2_packages[0]))
enum { MAX_GLB = 48, MAX_IO = 192 };

static const unsigned char steer_products[6] = {0, 4, 8, 12, 13, 19};
static const unsigned char groups[4][2] = {{0, 4}, {4, 8}, {8, 13}, {13, 20}};
/* The first product of the fast path of each output, and the product
 * an output XORs with. */
static const unsigned char fast_first[4] = {13, 8, 4, 0};

static void bad(const char *message)
{
    fatal_error(ERR_JEDEC_DEVICE, message);
}

static const char *const ball_rows[] = {"A", "B", "C", "D", "E", "F", "G", "H", "J", "K",
                                        "L", "M", "N", "P", "R", "T", "U", "V", "W", "Y"};

static unsigned balls(const lsi2_package_t *p)
{
    return (unsigned)strtoul(p->package + 2, NULL, 10);
}

/* Part names: ispLSI2032A-110LJ44, isplsi2032alj44, with an optional
 * speed grade and a trailing I for the industrial range. */
static const lsi2_package_t *identify(const char *s)
{
    if (!s || strncasecmp(s, "isplsi2", 7)) return NULL;
    size_t len = strcspn(s, " \r\n\t");
    for (size_t i = 0; i < NPACKAGES; i++) {
        const lsi2_package_t *p = &lsi2_packages[i];
        size_t n = strlen(p->prefix);
        if (len <= 6 + n || strncasecmp(s + 6, p->prefix, n)) continue;
        const char *pkg = s + 6 + n;
        if (*pkg == '-') {
            pkg++;
            if (!isdigit((unsigned char)*pkg)) continue;
            while (isdigit((unsigned char)*pkg))
                pkg++;
        }
        size_t m = strlen(p->package);
        if (strncasecmp(p->package, pkg, m)) continue;
        if (pkg + m == s + len || (pkg + m + 1 == s + len && tolower((unsigned char)pkg[m]) == 'i'))
            return p;
    }
    bad("unknown ispLSI 2000 device or package");
    return NULL;
}

int lsi2_known(const char *name)
{
    return name && !strncasecmp(name, "isplsi2", 7);
}

void lsi2_devices(FILE *out)
{
    for (size_t i = 0; i < NPACKAGES; i++) {
        const lsi2_package_t *p = &lsi2_packages[i];
        const lsi2_die_t *d = &lsi2_dies[p->die];
        fprintf(out, "%s\t%u\t%u\tdecode,step,export\n", p->name, p->pins,
                d->rows * d->cols + d->extra);
    }
}

/* Grid pins count ball positions in row order, A1 first. */
void lsi2_ball(const char *name, unsigned pin, char *ball, size_t size)
{
    const lsi2_package_t *p = identify(name);
    if (!p || !p->grid || !pin || pin > p->pins) return;
    snprintf(ball, size, "%s%u", ball_rows[(pin - 1) / p->grid], 1 + (pin - 1) % p->grid);
}

/* The speed grades of a part and its die prefix, for project files. */
int lsi2_part(const char *name, const char **prefix, const char **package, const char **speeds)
{
    const lsi2_package_t *p = lsi2_known(name) ? identify(name) : NULL;
    if (!p) return 0;
    *prefix = p->prefix;
    *package = p->package;
    *speeds = p->speeds;
    return 1;
}

typedef struct {
    sim_equations_t *e;
    const lsi2_die_t *d;
    const lsi2_package_t *p;
    const unsigned char *bits;
    unsigned reset;         /* the device reset pin, 0 when there is none */
    int y1clock;            /* Y1 is a clock input, not the reset pin */
    unsigned cell[4 * MAX_GLB], pending[4 * MAX_GLB], count;
    unsigned source[MAX_GLB][16];   /* 1 + GLB output, or 1 + 4 glbs + I/O cell */
    unsigned upper[24], lower[24];  /* the GLBs of each strip */
    unsigned char drain[MAX_IO], output[MAX_IO];
} array_t;

/* JEDEC sweeps the even columns right to left before the odd ones. */
static unsigned fuse(const array_t *a, unsigned row, unsigned col)
{
    unsigned w = a->d->cols, x = col & 1 ? (2 * w - 1 - col) / 2 : (w - 2 - col) / 2;
    return a->bits[row * w + x];
}

static unsigned at(unsigned row, unsigned up, unsigned offset)
{
    return up ? row - offset : row + offset;
}

static unsigned glb_bit(const array_t *a, unsigned g, unsigned r, unsigned c)
{
    const lsi2_glb_t *o = &a->d->glbs[g];
    return fuse(a, at(o->row, o->up, r), o->col + c);
}

static unsigned read_field(const array_t *a, unsigned row, unsigned col, unsigned up,
                           const lsi2_field_t *f)
{
    unsigned v = 0;
    for (unsigned j = 0; j < f->n; j++)
        v = 2 * v + fuse(a, at(row, up, f->pos[j][0]), col + f->pos[j][1]);
    return v;
}

static unsigned gfield(const array_t *a, unsigned g, unsigned f)
{
    const lsi2_glb_t *o = &a->d->glbs[g];
    return read_field(a, o->row, o->col, o->up, &a->d->gfields[f]);
}

static const lsi2_field_t *ifield_of(const array_t *a, unsigned io, unsigned f)
{
    return &a->d->ifields[a->d->ios[io].layout][f];
}

static unsigned ifield(const array_t *a, unsigned io, unsigned f)
{
    const lsi2_io_t *o = &a->d->ios[io];
    return read_field(a, o->row, o->col, o->up, ifield_of(a, io, f));
}

static const lsi2_code_t *lookup(const lsi2_code_t *t, unsigned n, unsigned code)
{
    for (unsigned i = 0; i < n; i++)
        if (t[i].code == code) return &t[i];
    return NULL;
}

static unsigned pin(array_t *a, unsigned p, int output)
{
    char name[16];
    snprintf(name, sizeof(name), "P%u", p);
    const char *ext = "";
    if (!output) {
        for (unsigned i = 0; i < a->e->nsignals; i++)
            if (a->e->signals[i].pin == p && a->e->signals[i].role == SIM_EQ_OUTPUT) ext = "io";
    }
    return eq_signal(a->e, name, ext, p, output ? SIM_EQ_OUTPUT : SIM_EQ_INPUT, 0, 0);
}

static unsigned dedicated(array_t *a, unsigned k, const char *missing)
{
    unsigned p = a->p->dedicated[k];
    if (!p) bad(missing);
    return pin(a, p, 0);
}

static void single(array_t *a, sim_eq_equation_t *q, unsigned signal, int invert)
{
    sim_eq_literal_t lit = {signal, invert};
    eq_add_term(a->e, q, 0, &lit, 1, 0);
}

/* Allocate GLB outputs on first use; a work list lets registered
 * feedback refer to an output before its equation is assembled. */
static unsigned cell(array_t *a, unsigned index)
{
    if (index >= 4 * a->d->nglb) bad("invalid ispLSI 2000 GLB output");
    if (!a->cell[index]) {
        char name[24];
        snprintf(name, sizeof(name), "GLB%c%uQ%u", 'A' + index / 32, index / 4 % 8, index % 4);
        a->cell[index] = 1 + eq_signal(a->e, name, "", 0, SIM_EQ_NODE, 0, 0);
        a->pending[a->count++] = index;
    }
    return a->cell[index] - 1;
}

/* Each block of pool rows carries sixteen wires: the outputs of four
 * GLBs or the pads of sixteen I/O cells, the last first. A switch
 * joins a wire to one input of the upper or lower GLB of its strip. */
static void routing(array_t *a)
{
    const lsi2_die_t *d = a->d;
    unsigned strips = d->cols / 20;
    for (unsigned b = 0; b < d->blocks; b++) {
        unsigned io = d->sources[b] >> 7, group = d->sources[b] & 127;
        for (unsigned sub = 0; sub < d->subs; sub++) {
            unsigned row = d->poolrow + b * d->subs + sub;
            for (unsigned s = 0; s < strips; s++) {
                for (unsigned k = 0; k < 16; k++) {
                    if (fuse(a, row, 20 * s + 2 + k)) continue;
                    unsigned v = d->pool[(b * d->subs + sub) * 16 + k];
                    if (!v) bad("unknown ispLSI 2000 routing switch");
                    unsigned wire = (v - 1) / 2, g = (v - 1) & 1 ? a->lower[s] : a->upper[s];
                    if (a->source[g][k]) bad("multiple ispLSI 2000 routes to one GLB input");
                    a->source[g][k] = 1 + (io ? 4 * d->nglb + 16 * group + 15 - wire
                                              : 4 * (4 * group + (15 - wire) / 4) + (15 - wire) % 4);
                }
            }
        }
    }
}

/* A pad reaches the routing pool directly: the 2000 family has no I/O
 * registers. */
static unsigned pad_input(array_t *a, unsigned io)
{
    if (!lookup(a->d->inputs, a->d->ninputs, ifield(a, io, IF_INPUT)))
        bad("unsupported ispLSI 2000 input mode");
    if (!a->p->bond[io]) bad("ispLSI 2000 logic reads an unbonded I/O cell");
    return pin(a, a->p->bond[io], 0);
}

static unsigned input(array_t *a, unsigned g, unsigned k)
{
    if (k >= 16) {
        unsigned code = gfield(a, g, GF_LOCAL + k - 16);
        for (unsigned i = 0; i < a->d->nlocals; i++) {
            const lsi2_local_t *l = &a->d->locals[i];
            if (l->input != k - 16 || l->code != code) continue;
            if (!l->kind) return cell(a, 4 * g + l->source);
            if (!(l->megablocks >> (g / 8) & 1)) continue;
            return dedicated(a, DED_I0 + l->source, "unbonded ispLSI 2000 dedicated input");
        }
        bad("unverified ispLSI 2000 dedicated input selection");
    }
    unsigned src = a->source[g][k];
    if (!src) bad("unrouted ispLSI 2000 product input");
    if (src <= 4 * a->d->nglb) return cell(a, src - 1);
    return pad_input(a, src - 1 - 4 * a->d->nglb);
}

static int active(const array_t *a, unsigned g, unsigned t)
{
    return !glb_bit(a, g, a->d->enable, t);
}

static int steered(const array_t *a, unsigned g, unsigned t)
{
    for (unsigned j = 0; j < 6; j++)
        if (steer_products[j] == t) return gfield(a, g, GF_STEER + j) != 0;
    return 0;
}

/* The literals of a product; 0 when it is off or contradictory. */
static int literals(array_t *a, unsigned g, unsigned t, sim_eq_literal_t *lit, unsigned *n)
{
    *n = 0;
    if (!active(a, g, t)) return 0;
    for (unsigned k = 0; k < 18; k++) {
        unsigned positive = !glb_bit(a, g, a->d->rails[2 * k], t),
                 negative = !glb_bit(a, g, a->d->rails[2 * k + 1], t);
        if (positive && negative) return 0;
        if (positive || negative) lit[(*n)++] = (sim_eq_literal_t){input(a, g, k), negative};
    }
    return 1;
}

static void product(array_t *a, unsigned g, unsigned t, sim_eq_equation_t *q, int group)
{
    sim_eq_literal_t lit[18];
    unsigned n;
    if (literals(a, g, t, lit, &n)) eq_add_term(a->e, q, group, lit, n, 0);
}

/* A product steered away from the sums: it must be in use. */
static void steered_product(array_t *a, unsigned g, unsigned t, sim_eq_equation_t *q,
                            int group, const char *missing)
{
    if (!steered(a, g, t) || !active(a, g, t)) bad(missing);
    product(a, g, t, q, group);
}

/* Sum j takes any of four product groups, less the steered products. */
static void sum(array_t *a, unsigned g, unsigned j, sim_eq_equation_t *q, int group)
{
    for (unsigned k = 0; k < 4; k++) {
        if (!gfield(a, g, GF_SUM + 4 * j + k)) continue;
        for (unsigned t = groups[k][0]; t < groups[k][1]; t++)
            if (!steered(a, g, t)) product(a, g, t, q, group);
    }
}

/* Product 19 of one GLB of each megablock can drive its output enable
 * line instead of a register clear. */
static int enable_product(const array_t *a, unsigned g)
{
    return !gfield(a, g, GF_OEPT);
}

static void control(array_t *a, unsigned g, unsigned id)
{
    const lsi2_code_t *c = lookup(a->d->clocks, a->d->nclocks, gfield(a, g, GF_CLOCK));
    if (!c) bad("unsupported ispLSI 2000 register clock");
    sim_eq_equation_t *q = eq_equation(a->e, id, "ck");
    q->negated = c->c;
    if (!c->a)
        steered_product(a, g, 12, q, 0, "missing ispLSI 2000 clock product");
    else if (c->a == 2 && a->reset && a->reset == a->p->dedicated[DED_Y1])
        bad("ispLSI 2000 Y1 is the reset pin");
    else
        single(a, q, dedicated(a, DED_Y0 + c->a - 1, "unbonded ispLSI 2000 clock pin"), 0);

    unsigned clear = gfield(a, g, GF_CLEAR);
    if (!clear) bad("unsupported ispLSI 2000 register clear");
    if (clear == 3 && !a->reset) return;
    q = eq_equation(a->e, id, "ar");
    if (a->reset) single(a, q, pin(a, a->reset, 0), 1);
    if (clear == 3) return;
    if (clear == 1 && enable_product(a, g)) bad("ispLSI 2000 clear product drives an output enable");
    steered_product(a, g, clear == 2 ? 12 : 19, q, 0, "missing ispLSI 2000 clear product");
}

/* An output takes the four products of its fast path or a sum, which
 * can be XORed with a product, inverted or XORed with the next sum,
 * then passes the register or bypasses it. */
static void logic(array_t *a, unsigned index)
{
    unsigned g = index / 4, o = index % 4, id = a->cell[index] - 1, j = 3 - o;
    unsigned mode = gfield(a, g, GF_MODE + o);
    if (!mode) bad("unsupported ispLSI 2000 output mode");
    int reg = mode == 3;
    int fast = reg ? !gfield(a, g, GF_DATA + o) : mode == 1;
    sim_eq_equation_t *q = eq_equation(a->e, id, reg ? "d" : "");
    if (fast) {
        for (unsigned t = fast_first[o]; t < fast_first[o] + 4; t++)
            product(a, g, t, q, 0);
    } else {
        unsigned xor_mode = gfield(a, g, GF_XOR + o), first = fast_first[o];
        sum(a, g, j, q, 0);
        if (xor_mode == 1 && !steered(a, g, first))
            q->negated = 1;
        else if (xor_mode == 1) {
            q->ngroups = 2;
            steered_product(a, g, first, q, 1, "missing ispLSI 2000 XOR product");
        } else if (xor_mode == 2) {
            q->ngroups = 2;
            sum(a, g, (j + 3) % 4, q, 1);
        } else if (xor_mode != 3)
            bad("unsupported ispLSI 2000 XOR mode");
    }
    if (reg) control(a, g, id);
}

static unsigned enable_glb(const array_t *a, unsigned mb)
{
    unsigned found = 0;
    for (unsigned g = 8 * mb; g < 8 * mb + 8 && g < a->d->nglb; g++) {
        if (!enable_product(a, g)) continue;
        if (found) bad("multiple ispLSI 2000 products drive one output enable");
        found = 1 + g;
    }
    if (!found) bad("missing ispLSI 2000 output enable product");
    return found - 1;
}

/* Open drain: by default an open-drain output is marked and shown with
 * OE = OE & !output; 1 marks it only (a project that carries the pad
 * setting), 2 writes the enable only (a project whose fitter cannot set
 * the pad). */
static int g_native_drain;

void lsi2_native_drain(int on) { g_native_drain = on; }

int lsi2_drain_marked(void) { return g_native_drain == 1; }

/* The enable of an open-drain pad, ANDed with the low level of its data
 * (the GLB output, through the polarity). */
static void drain_enable(array_t *a, unsigned id, const lsi2_code_t *oe, unsigned data, int invert)
{
    sim_eq_equation_t *q = eq_equation(a->e, id, "oe");
    sim_eq_literal_t low = {data, !invert}, lit[19];
    eq_note(a->e, "An open-drain output is shown with OE = OE & !output.");
    if (oe->a == 1) {
        eq_add_term(a->e, q, 0, &low, 1, 0);
        return;
    }
    if (oe->a == 2) {
        lit[0] = (sim_eq_literal_t){dedicated(a, DED_GOE0 + oe->b, "unbonded ispLSI 2000 output enable"),
                                    oe->c};
        lit[1] = low;
        eq_add_term(a->e, q, 0, lit, 2, 0);
        return;
    }
    /* An inverted product becomes one term per literal. */
    unsigned g = enable_glb(a, oe->b), n;
    if (!steered(a, g, 19) || !active(a, g, 19)) bad("missing ispLSI 2000 output enable product");
    int on = literals(a, g, 19, lit, &n);
    if (!oe->c && on) {
        lit[n] = low;
        eq_add_term(a->e, q, 0, lit, n + 1, 0);
    } else if (oe->c && !on) {
        eq_add_term(a->e, q, 0, &low, 1, 0);
    } else if (oe->c) {
        for (unsigned i = 0; i < n; i++) {
            sim_eq_literal_t pair[2] = {lit[i], low};
            pair[0].negated = !pair[0].negated;
            eq_add_term(a->e, q, 0, pair, 2, 0);
        }
    }
}

/* Each I/O cell takes one output of one GLB of its megablock: the
 * route code picks the GLB, the cell's position the output. */
static void outputs(array_t *a)
{
    const lsi2_die_t *d = a->d;
    for (unsigned io = 0; io < d->nio; io++) {
        const lsi2_io_t *c = &d->ios[io];
        const lsi2_code_t *oe = lookup(d->oes, d->noes, ifield(a, io, IF_ENABLE));
        if (!oe) bad("unsupported ispLSI 2000 output enable");
        /* A cell that never drives leaves its route at an idle code. */
        if (!oe->a) continue;
        unsigned route = ifield(a, io, IF_ROUTE);
        const lsi2_code_t *s = NULL;
        for (unsigned i = 0; i < d->nselects && !s; i++)
            if (d->selects[i].code == route && d->selects[i].a == c->group) s = &d->selects[i];
        if (!s) bad("unsupported ispLSI 2000 output route");
        const lsi2_code_t *pol = lookup(d->polarity, d->npolarity, ifield(a, io, IF_POLARITY));
        if (!pol) bad("unsupported ispLSI 2000 output polarity");
        if (!a->p->bond[io]) bad("ispLSI 2000 output on an unbonded I/O cell");
        unsigned mb = io / d->mbios, g = 8 * mb + s->b;
        if (g >= d->nglb) bad("invalid ispLSI 2000 output route");
        unsigned id = pin(a, a->p->bond[io], 1), data = cell(a, 4 * g + c->output);
        a->output[io] = 1;
        single(a, eq_equation(a->e, id, ""), data, pol->a);
        if (a->drain[io]) {
            if (g_native_drain != 2) a->e->signals[id].drain = 1;
            if (g_native_drain != 1) {
                drain_enable(a, id, oe, data, pol->a);
                continue;
            }
        }
        if (oe->a == 1) continue;
        sim_eq_equation_t *q = eq_equation(a->e, id, "oe");
        q->negated = oe->c;
        if (oe->a == 2)
            single(a, q, dedicated(a, DED_GOE0 + oe->b, "unbonded ispLSI 2000 output enable"), 0);
        else
            steered_product(a, enable_glb(a, oe->b), 19, q, 0,
                            "missing ispLSI 2000 output enable product");
    }
}

/* Every fuse the layout does not name must be intact, and the bits that
 * every fit leaves alone must hold their value. The open-drain fuse is
 * free only on packages that offer open drain. */
static void unknown_fuses(array_t *a)
{
    const lsi2_die_t *d = a->d;
    unsigned total = d->rows * d->cols;
    unsigned char *known = calloc(total, 1);
    if (!known) fatal_error(ERR_OUT_OF_MEMORY, "ispLSI 2000 layout");
#define MARK(r, c) known[(r) * d->cols + (c)] = 1
    for (unsigned g = 0; g < d->nglb; g++) {
        const lsi2_glb_t *o = &d->glbs[g];
        for (unsigned t = 0; t < 20; t++) {
            for (unsigned k = 0; k < 36; k++)
                MARK(at(o->row, o->up, d->rails[k]), o->col + t);
            MARK(at(o->row, o->up, d->enable), o->col + t);
        }
        for (unsigned f = 0; f < GF_COUNT; f++)
            for (unsigned j = 0; j < d->gfields[f].n; j++)
                MARK(at(o->row, o->up, d->gfields[f].pos[j][0]), o->col + d->gfields[f].pos[j][1]);
    }
    for (unsigned io = 0; io < d->nio; io++) {
        const lsi2_io_t *o = &d->ios[io];
        for (unsigned f = 0; f < IF_COUNT; f++) {
            const lsi2_field_t *x = ifield_of(a, io, f);
            for (unsigned j = 0; j < x->n; j++)
                MARK(at(o->row, o->up, x->pos[j][0]), o->col + x->pos[j][1]);
        }
    }
    for (unsigned k = 0; k < DED_COUNT; k++)
        if (d->dedicated[k].row || d->dedicated[k].col) MARK(d->dedicated[k].row, d->dedicated[k].col);
    if (d->y1reset) MARK(d->y1row, d->y1col);
    for (unsigned r = d->poolrow; r < d->poolrow + d->blocks * d->subs; r++)
        for (unsigned s = 0; s < d->cols / 20; s++)
            for (unsigned k = 0; k < 16; k++)
                MARK(r, 20 * s + 2 + k);
#undef MARK
    for (unsigned r = 0; r < d->rows; r++)
        for (unsigned c = 0; c < d->cols; c++)
            if (!known[r * d->cols + c] && !fuse(a, r, c)) {
                free(known);
                bad("unknown ispLSI 2000 fuse");
            }
    free(known);
    for (unsigned i = 0; i < d->extra; i++)
        if (a->bits[total + i]) bad("unknown ispLSI 2000 fuse");
    for (unsigned i = 0; i < d->nconsts; i++) {
        const lsi2_code_t *k = &d->consts[i];
        for (unsigned n = 0; n < (k->a ? d->nglb : d->nio); n++) {
            const lsi2_field_t *f = k->a ? &d->gfields[k->b] : ifield_of(a, n, k->b);
            unsigned row = k->a ? d->glbs[n].row : d->ios[n].row, col = k->a ? d->glbs[n].col : d->ios[n].col;
            unsigned up = k->a ? d->glbs[n].up : d->ios[n].up;
            if (k->c >= f->n) continue;
            if (!k->a && k->b == IF_DRAIN && a->p->drain) continue;
            if (fuse(a, at(row, up, f->pos[k->c][0]), col + f->pos[k->c][1]) != k->code)
                bad(k->a ? "unverified ispLSI 2000 GLB setting" :
                    k->b == IF_DRAIN ? "unverified ispLSI 2000 open drain" :
                    "unverified ispLSI 2000 I/O cell setting");
        }
    }
}

/* Open drain: a programmed fuse. When every cell, used or not, is open
 * drain, the design took the device-wide option. */
/* The fitter's open-drain option sets the fuse of every I/O cell in use,
 * outputs and inputs, and of no other. */
static int all_drain(const array_t *a)
{
    int outputs = 0;
    for (unsigned io = 0; io < a->d->nio; io++) {
        int used = a->output[io];
        for (unsigned i = 0; i < a->e->nsignals && !used && a->p->bond[io]; i++)
            used = a->e->signals[i].pin == a->p->bond[io];
        if (used && !a->drain[io]) return 0;
        outputs += a->output[io];
    }
    return outputs > 0;
}

/* The device options of the last decoded map, for sim_load_options and
 * the project writer: pull-up and slew of each used pad, open drain of
 * each output, and whether the device-wide open-drain option is on. */
static struct {
    int active, all_drain, drain_package, y1reset, y1clock, y2input;
    unsigned npads, pin[MAX_IO + DED_COUNT];
    unsigned char pull[MAX_IO + DED_COUNT], output[MAX_IO + DED_COUNT], slow[MAX_IO + DED_COUNT],
        drain[MAX_IO + DED_COUNT];
} g_lsi2;

void lsi2_reset(void) { g_lsi2.active = 0; }

int lsi2_active(void) { return g_lsi2.active; }

void lsi2_options(sim_options_t *o)
{
    char key[40];
    snprintf(o->family, sizeof(o->family), "isplsi");
    if (g_lsi2.y1reset) sim_option_add(o, "y1-reset", "%s", g_lsi2.y1clock ? "off" : "on");
    /* On the same dies Y2 is also the ISP clock: an input there needs
     * the fitter's ISP_EXCEPT_Y2. */
    if (g_lsi2.y1reset) sim_option_add(o, "y2-input", "%s", g_lsi2.y2input ? "on" : "off");
    if (g_lsi2.drain_package) sim_option_add(o, "open-drain", "%s", g_lsi2.all_drain ? "on" : "off");
    for (unsigned i = 0; i < g_lsi2.npads; i++) {
        snprintf(key, sizeof(key), "pin %u pull-up", g_lsi2.pin[i]);
        sim_option_add(o, key, "%s", g_lsi2.pull[i] ? "on" : "off");
        if (!g_lsi2.output[i]) continue;
        snprintf(key, sizeof(key), "pin %u slew", g_lsi2.pin[i]);
        sim_option_add(o, key, "%s", g_lsi2.slow[i] ? "slow" : "fast");
        snprintf(key, sizeof(key), "pin %u open-drain", g_lsi2.pin[i]);
        sim_option_add(o, key, "%s", g_lsi2.drain[i] ? "on" : "off");
    }
}

/* Pull-ups: on while the fuse is intact. Slew: slow while the fuse is
 * intact. The dedicated inputs have pull-up fuses at fixed places. */
static void electrical(array_t *a)
{
    const lsi2_die_t *d = a->d;
    memset(&g_lsi2, 0, sizeof(g_lsi2));
    g_lsi2.active = 1;
    g_lsi2.all_drain = all_drain(a);
    g_lsi2.y1reset = d->y1reset != 0;
    g_lsi2.drain_package = a->p->drain != 0;
    g_lsi2.y1clock = a->y1clock;
    for (unsigned i = 0; i < a->e->nsignals; i++)
        if (a->p->dedicated[DED_Y2] && a->e->signals[i].pin == a->p->dedicated[DED_Y2]) g_lsi2.y2input = 1;
    for (unsigned i = 0; i < a->e->nsignals; i++) {
        sim_eq_signal_t *s = &a->e->signals[i];
        if (!s->pin || (s->role != SIM_EQ_INPUT && s->role != SIM_EQ_OUTPUT)) continue;
        int found = 0, pull = 0;
        for (unsigned io = 0; io < d->nio && !found; io++) {
            if (a->p->bond[io] != s->pin) continue;
            found = 1;
            pull = ifield(a, io, IF_PULL) != 0;
            if (s->role == SIM_EQ_OUTPUT) s->slow = (unsigned char)(ifield(a, io, IF_SLEW) != 0);
        }
        for (unsigned k = 0; k < DED_COUNT && !found; k++) {
            if (a->p->dedicated[k] != s->pin) continue;
            if (!d->dedicated[k].row && !d->dedicated[k].col) continue;
            found = 1;
            pull = fuse(a, d->dedicated[k].row, d->dedicated[k].col) != 0;
        }
        if (!found) continue;
        /* The fitter leaves the fuse of the reset pin intact whatever its
         * pull-up option: give the reset pin none. */
        if (s->pin == a->reset) {
            s->termination = 0;
            continue;
        }
        s->termination = pull ? 2 : 0;
        unsigned k = 0;
        while (k < g_lsi2.npads && g_lsi2.pin[k] != s->pin) k++;
        if (k == g_lsi2.npads && k < MAX_IO + DED_COUNT) {
            g_lsi2.pin[g_lsi2.npads++] = s->pin;
            g_lsi2.pull[k] = (unsigned char)pull;
        }
        if (s->role == SIM_EQ_OUTPUT && k < g_lsi2.npads) {
            g_lsi2.output[k] = 1;
            g_lsi2.slow[k] = s->slow != 0;
            g_lsi2.drain[k] = s->drain != 0;
        }
    }
}

int lsi2_decode(sim_equations_t *e, const char *device, const char *description,
                const unsigned char *bits, unsigned count, unsigned pins, int protected_map)
{
    const lsi2_package_t *p = lsi2_known(device) ? identify(device) : NULL;
    for (const char *line = description; line && *line;) {
        const char *s = line + strspn(line, " \t");
        line = strchr(s, '\n');
        if (line) line++;
        if (!strncasecmp(s, "PART NAME", 9)) {
            s += 9;
            s += strspn(s, " \t");
            if (*s != ':') continue;
            s++;
            s += strspn(s, " \t");
        } else if (s != description)
            continue;
        if (!lsi2_known(s)) continue;
        const lsi2_package_t *header = identify(s);
        if ((*device && !p) || (p && p != header)) bad("ispLSI device and header disagree");
        p = header;
    }
    if (!p) return 0;
    const lsi2_die_t *d = &lsi2_dies[p->die];
    array_t *a = calloc(1, sizeof(*a));
    if (!a) fatal_error(ERR_OUT_OF_MEMORY, "ispLSI 2000 decode");
    a->e = e;
    a->d = d;
    a->p = p;
    a->bits = bits;
    if (count != d->rows * d->cols + d->extra || (pins && pins != p->pins && pins != balls(p))) {
        free(a);
        bad("ispLSI fuse count or package mismatch");
    }
    if (protected_map) {
        free(a);
        bad("unsupported ispLSI security or signature field");
    }
    for (unsigned g = 0; g < d->nglb; g++) {
        unsigned s = d->glbs[g].col / 20;
        if (d->glbs[g].up) a->upper[s] = g;
        else a->lower[s] = g;
    }
    a->reset = p->dedicated[DED_RESET];
    /* The 2032 and the 44-pin 2064 can take Y1 as a clock instead;
     * the device then has no reset pin. */
    a->y1clock = d->y1reset && !fuse(a, d->y1row, d->y1col);
    if (a->y1clock) a->reset = 0;
    snprintf(e->device, sizeof(e->device), "%s", p->name);
    e->npins = p->pins;
    unknown_fuses(a);
    for (unsigned io = 0; io < d->nio; io++) {
        a->drain[io] = ifield_of(a, io, IF_DRAIN)->n && !ifield(a, io, IF_DRAIN);
        if (a->drain[io] && !p->drain) bad("unverified ispLSI 2000 open drain");
    }
    routing(a);
    outputs(a);
    for (unsigned j = 0; j < a->count; j++)
        logic(a, a->pending[j]);
    electrical(a);
    free(a);
    return 1;
}
