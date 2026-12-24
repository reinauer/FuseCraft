/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95.c - in-system programming of the XC9500XL and XC9500 CPLDs.
 *
 * The devices have an 8-bit instruction register:
 *
 *   fe IDCODE     32 bits          fd USERCODE   32 bits
 *   e8 ISPEN      enters in-system programming mode; data register
 *                 ISPENABLE (6 bits on the XC9500XL, 05; blocks + 4 bits
 *                 on the XC9500, shifted before a verify or blank check)
 *   f0 ISPEX      leaves it; the device loads its configuration
 *   ea FPGM       program a word         ee FVFY    read a word
 *   ed FBULK      erase the device       e5 FBLANK  blank check (XL)
 *   ec FERASE, eb FPGMI, ef FVFYI: per block erase and the forms with
 *                 an address that counts up by itself
 *   ff BYPASS
 * The instruction register captures 1 in bit 0, 0 in bit 1, the write and
 * read protection in bits 2 and 3 and in-system programming mode in bit 4.
 *
 * The flash memory of a function block is a set of rows (108 on the
 * XC9500XL, 72 on the XC9500) of 15 words, 8 bits wide in columns 0-8 and
 * 6 bits in columns 9-14, the same as the rows and columns of the fuse
 * map (xc95_dev.h).  A word address is row << 5 | (column / 5) << 3 |
 * column % 5.  The data bits of a word are the fuses of the word, the
 * first fuse in bit 0; the bits above a 6- or 7-bit word are 0.
 *
 * XC9500XL.  One word address covers the same row and column of every
 * block, 8 bits of each.  FPGM and FVFY shift ISPCONFIGURATION: bits 0-1
 * control, then 8 data bits per block, then the 16-bit address.  A row
 * is loaded word by word (control 01) and programmed with its last word
 * (control 11, 20 ms); a shift with control 00 then reads the status, 01
 * when done.  FBULK and FBLANK shift ISPADDRESS: control and address.
 * Erased bits read 0; programming sets the bits where the data are 1.
 *
 * XC9500.  A word belongs to one block: its address has the block in
 * bits 13 and up and the area in bit 12; area 0 holds the rows, area 1
 * the wired-AND array of the interconnect, a word per source macrocell
 * and column (address src_block << 8 | macrocell << 3 | column, 8 bits
 * in column 0, 7 in columns 1-4).  ISPCONFIGURATION is 27 bits: control
 * (10 to program), 8 data bits, the 17-bit address.  Each word is
 * programmed on its own; the next shift reads the status of the last
 * program, 11 when it succeeded.  FBULK erases an area of every block.
 * Erased bits read 1; programming clears the bits where the data are 0.
 * On both, FVFYI reads the words one after the other in programming
 * order (ISPDATA: control and the data bits), from the word FVFY
 * addressed.
 *
 * Each shift that reads a status is followed by the wait of the operation
 * again, so that a player that repeats a shift whose status is not yet
 * there (XSVF) waits before each repetition.
 *
 * A verify leaves out the write protection bits (row 11, column 0, bits
 * 6-7 on the XC9500XL; row 68, column 0, bit 6 on the XC9500).  The read
 * protection is set after the verify by programming the words of its
 * fuses again with them set.
 *
 * The instruction set, the registers and the programming times follow
 * the documentation of Project Combine
 * (https://codeberg.org/prjunnamed/prjcombine, 0BSD).
 */
#include "target.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "../xc95fit/xc95_dev.h"

enum {
    IR_LEN = 8,
    IR_ISPEN = 0xe8, IR_ISPENC = 0xe9, IR_FPGM = 0xea, IR_FPGMI = 0xeb, IR_FERASE = 0xec,
    IR_FBULK = 0xed, IR_FVFY = 0xee, IR_FVFYI = 0xef, IR_ISPEX = 0xf0, IR_FBLANK = 0xe5,
    IR_HIGHZ = 0xfc, IR_USERCODE = 0xfd, IR_IDCODE = 0xfe, IR_BYPASS = 0xff,
    IR_EXTEST = 0x00, IR_SAMPLE = 0x01, IR_INTEST = 0x02,
    COLUMNS = 15, UIM_COLUMNS = 5,
    NONE = -1000
};

/* waits, in clocks of the 1 MHz the files run at */
#define XL_PROGRAM 20000
#define XL_ERASE 200000
#define XL_BLANK 500
#define X5_ERASE 1300000
#define LOAD_WAIT 100           /* after ISPEX: the device loads its configuration */

static const Xc95Device *dev_of(const j2s_target *t)
{
    return (const Xc95Device *)t->dev;
}

static int is_xl(const Xc95Device *d)
{
    return d->family->id != XC95_FAMILY_XC9500;
}

/* XC9500: clocks a word takes to program */
static unsigned long x5_program_time(const Xc95Device *d)
{
    return d->n_fbs <= 2 ? 640 : d->n_fbs <= 4 ? 320 : 160;
}

/* XC9500: the value of ISPENABLE (blocks + 4 bits) before a verify or
 * blank check */
static uint32_t x5_ispenable(const Xc95Device *d)
{
    return d->n_fbs == 8 ? 0xfff : (1u << (d->n_fbs + 1)) - 1;
}

/* ------------------------------------------------------------------ */
/* Words                                                               */
/* ------------------------------------------------------------------ */

/* A word is numbered by its place in programming order: on the XL row *
 * 15 + column, on the XC9500 block by block, the rows and then the
 * interconnect array.  Each word has one byte per block on the XL, one on
 * the XC9500. */

static unsigned words_per_block(const Xc95Device *d)
{
    return (unsigned)d->family->n_rows * COLUMNS + (unsigned)d->n_fbs * XC95_MCS * UIM_COLUMNS;
}

static unsigned n_words(const Xc95Device *d)
{
    return is_xl(d) ? (unsigned)d->family->n_rows * COLUMNS : (unsigned)d->n_fbs * words_per_block(d);
}

static unsigned word_bytes(const Xc95Device *d)
{
    return is_xl(d) ? (unsigned)d->n_fbs : 1;
}

static unsigned row_address(int row, int column)
{
    return (unsigned)row << 5 | (unsigned)(column / 5) << 3 | (unsigned)(column % 5);
}

static uint32_t word_address(const Xc95Device *d, unsigned w)
{
    if (is_xl(d)) return row_address((int)(w / COLUMNS), (int)(w % COLUMNS));
    unsigned fb = w / words_per_block(d), k = w % words_per_block(d);
    unsigned main = (unsigned)d->family->n_rows * COLUMNS;
    if (k < main) return fb << 13 | row_address((int)(k / COLUMNS), (int)(k % COLUMNS));
    k -= main;
    return fb << 13 | 1u << 12 | (k / (XC95_MCS * UIM_COLUMNS)) << 8 |
           (k / UIM_COLUMNS % XC95_MCS) << 3 | k % UIM_COLUMNS;
}

/* the word of an address, -1 if there is none */
static long address_word(const Xc95Device *d, uint32_t a)
{
    unsigned rows = (unsigned)d->family->n_rows;
    if (is_xl(d) || !(a >> 12 & 1)) {
        unsigned fb = is_xl(d) ? 0 : a >> 13, row = a >> 5 & 0x7f, group = a >> 3 & 3, col = a & 7;
        if ((is_xl(d) && a >> 12) || fb >= (unsigned)d->n_fbs || row >= rows || group > 2 || col > 4)
            return -1;
        return (long)fb * words_per_block(d) + row * COLUMNS + group * 5 + col;
    }
    unsigned fb = a >> 13, src = a >> 8 & 0xf, mc = a >> 3 & 0x1f, col = a & 7;
    if (fb >= (unsigned)d->n_fbs || src >= (unsigned)d->n_fbs || mc >= XC95_MCS || col >= UIM_COLUMNS)
        return -1;
    return (long)fb * words_per_block(d) + rows * COLUMNS + (src * XC95_MCS + mc) * UIM_COLUMNS + col;
}

/* bits of the word */
static int word_width(const Xc95Device *d, unsigned w)
{
    if (!is_xl(d)) {
        unsigned k = w % words_per_block(d), main = (unsigned)d->family->n_rows * COLUMNS;
        if (k >= main) return (k - main) % UIM_COLUMNS ? 7 : 8;
        w = k;
    }
    return w % COLUMNS < 9 ? 8 : 6;
}

/* fuse of bit b of the byte of block fb of word w */
static long word_fuse(const Xc95Device *d, unsigned w, unsigned fb, int b)
{
    if (b >= word_width(d, w)) return -1;
    if (is_xl(d)) return xc95_fuse(d, (int)fb, (int)(w / COLUMNS), (int)(w % COLUMNS), b);
    if (fb) return -1;          /* one byte per word */
    fb = w / words_per_block(d);
    unsigned k = w % words_per_block(d), main = (unsigned)d->family->n_rows * COLUMNS;
    if (k < main) return xc95_fuse(d, (int)fb, (int)(k / COLUMNS), (int)(k % COLUMNS), b);
    k -= main;
    unsigned src = k / (XC95_MCS * UIM_COLUMNS), mc = k / UIM_COLUMNS % XC95_MCS, col = k % UIM_COLUMNS;
    return xc95_uim_fuse(d, (int)fb, b * UIM_COLUMNS + (int)col, (int)src, (int)mc);
}

/* the data bits of word w from a fuse map: byte fb at bit 8 * fb */
static void word_data(const Xc95Device *d, const uint8_t *fuses, unsigned w, uint8_t *out)
{
    for (unsigned fb = 0; fb < word_bytes(d); fb++) {
        unsigned v = 0;
        for (int b = 0; b < 8; b++) {
            long f = word_fuse(d, w, fb, b);
            if (f >= 0 && fuses[f]) v |= 1u << b;
        }
        out[fb] = (uint8_t)v;
    }
}

/* ------------------------------------------------------------------ */
/* Devices                                                             */
/* ------------------------------------------------------------------ */

static void fill(j2s_target *t, const Xc95Device *d, const Xc95Package *p, const char *part)
{
    extern const j2s_family xc95_family;
    memset(t, 0, sizeof(*t));
    t->family = &xc95_family;
    for (size_t i = 0; d->name[i] && i + 1 < sizeof(t->name); i++)
        t->name[i] = (char)toupper((unsigned char)d->name[i]);
    for (size_t i = 0; part[i] && i + 1 < sizeof(t->part); i++)
        t->part[i] = (char)toupper((unsigned char)part[i]);
    t->nfuses = (unsigned long)d->n_fuses;
    /* the XC9500 files check the revision in the IDCODE too: the erase
     * and programming sequence is that of revision 2 of the dies */
    if (is_xl(d)) {
        t->idcode = d->idcode;
        t->idmask = 0x0fffffff;
    } else {
        t->idcode = (d->idcode & 0x0fffffff) | 2u << 28;
        t->idmask = 0xffffffff;
    }
    t->ir_len = IR_LEN;
    t->ir_idcode = IR_IDCODE;
    t->xsvf_repeat = 32;
    t->dev = d;
    t->package = p;
    t->pins = p ? (unsigned)p->n_pins : 0;
}

int xc95_by_name(const char *name, j2s_target *t)
{
    const Xc95Package *p;
    const Xc95Device *d = xc95_device_by_name(name, &p);
    if (!d || d->family->id == XC95_FAMILY_XC9500XV) return 0;
    fill(t, d, p, name);
    return 1;
}

int xc95_by_fuses(unsigned long nfuses, j2s_target *t)
{
    const Xc95Device *d = xc95_device_by_fuses(nfuses);
    if (!d) return 0;
    fill(t, d, NULL, d->name);
    return 1;
}

int xc95_by_idcode(uint32_t idcode, uint32_t mask, j2s_target *t)
{
    (void)mask;
    for (int i = 0; i < xc95_n_devices; i++) {
        const Xc95Device *d = &xc95_devices[i];
        if (d->family->id != XC95_FAMILY_XC9500XV && (d->idcode & 0x0fffffff) == (idcode & 0x0fffffff)) {
            fill(t, d, NULL, d->name);
            return 1;
        }
    }
    return 0;
}

void xc95_list(FILE *fp, int xl)
{
    for (int i = 0; i < xc95_n_devices; i++) {
        const Xc95Device *d = &xc95_devices[i];
        if (d->family->id == XC95_FAMILY_XC9500XV || is_xl(d) != xl) continue;
        fputc(' ', fp);
        for (const char *s = d->name; *s; s++) fputc(toupper((unsigned char)*s), fp);
    }
}

/* the read protection fuses of block fb and the value that sets them */
static int prot_fuses(const Xc95Device *d, int fb, long *f, int *on)
{
    int n = 0;
    const Xc95Field *fields[2] = {&d->family->block.read_prot, &d->family->block.read_prot_b};
    for (int i = 0; i < 2; i++) {
        const Xc95Field *x = fields[i];
        if (!x->n_bits) continue;
        f[n] = xc95_tile_fuse(d, fb, x->row[0], x->bit[0]);
        on[n] = !(x->invert & 1);
        n++;
    }
    return n;
}

static void xc95_protect(const j2s_target *t, uint8_t *fuses)
{
    const Xc95Device *d = dev_of(t);
    for (int fb = 0; fb < d->n_fbs; fb++) {
        long f[2];
        int on[2], n = prot_fuses(d, fb, f, on);
        for (int i = 0; i < n; i++) fuses[f[i]] = (uint8_t)on[i];
    }
}

/* The bits of each byte of word w that a verify leaves out: the write
 * protection, at row 11 column 0 bits 6 and 7 on the XC9500XL and row
 * 68 column 0 bit 6 on the XC9500. */
static unsigned not_verified(const Xc95Device *d, unsigned w)
{
    if (is_xl(d)) return w == 11 * COLUMNS ? 0xc0 : 0;
    return w % words_per_block(d) == 68 * COLUMNS ? 0x40 : 0;
}

/* ------------------------------------------------------------------ */
/* Programming files                                                   */
/* ------------------------------------------------------------------ */

typedef struct {
    jtag_sink *s;
    const Xc95Device *d;
    int ok;
    unsigned long len;          /* ISPCONFIGURATION */
} gen;

static void note(gen *g, const char *text)
{
    if (g->ok) g->ok = jtag_comment(g->s, text);
}

static void sir(gen *g, uint32_t ir)
{
    if (g->ok) g->ok = jtag_sir(g->s, IR_LEN, ir);
}

static void sdr32(gen *g, unsigned long len, uint32_t tdi, int check, uint32_t tdo, uint32_t mask)
{
    if (g->ok) g->ok = jtag_sdr32(g->s, len, tdi, check, tdo, mask);
}

static void clocks(gen *g, unsigned long n)
{
    if (g->ok) g->ok = jtag_runtest_tck(g->s, n);
}

/* ISPCONFIGURATION: control, data, address */
static void config_bits(gen *g, uint8_t *v, uint32_t address, const uint8_t *data, unsigned control)
{
    unsigned nb = word_bytes(g->d);
    memset(v, 0, bit_bytes(g->len));
    bit_put(v, 0, (int)(control & 1));
    bit_put(v, 1, (int)(control >> 1 & 1));
    for (unsigned i = 0; i < nb * 8; i++) bit_put(v, 2 + i, data ? data[i / 8] >> (i % 8) & 1 : 0);
    for (unsigned i = 0; i < g->len - 2 - nb * 8; i++) bit_put(v, 2 + nb * 8 + i, (int)(address >> i & 1));
}

static void config(gen *g, uint32_t address, const uint8_t *data, unsigned control,
                   int check, uint32_t tdo_address, const uint8_t *tdo_data, unsigned status)
{
    uint8_t tdi[40], tdo[40], mask[40];
    config_bits(g, tdi, address, data, control);
    if (check == 2) {               /* the whole register */
        config_bits(g, tdo, tdo_address, tdo_data, status);
        memset(mask, 0xff, sizeof(mask));
        /* the write protection bits are not compared */
        long w = address_word(g->d, tdo_address);
        unsigned skip = w < 0 ? 0 : not_verified(g->d, (unsigned)w);
        for (unsigned fb = 0; fb < word_bytes(g->d); fb++)
            for (int b = 0; b < 8; b++)
                if (skip >> b & 1) bit_put(mask, 2 + 8 * fb + (unsigned)b, 0);
    } else if (check == 1) {        /* the status */
        config_bits(g, tdo, 0, NULL, status);
        config_bits(g, mask, 0, NULL, 3);
    }
    if (g->ok) g->ok = jtag_sdr(g->s, g->len, tdi, check ? tdo : NULL, check ? mask : NULL);
}

static void ispen(gen *g, int with_data)
{
    sir(g, IR_ISPEN);
    if (is_xl(g->d)) sdr32(g, 6, 0x05, 0, 0, 0);
    else if (with_data) sdr32(g, (unsigned long)g->d->n_fbs + 4, x5_ispenable(g->d), 0, 0, 0);
}

static void ispex(gen *g)
{
    sir(g, IR_ISPEX);
    clocks(g, LOAD_WAIT);
}

static void erase(gen *g)
{
    const Xc95Device *d = g->d;
    note(g, "Erase");
    sir(g, IR_FBULK);
    if (is_xl(d)) {
        sdr32(g, 18, 0x3ffff, 0, 0, 0);
        clocks(g, XL_ERASE);
        sdr32(g, 18, 0x3fffd, 1, 0x1, 0x3);
        clocks(g, XL_ERASE);
    } else {
        /* the rows, then the interconnect array, of all blocks */
        for (uint32_t area = 0; area < 2; area++) {
            uint32_t a = (area << 12 | 0xfff) << 10 | 0xff << 2 | 2;
            sdr32(g, 27, a, 0, 0, 0);
            clocks(g, X5_ERASE);
            sdr32(g, 27, a, 1, 0x3, 0x3);
            clocks(g, X5_ERASE);
        }
    }
}

static void program(gen *g, const uint8_t *fuses, const uint8_t *only_rows)
{
    const Xc95Device *d = g->d;
    unsigned n = n_words(d);
    uint8_t data[XC95_MAX_FBS];
    int first = 1;
    sir(g, IR_FPGM);
    if (is_xl(d)) {
        int rows = d->family->n_rows;
        for (int row = 0; row < rows; row++) {
            if (only_rows && !only_rows[row]) continue;
            for (int col = 0; col < COLUMNS; col++) {
                word_data(d, fuses, (unsigned)(row * COLUMNS + col), data);
                config(g, row_address(row, col), data, col == COLUMNS - 1 ? 3 : 1, 0, 0, NULL, 0);
            }
            clocks(g, XL_PROGRAM);
            /* the status, with the first word of the next row */
            int next = row + 1;
            while (next < rows && only_rows && !only_rows[next]) next++;
            unsigned w = next < rows ? (unsigned)next * COLUMNS : (unsigned)(row * COLUMNS + COLUMNS - 1);
            word_data(d, fuses, w, data);
            config(g, word_address(d, w), data, 0, 1, 0, NULL, 1);
            clocks(g, XL_PROGRAM);
        }
        return;
    }
    unsigned long wait = x5_program_time(d);
    unsigned last = 0;
    for (unsigned w = 0; w < n; w++) {
        if (only_rows && !only_rows[w]) continue;
        word_data(d, fuses, w, data);
        config(g, word_address(d, w), data, 2, !first, 0, NULL, 3);
        clocks(g, wait);
        first = 0;
        last = w;
    }
    /* again, to read the status of the last word */
    word_data(d, fuses, last, data);
    config(g, word_address(d, last), data, 2, 1, 0, NULL, 3);
    clocks(g, wait);
}

static void verify(gen *g, const uint8_t *fuses)
{
    const Xc95Device *d = g->d;
    unsigned n = n_words(d);
    uint8_t data[XC95_MAX_FBS], prev[XC95_MAX_FBS];
    unsigned control = is_xl(d) ? 3 : 2, status = is_xl(d) ? 1 : 3;
    if (!n) return;
    note(g, "Verify");
    sir(g, IR_FVFY);
    for (unsigned w = 0; w <= n; w++) {
        unsigned k = w < n ? w : n - 1;     /* the last word again, to read it */
        word_data(d, fuses, k, data);
        config(g, word_address(d, k), data, control, w ? 2 : 0,
               w ? word_address(d, w - 1) : 0, prev, status);
        clocks(g, 1);
        memcpy(prev, data, sizeof(prev));
    }
}

static void blank_check(gen *g)
{
    const Xc95Device *d = g->d;
    note(g, "Check that every word is erased");
    if (is_xl(d)) {
        sir(g, IR_FBLANK);
        sdr32(g, 18, 0x3, 0, 0, 0);
        clocks(g, XL_BLANK);
        sdr32(g, 18, 0x1, 1, 0x1, 0x3);
        clocks(g, XL_BLANK);
        return;
    }
    /* address the first word, then read them all one after the other */
    sir(g, IR_FVFY);
    sdr32(g, 27, 0xff << 2 | 2, 0, 0, 0);
    clocks(g, 1);
    sir(g, IR_FVFYI);
    for (unsigned w = 0; w < n_words(d); w++) {
        sdr32(g, 10, 0xff << 2 | 2, 1, 0x3ff, 0x3ff);
        clocks(g, 1);
    }
}

static int xc95_generate(const j2s_target *t, const uint8_t *fuses, const j2s_options *o, jtag_sink *s)
{
    const Xc95Device *d = dev_of(t);
    gen g = {s, d, 1, is_xl(d) ? 18 + 8 * (unsigned long)d->n_fbs : 27};
    char text[256];
    static const char *const modes[] = {"program", "verify", "erase", "blank check"};

    if (o->protect && o->mode == J2S_VERIFY) {
        j2s_error("a read-protected %s reads back nothing to verify; leave out --protect "
                  "(or the G1 field)", t->name);
        return 0;
    }
    if (o->mode == J2S_PROGRAM)
        snprintf(text, sizeof(text), "%s: %s%s%s%s", t->name, o->erase ? "erase, " : "", "program",
                 o->verify ? ", verify" : "", o->protect ? ", read protection" : "");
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

    note(&g, "Check the IDCODE and the instruction register");
    sir(&g, IR_IDCODE);
    sdr32(&g, 32, 0, 1, t->idcode, t->idmask);
    if (g.ok) g.ok = jtag_sir_check(s, IR_LEN, IR_BYPASS, 0x01, 0xe3);

    note(&g, "Enter in-system programming mode");
    if (o->mode == J2S_ERASE || (o->mode == J2S_PROGRAM && o->erase)) {
        ispen(&g, 0);
        erase(&g);
        if (o->mode == J2S_PROGRAM) {
            ispex(&g);
            ispen(&g, 0);
        }
    } else {
        ispen(&g, o->mode != J2S_PROGRAM);
    }
    if (o->mode == J2S_PROGRAM) {
        note(&g, "Program");
        program(&g, fuses, NULL);
    }
    if (o->mode == J2S_VERIFY || (o->mode == J2S_PROGRAM && o->verify)) {
        if (o->mode == J2S_PROGRAM) {
            ispex(&g);
            ispen(&g, 1);
        }
        verify(&g, fuses);
    }
    if (o->mode == J2S_BLANK) blank_check(&g);
    if (o->mode == J2S_PROGRAM && o->protect) {
        /* program the words of the protection fuses again with them set */
        uint8_t *p = j2s_alloc(t->nfuses);
        uint8_t *sel = j2s_alloc(is_xl(d) ? (size_t)d->family->n_rows : n_words(d));
        memcpy(p, fuses, t->nfuses);
        xc95_protect(t, p);
        for (int fb = 0; fb < d->n_fbs; fb++) {
            const Xc95Field *x[2] = {&d->family->block.read_prot, &d->family->block.read_prot_b};
            for (int i = 0; i < 2; i++) {
                if (!x[i]->n_bits) continue;
                int row = x[i]->row[0], col = x[i]->bit[0] % 9;
                if (is_xl(d)) sel[row] = 1;
                else sel[(unsigned)fb * words_per_block(d) + (unsigned)(row * COLUMNS + col)] = 1;
            }
        }
        note(&g, "Read protection");
        ispen(&g, 0);
        program(&g, p, sel);
        free(p);
        free(sel);
    }
    note(&g, "Leave in-system programming mode");
    ispex(&g);
    sir(&g, IR_BYPASS);
    return g.ok;
}

/* ------------------------------------------------------------------ */
/* Model                                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    jtag_model m;
    const j2s_target *t;
    const Xc95Device *d;
    uint32_t ir;
    int isp;
    unsigned nb;                /* bytes of a word */
    uint8_t *word, *known;      /* n_words * nb */
    uint8_t erased;
    /* XL: the row being loaded */
    uint8_t buffer[COLUMNS][XC95_MAX_FBS];
    int buffer_loaded[COLUMNS];
    long buffer_row;
    /* the address register and what a read put into the data register */
    uint32_t address;
    long data_from;             /* word, -1: none */
    uint8_t data[XC95_MAX_FBS], data_known[XC95_MAX_FBS];
    long captured_from;
    int captured_full;          /* 1: ISPCONFIGURATION, 0: ISPDATA */
    int blank_started;
    /* XC9500: what the operation in progress erases or programs (an
     * area, -1 - area, or a word), and the same for the operation whose
     * status the last capture read; NONE: nothing */
    long op_what, polled;
    /* the erase, program or check in progress */
    const char *op;
    unsigned long op_where;
    double need, waited;
} xc_model;

