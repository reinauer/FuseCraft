/* SPDX-License-Identifier: BSD-2-Clause
 * XACT XEPLD images. A word programs one column of several blocks in
 * parallel. Control and product lanes need not have the same bit
 * number. Fast function blocks are decoded with their registers,
 * output enables, feedback and FastInput pins; high-density blocks are
 * refused.
 */
#include "xc7300.h"
#include "equations.h"
#include "sim.h"
#include <stdint.h>
#include <string.h>

typedef enum { SMALL, SIX, EIGHT, TWELVE, A36 } layout_t;

/* A UIM source: a pin (block 0) or the feedback of a cell. */
typedef struct {
    unsigned short slot;
    unsigned char block, cell, pin;
} route_t;

/* Fast function blocks of a package: the pin of each cell (0 if the
 * pad is not bonded), the fast clock and FOE pins in the order the
 * cells select them, and every UIM source seen in the probe fits. */
typedef struct {
    unsigned char blocks;
    unsigned char cells[4][9];
    unsigned char clock[2], foe[2];
    const route_t *routes;
    unsigned nroutes;
} fast_t;

#include "xc7300_fast.h"

typedef struct {
    const char *name;
    unsigned pins;
    layout_t layout;
    unsigned lane;
    const fast_t *fast;
    /* XC7236A: the one measured cell and its input routes. */
    unsigned char outputs[9];
    const unsigned char *slots;
    unsigned char inputs[13];
    /* The FastInput pin of fast block lines 12 to 23, 0 if unverified. */
    const unsigned char *fi;
} package_t;

/* UIM rows of the XC7236A inputs below, relative to word 8192. */
static const unsigned char sa[13] = {15, 14, 13, 12, 11, 9, 8, 7, 6, 5, 4, 3, 2};

/* Measured with XACT 6.0.1 fits that read FastInput pins (NAME.FI),
 * the same on every fast block of a package. 0: never seen, such as
 * pin 1, which the fitter keeps as master reset. Array balls are
 * numbered as by xc73_ball(). */
static const unsigned char fi_pc44[12] = {28, 42, 43, 44, 0, 2, 3, 4, 7, 18, 19, 20};
static const unsigned char fi_7354pc68[12] = {43, 65, 67, 68, 0, 2, 3, 5, 11, 27, 28, 29};
static const unsigned char fi_7372pc68[12] = {0, 64, 65, 66, 67, 68, 2, 3, 4, 5, 6, 0};
static const unsigned char fi_pc84[12] = {79, 80, 81, 82, 83, 84, 2, 3, 4, 5, 6, 7};
static const unsigned char fi_pq160[12] = {11, 13, 15, 17, 18, 19, 22, 23, 24, 26, 28, 30};
static const unsigned char fi_grid[12] = {60, 52, 66, 64, 71, 70, 76, 82, 77, 84, 89, 100};

#define FAST(f) &f, {0}, NULL, {0}
static const package_t packages[] = {
    {"xc7318pc44", 44, SMALL, 2, FAST(fast_xc7318pc44), fi_pc44},
    {"xc7336pc44", 44, SMALL, 1, FAST(fast_xc7336pc44), fi_pc44},
    {"xc7354pc44", 44, SIX, 0, FAST(fast_xc7354pc44), fi_pc44},
    {"xc7354pc68", 68, SIX, 0, FAST(fast_xc7354pc68), fi_7354pc68},
    {"xc7354pc84", 84, SIX, 0, FAST(fast_xc7354pc84), NULL},
    {"xc7372pc68", 68, EIGHT, 0, FAST(fast_xc7372pc68), fi_7372pc68},
    {"xc7372pc84", 84, EIGHT, 0, FAST(fast_xc7372pc84), fi_pc84},
    {"xc73108pc84", 84, TWELVE, 0, FAST(fast_xc73108pc84), fi_pc84},
    {"xc73108pq160", 160, TWELVE, 0, FAST(fast_xc73108pq160), fi_pq160},
    {"xc73108pg144", 144, TWELVE, 0, FAST(fast_xc73108pg144), fi_grid},
    {"xc73108bg225", 225, TWELVE, 0, FAST(fast_xc73108bg225), fi_grid},
    {"xc7236apc44", 44, A36, 1, NULL, {2, 0, 0, 5, 6, 8, 9, 10, 11}, sa,
     {8, 6, 5, 4, 3, 44, 43, 42, 41, 40, 38, 37, 36}, NULL},
};
#define PACKAGES (sizeof(packages) / sizeof(packages[0]))

