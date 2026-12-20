/* SPDX-License-Identifier: BSD-2-Clause
 * MAX 9000. Twenty LABs of sixteen cells sit in four rows of five.
 * Each cell has five 114-bit products: 49 LAB lines in both phases and
 * the sixteen shareable expanders of its LAB. Lines 0 to 32 select a
 * row channel, lines 33 to 48 are local feedback. Cells drive their
 * own row channel and up to three column channels. The interconnect
 * is resolved from the sinks back to exactly one driver, and every
 * programmed switch must be used by some path.
 */
#include "max9000.h"
#include "equations.h"
#include "sim.h"
#include <stdint.h>

enum {
    CELLS = 320,
    CONTROL = 182400,
    LOCAL = 190080,
    PAD = 194040,
    COLPAD = 196664,
    GLOBAL = 201464,
    END = 201551,
    SIDE = 64,
    PADS = 164,
    NONE = 255
};

typedef struct {
    const char *name;
    unsigned pins, layout;
    int enhanced;
} part_t;
static const part_t parts[] = {{"epm9320lc84", 84, 0, 0},   {"epm9320rc208", 208, 1, 0},
                               {"epm9320gc280", 280, 2, 0}, {"epm9320bc356", 356, 3, 0},
                               {"epm9320alc84", 84, 0, 1},  {"epm9320arc208", 208, 1, 1},
                               {"epm9320abc356", 356, 3, 1}};

/* Package leads or balls of the 64 side pads (16 per row, top row
 * first), the 100 column pads (20 per column) and the four dedicated
 * inputs. A dash marks a pad without a lead. */
static const char *const pad_names[4] = {
    "- - - - - - - - 27 58 - - 26 59 - - - - - - - - - - 23 62 - - 22 63 - - - - - - - - "
    "- - 20 65 - - 19 66 - - - - - - - - - - 17 68 - - 16 69 - - - - 31 12 - - 32 11 - - "
    "- - - - 33 10 - - 34 9 - - 35 8 - - 36 7 - - - - - - 38 5 - - 39 4 - - 40 3 - - 41 "
    "2 - - - - - - 44 83 - - 45 82 - - 46 81 - - 47 80 - - - - - - 49 78 - - 50 77 - - "
    "51 76 - - 52 75 - - - - - - 53 74 - - 54 73 13 1 84 72",
    "- - - - - - - - 117 40 - 39 119 38 120 37 - - - - - - 123 - 124 34 125 33 126 32 - "
    "- - - - - - - - 29 129 28 130 27 131 26 - - - - - - - - 134 - 135 23 136 22 137 21 "
    "- - 107 154 106 155 105 156 104 157 103 158 101 160 100 161 99 162 98 163 97 164 96 "
    "165 95 166 94 167 93 168 92 169 90 171 89 172 88 173 87 174 86 175 84 177 83 178 82 "
    "179 81 180 80 181 77 184 76 185 75 186 74 187 73 188 71 190 70 191 69 192 68 193 67 "
    "194 65 196 64 197 63 198 62 199 61 200 60 201 59 202 58 203 57 204 56 205 54 207 53 "
    "208 52 1 51 2 50 3 153 182 183 4",
    "C18 C2 A19 C3 D17 D3 B18 B1 D18 D2 B19 C1 E17 E3 C19 D1 F16 E2 D19 E1 F17 F4 E18 F2 "
    "G16 F3 E19 F1 G17 G4 F18 G2 H16 G3 F19 G1 H17 H4 G18 H2 J16 H3 G19 H1 J17 J4 H18 J2 "
    "K16 J3 H19 J1 K17 K3 J18 K1 L17 K4 J19 K2 L16 L3 K18 L1 C17 W19 A17 U16 B17 V18 A16 "
    "V16 C16 W18 B16 W17 A15 U15 C15 W16 B14 V15 B15 W15 A14 U14 C14 W14 B13 V14 D13 W13 "
    "A13 T12 B12 U13 D12 V12 A12 V13 C13 W12 B11 T11 A11 U12 C12 V11 A10 T10 D11 W11 B10 "
    "U11 C10 W10 A8 U9 D10 W9 A7 T9 B9 V9 B8 W8 A6 V8 C9 W7 A5 U8 D9 W6 C8 V6 A4 V7 B7 "
    "W5 B5 T8 C7 V5 A3 U7 D8 W4 B4 T7 D7 V4 A2 U6 B3 U5 C6 W3 A1 T6 C5 V3 B2 U4 V17 V10 "
    "U10 W2",
    "E3 F26 F5 F22 E2 F24 F3 F25 G5 G24 G3 G22 G2 G23 H5 H25 H3 H22 J5 H24 J4 J24 J3 J22 "
    "J2 K25 K5 K24 K3 K23 L5 K22 L3 L25 L2 L24 M5 L22 M4 M24 M3 M23 L1 M22 N5 N24 M2 N23 "
    "N3 N22 M1 P25 P5 P24 N2 P22 P3 R25 P2 R24 R5 R23 R4 R22 E5 AC4 C1 AC5 D5 AC3 C2 AD2 "
    "C3 AD3 B2 AD5 C5 AE2 B3 AE3 A3 AD6 C6 AF3 C7 AD7 C8 AD8 A4 AF6 C9 AD9 A5 AE8 A6 AF9 "
    "A7 AD10 C10 AE10 A8 AF10 A10 AD11 C11 AF11 A11 AD12 C12 AF12 A12 AF13 C13 AE13 C14 "
    "AD14 A14 AF15 A15 AD15 C15 AF16 A16 AD16 C16 AF17 A17 AE17 B17 AD17 C17 AF18 A19 "
    "AF21 A20 AD18 C18 AF22 A23 AF23 A24 AD19 C19 AD20 C20 AD21 C21 AF24 C24 AE24 C22 "
    "AD22 C25 AE25 C26 AD24 D24 AD25 D22 AC22 D25 AD26 E24 AB22 AD1 AD13 AF14 AC24"};