static void op_check(xc_model *x)
{
    if (!x->op) return;
    if (x->waited < x->need)
        jtag_model_note(&x->m, "the %s started at %lu had %.3g ms; it needs %.3g ms", x->op, x->op_where,
                        x->waited * 1e3, x->need * 1e3);
    x->op = NULL;
}

static void op_start(xc_model *x, const char *op, double need)
{
    op_check(x);
    x->op_what = NONE;
    x->op = op;
    x->op_where = x->m.where;
    x->need = need;
    x->waited = 0;
}

static unsigned long config_len(const xc_model *x)
{
    return is_xl(x->d) ? 18 + 8ul * x->nb : 27;
}

static uint32_t field(const uint8_t *bits, unsigned from, unsigned n)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < n; i++) v |= (uint32_t)bit_get(bits, from + i) << i;
    return v;
}

static void m_reset(jtag_model *m)
{
    xc_model *x = (xc_model *)m;
    x->ir = IR_IDCODE;
}

static void m_capture_ir(jtag_model *m, uint8_t *bits, uint8_t *known)
{
    xc_model *x = (xc_model *)m;
    /* 1, 0, write and read protection (not modelled), ISP mode, 0 0 0 */
    bits[0] = (uint8_t)(1 | x->isp << 4);
    known[0] = 0xf3;
}