void xc73_devices(FILE *out)
{
    static const unsigned qf[] = {128960, 243648, 260032, 779136, 128400};
    for (unsigned i = 0; i < PACKAGES; i++) {
        const package_t *p = packages + i;
        fprintf(out, "%s\t%u\t%u\tdecode,step,export\n", p->name, p->pins, qf[p->layout]);
    }
}

void xc73_ball(const char *name, unsigned pin, char *ball, size_t size)
{
    /* Both arrays number the 144 positions of the three outer rings
     * of a 15 by 15 grid in row and column order, as the fitter's
     * pin report lists them. */
    if (strcmp(name, "xc73108pg144") && strcmp(name, "xc73108bg225")) return;
    static const char rows[] = "ABCDEFGHJKLMNPR";
    unsigned n = 0;
    for (unsigned r = 0; r < 15; r++)
        for (unsigned c = 0; c < 15; c++) {
            unsigned ring = r < c ? r : c;
            if (14 - r < ring) ring = 14 - r;
            if (14 - c < ring) ring = 14 - c;
            if (ring < 3 && ++n == pin) snprintf(ball, size, "%c%u", rows[r], c + 1);
        }
}

static const package_t *lookup(const char *name)
{
    for (unsigned i = 0; i < PACKAGES; i++)
        if (!strcasecmp(name, packages[i].name)) return packages + i;
    return NULL;
}

/* A MAKEJED heading includes the speed grade. Raw images always
 * need an explicit target because two parts have the same ID. */
const char *xc73_target(FILE *fp, const char *forced)
{
    int specified = forced && *forced && *forced != '&';
    const package_t *p = specified ? lookup(forced) : NULL;
    if (p) return p->name;
    char header[512];
    size_t n = fread(header, 1, sizeof(header) - 1, fp);
    rewind(fp);
    header[n] = 0;
    const char *s = strchr(header, 2);
    if (!s) return NULL;
    s++;
    s += strspn(s, "\r\n");
    if (strncmp(s, "XC73", 4) && strncmp(s, "XC7236A", 7)) return NULL;
    const char *dash = strchr(s, '-');
    if (!dash || dash - s > 7) return NULL;
    const char *pkg = dash + 1 + strspn(dash + 1, "0123456789");
    char name[32];
    snprintf(name, sizeof(name), "%.*s%.*s", (int)(dash - s), s, (int)strcspn(pkg, "\r\n"), pkg);
    p = lookup(name);
    if (!p || specified) return "unknown or conflicting XEPLD target";
    return p->name;
}

static void bad(const char *message)
{
    fatal_error(ERR_JEDEC_DEVICE, message);
}

#define FULL UINT64_C(0xffffffffffff)

/* Idle control columns, with the signature masked off: four bytes
 * from XACT 5.0 MAKEJED -s, up to eight (the design name) from XACT
 * 6.0.1, one byte per cell. On the 7354 the signature is spread over
 * two planes. The last
 * three columns of several cells also carry package defaults. The
 * fields of the fast blocks are checked separately. */
