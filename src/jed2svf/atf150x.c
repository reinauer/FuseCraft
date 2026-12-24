/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * atf150x.c - in-system programming of the ATF1502AS, ATF1504AS and
 * ATF1508AS (and their ASV/ASL versions, which program the same way).
 *
 * The instruction codes, the layout of the flash memory, the order in
 * which its words are programmed and the mapping between JEDEC fuses and
 * flash bits follow the documentation of Project Bureau by whitequark
 * (https://github.com/whitequark/prjbureau, docs/jtag/as.rst and
 * util/device.py, 0BSD).  This is an independent implementation in C.
 *
 * The device has a 10-bit instruction register:
 *
 *   059 IDCODE           32-bit IDCODE
 *   270 READ_UES         the user signature, 16 bits (bit-reversed)
 *   280 CONFIG           10-bit key: 1b9 enters in-system configuration
 *                        (ISC) mode, 000 leaves it
 *   28c READ             reads the word at the address into the data
 *                        register (wait 20 ms)
 *   290-293 DATA0-3      the data register, as wide as the word at the
 *                        address; DATA0 + address / 256
 *   29e PROGRAM_ERASE    programs the data register into the word at the
 *                        address (wait 30 ms), or, after LATCH_ERASE,
 *                        erases the device (wait 210 ms)
 *   2a1 ADDRESS          11-bit word address
 *   2b3 LATCH_ERASE      makes the next PROGRAM_ERASE an erase
 *   2bf (no known use)   shifted after every erase and program
 *
 * The flash memory is a set of words: rows 0-107 (side A) and from 128
 * (side B) as wide as the device needs (86, 166 or 326 bits), the
 * configuration word at 256 (32 bits), the JTAG word at 512 (4 bits) and
 * the user signature at 768 (16 bits).  An erased bit reads 1;
 * programming a word clears the bits where the data are 0 and leaves the
 * others as they are.  Bits no fuse uses are programmed as 1.
 *
 * Order.  The configuration word holds the arming switch, which must be
 * programmed after every other word but the JTAG word; the JTAG word holds
 * the read protection and the choice between the JTAG pins and user I/O,
 * which take effect at once, so it is programmed last, after the verify.
 */
#include "target.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

enum {
    IR_LEN = 10,
    IR_EXTEST = 0x000, IR_SAMPLE = 0x055, IR_IDCODE = 0x059, IR_READ_UES = 0x270,
    IR_CONFIG = 0x280, IR_READ = 0x28c, IR_DATA = 0x290, IR_PROGRAM_ERASE = 0x29e,
    IR_ADDRESS = 0x2a1, IR_LATCH_ERASE = 0x2b3, IR_AFTER_WRITE = 0x2bf, IR_BYPASS = 0x3ff,
    ISC_KEY = 0x1b9, ADDRESS_BITS = 11,
    ROW_CFG = 256, ROW_JTAG = 512, ROW_UES = 768, N_ADDRESSES = 1024
};

#define T_ERASE 0.210
#define T_PROGRAM 0.030
#define T_READ 0.020

typedef struct atf_dev {
    const char *name;
    unsigned long nfuses;
    uint32_t idcode;            /* the AS version; ASV/ASL set bit 16 */
    unsigned width;             /* bits of a word of sides A and B */
    unsigned cols;              /* columns of the product term and macrocell fuses */
    unsigned top;               /* the column of their first fuse */
    unsigned uim_rows;          /* rows from 224 that hold the switch matrix */
    unsigned long mc_base, uim_base, cfg_base, jtag_base, ues_base, reserved_base;
    unsigned boundary;          /* length of the boundary scan register */
} atf_dev;

static const atf_dev devices[] = {
    {"ATF1502AS", 16808, 0x0150203f, 86, 80, 79, 5, 15360, 16320, 16750, 16782, 16786, 16802, 96},
    {"ATF1504AS", 34192, 0x0150403f, 166, 160, 165, 9, 30720, 32640, 34134, 34166, 34170, 34186, 192},
    {"ATF1508AS", 74136, 0x0150803f, 326, 320, 325, 27, 61440, 65280, 74082, 74114, 74118, 74134, 352},
};
#define N_DEVICES (sizeof(devices) / sizeof(devices[0]))

