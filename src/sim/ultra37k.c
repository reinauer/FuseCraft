/* SPDX-License-Identifier: BSD-2-Clause
 * Ultra37000 programming images, CY37032 to CY37512. Every logic block
 * has 39 interconnect lanes, each a one-hot selector, 87 product rows,
 * the product-term steering of FLASH370 and 16 macrocells. The dies
 * differ in the number of blocks, the selector width and how many
 * macrocells reach a pad. Only measured selector positions decode.
 */
#include "sim.h"
#include "equations.h"
#include "ultra37k.h"
#include <ctype.h>

typedef struct {
    unsigned cells;
    const char *name;    /* package and its code: "p100a" */
    unsigned volts;      /* 1 for 5 V parts, 2 for 3.3 V parts */
    unsigned pins;       /* pin numbers, ball positions for a grid */
    unsigned balls;      /* the pin count Warp writes */
    unsigned grid;       /* columns of a ball grid, 0 when numbered */
    const int16_t *bond; /* the input cells, the clocks c0 to c3, the pads */
} u37_package_t;

#include "ultra37k_data.h"

typedef struct {
    unsigned cells, blocks, count, width, ios;
    const int16_t *routes;
    const unsigned char *iocells;
    const signed char *fields; /* input cell of each field after the blocks */
} die_t;

static const die_t dies[] = {{32, 2, 15034, 9, 16, routes32, iocells32, fields32},
                             {64, 4, 30348, 11, 16, routes64, iocells64, fields64},
                             {128, 8, 63784, 21, 16, routes128, iocells128, fields128},
                             {192, 12, 98792, 28, 12, routes192, iocells192, fields192},
                             {256, 16, 136704, 36, 12, routes256, iocells256, fields256},
                             {384, 24, 214400, 46, 12, routes384, iocells384, fields384},
                             {512, 32, 304576, 61, 12, routes512, iocells512, fields512}};

/* Offsets within a block. */
enum { ROW = 78, STEER = 6786, CONFIG = 6978, OES = 7090 };
enum { ROW_OE = 80, ROW_RESET = 84, ROW_PRESET = 85, ROW_CLOCK = 86 };
enum { INPUTS = 6 };

static void bad(const char *why) { fatal_error(ERR_JEDEC_DEVICE, why); }

static unsigned stride(const die_t *d) { return OES + 3 * d->ios + 11 + 39 * d->width + 1; }

static const die_t *die_of(unsigned cells)
{
    for (size_t i = 0; i < sizeof(dies) / sizeof(dies[0]); i++)
        if (dies[i].cells == cells) return &dies[i];
    return NULL;
}

typedef struct {
    unsigned cells, pins, volts; /* volts 0 when unknown */
    char code[4];
} part_t;

static const char *const codes[] = {"bg", "bb", "ba", "a", "j", "y", "n", "u"};

static int end_of(const char *s) { return !*s || isspace((unsigned char)*s); }

/* "cy37064vp100bb", "CY37064VP100-100BBC", "c37064v" or "cy37064p100". */
static part_t identify(const char *s)
{
    part_t part = {0, 0, 0, ""};
    s += strspn(s, " \t\r\n");
    if (!strncasecmp(s, "cy", 2)) s += 2;
    else if (tolower((unsigned char)*s) == 'c') s++;
    else return part;
    if (strncmp(s, "37", 2) || !isdigit((unsigned char)s[2]) || !isdigit((unsigned char)s[3]) ||
        !isdigit((unsigned char)s[4]) || isdigit((unsigned char)s[5]))
        return part;
    unsigned cells = 100u * (unsigned)(s[2] - '0') + 10u * (unsigned)(s[3] - '0') + (unsigned)(s[4] - '0');
    if (!die_of(cells)) return part;
    s += 5;
    part.cells = cells;
    part.volts = 1;
    if (tolower((unsigned char)*s) == 'v') {
        part.volts = 2;
        s++;
    }
    if (end_of(s)) {
        if (part.volts == 1) part.volts = 0; /* "c37064" names the die only */
        return part;
    }
    if (tolower((unsigned char)*s) != 'p' || !isdigit((unsigned char)s[1])) bad("invalid Ultra37000 package");
    for (s++; isdigit((unsigned char)*s) && part.pins < 1000; s++)
        part.pins = 10 * part.pins + (unsigned)(*s - '0');
    int grade = *s == '-';
    if (grade) {
        if (!isdigit((unsigned char)*++s)) bad("invalid Ultra37000 speed grade");
        while (isdigit((unsigned char)*s))
            s++;
    }
    if (end_of(s)) {
        if (grade) bad("invalid Ultra37000 package");
        return part;
    }
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]) && !*part.code; i++) {
        size_t n = strlen(codes[i]);
        if (!strncasecmp(s, codes[i], n)) {
            snprintf(part.code, sizeof(part.code), "%s", codes[i]);
            s += n;
        }
    }
    if (!*part.code) bad("invalid Ultra37000 package");
    if (grade) {
        if (!strncasecmp(s, "mb", 2)) s += 2;
        else if (tolower((unsigned char)*s) == 'c' || tolower((unsigned char)*s) == 'i') s++;
        else bad("invalid Ultra37000 temperature range");
    }
    if (!end_of(s)) bad("invalid Ultra37000 part suffix");
    return part;
}