static void m_update_ir(jtag_model *m, const uint8_t *bits)
{
    xc_model *x = (xc_model *)m;
    x->ir = bits[0];
    op_check(x);
    switch (x->ir) {
    case IR_ISPEN: case IR_ISPENC:
        x->isp = 1;
        break;
    case IR_ISPEX:
        x->isp = 0;
        break;
    case IR_FPGM: case IR_FVFY: case IR_FBULK:
        if (!x->isp) jtag_model_note(m, "%s outside in-system programming mode",
                                     x->ir == IR_FPGM ? "FPGM" : x->ir == IR_FVFY ? "FVFY" : "FBULK");
        x->buffer_row = -1;
        memset(x->buffer_loaded, 0, sizeof(x->buffer_loaded));
        break;
    case IR_FVFYI:
        if (!x->isp) jtag_model_note(m, "FVFYI outside in-system programming mode");
        break;
    case IR_FBLANK:
        x->blank_started = 0;
        if (!is_xl(x->d)) jtag_model_note(m, "the XC9500 has no FBLANK");
        else if (!x->isp) jtag_model_note(m, "FBLANK outside in-system programming mode");
        break;
    case IR_FERASE: case IR_FPGMI:
        jtag_model_note(m, "%s is not modelled", x->ir == IR_FERASE ? "FERASE" : "FPGMI");
        break;
    default:
        break;
    }
}