static uint64_t control(const package_t *p, unsigned b, unsigned m, uint64_t actual)
{
    layout_t type = p->layout;
    uint64_t idle, signature = 0;
    if (type == SMALL) {
        idle = 0xfff000;
        if (b != 1) idle |= 1;
        if (m == 4 || m == 7) idle |= 0x800;
        if (m == 5 || m == 6 || (m == 8 && b == p->lane)) idle &= ~UINT64_C(0x800000);
        if (b == 1 && m <= 8) signature = 255;
    } else if (type == A36) {
        idle = UINT64_C(0xf61e01efe000);
        if (m == 1 && b != 1) idle |= 0x100000;
        if (m == 3 || (m == 1 && (b == 0 || b == 3)) || (m >= 8 && b >= 2) || (m == 7 && b == 2))
            idle |= 0x800;
        if (b == 0 && m <= 4) signature = 255;
        if (b == 1 && m <= 3) idle |= m == 1 ? 511 : 255;
        if (b == 2) idle |= 255;
        if (b == 3 && m <= 2) idle |= 31;
    } else if (b < 2) {
        idle = type == SIX && (m <= 3 || m >= 8) ? FULL : FULL ^ 0x300;
    } else {
        idle = UINT64_C(0xf61e01eff400);
        if (m == 1 || m == 4 || m == 6 || m == 7 || (type == SIX && m == 9 && b == 2))
            idle |= 0x100000;
        if (m == 4 || m == 7 || (b < 4 && m <= 3) || (b == 2 && m >= 8)) idle |= 0x800;
        if (b < 4)
            idle |= 255;
        else if (type == SIX) {
            static const unsigned short sig[2][9] = {
                {0x3c0, 0x3c0, 0x1c0, 0xc0, 0xc0, 0xc0, 0xc0, 0x100, 0x100},
                {0xbc1, 0xbc1, 0x9c1, 0xc1, 0x8c1, 0x8c0, 0xc1, 0x300, 0x300}};
            idle |= b == 4 ? 63 : 62;
            signature = sig[b - 4][m - 1];
        } else if (b == 4)
            idle |= 1;
        else if (b == 5 && m <= 8)
            signature = 255;
    }
    return (idle ^ actual) & ~signature;
}

static unsigned pin(sim_equations_t *e, unsigned number, int role)
{
    char name[16];
    snprintf(name, sizeof(name), "P%u", number);
    return eq_signal(e, name, "", number, role, 0, 0);
}

static unsigned control_row(unsigned m)
{
    return m <= 4 ? 108 - m : 105 - m;
}

/* The five product rows of a cell. The first six cell groups run
 * backwards in memory. */
static unsigned product_row(layout_t type, unsigned m, unsigned k)
{
    unsigned base = m <= 6 ? 96 - 8 * m : 24 + 8 * (m - 7);
    return base + k + (m == 1 && k && (type == SMALL || type == EIGHT));
}

/* The external decoder was a pad-to-pad check of one XC7236A cell;
 * its high-density blocks are otherwise unverified. */