/* Grid packages number their balls in ball order, A1 first, over the
 * balls present. The outer rows are full; the others keep five
 * balls at each end. */
typedef struct {
    unsigned size, full;
} grid_t;
static const grid_t grids[2] = {{19, 5}, {26, 3}};
static const char *const row_letters[26] = {"A",  "B",  "C",  "D",  "E",  "F", "G", "H", "J",
                                            "K",  "L",  "M",  "N",  "P",  "R", "T", "U", "V",
                                            "W",  "Y",  "AA", "AB", "AC", "AD", "AE", "AF"};

static int ball_present(const grid_t *g, unsigned row, unsigned col)
{
    return row < g->full || row >= g->size - g->full || col < 5 || col >= g->size - 5;
}

static int ball_label(unsigned layout, unsigned pin, char *out, size_t size)
{
    const grid_t *g = &grids[layout - 2];
    unsigned n = 0;
    for (unsigned r = 0; r < g->size; r++)
        for (unsigned c = 0; c < g->size; c++)
            if (ball_present(g, r, c) && ++n == pin) {
                snprintf(out, size, "%s%u", row_letters[r], c + 1);
                return 1;
            }
    return 0;
}

static unsigned ball_number(unsigned layout, const char *label)
{
    char name[8];
    for (unsigned pin = 1;; pin++) {
        if (!ball_label(layout, pin, name, sizeof(name))) return 0;
        if (!strcmp(name, label)) return pin;
    }
}

