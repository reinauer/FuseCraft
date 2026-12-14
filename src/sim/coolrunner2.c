/* SPDX-License-Identifier: BSD-2-Clause
 * CoolRunner-II. Walk backwards from bonded drivers so that an erased
 * register or an unbonded pad never becomes a spurious port or clock.
 * Package, block geometry and interconnect come from Project Combine.
 */
#include "sim.h"
#include "coolrunner2.h"
#include "equations.h"
#include <ctype.h>

typedef struct {
    const char *name;
    unsigned cells, width, count, choices, special[8];
    const uint8_t *banks;
    const char *const *patterns;
    const int16_t *sources;
} die_t;

typedef struct {
    uint16_t pin;
    char ball[8];
} bond_t;

typedef struct {
    const die_t *die;
    const char *code;
    unsigned pins;
    const bond_t *bond;
} package_t;

#include "coolrunner2_data.h"
#define PACKAGES (sizeof(packages) / sizeof(*packages))

void cr2_devices(FILE *out)
{
    for (unsigned i = 0; i < PACKAGES; i++) {
        const package_t *p = &packages[i];
        fprintf(out, "%s%s\t%u\t%u\tdecode,step,export\n", p->die->name, p->code, p->pins,
                p->die->count);
    }
}

static void bad(const char *message) { fatal_error(ERR_JEDEC_DEVICE, message); }

static const package_t *lookup(const char *name, const die_t **die)
{
    if (strncasecmp(name, "xc2c", 4)) return NULL;
    for (unsigned i = 0; i < PACKAGES; i++) {
        const package_t *p = &packages[i];
        size_t len = strlen(p->die->name);
        if (strncasecmp(name, p->die->name, len)) continue;
        const char *suffix = name + len;
        if (tolower((unsigned char)*suffix) == 'a' || isdigit((unsigned char)*suffix)) continue;
        *die = p->die;
        if (!*suffix || isspace((unsigned char)*suffix)) return NULL;
        if (*suffix == '-') {
            suffix++;
            while (isdigit((unsigned char)*suffix))
                suffix++;
            if (*suffix == '-') suffix++;
        }
        if (!strncasecmp(suffix, "qfg", 3)) suffix++;
        size_t n = strcspn(suffix, " \t\n\r");
        if (strlen(p->code) == n && !strncasecmp(suffix, p->code, n)) return p;
    }
    bad("unknown CoolRunner-II device or package");
    return NULL;
}

void cr2_ball(const char *name, unsigned pin, char *ball, size_t size)
{
    const die_t *die = NULL;
    const package_t *p = lookup(name, &die);
    if (!p) return;
    for (unsigned i = 0; i <= die->cells; i++)
        if (p->bond[i].pin == pin) {
            snprintf(ball, size, "%s", p->bond[i].ball);
            return;
        }
}

/* Offsets of fields in a JEDEC macrocell record. A buried cell has
 * neither a pad input nor a driver. The large dies mix both sizes. */
typedef struct {
    uint8_t length, inv, ddr, reset, preset, mode, feedback, init, xor_mux;
    uint8_t pad_mux, reg_input, driver, oe, term;
} record_t;
static const record_t small = {27, 1, 4, 5, 7, 9, 13, 26, 17, 11, 15, 19, 20, 24};
static const record_t bonded = {29, 4, 3, 23, 17, 21, 6, 19, 27, 11, 10, 20, 13, 26};
static const record_t buried = {16, 4, 3, 12, 7, 10, 5, 9, 14, 0, 0, 0, 0, 0};

typedef struct {
    const record_t *layout;
    const uint8_t *bits;
    unsigned oe;
    unsigned signal[2];
    unsigned pending, done;
} macrocell_t;

typedef struct {
    const uint8_t *plane;
    int source[40];
} block_t;

typedef struct {
    const die_t *die;
    const package_t *package;
    const uint8_t *global;
    sim_equations_t *e;
    macrocell_t cell[512];
    block_t block[32];
} fabric_t;

static unsigned field(const uint8_t *p, unsigned n)
{
    unsigned v = 0;
    for (unsigned i = 0; i < n; i++)
        v |= (unsigned)p[i] << i;
    return v;
}

static int select_source(const die_t *d, const uint8_t *bits, unsigned row)
{
    unsigned i = 0;
    while (i < d->width && bits[i])
        i++;
    if (i == d->width) return 0; /* VCC */
    for (unsigned k = 0; k < d->choices; k++) {
        const char *pattern = d->patterns[k];
        for (i = 0; i < d->width && bits[i] == pattern[i] - '0'; i++) {
        }
        if (i == d->width) return d->sources[row * d->choices + k];
    }
    bad("unrecognized CoolRunner-II ZIA selection");
    return 0;
}