static int legacy_decode(sim_equations_t *e, const package_t *p, const int *words)
{
    unsigned lanes = 4, mask = 15, select = 1u << p->lane;
    uint64_t rows[96] = {0}, config[12][12] = {{0}};
    unsigned source[24] = {0};
    for (unsigned a = 0; a < 65536; a++) {
        if (words[a] < 0) continue;
        unsigned v = words[a] & mask;
        unsigned r = a % 128, col = a / 128;
        if (col >= 64) {
            unsigned line = a % 64 - 32, slot = a / 64 - 128;
            if (!v) continue;
            if (v != select || line >= 24 || source[line]) bad("unsupported XEPLD interconnect");
            for (unsigned i = 0; i < sizeof(p->inputs) && p->inputs[i]; i++)
                if (p->slots[i] == slot) source[line] = p->inputs[i];
            if (!source[line]) bad("unverified XEPLD input route");
        } else if (r >= 96) {
            for (unsigned b = 0; b < lanes; b++)
                if (v & (1u << b)) config[b][r - 96] |= UINT64_C(1) << col;
        } else if (r < 24) {
            if (v) bad("unsupported XEPLD shared product");
        } else {
            if (v & ~select) bad("unsupported XEPLD function block");
            if (v) rows[r] |= UINT64_C(1) << col;
        }
    }
    snprintf(e->device, sizeof(e->device), "%s", p->name);
    e->npins = p->pins;
    for (unsigned m = 1; m <= 9; m++) {
        unsigned c = control_row(m);
        int active = 0;
        for (unsigned b = 0; b < lanes; b++) {
            uint64_t delta = control(p, b, m, config[b][c - 96]);
            if (!delta) continue;
            if (b != p->lane || delta != UINT64_C(0x600000040000))
                bad("unsupported XEPLD cell configuration");
            active = 1;
        }
        unsigned out = p->outputs[m - 1];
        if (active && !out) bad("unbonded XEPLD output");
        for (unsigned j = 0; active && j < 24; j++)
            if (source[j] == out) bad("unsupported XEPLD feedback");
        sim_eq_equation_t *q = NULL;
        if (active) {
            q = eq_equation(e, pin(e, out, SIM_EQ_OUTPUT), "");
            q->negated = 1;
        }
        /* The fifth product field controls the cell. It must be
         * disconnected. */
        for (unsigned k = 0; k < 5; k++) {
            uint64_t row = rows[product_row(A36, m, k)];
            if (!active) {
                if (row) bad("XEPLD product on an inactive cell");
                continue;
            }
            if (k == 4) {
                if (row != FULL) bad("unsupported XEPLD control term");
                continue;
            }
            if (row == FULL) continue;
            sim_eq_literal_t lits[24];
            unsigned n = 0;
            for (unsigned j = 0; j < 24; j++) {
                unsigned pair = (row >> (2 * j)) & 3;
                if (!pair) continue;
                if (!source[j] || pair == 3) bad("invalid XEPLD product input");
                lits[n++] = (sim_eq_literal_t){pin(e, source[j], SIM_EQ_INPUT), pair == 1};
            }
            eq_add_term(e, q, 0, lits, n, 0);
        }
    }
    if (!e->nsignals) bad("empty XEPLD design");
    return 1;
}

/* Product and control lanes of the fast blocks, and the first column
 * of their twelve control bits in the control row of a cell. */
typedef struct {
    unsigned char product, control, column;
} lanes_t;
static const lanes_t small_blocks[4] = {{0, 0, 12}, {2, 2, 12}, {1, 1, 12}, {3, 3, 12}};
static const lanes_t large_blocks[2] = {{0, 3, 0}, {1, 2, 0}};

/* Control bits of a fast block cell (idle: all set; on the wider
 * dies bits 8 and 9 clear):
 *   0, 1  output enable: bit 0 alone set always, bit 1 alone FOE0,
 *         neither FOE1, both a buried cell
 *   2     set: D flip-flop clocked by a fast clock
 *   3     set: fast clock 1, clear: fast clock 0
 *   4     clear: the cell's own block reads the inverted feedback
 *   5     clear: the cell is in use
 *   6     clear: the first product is XORed into the sum of the
 *         other four; set: it presets or resets the register
 *   7     XC7318 and XC7336: set, the output is inverted. Wider dies:
 *         clear, line 11 + m of cell m reads its FastInput pin instead
 *         of the UIM; their outputs are inverted in every fit
 *   8     set: the first product presets, clear: it resets; the
 *         wider dies only preset, with the bit clear
 *   9     unknown, always idle in the fits
 *   10    XC7318 and XC7336: clear, line 11 + m reads its FastInput
 *         pin. Wider dies: unknown, always idle in the fits
 *   11    cells 1 to 3, clear: line 20 + m reads its FastInput pin;
 *         elsewhere it follows the cell number and block use and is
 *         not decoded
 * Every pattern was observed in fits; others are refused. */
enum {
    OE0 = 1, OE1 = 2, REG = 4, CLK1 = 8, LOCAL = 16, USED = 32, CONTROL = 64, INVERT = 128,
    PRESET = 256, FAST_IN = 0x400, FAST_IN2 = 0x800, FIELD = 0x7ff
};

typedef struct {
    unsigned bits, signal, active, pin, enable;
    uint64_t product[5];
} fcell_t;