/* fuses of the JTAG word */
#define JTAG_READ_PROTECT 0     /* 0: on */
#define JTAG_PIN_FUNC 1         /* 0: the JTAG pins are user I/O */

static const atf_dev *dev_of(const j2s_target *t)
{
    return (const atf_dev *)t->dev;
}

/* ------------------------------------------------------------------ */
/* Fuse mapping                                                        */
/* ------------------------------------------------------------------ */

unsigned atf150x_word_width(const j2s_target *t, unsigned a)
{
    const atf_dev *d = dev_of(t);
    if (a < 108 || (a >= 128 && a < 224 + d->uim_rows)) return d->width;
    if (a == ROW_CFG) return 32;
    if (a == ROW_JTAG) return 4;
    if (a == ROW_UES) return 16;
    return 0;
}

/* Fuse f goes to word *a, bit *b.  The product terms fill rows 12-107 and
 * 128-223 column by column, from the top column down; the macrocell
 * configuration rows 0-11 row by row; the switch matrix rows 224.. column
 * by column across all columns (on the ATF1502 its last six columns come
 * after the other 80). */
int atf150x_jed_to_flash(const j2s_target *t, unsigned long f, unsigned *a, unsigned *b)
{
    const atf_dev *d = dev_of(t);
    unsigned long side = 96UL * d->cols;
    if (f < 2 * side) {
        unsigned long k = f < side ? f : f - side;
        *a = (f < side ? 12 : 128) + (unsigned)(k % 96);
        *b = d->top - (unsigned)(k / 96);
        return 1;
    }
    if (f < d->uim_base) {
        unsigned long k = f - d->mc_base;
        *a = (unsigned)(k / d->cols);
        *b = d->top - (unsigned)(k % d->cols);
        return 1;
    }
    if (f < d->cfg_base) {
        unsigned long k = f - d->uim_base;
        unsigned q = (unsigned)(k / d->uim_rows);
        *a = 224 + (unsigned)(k % d->uim_rows);
        *b = q <= d->top ? d->top - q : d->width + d->top - q;
        return 1;
    }
    if (f < d->jtag_base) {
        *a = ROW_CFG;
        *b = 31 - (unsigned)(f - d->cfg_base);
        return 1;
    }
    if (f < d->ues_base) {
        *a = ROW_JTAG;
        *b = 3 - (unsigned)(f - d->jtag_base);
        return 1;
    }
    if (f < d->reserved_base) {
        *a = ROW_UES;
        *b = 15 - (unsigned)(f - d->ues_base);
        return 1;
    }
    return 0;   /* reserved */
}

long atf150x_flash_to_jed(const j2s_target *t, unsigned a, unsigned b)
{
    const atf_dev *d = dev_of(t);
    unsigned first = d->top + 1 - d->cols;
    if (b >= atf150x_word_width(t, a)) return -1;
    if (a < 108 || (a >= 128 && a < 224)) {
        if (b < first || b > d->top) return -1;    /* always 1 */
        if (a < 12) return (long)(d->mc_base + (unsigned long)a * d->cols + (d->top - b));
        if (a < 108) return (long)((a - 12) + (unsigned long)(d->top - b) * 96);
        return (long)(96UL * d->cols + (a - 128) + (unsigned long)(d->top - b) * 96);
    }
    if (a >= 224 && a < 224 + d->uim_rows) {
        unsigned q = b <= d->top ? d->top - b : d->width + d->top - b;
        return (long)(d->uim_base + (a - 224) + (unsigned long)q * d->uim_rows);
    }
    if (a == ROW_CFG) return (long)(d->cfg_base + 31 - b);
    if (a == ROW_JTAG) return (long)(d->jtag_base + 3 - b);
    if (a == ROW_UES) return (long)(d->ues_base + 15 - b);
    return -1;
}

