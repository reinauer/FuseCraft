/* SPDX-License-Identifier: BSD-2-Clause
 * FLASH370 programming images. The routing matrix reads pads and internal
 * macrocell results independently. Polarity and enable affect only the pad.
 */
#include "sim.h"
#include "equations.h"
#include "flash370.h"
#include "flash370_data.h"
#include <ctype.h>

typedef struct {
    unsigned blocks, stride, count, lanes, width, step;
    const char *packages[2];
    const int16_t *routes;
} die_t;

static const die_t dies[] = {{2, 6384, 13274, 36, 4, 1, {"ajy", "ajy"}, routes1},
                             {4, 7140, 28578, 39, 4, 2, {"jy", "jy"}, routes2},
                             {4, 7174, 28724, 39, 4, 1, {"aj", "aj"}, routes3},
                             {8, 7197, 57604, 39, 5, 2, {"agjy", "agjy"}, routes4},
                             {8, 7213, 57732, 39, 5, 1, {"agu", "agu"}, routes5}};

typedef struct {
    unsigned pins, first[16], input[6];
} package_t;

/* Bonded cells are consecutive within each octet. */
static const package_t packages[] = {
    {44, {2, 14, 24, 36}, {10, 11, 13, 32, 33, 35}},
    {44, {40, 8, 18, 30}, {4, 5, 7, 26, 27, 29}},
    {84, {3, 12, 24, 33, 45, 54, 66, 75}, {20, 23, 41, 62, 65, 83}},
    {100, {91, 3, 16, 28, 41, 53, 66, 78}, {11, 15, 36, 61, 65, 86}},
    {160,
     {143, 152, 2, 11, 23, 32, 42, 51, 63, 72, 82, 91, 103, 112, 122, 131},
     {19, 22, 59, 99, 102, 139}}};

static const package_t *package(unsigned n, char code)
{
    return packages + (n == 5 ? 4 : (n >= 3 ? 2 : 0) + (code == 'a'));
}

static unsigned pin_number(const package_t *p, unsigned pads, unsigned index)
{
    if (index >= pads) return p->input[index - pads];
    return (p->first[index / 8] - 1 + index % 8) % p->pins + 1;
}

void flash370_devices(FILE *out)
{
    for (unsigned n = 1; n <= 5; n++) {
        const die_t *d = &dies[n - 1];
        for (int i = 0; i < 2; i++)
            for (const char *c = d->packages[i]; *c; c++)
                fprintf(out, "cy7c37%u%s%c\t%u\t%u\tdecode,step,export\n", n, i ? "i" : "", *c,
                        package(n, *c)->pins, d->count);
    }
}

void flash370_ball(const char *name, unsigned pin, char *ball, size_t size)
{
    unsigned n = (!strcmp(name, "cy7c374g") || !strcmp(name, "cy7c374ig"))   ? 4
                 : (!strcmp(name, "cy7c375g") || !strcmp(name, "cy7c375ig")) ? 5
                                                                             : 0;
    if (!n) return;
    unsigned pads = n == 4 ? 64 : 128;
    for (unsigned i = 0; i < pads + 6; i++)
        if (pin_number(package(n, 'g'), pads, i) == pin) {
            snprintf(ball, size, "%s", n == 4 ? grid4[i] : grid5[i]);
            return;
        }
}

static void bad(const char *why) { fatal_error(ERR_JEDEC_DEVICE, why); }

typedef struct {
    unsigned n, isp;
    char code;
} part_t;