static void unpack(fabric_t *a, const uint8_t *bits)
{
    const die_t *d = a->die;
    const uint8_t *p = bits;
    for (unsigned j = 0; j < d->cells / 16; j++) {
        block_t *b = &a->block[j];
        for (unsigned row = 0; row < 40; row++, p += d->width)
            b->source[row] = select_source(d, p, row);
        b->plane = p;
        p += 56 * (80 + 16);
        for (unsigned k = j * 16; k < j * 16 + 16; k++) {
            macrocell_t *c = &a->cell[k];
            c->layout = d->cells <= 64 ? &small : d->banks[k] ? &bonded : &buried;
            c->bits = p;
            c->oe = c->layout == &buried ? 15 : field(p + c->layout->oe, 4);
            p += c->layout->length;
        }
    }
    a->global = p;
}

static unsigned pad(fabric_t *a, unsigned k, int input)
{
    const bond_t *b = &a->package->bond[k];
    if (!b->pin) bad("CoolRunner-II input or output on an unbonded pad");
    char name[16];
    snprintf(name, sizeof(name), "P%u", b->pin);
    int readback = input && k < a->die->cells && a->cell[k].oe != 15;
    unsigned id = eq_signal(a->e, name, readback ? "io" : "", b->pin,
                            input ? SIM_EQ_INPUT : SIM_EQ_OUTPUT, 0, 0);
    if (input && k < a->die->cells) {
        const macrocell_t *c = &a->cell[k];
        if (c->layout == &bonded) {
            if (c->bits[5] && !a->global[19]) bad("CoolRunner-II DataGATE input is unsupported");
            unsigned mode = field(c->bits + 8, 2);
            if (mode == 1 || mode == 2) bad("CoolRunner-II reference voltage input is unsupported");
        }
        if (c->bits[c->layout->term])
            a->e->signals[id].termination = a->global[a->die->cells <= 64 ? 13 : 18] ? 2 : 1;
    }
    return id;
}

/* Defer equation construction to a work list. A register can feed
 * itself through another block without recursing through the design. */
static unsigned node(fabric_t *a, unsigned k, int reg)
{
    macrocell_t *c = &a->cell[k];
    if (!(c->pending & (1u << reg))) {
        char name[16];
        snprintf(name, sizeof(name), "%s%u", reg ? "REG" : "SUM", k);
        c->signal[reg] = eq_signal(a->e, name, "", 0, SIM_EQ_NODE, 0, 0);
        c->pending |= 1u << reg;
    }
    return c->signal[reg];
}

static unsigned source(fabric_t *a, int selection)
{
    unsigned k = (unsigned)abs(selection) - 1;
    if (k == a->die->cells) return pad(a, k, 1);
    macrocell_t *c = &a->cell[k];
    unsigned sel = field(c->bits + (selection < 0 ? c->layout->feedback : c->layout->pad_mux), 2);
    if (sel > 1) bad("CoolRunner-II route reads a disabled feedback path");
    if (selection < 0 || sel) return node(a, k, sel);
    return pad(a, k, 1);
}

static void product(fabric_t *a, unsigned mc, unsigned term, sim_eq_equation_t *q, int group)
{
    block_t *b = &a->block[mc / 16];
    const uint8_t *p = b->plane + term * 80;
    sim_eq_literal_t literals[40];
    unsigned n = 0;
    for (unsigned i = 0; i < 40; i++)
        if (!p[i * 2 + 1] && (!p[i * 2] || !b->source[i])) return;
    for (unsigned i = 0; i < 40; i++, p += 2)
        if (b->source[i] && (!p[0] || !p[1]))
            literals[n++] = (sim_eq_literal_t){source(a, b->source[i]), p[0]};
    eq_add_term(a->e, q, group, literals, n, 0);
}

static void connect(fabric_t *a, sim_eq_equation_t *q, unsigned signal, int negated)
{
    sim_eq_literal_t lit = {signal, negated};
    eq_add_term(a->e, q, 0, &lit, 1, 0);
}

static unsigned local(unsigned k) { return 8 + 3 * (k % 16); }

static void logic(fabric_t *a, unsigned k)
{
    macrocell_t *c = &a->cell[k];
    const uint8_t *sum = a->block[k / 16].plane + 56 * 80 + k % 16;
    sim_eq_equation_t *q = eq_equation(a->e, c->signal[0], "");
    for (unsigned t = 0; t < 56; t++)
        if (!sum[16 * t]) product(a, k, t, q, 0);
    unsigned op = field(c->bits + c->layout->xor_mux, 2);
    q->negated = op >= 2;
    if (op == 1 || op == 2) {
        q->ngroups = 2;
        product(a, k, local(k) + 2, q, 1);
    }
}

static void asynchronous(fabric_t *a, unsigned k, unsigned code, int preset)
{
    if (code == 3) return;
    sim_eq_equation_t *q = eq_equation(a->e, a->cell[k].signal[1], preset ? "ap" : "ar");
    if (code == 2) {
        const uint8_t *gsr = a->global + (a->die->cells <= 64 ? 3 : 8);
        if (!gsr[1]) bad("CoolRunner-II register uses disabled global reset");
        connect(a, q, pad(a, a->die->special[3], 1), !gsr[0]);
    } else
        product(a, k, code ? 5 + preset : local(k), q, 0);
}