/* The last line of a Warp header names the part ("cy37064p100"). */
static part_t identify_header(const char *s)
{
    const char *line = s, *nl;
    while ((nl = strchr(line, '\n')) != NULL && nl[1])
        line = nl + 1;
    return identify(line);
}

static unsigned package_pins(const u37_package_t *k)
{
    unsigned n = 0;
    for (const char *s = k->name + 1; isdigit((unsigned char)*s); s++)
        n = 10 * n + (unsigned)(*s - '0');
    return n;
}

static const char *package_code(const u37_package_t *k)
{
    const char *s = k->name + 1;
    while (isdigit((unsigned char)*s))
        s++;
    return s;
}

/* The package of a part; *count says how many packages match. */
static const u37_package_t *find_package(const part_t *p, unsigned *count)
{
    const u37_package_t *found = NULL;
    *count = 0;
    for (size_t i = 0; i < sizeof(u37_packages) / sizeof(u37_packages[0]); i++) {
        const u37_package_t *k = &u37_packages[i];
        if (k->cells != p->cells || (p->volts && !(k->volts & p->volts))) continue;
        if (p->pins && package_pins(k) != p->pins) continue;
        if (*p->code && strcmp(package_code(k), p->code)) continue;
        if (!found) found = k;
        ++*count;
    }
    return found;
}

void ultra37k_devices(FILE *out)
{
    for (size_t i = 0; i < sizeof(u37_packages) / sizeof(u37_packages[0]); i++) {
        const u37_package_t *k = &u37_packages[i];
        for (unsigned v = 1; v <= 2; v++)
            if (k->volts & v)
                fprintf(out, "cy37%03u%s%s\t%u\t%u\tdecode,step,export\n", k->cells, v == 2 ? "v" : "",
                        k->name, k->pins, die_of(k->cells)->count);
    }
}

static const char *const rows[] = {"A", "B", "C", "D", "E", "F", "G", "H", "J",  "K",  "L",  "M",  "N",
                                   "P", "R", "T", "U", "V", "W", "Y", "AA", "AB", "AC", "AD", "AE", "AF"};

/* Grid pins count ball positions in row order, A1 first. */
void ultra37k_ball(const char *name, unsigned pin, char *ball, size_t size)
{
    part_t p = identify(name);
    unsigned count;
    const u37_package_t *k = p.cells && *p.code ? find_package(&p, &count) : NULL;
    if (!k || count != 1 || !k->grid || !pin || pin > k->pins) return;
    snprintf(ball, size, "%s%u", rows[(pin - 1) / k->grid], 1 + (pin - 1) % k->grid);
}

typedef struct {
    const die_t *d;
    const u37_package_t *pkg;
    sim_equations_t *e;
    const unsigned char *bits;
    unsigned pads, stride;
    unsigned nodes[512];
    unsigned drivers[384];
    int routes[32][39];
    unsigned input[INPUTS]; /* 1 + the signal an input cell gives the array */
    unsigned mode[INPUTS];  /* 0 direct, else stored */
    unsigned clock[INPUTS]; /* clock of a stored input */
    unsigned falling[4];    /* edge of each clock for the input cells */
} fabric_t;

static unsigned raw_pin(fabric_t *a, unsigned pin, int output)
{
    char name[16];
    snprintf(name, sizeof(name), "P%u", pin);
    return eq_signal(a->e, name, output ? "io" : "", pin, SIM_EQ_INPUT, 0, 0);
}