typedef struct {
    const package_t *p;
    sim_equations_t *e;
    const lanes_t *block;
    unsigned blocks, idle;
    fcell_t cell[4][9];
    unsigned short line[4][24]; /* UIM slot + 1 read by each line */
    unsigned char fi[4][24];    /* or the FastInput pin it reads */
} image_t;

static const route_t *route(const package_t *p, unsigned slot)
{
    for (unsigned i = 0; i < p->fast->nroutes; i++)
        if (p->fast->routes[i].slot == slot) return p->fast->routes + i;
    return NULL;
}

/* The level of a UIM line in block b. A cell's feedback carries its
 * output, inverted for its own block when bit 4 is clear. */
static sim_eq_literal_t line_literal(image_t *im, unsigned b, unsigned j)
{
    if (im->fi[b][j]) {
        /* A pad that is also driven by a cell was not measured. */
        for (unsigned x = 0; x < im->blocks; x++)
            for (unsigned m = 0; m < 9; m++) {
                const fcell_t *c = &im->cell[x][m];
                if (c->active && c->pin == im->fi[b][j] && (c->bits & (OE0 | OE1)) != (OE0 | OE1))
                    bad("unverified XEPLD fast input from an output pad");
            }
        return (sim_eq_literal_t){pin(im->e, im->fi[b][j], SIM_EQ_INPUT), 0};
    }
    const route_t *r = route(im->p, im->line[b][j] - 1u);
    if (!r) bad("unverified XEPLD input route");
    if (!r->block) return (sim_eq_literal_t){pin(im->e, r->pin, SIM_EQ_INPUT), 0};
    if (r->block > im->blocks) bad("unsupported XEPLD function block feedback");
    fcell_t *c = &im->cell[r->block - 1][r->cell - 1];
    if (!c->active) bad("XEPLD feedback from an unused cell");
    int local = r->block == b + 1;
    if (local && (c->bits & LOCAL)) bad("unverified XEPLD local feedback");
    return (sim_eq_literal_t){c->signal, (unsigned char)(local && !(c->bits & LOCAL))};
}

/* Add product k of a cell to an equation group; a fully programmed row
 * is constant 0 and an erased one constant 1. */
static void product(image_t *im, unsigned b, const fcell_t *c, unsigned k, sim_eq_equation_t *q,
                    unsigned group)
{
    uint64_t row = c->product[k];
    if (row == FULL) return;
    sim_eq_literal_t lits[24];
    unsigned n = 0;
    for (unsigned j = 0; j < 24; j++) {
        unsigned pair = (row >> (2 * j)) & 3;
        if (!pair) continue;
        if ((!im->line[b][j] && !im->fi[b][j]) || pair == 3) bad("invalid XEPLD product input");
        lits[n] = line_literal(im, b, j);
        lits[n].negated ^= (unsigned char)(pair == 1);
        n++;
    }
    eq_add_term(im->e, q, group, lits, n, 0);
}

static void cell_equations(image_t *im, unsigned b, unsigned m)
{
    fcell_t *c = &im->cell[b][m];
    const fast_t *f = im->p->fast;
    unsigned bits = c->bits;
    int reg = (bits & REG) != 0;
    sim_eq_equation_t *q = eq_equation(im->e, c->signal, reg ? "d" : "");
    q->negated = (bits & INVERT) != 0;
    for (unsigned k = 1; k < 5; k++) product(im, b, c, k, q, 0);
    if (!(bits & CONTROL)) {
        q->ngroups = 2;
        product(im, b, c, 0, q, 1);
    }
    if (reg) {
        unsigned clock = f->clock[(bits & CLK1) != 0];
        if (!clock) bad("unverified XEPLD fast clock");
        sim_eq_literal_t v = {pin(im->e, clock, SIM_EQ_INPUT), 0};
        eq_add_term(im->e, eq_equation(im->e, c->signal, "ck"), 0, &v, 1, 0);
        if ((bits & CONTROL) && c->product[0] != FULL)
            product(im, b, c, 0, eq_equation(im->e, c->signal,
                                             bits & PRESET || im->idle != FIELD ? "ap" : "ar"), 0);
    }
    if (c->enable) {
        sim_eq_literal_t v = {pin(im->e, c->enable, SIM_EQ_INPUT), 0};
        if (c->signal != pin(im->e, c->pin, SIM_EQ_OUTPUT)) {
            /* A combinational output under an enable reads back its
             * cell, not the pad. */
            sim_eq_literal_t s = {c->signal, 0};
            eq_add_term(im->e, eq_equation(im->e, pin(im->e, c->pin, SIM_EQ_OUTPUT), ""), 0, &s, 1, 0);
        }
        eq_add_term(im->e, eq_equation(im->e, pin(im->e, c->pin, SIM_EQ_OUTPUT), "oe"), 0, &v, 1, 0);
    }
}

