/* SPDX-License-Identifier: BSD-2-Clause
 * XACT XEPLD fast function blocks. A word programs one column of
 * several blocks in parallel. Control and product lanes need not
 * have the same bit number. Only enable measured pad-to-pad paths.
 */
#include "xc7300.h"
#include "equations.h"
#include "sim.h"
#include <stdint.h>

typedef enum { SMALL, SIX, EIGHT, TWELVE, A36 } layout_t;
typedef struct {
    const char *name;
    unsigned pins;
    layout_t layout;
    unsigned lane;
    unsigned char outputs[9];
    const unsigned char *slots;
    unsigned char inputs[13];
} package_t;

/* UIM row numbers relative to word 8192. The input pin arrays below
 * are in this order, the output pin arrays in macrocell order. */
static const unsigned char s18[13] = {32, 24, 23, 22, 20, 19, 18, 55, 54, 53};
static const unsigned char s36[13] = {32, 24, 0, 1, 2, 3, 4, 5, 6, 7};
static const unsigned char s44[13] = {32, 33, 34, 35, 37, 48, 49, 50, 8, 17};
static const unsigned char s54[13] = {32, 33, 34, 35, 37, 48, 49, 50, 7, 8};
static const unsigned char s68[13] = {33, 34, 35, 36, 37, 48, 49, 50, 51, 52};
static const unsigned char wide[13] = {32, 33, 34, 35, 36, 37, 48, 49, 50, 51};
static const unsigned char sa[13] = {15, 14, 13, 12, 11, 9, 8, 7, 6, 5, 4, 3, 2};

