/* SPDX-License-Identifier: BSD-2-Clause
 * Single-array MAX 5000. Each pair of logic cells shares an I/O pad.
 * The partner cell can replace its expander pair with pad feedback.
 */
#include "sim.h"
#include "equations.h"
#include "max5000.h"
#include <ctype.h>

typedef struct {
    unsigned cells;
    char package;
} part_t;

static unsigned pin_count(unsigned n) { return 12 + n / 2; }
static unsigned fuse_count(unsigned n) { return n * (40 * n + 180) + 4; }

static part_t identify(const char *name)
{
    part_t part = {0};
    if (!strncasecmp(name, "epm5016", 7))
        part.cells = 16;
    else if (!strncasecmp(name, "epm5032", 7))
        part.cells = 32;
    else
        return part;
    const char *s = name + 7;
    if (!*s || isspace((unsigned char)*s)) return part;
    part.package = tolower((unsigned char)*s++);
    if (!strchr(part.cells == 16 ? "dlps" : "djlps", part.package)) return (part_t){0};
    if (*s && strchr("CcIiMm", *s)) s++;
    if (*s == '-') {
        s++;
        if (!isdigit((unsigned char)*s)) return (part_t){0};
        while (isdigit((unsigned char)*s))
            s++;
    }
    if (*s && !isspace((unsigned char)*s)) return (part_t){0};
    return part;
}

unsigned max5_cells(const char *name)
{
    part_t p = identify(name);
    return p.package ? p.cells : 0;
}

void max5_devices(FILE *out)
{
    for (unsigned n = 16; n <= 32; n *= 2)
        for (const char *s = n == 16 ? "dlps" : "djlps"; *s; s++)
            fprintf(out, "epm50%u%c\t%u\t%u\tdecode,step,export\n", n, *s, pin_count(n),
                    fuse_count(n));
}

/* The POF payload separates feedback columns, two halves of the input
 * matrix, the two configuration banks, clock copies and one spare byte. */
int max5_packet(unsigned cells, unsigned i, const unsigned char *p, unsigned bytes)
{
    if (i >= 7 || bytes < 13) return 0;
    unsigned x = i == 6 ? 255 : i == 5 ? 40 : 0;
    unsigned y = i == 6 ? 254 : i == 5 ? 255 : !i ? 0 : 160 + 16 * ((i - 1) / 2) + (i % 2 ? 0 : 13);
    unsigned cols = i < 5 ? 40 : 1;
    unsigned rows = !i ? cells * 4 : i < 5 && (i % 2) ? 8 : 1;
    unsigned mask = i == 6 ? 255 : i == 5 ? 15 : (1u << (cells / 4)) - 1;
    if (rd16(p) != x || rd16(p + 2) != y || rd16(p + 4) != cols || rd16(p + 6) != rows ||
        rd16(p + 8) != mask || rd16(p + 10) || bytes != 12 + rows * cols)
        return 0;
    return i != 6 || p[12] == 255;
}

int max5_unpack(jed_map_t *map, unsigned n, const char *name, const unsigned char **data)
{
    unsigned count = fuse_count(n), lanes = n / 4;
    map->fuses = malloc(count);
    map->design = malloc(strlen(name) + 1);
    if (!map->fuses || !map->design) {
        jed_free(map);
        return 0;
    }
    strcpy(map->design, name);
    map->pins = pin_count(n);
    map->nfuses = map->qf = count;
    unsigned char *b = map->fuses;
    for (unsigned i = 0; i < n; i++) {
        unsigned bank = i / lanes, bit = i % lanes;
        for (unsigned t = 0; t < 10; t++) {
            unsigned column = 4 * t + bank;
            for (unsigned j = 0; j < 4 * n; j++)
                *b++ = (data[0][column * 4 * n + j] >> bit) & 1;
            for (unsigned h = 1; h <= 3; h += 2)
                for (unsigned j = 0; j < 8; j++)
                    *b++ = (data[h][column * 8 + j] >> bit) & 1;
        }
    }
    for (unsigned i = 0; i < n; i++)
        for (unsigned j = 0; j < 20; j++)
            *b++ = (data[2 + 2 * (j % 2)][4 * (j / 2) + i / lanes] >> (i % lanes)) & 1;
    for (unsigned j = 0; j < 4; j++)
        *b++ = (data[5][0] >> j) & 1;
    return 1;
}