static const part_t *identify(const char *name)
{
    size_t len = strcspn(name, "-");
    if (name[len]) {
        const char *s = name + len + 1;
        size_t n = strspn(s, "0123456789");
        if (!n || n > 2 || s[n]) return NULL;
    }
    for (unsigned i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
        if (len == strlen(parts[i].name) && !strncasecmp(name, parts[i].name, len))
            return &parts[i];
    return NULL;
}

void max9_devices(FILE *out)
{
    for (unsigned i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
        fprintf(out, "%s\t%u\t%u\tdecode,step,export\n", parts[i].name, parts[i].pins,
                END + 16 * parts[i].enhanced);
}

void max9_ball(const char *device, unsigned pin, char *ball, size_t size)
{
    const part_t *p = identify(device);
    if (p && p->layout >= 2) ball_label(p->layout, pin, ball, size);
}

/* Pin numbers of the pads, 0 for a pad without a lead. */
static void pad_pins(unsigned layout, unsigned *pins)
{
    const char *s = pad_names[layout];
    for (unsigned k = 0; k < PADS + 4; k++) {
        char token[8];
        size_t n = strcspn(s, " ");
        snprintf(token, sizeof(token), "%.*s", (int)n, s);
        s += n + (s[n] == ' ');
        pins[k] = *token == '-'   ? 0
                  : layout >= 2 ? ball_number(layout, token)
                                : (unsigned)atoi(token);
    }
}

/* Row channel selected by option k of LAB line l. */
static const unsigned char line_channel[33][6] = {
    {0, 16, 32, 48, 64, 80},      {0, 17, 33, 50, 66, 81},      {1, 16, 36, 51, 67, 82},
    {3, 20, 32, 53, 69, 86},      {6, 23, 40, 48, 74, 90},      {11, 27, 44, 63, 64, 95},
    {15, 18, 34, 49, 65, 80},     {2, 17, 47, 49, 70, 84},      {5, 31, 33, 52, 65, 83},
    {7, 18, 35, 50, 72, 85},      {9, 19, 34, 55, 66, 91},      {12, 22, 46, 60, 78, 81},
    {1, 28, 35, 54, 68, 84},      {2, 29, 36, 56, 76, 93},      {4, 24, 37, 51, 75, 88},
    {10, 21, 39, 62, 67, 85},     {14, 26, 43, 58, 77, 82},     {3, 19, 38, 52, 73, 89},
    {4, 20, NONE, 57, 68, 83},    {5, 21, 41, 53, 71, 87},      {13, NONE, 42, 54, 69, 92},
    {8, 25, 37, 59, 70, 86},      {6, 22, 38, 55, 72, 87},      {7, 23, 39, 56, 73, 88},
    {8, 24, 40, 57, 71, 89},      {9, 25, 41, NONE, 74, 94},    {10, 30, 45, 61, 75, 90},
    {11, 26, 42, 60, 76, 91},     {12, 27, 43, 61, NONE, 92},   {13, 28, 44, 62, 77, 93},
    {14, 29, 45, 63, 78, 94},     {NONE, 30, 46, 58, 79, 95},   {15, 31, 47, 59, 79, NONE}};

/* Cell m of column c owns row channel base(m) + offset. */
static const char channel_offset[16][6] = {"03412", "02314", "24031", "20413", "43210", "04231",
                                           "43012", "14302", "13240", "41230", "14230", "20431",
                                           "02134", "21304", "23014", "04132"};
static unsigned channel_base(unsigned m) { return 12 * (m / 2) + 5 * (m % 2); }
static unsigned own_channel(unsigned m, unsigned c)
{
    return channel_base(m) + (unsigned)(channel_offset[m][c] - '0');
}

/* The two extra channels of each pair of cells, swapped between
 * the halves of a row in alternate columns. */
static unsigned extra_channel(unsigned m, unsigned c)
{
    unsigned h = m % 8, n = 12 * (h / 2) + 10 + h % 2;
    return (c % 2 == 0) != (m >= 8) ? n : n + 48;
}

/* Input switches of the side pads (bits 29 and 30) to row channels
 * and of the column pads to column channels. */
static const unsigned char side_input[2][16] = {
    {5, 6, 0, 1, 2, 3, 4, 7, 58, 59, 70, 71, 82, 83, 85, 86},
    {10, 11, 22, 23, 34, 35, 46, 47, 89, 90, 91, 84, 92, 93, 94, 95}};
static const unsigned char column_input[2][20] = {
    {1, 6, 2, 4, 5, 7, 8, 10, 11, 13, 14, 16, 19, 22, 25, 28, 17, 18, 20, 23},
    {26, 29, 30, 32, 35, 38, 31, 33, 34, 36, 37, 39, 40, 42, 45, 41, 43, 44, 46, 47}};
static const unsigned dedicated_channel[4] = {58, 59, 70, 71};

enum { GLOBAL_CLEAR = 73, GLOBAL_CLEAR_INVERTED = 74, GLOBAL_CLOCK = 77, GLOBAL_CLOCK2 = 80 };

/* Eleven peripheral lines reach every pad: two clocks, seven output
 * enables and two clears. Each is driven from row channel 89 to 93 of
 * one row through five global bits starting at line_base, the clears
 * also from dedicated input 0 or 3 through global bit 61 or 67. */
enum { CLK0, CLK1, OE0, OE1, OE2, OE3, OE4, OE5, OE6, CLR0, CLR1, LINES };
static const unsigned char line_base[LINES] = {16, 21, 26, 31, 36, 41, 46, 51, 56, 62, 68};
static const unsigned char line_row[LINES] = {3, 2, 2, 1, 0, 1, 0, 3, 2, 0, 1};
/* Lines selected by pad bits 2 to 9 for the output enable and by
 * bits 12 to 17 for the clock enable of the I/O cell register. */
static const unsigned char enable_line[8] = {CLR1, OE0, OE1, OE2, OE3, OE4, OE5, OE6};
static const unsigned char clock_enable_line[6] = {OE0, OE1, OE2, OE3, OE4, CLR0};

static void bad(const char *s) { fatal_error(ERR_JEDEC_DEVICE, s); }

typedef struct {
    sim_equations_t *e;
    const unsigned char *bits;
    const part_t *p;
    unsigned pins[PADS + 4];
    unsigned signal[CELLS], mode[CELLS], expander[CELLS];
    unsigned ioc[PADS];          /* I/O cell register signal + 1 */
    sim_eq_literal_t line[LINES]; /* resolved peripheral line + 1 */
    unsigned char active[CELLS], visiting[2][4 * 96];
    unsigned char used[END - CONTROL];
} array_t;

static unsigned field(const unsigned char *b, unsigned count)
{
    unsigned v = 0;
    for (unsigned i = 0; i < count; i++)
        v |= (unsigned)b[i] << i;
    return v;
}

static int on(array_t *a, unsigned pos) { return !a->bits[pos]; }
static void take(array_t *a, unsigned pos) { a->used[pos - CONTROL] = 1; }
static unsigned cfg(unsigned cell) { return CONTROL + 24 * cell; }
static unsigned side_pad(unsigned k) { return PAD + 41 * k; }
static unsigned column_pad(unsigned k) { return COLPAD + 48 * (k - SIDE); }
static unsigned cell_at(unsigned m, unsigned r, unsigned c) { return (r * 5 + c) * 16 + m; }

static unsigned port(array_t *a, unsigned k, int role)
{
    char name[16];
    unsigned n = a->pins[k];
    snprintf(name, sizeof(name), "P%u", n);
    return eq_signal(a->e, name, "", n, role, 0, 0);
}

static unsigned cell_output(array_t *a, unsigned cell)
{
    if (!a->signal[cell]) bad("MAX 9000 feedback from an unused cell");
    return a->signal[cell] - 1;
}

/* A driver found for a channel, recorded with the switch it uses. */
typedef struct {
    int kind; /* 0 cell, 1 column channel, 2 side pad, 3 column pad, 4 dedicated */
    unsigned index, sw;
} driver_t;

static void add_driver(driver_t *d, unsigned *n, int kind, unsigned index, unsigned sw)
{
    if (*n == 2) return;
    d[(*n)++] = (driver_t){kind, index, sw};
}

static unsigned column_channel(array_t *a, unsigned n, unsigned c);

static unsigned resolve(array_t *a, driver_t *d, unsigned n, unsigned c)
{
    if (!n) bad("undriven MAX 9000 channel");
    if (n > 1) bad("conflicting MAX 9000 channel drivers");
    take(a, d->sw);
    switch (d->kind) {
    case 0: return cell_output(a, d->index);
    case 1: return column_channel(a, d->index, c);
    case 2:
    case 3:
        /* An input register replaces the pin on its channels. */
        if (a->ioc[d->index]) return a->ioc[d->index] - 1;
        return port(a, d->index, SIM_EQ_INPUT);
    default: return port(a, PADS + d->index, SIM_EQ_INPUT);
    }
}

static unsigned row_channel(array_t *a, unsigned n, unsigned r)
{
    driver_t d[2];
    unsigned count = 0, column = 0;
    for (unsigned c = 0; c < 5; c++)
        for (unsigned m = 0; m < 16; m++) {
            unsigned base = cfg(cell_at(m, r, c));
            if (own_channel(m, c) == n) {
                if (on(a, base + 14)) add_driver(d, &count, 0, cell_at(m, r, c), base + 14);
                for (unsigned k = 0; k < 3; k++)
                    if (on(a, base + 15 + k)) {
                        add_driver(d, &count, 1, 3 * m + k, base + 15 + k);
                        column = c;
                    }
            }
            if (extra_channel(m, c) == n)
                for (unsigned k = 0; k < 3; k++)
                    if (on(a, base + 21 + k)) {
                        add_driver(d, &count, 1, 3 * m + k, base + 21 + k);
                        column = c;
                    }
        }
    for (unsigned p = 0; p < 16; p++)
        for (unsigned k = 0; k < 2; k++)
            if (side_input[k][p] == n && on(a, side_pad(16 * r + p) + 29 + k))
                add_driver(d, &count, 2, 16 * r + p, side_pad(16 * r + p) + 29 + k);
    for (unsigned j = 0; j < 4; j++)
        if (dedicated_channel[j] == n && on(a, GLOBAL + 4 * r + j))
            add_driver(d, &count, 4, j, GLOBAL + 4 * r + j);
    if (a->visiting[0][96 * r + n]) bad("MAX 9000 routing loop");
    a->visiting[0][96 * r + n] = 1;
    unsigned s = resolve(a, d, count, column);
    a->visiting[0][96 * r + n] = 0;
    return s;
}

static unsigned column_channel(array_t *a, unsigned n, unsigned c)
{
    driver_t d[2];
    unsigned count = 0, m = n / 3, k = n % 3;
    for (unsigned r = 0; r < 4; r++) {
        unsigned sw = cfg(cell_at(m, r, c)) + 18 + k;
        if (on(a, sw)) add_driver(d, &count, 0, cell_at(m, r, c), sw);
    }
    for (unsigned p = 0; p < 20; p++)
        for (unsigned j = 0; j < 2; j++) {
            unsigned k2 = SIDE + 20 * c + p;
            if (column_input[j][p] == n && on(a, column_pad(k2) + 29 + j))
                add_driver(d, &count, 3, k2, column_pad(k2) + 29 + j);
        }
    if (a->visiting[1][48 * c + n]) bad("MAX 9000 routing loop");
    a->visiting[1][48 * c + n] = 1;
    unsigned s = resolve(a, d, count, c);
    a->visiting[1][48 * c + n] = 0;
    return s;
}

static unsigned lab_line(array_t *a, unsigned lab, unsigned line)
{
    if (line >= 33) return cell_output(a, lab * 16 + line - 33);
    unsigned base = LOCAL + 198 * lab + 6 * line, sel = NONE;
    for (unsigned k = 0; k < 6; k++)
        if (on(a, base + k)) {
            if (sel != NONE) bad("conflicting MAX 9000 LAB line options");
            sel = k;
        }
    if (sel == NONE) bad("unconnected MAX 9000 LAB line");
    if (line_channel[line][sel] == NONE) bad("unverified MAX 9000 LAB line option");
    take(a, base + sel);
    return row_channel(a, line_channel[line][sel], lab / 5);
}

static const unsigned char *product_bits(array_t *a, unsigned cell, unsigned t)
{
    return a->bits + 570 * cell + 114 * t;
}

static int erased(array_t *a, unsigned cell, unsigned t)
{
    return !memchr(product_bits(a, cell, t), 0, 114);
}

/* Every pair and expander connected: the product is always false.
 * An erased product is always true. */
static int tied_low(array_t *a, unsigned cell, unsigned t)
{
    return !memchr(product_bits(a, cell, t), 1, 114);
}

static int never_true(const unsigned char *b)
{
    for (unsigned j = 0; j < 49; j++)
        if (!b[2 * j] && !b[2 * j + 1]) return 1;
    return 0;
}

static unsigned expander(array_t *a, unsigned cell);

static void product(array_t *a, unsigned cell, unsigned t, sim_eq_equation_t *q, unsigned group)
{
    const unsigned char *b = product_bits(a, cell, t);
    if (tied_low(a, cell, t)) return;
    sim_eq_literal_t lit[65];
    unsigned n = 0;
    for (unsigned j = 0; j < 49; j++) {
        int positive = !b[2 * j], negative = !b[2 * j + 1];
        if (positive && negative) return; /* never true */
        if (positive || negative)
            lit[n++] = (sim_eq_literal_t){lab_line(a, cell / 16, j), negative};
    }
    for (unsigned j = 0; j < 16; j++)
        if (!b[98 + j]) lit[n++] = (sim_eq_literal_t){expander(a, cell / 16 * 16 + j), 0};
    eq_add_term(a->e, q, group, lit, n, 0);
}

/* The shareable expander of a cell is its inverted first product.
 * Expanders are created before any cell equation, because a new
 * equation can move those already allocated. */
static unsigned expander(array_t *a, unsigned cell)
{
    if (a->expander[cell] == 1) bad("MAX 9000 expander loop");
    if (a->expander[cell]) return a->expander[cell] - 2;
    if (!(a->mode[cell] & 1) || erased(a, cell, 0) || tied_low(a, cell, 0))
        bad("unverified MAX 9000 expander");
    a->expander[cell] = 1;
    const unsigned char *b = product_bits(a, cell, 0);
    for (unsigned j = 0; j < 16 && !never_true(b); j++)
        if (!b[98 + j]) expander(a, cell / 16 * 16 + j);
    char name[16];
    snprintf(name, sizeof(name), "X%u", cell + 1);
    unsigned id = eq_signal(a->e, name, "", 0, SIM_EQ_INTERMEDIATE, 0, 0);
    a->expander[cell] = id + 2;
    sim_eq_equation_t *q = eq_equation(a->e, id, "");
    q->negated = 1;
    product(a, cell, 0, q, 0);
    return id;
}

static void expanders(array_t *a, unsigned cell)
{
    for (unsigned t = 0; t < 5; t++) {
        const unsigned char *b = product_bits(a, cell, t);
        if (never_true(b)) continue;
        for (unsigned j = 0; j < 16; j++)
            if (!b[98 + j]) expander(a, cell / 16 * 16 + j);
    }
}

static void single(sim_equations_t *e, unsigned id, const char *ext, unsigned source, int inv)
{
    sim_eq_literal_t v = {source, inv};
    eq_add_term(e, eq_equation(e, id, ext), 0, &v, 1, 0);
}

/* Mode bits: 0, 3 and 7 take the first, fourth and third products
 * out of the sum, 2 and 4 send the third and fifth to clear and
 * preset. Bit 1 sends the second product to the XOR, which takes
 * the sum only with bit 9; without bit 1, bit 9 inverts the sum.
 * Bits 5 and 12 clock from the fourth product, otherwise it is the
 * enable of a global clock: dedicated input 2 with bit 12 alone,
 * dedicated input 1 without either. Bit 6 selects the global clear, bit 8 a
 * T flip-flop, and bits 10 and 13 bypass the register. */
static const unsigned short verified_modes[] = {
    0x0011, 0x0019, 0x0051, 0x0059, 0x008b, 0x008f, 0x009b, 0x009f, 0x00cb, 0x00db, 0x00df, 0x011d,
    0x015d, 0x021b, 0x102d, 0x1039, 0x1069, 0x108b, 0x10ab, 0x10bf, 0x1139, 0x113d, 0x1179, 0x117d,
    0x122b, 0x123b, 0x123d, 0x1379, 0x3420, 0x3421, 0x3431, 0x3439, 0x34bf, 0x3622, 0x3633, 0x363b,
    0x363d};
enum { EXPANDER_ONLY = 0x102b, IDLE = 0x182b };

static int verified(unsigned mode)
{
    for (unsigned i = 0; i < sizeof(verified_modes) / sizeof(*verified_modes); i++)
        if (verified_modes[i] == mode) return 1;
    return 0;
}

static int in_sum(unsigned mode, unsigned t)
{
    static const unsigned out[5] = {0x1, 0x2, 0x84, 0x8, 0x10};
    return !(mode & out[t]);
}

static void control(array_t *a, unsigned cell, unsigned t, unsigned id, const char *ext)
{
    if (tied_low(a, cell, t)) return;
    product(a, cell, t, eq_equation(a->e, id, ext), 0);
}

static void cell_logic(array_t *a, unsigned i)
{
    unsigned mode = a->mode[i], id = a->signal[i] - 1;
    int reg = !(mode & 0x2400), direct = (mode & 0x202) == 0x2;
    sim_eq_equation_t *q = eq_equation(a->e, id, !reg ? "" : mode & 0x100 ? "t" : "d");
    for (unsigned t = 0; t < 5; t++) {
        if (t == 1 || !in_sum(mode, t)) continue;
        if (direct) {
            if (!erased(a, i, t)) bad("unverified MAX 9000 product allocation");
            continue;
        }
        product(a, i, t, q, 0);
    }
    if (mode & 2) {
        if (!direct) q->ngroups = 2;
        product(a, i, 1, q, direct ? 0 : 1);
    } else {
        product(a, i, 1, q, 0);
        if (mode & 0x200) {
            if (reg) {
                q->ngroups = 2;
                eq_add_term(a->e, q, 1, NULL, 0, 0);
            } else
                q->negated = 1;
        }
    }
    /* Products outside the sum carry the expander or controls. */
    unsigned controls = (reg ? 0x14 : 0) | 0x8;
    for (unsigned t = 2; t < 5; t++) {
        unsigned bit = t == 2 ? 4 : t == 3 ? 8 : 0x10;
        if (in_sum(mode, t) || (mode & controls & bit)) continue;
        if (!erased(a, i, t) && !tied_low(a, i, t)) bad("unverified MAX 9000 product allocation");
    }
    if (!reg) {
        if (!erased(a, i, 3) && !in_sum(mode, 3)) bad("unverified MAX 9000 product allocation");
        return;
    }
    int product_clock = (mode & 0x1020) == 0x1020;
    if (product_clock) {
        if (erased(a, i, 3) || tied_low(a, i, 3)) bad("unverified MAX 9000 product clock");
        control(a, i, 3, id, "ck");
    } else {
        /* Dedicated input 1 (input 2 with bit 12) clocks the register
         * on its rising edge through global bit 77 (80), on its falling
         * edge through 78 (81), the same switches as for the I/O cell
         * registers. */
        unsigned second = (mode & 0x1000) != 0, at = second ? GLOBAL_CLOCK2 : GLOBAL_CLOCK;
        int normal = on(a, GLOBAL + at), inverted = on(a, GLOBAL + at + 1);
        if (normal == inverted) bad("missing MAX 9000 global clock switch");
        take(a, GLOBAL + at + (unsigned)inverted);
        single(a->e, id, "ck", port(a, PADS + 1 + second, SIM_EQ_INPUT), inverted);
        if ((mode & 8) && tied_low(a, i, 3)) bad("unverified MAX 9000 clock enable");
        if ((mode & 8) && !erased(a, i, 3)) control(a, i, 3, id, "ce");
    }
    int clear = (mode & 4) && !tied_low(a, i, 2), preset = (mode & 0x10) && !tied_low(a, i, 4);
    if (((mode & 4) && erased(a, i, 2)) || ((mode & 0x10) && erased(a, i, 4)))
        bad("unverified MAX 9000 clear or preset product");
    if (mode & 0x40) {
        if (clear) bad("unverified MAX 9000 clear combination");
        int normal = on(a, GLOBAL + GLOBAL_CLEAR), inverted = on(a, GLOBAL + GLOBAL_CLEAR_INVERTED);
        if (normal == inverted) bad("missing MAX 9000 global clear switch");
        take(a, GLOBAL + (normal ? GLOBAL_CLEAR : GLOBAL_CLEAR_INVERTED));
        single(a->e, id, "ar", port(a, PADS, SIM_EQ_INPUT), normal);
    } else if (clear)
        control(a, i, 2, id, "ar");
    /* With both products true the register is unknown, as in the
     * MAX+PLUS II simulator; the export graph models that. */
    if (preset) control(a, i, 4, id, "ap");
}

static int ones(const unsigned char *b, unsigned from, unsigned to)
{
    for (unsigned i = from; i < to; i++)
        if (!b[i]) return 0;
    return 1;
}

/* The level of a peripheral line, as a signal and an inversion. The
 * dedicated inputs pass to the clear lines directly through global bit
 * 73 or 83, or inverted through 74 or 84. */
static sim_eq_literal_t line(array_t *a, unsigned l)
{
    if (a->line[l].signal) {
        sim_eq_literal_t v = a->line[l];
        v.signal--;
        return v;
    }
    unsigned sel = NONE, count = 0;
    for (unsigned k = 0; k < 5; k++)
        if (on(a, GLOBAL + line_base[l] + k)) {
            sel = k;
            count++;
        }
    static const unsigned char dedicated[2][4] = {{61, 73, 74, 0}, {67, 83, 84, 3}};
    const unsigned char *d = l == CLR0 ? dedicated[0] : l == CLR1 ? dedicated[1] : NULL;
    int direct = d && on(a, GLOBAL + d[0]);
    if (count + direct > 1) bad("conflicting MAX 9000 peripheral line drivers");
    if (!count && !direct) bad("undriven MAX 9000 peripheral line");
    sim_eq_literal_t v;
    if (direct) {
        int normal = on(a, GLOBAL + d[1]), inverted = on(a, GLOBAL + d[2]);
        if (normal == inverted) bad("missing MAX 9000 dedicated input polarity switch");
        take(a, GLOBAL + d[0]);
        take(a, GLOBAL + d[normal ? 1 : 2]);
        v = (sim_eq_literal_t){port(a, PADS + d[3], SIM_EQ_INPUT), (unsigned char)inverted};
    } else {
        take(a, GLOBAL + line_base[l] + sel);
        v = (sim_eq_literal_t){row_channel(a, 89 + sel, line_row[l]), 0};
    }
    a->line[l] = v;
    a->line[l].signal++;
    return v;
}

static void control_line(array_t *a, unsigned id, const char *ext, sim_eq_literal_t v, int invert)
{
    v.negated ^= (unsigned char)invert;
    eq_add_term(a->e, eq_equation(a->e, id, ext), 0, &v, 1, 0);
}

/* One select of a field of pad bits, NONE without any. */
static unsigned one_of(const unsigned char *b, unsigned from, unsigned to, const char *what)
{
    unsigned sel = NONE;
    for (unsigned i = from; i < to; i++)
        if (!b[i]) {
            if (sel != NONE) bad(what);
            sel = i - from;
        }
    return sel;
}

/* The I/O cell register of pad k: bits 11 and 23 enable it. Bits 19
 * to 22 clock it from dedicated input 1 or 2 or from line CLK0 or CLK1,
 * rising. Bit 26 clears it from CLR1 (bit 24) or CLR0 (bit 25) while
 * the line is low. Bit 18 enables the clock from one of six lines
 * (bits 12 to 17) while that line is high. */
static void io_register(array_t *a, unsigned k, const unsigned char *b, unsigned data)
{
    if (b[11] || b[23]) bad("unverified MAX 9000 I/O register mode");
    unsigned id = a->ioc[k] - 1;
    single(a->e, id, "d", data, 0);
    unsigned clock = one_of(b, 19, 23, "conflicting MAX 9000 I/O register clocks");
    if (clock == NONE) bad("unverified MAX 9000 I/O register without a clock");
    if (clock < 2) {
        /* Dedicated input 1 or 2, direct through global bit 77 or 80,
         * inverted through 78 or 81. */
        unsigned at = clock ? 80 : 77;
        int normal = on(a, GLOBAL + at), inverted = on(a, GLOBAL + at + 1);
        if (normal == inverted) bad("missing MAX 9000 global clock switch");
        take(a, GLOBAL + at + inverted);
        single(a->e, id, "ck", port(a, PADS + 1 + clock, SIM_EQ_INPUT), inverted);
    } else
        control_line(a, id, "ck", line(a, clock == 2 ? CLK0 : CLK1), 0);
    unsigned clear = one_of(b, 24, 26, "conflicting MAX 9000 I/O register clears");
    if ((clear == NONE) != b[26]) bad("unverified MAX 9000 I/O register clear");
    if (clear != NONE) control_line(a, id, "ar", line(a, clear ? CLR0 : CLR1), 1);
    unsigned enable = one_of(b, 12, 18, "conflicting MAX 9000 I/O register clock enables");
    if ((enable == NONE) != b[18]) bad("unverified MAX 9000 I/O register clock enable");
    if (enable != NONE) control_line(a, id, "ce", line(a, clock_enable_line[enable]), 0);
}

/* Bits 0 and 1 clear for an output buffer that is always enabled,
 * and set for an input; bit 0 alone enables the buffer while the
 * peripheral line selected by one of bits 2 to 9 is low. Bit 27 drives
 * the pad from the selected channel and bit 10 from the I/O cell
 * register; without an output select the pad drives low. Bit 28
 * selects slow slew on an output. Inputs drive a row or column channel
 * through bits 29 and 30, outputs select one from bit 31. */
static void pads(array_t *a)
{
    unsigned outputs = 0;
    for (unsigned k = 0; k < PADS; k++) {
        int column = k >= SIDE;
        unsigned base = column ? column_pad(k) : side_pad(k), width = column ? 48 : 41;
        const unsigned char *b = a->bits + base;
        for (unsigned i = 0; i < width; i++)
            if (!b[i] && i != 29 && i != 30) take(a, base + i);
        if (!a->pins[k]) {
            if (b[0] || b[1] || !ones(b, 2, width)) bad("unverified MAX 9000 unbonded pad");
            continue;
        }
        int registered = a->ioc[k] != 0;
        if (!registered && !ones(b, 10, 27)) bad("unsupported MAX 9000 I/O register");
        if (b[0] && b[1]) {
            if (!ones(b, 2, 11)) bad("unverified MAX 9000 input pad with an output enable");
            if (!b[27] || b[28] || !ones(b, 31, width)) bad("unverified MAX 9000 input pad");
            if (registered) io_register(a, k, b, port(a, k, SIM_EQ_INPUT));
            continue; /* channels read the input through bits 29 and 30 */
        }
        int enable = b[0] && !b[1];
        if (b[0] != b[1] && !enable) bad("unsupported MAX 9000 output enable");
        unsigned oe = one_of(b, 2, 10, "conflicting MAX 9000 output enable lines");
        if (!enable && oe != NONE) bad("unverified MAX 9000 output enable select");
        if (enable && oe == NONE) bad("missing MAX 9000 output enable line");
        if (!b[27] && b[10]) {
            if (b[28] || enable || registered || !ones(b, 29, width))
                bad("unverified MAX 9000 unused pad");
            continue;
        }
        if ((b[27] == 0) == (b[10] != 0) || registered == b[10])
            bad("unverified MAX 9000 output source");
        if (!b[29] || !b[30]) bad("unsupported MAX 9000 bidirectional pad");
        unsigned sel = one_of(b, 31, width, "conflicting MAX 9000 output selects");
        unsigned out = port(a, k, SIM_EQ_OUTPUT);
        sim_eq_literal_t lit = {0, 0};
        if (sel != NONE) {
            if (column) {
                unsigned p = (k - SIDE) % 20, c = (k - SIDE) / 20;
                lit.signal = column_channel(a, (20 * sel + p) / 7, c);
            } else {
                static const unsigned char group[16] = {0, 0, 1, 1, 2,  2,  3,  3,
                                                        8, 8, 9, 9, 10, 10, 11, 11};
                unsigned m = group[k % 16] + 4 * (sel >= 5);
                lit.signal = row_channel(a, channel_base(m) + sel % 5, k / 16);
            }
        } else if (registered)
            bad("unverified MAX 9000 output register without a source");
        if (registered) {
            io_register(a, k, b, lit.signal);
            lit.signal = a->ioc[k] - 1;
        }
        /* An output without a select drives low: GND, or open drain
         * under an output enable. */
        sim_eq_equation_t *q = eq_equation(a->e, out, "");
        if (sel != NONE || registered) eq_add_term(a->e, q, 0, &lit, 1, 0);
        if (enable) control_line(a, out, "oe", line(a, enable_line[oe]), 1);
        outputs++;
    }
    if (!outputs) bad("no supported MAX 9000 output");
}

int max9_decode(sim_equations_t *e, const char *part, const char *header, const unsigned char *bits,
                unsigned count)
{
    const part_t *d = identify(header);
    if (!d || (*part && identify(part) != d) || count != END + 16u * d->enhanced)
        bad("MAX 9000 device or package mismatch");
    array_t a;
    memset(&a, 0, sizeof(a));
    a.p = d;
    a.e = e;
    a.bits = bits;
    pad_pins(d->layout, a.pins);
    e->npins = d->pins;
    snprintf(e->device, sizeof(e->device), "%s", d->name);
    for (unsigned i = 0; i < CELLS; i++) {
        a.mode[i] = field(bits + cfg(i), 14);
        for (unsigned k = 0; k < 14; k++) take(&a, cfg(i) + k);
        int programmed = memchr(bits + 570 * i, 0, 570) != NULL;
        if (a.mode[i] == IDLE && !programmed) continue;
        a.active[i] = 1;
        if (a.mode[i] == EXPANDER_ONLY) {
            for (unsigned t = 1; t < 5; t++)
                if (!erased(&a, i, t)) bad("unverified MAX 9000 expander cell");
            continue;
        }
        if (!verified(a.mode[i])) bad("unverified MAX 9000 cell mode");
        char name[16];
        snprintf(name, sizeof(name), "LC%u", i + 1);
        a.signal[i] = 1 + eq_signal(e, name, "", 0, SIM_EQ_NODE, 0, 0);
    }
    /* I/O cell registers get their signals first: channels and lines
     * read them while equations are being built. */
    for (unsigned k = 0; k < PADS; k++) {
        unsigned base = k >= SIDE ? column_pad(k) : side_pad(k);
        if (a.pins[k] && !bits[base + 11]) {
            char name[16];
            snprintf(name, sizeof(name), "IOC%u", a.pins[k]);
            a.ioc[k] = 1 + eq_signal(e, name, "", 0, SIM_EQ_NODE, 0, 0);
        }
    }
    for (unsigned i = 0; i < CELLS; i++)
        if (a.active[i]) expanders(&a, i);
    pads(&a);
    for (unsigned i = 0; i < CELLS; i++)
        if (a.signal[i]) cell_logic(&a, i);
    /* An expander cell must feed some product of its LAB. */
    for (unsigned i = 0; i < CELLS; i++)
        if (a.active[i] && (a.mode[i] & 1) && !erased(&a, i, 0) && !a.expander[i])
            bad("unused MAX 9000 expander");
    for (unsigned pos = CONTROL; pos < END; pos++)
        if (!bits[pos] && !a.used[pos - CONTROL])
            bad("unverified MAX 9000 interconnect or pad mode");
    if (count > END && memchr(bits + END, 0, count - END)) bad("unsupported MAX 9000 user code");
    return 1;
}
