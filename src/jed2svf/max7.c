/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * max7.c - in-system programming of the EPM7032S, EPM7064S and EPM7128S
 * from their POF.
 *
 * The sequence, the instruction codes and the layout of the program image
 * follow the published SVF and Jam files of these devices: from the POF
 * of each such file this program writes the same commands.  What the
 * instructions do inside the device is read from where they appear, not
 * from a description:
 *
 *   071  entered first (then 1 ms)     01E  ADDRESS, one row selected
 *   012  between steps                 016, 01A  the two data registers
 *   006  program                       00E  with 006: bulk erase
 *   00A  starts the program or erase   03A  read the silicon ID
 *   036, 032  the two verify reads     022, 026  read 016's and 01A's half
 *   079, 03E  last (1 ms each)
 *
 * The instruction register has 10 bits.  The program image has 107 + 4w
 * + 4 rows (w: the width of a PIA selector, 4, 8 or 13), each an address
 * (rows + 110 bits, ADDRESS) and two data words of 40 bits per LAB (016
 * for the lower half of the LABs, 01A for the upper).  Rows 0-87 hold the
 * product terms, five bits per macrocell; the rows after them the cell
 * settings, the pads, the PIA and the global output enables, one bit per
 * macrocell.  A read shifts out every fifth bit of a word, the one of the
 * phase that 016 or 01A selects.
 *
 * The program images in the Jam files MAX+PLUS II writes with each fit
 * confirm the rest: device bit 1 (the second global clock is GCLK1
 * inverted rather than GCLK2) in row 113 of every density, the 16 bits
 * of the user code (device bits 11-26), the six global output enables
 * of the EPM7064S and the sixth of the EPM7128S.
 *
 * Bits of the POF that neither place (most of the 27 device bits) must
 * hold the value they hold in all of them; a POF that sets them
 * otherwise is refused.
 *
 * The other sequences follow the procedures of those Jam files, run as an
 * SVF converter runs them (USE_FIXED_ALGORITHM):
 *
 *   security   after the verify, the row whose address has only bit
 *              n - 109 set (between rows 106 and 107) programmed with
 *              zeros, and an 03E: before that row, or after it when the
 *              POF sets the security bit itself (DO_SECURE)
 *   erase      the bulk erase, then rows 101 and 102 programmed with
 *              zeros (ERASE)
 *   blank      the reads of the verify, in read mode 03A, expecting ones,
 *              without rows 101 and 102 (BLANKCHECK)
 *   verify     on its own, in read mode 03A (VERIFY); after a program in
 *              both 036 and 032, as before
 *
 * No Jam file programs without the bulk erase; --no-erase leaves it out
 * of the program sequence.
 */
#include "target.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

enum {
    IR_LEN = 10,
    IR_ENTER = 0x071, IR_ADDRESS = 0x01E, IR_STEP = 0x012, IR_DATA_LO = 0x016, IR_DATA_HI = 0x01A,
    IR_PROGRAM = 0x006, IR_ERASE = 0x00E, IR_START = 0x00A, IR_READ_ID = 0x03A,
    IR_VERIFY_A = 0x036, IR_VERIFY_B = 0x032, IR_READ_LO = 0x022, IR_READ_HI = 0x026,
    IR_LEAVE_A = 0x079, IR_LEAVE_B = 0x03E,
    MAX_ROWS = 163, MAX_WORD = 320, MAX_ADDRESS = 273, ARRAY_ROWS = 88,
    USER_MC = 3, USER_BIT = 11,
    /* the rows an erase on its own programs with zeros, and a blank check skips */
    ERASE_ROW0 = 101, ERASE_ROWS = 2
};

#define T_ERASE 0.100
#define T_PROGRAM 0.030
#define T_SHORT 5e-6
#define T_READ 15e-6
#define T_ENTER 1e-3

typedef struct {
    unsigned reg, phase;        /* 0x22/0x26, 0..4 */
    uint64_t value, mask;
} id_read;

typedef struct max7_dev {
    const char *name;
    unsigned cells;
    unsigned long nfuses;
    unsigned width;             /* PIA selector width */
    unsigned pads;
    unsigned lab_f, lab_s;      /* the LABs of the enable selectors and device bits */
    uint32_t idcode;
    /* places that hold 0 */
    unsigned zero_first, zero_count, zero_lab, zero_mc;
    int tail0_row;              /* the slot (row, LAB S, cell 1) that holds 0, or -1 */
    /* POF device bit -> row (in LAB S, macrocell 1), -1 for none */
    int tail_row[27];
    /* the extra bit no verify reads: row, LAB, macrocell */
    unsigned skip_row, skip_lab, skip_mc;
    id_read id[4];
    unsigned n_id;
} max7_dev;