static unsigned long m_dr_length(jtag_model *m)
{
    xc_model *x = (xc_model *)m;
    switch (x->ir) {
    case IR_IDCODE: case IR_USERCODE: return 32;
    case IR_ISPEN: case IR_ISPENC: return is_xl(x->d) ? 6 : (unsigned long)x->d->n_fbs + 4;
    case IR_FPGM: case IR_FVFY: return config_len(x);
    case IR_FBULK: case IR_FERASE: case IR_FBLANK: return is_xl(x->d) ? 18 : 27;
    case IR_FPGMI: case IR_FVFYI: return 2 + 8ul * x->nb;
    case IR_EXTEST: case IR_SAMPLE: case IR_INTEST: return 3ul * XC95_MCS * (unsigned long)x->d->n_fbs;
    default: return 1;
    }
}

/* the address, data and status of ISPCONFIGURATION or ISPDATA */
static void put_register(xc_model *x, uint8_t *bits, uint8_t *known, int full, unsigned status,
                         int status_known)
{
    unsigned nb = x->nb;
    bit_put(bits, 0, (int)(status & 1));
    bit_put(bits, 1, (int)(status >> 1 & 1));
    bit_put(known, 0, status_known);
    bit_put(known, 1, status_known);
    for (unsigned i = 0; i < nb * 8; i++) {
        bit_put(bits, 2 + i, x->data[i / 8] >> (i % 8) & 1);
        bit_put(known, 2 + i, x->data_known[i / 8] >> (i % 8) & 1);
    }
    x->captured_from = x->data_from;
    x->captured_full = full;
    if (!full) return;
    for (unsigned i = 0; i < config_len(x) - 2 - nb * 8; i++) {
        bit_put(bits, 2 + nb * 8 + i, (int)(x->address >> i & 1));
        bit_put(known, 2 + nb * 8 + i, 1);
    }
}

