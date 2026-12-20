/* SPDX-License-Identifier: BSD-2-Clause
 * ispLSI 1000. Each pair of mirror-image GLBs shares a twenty-column
 * strip. Number strips clockwise from A0 and rows from the nearest edge.
 * The middle band connects logic feedback and pads to both half arrays.
 */
#include "isplsi.h"
#include "equations.h"
#include "sim.h"
#include <ctype.h>

typedef struct {
    unsigned count, clock, reset, span;
    unsigned first[8];
    const char *balls;
    unsigned goe[2], y[3];
    unsigned in[12];        /* the dedicated inputs IN0 to IN11, 0 where absent */
} package_t;

/* PGA vector positions follow the equivalent leaded package. Store
 * clock, reset, the I/O pads in order around the die, then the global
 * output enables of the C and E dies and the clock pins Y1 to Y3 (0
 * where absent). The 1016 has no Y3 and shares Y1 with reset. The ball
 * list of a PGA ends with the balls of the dedicated inputs it bonds,
 * IN0 first. Some dedicated inputs share the pin of a global output
 * enable. */
static const package_t packages[] = {
    {44, 11, 35, 8, {15, 25, 37, 3}, NULL, {2, 0}, {35, 33, 0}, {0, 0, 0, 2}},
    {44, 5, 29, 8, {9, 19, 31, 41}, NULL, {40, 0}, {29, 27, 0}, {0, 0, 0, 40}},
    {68, 16, 20, 12, {22, 37, 56, 3}, NULL, {0, 0}, {54, 51, 50}, {0, 0, 0, 0, 2, 15}},
    {100, 9, 17, 0, {19, 28, 42, 53, 69, 78, 92, 3}, NULL, {0, 0}, {67, 60, 59}, {0, 0, 0, 0, 91, 8}},
    {84, 20, 24, 16, {26, 45, 68, 3}, NULL, {67, 84}, {66, 63, 62}, {0, 0, 0, 0, 67, 84, 2, 19}},
    {100, 11, 15, 0, {17, 28, 40, 53, 67, 78, 90, 3}, NULL, {66, 87}, {65, 62, 61}, {0, 0, 0, 0, 66, 87, 89, 10}},
    {120, 14, 18, 24, {20, 49, 80, 109}, NULL, {0, 0}, {78, 75, 74}, {0, 0, 0, 0, 48, 0, 79, 104, 105, 0, 108, 13}},
    {128, 15, 19, 12, {21, 34, 52, 66, 85, 98, 117, 2}, NULL, {64, 114}, {83, 80, 79}, {0, 0, 47, 0, 51, 0, 84, 110, 111, 115, 116, 14}},
    {84,
     20,
     24,
     16,
     {26, 45, 68, 3},
     "E1 G1 F1 H1 H2 J1 K1 J2 L1 K2 K3 L2 L3 K4 L4 J5 K5 L5 "
     "L7 K7 L6 L8 K8 L9 L10 K9 L11 K10 J10 K11 J11 H10 H11 F10 "
     "E9 D11 D10 C11 B11 C10 A11 B10 B9 A10 A9 B8 A8 B6 B7 A7 "
     "A5 B5 C5 A4 B4 A3 A2 B3 A1 B2 C2 B1 C1 D2 D1 E3 - - E11 G9 G11 E10 C7 A6 E2",
     {0, 0},
     {66, 63, 62},
     {0, 0, 0, 0, 67, 84, 2, 19}},
    {133,
     15,
     19,
     12,
     {21, 34, 52, 66, 85, 98, 117, 2},
     "G1 H1 J2 J3 K1 L1 K2 M1 L2 K3 N1 M2 L3 P1 M3 P2 N3 M4 P3 N4 P4 M5 N5 P5 "
     "M6 N6 "
     "N9 M9 P10 P11 N10 P12 N11 M10 P13 N12 M11 P14 M12 N14 M13 L12 M14 L13 "
     "L14 K12 K13 K14 J12 J13 "
     "F13 F12 E14 D14 E13 C14 D13 E12 B14 C13 D12 A14 C12 A13 B12 C11 A12 B11 "
     "A11 C10 B10 A10 C9 B9 "
     "B6 C6 A5 A4 B5 A3 B4 C5 A2 B3 C4 A1 C3 B1 C2 D3 C1 D2 D1 E3 E2 E1 F3 "
     "F2 N13 B7 G14 H13 H14 P7 P9 F14 A9 A8 A7 A6 F1",
     {64, 114},
     {83, 80, 79},
     {0, 0, 47, 0, 51, 0, 84, 110, 111, 115, 116, 14}}};

typedef struct {
    const char *name;
    unsigned blocks, package;
} part_t;

static const part_t parts[] = {
    {"isplsi1016lj44", 16, 0},   {"isplsi1016lh44/883", 16, 0}, {"isplsi1016lt44", 16, 1},
    {"isplsi1024lj68", 24, 2},   {"isplsi1024lh68/883", 24, 2}, {"isplsi1024lt100", 24, 3},
    {"isplsi1032lj84", 32, 4},   {"isplsi1032lg84/883", 32, 8}, {"isplsi1032lt100", 32, 5},
    {"isplsi1048lq120", 48, 6},  {"isplsi1048clq128", 48, 7},   {"isplsi1048clg133/883", 48, 9},
    {"isplsi1016elj44", 16, 0},  {"isplsi1016elt44", 16, 1},    {"isplsi1032elj84", 32, 4},
    {"isplsi1032elt100", 32, 5}, {"isplsi1048elq128", 48, 7},   {"isplsi1048elt128", 48, 7}};