static const max7_dev devices[] = {
    {"EPM7032S", 32, 15033, 4, 32, 0, 1, 0x070320dd, 107, 5, 1, 1, -1,
     {112, 113, 114, -1, -1, -1, -1, -1, -1, -1, 115, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
     124, 1, 3,
     {{0x22, 0, 0x414c, 0xffff}, {0x22, 1, 0x5241, 0xffff}, {0x22, 2, 0x0010, 0x0018}, {0x26, 0, 0x5445, 0xffff}}, 4},
    {"EPM7064S", 64, 30609, 8, 64, 0, 3, 0x070640dd, 107, 5, 3, 1, 112,
     {-1, 113, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
     116, 3, 1,
     {{0x22, 0, 0x5445414cULL, 0xffffffffULL}, {0x22, 1, 0x10, 0x18}, {0x26, 0, 0x52410000ULL, 0xffff0000ULL}}, 3},
    {"EPM7128S", 128, 62703, 13, 96, 1, 6, 0x071280dd, 107, 5, 6, 3, 112,
     {-1, 113, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
     129, 6, 3,
     {{0x22, 0, 0x52415445414cULL, 0xffffffffffffULL}, {0x26, 0, 0x0010000000000000ULL, 0x0018000000000000ULL}}, 2},
};
#define N_DEVICES (sizeof(devices) / sizeof(devices[0]))

/* PIA line k of a group of nine sits at macrocell line_mc[k] */
static const unsigned line_mc[9] = {15, 14, 12, 10, 8, 6, 4, 2, 0};
/* EPM7128S: the macrocells of a LAB with a pad */
static const unsigned pad_mc_128[12] = {0, 2, 3, 4, 5, 7, 8, 10, 11, 12, 13, 15};
/* global enable k: its group (0 A .. 3 D) and LAB (0 F, 1 S) */
static const unsigned oe_group[6] = {1, 3, 3, 2, 2, 0}, oe_lab[6] = {0, 0, 1, 0, 1, 0};

static const max7_dev *dev_of(const j2s_target *t) { return (const max7_dev *)t->dev; }

/* ------------------------------------------------------------------ */
/* The program image                                                   */
/* ------------------------------------------------------------------ */

/* what a slot (row 88.., LAB, macrocell) holds */
enum { SLOT_ONE = -1, SLOT_ZERO = -2 };

typedef struct {
    const max7_dev *d;
    unsigned labs, rows, alen, word, read, step;
    unsigned long cfg, pia, oe, first_pad, tail;
    int *slot;                  /* [(row - 88) * cells + lab * 16 + mc]: POF bit or SLOT_* */
    unsigned char *placed;      /* per POF bit from cfg on: it has a slot */
} image;

static unsigned rows_of(const max7_dev *d) { return 107 + 4 * d->width + 4; }

static int *slot_at(image *im, unsigned row, unsigned lab, unsigned mc)
{
    return &im->slot[(row - ARRAY_ROWS) * im->d->cells + lab * 16 + mc];
}

static void image_init(image *im, const max7_dev *d)
{
    unsigned w = d->width;
    memset(im, 0, sizeof(*im));
    im->d = d;
    im->labs = d->cells / 16;
    im->rows = rows_of(d);
    im->alen = im->rows + 110;
    im->word = 40 * im->labs;
    im->read = im->word / 5;
    im->step = w + (d->cells >= 128);
    im->cfg = 440UL * d->cells;
    im->pia = 453UL * d->cells;
    im->oe = im->pia + im->labs * 36UL * im->step;
    im->first_pad = d->nfuses - 27 - 6UL * d->pads;
    im->tail = d->nfuses - 27;
    im->slot = j2s_alloc((im->rows - ARRAY_ROWS) * d->cells * sizeof(int));
    im->placed = j2s_alloc(d->nfuses - im->cfg);
    for (unsigned i = 0; i < (im->rows - ARRAY_ROWS) * d->cells; i++) im->slot[i] = SLOT_ONE;

    for (unsigned lab = 0; lab < im->labs; lab++)
        for (unsigned mc = 0; mc < 16; mc++) {
            unsigned c = lab * 16 + mc;
            int pad = -1;
            for (unsigned j = 0; j < 13; j++) *slot_at(im, 88 + j, lab, mc) = (int)(im->cfg + 13UL * c + j);
            if (d->cells <= 64) pad = (int)c;
            else
                for (unsigned i = 0; i < 12; i++)
                    if (pad_mc_128[i] == mc) pad = (int)(12 * lab + i);
            if (pad >= 0)
                for (unsigned b = 0; b < 6; b++)
                    *slot_at(im, 101 + b, lab, mc) = (int)(im->first_pad + 6UL * (unsigned)pad + b);
        }
    /* the PIA: groups A-D of nine lines each, one row per selector bit */
    {
        static const unsigned line0[4] = {27, 18, 9, 0};
        unsigned grow[4][14], gbit[4][14], n[4] = {0, 0, 0, 0};
        for (unsigned t = 0; t < w; t++) {
            grow[0][n[0]] = 107 + t, gbit[0][n[0]++] = w - 1 - t;
            grow[1][n[1]] = 109 + w + t, gbit[1][n[1]++] = w - 1 - t;
            grow[2][n[2]] = 109 + 2 * w + t, gbit[2][n[2]++] = t;
            grow[3][n[3]] = 111 + 3 * w + t, gbit[3][n[3]++] = t;
        }
        /* the switch bit of the 128-cell die */
        grow[0][n[0]] = 107 + w, gbit[0][n[0]++] = w;
        grow[1][n[1]] = 108 + w, gbit[1][n[1]++] = w;
        grow[2][n[2]] = 109 + 3 * w, gbit[2][n[2]++] = w;
        grow[3][n[3]] = 110 + 3 * w, gbit[3][n[3]++] = w;
        for (unsigned g = 0; g < 4; g++)
            for (unsigned i = 0; i < n[g]; i++) {
                unsigned b = gbit[g][i];
                if (b == w && im->step == w) continue;
                for (unsigned lab = 0; lab < im->labs; lab++)
                    for (unsigned k = 0; k < 9; k++)
                        *slot_at(im, grow[g][i], lab, line_mc[k]) =
                            (int)(im->pia + (lab * 36UL + line0[g] + k) * im->step + b);
            }
        /* the global enables: like a PIA line, w + 1 bits, in macrocell 1 */
        for (unsigned k = 0; k < 6; k++) {
            unsigned g = oe_group[k], lab = oe_lab[k] ? d->lab_s : d->lab_f;
            for (unsigned i = 0; i < n[g]; i++)
                *slot_at(im, grow[g][i], lab, 1) = (int)(im->oe + k * (w + 1UL) + gbit[g][i]);
        }
    }
    for (unsigned b = 0; b < 27; b++)
        if (d->tail_row[b] >= 0) *slot_at(im, (unsigned)d->tail_row[b], d->lab_s, 1) = (int)(im->tail + b);
    /* the user code: bit k (device bit 11 + k) in row 107 + k (112 + k on
     * the EPM7128S), macrocell 3 */
    for (unsigned k = 0; k < 16; k++)
        *slot_at(im, (d->cells == 128 ? 112 : 107) + k, d->lab_s, USER_MC) = (int)(im->tail + USER_BIT + k);
    for (unsigned i = 0; i < d->zero_count; i++) *slot_at(im, d->zero_first + i, d->zero_lab, d->zero_mc) = SLOT_ZERO;
    if (d->tail0_row >= 0) *slot_at(im, (unsigned)d->tail0_row, d->lab_s, 1) = SLOT_ZERO;
    for (unsigned i = 0; i < (im->rows - ARRAY_ROWS) * d->cells; i++)
        if (im->slot[i] >= 0) im->placed[(unsigned long)im->slot[i] - im->cfg] = 1;
}

static void image_free(image *im)
{
    free(im->slot);
    free(im->placed);
}

/* the value a POF bit without a slot holds in every published file */
static int unplaced_value(const image *im, unsigned long f) { return f != im->tail; }

/* the address of row r */
static void row_address(const image *im, unsigned r, uint8_t *a)
{
    memset(a, 0, bit_bytes(im->alen));
    if (r < 107) {
        bit_put(a, 106 - r, 1);
        bit_put(a, im->alen - 2 - r, 1);
    } else {
        bit_put(a, im->alen - 110 - (r - 107), 1);
    }
}

static void id_address(const image *im, uint8_t *a)
{
    memset(a, 0, bit_bytes(im->alen));
    bit_put(a, 107, 1);
    bit_put(a, im->alen - 1, 1);
}

/* the row of the security bit */
static void security_address(const image *im, uint8_t *a)
{
    memset(a, 0, bit_bytes(im->alen));
    bit_put(a, im->alen - 109, 1);
}

/* data register (0: 016, 1: 01A) and bit of LAB lab, macrocell mc, phase p */
static unsigned reg_pos(const image *im, unsigned lab, unsigned mc, unsigned p, unsigned *bit)
{
    unsigned half = im->labs / 2, hi = lab >= half, seg = hi ? im->labs - 1 - lab : lab;
    *bit = seg * 80 + (15 - mc) * 5 + (4 - p);
    return hi;
}

/* the two data words of row r */
static void row_data(const image *im, const uint8_t *fuses, unsigned r, const uint8_t *stale,
                     uint8_t *w0, uint8_t *w1)
{
    uint8_t *w[2] = {w0, w1};
    unsigned bit;
    memset(w0, 0, bit_bytes(im->word));
    memset(w1, 0, bit_bytes(im->word));
    if (r >= ARRAY_ROWS) {
        /* the positions of the other phases repeat the address, beyond
         * it the high word of row 87 */
        uint8_t a[64];
        row_address(im, r, a);
        for (unsigned b = 0; b < im->word; b++) {
            if (b % 5 == 4) continue;
            int v = b < 280 ? (b < im->alen && bit_get(a, b)) : bit_get(stale, b);
            bit_put(w0, b, v);
            bit_put(w1, b, v);
        }
    }
    for (unsigned lab = 0; lab < im->labs; lab++)
        for (unsigned mc = 0; mc < 16; mc++) {
            unsigned c = lab * 16 + mc;
            if (r < ARRAY_ROWS) {
                for (unsigned p = 0; p < 5; p++) {
                    unsigned h = reg_pos(im, lab, mc, p, &bit);
                    bit_put(w[h], bit, fuses[440UL * c + 88UL * p + r]);
                }
            } else {
                int s = *slot_at((image *)im, r, lab, mc);
                unsigned h = reg_pos(im, lab, mc, 0, &bit);
                bit_put(w[h], bit, s == SLOT_ONE ? 1 : s == SLOT_ZERO ? 0 : fuses[s]);
            }
        }
}

/* the phase select vector: every fifth bit, of phase p */
static void select_word(const image *im, unsigned p, uint8_t *v)
{
    memset(v, 0, bit_bytes(im->word));
    for (unsigned b = 0; b < im->word; b++) bit_put(v, b, b % 5 == 4 - p);
}

/* the phase a select vector chooses, -1 for none */
static int select_phase(const image *im, const uint8_t *v)
{
    for (unsigned p = 0; p < 5; p++) {
        unsigned b = 0;
        while (b < im->word && bit_get(v, b) == (b % 5 == 4 - p)) b++;
        if (b == im->word) return (int)p;
    }
    return -1;
}

/* what a verify of row r reads from word w (0/1) in phase p, and which of
 * its bits are compared */
static void read_word(const image *im, unsigned r, unsigned h, const uint8_t *data, unsigned p,
                      uint8_t *out, uint8_t *mask)
{
    const max7_dev *d = im->d;
    memset(out, 0, bit_bytes(im->read));
    memset(mask, 0, bit_bytes(im->read));
    for (unsigned k = 0; k < im->read; k++) {
        bit_put(out, k, bit_get(data, 5 * k + 4 - p));
        bit_put(mask, k, 1);
    }
    if (p != 0 || r < ARRAY_ROWS) return;
    /* the slots that hold 0 and one more bit are not compared */
    for (unsigned lab = 0; lab < im->labs; lab++)
        for (unsigned mc = 0; mc < 16; mc++) {
            unsigned bit, hh = reg_pos(im, lab, mc, 0, &bit);
            int zero = r >= d->zero_first && r < d->zero_first + d->zero_count && lab == d->zero_lab &&
                       mc == d->zero_mc;
            int skip = r == d->skip_row && lab == d->skip_lab && mc == d->skip_mc;
            if (hh == h && (zero || skip)) bit_put(mask, (bit - 4) / 5, 0);
        }
}

/* ------------------------------------------------------------------ */
/* Devices                                                             */
/* ------------------------------------------------------------------ */

static void fill(j2s_target *t, const max7_dev *d, const char *part)
{
    memset(t, 0, sizeof(*t));
    t->family = &max7_family;
    snprintf(t->name, sizeof(t->name), "%s", d->name);
    snprintf(t->part, sizeof(t->part), "%s", part ? part : d->name);
    t->nfuses = d->nfuses;
    t->dev = d;
    t->ir_len = IR_LEN;
    t->ir_idcode = 0x059;
    t->idcode = d->idcode;
    t->idmask = 0x0fffffffu;
    t->xsvf_repeat = 0;
}

/* "EPM7128S", "epm7128slc84-15", "epm7128splcc84" */
int max7_by_name(const char *name, j2s_target *t)
{
    for (size_t k = 0; k < N_DEVICES; k++) {
        size_t n = strlen(devices[k].name);
        if (strncasecmp(name, devices[k].name, n)) continue;
        if (name[n] && !isalnum((unsigned char)name[n]) && name[n] != '-') continue;
        if (isdigit((unsigned char)name[n])) continue;
        fill(t, &devices[k], name);
        return 1;
    }
    return 0;
}

int max7_by_fuses(unsigned long nfuses, j2s_target *t)
{
    for (size_t k = 0; k < N_DEVICES; k++)
        if (devices[k].nfuses == nfuses) {
            fill(t, &devices[k], NULL);
            return 1;
        }
    return 0;
}

int max7_by_address_length(unsigned long len, j2s_target *t)
{
    for (size_t k = 0; k < N_DEVICES; k++)
        if (rows_of(&devices[k]) + 110 == len) {
            fill(t, &devices[k], NULL);
            return 1;
        }
    return 0;
}

void max7_list(FILE *fp)
{
    for (size_t k = 0; k < N_DEVICES; k++) fprintf(fp, " %s", devices[k].name);
}

int max7_check(const j2s_target *t, const uint8_t *fuses)
{
    const max7_dev *d = dev_of(t);
    image im;
    unsigned long bad = 0, first = 0;
    image_init(&im, d);
    for (unsigned long f = im.cfg; f < d->nfuses; f++)
        if (!im.placed[f - im.cfg] && fuses[f] != unplaced_value(&im, f)) {
            if (!bad) first = f - im.tail;
            bad++;
        }
    image_free(&im);
    if (bad) {
        j2s_error("%lu device bit%s of the POF (first: bit %lu of the last 27) %s from every published "
                  "%s file; %s place in the device is not known", bad, bad == 1 ? "" : "s", first,
                  bad == 1 ? "differs" : "differ", d->name, bad == 1 ? "its" : "their");
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Programming files                                                   */
/* ------------------------------------------------------------------ */

typedef struct {
    jtag_sink *s;
    const image *im;
    int ok;
} gen;

static void sir(gen *g, uint32_t ir, double wait)
{
    if (g->ok) g->ok = jtag_sir(g->s, IR_LEN, ir);
    if (g->ok && wait > 0) g->ok = jtag_runtest_sec(g->s, wait);
}

static void sdr(gen *g, unsigned long len, const uint8_t *tdi, const uint8_t *tdo, const uint8_t *mask)
{
    if (g->ok) g->ok = jtag_sdr(g->s, len, tdi, tdo, mask);
}

static void note(gen *g, const char *text)
{
    if (g->ok) g->ok = jtag_comment(g->s, text);
}

/* RUNTEST state count TCK ENDSTATE end */
static void run(gen *g, int state, unsigned long count, int end)
{
    jtag_cmd c;
    memset(&c, 0, sizeof(c));
    c.kind = JC_RUNTEST;
    c.run_state = state;
    c.end_state = end;
    c.run_count = count;
    c.min_time = c.max_time = -1;
    if (g->ok) g->ok = g->s->put(g->s, &c);
}

static void enddr(gen *g, int state)
{
    jtag_cmd c;
    memset(&c, 0, sizeof(c));
    c.kind = JC_ENDDR;
    c.run_state = c.end_state = -1;
    c.min_time = c.max_time = -1;
    c.path[0] = state;
    c.npath = 1;
    if (g->ok) g->ok = g->s->put(g->s, &c);
}

static void set_address(gen *g, const uint8_t *a)
{
    sir(g, IR_ADDRESS, T_SHORT);
    sdr(g, g->im->alen, a, NULL, NULL);
}

static void load(gen *g, uint32_t ir, const uint8_t *v)
{
    sir(g, ir, T_SHORT);
    sdr(g, g->im->word, v, NULL, NULL);
}

/* the end of an erase or program: a one-bit shift that ends in Pause-DR
 * and 50 clocks there; after an erase also 50 clocks in Pause-IR */
static void finish_write(gen *g, int erase)
{
    uint8_t one = 1;
    enddr(g, JS_DRPAUSE);
    sdr(g, 1, &one, NULL, NULL);
    run(g, JS_DRPAUSE, 50, JS_DRPAUSE);
    enddr(g, JS_IDLE);
    sir(g, IR_STEP, 0);
    if (erase) run(g, JS_IRPAUSE, 50, JS_IDLE);
    if (g->ok) g->ok = jtag_runtest_sec(g->s, T_SHORT);
}

static void read_check(gen *g, uint32_t mode, uint32_t reg, const uint8_t *tdo, const uint8_t *mask)
{
    uint8_t ones[8];
    memset(ones, 0xff, sizeof(ones));
    sir(g, mode, T_READ);
    sir(g, reg, T_SHORT);
    sdr(g, g->im->read, ones, tdo, mask);
}

/* program one row: its address, both data words, the pulse */
static void program_row(gen *g, const uint8_t *address, const uint8_t *lo, const uint8_t *hi)
{
    set_address(g, address);
    sir(g, IR_STEP, T_SHORT);
    load(g, IR_DATA_LO, lo);
    load(g, IR_DATA_HI, hi);
    sir(g, IR_PROGRAM, T_SHORT);
    sir(g, IR_START, T_PROGRAM);
    finish_write(g, 0);
}

/* the reads of row r: every phase of a product term row, phase 0 of the
 * others; mode 0 reads each in 036 and 032 (after a program), otherwise
 * in that mode.  want: the two words to expect */
static void read_row(gen *g, unsigned r, uint32_t mode, const uint8_t *const want[2],
                     uint8_t sel[5][40])
{
    const image *im = g->im;
    uint8_t a[64], out[8], mask[8];
    set_address(g, (row_address(im, r, a), a));
    sir(g, IR_STEP, T_SHORT);
    load(g, IR_DATA_LO, sel[0]);
    load(g, IR_DATA_HI, sel[0]);
    for (unsigned h = 0; h < 2; h++)
        for (unsigned p = 0; p < (r < ARRAY_ROWS ? 5u : 1u); p++) {
            if (p) load(g, h ? IR_DATA_HI : IR_DATA_LO, sel[p]);
            read_word(im, r, h, want[h], p, out, mask);
            if (mode) {
                read_check(g, mode, h ? IR_READ_HI : IR_READ_LO, out, mask);
            } else {
                read_check(g, IR_VERIFY_A, h ? IR_READ_HI : IR_READ_LO, out, mask);
                read_check(g, IR_VERIFY_B, h ? IR_READ_HI : IR_READ_LO, out, mask);
            }
        }
}

static int max7_generate(const j2s_target *t, const uint8_t *fuses, const j2s_options *o, jtag_sink *s)
{
    const max7_dev *d = dev_of(t);
    image im;
    gen g = {s, &im, 1};
    uint8_t a[64], sel[5][40], w0[MAX_ROWS][40], w1[MAX_ROWS][40], out[8], mask[8], ones[64], zero[40];
    char text[256];
    static const char *const modes[] = {"program", "verify", "erase", "blank check"};

    if (o->protect && o->mode != J2S_PROGRAM) {
        if (o->protect_from_map) {
            /* the POF's security bit concerns only a program */
        } else {
            j2s_error("%s: --protect sets the security bit after programming the device; the Jam files "
                      "do not set it in a %s", d->name, modes[o->mode]);
            return 0;
        }
    }
    if (o->mode != J2S_ERASE && o->mode != J2S_BLANK && !max7_check(t, fuses)) return 0;
    image_init(&im, d);
    for (unsigned p = 0; p < 5; p++) select_word(&im, p, sel[p]);
    for (unsigned r = 0; r < im.rows; r++) row_data(&im, fuses, r, w1[ARRAY_ROWS - 1], w0[r], w1[r]);
    memset(ones, 0xff, sizeof(ones));
    memset(zero, 0, sizeof(zero));

    if (o->mode == J2S_PROGRAM)
        snprintf(text, sizeof(text), "%s: %sprogram%s%s", t->name, o->erase ? "erase, " : "",
                 o->verify ? ", verify" : "", o->protect ? ", set the security bit" : "");
    else
        snprintf(text, sizeof(text), "%s: %s", t->name, modes[o->mode]);
    note(&g, text);
    if (o->source && o->mode != J2S_ERASE && o->mode != J2S_BLANK) {
        snprintf(text, sizeof(text), "Programming file: %s", o->source);
        note(&g, text);
    }
    snprintf(text, sizeof(text), "Written by jed2svf (FuseCraft %s); not tried on hardware", FUSECRAFT_VERSION);
    note(&g, text);
    if (g.ok) g.ok = jtag_frequency(s, 1e6) && jtag_trst_cmd(s, TRST_ABSENT) &&
                     jtag_end_states(s, JS_IRPAUSE, JS_IDLE) && jtag_state(s, JS_IDLE);
    sir(&g, IR_ENTER, T_ENTER);

    note(&g, "Check the silicon ID");
    set_address(&g, (id_address(&im, a), a));
    sir(&g, IR_STEP, T_SHORT);
    load(&g, IR_DATA_LO, sel[0]);
    load(&g, IR_DATA_HI, sel[0]);
    for (unsigned h = 0; h < 2; h++)
        for (unsigned p = 0; p < 5; p++) {
            const id_read *id = NULL;
            if (p) load(&g, h ? IR_DATA_HI : IR_DATA_LO, sel[p]);
            for (unsigned i = 0; i < d->n_id; i++)
                if (d->id[i].reg == (h ? IR_READ_HI : IR_READ_LO) && d->id[i].phase == p) id = &d->id[i];
            for (unsigned k = 0; k < 8; k++) {
                out[k] = id ? (uint8_t)(id->value >> 8 * k) : 0;
                mask[k] = id ? (uint8_t)(id->mask >> 8 * k) : 0;
            }
            read_check(&g, IR_READ_ID, h ? IR_READ_HI : IR_READ_LO, out, mask);
        }

    if (o->mode == J2S_ERASE || (o->mode == J2S_PROGRAM && o->erase)) {
        note(&g, "Bulk erase");
        sir(&g, IR_STEP, T_SHORT);
        set_address(&g, ones);
        sir(&g, IR_PROGRAM, T_SHORT);
        sir(&g, IR_ERASE, T_SHORT);
        sir(&g, IR_START, T_ERASE);
        finish_write(&g, 1);
        memset(a, 0, sizeof(a));
        set_address(&g, a);
    }
    if (o->mode == J2S_ERASE) {
        /* as the Jam files' ERASE: two pad rows programmed with zeros */
        note(&g, "Program rows 101 and 102 with zeros");
        for (unsigned r = ERASE_ROW0; r < ERASE_ROW0 + ERASE_ROWS; r++)
            program_row(&g, (row_address(&im, r, a), a), zero, zero);
    }
    if (o->mode == J2S_PROGRAM) {
        note(&g, "Program the rows");
        for (unsigned r = 0; r < im.rows; r++) program_row(&g, (row_address(&im, r, a), a), w0[r], w1[r]);
    }
    if (o->mode == J2S_VERIFY || (o->mode == J2S_PROGRAM && o->verify)) {
        note(&g, "Verify");
        for (unsigned r = 0; r < im.rows; r++) {
            const uint8_t *want[2] = {w0[r], w1[r]};
            read_row(&g, r, o->mode == J2S_VERIFY ? IR_READ_ID : 0, want, sel);
        }
    }
    if (o->mode == J2S_BLANK) {
        const uint8_t *want[2] = {ones, ones};
        note(&g, "Blank check (rows 101 and 102, which an erase programs with zeros, are not read)");
        for (unsigned r = 0; r < im.rows; r++)
            if (r < ERASE_ROW0 || r >= ERASE_ROW0 + ERASE_ROWS) read_row(&g, r, IR_READ_ID, want, sel);
    }
    if (o->mode == J2S_PROGRAM && o->protect) {
        /* the order of the Jam files' DO_SECURE: an 03E, then the row, or
         * the row first when the POF sets the security bit */
        note(&g, "Set the security bit");
        if (!o->protect_from_map) sir(&g, IR_LEAVE_B, T_SHORT);
        program_row(&g, (security_address(&im, a), a), zero, zero);
        if (o->protect_from_map) sir(&g, IR_LEAVE_B, T_SHORT);
    }
    sir(&g, IR_LEAVE_A, T_ENTER);
    sir(&g, IR_LEAVE_B, T_ENTER);
    if (g.ok) g.ok = jtag_state(s, JS_IDLE);
    image_free(&im);
    return g.ok;
}

/* ------------------------------------------------------------------ */
/* Model                                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    jtag_model m;
    const j2s_target *t;
    image im;
    uint8_t row[MAX_ROWS][2][40], known[MAX_ROWS][2][40];
    uint8_t addr[64], data[2][40];
    uint32_t ir;
    int program, erase;         /* 006 / 00E since the last 012 */
    int read_mode;              /* 0, IR_READ_ID or a verify */
    int secured;                /* the security row is programmed */
    /* the erase or program in progress */
    const char *op;
    unsigned long op_where;
    double need, waited;
    int captured_row, captured_half, captured_phase;
} max7_model;

static void op_check(max7_model *a)
{
    if (!a->op) return;
    if (a->waited < a->need)
        jtag_model_note(&a->m, "the %s started at %lu had %.3g ms; it needs %.3g ms", a->op, a->op_where,
                        a->waited * 1e3, a->need * 1e3);
    a->op = NULL;
}

static void op_start(max7_model *a, const char *op, double need)
{
    a->op = op;
    a->op_where = a->m.where;
    a->need = need;
    a->waited = 0;
}

/* the row of the address register, -1 for none, -2 for the ID address,
 * -3 for all rows, -4 for the security row */
enum { ADDR_NONE = -1, ADDR_ID = -2, ADDR_ALL = -3, ADDR_SECURITY = -4 };

static int address_row(const max7_model *a)
{
    const image *im = &a->im;
    uint8_t v[64];
    unsigned n = 0;
    for (unsigned b = 0; b < im->alen; b++) n += (unsigned)bit_get(a->addr, b);
    if (n == im->alen) return ADDR_ALL;
    id_address(im, v);
    if (!memcmp(v, a->addr, bit_bytes(im->alen))) return ADDR_ID;
    security_address(im, v);
    if (!memcmp(v, a->addr, bit_bytes(im->alen))) return ADDR_SECURITY;
    for (unsigned r = 0; r < im->rows; r++) {
        row_address(im, r, v);
        if (!memcmp(v, a->addr, bit_bytes(im->alen))) return (int)r;
    }
    return -1;
}

static void m_reset(jtag_model *m)
{
    max7_model *a = (max7_model *)m;
    a->ir = 0x059;
}

static void m_capture_ir(jtag_model *m, uint8_t *bits, uint8_t *known)
{
    (void)m;
    bit_put(bits, 0, 1);
    bit_put(known, 0, 1);
    bit_put(known, 1, 1);
}

static void m_update_ir(jtag_model *m, const uint8_t *bits)
{
    max7_model *a = (max7_model *)m;
    uint32_t ir = 0;
    for (unsigned i = 0; i < IR_LEN; i++) ir |= (uint32_t)bit_get(bits, i) << i;
    a->ir = ir;
    switch (ir) {
    case IR_STEP:
        op_check(a);
        a->program = a->erase = 0;
        a->read_mode = 0;
        break;
    case IR_PROGRAM: a->program = 1; break;
    case IR_ERASE: a->erase = 1; break;
    case IR_READ_ID: case IR_VERIFY_A: case IR_VERIFY_B: a->read_mode = (int)ir; break;
    case IR_START: {
        int r = address_row(a);
        op_check(a);
        if (a->erase && a->program && r == ADDR_ALL) {
            /* every row erased, the security bit too */
            memset(a->row, 0xff, sizeof(a->row));
            memset(a->known, 0xff, sizeof(a->known));
            a->secured = 0;
            op_start(a, "erase", T_ERASE);
        } else if (a->program && !a->erase && r >= 0) {
            memcpy(a->row[r], a->data, sizeof(a->data));
            memset(a->known[r], 0xff, sizeof(a->known[r]));
            op_start(a, "program", T_PROGRAM);
        } else if (a->program && !a->erase && r == ADDR_SECURITY) {
            unsigned set = 0;
            for (unsigned b = 0; b < a->im.word; b++)
                set += (unsigned)bit_get(a->data[0], b) + (unsigned)bit_get(a->data[1], b);
            if (set) jtag_model_note(m, "the security row programmed with %u bits not 0", set);
            a->secured = 1;
            op_start(a, "program", T_PROGRAM);
        } else {
            jtag_model_note(m, "00A without an erase of all rows or a program of one row");
        }
        break;
    }
    default: break;
    }
}

static unsigned long m_dr_length(jtag_model *m)
{
    max7_model *a = (max7_model *)m;
    switch (a->ir) {
    case IR_ADDRESS: return a->im.alen;
    case IR_DATA_LO: case IR_DATA_HI: return a->im.word;
    case IR_READ_LO: case IR_READ_HI: return a->im.read;
    default: return 1;
    }
}

static void m_capture_dr(jtag_model *m, uint8_t *bits, uint8_t *known)
{
    max7_model *a = (max7_model *)m;
    const image *im = &a->im;
    a->captured_row = -1;
    if (a->ir != IR_READ_LO && a->ir != IR_READ_HI) {
        if (m_dr_length(m) == 1) bit_put(known, 0, 1);  /* bypass: 0 */
        return;                                         /* others: unknown */
    }
    unsigned h = a->ir == IR_READ_HI;
    int p = select_phase(im, a->data[h]), r = address_row(a);
    if (p < 0) {
        jtag_model_note(m, "a read with no phase selected in %s", h ? "01A" : "016");
        return;
    }
    if (a->read_mode == IR_READ_ID && r == ADDR_ID) {
        const max7_dev *d = im->d;
        for (unsigned i = 0; i < d->n_id; i++)
            if (d->id[i].reg == a->ir && d->id[i].phase == (unsigned)p)
                for (unsigned k = 0; k < im->read && k < 64; k++) {
                    bit_put(bits, k, (int)(d->id[i].value >> k & 1));
                    bit_put(known, k, (int)(d->id[i].mask >> k & 1));
                }
        return;
    }
    if ((a->read_mode == IR_VERIFY_A || a->read_mode == IR_VERIFY_B || a->read_mode == IR_READ_ID) && r >= 0) {
        for (unsigned k = 0; k < im->read; k++) {
            bit_put(bits, k, bit_get(a->row[r][h], 5 * k + 4 - (unsigned)p));
            bit_put(known, k, bit_get(a->known[r][h], 5 * k + 4 - (unsigned)p));
        }
        a->captured_row = r;
        a->captured_half = (int)h;
        a->captured_phase = p;
        return;
    }
    jtag_model_note(m, "a read outside the silicon ID check, the verify and the blank check");
}

static void m_update_dr(jtag_model *m, const uint8_t *bits)
{
    max7_model *a = (max7_model *)m;
    switch (a->ir) {
    case IR_ADDRESS: memcpy(a->addr, bits, bit_bytes(a->im.alen)); break;
    case IR_DATA_LO: memcpy(a->data[0], bits, bit_bytes(a->im.word)); break;
    case IR_DATA_HI: memcpy(a->data[1], bits, bit_bytes(a->im.word)); break;
    default: break;
    }
}

static void m_idle(jtag_model *m, double seconds)
{
    max7_model *a = (max7_model *)m;
    if (!a->op) return;
    a->waited = seconds < 0 ? 1e9 : a->waited + seconds;
}

static void m_learn(jtag_model *m, const uint8_t *expected, const uint8_t *mask, const uint8_t *known)
{
    max7_model *a = (max7_model *)m;
    if (a->captured_row < 0) return;
    for (unsigned k = 0; k < a->im.read; k++)
        if (bit_get(mask, k) && !bit_get(known, k)) {
            unsigned b = 5 * k + 4 - (unsigned)a->captured_phase;
            bit_put(a->row[a->captured_row][a->captured_half], b, bit_get(expected, k));
            bit_put(a->known[a->captured_row][a->captured_half], b, 1);
        }
}

static jtag_model *max7_model_new(const j2s_target *t)
{
    max7_model *a = j2s_alloc(sizeof(*a));
    a->m.ir_len = IR_LEN;
    a->m.reset = m_reset;
    a->m.capture_ir = m_capture_ir;
    a->m.update_ir = m_update_ir;
    a->m.dr_length = m_dr_length;
    a->m.capture_dr = m_capture_dr;
    a->m.update_dr = m_update_dr;
    a->m.idle = m_idle;
    a->m.learn = m_learn;
    a->t = t;
    image_init(&a->im, dev_of(t));
    a->ir = 0x059;
    a->captured_row = -1;
    return &a->m;
}

/* The POF bits the rows hold; bits the image does not hold take the value
 * they have in every published file. */
static void max7_model_fuses(jtag_model *m, uint8_t *fuses, unsigned long *unknown)
{
    max7_model *a = (max7_model *)m;
    const image *im = &a->im;
    unsigned bit;
    *unknown = 0;
    for (unsigned long f = im->cfg; f < im->d->nfuses; f++) fuses[f] = (uint8_t)unplaced_value(im, f);
    for (unsigned lab = 0; lab < im->labs; lab++)
        for (unsigned mc = 0; mc < 16; mc++) {
            unsigned c = lab * 16 + mc;
            for (unsigned r = 0; r < im->rows; r++)
                for (unsigned p = 0; p < (r < ARRAY_ROWS ? 5u : 1u); p++) {
                    long f;
                    unsigned h = reg_pos(im, lab, mc, p, &bit);
                    if (r < ARRAY_ROWS) f = (long)(440UL * c + 88UL * p + r);
                    else {
                        int s = *slot_at((image *)im, r, lab, mc);
                        if (s < 0) continue;
                        f = s;
                    }
                    if (bit_get(a->known[r][h], bit)) {
                        fuses[f] = (uint8_t)bit_get(a->row[r][h], bit);
                    } else {
                        fuses[f] = 1;   /* erased */
                        ++*unknown;
                    }
                }
        }
}

static void max7_model_free(jtag_model *m)
{
    max7_model *a = (max7_model *)m;
    if (!m) return;
    op_check(a);
    image_free(&a->im);
    free(a);
}

/* the security bit is no bit of the POF's programming data */
static void max7_protect(const j2s_target *t, uint8_t *fuses)
{
    (void)t;
    (void)fuses;
}

static void max7_model_info(jtag_model *m, j2s_model_info *info)
{
    const max7_model *a = (const max7_model *)m;
    memset(info, 0, sizeof(*info));
    info->protect = a->secured;
}

const j2s_family max7_family = {
    "MAX 7000S", max7_generate, max7_model_new, max7_model_fuses, max7_model_free, max7_protect,
    max7_model_info, 0, 0,
};