/* the word at address a, from the fuses; bits without a fuse are 1 */
static void word_of(const j2s_target *t, const uint8_t *fuses, unsigned a, uint8_t *w)
{
    unsigned width = atf150x_word_width(t, a);
    memset(w, 0, bit_bytes(width));
    for (unsigned b = 0; b < width; b++) {
        long f = atf150x_flash_to_jed(t, a, b);
        bit_put(w, b, f < 0 || fuses[f]);
    }
}

/* ------------------------------------------------------------------ */
/* Devices                                                             */
/* ------------------------------------------------------------------ */

static void fill(j2s_target *t, const atf_dev *d, int variant, const char *part)
{
    memset(t, 0, sizeof(*t));
    t->family = &atf150x_family;
    snprintf(t->name, sizeof(t->name), "%s%s", d->name, variant == 2 ? "V" : variant == 3 ? "L" : "");
    snprintf(t->part, sizeof(t->part), "%s", part ? part : d->name);
    t->nfuses = d->nfuses;
    t->dev = d;
    t->ir_len = IR_LEN;
    t->ir_idcode = IR_IDCODE;
    /* bit 12 is a revision bit; bit 16 tells the ASV from the AS version.
     * Without a named version both are accepted. */
    t->idcode = d->idcode | (variant == 2 ? 1u << 16 : 0);
    t->idmask = 0xffffffffu & ~(1u << 12) & ~(variant == 1 || variant == 2 ? 0 : 1u << 16);
    t->xsvf_repeat = 0;
}

/* "ATF1502AS", "atf1504asv-10jc84", "f1508plcc84", "f1502ispplcc44" */
int atf150x_by_name(const char *name, j2s_target *t)
{
    char s[64];
    size_t i, n = strlen(name);
    const char *p;
    int variant = 0;        /* 0 none, 1 AS, 2 ASV, 3 ASL */
    if (n >= sizeof(s)) return 0;
    for (i = 0; i <= n; i++) s[i] = (char)tolower((unsigned char)name[i]);
    p = s;
    if (!strncmp(p, "atf", 3)) p += 3;
    else if (*p == 'f') p++;
    for (size_t k = 0; k < N_DEVICES; k++) {
        const char *digits = devices[k].name + 3;   /* "1502" */
        if (strncmp(p, digits, 4) != 0) continue;
        const char *rest = p + 4;
        if (!strncmp(rest, "be", 2) || !strncmp(rest, "bv", 2)) return -1;
        if (!strncmp(rest, "asv", 3)) variant = 2;
        else if (!strncmp(rest, "asl", 3)) variant = 3;
        else if (!strncmp(rest, "as", 2)) variant = 1;
        else if (*rest && !isalpha((unsigned char)*rest) && *rest != '-') return 0;
        fill(t, &devices[k], variant, name);
        return 1;
    }
    return 0;
}

int atf150x_by_fuses(unsigned long nfuses, j2s_target *t)
{
    for (size_t k = 0; k < N_DEVICES; k++)
        if (devices[k].nfuses == nfuses) {
            fill(t, &devices[k], 0, NULL);
            return 1;
        }
    return 0;
}

int atf150x_by_idcode(uint32_t idcode, uint32_t mask, j2s_target *t)
{
    uint32_t care = mask & ~(1u << 12) & ~(1u << 16);
    for (size_t k = 0; k < N_DEVICES; k++)
        if ((devices[k].idcode & care) == (idcode & care)) {
            fill(t, &devices[k], (mask >> 16 & 1) ? (idcode >> 16 & 1 ? 2 : 1) : 0, NULL);
            return 1;
        }
    return 0;
}

void atf150x_list(FILE *fp)
{
    for (size_t k = 0; k < N_DEVICES; k++) fprintf(fp, " %s", devices[k].name);
}

