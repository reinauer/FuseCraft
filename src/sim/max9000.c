/* SPDX-License-Identifier: BSD-2-Clause
 * MAX 9000 direct paths. A LAB contains sixteen cells, each with five
 * 114-bit products. The LC84 delay chains exercise both phases of local
 * feedback. A separate switch at each end of a row connects a dedicated
 * input to a LAB line. Require both ends and account for every switch.
 */
#include "max9000.h"
#include "equations.h"
#include "sim.h"
#include <stdint.h>

enum { CELLS = 320, CONTROL = 182400, LOCAL = 190080, PAD = 194040, GLOBAL = 201464, END = 201551 };
typedef struct {
    const char *name;
    unsigned pins;
    int enhanced;
} part_t;
static const part_t parts[] = {{"epm9320lc84", 84, 0},   {"epm9320rc208", 208, 0},
                               {"epm9320gc280", 280, 0}, {"epm9320bc356", 356, 0},
                               {"epm9320alc84", 84, 1},  {"epm9320arc208", 208, 1},
                               {"epm9320abc356", 356, 1}};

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

/* Dedicated pads in switch order followed by the four row outputs.
 * Grid packages use the corresponding RC208 lead as the vector index. */
static const unsigned leads[2][8] = {{13, 1, 84, 72, 27, 23, 20, 17},
                                     {153, 182, 183, 4, 117, 124, 129, 135}};
void max9_ball(const char *device, unsigned pin, char *ball, size_t size)
{
    static const char *labels[2][8] = {{"V17", "V10", "U10", "W2", "D18", "G16", "J16", "L17"},
                                       {"AD1", "AD13", "AF14", "AC24", "G5", "J2", "M3", "P3"}};
    const part_t *p = identify(device);
    if (!p || p->pins <= 208) return;
    for (unsigned i = 0; i < 8; i++)
        if (leads[1][i] == pin) snprintf(ball, size, "%s", labels[p->pins == 356][i]);
}

static void bad(const char *s)
{
    fatal_error(ERR_JEDEC_DEVICE, s);
}

typedef struct {
    sim_equations_t *e;
    const unsigned char *bits;
    const part_t *p;
    unsigned signal[CELLS], mode[CELLS];
    unsigned char used[END - LOCAL];
} array_t;

static unsigned field(const unsigned char *b, unsigned count)
{
    unsigned v = 0;
    for (unsigned i = 0; i < count; i++)
        v |= (unsigned)b[i] << i;
    return v;
}

/* Each enabled link is active low. At the end of decoding, no other
 * programmed interconnect or pad bit may be left unexplained. */
static void link_bit(array_t *a, unsigned pos)
{
    if (a->bits[pos]) bad("missing MAX 9000 routing switch");
    a->used[pos - LOCAL] = 1;
}

static unsigned pin(array_t *a, unsigned i)
{
    unsigned n = leads[a->p->pins != 84][i];
    char name[16];
    snprintf(name, sizeof(name), "P%u", n);
    return eq_signal(a->e, name, "", n, i < 4 ? SIM_EQ_INPUT : SIM_EQ_OUTPUT, 0, 0);
}

static unsigned source(array_t *a, unsigned lab, unsigned line)
{
    if (line >= 33) {
        unsigned s = a->signal[lab * 16 + line - 33];
        if (!s) bad("MAX 9000 feedback from an unused cell");
        return s - 1;
    }
    static const unsigned local[] = {31, 32, 21, 24}, switches[] = {189, 195, 130, 148};
    for (unsigned j = 0; j < 4; j++) {
        if (line != local[j]) continue;
        link_bit(a, GLOBAL + 4 * (lab / 5) + j);
        link_bit(a, LOCAL + 198 * lab + switches[j]);
        return pin(a, j);
    }
    bad("unverified MAX 9000 LAB input");
    return 0;
}

static void product(array_t *a, unsigned cell, unsigned term, sim_eq_equation_t *q, unsigned group)
{
    const unsigned char *b = a->bits + 570 * cell + 114 * term;
    sim_eq_literal_t lit[49];
    unsigned n = 0;
    for (unsigned j = 0; j < 49; j++) {
        int positive = !b[2 * j], negative = !b[2 * j + 1];
        if (positive && negative) bad("contradictory MAX 9000 product");
        if (positive || negative) lit[n++] = (sim_eq_literal_t){source(a, cell / 16, j), negative};
    }
    if (!n || memchr(b + 98, 0, 16)) bad("unsupported MAX 9000 product or expander");
    eq_add_term(a->e, q, group, lit, n, 0);
}

