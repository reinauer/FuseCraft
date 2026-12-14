/* SPDX-License-Identifier: BSD-2-Clause
 * Multi-array MAX 5000 readback. Each bit of a matrix word selects
 * one LAB. The same output column in two LABs drives different pads.
 */
#include "sim.h"
#include "max5lab.h"
#include "equations.h"
#include "pof.h"
#include <stdlib.h>

typedef struct {
    unsigned labs, pins;
    unsigned char input[20], output[12][8];
} layout_t;

/* Measured with one dedicated input and one bonded output at a time.
 * Output slots follow ascending physical column. Zero means unbonded.
 * PGA vector numbers use the corresponding leaded package. */
static const layout_t m5064 = {4,
                               44,
                               {9, 11, 12, 13, 31, 33, 34, 35},
                               {
                                   {37, 38, 39, 40, 1, 44, 42, 41},
                                   {8, 7, 6, 5, 0, 0, 2, 4},
                                   {15, 16, 17, 18, 23, 22, 20, 19},
                                   {30, 29, 28, 27, 0, 0, 24, 26},
                               }};
static const layout_t m5128 = {8,
                               68,
                               {32, 34, 35, 36, 66, 68, 1, 2},
                               {
                                   {4, 5, 6, 7, 8, 9, 10, 11},
                                   {0, 0, 0, 17, 15, 14, 13, 12},
                                   {0, 0, 0, 18, 19, 21, 22, 23},
                                   {31, 30, 29, 28, 27, 26, 25, 24},
                                   {38, 39, 40, 41, 42, 43, 44, 45},
                                   {0, 0, 0, 51, 49, 48, 47, 46},
                                   {0, 0, 0, 52, 53, 55, 56, 57},
                                   {65, 64, 63, 62, 61, 60, 59, 58},
                               }};
static const char grid5128[][4] = {
    "B6",  "A6",  "",    "A5",  "B4",  "A4",  "B3",  "A3", "A2",  "B2",  "B1",  "C2", "C1",  "D2",
    "D1",  "",    "E1",  "F2",  "F1",  "",    "G1",  "H2", "H1",  "J2",  "J1",  "K1", "K2",  "L2",
    "K3",  "L3",  "K4",  "L4",  "",    "L5",  "K6",  "L6", "",    "L7",  "K8",  "L8", "K9",  "L9",
    "L10", "K10", "K11", "J10", "J11", "H10", "H11", "",   "G11", "F10", "F11", "",   "E11", "D10",
    "D11", "C10", "C11", "B11", "B10", "A10", "B9",  "A9", "B8",  "A8",  "",    "A7"};
static const layout_t m5130 = {
    8,
    84,
    {36, 37, 38, 41, 42, 43, 44, 47, 48, 49, 78, 79, 80, 83, 84, 1, 2, 5, 6, 7},
    {
        {8, 0, 0, 9, 10, 11, 12, 13},
        {21, 0, 0, 18, 17, 16, 15, 14},
        {22, 0, 0, 25, 26, 27, 28, 29},
        {35, 0, 0, 34, 33, 32, 31, 30},
        {50, 0, 0, 51, 52, 53, 54, 55},
        {63, 0, 0, 60, 59, 58, 57, 56},
        {64, 0, 0, 67, 68, 69, 70, 71},
        {77, 0, 0, 76, 75, 74, 73, 72},
    }};
static const layout_t m5130wide = {
    8,
    100,
    {59, 60, 61, 64, 65, 66, 67, 70, 71, 72, 9, 10, 11, 14, 15, 16, 17, 20, 21, 22},
    {
        {23, 24, 25, 26, 27, 28, 29, 30},
        {40, 39, 36, 35, 34, 33, 32, 31},
        {41, 42, 45, 46, 47, 48, 49, 50},
        {58, 57, 56, 55, 54, 53, 52, 51},
        {73, 74, 75, 76, 77, 78, 79, 80},
        {90, 89, 86, 85, 84, 83, 82, 81},
        {91, 92, 95, 96, 97, 98, 99, 100},
        {8, 7, 6, 5, 4, 3, 2, 1},
    }};
static const char grid5130[][4] = {
    "B13", "C12", "A13", "B12", "A12", "B11", "A11", "B10", "A10", "B9",  "A9",  "",    "",
    "A8",  "B7",  "C7",  "A7",  "",    "",    "C6",  "A5",  "B5",  "A4",  "B4",  "A3",  "A2",
    "B3",  "A1",  "B2",  "B1",  "C2",  "C1",  "D2",  "D1",  "E2",  "E1",  "",    "",    "F1",
    "G2",  "G3",  "G1",  "",    "",    "H3",  "J1",  "J2",  "K1",  "K2",  "L1",  "M1",  "L2",
    "N1",  "M2",  "N2",  "M3",  "N3",  "M4",  "N4",  "M5",  "N5",  "",    "",    "N6",  "M7",
    "L7",  "N7",  "",    "",    "L8",  "N9",  "M9",  "N10", "M10", "N11", "N12", "M11", "N13",
    "M12", "M13", "L12", "L13", "K12", "K13", "J12", "J13", "",    "",    "H13", "G12", "G11",
    "G13", "",    "",    "F11", "E13", "E12", "D13", "D12", "C13"};