static unsigned input_pin(const fabric_t *a, unsigned cell)
{
    unsigned pin = (unsigned)a->pkg->bond[cell];
    if (!pin) bad("Ultra37000 design uses an unbonded input");
    return pin;
}

static unsigned clock_pin(const fabric_t *a, unsigned clock) { return (unsigned)a->pkg->bond[INPUTS + clock]; }

static unsigned pad_pin(const fabric_t *a, unsigned pad)
{
    unsigned pin = (unsigned)a->pkg->bond[INPUTS + 4 + pad];
    if (!pin) bad("Ultra37000 design uses an unbonded pad");
    return pin;
}

static void wire(sim_equations_t *e, unsigned dest, const char *ext, unsigned src, int neg)
{
    sim_eq_literal_t literal = {src, (unsigned char)(neg != 0)};
    eq_add_term(e, eq_equation(e, dest, ext), 0, &literal, 1, 0);
}

/* The input cell fields follow the blocks. On the CY37032 and CY37064
 * each has four bits, clock select and mode, and four more bits give the
 * edge of each clock for the input cells. The larger dies give the fields
 * of the clock inputs a fifth bit, that edge; the CY37192 and CY37256 put
 * the field of the dedicated input last. */
static void input_cells(fabric_t *a)
{
    static const unsigned small[] = {0, 4, 8, 12, 16}, big[] = {0, 5, 10, 14, 19},
                          last[] = {0, 5, 10, 15, 20};
    static const unsigned edge_big[] = {4, 9, 18, 23}, edge_last[] = {4, 9, 14, 19};
    const unsigned char *t = a->bits + a->d->blocks * a->stride;
    unsigned cells = a->d->cells;
    int wide = cells == 192 || cells == 256;
    const unsigned *at = cells <= 64 ? small : wide ? last : big;
    unsigned stored = 0, fielded = 0;
    for (unsigned f = 0; f < 5; f++)
        if (a->d->fields[f] >= 0) fielded |= 1u << a->d->fields[f];
    for (unsigned f = 0; f < 5; f++) {
        const unsigned char *p = t + at[f];
        unsigned mode = 2u * p[2] + p[3];
        if (!mode) continue;
        int cell = a->d->fields[f];
        if (cell < 0 || !a->pkg->bond[cell]) bad("unverified Ultra37000 input cell storage");
        a->mode[cell] = mode;
        a->clock[cell] = p[0] + 2u * p[1];
        stored++;
    }
    /* A bonded input without a known field could be the one stored. */
    for (unsigned i = 0; i < INPUTS && stored; i++)
        if (a->pkg->bond[i] && !(fielded >> i & 1)) bad("unverified Ultra37000 input cell storage");
    for (unsigned c = 0; c < 4; c++)
        a->falling[c] = cells <= 64 ? t[20 + c] : t[wide ? edge_last[c] : edge_big[c]];
}

/* Mode 2 is a register, 3 a latch and 1 two registers in a row. */
static unsigned input_signal(fabric_t *a, unsigned cell)
{
    if (a->input[cell]) return a->input[cell] - 1;
    unsigned value = raw_pin(a, input_pin(a, cell), 0);
    unsigned mode = a->mode[cell], ck = a->clock[cell];
    for (unsigned stage = 0; mode && stage < (mode == 1 ? 2u : 1u); stage++) {
        char name[16];
        snprintf(name, sizeof(name), "IN%u_%u", cell, stage);
        unsigned node = eq_signal(a->e, name, "", 0, SIM_EQ_NODE, 0, 0);
        wire(a->e, node, mode == 3 ? "l" : "d", value, 0);
        wire(a->e, node, mode == 3 ? "le" : "ck", raw_pin(a, clock_pin(a, ck), 0), a->falling[ck]);
        value = node;
    }
    a->input[cell] = value + 1;
    return value;
}

/* Sources: 1 to pads a pad, then the input cells, then a position no
 * bonded pin reaches; negative a macrocell. */
static unsigned source_signal(fabric_t *a, int src)
{
    if (src < 0) return a->nodes[-src - 1];
    if ((unsigned)src > a->pads + INPUTS) bad("Ultra37000 interconnect position reaches no bonded pin");
    if ((unsigned)src <= a->pads) {
        unsigned pad = (unsigned)src - 1;
        return raw_pin(a, pad_pin(a, pad), a->drivers[pad] != 0);
    }
    return input_signal(a, (unsigned)src - 1 - a->pads);
}