static void cell_logic(array_t *a, unsigned i)
{
    const unsigned char *b = a->bits + i * 570;
    unsigned mode = a->mode[i], id = a->signal[i] - 1;
    int reg = !(mode & 0x400), xor_term = !!(mode & 0x200);
    unsigned flags = reg ? (mode & 0x14) : 0;
    if ((mode & ~0x200u) != (reg ? (0x8b | flags) : 0x34bf)) bad("unverified MAX 9000 cell mode");
    sim_eq_equation_t *q = eq_equation(a->e, id, reg ? "d" : "");
    product(a, i, 1, q, 0);
    if (xor_term) {
        q->ngroups = 2;
        product(a, i, 0, q, 1);
    } else if (memchr(b, 0, 114))
        bad("unsupported MAX 9000 expander");
    if (reg) {
        link_bit(a, 201541);
        sim_eq_literal_t clk = {pin(a, 1), 0};
        eq_add_term(a->e, eq_equation(a->e, id, "ck"), 0, &clk, 1, 0);
    }
    if (flags == 0x14) bad("unverified MAX 9000 preset and clear priority");
    for (unsigned t = 2; t < 5; t++) {
        int used = memchr(b + t * 114, 0, 114) != NULL;
        if (t != 3 && used != !!(flags & (1u << t))) bad("inconsistent MAX 9000 control product");
        if (!used) continue;
        if (!reg) bad("unsupported MAX 9000 product allocation");
        q = eq_equation(a->e, id, t == 3 ? "ce" : t == 2 ? "ar" : "ap");
        product(a, i, t, q, 0);
    }
}

/* The side banks have 16 positions per row. Top and bottom have
 * 20 per column. Disconnected leads have a different idle pattern. */
static int bonded(unsigned pins, unsigned k)
{
    if (pins > 208) return 1;
    if (pins == 208) {
        static const unsigned unbonded[] = {0x04ff, 0xc0bf, 0xc07f, 0xc0bf};
        return k >= 64 || !(unbonded[k / 16] & (1u << (k % 16)));
    }
    if (k < 64) return k % 16 >= 8 && k % 4 < 2;
    unsigned x = (k - 64) % 20;
    return x % 4 >= 2 && x / 4 != 2;
}

static const unsigned drivers[] = {8, 88, 184, 280};

static void pads(array_t *a)
{
    static const unsigned taps[] = {32, 32, 34, 33};
    unsigned count = 0;
    for (unsigned k = 0; k < 164; k++) {
        unsigned base = k < 64 ? PAD + 41 * k : 196664 + 48 * (k - 64);
        link_bit(a, base);
        link_bit(a, base + 1);
        if (!bonded(a->p->pins, k)) continue;
        link_bit(a, base + 28);
        if (!a->bits[base + 27]) {
            link_bit(a, base + 27);
            continue;
        }
        if (k >= 64 || k % 16 != 8) bad("unverified MAX 9000 output route");
        unsigned row = k / 16, i = drivers[row];
        link_bit(a, base + taps[row]);
        if (!a->signal[i] || a->bits[CONTROL + 24 * i + 14]) bad("missing MAX 9000 output driver");
        sim_eq_literal_t lit = {a->signal[i] - 1, 0};
        eq_add_term(a->e, eq_equation(a->e, pin(a, row + 4), ""), 0, &lit, 1, 0);
        count++;
    }
    for (unsigned row = 0; row < 4; row++) {
        unsigned sw = CONTROL + 24 * drivers[row] + 14;
        unsigned idle = PAD + 41 * (16 * row + 8) + 27;
        if (a->bits[sw] == a->bits[idle]) bad("inconsistent MAX 9000 output switch");
    }
    if (!count) bad("no supported MAX 9000 output");
}

int max9_decode(sim_equations_t *e, const char *part, const char *header, const unsigned char *bits,
                unsigned count)
{
    const part_t *d = identify(header);
    if (!d || (*part && identify(part) != d) || count != END + 16u * d->enhanced)
        bad("MAX 9000 device or package mismatch");
    array_t a = {0};
    a.p = d;
    a.e = e;
    a.bits = bits;
    e->npins = d->pins;
    snprintf(e->device, sizeof(e->device), "%s", d->name);
    for (unsigned i = 0; i < CELLS; i++) {
        const unsigned char *cfg = bits + CONTROL + 24 * i;
        a.mode[i] = field(cfg, 14);
        if (a.mode[i] == 0x182b) {
            if (memchr(bits + 570 * i, 0, 570) || memchr(cfg + 14, 0, 10))
                bad("non-idle MAX 9000 cell");
            continue;
        }
        if (memchr(cfg + 15, 0, 9) || (!cfg[14] && i != drivers[i / 80]))
            bad("unverified MAX 9000 cell switch");
        char name[16];
        snprintf(name, sizeof(name), "LC%u", i + 1);
        a.signal[i] = 1 + eq_signal(e, name, "", 0, SIM_EQ_NODE, 0, 0);
    }
    pads(&a);
    for (unsigned i = 0; i < CELLS; i++)
        if (a.signal[i]) cell_logic(&a, i);
    for (unsigned pos = LOCAL; pos < END; pos++)
        if (!bits[pos] && !a.used[pos - LOCAL]) bad("unverified MAX 9000 interconnect or pad mode");
    if (count > END && memchr(bits + END, 0, count - END)) bad("unsupported MAX 9000 user code");
    return 1;
}