static const layout_t m5192 = {12,
                               84,
                               {41, 42, 43, 44, 83, 84, 1, 2},
                               {
                                   {4, 5, 6, 7, 8, 9, 10, 11},
                                   {0, 0, 0, 0, 15, 14, 13, 12},
                                   {0, 0, 0, 0, 16, 17, 20, 21},
                                   {0, 0, 0, 0, 26, 25, 23, 22},
                                   {0, 0, 0, 0, 27, 28, 29, 30},
                                   {38, 37, 36, 35, 34, 33, 32, 31},
                                   {46, 47, 48, 49, 50, 51, 52, 53},
                                   {0, 0, 0, 0, 57, 56, 55, 54},
                                   {0, 0, 0, 0, 58, 59, 62, 63},
                                   {0, 0, 0, 0, 68, 67, 65, 64},
                                   {0, 0, 0, 0, 69, 70, 71, 72},
                                   {80, 79, 78, 77, 76, 75, 74, 73},
                               }};
static const char grid5192[][4] = {
    "A6",  "A5",  "",    "C5",  "A4", "B4",  "A3", "A2",  "B3",  "A1",  "B2",  "C2",  "B1",  "C1",
    "D2",  "D1",  "E3",  "",    "",   "F2",  "F3", "G3",  "G1",  "",    "F1",  "H1",  "H2",  "J1",
    "K1",  "J2",  "L1",  "K2",  "K3", "L2",  "L3", "K4",  "L4",  "J5",  "",    "",    "K6",  "J6",
    "J7",  "L7",  "",    "L6",  "L8", "K8",  "L9", "L10", "K9",  "L11", "K10", "J10", "K11", "J11",
    "H10", "H11", "F10", "",    "",   "G9",  "F9", "F11", "E11", "",    "E9",  "D11", "D10", "C11",
    "B11", "C10", "A11", "B10", "B9", "A10", "A9", "B8",  "A8",  "B6",  "",    "",    "C7",  "C6"};

typedef struct {
    const char *name;
    const layout_t *layout;
    const char (*grid)[4];
} part_t;
static const part_t parts[] = {{"epm5064j", &m5064, NULL},         {"epm5064l", &m5064, NULL},
                               {"epm5128g", &m5128, grid5128},     {"epm5128j", &m5128, NULL},
                               {"epm5128l", &m5128, NULL},         {"epm5128al", &m5128, NULL},
                               {"epm5130g", &m5130wide, grid5130}, {"epm5130j", &m5130, NULL},
                               {"epm5130l", &m5130, NULL},         {"epm5130q", &m5130wide, NULL},
                               {"epm5130w", &m5130wide, NULL},     {"epm5192g", &m5192, grid5192},
                               {"epm5192j", &m5192, NULL},         {"epm5192l", &m5192, NULL}};

static const part_t *identify(const char *s)
{
    for (size_t i = 0; i < sizeof(parts) / sizeof(*parts); i++) {
        size_t n = strlen(parts[i].name);
        if (strncasecmp(s, parts[i].name, n)) continue;
        const char *p = s + n;
        if (*p && strchr("CcIiMm", *p)) p++;
        if (*p == '-') {
            size_t digits = strspn(++p, "0123456789");
            if (!digits || digits > 2) return NULL;
            p += digits;
        }
        if (!*p) return &parts[i];
    }
    return NULL;
}

static int extended(const layout_t *d) { return d == &m5130 || d == &m5130wide; }
static unsigned width(const layout_t *d) { return extended(d) ? 152 : 128; }
static unsigned total(const layout_t *d) { return d->labs * 160 * width(d); }
void max5lab_devices(FILE *out)
{
    for (size_t i = 0; i < sizeof(parts) / sizeof(*parts); i++) {
        const layout_t *d = parts[i].layout;
        fprintf(out, "%s\t%u\t%u\tdecode,step,export\n", parts[i].name, d->pins, total(d));
    }
}

void max5lab_ball(const char *name, unsigned pin, char *ball, size_t size)
{
    const part_t *p = identify(name);
    if (p && p->grid && pin && pin <= p->layout->pins) snprintf(ball, size, "%s", p->grid[pin - 1]);
}

typedef struct {
    const unsigned char *p;
    size_t left;
    unsigned remaining;
    const layout_t *d;
    unsigned char *bits;
} reader_t;