static void bad(const char *message)
{
    fatal_error(ERR_JEDEC_DEVICE, message);
}

static const part_t *identify(const char *s)
{
    if (!s || strncasecmp(s, "isplsi10", 8)) return NULL;
    size_t len = strcspn(s, " \r\n\t");
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        const char *name = parts[i].name;
        size_t die = 10 + (name[10] != 'l');
        if (len <= die || strncasecmp(s, name, die)) continue;
        const char *pkg = s + die;
        if (*pkg == '-') {
            pkg++;
            if (!isdigit((unsigned char)*pkg)) continue;
            while (isdigit((unsigned char)*pkg))
                pkg++;
        }
        size_t n = strlen(name + die);
        if (strncasecmp(name + die, pkg, n)) continue;
        if (pkg + n == s + len || (pkg + n + 1 == s + len && tolower((unsigned char)pkg[n]) == 'i'))
            return parts + i;
    }
    bad("unknown ispLSI 1000 device or package");
    return NULL;
}

static unsigned pad(const package_t *p, unsigned io)
{
    unsigned group, offset;
    if (p->span) {
        group = io / p->span;
        offset = io % p->span;
    } else {
        /* The TQFP100 has alternating long and short runs around
         * the four groups of unconnected corner leads. */
        unsigned quarter = p->clock == 9 ? 12 : 16;
        group = io / quarter;
        offset = io % quarter;
        unsigned split = quarter / 2 - 1 + 2 * (group % 2);
        group *= 2;
        if (offset >= split) {
            group++;
            offset -= split;
        }
    }
    return (p->first[group] + offset - 1) % p->count + 1;
}

void lsi_ball(const char *name, unsigned pin, char *ball, size_t size)
{
    if (lsi2_known(name)) {
        lsi2_ball(name, pin, ball, size);
        return;
    }
    const part_t *d = identify(name);
    if (!d) return;
    const package_t *p = packages + d->package;
    const char *s = p->balls;
    if (!s) return;
    unsigned pads = 2 * d->blocks, next = 0;
    for (unsigned k = 0; *s; k++) {
        size_t n = strcspn(s, " ");
        unsigned at = 0;
        if (k == 0) at = p->clock;
        else if (k == 1) at = p->reset;
        else if (k - 2 < pads) at = pad(p, k - 2);
        else if (k - 2 - pads < 5) {
            unsigned j = k - 2 - pads;  /* GOE0, GOE1, then Y1 to Y3 */
            at = j < 2 ? p->goe[j] : p->y[j - 2];
        } else {
            while (next < 12 && !p->in[next])
                next++;
            if (next < 12) at = p->in[next++];
        }
        if (pin == at) {
            snprintf(ball, size, "%.*s", (int)n, s);
            return;
        }
        if (!s[n]) break;
        s += n + 1;
    }
}

static unsigned rows(const part_t *d)
{
    return 84 + 2 * (d->name[10] == 'e') + 3 * d->blocks / (d->name[10] == 'l' ? 4 : 2);
}

void lsi_devices(FILE *out)
{
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        const part_t *d = parts + i;
        fprintf(out, "%s\t%u\t%u\tdecode,step,export\n", d->name, packages[d->package].count,
                rows(d) * 10 * d->blocks);
    }
    lsi2_devices(out);
}

typedef struct {
    sim_equations_t *e;
    const package_t *package;
    const unsigned char *bits;
    unsigned blocks, width, height, edge;
    int enhanced, dense;
    unsigned reset;         /* the global reset pin, 0 when Y1 is a clock */
    unsigned pending[192], count, cell[192], source[48][16], stored[96], storage[96], nstorage;
    unsigned bypass[96], nbypass;   /* pins of outputs that bypass the routing pool */
} array_t;

/* JEDEC sweeps the even columns right to left before the odd ones. */
static unsigned bit(const array_t *a, unsigned g, unsigned r, unsigned x)
{
    if (g >= a->blocks / 2) {
        r = a->height - 1 - r;
        g = a->blocks - 1 - g;
    }
    return a->bits[r * a->width + (1 + (x & 1)) * a->width / 2 - 1 - g * 10 - x / 2];
}

static unsigned field(const array_t *a, unsigned g, unsigned row, unsigned col, unsigned n)
{
    unsigned v = 0;
    for (unsigned j = 0; j < n; j++)
        v = 2 * v + bit(a, g, row, col + j);
    return v;
}