static void read_word(xc_model *x, long w)
{
    x->data_from = w;
    if (w < 0) {
        memset(x->data, 0, sizeof(x->data));
        memset(x->data_known, 0, sizeof(x->data_known));
        return;
    }
    memcpy(x->data, x->word + (size_t)w * x->nb, x->nb);
    memcpy(x->data_known, x->known + (size_t)w * x->nb, x->nb);
}

static void m_capture_dr(jtag_model *m, uint8_t *bits, uint8_t *known)
{
    xc_model *x = (xc_model *)m;
    unsigned long n = m_dr_length(m);
    x->captured_from = -1;
    x->polled = x->op ? x->op_what : NONE;
    op_check(x);
    switch (x->ir) {
    case IR_IDCODE:
        for (int i = 0; i < 32; i++) {
            bit_put(bits, (size_t)i, (int)(x->t->idcode >> i & 1));
            bit_put(known, (size_t)i, i < 28);      /* the revision varies */
        }
        break;
    case IR_FPGM:
        /* the status of the last program: done */
        put_register(x, bits, known, 1, is_xl(x->d) ? 1 : 3, 1);
        for (unsigned long i = 2; i < n; i++) bit_put(known, i, 0);
        x->captured_from = -1;
        break;
    case IR_FVFY:
        put_register(x, bits, known, 1, is_xl(x->d) ? 1 : 3, 1);
        break;
    case IR_FVFYI:
        put_register(x, bits, known, 0, is_xl(x->d) ? 1 : 3, 1);
        break;
    case IR_FBULK:
        bit_put(bits, 0, 1);
        bit_put(bits, 1, !is_xl(x->d));
        bit_put(known, 0, 1);
        bit_put(known, 1, 1);
        break;
    case IR_FBLANK: {
        /* 01 if every word is erased, 00 if not, unknown if the model
         * cannot tell */
        int blank = 1, unknown = 0;
        for (size_t i = 0; i < (size_t)n_words(x->d) * x->nb; i++) {
            if (x->known[i] != 0xff) unknown = 1;
            if ((x->word[i] & x->known[i]) != (x->erased & x->known[i])) blank = 0;
        }
        bit_put(bits, 0, blank);
        bit_put(known, 0, x->blank_started && (!blank || !unknown));
        bit_put(known, 1, 1);
        x->captured_from = -2;
        break;
    }
    case IR_ISPEN: case IR_ISPENC: case IR_USERCODE: case IR_EXTEST: case IR_SAMPLE: case IR_INTEST:
        break;  /* not modelled: unknown */
    default:
        bit_put(known, 0, 1);   /* bypass: 0 */
    }
}