static const unsigned char *packet(reader_t *r, unsigned tag, size_t *size)
{
    if (!r->remaining || r->left < 6 || rd16(r->p) != tag) return NULL;
    *size = rd32(r->p + 2);
    if (*size > r->left - 6) return NULL;
    const unsigned char *v = r->p + 6;
    r->p = v + *size;
    r->left -= 6 + *size;
    r->remaining--;
    return v;
}

/* The feedback, expander and input regions are split at 64-row
 * boundaries. Reassemble in physical product order, excluding the
 * unused tail of each region. Check every reserved bit and every
 * switch of the unsupported clock and interconnect matrices. */
static int region(reader_t *r, unsigned x, unsigned y, unsigned cols, unsigned rows, unsigned mask,
                  unsigned slot, unsigned offset)
{
    size_t size;
    const unsigned char *v = packet(r, 7, &size);
    unsigned bytes = r->d->labs > 8 ? 2 : 1;
    if (!v || size != 12 + cols * rows * bytes || rd16(v) != x || rd16(v + 2) != y ||
        rd16(v + 4) != cols || rd16(v + 6) != rows || rd16(v + 8) != mask ||
        rd16(v + 10) != bytes - 1)
        return 0;
    v += 12;
    unsigned idle = (1u << r->d->labs) - 1;
    for (unsigned i = 0; i < cols; i++)
        for (unsigned j = 0; j < rows; j++, v += bytes) {
            unsigned word = bytes == 1 ? *v : rd16(v);
            if (((word ^ idle) & ~mask) || (x >= 322 && word != idle)) return 0;
            if (x >= 322) continue;
            for (unsigned k = 0; k < r->d->labs; k++)
                r->bits[(k * 160 + slot + i) * width(r->d) + offset + j] = (word >> k) & 1;
        }
    return 1;
}

static int column(reader_t *r, unsigned x, unsigned n, unsigned mask, unsigned slot)
{
    static const unsigned regular[] = {48, 32, 48}, wide[] = {32, 40, 32, 48};
    int ext = extended(r->d);
    const unsigned *sizes = ext ? wide : regular;
    unsigned offset = 0;
    for (unsigned i = 0; i < (ext ? 4u : 3u); i++) {
        if (!region(r, x, 64 * i, n, sizes[i], mask, slot, offset)) return 0;
        offset += sizes[i];
    }
    return 1;
}

static unsigned pad(const layout_t *d, unsigned lab, unsigned col)
{
    static const int index[] = {0, 1, -1, -1, 2, 3, -1, -1, -1, -1, 4, 5, -1, -1, 6, 7};
    return index[col] < 0 ? 0 : d->output[lab][index[col]];
}

static int matrices(reader_t *r)
{
    const layout_t *d = r->d;
    unsigned all = (1u << d->labs) - 1;
    for (unsigned i = 0; i < 16; i++) {
        unsigned mask = 0;
        for (unsigned lab = 0; lab < d->labs; lab++)
            if (pad(d, lab, i)) mask |= 1u << lab;
        unsigned count = 9 + (extended(d) && mask);
        if (!column(r, i * 16, count, all, i * 10)) return 0;
        if (count == 9 && mask && !column(r, i * 16 + 9, 1, mask, i * 10 + 9)) return 0;
    }
    if (!column(r, 322, 1, all, 0)) return 0;
    for (unsigned x = 448; x <= 480; x += 16) {
        for (unsigned i = 0; i < d->labs / 2; i++) {
            unsigned y = d == &m5064 ? 256 + i * 192 : 256 + i * 64;
            unsigned rows = d == &m5064                                 ? 46
                            : extended(d) || !i || i + 1 == d->labs / 2 ? 48
                            : d == &m5128                               ? 42
                                                                        : 40;
            if (!region(r, x, y, 8, rows, all, 0, 0)) return 0;
        }
    }
    return 1;
}

int max5lab_unpack(const unsigned char *data, size_t size, jed_map_t *map)
{
    if (size < 12) return 0;
    reader_t r = {data + 12, size - 12, rd32(data + 8), NULL, NULL};
    size_t len;
    const unsigned char *name = NULL;
    for (unsigned tag = 1; tag <= 3; tag++) {
        if (tag == 3 && r.left >= 2 && rd16(r.p) == 5) break;
        const unsigned char *v = packet(&r, tag, &len);
        if (!v || !len || v[len - 1] || memchr(v, 0, len - 1)) return 0;
        if (tag == 2) name = v;
    }
    const part_t *part = identify((const char *)name);
    const unsigned char *s = packet(&r, 5, &len);
    if (!part || !s || len != 2 || rd16(s)) return 0;
    r.d = part->layout;
    unsigned count = total(r.d);
    r.bits = malloc(count);
    if (!r.bits) return 0;
    memset(r.bits, 1, count);
    const unsigned char *end = matrices(&r) ? packet(&r, 8, &len) : NULL;
    if (!end || len != 2 || r.left || r.remaining || rd16(end) != pof_crc16(data, size - 2)) {
        free(r.bits);
        return 0;
    }
    map->design = malloc(strlen((const char *)name) + 1);
    if (!map->design) {
        free(r.bits);
        return 0;
    }
    strcpy(map->design, (const char *)name);
    map->pins = r.d->pins;
    map->nfuses = count;
    map->fuses = r.bits;
    return 1;
}