/* ------------------------------------------------------------------ */
/* Programming files                                                   */
/* ------------------------------------------------------------------ */

typedef struct {
    jtag_sink *s;
    const j2s_target *t;
    int ok;
} gen;

static void sir(gen *g, uint32_t ir)
{
    if (g->ok) g->ok = jtag_sir(g->s, IR_LEN, ir);
}

static void sdr_bits(gen *g, unsigned long len, const uint8_t *tdi, const uint8_t *tdo, const uint8_t *mask)
{
    if (g->ok) g->ok = jtag_sdr(g->s, len, tdi, tdo, mask);
}

static void sdr(gen *g, unsigned long len, uint32_t v)
{
    if (g->ok) g->ok = jtag_sdr32(g->s, len, v, 0, 0, 0);
}

static void wait_idle(gen *g, double seconds)
{
    if (g->ok) g->ok = jtag_runtest_sec(g->s, seconds);
}

static void note(gen *g, const char *text)
{
    if (g->ok) g->ok = jtag_comment(g->s, text);
}

static void address(gen *g, unsigned a)
{
    sir(g, IR_ADDRESS);
    sdr(g, ADDRESS_BITS, a);
}

static void program_word(gen *g, unsigned a, const uint8_t *w)
{
    address(g, a);
    sir(g, IR_DATA | a >> 8);
    sdr_bits(g, atf150x_word_width(g->t, a), w, NULL, NULL);
    sir(g, IR_PROGRAM_ERASE);
    wait_idle(g, T_PROGRAM);
    sir(g, IR_AFTER_WRITE);
}

static void verify_word(gen *g, unsigned a, const uint8_t *w)
{
    unsigned width = atf150x_word_width(g->t, a);
    uint8_t zero[48] = {0}, ones[48];
    memset(ones, 0xff, sizeof(ones));
    address(g, a);
    sir(g, IR_READ);
    wait_idle(g, T_READ);
    sir(g, IR_DATA | a >> 8);
    /* zeros in: a player that shifts a failed comparison again cannot
     * read the expected value back */
    sdr_bits(g, width, zero, w, ones);
}

/* the addresses of the words in programming order, without the JTAG word */
static unsigned word_order(const j2s_target *t, unsigned *out)
{
    const atf_dev *d = dev_of(t);
    unsigned n = 0;
    for (unsigned a = 0; a < 108; a++) out[n++] = a;
    for (unsigned a = 128; a < 224 + d->uim_rows; a++) out[n++] = a;
    out[n++] = ROW_UES;
    out[n++] = ROW_CFG;
    return n;
}