static void program_word(xc_model *x, long w, const uint8_t *data)
{
    uint8_t *v = x->word + (size_t)w * x->nb, *k = x->known + (size_t)w * x->nb;
    for (unsigned i = 0; i < x->nb; i++) {
        if (is_xl(x->d)) {
            /* sets the bits where the data are 1 */
            v[i] |= data[i];
            k[i] |= data[i];
        } else {
            v[i] &= data[i];
            k[i] |= (uint8_t)~data[i];
        }
    }
}

static void erase_words(xc_model *x, int area)
{
    unsigned n = n_words(x->d), main = (unsigned)x->d->family->n_rows * COLUMNS;
    for (unsigned w = 0; w < n; w++) {
        if (area >= 0 && (int)(w % words_per_block(x->d) >= main) != area) continue;
        memset(x->word + (size_t)w * x->nb, x->erased, x->nb);
        memset(x->known + (size_t)w * x->nb, 0xff, x->nb);
    }
}

static void m_update_dr(jtag_model *m, const uint8_t *bits)
{
    xc_model *x = (xc_model *)m;
    const Xc95Device *d = x->d;
    unsigned nb = x->nb, control = field(bits, 0, 2);
    uint8_t data[XC95_MAX_FBS] = {0};
    /* the data bits of ISPCONFIGURATION and ISPDATA */
    if (m_dr_length(m) >= 2 + 8ul * nb)
        for (unsigned i = 0; i < nb; i++) data[i] = (uint8_t)field(bits, 2 + 8 * i, 8);

    switch (x->ir) {
    case IR_FPGM: case IR_FVFY: {
        uint32_t a = field(bits, 2 + 8 * nb, (unsigned)config_len(x) - 2 - 8 * nb);
        long w = address_word(d, a);
        if (!x->isp) return;
        x->address = a;
        if (x->ir == IR_FVFY) {
            read_word(x, w);
            return;
        }
        if (is_xl(d)) {
            if (control == 0) return;               /* the status */
            if (w < 0) {
                jtag_model_note(m, "FPGM of the address %04x, which holds no word", a);
                return;
            }
            if (x->buffer_row >= 0 && x->buffer_row != w / COLUMNS)
                jtag_model_note(m, "FPGM of row %ld while row %ld is loaded", w / COLUMNS, x->buffer_row);
            x->buffer_row = w / COLUMNS;
            memcpy(x->buffer[w % COLUMNS], data, nb);
            x->buffer_loaded[w % COLUMNS] = 1;
            if (control == 3) {
                for (int c = 0; c < COLUMNS; c++)
                    if (x->buffer_loaded[c]) program_word(x, x->buffer_row * COLUMNS + c, x->buffer[c]);
                memset(x->buffer_loaded, 0, sizeof(x->buffer_loaded));
                x->buffer_row = -1;
                op_start(x, "program", XL_PROGRAM * 1e-6);
            }
            return;
        }
        if (control != 2) return;
        if (w < 0) {
            jtag_model_note(m, "FPGM of the address %05x, which holds no word", a);
            return;
        }
        program_word(x, w, data);
        /* the same word again reads the status of its program (at the
         * end of the words) */
        if (w != x->polled) {
            op_start(x, "program", (double)x5_program_time(d) * 1e-6);
            x->op_what = w;
        }
        x->polled = NONE;
        return;
    }
    case IR_FVFYI:
        if (!x->isp) return;
        /* the next word */
        if (x->data_from >= 0 && x->data_from + 1 < (long)n_words(d)) read_word(x, x->data_from + 1);
        else read_word(x, -1);
        return;
    case IR_FBULK: {
        if (!x->isp) return;
        if (is_xl(d)) {
            if (control == 3) {
                erase_words(x, -1);
                op_start(x, "erase", XL_ERASE * 1e-6);
            }
            return;
        }
        int area = (int)(field(bits, 10, 17) >> 12 & 1);
        /* the shift that reads the status of an erase repeats its
         * command; it does not erase again */
        if (control == 2 && -1 - area != x->polled) {
            erase_words(x, area);
            op_start(x, "erase", X5_ERASE * 1e-6);
            x->op_what = -1 - area;
        }
        x->polled = NONE;
        return;
    }
    case IR_FBLANK:
        if (!x->isp || !is_xl(d)) return;
        if (control == 3) {
            x->blank_started = 1;
            op_start(x, "blank check", XL_BLANK * 1e-6);
        }
        return;
    default:
        return;
    }
}