enum { ZERO, ONE, PRODUCT };
typedef struct {
    unsigned n, width, pins, shift;
    int global;
    const unsigned char *bits;
    sim_equations_t *e;
    unsigned cell[32], expand[32][2], out[32], active[32], kind[32][10];
} array_t;

static void bad(const char *why) { fatal_error(ERR_JEDEC_DEVICE, why); }

/* In each quadrant the first pair is swapped. The second group of
 * four, where present, reverses direction. The middle quadrants
 * reverse pair order relative to the two outside quadrants. */
static unsigned cell_number(unsigned n, unsigned i)
{
    unsigned span = n / 4, quadrant = i / span, offset = i % span;
    unsigned base = (quadrant ^ (quadrant >> 1)) * span;
    if (quadrant == 1 || quadrant == 2) base ^= span - 2;
    if (offset >= 4) offset ^= 2;
    if ((offset & 2) == 0) offset ^= 1;
    return 1 + (base ^ offset);
}

static unsigned lead(const array_t *a, unsigned position)
{
    return (position + a->shift + a->pins - 1) % a->pins + 1;
}

static unsigned io_pin(const array_t *a, unsigned i)
{
    unsigned group = a->n / 8;
    unsigned ordinal = cell_number(a->n, i) / 2;
    unsigned bank = ordinal / group;
    return lead(a, 3 + (bank / 2) * (a->pins / 2) + (bank % 2) * (group + 2) + ordinal % group);
}

static unsigned input(array_t *a, unsigned pin, int driven)
{
    char name[16];
    snprintf(name, sizeof(name), "P%u", pin);
    return eq_signal(a->e, name, driven ? "io" : "", pin, SIM_EQ_INPUT, 0, 0);
}

static unsigned dedicated(array_t *a, unsigned i)
{
    static const int offset[] = {-1, 0, 2, 1};
    unsigned pin = lead(a, (i / 4) * a->pins / 2 + offset[i % 4] + a->pins);
    return input(a, pin, 0);
}

static sim_eq_literal_t source(array_t *a, unsigned col)
{
    unsigned line = col / 4;
    if (line >= a->n) return (sim_eq_literal_t){dedicated(a, col / 2 - 2 * a->n), col % 2};
    unsigned i = (line % 4) * (a->n / 4) + line / 4;
    if (col % 4 < 2) {
        if (!a->active[i]) bad("MAX 5000 feedback from an unused cell");
        return (sim_eq_literal_t){a->cell[i], col % 2};
    }
    if (!(cell_number(a->n, i) & 1) && a->kind[i][9] == ZERO) {
        unsigned driver = i ^ 1;
        return (sim_eq_literal_t){input(a, io_pin(a, driver), a->active[driver]), col % 2};
    }
    return (sim_eq_literal_t){a->expand[i][col % 2], 0};
}

static const unsigned char *row(const array_t *a, unsigned i, unsigned t)
{
    return a->bits + (10 * i + t) * a->width;
}

static void product(array_t *a, unsigned i, unsigned t, sim_eq_equation_t *q, int group)
{
    if (a->kind[i][t] == ZERO) return;
    const unsigned char *b = row(a, i, t);
    sim_eq_literal_t lit[144];
    unsigned n = 0;
    for (unsigned k = 0; k < a->width; k++)
        if (!b[k]) lit[n++] = source(a, k);
    eq_add_term(a->e, q, group, lit, n, 0);
}