static part_t identify(const char *s)
{
    part_t part = {0};
    if (!strncasecmp(s, "cy7", 3)) s += 3;
    if (strncasecmp(s, "c37", 3) || s[3] < '1' || s[3] > '5') return part;
    part.n = s[3] - '0';
    s += 4;
    if (tolower((unsigned char)*s) == 'i') {
        part.isp = 1;
        s++;
    }
    if (!*s || isspace((unsigned char)*s)) return part;
    unsigned speed = 0;
    int grade = *s == '-';
    if (grade) {
        s++;
        while (isdigit((unsigned char)*s) && speed < 1000)
            speed = 10 * speed + (*s++ - '0');
    }
    part.code = tolower((unsigned char)*s);
    if (!part.code || !strchr(dies[part.n - 1].packages[part.isp], part.code))
        bad("invalid FLASH370 package");
    s++;
    if (grade) {
        int military = !strncasecmp(s, "mb", 2);
        int industrial = tolower((unsigned char)*s) == 'i';
        int commercial = tolower((unsigned char)*s) == 'c';
        int slow = speed == 66 || speed == 83;
        int fast = part.n == 1 ? speed == 110 || speed == 143
                               : speed == 100 || (part.n <= 3 && speed == 125);
        int valid = part.code == 'y' || part.code == 'u' ? military && slow
                    : part.code == 'g'
                        ? (military && slow) || (part.n == 4 && commercial && (slow || fast))
                        : (industrial && slow) || (commercial && (slow || fast));
        if (!valid) bad("invalid FLASH370 ordering code");
        s += military ? 2 : 1;
    }
    if (*s && !isspace((unsigned char)*s)) bad("invalid FLASH370 part suffix");
    return part;
}

static unsigned number(const unsigned char *bits, unsigned width)
{
    unsigned v = 0;
    for (unsigned i = 0; i < width; i++)
        v = 2 * v + bits[i];
    return v;
}

typedef struct {
    const die_t *d;
    const package_t *pkg;
    unsigned n, pads, clocks, reserved;
    unsigned nodes[128], drivers[128], sampled[6];
    unsigned char pad_input[128];
    unsigned input_mode[6], input_clock[6], falling[6];
    const unsigned char *cfg[128], *polarity[8];
    int routes[8][39];
    sim_equations_t *e;
} fabric_t;

static unsigned raw(fabric_t *a, unsigned pad)
{
    if (pad == a->reserved) bad("FLASH370i programming pin used as data");
    unsigned pin = pin_number(a->pkg, a->pads, pad);
    char name[16];
    snprintf(name, sizeof(name), "P%u", pin);
    int output = pad < a->pads && a->drivers[pad];
    return eq_signal(a->e, name, output ? "io" : "", pin, SIM_EQ_INPUT, 0, 0);
}

static unsigned clock_pad(const fabric_t *a, unsigned sel)
{
    static const unsigned index[] = {0, 3, 1, 4};
    return a->clocks == 2 ? 2 + 3 * sel : index[sel];
}

static void wire(sim_equations_t *e, unsigned dest, const char *ext, unsigned src, int neg)
{
    sim_eq_literal_t literal = {src, neg};
    eq_add_term(e, eq_equation(e, dest, ext), 0, &literal, 1, 0);
}

static void input_config(fabric_t *a, const unsigned char *p)
{
    for (unsigned i = 0; i < 6; i++) {
        unsigned index = a->n == 2 && (i == 3 || i == 4) ? 7 - i : i;
        int clock = a->clocks == 2 ? i % 3 == 2 : i % 3 != 2;
        unsigned width = a->clocks == 2 ? !clock : 2;
        a->input_clock[index] = clock_pad(a, number(p, width));
        p += width;
        a->input_mode[index] = number(p, 2);
        p += 2;
        if (clock) a->falling[index] = *p++;
        if (a->input_mode[index] == 3 && a->d->step == 2)
            bad("unverified FLASH370 input latch on CY7C372 or CY7C374");
        if (a->input_mode[index] && !width) bad("unsupported FLASH370 clock pin storage");
    }
}

/* Materialize a sampled input only when it feeds a product. Clock paths
 * always see the raw pin, even when the array sees a sampled copy. */
static unsigned pad_signal(fabric_t *a, unsigned pad)
{
    if (pad < a->pads) return raw(a, pad);
    unsigned i = pad - a->pads;
    if (a->sampled[i]) return a->sampled[i] - 1;
    unsigned value = raw(a, pad);
    unsigned mode = a->input_mode[i], ck = a->input_clock[i];
    if (mode) {
        if (a->n == 3 && a->falling[ck])
            bad("CY7C373 falling-edge or low-transparent input storage is unverified");
        unsigned clock = raw(a, a->pads + ck);
        for (unsigned stage = 0; stage < (mode == 1 ? 2u : 1u); stage++) {
            char name[20];
            snprintf(name, sizeof(name), "IN%u_%u", i, stage);
            unsigned node = eq_signal(a->e, name, "", 0, SIM_EQ_NODE, 0, 0);
            wire(a->e, node, mode == 3 ? "l" : "d", value, 0);
            wire(a->e, node, mode == 3 ? "le" : "ck", clock, a->falling[ck]);
            value = node;
        }
    }
    a->sampled[i] = value + 1;
    return value;
}