static void interconnect(fabric_t *a, unsigned j)
{
    const die_t *d = a->d;
    const unsigned char *p = a->bits + j * a->stride + OES + 3 * d->ios + 11;
    unsigned pair = j < d->blocks / 2 ? j : d->blocks - 1 - j;
    for (unsigned i = 0; i < 39; i++, p += d->width) {
        unsigned zero = 0, n = 0;
        for (unsigned b = 0; b < d->width; b++)
            if (!p[b]) {
                zero = b;
                n++;
            }
        if (n != 1) bad("invalid Ultra37000 interconnect selector");
        if (zero == d->width - 1) continue;
        int src = d->routes[(pair * 39 + i) * (d->width - 1) + zero];
        if (!src) bad("unverified Ultra37000 interconnect selection");
        a->routes[j][i] = src;
    }
}

/* A row with both fuses of a lane programmed is false; a row with no
 * literal is true. */
static void product(fabric_t *a, unsigned j, unsigned row, int low, sim_eq_equation_t *q)
{
    sim_eq_literal_t terms[39];
    unsigned count = 0;
    const unsigned char *p = a->bits + j * a->stride + row * ROW;
    for (unsigned i = 0; i < 39; i++)
        if (!(p[2 * i] | p[2 * i + 1])) {
            if (low) eq_add_term(a->e, q, 0, NULL, 0, 0);
            return;
        }
    for (unsigned i = 0; i < 39; i++, p += 2) {
        if (p[0] && p[1]) continue;
        if (!a->routes[j][i]) bad("Ultra37000 product reads an unused interconnect lane");
        terms[count++] = (sim_eq_literal_t){source_signal(a, a->routes[j][i]), (unsigned char)p[0]};
    }
    if (!low) {
        eq_add_term(a->e, q, 0, terms, count, 0);
        return;
    }
    /* An active-low control term is the complement of its product. */
    for (unsigned i = 0; i < count; i++) {
        terms[i].negated = !terms[i].negated;
        eq_add_term(a->e, q, 0, &terms[i], 1, 0);
    }
}

static void macrocell(fabric_t *a, unsigned j, unsigned k)
{
    unsigned node = a->nodes[16 * j + k];
    const unsigned char *block = a->bits + j * a->stride;
    const unsigned char *cfg = block + CONFIG + 7 * k;
    const unsigned char *pol = block + OES + 3 * a->d->ios;
    /* 00 D register, 10 T register, 01 latch, 11 combinatorial. */
    unsigned mode = 2u * cfg[2] + cfg[3];
    sim_eq_equation_t *q = eq_equation(a->e, node, mode == 3 ? "" : mode == 1 ? "l" : mode == 2 ? "t" : "d");
    /* Overlapping windows of the 80 product rows; every fourth slot
     * steers together with the next one. */
    const unsigned char *steer = block + STEER + 12 * k;
    unsigned slot = !k ? 0 : k == 15 ? 64 : 4 * k + 2;
    for (unsigned s = 0; s < 12; s++) {
        unsigned stop = slot + (slot % 4 == 0 ? 2 : 1);
        for (; slot < stop; slot++)
            if (steer[s]) product(a, j, slot, 0, q);
    }
    if (mode == 3) {
        if (!cfg[6] || cfg[5]) bad("unsupported Ultra37000 combinatorial macrocell setting");
        return;
    }
    const char *ck = mode == 1 ? "le" : "ck";
    if (cfg[5]) {
        product(a, j, ROW_CLOCK, pol[10], eq_equation(a->e, node, ck));
    } else {
        unsigned select = cfg[0] + 2u * cfg[1];
        wire(a->e, node, ck, raw_pin(a, clock_pin(a, select), 0), pol[select]);
    }
    if (!cfg[6]) {
        product(a, j, ROW_RESET, pol[8], eq_equation(a->e, node, "ar"));
        product(a, j, ROW_PRESET, pol[9], eq_equation(a->e, node, "ap"));
    }
}

/* Output enable: 000 off, 100 on, 010 and 110 the first and second
 * control term of the half block. */