static void cell(array_t *a, unsigned i)
{
    sim_equations_t *e = a->e;
    unsigned id = a->cell[i], *kind = a->kind[i];
    for (unsigned j = 0; j < 2; j++) {
        sim_eq_equation_t *exp = eq_equation(e, a->expand[i][j], "");
        exp->negated = 1;
        product(a, i, 7 + j, exp, 0);
    }
    if (!a->active[i]) {
        eq_equation(e, id, "");
        return;
    }
    int reg = kind[4] != ZERO;
    int latch = !reg && kind[6] != ONE;
    if (reg != (kind[5] != ZERO)) bad("inconsistent MAX 5000 storage controls");
    sim_eq_equation_t *q = eq_equation(e, id, reg ? "d" : latch ? "l" : "");
    if (latch) {
        e->signals[id].initial = SIM_SEQ_X;
        snprintf(q->comment, sizeof(q->comment), "initial Q unknown");
    }
    q->ngroups = 2;
    for (unsigned t = 1; t <= 3; t++)
        product(a, i, t, q, 0);
    product(a, i, 0, q, 1);
    if (reg || latch) {
        q = eq_equation(e, id, reg ? "ck" : "le");
        if (kind[6] == ZERO) {
            if (!a->global) bad("MAX 5000 storage has no clock");
            sim_eq_literal_t clock = {dedicated(a, 2), 0};
            eq_add_term(e, q, 0, &clock, 1, 0);
        } else {
            if (reg && a->global) bad("MAX 5000 has both local and global clocks");
            product(a, i, 6, q, 0);
        }
        if (reg) {
            for (unsigned t = 4; t <= 5; t++) {
                if (kind[t] == ONE) continue;
                q = eq_equation(e, id, t == 4 ? "ap" : "ar");
                q->negated = 1;
                product(a, i, t, q, 0);
            }
        }
    }
    if (!(cell_number(a->n, i) & 1)) return;
    sim_eq_literal_t data = {id, 0};
    eq_add_term(e, eq_equation(e, a->out[i], ""), 0, &data, 1, 0);
    if (kind[9] != ONE) product(a, i, 9, eq_equation(e, a->out[i], "oe"), 0);
}

int max5_decode(sim_equations_t *e, const char *device, const char *hint, const unsigned char *bits,
                unsigned count, unsigned pins)
{
    part_t part = identify(device), header = identify(hint);
    if (!part.cells && !header.cells) return 0;
    if ((*device && !part.cells) || (part.cells && header.cells && part.cells != header.cells) ||
        (part.package && header.package && part.package != header.package))
        bad("MAX 5000 device and header disagree");
    if (!part.package) part = header;
    if (!part.package) bad("MAX 5000 requires a package");
    unsigned n = part.cells;
    if (count != fuse_count(n) || (pins && pins != pin_count(n)))
        bad("MAX 5000 fuse count or package mismatch");
    array_t a = {0};
    a.n = n;
    a.width = 4 * n + 16;
    a.e = e;
    a.bits = bits;
    e->npins = a.pins = pin_count(n);
    a.shift = (part.package == 'l' || part.package == 'j') ? a.pins / 4 : 0;
    snprintf(e->device, sizeof(e->device), "epm50%u%c", n, part.package);
    for (unsigned k = 0; k < 20 * n; k++)
        if (bits[10 * n * a.width + k] != (k % 20 / 2 != 5))
            bad("unknown MAX 5000 cell configuration");
    for (unsigned k = 1; k <= 3; k++)
        if (bits[count - 1 - k] != bits[count - 1]) bad("MAX 5000 clock copies disagree");
    a.global = !bits[count - 1];
    for (unsigned i = 0; i < n; i++) {
        unsigned cell = cell_number(n, i);
        char name[16];
        snprintf(name, sizeof(name), "LC%u", cell);
        a.cell[i] = eq_signal(e, name, "", 0, SIM_EQ_NODE, 0, 0);
        for (unsigned t = 0; t < 2; t++) {
            snprintf(name, sizeof(name), "EXP%u_%u", cell, t);
            a.expand[i][t] = eq_signal(e, name, "", 0, SIM_EQ_NODE, 0, 0);
        }
        for (unsigned t = 0; t < 10; t++) {
            const unsigned char *b = row(&a, i, t);
            unsigned ones = 0;
            for (unsigned k = 0; k < a.width; k++)
                ones += b[k];
            a.kind[i][t] = !ones ? ZERO : ones == a.width ? ONE : PRODUCT;
            if (t < 7 && ones != a.width) a.active[i] = 1;
        }
        if (a.kind[i][9] == PRODUCT && (!a.active[i] || !(cell & 1)))
            bad("unsupported MAX 5000 enable without a driver");
        if (a.active[i] && (cell & 1)) {
            unsigned pin = io_pin(&a, i);
            snprintf(name, sizeof(name), "P%u", pin);
            a.out[i] = eq_signal(e, name, "", pin, SIM_EQ_OUTPUT, 0, 0);
        }
    }
    for (unsigned i = 0; i < n; i++)
        cell(&a, i);
    return 1;
}
