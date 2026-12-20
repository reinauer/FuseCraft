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
    unsigned char cells[12][9];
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
    /* The FastInput pin of fast block lines 12 to 23, 0 if unverified. */
    const unsigned char *fi;
} package_t;

/* Measured with XACT 6.0.1 fits that read FastInput pins (NAME.FI),
 * and with XACT 5.0 for the XC7354 PC84, the same on every fast block
 * of a package. 0: never seen, such as pin 1, which the fitter keeps
 * as master reset. Array balls are numbered as by xc73_ball(). */
static const unsigned char fi_pc44[12] = {28, 42, 43, 44, 0, 2, 3, 4, 7, 18, 19, 20};
static const unsigned char fi_7354pc68[12] = {43, 65, 67, 68, 0, 2, 3, 5, 11, 27, 28, 29};
static const unsigned char fi_7354pc84[12] = {53, 81, 83, 84, 0, 2, 3, 5, 13, 33, 36, 37};
static const unsigned char fi_7372pc68[12] = {0, 64, 65, 66, 67, 68, 2, 3, 4, 5, 6, 0};
static const unsigned char fi_pc84[12] = {79, 80, 81, 82, 83, 84, 2, 3, 4, 5, 6, 7};
static const unsigned char fi_pq160[12] = {11, 13, 15, 17, 18, 19, 22, 23, 24, 26, 28, 30};
static const unsigned char fi_grid[12] = {60, 52, 66, 64, 71, 70, 76, 82, 77, 84, 89, 100};