static void fast_cell(image_t *im, unsigned b, unsigned m, uint64_t word, const uint64_t *rows)
{
    const lanes_t *l = im->block + b;
    fcell_t *c = &im->cell[b][m];
    unsigned field = (unsigned)(word >> l->column);
    /* The FastInput selects of the block's lines 12 to 20 and 21 to 23. */
    int small = im->p->layout == SMALL;
    unsigned lines[2] = {12 + m, m < 3 ? 21 + m : 0};
    for (unsigned k = 0; k < 2; k++) {
        if (!lines[k] || (field & (k ? FAST_IN2 : small ? FAST_IN : INVERT))) continue;
        unsigned j = lines[k], fi = im->p->fi ? im->p->fi[j - 12] : 0;
        if (!fi) bad("unverified XEPLD fast input");
        if (im->line[b][j]) bad("unsupported XEPLD interconnect");
        im->fi[b][j] = (unsigned char)fi;
    }
    c->bits = field & FIELD;
    /* The larger dies use bit 7 for FastInput; every fit inverts. */
    if (!small) c->bits |= INVERT;
    for (unsigned k = 0; k < 5; k++) c->product[k] = rows[product_row(im->p->layout, m + 1, k)];
    if (c->bits & USED) {
        if ((c->bits ^ im->idle) & FIELD & ~(small ? FAST_IN : 0))
            bad("unsupported XEPLD cell configuration");
        for (unsigned k = 0; k < 5; k++)
            if (c->product[k]) bad("XEPLD product on an inactive cell");
        return;
    }
    unsigned bits = c->bits;
    /* Unused selects stay at their idle level; a combinational cell
     * selects clock 0 and has no control product. */
    int control = (bits & CONTROL) && c->product[0] != FULL;
    if (((bits ^ im->idle) & (small ? 0x200 : 0x600)) ||
        (!(bits & REG) && ((bits & CLK1) || control)) ||
        ((!control || im->idle != FIELD) && ((bits ^ im->idle) & PRESET)))
        bad("unsupported XEPLD cell configuration");
    /* A buried combinational cell that XORs a disconnected first
     * product lends its sum to a neighbour. */
    if ((bits & (OE0 | OE1 | REG | CONTROL)) == (OE0 | OE1) && c->product[0] == FULL)
        bad("unsupported XEPLD product export");
    /* XACT 6 also exports from a register whose own input is constant;
     * the fuses then look like a register fed by the exported sum. */
    if ((bits & (REG | CONTROL)) == REG && c->product[0] == FULL) {
        unsigned k = 1;
        while (k < 5 && c->product[k] == FULL) k++;
        if (k < 5) bad("unsupported XEPLD product export");
    }
    c->active = 1;
    c->pin = im->p->fast->cells[b][m];
    unsigned oe = bits & (OE0 | OE1);
    char name[16];
    if (oe != (OE0 | OE1)) {
        if (!c->pin) bad("unbonded XEPLD output");
        if (oe != OE0) {
            c->enable = im->p->fast->foe[oe == 0];
            if (!c->enable) bad("unverified XEPLD fast output enable");
        }
    }
    if (oe == OE0 || (oe != (OE0 | OE1) && (bits & REG))) {
        c->signal = pin(im->e, c->pin, bits & REG ? SIM_EQ_REGISTERED : SIM_EQ_OUTPUT);
    } else {
        snprintf(name, sizeof(name), "FB%u_%u", b + 1, m + 1);
        c->signal = eq_signal(im->e, name, "", 0, SIM_EQ_NODE, 0, 0);
    }
}