static unsigned lane(const array_t *a, unsigned io)
{
    return (io & 1) ^ (io >= a->blocks);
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

static void single(array_t *a, sim_eq_equation_t *q, unsigned signal, int invert)
{
    sim_eq_literal_t lit = {signal, invert};
    eq_add_term(a->e, q, 0, &lit, 1, 0);
}

/* Allocate cells on first use. A work list lets registered feedback
 * refer to an output before its data equation has been assembled. */
static unsigned cell(array_t *a, unsigned index)
{
    if (index >= 4 * a->blocks) bad("invalid ispLSI feedback index");
    if (!a->cell[index]) {
        char name[24];
        snprintf(name, sizeof(name), "GLB%c%uQ%u", 'A' + index / 32, index / 4 % 8, index % 4);
        a->cell[index] = 1 + eq_signal(a->e, name, "", 0, SIM_EQ_NODE, 0, 0);
        a->pending[a->count++] = index;
    }
    return a->cell[index] - 1;
}

/* Each switch bank offers sixteen sources. Early parts use two rows
 * per bank, C and E parts split each octet again into quartets. */
static void routing(array_t *a)
{
    unsigned m = a->blocks / 8, depth = a->dense ? 4 : 2;
    for (unsigned bank = 0; bank < 3 * m; bank++) {
        unsigned base;
        if (!a->enhanced)
            base = bank < m ? bank : bank < 2 * m ? m + bank : bank - m;
        else if (bank < m / 2)
            base = 2 * m + m / 2 - 1 - bank;
        else if (bank >= 5 * m / 2)
            base = 5 * m + m / 2 - 1 - bank;
        else
            base = (bank < 3 * m / 2 ? 3 * m / 2 : 7 * m / 2) - 1 - bank;
        for (unsigned row = 0; row < depth; row++) {
            unsigned r = a->edge + depth * bank + row;
            for (unsigned strip = 0; strip < a->blocks / 2; strip++) {
                for (unsigned k = 0; k < 16; k++) {
                    if (bit(a, strip, r, k + 2)) continue;
                    unsigned bottom, wire;
                    if (depth == 2) {
                        bottom = (k < 8) ^ row;
                        wire = bottom ? 15 - k : k;
                    } else {
                        int inner = row == 1 || row == 2;
                        bottom = (inner ? ((k >> 2) & 1) : (k < 8)) ^ (row >= 2);
                        unsigned reverse = inner ? ((k < 8) ^ (row == 2)) : bottom;
                        wire = (3 - row) * 4 + ((k & 3) ^ (reverse ? 3 : 0));
                    }
                    unsigned g = bottom ? a->blocks - 1 - strip : strip;
                    if (a->source[g][k]) bad("multiple ispLSI routes to one GLB input");
                    a->source[g][k] = 1 + 16 * base + wire;
                }
            }
        }
    }
}

/* The global clock lines are CLK0 to CLK2 and IOCLK0, IOCLK1, numbered
 * 0 to 2, 4 and 5. CLK0 is the Y0 pin. The original 1032 gives the
 * pads in the second half of the die their own IOCLK0 and IOCLK1,
 * numbered 6 and 7 and coded like 4 and 5 with other fuses. Each other
 * line selects a Y pin or an output of the clock GLB with up to three
 * fuses on an edge row of the clock GLB or its neighbours. The code
 * string, indexed by the fuse values with the first fuse as the high
 * bit, names the source: a Y pin by number, a GLB output as a to d, '-'
 * for a line without source, 'u' for a source not yet seen in a fit,
 * 'm' for two sources and '?' for an unknown combination. Y1 is a
 * source on the 1016 only when it is not the reset pin. */
static int diverted(const array_t *a, unsigned g, unsigned t);
static unsigned column(const array_t *a, unsigned t);
static void product(array_t *a, unsigned g, unsigned t, sim_eq_equation_t *q, int group);

typedef struct {
    signed char line, n, glb[3], x[3];
    const char *code;
} clock_mux_t;

static const clock_mux_t clock_1016[] = {
    {1, 2, {1, 1}, {10, 19}, "?a1-"},  {2, 2, {0, 0}, {0, 9}, "mb2-"},
    {4, 2, {-1, -1}, {19, 10}, "mc1-"}, {5, 2, {-1, -1}, {0, 9}, "md2-"},
    {-1, 0, {0}, {0}, NULL}};
static const clock_mux_t clock_original[] = {
    {1, 2, {1, 1}, {10, 19}, "?a1-"}, {2, 2, {0, 0}, {0, 9}, "mb2-"},
    {4, 2, {-2, -1}, {19, 0}, "2-c3"}, {5, 2, {-2, -2}, {9, 10}, "d32-"},
    {-1, 0, {0}, {0}, NULL}};
static const clock_mux_t clock_1032[] = {
    {1, 2, {1, 1}, {10, 19}, "?a1-"}, {2, 2, {0, 0}, {0, 9}, "mb2-"},
    {4, 2, {-2, -1}, {19, 0}, "2-c3"}, {5, 2, {-2, -2}, {9, 10}, "d32-"},
    {6, 2, {-1, -1}, {9, 10}, "2-c3"}, {7, 2, {-1, 0}, {19, 10}, "d3u-"},
    {-1, 0, {0}, {0}, NULL}};
static const clock_mux_t clock_1016e[] = {
    {1, 1, {-1}, {5}, "a1"}, {2, 2, {-1, -1}, {18, 19}, "m2b-"},
    {4, 1, {0}, {18}, "c1"}, {5, 2, {0, 0}, {5, 19}, "md2-"},
    {-1, 0, {0}, {0}, NULL}};
/* The 1048E follows the 1016E and adds the Y pins it lacks. */
static const clock_mux_t clock_1048e[] = {
    {1, 2, {-1, -1}, {5, 0}, "ma1-"}, {2, 2, {-1, -1}, {18, 19}, "m2b-"},
    {4, 2, {0, 0}, {18, 14}, "m23c"}, {5, 2, {0, 0}, {5, 19}, "m32d"},
    {-1, 0, {0}, {0}, NULL}};
static const clock_mux_t clock_1032e[] = {
    {1, 2, {0, 0}, {0, 5}, "m1a-"},
    {2, 2, {0, 0}, {2, 1}, "m2b-"},
    {4, 3, {0, 0, 0}, {19, 14, 18}, "mmmcm23-"},
    {5, 3, {-1, -1, -1}, {19, 14, 18}, "mmmdm23-"},
    {-1, 0, {0}, {0}, NULL}};

static void clock_line(array_t *a, sim_eq_equation_t *q, unsigned line)
{
    if (!line) {
        single(a, q, pin(a, a->package->clock, 0), 0);
        return;
    }
    const clock_mux_t *m = NULL;
    unsigned g = a->blocks / 2, row = a->enhanced ? 3 : 0;
    if (a->enhanced)
        m = a->blocks == 16 ? clock_1016e : a->blocks == 32 ? clock_1032e : clock_1048e;
    else
        m = a->blocks == 16 ? clock_1016 : a->blocks == 32 ? clock_1032 : clock_original;
    while (m && m->line >= 0 && (unsigned)m->line != line)
        m++;
    if (!m || m->line < 0) bad("unsupported ispLSI clock line");
    unsigned index = 0;
    for (int j = 0; j < m->n; j++)
        index = 2 * index + bit(a, g + m->glb[j], row, m->x[j]);
    char source = m->code[index];
    if (source == 'm') bad("multiple ispLSI clock line sources");
    if (source == 'u') bad("unverified ispLSI clock source");
    if (source == '1' && a->blocks == 16 && a->reset) bad("ispLSI Y1 is the reset pin");
    unsigned bank = 3 - (source - 'a'), first = bank == 3 ? 13 : 4 * bank;
    if (source >= 'a' && source <= 'd' && a->enhanced && diverted(a, g, first)) {
        /* The E die takes the first product of the output's bank when
         * it is diverted, otherwise the output. */
        if (bit(a, g, a->edge - 37, column(a, first))) bad("missing ispLSI clock GLB product");
        product(a, g, first, q, 0);
    } else if (source >= 'a' && source <= 'd')
        single(a, q, cell(a, 4 * g + source - 'a'), 0);
    else if (source >= '1' && source <= '3' && a->package->y[source - '1'])
        single(a, q, pin(a, a->package->y[source - '1'], 0), 0);
    else
        bad("unknown ispLSI global clock source");
}

/* An I/O cell passes its pad to the routing pool directly or through a
 * register or latch. The storage takes IOCLK0 or IOCLK1, optionally
 * inverted, and the global reset. A register samples on the rising
 * edge of its clock; a latch is transparent while its clock is low.
 * Equations are added later, since a product is being assembled. */
static unsigned pad_input(array_t *a, unsigned io)
{
    unsigned i = io / 2, side = lane(a, io), kind, line;
    int invert;
    if (a->stored[io]) return a->stored[io] - 1;
    if (a->enhanced) {
        unsigned x = 10 * side, mode = field(a, i, 0, x + 6, 4), select = field(a, i, 0, x, 2);
        kind = mode == 5 ? 0 : mode == 14 ? 1 : mode == 12 ? 2 : 3;
        invert = bit(a, i, 0, x + 2);
        line = select == 1;
        if (kind == 3 || !bit(a, i, 1, x + 9) || select != (kind ? 1 + !line : 3) ||
            (!kind && invert))
            bad("unsupported ispLSI E input mode");
    } else {
        unsigned mode =
            2 * bit(a, i, 2, side ? 17 : 3) + (side ? bit(a, i, 0, 15) : bit(a, i, 2, 4));
        kind = mode == 1 ? 0 : mode == 3 ? 1 : mode == 0 ? 2 : 3;
        invert = bit(a, i, 0, side ? 13 : 4);
        line = bit(a, i, 0, side ? 16 : 3);
        /* The 1032 sets one more fuse for storage, the others always. */
        if (kind == 3 || (side && bit(a, i, 0, 14)) || (!kind && (invert || line)) ||
            bit(a, i, 2, side ? 12 : 6) != (a->blocks != 32 || kind))
            bad("unsupported ispLSI input mode");
    }
    unsigned value = pin(a, pad(a->package, io), 0);
    if (kind) {
        char name[16];
        snprintf(name, sizeof(name), "IOC%u", io);
        value = eq_signal(a->e, name, "", 0, SIM_EQ_NODE, 0, 0);
        a->storage[a->nstorage++] = io | kind << 8 | line << 10 | (unsigned)invert << 11;
    }
    a->stored[io] = value + 1;
    return value;
}

static void storage(array_t *a, unsigned entry)
{
    unsigned io = entry & 255, kind = entry >> 8 & 3, node = a->stored[io] - 1;
    single(a, eq_equation(a->e, node, kind == 1 ? "d" : "l"), pin(a, pad(a->package, io), 0), 0);
    sim_eq_equation_t *q = eq_equation(a->e, node, kind == 1 ? "ck" : "le");
    q->negated = (entry >> 11 & 1) ^ (kind != 1);
    /* The original 1032 has separate lines for each half of the pads. */
    unsigned half = !a->enhanced && a->blocks == 32 && io >= a->blocks;
    clock_line(a, q, 4 + 2 * half + (entry >> 10 & 1));
    if (a->reset) single(a, eq_equation(a->e, node, "ar"), pin(a, a->reset, 0), 1);
}

static unsigned input(array_t *a, unsigned g, unsigned k)
{
    if (k >= 16) {
        /* The last two inputs can bypass the routing pool: an output
         * of the GLB, or with code 0 a dedicated input of the megablock,
         * IN 2m to input 16 and IN 2m+1 to input 17 of megablock m. */
        unsigned v;
        if (a->enhanced) {
            v = field(a, g, 3, k == 16 ? 15 : 3, 2);
            if (v) return cell(a, 4 * g + (k == 16 ? v % 3 : 1 + v % 3));
        } else {
            v = k == 16 ? 2 * bit(a, g, 2, 19) + bit(a, g, 2, 18) : field(a, g, 2, 0, 2);
            if (v) return cell(a, 4 * g + v - (k == 16));
        }
        unsigned line = 2 * (g / 8) + (k == 17);
        if (line >= 12 || !a->package->in[line]) bad("unverified ispLSI dedicated input selection");
        return pin(a, a->package->in[line], 0);
    }
    unsigned src = a->source[g][k];
    if (!src) bad("unrouted ispLSI product input");
    if (src <= 4 * a->blocks) return cell(a, src - 1);
    return pad_input(a, src - 1 - 4 * a->blocks);
}

/* AND rows are pairs of true/complement rails. On the original die
 * the central group runs straight while the outside rails fold back. */
static unsigned rail(const array_t *a, unsigned k)
{
    if (a->enhanced) return 42 - 2 * k;
    if (k >= 3 && k <= 12) return 41 - 2 * (k - 3) - (k & 1);
    if (k < 3) return 12 + 4 * k + (k & 1);
    if (k <= 15) return 18 - 4 * (k - 13) + !(k & 1);
    return 6 + 2 * (k - 16);
}

static unsigned column(const array_t *a, unsigned t)
{
    if (a->enhanced || t < 8 || t >= 16) return t;
    if (t <= 12) return (t == 12 ? 8 : t == 10 ? 12 : t == 8 ? 10 : t);
    return 28 - t;
}

static void product(array_t *a, unsigned g, unsigned t, sim_eq_equation_t *q, int group)
{
    unsigned x = column(a, t), n = 0;
    if (bit(a, g, a->edge - 37, x)) return;
    sim_eq_literal_t lit[18];
    for (unsigned k = 0; k < 18; k++) {
        unsigned y = rail(a, k);
        unsigned positive = !bit(a, g, y, x),
                 negative = !bit(a, g, a->enhanced ? y - 1 : (y ^ 1), x);
        if (positive && negative) return;
        if (positive || negative) lit[n++] = (sim_eq_literal_t){input(a, g, k), negative};
    }
    eq_add_term(a->e, q, group, lit, n, 0);
}

/* Four disjoint product banks feed each programmable sum. Some
 * products can instead drive XOR, clock, clear or output enable. */
static int diverted(const array_t *a, unsigned g, unsigned t)
{
    if (!a->enhanced) {
        switch (t) {
        case 0:
        case 19:
            return bit(a, g, 4, t);
        case 4:
        case 13:
            return bit(a, g, 4, t + 1);
        case 8:
            return bit(a, g, 4, 12);
        case 12:
            return bit(a, g, 4, 10);
        default:
            return 0;
        }
    }
    switch (t) {
    case 0:
        return bit(a, g, 5, 1);
    case 4:
    case 13:
    case 19:
        return bit(a, g, 5, t);
    case 8:
        return bit(a, g, 4, 7);
    case 12:
        return bit(a, g, 4, 10);
    default:
        return 0;
    }
}

static void sum(array_t *a, unsigned g, unsigned bank, sim_eq_equation_t *q, int group)
{
    unsigned enable;
    if (a->enhanced) {
        if (bank == 0)
            enable = (bit(a, g, 5, 0) << 3) | (field(a, g, 5, 2, 2) << 1) | bit(a, g, 5, 5);
        else if (bank == 2)
            enable = field(a, g, 5, 10, 3) * 2 + bit(a, g, 5, 14);
        else
            enable = field(a, g, 5, bank == 1 ? 6 : 15, 4);
    } else {
        if (bank < 2) {
            unsigned x = 5 * bank;
            enable = 8 * bit(a, g, 4, x + 2) + 4 * bit(a, g, 4, x + 1) + field(a, g, 4, x + 3, 2);
        } else if (bank == 2)
            enable = 8 * bit(a, g, 4, 13) + 4 * bit(a, g, 4, 11) + field(a, g, 3, 13, 2);
        else
            enable = 4 * field(a, g, 4, 17, 2) + 2 * bit(a, g, 4, 16) + bit(a, g, 4, 15);
        enable ^= 5;
    }
    for (unsigned t = 0; t < 20; t++) {
        unsigned mask = t < 4 ? 8 : t < 8 ? 4 : t < 13 ? 2 : 1;
        if ((mask & enable) && !diverted(a, g, t)) product(a, g, t, q, group);
    }
}

static void control(array_t *a, unsigned g, unsigned id)
{
    unsigned mode, reset;
    int invert;
    if (a->enhanced) {
        mode = 2 * field(a, g, 3, 9, 3) + bit(a, g, 3, 17);
        reset = field(a, g, 3, 12, 2);
        invert = bit(a, g, 3, 6) == (mode != 13);
    } else {
        mode = 4 * field(a, g, 3, 4, 2) + 2 * bit(a, g, 2, 2) + bit(a, g, 2, 7);
        reset = 2 * bit(a, g, 2, 15) + bit(a, g, 2, 14);
        invert = !bit(a, g, 2, 13);
    }
    sim_eq_equation_t *q = eq_equation(a->e, id, "ck");
    q->negated = invert;
    if (mode == (a->enhanced ? 13 : 3))
        single(a, q, pin(a, a->package->clock, 0), 0);
    else if (mode == (a->enhanced ? 14 : 6)) {
        if (!diverted(a, g, 12) || bit(a, g, a->edge - 37, column(a, 12)))
            bad("missing ispLSI clock product");
        product(a, g, 12, q, 0);
    } else if (!a->enhanced && (mode == 5 || mode == 15))
        clock_line(a, q, mode == 5 ? 2 : 1);
    else if (a->enhanced && (mode == 7 || mode == 11))
        clock_line(a, q, mode == 7 ? 2 : 1);
    else
        bad("unsupported ispLSI register clock");

    if (reset == 3 && !a->reset) return;
    q = eq_equation(a->e, id, "ar");
    if (a->reset) single(a, q, pin(a, a->reset, 0), 1);
    if (reset == 3) return;
    unsigned t = reset == 2 ? 12 : 19;
    if (!reset || !diverted(a, g, t) || bit(a, g, a->edge - 37, column(a, t)) ||
        (t == 19 && !bit(a, g, 2, a->enhanced ? 9 : 16)))
        bad("unsupported ispLSI register clear");
    product(a, g, t, q, 0);
}

static void logic(array_t *a, unsigned index)
{
    unsigned g = index / 4, bank = 3 - index % 4, id = a->cell[index] - 1;
    unsigned first = bank == 3 ? 13 : 4 * bank;
    int fast, reg;
    unsigned xor_mode;
    if (a->enhanced) {
        unsigned x = bank * 5;
        unsigned normal = bank == 1 ? bit(a, g, 3, 8) : bit(a, g, 4, bank ? x + 4 : 6);
        unsigned bypass = bank == 1 ? bit(a, g, 3, 7) : bit(a, g, 4, x + 2);
        if (!normal && !bypass) bad("unknown ispLSI E output mode");
        reg = normal && bypass;
        fast = reg ? !bit(a, g, 4, x + 3) : !normal;
        /* The second bank keeps its XOR fuses in the first bank's group. */
        xor_mode = 2 * bit(a, g, 4, bank == 1 ? 5 : x + 1) +
                   bit(a, g, 4, bank == 1 ? 4 : bank == 2 ? 9 : x);
    } else {
        unsigned x = 5 * bank;
        if (bank & 1) x += 4;
        /* odd banks count their fuses down from x, even banks up */
        unsigned x1 = bank & 1 ? x - 1 : x + 1, x2 = bank & 1 ? x - 2 : x + 2;
        unsigned x3 = bank & 1 ? x - 3 : x + 3;
        reg = bit(a, g, 3, bank == 2 ? 15 : x3);
        fast = !bit(a, g, 3, x2);
        xor_mode = 2 * bit(a, g, 3, x) + bit(a, g, 3, x1);
    }
    sim_eq_equation_t *q = eq_equation(a->e, id, reg ? "d" : "");
    if (fast) {
        for (unsigned t = first; t < first + 4; t++)
            product(a, g, t, q, 0);
    } else {
        sum(a, g, bank, q, 0);
        if (xor_mode == 1) {
            if (!diverted(a, g, first))
                q->negated = 1;
            else {
                if (bit(a, g, a->edge - 37, column(a, first))) bad("missing ispLSI XOR product");
                q->ngroups = 2;
                product(a, g, first, q, 1);
            }
        } else if (xor_mode == 2 && a->enhanced) {
            q->ngroups = 2;
            sum(a, g, (bank + 3) % 4, q, 1);
        } else if (xor_mode != 3)
            bad("unsupported ispLSI XOR mode");
    }
    if (reg) control(a, g, id);
}

/* Product 19 of a GLB can drive an output enable line instead of the
 * register clear. */
static int enable_product(const array_t *a, unsigned g)
{
    return diverted(a, g, 19) && !bit(a, g, a->edge - 37, column(a, 19)) &&
           !bit(a, g, 2, a->enhanced ? 9 : 16);
}

static void global_enable(array_t *a, sim_eq_equation_t *q, unsigned line)
{
    unsigned p = a->package->goe[line];
    if (!p) bad("unsupported ispLSI global output enable");
    single(a, q, pin(a, p, 0), 0);
}

/* The original die has two enable lines in each megablock, one from
 * each half. The E die shares eight lines across the device: the
 * global enable pins, then counting down from the last, product 19 of
 * GLB 6 in each megablock. */
static unsigned enable_source(const array_t *a, unsigned g, unsigned line)
{
    unsigned found = 0;
    if (a->enhanced) {
        unsigned mb = 7 - line;
        if (mb >= a->blocks / 8 || !enable_product(a, 8 * mb + 6))
            bad("unsupported ispLSI E output enable");
        return 8 * mb + 6;
    }
    unsigned first = (g & ~7u) + 4 * line;
    for (unsigned j = first; j < first + 4; j++) {
        if (!enable_product(a, j)) continue;
        if (found) bad("multiple ispLSI products drive one output enable");
        found = 1 + j;
    }
    if (!found) bad("missing ispLSI output enable product");
    return found - 1;
}

static void outputs(array_t *a)
{
    for (unsigned io = 0; io < 2 * a->blocks; io++) {
        unsigned g = io / 2, x = lane(a, io), mb = g & ~7u, source = 0, line = 8;
        int enabled, invert, polarity, global = 0, bypass = 0;
        if (a->enhanced) {
            unsigned start = 10 * x, select = field(a, g, 1, start, 8);
            if (!bit(a, g, 2, start)) bad("unsupported ispLSI E output enable");
            for (unsigned j = 0; j < 8; j++) {
                if (select & (128 >> j)) continue;
                if (line != 8) bad("multiple ispLSI E output enable lines");
                line = j;
            }
            polarity = bit(a, g, 1, start + 8);
            invert = bit(a, g, 0, start + 5);
            global = line < 2;
        } else {
            if (bit(a, g, 1, x ? 18 : 1) && bit(a, g, 0, x ? 17 : 2))
                bad("unsupported ispLSI output enable");
            if (!bit(a, g, 0, x ? 17 : 2)) line = bit(a, g, 1, x ? 18 : 1);
            /* The C die sets a second fuse for a product line of
             * either half; without it the line is a global enable pin. */
            if (a->dense && bit(a, g, 1, 19 * x)) {
                if (line == 8) bad("unsupported ispLSI output enable");
            } else if (a->dense && line != 8)
                global = 1;
            polarity = bit(a, g, 0, x ? 18 : 1);
            invert = !bit(a, g, a->blocks == 32 ? 0 : 2, a->blocks == 32 ? 6 + x : x ? 11 : 8);
            /* The C die can bypass the output routing pool. */
            bypass = bit(a, g, 2, x ? 10 : 9);
            if ((bypass && !a->dense) || (a->blocks == 32 && !bit(a, g, 2, x ? 11 : 8)))
                bad("unsupported ispLSI output mode");
        }
        /* A fixed enable is on when its fuse is programmed. A product
         * enable is inverted when it is programmed. */
        enabled = line != 8 || !polarity;
        for (unsigned j = 0; j < 8; j++) {
            unsigned fuse =
                a->enhanced ? bit(a, g, 2, 10 * x + 1 + j) : bit(a, mb + j, 1, 17 - io % 16);
            if (fuse) continue;
            if (source) bad("multiple ispLSI routes to one pad");
            source = 1 + 4 * (mb + j) + io % 4;
        }
        if (bypass) {
            /* Cells 2j and 2j+1 of a megablock take outputs 2 and 3 of
             * GLB j when j is even, outputs 0 and 1 when j is odd. */
            unsigned c = io % 16, j = c / 2;
            if (source) bad("ispLSI output route and bypass disagree");
            source = 1 + 4 * (mb + j) + (j & 1 ? 0 : 2) + (c & 1);
            if (enabled) a->bypass[a->nbypass++] = pad(a->package, io);
        }
        if (enabled != (source != 0)) bad("ispLSI output route and enable disagree");
        if (!enabled) continue;
        unsigned id = pin(a, pad(a->package, io), 1);
        single(a, eq_equation(a->e, id, ""), cell(a, source - 1), invert);
        if (line == 8) continue;
        sim_eq_equation_t *q = eq_equation(a->e, id, "oe");
        q->negated = !polarity;
        if (global)
            global_enable(a, q, line);
        else
            product(a, enable_source(a, g, line), 19, q, 0);
    }
}

/* Pull-ups and slew rates. Each pad has a pull-up, on while its fuse
 * on the first row of its GLB is intact. The E die also has a slew
 * fuse for each pad, intact for the slow rate; the other dies have no
 * slew control. The pull-up fuses of the dedicated inputs Y0 to Y3 are
 * scattered over the edge rows; g is -1 where the package has no pin.
 * The fitter leaves the fuse of the 1016 Y1 intact while Y1 is the
 * reset pin, whose pull-up no fit has shown. */
typedef struct {
    unsigned char blocks, enhanced, dense;
    signed char y[4][3];
} input_pull_t;

static const input_pull_t input_pulls[] = {
    {16, 0, 0, {{15, 0, 19}, {8, 0, 10}, {6, 0, 19}, {-1}}},
    {24, 0, 0, {{22, 0, 19}, {13, 0, 0}, {13, 0, 9}, {10, 0, 0}}},
    {32, 0, 0, {{30, 0, 19}, {17, 0, 0}, {17, 0, 9}, {14, 0, 0}}},
    {48, 0, 0, {{46, 0, 19}, {25, 0, 0}, {25, 0, 9}, {22, 0, 0}}},
    {48, 0, 1, {{46, 0, 19}, {25, 0, 0}, {25, 0, 9}, {22, 0, 0}}},
    {16, 1, 1, {{15, 3, 18}, {15, 3, 1}, {15, 3, 2}, {-1}}},
    {32, 1, 1, {{31, 3, 2}, {15, 3, 1}, {15, 3, 5}, {15, 3, 2}}},
    {48, 1, 1, {{0, 3, 2}, {23, 3, 2}, {23, 3, 14}, {23, 3, 1}}}};

static void electrical(array_t *a)
{
    const input_pull_t *in = NULL;
    for (unsigned j = 0; j < sizeof(input_pulls) / sizeof(input_pulls[0]); j++)
        if (input_pulls[j].blocks == a->blocks && input_pulls[j].enhanced == a->enhanced &&
            input_pulls[j].dense == a->dense)
            in = &input_pulls[j];
    for (unsigned i = 0; i < a->e->nsignals; i++) {
        sim_eq_signal_t *s = &a->e->signals[i];
        if (!s->pin || (s->role != SIM_EQ_INPUT && s->role != SIM_EQ_OUTPUT)) continue;
        for (unsigned k = 0; k < 4 && in; k++) {
            unsigned pin = k ? a->package->y[k - 1] : a->package->clock;
            const signed char *f = in->y[k];
            if (pin == s->pin && f[0] >= 0 && pin != a->reset)
                s->termination = bit(a, f[0], f[1], f[2]) ? 2 : 0;
        }
        for (unsigned io = 0; io < 2 * a->blocks; io++) {
            if (pad(a->package, io) != s->pin) continue;
            unsigned g = io / 2, side = lane(a, io);
            unsigned x = a->enhanced ? 10 * side + 3 : side ? 11 : 8;
            s->termination = bit(a, g, 0, x) ? 2 : 0;
            if (a->enhanced && s->role == SIM_EQ_OUTPUT) s->slow = (unsigned char)bit(a, g, 0, x + 1);
        }
    }
}

/* The device options of the last decoded map, for sim_load_options:
 * Y1 as reset on the 1016, the use of the 1016 Y2 pin (also the ISP
 * clock) as an input, and the pull-up and slew of each used pad. */
enum { LSI_PADS = 160 };
static struct {
    int active, has_y1, y1_reset, y2_input, has_slew;
    unsigned npads, pin[LSI_PADS], nbypass, bypass[96];
    unsigned char pull[LSI_PADS], output[LSI_PADS], slow[LSI_PADS];
} g_lsi;

void lsi_reset(void)
{
    g_lsi.active = 0;
    lsi2_reset();
}

int lsi_active(void) { return g_lsi.active || lsi2_active(); }

int lsi_bypass_pin(unsigned pin)
{
    for (unsigned i = 0; g_lsi.active && i < g_lsi.nbypass; i++)
        if (g_lsi.bypass[i] == pin) return 1;
    return 0;
}

void lsi_options(sim_options_t *o)
{
    char key[40];
    if (lsi2_active()) {
        lsi2_options(o);
        return;
    }
    snprintf(o->family, sizeof(o->family), "isplsi");
    if (g_lsi.has_y1) {
        sim_option_add(o, "y1-reset", "%s", g_lsi.y1_reset ? "on" : "off");
        sim_option_add(o, "y2-input", "%s", g_lsi.y2_input ? "on" : "off");
    }
    for (unsigned i = 0; i < g_lsi.npads; i++) {
        snprintf(key, sizeof(key), "pin %u pull-up", g_lsi.pin[i]);
        sim_option_add(o, key, "%s", g_lsi.pull[i] ? "on" : "off");
        if (!g_lsi.has_slew || !g_lsi.output[i]) continue;
        snprintf(key, sizeof(key), "pin %u slew", g_lsi.pin[i]);
        sim_option_add(o, key, "%s", g_lsi.slow[i] ? "slow" : "fast");
    }
}

static void remember(const array_t *a)
{
    lsi2_reset();
    memset(&g_lsi, 0, sizeof(g_lsi));
    g_lsi.active = 1;
    g_lsi.has_y1 = a->blocks == 16;
    g_lsi.y1_reset = a->reset != 0;
    g_lsi.has_slew = a->enhanced;
    g_lsi.nbypass = a->nbypass;
    memcpy(g_lsi.bypass, a->bypass, sizeof(g_lsi.bypass));
    for (unsigned i = 0; i < a->e->nsignals && g_lsi.npads < LSI_PADS; i++) {
        const sim_eq_signal_t *s = &a->e->signals[i];
        if (!s->pin || (s->role != SIM_EQ_INPUT && s->role != SIM_EQ_OUTPUT) || s->pin == a->reset) continue;
        if (a->blocks == 16 && s->pin == a->package->y[1]) g_lsi.y2_input = 1;
        unsigned k = 0;
        while (k < g_lsi.npads && g_lsi.pin[k] != s->pin) k++;
        if (k == g_lsi.npads) {
            g_lsi.pin[g_lsi.npads++] = s->pin;
            g_lsi.pull[k] = s->termination == 2;
        }
        if (s->role == SIM_EQ_OUTPUT) {
            g_lsi.output[k] = 1;
            g_lsi.slow[k] = s->slow != 0;
        }
    }
}

int lsi_decode(sim_equations_t *e, const char *device, const char *description,
               const unsigned char *bits, unsigned count, unsigned pins, int protected_map)
{
    int found = lsi2_decode(e, device, description, bits, count, pins, protected_map);
    if (found) return found;
    const part_t *d = identify(device);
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
        const part_t *header = identify(s);
        if (!header) continue;
        if ((*device && !d) || (d && d != header)) bad("ispLSI device and header disagree");
        d = header;
    }
    if (!d) return 0;
    array_t a = {0};
    a.e = e;
    a.bits = bits;
    a.blocks = d->blocks;
    a.package = packages + d->package;
    a.enhanced = d->name[10] == 'e';
    a.dense = d->name[10] != 'l';
    a.width = 10 * d->blocks;
    a.height = rows(d);
    a.edge = 42 + a.enhanced;
    if (count != a.width * a.height || (pins && pins != a.package->count))
        bad("ispLSI fuse count or package mismatch");
    if (protected_map) bad("unsupported ispLSI security or signature field");
    /* The 1016 can take Y1 as a clock; it then has no global reset. */
    a.reset = a.package->reset;
    if (a.blocks == 16 && !bit(&a, 15, a.enhanced ? 3 : 0, a.enhanced ? 0 : 120)) a.reset = 0;
    snprintf(e->device, sizeof(e->device), "%s", d->name);
    e->npins = a.package->count;
    routing(&a);
    outputs(&a);
    /* Storage clocks can bring in more cells, whose products can read
     * more stored pads. */
    for (unsigned j = 0, k = 0; j < a.count || k < a.nstorage;) {
        if (j < a.count)
            logic(&a, a.pending[j++]);
        else
            storage(&a, a.storage[k++]);
    }
    electrical(&a);
    remember(&a);
    return 1;
}