static const package_t packages[] = {
    {"xc7318pc44", 44, SMALL, 2, &fast_xc7318pc44, fi_pc44},
    {"xc7336pc44", 44, SMALL, 1, &fast_xc7336pc44, fi_pc44},
    {"xc7354pc44", 44, SIX, 0, &fast_xc7354pc44, fi_pc44},
    {"xc7354pc68", 68, SIX, 0, &fast_xc7354pc68, fi_7354pc68},
    {"xc7354pc84", 84, SIX, 0, &fast_xc7354pc84, fi_7354pc84},
    {"xc7372pc68", 68, EIGHT, 0, &fast_xc7372pc68, fi_7372pc68},
    {"xc7372pc84", 84, EIGHT, 0, &fast_xc7372pc84, fi_pc84},
    {"xc73108pc84", 84, TWELVE, 0, &fast_xc73108pc84, fi_pc84},
    {"xc73108pq160", 160, TWELVE, 0, &fast_xc73108pq160, fi_pq160},
    {"xc73108pg144", 144, TWELVE, 0, &fast_xc73108pg144, fi_grid},
    {"xc73108bg225", 225, TWELVE, 0, &fast_xc73108bg225, fi_grid},
    {"xc7236apc44", 44, A36, 1, &fast_xc7236apc44, NULL},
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
/* Product and control lanes of the fast blocks, and the first column
 * of their twelve control bits in the control row of a cell. */
typedef struct {
    unsigned char product, control, column;
} lanes_t;
static const lanes_t small_blocks[4] = {{0, 0, 12}, {2, 2, 12}, {1, 1, 12}, {3, 3, 12}};
static const lanes_t large_blocks[2] = {{0, 3, 0}, {1, 2, 0}};

/* The lane of each high-density block, after the two fast blocks of
 * the wider dies; each block uses one lane for products and controls.
 * Lanes 2 and 3 also hold the control fields of the fast blocks. */
static const unsigned char hd_six[] = {2, 5, 4, 3};
static const unsigned char hd_eight[] = {2, 5, 6, 7, 4, 3};
static const unsigned char hd_twelve[] = {8, 4, 2, 6, 10, 11, 7, 3, 5, 9};
/* The XC7236A has four high-density blocks and no fast block. */
static const unsigned char hd_four[] = {0, 1, 2, 3};

/* Control bits of a fast block cell (idle: all set; on the wider
 * dies bits 8 and 9 clear):
 *   0, 1  output enable: bit 0 alone set always, bit 1 alone FOE0,
 *         neither FOE1, both a buried cell
 *   2     set: D flip-flop clocked by a fast clock
 *   3     set: fast clock 1, clear: fast clock 0
 *   4     clear: the cell's own block reads the inverted feedback
 *   5     clear: the cell is in use
 *   6     clear: the cell exports the sum of its last four products
 *         (and the sum it receives) to the next cell and its own input
 *         is the first product alone; set: the first product presets
 *         or resets the register
 *   7     XC7318 and XC7336: set, the input is inverted before the
 *         register. Wider dies: clear, line 11 + m of cell m reads its
 *         FastInput pin instead of the UIM; their inputs are inverted
 *         in every fit
 *   8     set: the first product presets, clear: it resets; the
 *         wider dies only preset, with the bit clear
 *   9     XC7318 and XC7336, clear: a toggle flip-flop (.T); the
 *         wider dies keep it clear and XACT expands their toggles
 *   10    XC7318 and XC7336: clear, line 11 + m reads its FastInput
 *         pin. Wider dies: bit 10 of the high-density block sharing
 *         the lane
 *   11    cells 1 to 3, clear: line 20 + m reads its FastInput pin;
 *         elsewhere it follows the cell number and block use and is
 *         not decoded
 * Every pattern was observed in fits; others are refused. */
enum {
    OE0 = 1, OE1 = 2, REG = 4, CLK1 = 8, LOCAL = 16, USED = 32, CONTROL = 64, INVERT = 128,
    PRESET = 256, DFF = 0x200, FAST_IN = 0x400, FAST_IN2 = 0x800, FIELD = 0x7ff
};

/* Control word of a high-density cell, as changes from its idle
 * level (the fitter's data sheet names in brackets):
 *   10      the cell is in use
 *   15      the pad of the cell enters the UIM inverted
 *   17, 18  output: 18 alone driven (or by its product enable, see
 *           43), both FOE0, 17 alone FOE1, neither buried
 *   19      the output pad is the inverted register output
 *   20      cell 1: the block is in use; cell 6: the block uses
 *           shared products
 *   21-24   the ALU look-up table of D1 and D2
 *   25-32   shared products 0-4 and 8-10 of the block join D2
 *   33      arithmetic carry in [.ADD]
 *   35, 36  shared products 8-10 gate the previous cell's output
 *           [.SHIFT] or the cell's own output [.FBK] into D2
 *   37-40   shared products 16, 17, 11 and 12 join D1
 *   41, 42  product 0 sets, product 1 resets the register
 *   43, 44  product 2 enables the output
 *   45, 46  the clock: both combinational, 46 alone fast clock 0,
 *           neither fast clock 1, 45 alone product 3
 *   47      the register powers up high [.PRLD]
 * Products 0 to 3 not used as controls form D1 with the shared
 * products of bits 37-40; product 4 and the shared products of bits
 * 25-32 form D2. Every combination was observed in fits. */
#define HB(n) (UINT64_C(1) << (n))
#define HD_FIELD (FULL & ~UINT64_C(0xbff))
#define HD_D2 (UINT64_C(0xff) << 25)
#define HD_D1 (UINT64_C(0xf) << 37)
/* The twelve shared rows of a block, selected by bits 25-32 (D2) and
 * 37-40 (D1); probes gave each cell of a block one distinct row. */
static const unsigned char shared_d2[8] = {0, 1, 2, 3, 4, 8, 9, 10};
static const unsigned char shared_d1[4] = {16, 17, 11, 12};
#define SHARED_ROWS 0x31f1fu

typedef struct {
    unsigned bits, signal, active, pin, enable, hd, reg, negated;
    unsigned polarity;                      /* bit 15: the pin it may invert, or 0 */
    uint64_t delta;
    uint64_t product[5];
} fcell_t;

#define SOURCES 24   /* the probes ANDed up to nine */
typedef struct {
    const package_t *p;
    sim_equations_t *e;
    unsigned blocks, fast, idle;
    const lanes_t *block;
    unsigned char lane[12];                 /* product (and HD control) lane */
    fcell_t cell[12][9];
    unsigned char nsrc[12][24];
    unsigned short src[12][24][SOURCES];    /* UIM slots ANDed on each line */
    unsigned char fi[12][24];               /* or the FastInput pin it reads */
    unsigned uim[12][24];                   /* intermediate of an AND, 0 none */
    unsigned char inverted[256];            /* pads entering the UIM inverted */
    unsigned char fast_pad[256];            /* ... by the bit of a fast pad */
    int mr_input;                           /* pin 1 is a logic input (MRINPUT) */
    uint64_t rows[12][96];
} image_t;

static const route_t *route(const package_t *p, unsigned slot)
{
    for (unsigned i = 0; i < p->fast->nroutes; i++)
        if (p->fast->routes[i].slot == slot) return p->fast->routes + i;
    return NULL;
}

/* The level of one UIM source as block b reads it. A fast cell's
 * feedback carries its output, inverted for its own block when bit 4
 * is clear; a high-density cell feeds its register output back. */
static sim_eq_literal_t source_literal(image_t *im, unsigned b, unsigned slot)
{
    const route_t *r = route(im->p, slot);
    /* Pin 1 as a logic input reached the UIM through slot 21 of the
     * XC7336 (XACT 6.0.1 with MRINPUT). */
    if (!r && slot == 21 && im->mr_input && !strcmp(im->p->name, "xc7336pc44"))
        return (sim_eq_literal_t){pin(im->e, 1, SIM_EQ_INPUT), 0};
    if (!r) bad("unverified XEPLD input route");
    if (!r->block)
        return (sim_eq_literal_t){pin(im->e, r->pin, SIM_EQ_INPUT), (unsigned char)(im->inverted[r->pin] != 0)};
    if (r->block > im->blocks) bad("unsupported XEPLD function block feedback");
    fcell_t *c = &im->cell[r->block - 1][r->cell - 1];
    if (!c->active) bad("XEPLD feedback from an unused cell");
    if (c->hd) return (sim_eq_literal_t){c->signal, 0};
    int local = r->block == b + 1;
    if (local && (c->bits & LOCAL)) bad("unverified XEPLD local feedback");
    return (sim_eq_literal_t){c->signal, (unsigned char)(local && !(c->bits & LOCAL))};
}

/* The level of a UIM line in block b: a FastInput pin, one source,
 * or the AND of several sources, which the data sheet describes and
 * the fitter reports as a "UIM node". */
static sim_eq_literal_t line_literal(image_t *im, unsigned b, unsigned j)
{
    if (im->fi[b][j]) {
        /* A pad that is also driven by a cell was not measured. */
        for (unsigned x = 0; x < im->blocks; x++)
            for (unsigned m = 0; m < 9; m++) {
                const fcell_t *c = &im->cell[x][m];
                int drives = c->hd ? (c->delta >> 17 & 3) != 0 : (c->bits & (OE0 | OE1)) != (OE0 | OE1);
                if (c->active && c->pin == im->fi[b][j] && drives)
                    bad("unverified XEPLD fast input from an output pad");
            }
        return (sim_eq_literal_t){pin(im->e, im->fi[b][j], SIM_EQ_INPUT), 0};
    }
    if (im->nsrc[b][j] == 1) return source_literal(im, b, im->src[b][j][0]);
    if (!im->uim[b][j]) bad("XEPLD interconnect node without its equation");
    return (sim_eq_literal_t){im->uim[b][j] - 1, 0};
}

/* The intermediates of the lines that AND several sources; made before
 * any other equation, which would move in memory as equations are
 * added. */
static void uim_nodes(image_t *im)
{
    for (unsigned b = 0; b < im->blocks; b++)
        for (unsigned j = 0; j < 24; j++) {
            if (im->nsrc[b][j] < 2) continue;
            char name[16];
            snprintf(name, sizeof(name), "UIM%u_%u", b + 1, j);
            unsigned id = eq_signal(im->e, name, "", 0, SIM_EQ_INTERMEDIATE, 0, 0);
            sim_eq_literal_t lits[SOURCES];
            for (unsigned k = 0; k < im->nsrc[b][j]; k++) lits[k] = source_literal(im, b, im->src[b][j][k]);
            eq_add_term(im->e, eq_equation(im->e, id, ""), 0, lits, im->nsrc[b][j], 0);
            im->uim[b][j] = id + 1;
        }
}

/* Append the literals of a product row to lits; 0 for a fully
 * programmed row (constant 0). */
static int row_literals(image_t *im, unsigned b, uint64_t row, sim_eq_literal_t *lits, unsigned *n)
{
    if (row == FULL) return 0;
    for (unsigned j = 0; j < 24; j++) {
        unsigned pair = (row >> (2 * j)) & 3;
        if (!pair) continue;
        if ((!im->nsrc[b][j] && !im->fi[b][j]) || pair == 3) bad("invalid XEPLD product input");
        lits[*n] = line_literal(im, b, j);
        lits[*n].negated ^= (unsigned char)(pair == 1);
        (*n)++;
    }
    return 1;
}

/* Add a product row to an equation group; a fully programmed row is
 * constant 0 and an erased one constant 1. extra is ANDed in. */
static void add_row(image_t *im, unsigned b, uint64_t row, sim_eq_equation_t *q, unsigned group,
                    const sim_eq_literal_t *extra)
{
    sim_eq_literal_t lits[25];
    unsigned n = 0;
    if (extra) lits[n++] = *extra;
    if (row_literals(im, b, row, lits, &n)) eq_add_term(im->e, q, group, lits, n, 0);
}

static void product(image_t *im, unsigned b, const fcell_t *c, unsigned k, sim_eq_equation_t *q,
                    unsigned group)
{
    add_row(im, b, c->product[k], q, group, NULL);
}

/* The register of a cell: clock, set and reset, power-up. The fitter
 * places the polarity before the register, so a set forces the
 * signal high; a negated equation stores the complement. */
static void storage(image_t *im, fcell_t *c, int set_high, int powerup_high)
{
    c->reg = 1;
    im->e->signals[c->signal].initial = (unsigned char)(powerup_high ^ (int)c->negated);
    (void)set_high;
}

static const char *set_ext(const fcell_t *c, int high)
{
    return (high ^ (int)c->negated) ? "ap" : "ar";
}

static void cell_equations(image_t *im, unsigned b, unsigned m)
{
    fcell_t *c = &im->cell[b][m];
    const fast_t *f = im->p->fast;
    unsigned bits = c->bits;
    int reg = (bits & REG) != 0;
    int toggle = im->idle == FIELD && !(bits & DFF);
    sim_eq_equation_t *q = eq_equation(im->e, c->signal, toggle ? "t" : reg ? "d" : "");
    q->negated = (unsigned char)c->negated;
    if (!(bits & CONTROL)) {
        /* Export: the cell's own input is its first product. */
        product(im, b, c, 0, q, 0);
    } else {
        for (unsigned k = 1; k < 5; k++) product(im, b, c, k, q, 0);
        /* The sums exported by the cells before it. */
        for (unsigned x = m; x-- > 0;) {
            const fcell_t *d = &im->cell[b][x];
            if (!d->active || (d->bits & CONTROL)) break;
            for (unsigned k = 1; k < 5; k++) product(im, b, d, k, q, 0);
        }
    }
    if (reg) {
        unsigned clock = f->clock[(bits & CLK1) != 0];
        if (!clock) bad("unverified XEPLD fast clock");
        sim_eq_literal_t v = {pin(im->e, clock, SIM_EQ_INPUT), 0};
        eq_add_term(im->e, eq_equation(im->e, c->signal, "ck"), 0, &v, 1, 0);
        int control = (bits & CONTROL) && c->product[0] != FULL;
        /* The wider dies only preset. Power-up: high, or low under a
         * reset product (data sheet). */
        int high = (bits & PRESET) || im->idle != FIELD;
        if (control) product(im, b, c, 0, eq_equation(im->e, c->signal, set_ext(c, high)), 0);
        storage(im, c, high, !control || high);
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

static void fast_cell(image_t *im, unsigned b, unsigned m, uint64_t word)
{
    const lanes_t *l = im->block + b;
    fcell_t *c = &im->cell[b][m];
    const uint64_t *rows = im->rows[l->product];
    unsigned field = (unsigned)(word >> l->column);
    /* The FastInput selects of the block's lines 12 to 20 and 21 to 23. */
    int small = im->p->layout == SMALL;
    unsigned lines[2] = {12 + m, m < 3 ? 21 + m : 0};
    for (unsigned k = 0; k < 2; k++) {
        if (!lines[k] || (field & (k ? FAST_IN2 : small ? FAST_IN : INVERT))) continue;
        unsigned j = lines[k], fi = im->p->fi ? im->p->fi[j - 12] : 0;
        /* Line 16 reads pin 1 when it is a logic input. */
        if (!fi && j == 16 && im->mr_input) fi = 1;
        if (!fi) bad("unverified XEPLD fast input");
        if (im->nsrc[b][j]) bad("unsupported XEPLD interconnect");
        im->fi[b][j] = (unsigned char)fi;
    }
    /* On the wider dies bit 10 belongs to the high-density block of
     * the lane. */
    unsigned own = small ? FIELD : FIELD & ~FAST_IN;
    c->bits = field & own;
    /* The larger dies use bit 7 for FastInput; every fit inverts. */
    if (!small) c->bits |= INVERT;
    c->negated = (c->bits & INVERT) != 0;
    for (unsigned k = 0; k < 5; k++) c->product[k] = rows[product_row(im->p->layout, m + 1, k)];
    if (c->bits & USED) {
        if ((c->bits ^ im->idle) & own & ~(small ? FAST_IN : 0))
            bad("unsupported XEPLD cell configuration");
        for (unsigned k = 0; k < 5; k++)
            if (c->product[k]) bad("XEPLD product on an inactive cell");
        return;
    }
    unsigned bits = c->bits;
    /* Unused selects stay at their idle level; a combinational cell
     * selects clock 0 and has no control product. */
    int control = (bits & CONTROL) && c->product[0] != FULL;
    if ((!small && ((bits ^ im->idle) & DFF)) || (small && !(bits & REG) && !(bits & DFF)) ||
        (!(bits & REG) && ((bits & CLK1) || control)) ||
        ((!control || im->idle != FIELD) && ((bits ^ im->idle) & PRESET)))
        bad("unsupported XEPLD cell configuration");
    /* Products exported past the last cell of a block. */
    if (m == 8 && !(bits & CONTROL))
        for (unsigned k = 1; k < 5; k++)
            if (c->product[k] != FULL) bad("unsupported XEPLD product export");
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

/* Read the control word of a high-density cell; the products follow
 * once every cell's signal exists. */
static void hd_cell(image_t *im, unsigned b, unsigned m, uint64_t delta)
{
    fcell_t *c = &im->cell[b][m];
    unsigned lane = im->lane[b];
    c->hd = 1;
    for (unsigned k = 0; k < 5; k++) c->product[k] = im->rows[lane][product_row(A36, m + 1, k)];
    if (im->p->layout == A36) {
        /* The XC7236A has no in-use bit; its fits only showed the
         * output enable, the fast clocks and the block flag of cell 1. */
        uint64_t seen = HB(17) | HB(18) | HB(45) | HB(46) | (m == 0 ? HB(20) : 0);
        int rows = 0;
        for (unsigned k = 0; k < 5; k++) rows |= c->product[k] != 0;
        if (delta & ~seen) bad("unverified XEPLD cell configuration");
        if ((delta >> 45 & 3) == 1) bad("unverified XEPLD product clock");
        if (rows || (delta & ~HB(20))) delta |= HB(10);
    }
    c->delta = delta;
    c->pin = im->p->fast->cells[b][m];
    if (delta & HB(15)) {
        /* Cells 1 to 6 of lanes 2 and 3 hold the polarity of the
         * FastInput pins of lines 12 to 17 and 18 to 23 (UIM AND probes
         * on every wider package); other cells that of their pad
         * (probes on two XC73108 PC84 pads). Unprobed: cell 4 of lane 2
         * and cells 4 to 6 of lane 3 of the XC7354. */
        unsigned fip = 0;
        if ((lane == 2 || lane == 3) && m < 6) {
            if (im->p->layout == SIX && (lane == 2 ? m == 3 : m >= 3))
                bad("unverified XEPLD input polarity");
            fip = im->p->fi ? im->p->fi[(lane == 2 ? 0 : 6) + m] : 0;
            if (!fip) bad("unverified XEPLD input polarity");
        }
        c->polarity = fip ? fip : c->pin;
        if (!c->polarity) bad("unbonded XEPLD input");
    }
    if (delta & (HB(12) | HB(13) | HB(14) | HB(16))) bad("unsupported XEPLD input register");
    uint64_t block_bits = (m == 0 || m == 5) ? HB(20) : 0;
    if (!(delta & HB(10))) {
        if (delta & ~(HB(15) | block_bits)) bad("unsupported XEPLD cell configuration");
        for (unsigned k = 0; k < 5; k++)
            if (c->product[k]) bad("XEPLD product on an inactive cell");
        return;
    }
    if (delta & HB(33)) bad("unsupported XEPLD arithmetic carry");
    if (delta & (HB(34) | (HB(20) & ~block_bits)) ||
        (delta & HB(35) && delta & HB(36)) || ((delta >> 43 & 3) == 1 || (delta >> 43 & 3) == 2))
        bad("unsupported XEPLD cell configuration");
    c->active = 1;
    unsigned out = (unsigned)(delta >> 17 & 3);
    unsigned clock = (unsigned)(delta >> 45 & 3);
    int product_oe = (delta >> 43 & 3) == 3;
    c->reg = clock != 3;
    if (product_oe && out != 2) bad("unsupported XEPLD cell configuration");
    if (!c->reg && (delta & (HB(41) | HB(42) | HB(47)))) bad("unsupported XEPLD cell configuration");
    char name[16];
    if (out) {
        if (!c->pin) bad("unbonded XEPLD output");
        if (out == 3 || out == 1) {
            c->enable = im->p->fast->foe[out == 3];
            if (!c->enable) bad("unverified XEPLD fast output enable");
        }
    }
    /* The pad shows the register output unless it is inverted or
     * enabled (a combinational cell then reads back the cell). */
    if (out && !(delta & HB(19)) && (out == 2 && !product_oe ? 1 : c->reg)) {
        c->signal = pin(im->e, c->pin, c->reg ? SIM_EQ_REGISTERED : SIM_EQ_OUTPUT);
    } else {
        snprintf(name, sizeof(name), "FB%u_%u", b + 1, m + 1);
        c->signal = eq_signal(im->e, name, "", 0, SIM_EQ_NODE, 0, 0);
    }
}

/* D1 or D2 of a high-density cell as an intermediate signal, or into
 * group g of q directly. */
static void hd_sum(image_t *im, unsigned b, unsigned m, int two, sim_eq_equation_t *q, unsigned g)
{
    const fcell_t *c = &im->cell[b][m];
    const uint64_t *rows = im->rows[im->lane[b]];
    uint64_t d = c->delta;
    if (!two) {
        static const unsigned control[4] = {41, 42, 43, 45};
        for (unsigned k = 0; k < 4; k++) {
            int used = k == 3 ? (d >> 45 & 3) == 1 : k == 2 ? (d >> 43 & 3) == 3 : (d >> control[k] & 1);
            if (!used) add_row(im, b, c->product[k], q, g, NULL);
        }
        for (unsigned k = 0; k < 4; k++)
            if (d & HB(37 + k)) add_row(im, b, rows[shared_d1[k]], q, g, NULL);
        return;
    }
    add_row(im, b, c->product[4], q, g, NULL);
    sim_eq_literal_t gate = {0, 0};
    int gated = (d & (HB(35) | HB(36))) != 0;
    if (gated) {
        const fcell_t *s = d & HB(36) ? c : m ? &im->cell[b][m - 1] : NULL;
        if (!s || !s->active) bad("unsupported XEPLD shift chain");
        gate.signal = s->signal;
    }
    for (unsigned k = 0; k < 8; k++)
        if (d & HB(25 + k)) add_row(im, b, rows[shared_d2[k]], q, g, gated && k >= 5 ? &gate : NULL);
}

static void hd_equations(image_t *im, unsigned b, unsigned m)
{
    fcell_t *c = &im->cell[b][m];
    uint64_t d = c->delta;
    /* The look-up table: F(D1, D2) for (0,0), (1,0), (0,1), (1,1). */
    unsigned raw = (unsigned)((d ^ UINT64_C(0x1e00000)) >> 21 & 15);
    unsigned f = (raw & 1) | (~raw & 14);
    unsigned id[2] = {0, 0};
    int both = f != 0xe && f != 1 && f != 0xa && f != 5 && f != 0xc && f != 3 && f != 6 &&
               f != 9 && f != 0 && f != 0xf;
    if (both) {
        /* A function of both sums through two intermediates, made
         * before the cell's own equation. */
        char name[48];
        for (int k = 0; k < 2; k++) {
            snprintf(name, sizeof(name), "%s_D%d", im->e->signals[c->signal].name, k + 1);
            id[k] = eq_signal(im->e, name, "", 0, SIM_EQ_INTERMEDIATE, 0, 0);
            hd_sum(im, b, m, k, eq_equation(im->e, id[k], ""), 0);
        }
    }
    sim_eq_equation_t *q = eq_equation(im->e, c->signal, c->reg ? "d" : "");
    switch (f) {
    case 0xe: case 0x1:                 /* OR, NOR */
        hd_sum(im, b, m, 0, q, 0);
        hd_sum(im, b, m, 1, q, 0);
        q->negated = f == 1;
        break;
    case 0xa: case 0x5:                 /* D1, /D1 */
        hd_sum(im, b, m, 0, q, 0);
        q->negated = f == 5;
        break;
    case 0xc: case 0x3:                 /* D2, /D2 */
        hd_sum(im, b, m, 1, q, 0);
        q->negated = f == 3;
        break;
    case 0x6: case 0x9:                 /* XOR, XNOR */
        q->ngroups = 2;
        hd_sum(im, b, m, 0, q, 0);
        hd_sum(im, b, m, 1, q, 1);
        q->negated = f == 9;
        break;
    case 0x0: case 0xf:                 /* GND, VCC */
        q->negated = f == 0xf;
        break;
    default: {
        /* At most three minterms; negate the single one of a NAND form. */
        int ones = 0;
        for (int i = 0; i < 4; i++) ones += f >> i & 1;
        q->negated = ones == 3;
        for (int i = 0; i < 4; i++) {
            if (((f >> i) & 1) == (ones == 3)) continue;
            sim_eq_literal_t lits[2] = {{id[0], !(i & 1)}, {id[1], !(i & 2)}};
            eq_add_term(im->e, q, 0, lits, 2, 0);
        }
    }
    }
    c->negated = q->negated;
    if (c->reg) {
        unsigned clock = (unsigned)(d >> 45 & 3);
        sim_eq_equation_t *k = eq_equation(im->e, c->signal, "ck");
        if (clock == 1) {
            product(im, b, c, 3, k, 0);
        } else {
            unsigned p = im->p->fast->clock[clock == 0];
            if (!p) bad("unverified XEPLD fast clock");
            sim_eq_literal_t v = {pin(im->e, p, SIM_EQ_INPUT), 0};
            eq_add_term(im->e, k, 0, &v, 1, 0);
        }
        if (d & HB(41)) product(im, b, c, 0, eq_equation(im->e, c->signal, set_ext(c, 1)), 0);
        if (d & HB(42)) product(im, b, c, 1, eq_equation(im->e, c->signal, set_ext(c, 0)), 0);
        storage(im, c, 1, (d & HB(47)) != 0);
    }
    unsigned out = (unsigned)(d >> 17 & 3);
    if (!out) return;
    unsigned pad = pin(im->e, c->pin, SIM_EQ_OUTPUT);
    if (c->signal != pad) {
        sim_eq_literal_t s = {c->signal, (unsigned char)((d & HB(19)) != 0)};
        eq_add_term(im->e, eq_equation(im->e, pad, ""), 0, &s, 1, 0);
    }
    if ((d >> 43 & 3) == 3) {
        product(im, b, c, 2, eq_equation(im->e, pad, "oe"), 0);
    } else if (c->enable) {
        sim_eq_literal_t v = {pin(im->e, c->enable, SIM_EQ_INPUT), 0};
        eq_add_term(im->e, eq_equation(im->e, pad, "oe"), 0, &v, 1, 0);
    }
}

int xc73_decode(sim_equations_t *e, const char *device, const int *words)
{
    static const unsigned width[] = {4, 6, 8, 12, 4};
    const package_t *p = lookup(device);
    if (!p) bad("unknown XEPLD part");
    layout_t type = p->layout;
    unsigned lanes = width[type], mask = (1u << lanes) - 1;
    int large = type != SMALL, wide = large && type != A36;
    static image_t im;
    memset(&im, 0, sizeof(im));
    im.p = p;
    im.e = e;
    im.block = large ? large_blocks : small_blocks;
    im.fast = p->fast->blocks;
    im.idle = large ? 0x4ff : FIELD;
    const unsigned char *hd = type == SIX ? hd_six : type == EIGHT ? hd_eight : type == TWELVE ? hd_twelve
                              : type == A36 ? hd_four : NULL;
    im.blocks = im.fast + (type == SIX || type == A36 ? 4 : type == EIGHT ? 6 : type == TWELVE ? 10 : 0);
    unsigned fast = 0, controls = 0;
    for (unsigned b = 0; b < im.blocks; b++) {
        im.lane[b] = b < im.fast ? im.block[b].product : hd[b - im.fast];
        if (b < im.fast) {
            fast |= 1u << im.block[b].product;
            controls |= 1u << im.block[b].control;
        }
    }
    static uint64_t config[12][12];
    memset(config, 0, sizeof(config));
    for (unsigned a = 0; a < 65536; a++) {
        if (words[a] < 0) continue;
        unsigned v = words[a] & mask;
        unsigned r = a % 128, col = a / 128;
        if (col >= 64) {
            /* The UIM has one 64-word row per source. The final three
             * lines in the wider arrays have a different idle value. */
            unsigned line = a % 64 - 32, slot = a / 64 - 128;
            if (wide && line >= 21) v ^= mask & ~3u;
            if (!v) continue;
            if (line >= 24) bad("unsupported XEPLD interconnect");
            for (unsigned b = 0; b < im.blocks; b++) {
                if (!(v >> im.lane[b] & 1)) continue;
                v &= ~(1u << im.lane[b]);
                if (im.nsrc[b][line] == SOURCES) bad("unsupported XEPLD interconnect");
                im.src[b][line][im.nsrc[b][line]++] = (unsigned short)slot;
            }
            if (v) bad("unsupported XEPLD interconnect");
        } else if (r >= 96) {
            for (unsigned b = 0; b < lanes; b++)
                if (v & (1u << b)) config[b][r - 96] |= UINT64_C(1) << col;
        } else {
            /* The fast lanes of the wider dies keep their unused rows
             * (shared rows and the row skipped by cell 1) programmed. */
            if (type == A36 && r < 24 && v) {
                bad("unverified XEPLD shared product");
            } else if (wide && (r < 24 || (type == EIGHT && r == 89))) {
                if ((v & fast) != fast) bad("unsupported XEPLD shared product");
                v &= ~fast;
            } else if (r < 24 && v) {
                bad("unsupported XEPLD shared product");
            }
            for (unsigned l = 0; l < lanes; l++)
                if (v >> l & 1) im.rows[l][r] |= UINT64_C(1) << col;
        }
    }
    /* Lanes without a block (the XC7318 has two) stay erased. */
    unsigned lanes_used = 0;
    for (unsigned b = 0; b < im.blocks; b++) lanes_used |= 1u << im.lane[b];
    for (unsigned l = 0; l < lanes; l++)
        for (unsigned r = 0; r < 96; r++)
            if (!(lanes_used >> l & 1) && im.rows[l][r]) bad("unsupported XEPLD function block");
    /* A high-density lane uses five rows of each group of eight and
     * twelve shared rows. */
    for (unsigned b = im.fast; b < im.blocks; b++)
        for (unsigned r = 0; r < 96; r++)
            if (im.rows[im.lane[b]][r] && (r < 24 ? !(SHARED_ROWS >> r & 1) : r % 8 >= 5))
                bad("unsupported XEPLD shared product");
    /* The master reset pin becomes a logic input (MRINPUT) when bit 11
     * of FB3 cell 9 of the XC7318 and XC7336 (lane 1, column 23) or
     * bit 20 of cell 9 of lane 2 of the XC7354 is clear: XACT 6.0.1
     * fits with MRINPUT ON and OFF differ there only; the XC73108 has
     * no such bit. Pin 1 was then read on line 16 of the PC44 parts. */
    unsigned mr_row = control_row(9) - 96;
    if (type == SMALL) {
        im.mr_input = !(config[1][mr_row] >> 23 & 1);
        config[1][mr_row] |= UINT64_C(1) << 23;
    } else if (type == SIX) {
        im.mr_input = !(config[2][mr_row] >> 20 & 1);
        config[2][mr_row] |= UINT64_C(1) << 20;
        if (im.mr_input && strcmp(p->name, "xc7354pc44")) bad("unverified XEPLD master reset input");
    }
    snprintf(e->device, sizeof(e->device), "%s", p->name);
    e->npins = p->pins;
    int used[12] = {0}, shared[12] = {0};
    for (unsigned m = 0; m < 9; m++) {
        unsigned c = control_row(m + 1) - 96;
        for (unsigned l = 0; l < lanes; l++) {
            uint64_t delta = control(p, l, m + 1, config[l][c]);
            for (unsigned b = 0; b < im.fast; b++)
                if (im.block[b].control == l)
                    delta &= ~((large ? UINT64_C(0xbff) : UINT64_C(0xfff)) << im.block[b].column);
            for (unsigned b = im.fast; b < im.blocks; b++)
                if (im.lane[b] == l) {
                    hd_cell(&im, b, m, delta & HD_FIELD);
                    used[b] |= im.cell[b][m].active;
                    if (m == 0) used[b] |= 2 * ((delta & HB(20)) != 0);
                    if (m == 5) shared[b] = (delta & HB(20)) != 0;
                    delta &= ~HD_FIELD;
                }
            /* XC7354: bit 4 of cell m in lane 4 (FB1) or 5 (FB2) is set
             * when the pad of that fast cell enters the UIM inverted
             * (UIM AND probes on all three packages). */
            if (type == SIX && (l == 4 || l == 5) && (delta & 0x10)) {
                unsigned pad = p->fast->cells[l - 4][m];
                if (!pad) bad("unverified XEPLD input polarity");
                im.fast_pad[pad] = 1;
                delta &= ~UINT64_C(0x10);
            }
            if (delta) bad(controls >> l & 1 ? "unsupported XEPLD cell configuration"
                                             : "unsupported XEPLD block configuration");
        }
        for (unsigned b = 0; b < im.fast; b++)
            fast_cell(&im, b, m, config[im.block[b].control][c]);
    }
    /* The block and shared-product flags follow the cells. */
    for (unsigned b = im.fast; b < im.blocks; b++) {
        int rows = 0;
        for (unsigned r = 0; r < 24; r++) rows |= im.rows[im.lane[b]][r] != 0;
        for (unsigned m = 0; m < 9; m++)
            rows |= (im.cell[b][m].delta & (HD_D1 | HD_D2)) != 0;
        if (type != A36 && ((used[b] & 1) != (used[b] >> 1) || (rows && !shared[b]) ||
                            (shared[b] && !(used[b] & 1))))
            bad("unsupported XEPLD block configuration");
    }
    /* Exported products need a cell in use to receive them. */
    for (unsigned b = 0; b < im.fast; b++)
        for (unsigned m = 0; m < 9; m++) {
            const fcell_t *c = &im.cell[b][m];
            int lends = 0;
            for (unsigned k = 1; k < 5; k++) lends |= c->product[k] != FULL;
            if (c->active && !(c->bits & CONTROL) && lends && (m == 8 || !im.cell[b][m + 1].active))
                bad("unsupported XEPLD product export");
        }
    /* A pad entering the UIM inverted must be one the UIM reads, and
     * the only pad whose polarity the cell may hold that it reads. */
    unsigned char read[256] = {0};
    for (unsigned b = 0; b < im.blocks; b++)
        for (unsigned j = 0; j < 24; j++)
            for (unsigned k = 0; k < im.nsrc[b][j]; k++) {
                const route_t *r = route(p, im.src[b][j][k]);
                if (r && !r->block) read[r->pin] = 1;
            }
    for (unsigned b = im.fast; b < im.blocks; b++)
        for (unsigned m = 0; m < 9; m++) {
            const fcell_t *c = &im.cell[b][m];
            if (!c->polarity) continue;
            if (!read[c->polarity] || (c->pin && c->pin != c->polarity && read[c->pin]))
                bad("unverified XEPLD input polarity");
            im.inverted[c->polarity] = 1;
        }
    for (unsigned pad = 0; pad < 256; pad++)
        if (im.fast_pad[pad]) {
            if (!read[pad]) bad("unverified XEPLD input polarity");
            im.inverted[pad] = 1;
        }
    uim_nodes(&im);
    for (unsigned b = 0; b < im.blocks; b++)
        for (unsigned m = 0; m < 9; m++)
            if (im.cell[b][m].active) {
                if (im.cell[b][m].hd)
                    hd_equations(&im, b, m);
                else
                    cell_equations(&im, b, m);
            }
    if (!e->nsignals) bad("empty XEPLD design");
    return 1;
}