static void m_idle(jtag_model *m, double seconds)
{
    xc_model *x = (xc_model *)m;
    if (!x->op) return;
    x->waited = seconds < 0 ? 1e9 : x->waited + seconds;
}

static void m_learn(jtag_model *m, const uint8_t *expected, const uint8_t *mask, const uint8_t *known)
{
    xc_model *x = (xc_model *)m;
    if (x->captured_from == -2) {
        /* a blank check that passes: every word erased */
        if (bit_get(mask, 0) && bit_get(expected, 0) && !bit_get(known, 0))
            for (size_t i = 0; i < (size_t)n_words(x->d) * x->nb; i++) {
                x->word[i] = (uint8_t)((x->word[i] & x->known[i]) | (x->erased & ~x->known[i]));
                x->known[i] = 0xff;
            }
        return;
    }
    if (x->captured_from < 0) return;
    uint8_t *v = x->word + (size_t)x->captured_from * x->nb;
    uint8_t *k = x->known + (size_t)x->captured_from * x->nb;
    for (unsigned i = 0; i < x->nb * 8; i++)
        if (bit_get(mask, 2 + i) && !bit_get(known, 2 + i)) {
            if (bit_get(expected, 2 + i)) v[i / 8] |= (uint8_t)(1u << i % 8);
            else v[i / 8] &= (uint8_t)~(1u << i % 8);
            k[i / 8] |= (uint8_t)(1u << i % 8);
        }
}