static const package_t packages[] = {
    {"xc7318pc44", 44, SMALL, 2, {39, 38, 37, 36, 35, 34, 33, 30, 29}, s18,
     {28, 42, 43, 44, 2, 3, 4, 18, 19, 20}},
    {"xc7336pc44", 44, SMALL, 1, {6, 5, 4, 3, 2, 0, 44, 43, 40}, s36,
     {28, 42, 7, 8, 9, 11, 12, 13, 14, 15}},
    {"xc7354pc44", 44, SIX, 0, {0, 8, 9, 11, 12, 13, 14, 15, 16}, s44,
     {28, 42, 43, 44, 2, 3, 4, 7, 16, 38}},
    {"xc7354pc68", 68, SIX, 0, {4, 12, 13, 15, 17, 19, 21, 22, 23}, s54,
     {43, 65, 67, 68, 2, 3, 5, 11, 22, 23}},
    {"xc7354pc84", 84, SIX, 0, {4, 14, 15, 17, 19, 21, 26, 28, 29}, s54,
     {53, 81, 83, 84, 2, 3, 5, 13, 28, 29}},
    {"xc7372pc68", 68, EIGHT, 0, {0, 11, 12, 13, 15, 16, 17, 18, 19}, s68,
     {64, 65, 66, 67, 68, 2, 3, 4, 5, 6}},
    {"xc7372pc84", 84, EIGHT, 0, {0, 13, 14, 15, 17, 18, 19, 20, 21}, wide,
     {79, 80, 81, 82, 83, 84, 2, 3, 4, 5}},
    {"xc73108pc84", 84, TWELVE, 0, {0, 13, 14, 15, 17, 18, 19, 20, 21}, wide,
     {79, 80, 81, 82, 83, 84, 2, 3, 4, 5}},
    {"xc73108pq160", 160, TWELVE, 0, {36, 44, 47, 49, 54, 56, 58, 59, 60}, wide,
     {11, 13, 15, 17, 18, 19, 22, 23, 24, 26}},
    {"xc73108pg144", 144, TWELVE, 0, {102, 118, 119, 105, 121, 135, 122, 137, 107}, wide,
     {60, 52, 66, 64, 71, 70, 76, 82, 77, 84}},
    {"xc73108bg225", 225, TWELVE, 0, {102, 118, 119, 105, 121, 135, 122, 137, 107}, wide,
     {60, 52, 66, 64, 71, 70, 76, 82, 77, 84}},
    {"xc7236apc44", 44, A36, 1, {2, 0, 0, 5, 6, 8, 9, 10, 11}, sa,
     {8, 6, 5, 4, 3, 44, 43, 42, 41, 40, 38, 37, 36}},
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

static const package_t *lookup(const char *name);

void xc73_ball(const char *name, unsigned pin, char *ball, size_t size)
{
    /* Both arrays use XACT's list of 144 bonded positions. */
    if (strcmp(name, "xc73108pg144") && strcmp(name, "xc73108bg225")) return;
    static const char *labels[] = {"F3", "E1", "G3", "G1", "H2", "H1", "J1", "K1", "J2", "K3",
                                   "N3", "P4", "P5", "N6", "P7", "R6", "P8", "R8", "N8"};
    const package_t *p = lookup(name);
    for (unsigned i = 0; i < 19; i++)
        if (pin == (i < 10 ? p->inputs[i] : p->outputs[i - 10]))
            snprintf(ball, size, "%s", labels[i]);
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

/* Idle control columns, with the four signature bytes masked off.
 * On the 7354 the signature is spread over two planes. The last
 * three columns of several cells also carry package defaults. */
static uint64_t control(const package_t *p, unsigned b, unsigned m, uint64_t actual)
{
    layout_t type = p->layout;
    uint64_t idle, signature = 0;
    if (type == SMALL) {
        idle = 0xfff000;
        if (b != 1) idle |= 1;
        if (m == 4 || m == 7) idle |= 0x800;
        if (m == 5 || m == 6 || (m == 8 && b == p->lane)) idle &= ~UINT64_C(0x800000);
        if (b == 1 && m <= 4) signature = 255;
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
                {0x800, 0x800, 0x800, 0, 0x800, 0x800, 0, 0x200, 0x200}};
            idle |= b == 4 ? 63 : 62;
            signature = sig[b - 4][m - 1];
        } else if (b == 4)
            idle |= 1;
        else if (b == 5 && m <= 4)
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

int xc73_decode(sim_equations_t *e, const char *device, const int *words)
{
    static const unsigned width[] = {4, 6, 8, 12, 4};
    const package_t *p = lookup(device);
    if (!p) bad("unknown XEPLD part");
    layout_t type = p->layout;
    unsigned lanes = width[type], mask = (1u << lanes) - 1, select = 1u << p->lane;
    int large = type != SMALL && type != A36;
    uint64_t rows[96] = {0}, config[12][12] = {{0}};
    unsigned source[24] = {0};
    for (unsigned a = 0; a < 65536; a++) {
        if (words[a] < 0) continue;
        unsigned v = words[a] & mask;
        unsigned r = a % 128, col = a / 128;
        /* The UIM has one 64-word row per source. The final three
         * lines in the wider arrays have a different idle value. */
        if (col >= 64) {
            unsigned line = a % 64 - 32, slot = a / 64 - 128;
            if (large && line >= 21) v ^= mask & ~3u;
            if (!v) continue;
            if (v != select || line >= 24 || source[line]) bad("unsupported XEPLD interconnect");
            for (unsigned i = 0; i < sizeof(p->inputs) && p->inputs[i]; i++)
                if (p->slots[i] == slot) source[line] = p->inputs[i];
            if (!source[line]) bad("unverified XEPLD input route");
        } else if (r >= 96) {
            for (unsigned b = 0; b < lanes; b++)
                if (v & (1u << b)) config[b][r - 96] |= UINT64_C(1) << col;
        } else if (r < 24 || (type == EIGHT && r == 89)) {
            if (v != (large ? 3u : 0u)) bad("unsupported XEPLD shared product");
        } else {
            if (v & ~select) bad("unverified XEPLD function block");
            if (v) rows[r] |= UINT64_C(1) << col;
        }
    }
    snprintf(e->device, sizeof(e->device), "%s", p->name);
    e->npins = p->pins;
    for (unsigned m = 1; m <= 9; m++) {
        unsigned c = m <= 4 ? 108 - m : 105 - m;
        int active = 0;
        for (unsigned b = 0; b < lanes; b++) {
            uint64_t delta = control(p, b, m, config[b][c - 96]);
            if (!delta) continue;
            uint64_t enable = large ? 0x2e : type == SMALL ? 0x2e000 : UINT64_C(0x600000040000);
            if (b != (large ? 3 : p->lane) || delta != enable)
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
        /* The first six cell groups run backwards in memory. The
         * fifth product field controls the cell on the 7236A, the
         * first on the 7300. It must be disconnected. */
        unsigned base = m <= 6 ? 96 - 8 * m : 24 + 8 * (m - 7);
        for (unsigned k = 0; k < 5; k++) {
            unsigned gap = m == 1 && k && (type == SMALL || type == EIGHT);
            uint64_t row = rows[base + k + gap];
            if (!active) {
                if (row) bad("XEPLD product on an inactive cell");
                continue;
            }
            if (k == (type == A36 ? 4u : 0u)) {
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