static void bad(const char *reason) { fatal_error(ERR_JEDEC_DEVICE, reason); }

static unsigned port(sim_equations_t *e, unsigned pin, int role)
{
    char name[16];
    snprintf(name, sizeof(name), "P%u", pin);
    return eq_signal(e, name, "", pin, role, 0, 0);
}

static void product(sim_equations_t *e, sim_eq_equation_t *q, unsigned group, const layout_t *d,
                    const unsigned char *b)
{
    unsigned start = 32, end = start + (extended(d) ? 40 : 16);
    if (!memchr(b, 1, width(d))) return;
    if (memchr(b, 0, start) || memchr(b + end, 0, width(d) - end))
        bad("unsupported MAX 5000 LAB route");
    sim_eq_literal_t terms[20];
    unsigned n = 0;
    for (unsigned i = start; i < end; i += 2) {
        if (b[i] && b[i + 1]) continue;
        if (!b[i] && !b[i + 1]) bad("contradictory MAX 5000 product");
        terms[n++] = (sim_eq_literal_t){port(e, d->input[(i - start) / 2], SIM_EQ_INPUT), !b[i]};
    }
    eq_add_term(e, q, group, terms, n, 0);
}

int max5lab_decode(sim_equations_t *e, const char *forced, const char *header,
                   const unsigned char *bits, unsigned count)
{
    const part_t *p = identify(header);
    if (!p) return 0;
    const layout_t *d = p->layout;
    if ((*forced && identify(forced) != p) || count != total(d))
        bad("MAX 5000 LAB package mismatch");
    e->npins = d->pins;
    snprintf(e->device, sizeof(e->device), "%s", p->name);
    unsigned w = width(d), outputs = 0;
    for (unsigned i = 0; i < 16 * d->labs; i++) {
        const unsigned char *b = bits + 10 * i * w;
        if (!memchr(b, 0, 10 * w)) continue;
        unsigned pin = pad(d, i / 16, i % 16);
        if (!pin || memchr(b + 7 * w, 0, 2 * w))
            bad("unsupported MAX 5000 buried cell or expander");
        int reg = memchr(b + 5 * w, 1, w) != NULL;
        if (reg != (memchr(b + 6 * w, 1, w) != NULL)) bad("inconsistent MAX 5000 storage controls");
        if (reg && (!memchr(b + 4 * w, 0, w) || !memchr(b + 4 * w, 1, w)))
            bad("unsupported MAX 5000 clock");
        int latch = !reg && memchr(b + 4 * w, 0, w);
        if (latch && !memchr(b + 4 * w, 1, w)) bad("unsupported MAX 5000 latch gate");
        unsigned out = port(e, pin, SIM_EQ_OUTPUT);
        char name[24];
        snprintf(name, sizeof(name), "Plane%u_%u", 1 + i / 16, 1 + i % 16);
        unsigned node = eq_signal(e, name, "", 0, SIM_EQ_NODE, 0, 0);
        sim_eq_equation_t *q = eq_equation(e, node, reg ? "d" : latch ? "l" : "");
        if (latch) e->signals[node].initial = SIM_SEQ_X;
        q->ngroups = 2;
        for (unsigned j = 1; j <= 3; j++) product(e, q, 0, d, b + j * w);
        product(e, q, 1, d, b);
        if (reg || latch) product(e, eq_equation(e, node, reg ? "ck" : "le"), 0, d, b + 4 * w);
        if (reg)
            for (unsigned j = 5; j <= 6; j++) {
                if (!memchr(b + j * w, 0, w)) continue;
                q = eq_equation(e, node, j == 5 ? "ap" : "ar");
                q->negated = 1;
                product(e, q, 0, d, b + j * w);
            }
        sim_eq_literal_t value = {node, 0};
        eq_add_term(e, eq_equation(e, out, ""), 0, &value, 1, 0);
        if (memchr(b + 9 * w, 0, w)) product(e, eq_equation(e, out, "oe"), 0, d, b + 9 * w);
        outputs++;
    }
    if (!outputs) bad("no active MAX 5000 LAB outputs");
    return 1;
}