static void configure(fabric_t *a, const unsigned char *bits)
{
    const die_t *d = a->d;
    input_config(a, bits + (a->n == 1 ? 12960 : d->blocks * d->stride));
    for (unsigned j = 0; j < d->blocks; j++) {
        const unsigned char *end = bits + (j + 1) * d->stride;
        const unsigned char *p =
            a->n == 1 ? bits + 12768 + j * 96 : bits + j * d->stride + 172 * d->lanes + 192;
        for (unsigned k = j * 16; k < j * 16 + 16; k++) {
            char name[16];
            snprintf(name, sizeof(name), "MC%u", k);
            a->nodes[k] = eq_signal(a->e, name, "", 0, SIM_EQ_NODE, 0, 0);
            a->cfg[k] = p;
            p += a->clocks / 2 + 2;
            if (k % d->step) {
                /* Set: the buried cell stores the pad of its I/O cell
                 * (Warp input registers and latches) instead of its sum. */
                a->pad_input[k] = *p++;
                continue;
            }
            unsigned pad = k / d->step;
            unsigned pin = pin_number(a->pkg, a->pads, pad);
            if (number(p + 1, 2)) {
                snprintf(name, sizeof(name), "P%u", pin);
                a->drivers[pad] = 1 + eq_signal(a->e, name, "", pin, SIM_EQ_OUTPUT, 0, 0);
            }
            p += 3;
        }
        if (a->n == 1) p = bits + 12978 + j * 4;
        a->polarity[j] = p;
        if (number(p + a->clocks, 2)) bad("unsupported FLASH370 asynchronous control polarity");
        p = a->n == 1 ? bits + 12986 + j * 144 : end - d->lanes * d->width;
        unsigned pair = j < d->blocks / 2 ? j : d->blocks - 1 - j;
        for (unsigned i = 0; i < d->lanes; i++, p += d->width) {
            unsigned code = number(p, d->width);
            if (code == (d->width == 4 ? 15u : 30u)) continue;
            int src = d->routes[((pair * d->lanes + i) << d->width) + code];
            if (!src) bad("invalid or unconnected FLASH370 matrix selection");
            a->routes[j][i] = src;
        }
    }
}

static void product(fabric_t *a, unsigned j, const unsigned char *block, unsigned row,
                    sim_eq_equation_t *q)
{
    sim_eq_literal_t terms[39];
    unsigned lanes = a->d->lanes, count = 0;
    const unsigned char *p = block + row * 2 * lanes;
    /* A short on any pair disables the entire row. */
    for (unsigned i = 0; i < lanes; i++)
        if (!(p[2 * i] | p[2 * i + 1])) return;
    for (unsigned i = 0; i < lanes; i++, p += 2) {
        if (p[0] && p[1]) continue;
        int src = a->routes[j][i];
        if (!src) bad("FLASH370 product reads an unused matrix lane");
        unsigned signal = src < 0 ? a->nodes[-src - 1] : pad_signal(a, src - 1);
        terms[count++] = (sim_eq_literal_t){signal, p[0]};
    }
    eq_add_term(a->e, q, 0, terms, count, 0);
}