static void storage(fabric_t *a, unsigned k)
{
    macrocell_t *c = &a->cell[k];
    const uint8_t *v = c->bits;
    const record_t *r = c->layout;
    unsigned mode = field(v + r->mode, 2), id = c->signal[1];
    if (mode == 2 && v[r->ddr]) bad("CoolRunner-II latch with dual-edge clock");
    a->e->signals[id].initial = !v[r->init];
    a->e->signals[id].dual = v[r->ddr];
    sim_eq_equation_t *q = eq_equation(a->e, id, mode == 1 ? "t" : mode == 2 ? "l" : "d");
    if (v[r->ddr] || !v[r->init])
        snprintf(q->comment, sizeof(q->comment), "%sinitial Q=%u",
                 v[r->ddr] ? "dual-edge clock, " : "", !v[r->init]);
    int use_pin = r != &buried && !v[r->reg_input];
    connect(a, q, use_pin ? pad(a, k, 1) : node(a, k, 0), 0);
    unsigned select = r == &small ? v[0] + 2 * v[2] + 4 * v[3] : field(v, 3);
    q = eq_equation(a->e, id, mode == 2 ? "le" : "ck");
    q->negated = v[r->inv];
    if (select < 6) {
        if (select & 1) bad("unverified CoolRunner-II clock code");
        unsigned clk = select / 2;
        if (!a->global[clk]) bad("CoolRunner-II register uses disabled global clock");
        if (clk == 2 && r != &small && !a->global[3])
            bad("CoolRunner-II clock divider is unsupported");
        connect(a, q, pad(a, a->die->special[clk], 1), 0);
    } else
        product(a, k, select == 7 ? 4 : local(k) + 2, q, 0);
    if (mode == 3) product(a, k, local(k) + 2, eq_equation(a->e, id, "ce"), 0);
    asynchronous(a, k, field(v + r->reset, 2), 0);
    asynchronous(a, k, field(v + r->preset, 2), 1);
}

static void output(fabric_t *a, unsigned k)
{
    macrocell_t *c = &a->cell[k];
    unsigned oe = c->oe;
    if (oe == 15) return;
    if (!a->package->bond[k].pin) {
        if (oe != 7) bad("CoolRunner-II driver on an unbonded pad");
        return;
    }
    unsigned out = pad(a, k, 0);
    sim_eq_equation_t *q = eq_equation(a->e, out, "");
    if (oe == 7) return; /* configured ground */
    connect(a, q, node(a, k, !c->bits[c->layout->driver]), 0);
    if (!oe) return;
    if (oe == 8) {
        a->e->signals[out].drain = 1;
        snprintf(q->comment, sizeof(q->comment), "open drain");
        return;
    }
    q = eq_equation(a->e, out, "oe");
    if (oe < 3)
        product(a, k, oe == 1 ? 7 : local(k) + 1, q, 0);
    else if (oe <= 6) {
        unsigned line = oe - 3;
        unsigned mode = field(a->global + (a->die->cells <= 64 ? 5 : 10) + 2 * line, 2);
        if (mode >= 2) bad("unsupported CoolRunner-II global enable source");
        connect(a, q, pad(a, a->die->special[4 + line], 1), !mode);
    } else
        bad("unrecognized CoolRunner-II output enable");
}

int cr2_decode(sim_equations_t *e, const char *device, const char *hint, const unsigned char *bits,
               unsigned count, unsigned pins)
{
    const die_t *forced = NULL, *header = NULL;
    const package_t *pick = lookup(device, &forced), *noted = lookup(hint, &header);
    if (!forced && !header) return 0;
    if ((*device && !forced) || (forced && header && forced != header) ||
        (pick && noted && pick != noted))
        bad("CoolRunner-II device and header disagree");
    if (!pick) pick = noted;
    if (!pick) bad("CoolRunner-II requires an explicit package");
    if (pick->die->count != count || (pins && pick->pins != pins))
        bad("CoolRunner-II fuse count or pin count disagrees with device");
    fabric_t *a = alloc_tracked(sizeof(*a), "CoolRunner-II");
    memset(a, 0, sizeof(*a));
    a->e = e;
    a->package = pick;
    a->die = pick->die;
    e->npins = pick->pins;
    snprintf(e->device, sizeof(e->device), "%s%s", a->die->name, pick->code);
    unpack(a, bits);
    for (unsigned k = 0; k < a->die->cells; k++)
        output(a, k);
    for (int changed = 1; changed;) {
        changed = 0;
        for (unsigned k = 0; k < a->die->cells; k++) {
            macrocell_t *c = &a->cell[k];
            if (c->pending == c->done) continue;
            unsigned todo = c->pending & ~c->done;
            c->done |= todo;
            if (todo & 2) storage(a, k);
            if (todo & 1) logic(a, k);
            changed = 1;
        }
    }
    return 1;
}