int xc73_decode(sim_equations_t *e, const char *device, const int *words)
{
    static const unsigned width[] = {4, 6, 8, 12, 4};
    const package_t *p = lookup(device);
    if (!p) bad("unknown XEPLD part");
    if (!p->fast) return legacy_decode(e, p, words);
    layout_t type = p->layout;
    unsigned lanes = width[type], mask = (1u << lanes) - 1;
    int large = type != SMALL;
    static image_t im;
    memset(&im, 0, sizeof(im));
    im.p = p;
    im.e = e;
    im.block = large ? large_blocks : small_blocks;
    im.blocks = p->fast->blocks;
    im.idle = large ? 0x4ff : FIELD;
    unsigned fast = 0, controls = 0;
    for (unsigned b = 0; b < im.blocks; b++) {
        fast |= 1u << im.block[b].product;
        controls |= 1u << im.block[b].control;
    }
    /* Product rows of the fast lanes; control rows of every lane. */
    static uint64_t rows[4][96], config[12][12];
    memset(rows, 0, sizeof(rows));
    memset(config, 0, sizeof(config));
    for (unsigned a = 0; a < 65536; a++) {
        if (words[a] < 0) continue;
        unsigned v = words[a] & mask;
        unsigned r = a % 128, col = a / 128;
        if (col >= 64) {
            /* The UIM has one 64-word row per source. The final three
             * lines in the wider arrays have a different idle value. */
            unsigned line = a % 64 - 32, slot = a / 64 - 128;
            if (large && line >= 21) v ^= mask & ~3u;
            if (!v) continue;
            if (line >= 24 || (v & ~fast)) bad("unsupported XEPLD interconnect");
            for (unsigned b = 0; b < im.blocks; b++) {
                if (!(v >> im.block[b].product & 1)) continue;
                if (im.line[b][line]) bad("unsupported XEPLD interconnect");
                im.line[b][line] = (unsigned short)(slot + 1);
            }
        } else if (r >= 96) {
            for (unsigned b = 0; b < lanes; b++)
                if (v & (1u << b)) config[b][r - 96] |= UINT64_C(1) << col;
        } else if (r < 24 || (type == EIGHT && r == 89)) {
            if (v != (large ? 3u : 0u)) bad("unsupported XEPLD shared product");
        } else {
            if (v & ~fast) bad("unsupported XEPLD function block");
            for (unsigned b = 0; b < im.blocks; b++)
                if (v >> im.block[b].product & 1) rows[b][r] |= UINT64_C(1) << col;
        }
    }
    snprintf(e->device, sizeof(e->device), "%s", p->name);
    e->npins = p->pins;
    for (unsigned m = 0; m < 9; m++) {
        unsigned c = control_row(m + 1) - 96;
        for (unsigned l = 0; l < lanes; l++) {
            uint64_t delta = control(p, l, m + 1, config[l][c]);
            for (unsigned b = 0; b < im.blocks; b++)
                if (im.block[b].control == l) delta &= ~(UINT64_C(0xfff) << im.block[b].column);
            if (delta) bad(controls >> l & 1 ? "unsupported XEPLD cell configuration"
                                             : "unsupported XEPLD block configuration");
        }
        for (unsigned b = 0; b < im.blocks; b++)
            fast_cell(&im, b, m, config[im.block[b].control][c], rows[b]);
    }
    for (unsigned b = 0; b < im.blocks; b++)
        for (unsigned m = 0; m < 9; m++)
            if (im.cell[b][m].active) cell_equations(&im, b, m);
    if (!e->nsignals) bad("empty XEPLD design");
    return 1;
}