static void macrocell(fabric_t *a, unsigned j, unsigned k, const unsigned char *block)
{
    unsigned cell = 16 * j + k, node = a->nodes[cell];
    unsigned width = a->clocks / 2;
    const unsigned char *cfg = a->cfg[cell];
    /* 0 D register, 1 latch, 2 T register, 3 combinatorial. */
    unsigned mode = number(cfg + width, 2);
    sim_eq_equation_t *q =
        eq_equation(a->e, node, mode == 3 ? "" : mode == 1 ? "l" : mode == 2 ? "t" : "d");
    const unsigned char *steer = block + 172 * a->d->lanes + 12 * k;
    if (a->pad_input[cell]) {
        for (unsigned s = 0; s < 12; s++)
            if (steer[s]) bad("unsupported FLASH370 buried cell input with product terms");
        if (mode == 3) bad("unsupported FLASH370 combinatorial buried cell input");
        sim_eq_literal_t pad = {raw(a, cell / a->d->step), 0};
        eq_add_term(a->e, q, 0, &pad, 1, 0);
    } else {
        /* Overlapping windows of sixteen terms. Every fourth slot steers
         * together with the next slot. Both ends use a full edge window. */
        unsigned slot = !k ? 0 : k == 15 ? 64 : 4 * k + 2;
        for (unsigned s = 0; s < 12; s++) {
            unsigned stop = slot + (slot % 4 == 0 ? 2 : 1);
            for (; slot < stop; slot++)
                if (steer[s]) product(a, j, block, 3 + slot, q);
        }
    }
    if (mode != 3) {
        static const unsigned order[] = {0, 2, 1, 3};
        unsigned select = number(cfg, width);
        unsigned clock = raw(a, a->pads + clock_pad(a, select));
        unsigned neg = a->polarity[j][width == 1 ? select : order[select]];
        /* Warp 6.3 writes the same image for both enable polarities of a
         * buried input latch; the fits seen all had the block bit clear. */
        if (a->pad_input[cell] && neg) bad("unverified FLASH370 buried input clock polarity");
        wire(a->e, node, mode == 1 ? "le" : "ck", clock, neg);
        product(a, j, block, 2, eq_equation(a->e, node, "ar"));
        product(a, j, block, 83, eq_equation(a->e, node, "ap"));
    }
    if (cell % a->d->step) return;
    unsigned oe = number(cfg + width + 3, 2);
    if (!oe) return;
    unsigned out = a->drivers[cell / a->d->step] - 1;
    wire(a->e, out, "", node, !cfg[width + 2]);
    if (oe != 2) product(a, j, block, (k < 8 ? 0 : 84) + (oe == 3), eq_equation(a->e, out, "oe"));
}

int flash370_decode(sim_equations_t *e, const char *device, const char *header,
                    const char *package_note, const unsigned char *bits, unsigned count,
                    unsigned pins)
{
    part_t p = identify(device), hint = identify(header), pkg = identify(package_note);
    if (!p.n && *device && (hint.n || pkg.n)) bad("FLASH370 device and file header disagree");
    if (!p.n) p = hint.n ? hint : pkg;
    if (!p.n) return 0;
    part_t notes[] = {hint, pkg};
    for (unsigned i = 0; i < 2; i++) {
        part_t x = notes[i];
        if (!x.n) continue;
        if (p.n != x.n || p.isp != x.isp || (p.code && x.code && p.code != x.code))
            bad("FLASH370 device and file header disagree");
        if (x.code) p.code = x.code;
    }
    if (!p.code) bad("FLASH370 requires a package, for example -d cy7c371j");
    fabric_t a = {0};
    a.n = p.n;
    a.e = e;
    a.d = &dies[p.n - 1];
    a.pkg = package(p.n, p.code);
    if (count != a.d->count || (pins && pins != a.pkg->pins))
        bad("FLASH370 fuse count or pin count disagrees with device");
    a.pads = a.d->blocks * 16 / a.d->step;
    a.clocks = p.n < 3 ? 2 : 4;
    a.reserved = p.isp ? a.pads + (p.n < 3 ? 1 : 5) : 999;
    e->npins = a.pkg->pins;
    snprintf(e->device, sizeof(e->device), "cy7c37%u%s%c", p.n, p.isp ? "i" : "", p.code);
    configure(&a, bits);
    /* Build input storage before retaining pointers to equations. */
    for (unsigned j = 0; j < a.d->blocks; j++)
        for (unsigned i = 0; i < a.d->lanes; i++)
            if (a.routes[j][i] > (int)a.pads) pad_signal(&a, a.routes[j][i] - 1);
    for (unsigned j = 0; j < a.d->blocks; j++)
        for (unsigned k = 0; k < 16; k++)
            macrocell(&a, j, k, bits + j * a.d->stride);
    return 1;
}