static int atf_generate(const j2s_target *t, const uint8_t *fuses, const j2s_options *o, jtag_sink *s)
{
    gen g = {s, t, 1};
    unsigned order[256], n = word_order(t, order);
    uint8_t w[48], jtag[1];
    char text[256];
    int jtag_needed;
    static const char *const modes[] = {"program", "verify", "erase", "blank check"};

    word_of(t, fuses, ROW_JTAG, jtag);
    if (o->protect) bit_put(jtag, 3 - JTAG_READ_PROTECT, 0);
    jtag_needed = (jtag[0] & 0xf) != 0xf;
    if (o->mode == J2S_PROGRAM && !bit_get(jtag, 3 - JTAG_PIN_FUNC))
        fprintf(stderr, "jed2svf: note: the fuse map makes the JTAG pins user I/O (JTAG OFF); "
                "they are programmed last, and the device cannot be programmed through JTAG "
                "afterwards\n");

    if (o->mode == J2S_PROGRAM)
        snprintf(text, sizeof(text), "%s: %s%s%s", t->name, o->erase ? "erase, " : "", "program",
                 o->verify ? ", verify" : "");
    else
        snprintf(text, sizeof(text), "%s: %s", t->name, modes[o->mode]);
    note(&g, text);
    if (o->source && o->mode != J2S_ERASE && o->mode != J2S_BLANK) {
        snprintf(text, sizeof(text), "Fuse map: %s (fuse checksum %04X)", o->source, o->checksum);
        note(&g, text);
    }
    snprintf(text, sizeof(text), "Written by jed2svf (FuseCraft %s)", FUSECRAFT_VERSION);
    note(&g, text);
    if (g.ok) g.ok = jtag_trst_cmd(s, TRST_OFF) && jtag_end_states(s, JS_IDLE, JS_IDLE) &&
                     jtag_state(s, JS_RESET) && jtag_state(s, JS_IDLE) && jtag_frequency(s, 1e6);

    note(&g, "Check the IDCODE");
    sir(&g, IR_IDCODE);
    if (g.ok) g.ok = jtag_sdr32(s, 32, 0, 1, t->idcode, t->idmask);

    note(&g, "Enter in-system configuration mode");
    sir(&g, IR_CONFIG);
    sdr(&g, 10, ISC_KEY);

    if (o->mode == J2S_ERASE || (o->mode == J2S_PROGRAM && o->erase)) {
        note(&g, "Erase");
        sir(&g, IR_LATCH_ERASE);
        sir(&g, IR_PROGRAM_ERASE);
        wait_idle(&g, T_ERASE);
        sir(&g, IR_AFTER_WRITE);
    }
    if (o->mode == J2S_PROGRAM) {
        note(&g, "Program the words; the configuration word (arming switch) last");
        for (unsigned i = 0; i < n; i++) {
            word_of(t, fuses, order[i], w);
            program_word(&g, order[i], w);
        }
    }
    if (o->mode == J2S_VERIFY || o->mode == J2S_BLANK || (o->mode == J2S_PROGRAM && o->verify)) {
        note(&g, o->mode == J2S_BLANK ? "Check that every word is erased" : "Verify");
        for (unsigned i = 0; i <= n; i++) {
            unsigned a = i < n ? order[i] : ROW_JTAG;
            if (o->mode == J2S_BLANK) memset(w, 0xff, sizeof(w));
            else if (a == ROW_JTAG) {
                /* in program mode the JTAG word is still erased here */
                w[0] = o->mode == J2S_PROGRAM ? 0xf : jtag[0];
            } else
                word_of(t, fuses, a, w);
            verify_word(&g, a, w);
        }
    }
    if (o->mode == J2S_PROGRAM && jtag_needed) {
        note(&g, bit_get(jtag, 3 - JTAG_PIN_FUNC) ?
             "Program the JTAG word: read protection" :
             "Program the JTAG word: the JTAG pins become user I/O; the device can no longer be "
             "programmed through them");
        program_word(&g, ROW_JTAG, jtag);
    }
    note(&g, "Leave in-system configuration mode");
    sir(&g, IR_CONFIG);
    sdr(&g, 10, 0);
    return g.ok;
}

/* ------------------------------------------------------------------ */
/* Model                                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    jtag_model m;
    const j2s_target *t;
    uint8_t *word[N_ADDRESSES], *known[N_ADDRESSES];
    uint32_t ir;
    int isc;
    int erase_latch;
    unsigned addr;
    uint8_t data[48], data_known[48];
    int data_from;              /* the address READ copied into data, -1: none */
    int captured_from;          /* the same for the value captured last */
    /* the erase, program or read in progress */
    const char *op;
    unsigned long op_where;
    double need, waited;
} atf_model;

static void op_check(atf_model *a)
{
    if (!a->op) return;
    if (a->waited < a->need)
        jtag_model_note(&a->m, "the %s started at %lu had %.3g ms; it needs %.3g ms", a->op,
                        a->op_where, a->waited * 1e3, a->need * 1e3);
    a->op = NULL;
}

static void op_start(atf_model *a, const char *op, double need)
{
    a->op = op;
    a->op_where = a->m.where;
    a->need = need;
    a->waited = 0;
}

static unsigned data_width(atf_model *a)
{
    unsigned w = atf150x_word_width(a->t, a->addr);
    return w ? w : 1;
}