static jtag_model *xc95_model_new(const j2s_target *t)
{
    xc_model *x = j2s_alloc(sizeof(*x));
    const Xc95Device *d = dev_of(t);
    x->m.ir_len = IR_LEN;
    x->m.reset = m_reset;
    x->m.capture_ir = m_capture_ir;
    x->m.update_ir = m_update_ir;
    x->m.dr_length = m_dr_length;
    x->m.capture_dr = m_capture_dr;
    x->m.update_dr = m_update_dr;
    x->m.idle = m_idle;
    x->m.learn = m_learn;
    x->t = t;
    x->d = d;
    x->nb = word_bytes(d);
    x->erased = is_xl(d) ? 0x00 : 0xff;
    x->word = j2s_alloc((size_t)n_words(d) * x->nb);       /* contents unknown */
    x->known = j2s_alloc((size_t)n_words(d) * x->nb);
    x->buffer_row = -1;
    x->data_from = x->captured_from = -1;
    x->op_what = x->polled = NONE;
    x->ir = IR_IDCODE;
    return &x->m;
}

static void xc95_model_fuses(jtag_model *m, uint8_t *fuses, unsigned long *unknown)
{
    xc_model *x = (xc_model *)m;
    const Xc95Device *d = x->d;
    *unknown = 0;
    memset(fuses, 0, x->t->nfuses);
    for (unsigned w = 0; w < n_words(d); w++)
        for (unsigned fb = 0; fb < x->nb; fb++)
            for (int b = 0; b < 8; b++) {
                long f = word_fuse(d, w, fb, b);
                size_t i = (size_t)w * x->nb + fb;
                if (f < 0) continue;
                if (!(x->known[i] >> b & 1)) {
                    fuses[f] = x->erased & 1;
                    ++*unknown;
                } else {
                    fuses[f] = (uint8_t)(x->word[i] >> b & 1);
                }
            }
}

static void xc95_model_free(jtag_model *m)
{
    xc_model *x = (xc_model *)m;
    if (!m) return;
    op_check(x);
    free(x->word);
    free(x->known);
    free(x);
}

const j2s_family xc95_family = {
    "XC9500", xc95_generate, xc95_model_new, xc95_model_fuses, xc95_model_free, xc95_protect,
    NULL, 1, 0,
};

/* For the unit test: the fuse of bit b of the byte of block fb of the
 * word at an address, -1 if there is none. */
long xc95_address_fuse(const j2s_target *t, uint32_t address, unsigned fb, int b)
{
    long w = address_word(dev_of(t), address);
    return w < 0 ? -1 : word_fuse(dev_of(t), (unsigned)w, fb, b);
}