static void output(fabric_t *a, unsigned j, unsigned slot)
{
    unsigned pad = j * a->d->ios + slot, k = a->d->iocells[slot];
    const unsigned char *block = a->bits + j * a->stride;
    const unsigned char *oe = block + OES + 3 * slot;
    const unsigned char *pol = block + OES + 3 * a->d->ios;
    if (!a->drivers[pad]) return;
    unsigned out = a->drivers[pad] - 1;
    wire(a->e, out, "", a->nodes[16 * j + k], !block[CONFIG + 7 * k + 4]);
    if (!oe[1]) return;
    unsigned term = (k < 8 ? 0u : 2u) + oe[0];
    product(a, j, ROW_OE + term, pol[4 + term], eq_equation(a->e, out, "oe"));
}

static void configure(fabric_t *a)
{
    const die_t *d = a->d;
    for (unsigned j = 0; j < d->blocks; j++) {
        const unsigned char *block = a->bits + j * a->stride;
        for (unsigned k = 0; k < 16; k++) {
            char name[16];
            snprintf(name, sizeof(name), "MC%u", 16 * j + k);
            a->nodes[16 * j + k] = eq_signal(a->e, name, "", 0, SIM_EQ_NODE, 0, 0);
        }
        for (unsigned s = 0; s < d->ios; s++) {
            const unsigned char *oe = block + OES + 3 * s;
            if (oe[2]) bad("unsupported Ultra37000 output enable selection");
            if (!oe[0] && !oe[1]) continue;
            unsigned pin = pad_pin(a, j * d->ios + s);
            char name[16];
            snprintf(name, sizeof(name), "P%u", pin);
            a->drivers[j * d->ios + s] = 1 + eq_signal(a->e, name, "", pin, SIM_EQ_OUTPUT, 0, 0);
        }
    }
    for (unsigned j = 0; j < d->blocks; j++)
        interconnect(a, j);
}

int ultra37k_decode(sim_equations_t *e, const char *device, const char *header, const char *package_note,
                    const unsigned char *bits, unsigned count, unsigned pins)
{
    part_t p = identify(device), hint = identify_header(header), note = identify(package_note);
    if (!p.cells && !hint.cells && !note.cells) return 0;
    if (!p.cells && *device) bad("Ultra37000 device and file header disagree");
    /* The package note is exact; the header can name the wrong package. */
    if (note.cells) hint = note;
    if (!p.cells) p = hint;
    if (hint.cells && (hint.cells != p.cells || (hint.volts && p.volts && hint.volts != p.volts) ||
                       (hint.pins && p.pins && hint.pins != p.pins) ||
                       (*hint.code && *p.code && strcmp(hint.code, p.code))))
        bad("Ultra37000 device and file header disagree");
    if (hint.volts) p.volts = hint.volts;
    if (hint.pins) p.pins = hint.pins;
    if (*hint.code) snprintf(p.code, sizeof(p.code), "%s", hint.code);
    const die_t *d = die_of(p.cells);
    if (count != d->count) bad("Ultra37000 fuse count disagrees with device");
    unsigned matches;
    const u37_package_t *k = find_package(&p, &matches);
    if (!k) bad("unverified Ultra37000 package");
    if (matches > 1) bad("Ultra37000 requires a package, for example -d cy37064p100a");
    if (pins && pins != k->pins && pins != k->balls) bad("Ultra37000 pin count disagrees with device");
    fabric_t *a = calloc(1, sizeof(*a));
    if (!a) fatal_error(ERR_OUT_OF_MEMORY, "Ultra37000 decoder");
    a->d = d;
    a->pkg = k;
    a->e = e;
    a->bits = bits;
    a->pads = d->blocks * d->ios;
    a->stride = stride(d);
    e->npins = k->pins;
    snprintf(e->device, sizeof(e->device), "cy37%03u%s%s", d->cells, p.volts == 2 ? "v" : "", k->name);
    input_cells(a);
    configure(a);
    /* Create every source before holding equation pointers. */
    for (unsigned j = 0; j < d->blocks; j++)
        for (unsigned i = 0; i < 39; i++)
            if (a->routes[j][i]) source_signal(a, a->routes[j][i]);
    for (unsigned j = 0; j < d->blocks; j++)
        for (unsigned c = 0; c < 16; c++)
            macrocell(a, j, c);
    for (unsigned j = 0; j < d->blocks; j++)
        for (unsigned s = 0; s < d->ios; s++)
            output(a, j, s);
    free(a);
    return 1;
}