static void m_reset(jtag_model *m)
{
    atf_model *a = (atf_model *)m;
    a->ir = IR_IDCODE;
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
    atf_model *a = (atf_model *)m;
    uint32_t ir = 0;
    for (unsigned i = 0; i < IR_LEN; i++) ir |= (uint32_t)bit_get(bits, i) << i;
    a->ir = ir;
    if (ir == IR_LATCH_ERASE) {
        a->erase_latch = 1;
    } else if ((ir & ~3u) == IR_DATA) {
        a->erase_latch = 0;
        if ((ir & 3) != a->addr >> 8 && atf150x_word_width(a->t, a->addr))
            jtag_model_note(m, "DATA%u does not go with the address %03x", ir & 3, a->addr);
    } else if (ir == IR_PROGRAM_ERASE || ir == IR_READ) {
        op_check(a);
        if (!a->isc) {
            jtag_model_note(m, "%s outside in-system configuration mode",
                            ir == IR_READ ? "READ" : "PROGRAM_ERASE");
            return;
        }
        if (ir == IR_READ) {
            unsigned w = atf150x_word_width(a->t, a->addr);
            if (!w) {
                jtag_model_note(m, "READ of the address %03x, which holds no word", a->addr);
                return;
            }
            memcpy(a->data, a->word[a->addr], bit_bytes(w));
            memcpy(a->data_known, a->known[a->addr], bit_bytes(w));
            a->data_from = (int)a->addr;
            op_start(a, "read", T_READ);
        } else if (a->erase_latch) {
            for (unsigned k = 0; k < N_ADDRESSES; k++)
                if (a->word[k]) {
                    unsigned w = atf150x_word_width(a->t, k);
                    memset(a->word[k], 0xff, bit_bytes(w));
                    memset(a->known[k], 0xff, bit_bytes(w));
                }
            op_start(a, "erase", T_ERASE);
        } else {
            unsigned w = atf150x_word_width(a->t, a->addr);
            if (!w) {
                jtag_model_note(m, "program of the address %03x, which holds no word", a->addr);
                return;
            }
            /* programming clears the bits where the data are 0 */
            for (unsigned b = 0; b < w; b++)
                if (!bit_get(a->data, b)) {
                    bit_put(a->word[a->addr], b, 0);
                    bit_put(a->known[a->addr], b, 1);
                }
            op_start(a, "program", T_PROGRAM);
        }
    }
}

static unsigned long m_dr_length(jtag_model *m)
{
    atf_model *a = (atf_model *)m;
    switch (a->ir) {
    case IR_IDCODE: return 32;
    case IR_READ_UES: return 16;
    case IR_CONFIG: return 10;
    case IR_ADDRESS: return ADDRESS_BITS;
    case IR_EXTEST: case IR_SAMPLE: return dev_of(a->t)->boundary;
    default:
        if ((a->ir & ~3u) == IR_DATA) return data_width(a);
        return 1;
    }
}

static void m_capture_dr(jtag_model *m, uint8_t *bits, uint8_t *known)
{
    atf_model *a = (atf_model *)m;
    a->captured_from = -1;
    op_check(a);
    switch (a->ir) {
    case IR_IDCODE:
        for (int i = 0; i < 32; i++) {
            bit_put(bits, (size_t)i, (int)(a->t->idcode >> i & 1));
            bit_put(known, (size_t)i, i != 12 && (i != 16 || (a->t->idmask >> 16 & 1)));
        }
        break;
    case IR_READ_UES:
        for (unsigned i = 0; i < 16; i++) {
            bit_put(bits, i, bit_get(a->word[ROW_UES], 15 - i));
            bit_put(known, i, bit_get(a->known[ROW_UES], 15 - i));
        }
        break;
    case IR_CONFIG: case IR_ADDRESS: case IR_EXTEST: case IR_SAMPLE:
        break;  /* not modelled: unknown */
    default:
        if ((a->ir & ~3u) == IR_DATA) {
            unsigned w = data_width(a);
            memcpy(bits, a->data, bit_bytes(w));
            memcpy(known, a->data_known, bit_bytes(w));
            a->captured_from = a->data_from;
        } else {
            bit_put(known, 0, 1);   /* bypass: 0 */
        }
    }
}

static void m_update_dr(jtag_model *m, const uint8_t *bits)
{
    atf_model *a = (atf_model *)m;
    uint32_t v = 0;
    switch (a->ir) {
    case IR_CONFIG:
        for (int i = 0; i < 10; i++) v |= (uint32_t)bit_get(bits, (size_t)i) << i;
        if (v == ISC_KEY) a->isc = 1;
        else if (v == 0) a->isc = 0;
        else jtag_model_note(m, "unknown CONFIG key %03x", v);
        break;
    case IR_ADDRESS:
        for (int i = 0; i < ADDRESS_BITS; i++) v |= (uint32_t)bit_get(bits, (size_t)i) << i;
        a->addr = v;
        break;
    default:
        if ((a->ir & ~3u) == IR_DATA) {
            unsigned w = data_width(a);
            memcpy(a->data, bits, bit_bytes(w));
            memset(a->data_known, 0xff, bit_bytes(w));
            a->data_from = -1;
        }
    }
}

static void m_idle(jtag_model *m, double seconds)
{
    atf_model *a = (atf_model *)m;
    if (!a->op) return;
    a->waited = seconds < 0 ? 1e9 : a->waited + seconds;
}

static void m_learn(jtag_model *m, const uint8_t *expected, const uint8_t *mask, const uint8_t *known)
{
    atf_model *a = (atf_model *)m;
    unsigned w;
    if (a->captured_from < 0 || (a->ir & ~3u) != IR_DATA) return;
    w = atf150x_word_width(a->t, (unsigned)a->captured_from);
    for (unsigned b = 0; b < w; b++)
        if (bit_get(mask, b) && !bit_get(known, b)) {
            bit_put(a->word[a->captured_from], b, bit_get(expected, b));
            bit_put(a->known[a->captured_from], b, 1);
        }
}

static jtag_model *atf_model_new(const j2s_target *t)
{
    atf_model *a = j2s_alloc(sizeof(*a));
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
    a->data_from = a->captured_from = -1;
    for (unsigned k = 0; k < N_ADDRESSES; k++) {
        unsigned w = atf150x_word_width(t, k);
        if (!w) continue;
        a->word[k] = j2s_alloc(bit_bytes(w));    /* contents unknown */
        a->known[k] = j2s_alloc(bit_bytes(w));
    }
    a->ir = IR_IDCODE;
    return &a->m;
}

static void atf_model_fuses(jtag_model *m, uint8_t *fuses, unsigned long *unknown)
{
    atf_model *a = (atf_model *)m;
    *unknown = 0;
    for (unsigned long f = 0; f < a->t->nfuses; f++) {
        unsigned w, b;
        fuses[f] = 0;
        if (!atf150x_jed_to_flash(a->t, f, &w, &b)) continue;   /* reserved: 0 */
        if (!bit_get(a->known[w], b)) {
            fuses[f] = 1;       /* erased */
            ++*unknown;
        } else {
            fuses[f] = (uint8_t)bit_get(a->word[w], b);
        }
    }
}

static void atf_model_free(jtag_model *m)
{
    atf_model *a = (atf_model *)m;
    if (!m) return;
    op_check(a);
    for (unsigned k = 0; k < N_ADDRESSES; k++) {
        free(a->word[k]);
        free(a->known[k]);
    }
    free(a);
}

static void atf_protect(const j2s_target *t, uint8_t *fuses)
{
    fuses[dev_of(t)->jtag_base + JTAG_READ_PROTECT] = 0;
}

const j2s_family atf150x_family = {
    "ATF150x", atf_generate, atf_model_new, atf_model_fuses, atf_model_free, atf_protect,
    NULL, 0, 0,
};
