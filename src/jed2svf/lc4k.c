/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * lc4k.c - in-system programming of the ispMACH 4000 CPLDs (LC4032 to
 * LC4512 in the V, B, C, ZC and ZE versions, and the LA parts).
 *
 * The devices have an 8-bit instruction register:
 *
 *   16 IDCODE        32 bits             17 USERCODE      32 bits
 *   1c SAMPLE/PRELOAD the boundary scan register
 *   15 ISC_ENABLE    enters programming mode (wait 20 ms)
 *   1e ISC_DISABLE   leaves it; the device loads its fuses (200 ms)
 *   03 ISC_ERASE     erases the device (200 ms), 14 ISC_DISCHARGE after it
 *   21 ISC_ADDRESS_INIT  the address register to the first row
 *   01 ISC_ADDRESS_SHIFT the address register: one bit per row, the
 *                    first row in the last bit
 *   27 ISC_PROGRAM   programs the data register into the addressed row in
 *                    Run-Test/Idle (13 ms)
 *   2a ISC_READ      reads the addressed row into the data register in
 *                    Run-Test/Idle (1 ms)
 *                    Both count the address on: a shift of the data
 *                    register after a program or read moves it to the
 *                    next row.  07 and 0a do the same without counting.
 *   1a ISC_PROGRAM_USERCODE  programs the USERCODE (13 ms)
 *   09 ISC_PROGRAM_SECURITY  the read protection (50 ms)
 *   2f ISC_PROGRAM_DONE      the DONE bit (50 ms); 24 ISC_ERASE_DONE
 *   ff BYPASS
 * The instruction register captures 00011d01, d the DONE bit.
 *
 * The fuse array is the fuse map's: rows x columns, a row shifted at a
 * time with column 0 first.  An erased fuse reads 1; programming clears
 * the fuses whose data bit is 0.
 *
 * A file checks the IDCODE, loads the boundary scan register with zeros
 * (the pins hold it while the device is programmed), enters programming
 * mode, erases, programs the rows one after the other, reads them back,
 * programs and reads the USERCODE (the U field of the map), sets the read
 * protection if asked, programs the DONE bit twice, leaves programming
 * mode and checks the DONE bit in the instruction register.
 */
#include "target.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "../lc4k/lc4k_dev.h"

enum {
    IR_LEN = 8,
    IR_EXTEST = 0x00, IR_ADDRESS_SHIFT = 0x01, IR_DATA_SHIFT = 0x02, IR_ERASE = 0x03,
    IR_PROGRAM_HERE = 0x07, IR_PROGRAM_SECURITY = 0x09, IR_READ_HERE = 0x0a,
    IR_DISCHARGE = 0x14, IR_ENABLE = 0x15, IR_IDCODE = 0x16, IR_USERCODE = 0x17,
    IR_PROGRAM_USERCODE = 0x1a, IR_SAMPLE = 0x1c, IR_DISABLE = 0x1e,
    IR_ADDRESS_INIT = 0x21, IR_ERASE_DONE = 0x24, IR_PROGRAM = 0x27, IR_READ = 0x2a,
    IR_PROGRAM_DONE = 0x2f, IR_NOOP = 0x30, IR_BYPASS = 0xff,
    IR_CAPTURE = 0x19, IR_CAPTURE_DONE = 0x04
};

/* the waits the files give (each with a few clocks of TCK) */
#define W_ENABLE 20e-3
#define W_ERASE 200e-3
#define W_DISCHARGE 200e-3
#define W_PROGRAM 13e-3
#define W_READ 1e-3
#define W_SECURITY 50e-3
#define W_DONE 50e-3
#define W_DISABLE 200e-3
#define W_BYPASS 10e-3
/* the shortest erase and discharge the model accepts */
#define T_ERASE 100e-3
#define T_DISCHARGE 10e-3

static const Lc4kDevice *dev_of(const j2s_target *t)
{
    return (const Lc4kDevice *)t->dev;
}

/* the length of the boundary scan register */
static unsigned long bsr_length(const Lc4kDie *die)
{
    switch (lc4k_n_fuses(die)) {
    case 17200: case 33440: return 68;      /* LC4032, LC4064 with 32 I/O cells */
    case 35600: return 138;
    case 74000: return 196;
    case 151240: return 260;
    case 162400: return 324;                /* LC4256 with 160 I/O cells */
    case 248520: return 388;
    default: return 516;                    /* LC4512 */
    }
}

/* ------------------------------------------------------------------ */
/* Devices                                                             */
/* ------------------------------------------------------------------ */

static void fill(j2s_target *t, const Lc4kDevice *d, const Lc4kPackage *p)
{
    memset(t, 0, sizeof(*t));
    t->family = &lc4k_family;
    snprintf(t->name, sizeof(t->name), "%s", d->name);
    lc4k_part_name(d, p, t->part, sizeof(t->part));
    t->nfuses = (unsigned long)lc4k_n_fuses(d->die);
    t->idcode = d->idcode;
    t->idmask = d->idmask;
    t->ir_len = IR_LEN;
    t->ir_idcode = IR_IDCODE;
    t->xsvf_repeat = 0;     /* a read cannot be repeated */
    t->dev = d;
    t->package = p;
    t->pins = p ? (unsigned)p->n_pins : 0;
}

/* A part named without its package whose dies all program alike (the
 * LC4512V with 128 or 208 I/O cells), or of which only one die has
 * nfuses fuses (the LC4064V, B and C) */
static const Lc4kDevice *by_part_name(const char *name, unsigned long nfuses)
{
    const Lc4kDevice *found = NULL;
    for (int i = 0; i < lc4k_n_devices; i++) {
        const Lc4kDevice *d = &lc4k_devices[i];
        if (strcasecmp(name, d->name)) continue;
        if (nfuses && (unsigned long)lc4k_n_fuses(d->die) != nfuses) continue;
        if (found && (found->idcode != d->idcode || lc4k_n_fuses(found->die) != lc4k_n_fuses(d->die)))
            return NULL;
        if (!found) found = d;
    }
    return found;
}

int lc4k_by_name(const char *name, unsigned long nfuses, j2s_target *t)
{
    const Lc4kPackage *p = NULL;
    const Lc4kDevice *d = lc4k_device_by_name(name, nfuses, &p);
    if (!d) {
        d = by_part_name(name, nfuses);
        p = NULL;
    }
    if (!d) return 0;
    fill(t, d, p);
    return 1;
}

int lc4k_by_map(unsigned long nfuses, unsigned pins, const char *design, char *const *fields,
                size_t nfields, j2s_target *t)
{
    const Lc4kPackage *p;
    const Lc4kDevice *d = lc4k_device_for_map(nfuses, pins, NULL, design, fields, nfields, &p);
    if (!d) return 0;
    fill(t, d, p);
    return 1;
}

int lc4k_by_idcode(uint32_t idcode, uint32_t mask, j2s_target *t)
{
    (void)mask;
    /* the revision (top 4 bits) aside, an IDCODE names one die; a part
     * whose revision matches too comes first (the ZC parts have the
     * IDCODE of the C parts with another revision) */
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < lc4k_n_devices; i++) {
            const Lc4kDevice *d = &lc4k_devices[i];
            uint32_t care = pass ? 0x0fffffff : 0xffffffff;
            if ((d->idcode & care) == (idcode & care)) {
                fill(t, d, NULL);
                return 1;
            }
        }
    return 0;
}

void lc4k_list(FILE *fp)
{
    for (int i = 0; i < lc4k_n_devices; i++) {
        int seen = 0;
        for (int k = 0; k < i; k++) seen |= !strcmp(lc4k_devices[k].name, lc4k_devices[i].name);
        if (!seen) fprintf(fp, " %s", lc4k_devices[i].name);
    }
}

/* The read protection is not a fuse of the map. */
static void lc4k_protect(const j2s_target *t, uint8_t *fuses)
{
    (void)t;
    (void)fuses;
}

/* ------------------------------------------------------------------ */
/* Programming files                                                   */
/* ------------------------------------------------------------------ */

typedef struct {
    jtag_sink *s;
    int ok;
} gen;

static void note(gen *g, const char *text)
{
    if (g->ok) g->ok = jtag_comment(g->s, text);
}

static void sir(gen *g, uint32_t ir)
{
    if (g->ok) g->ok = jtag_sir(g->s, IR_LEN, ir);
}

static void sdr32(gen *g, uint32_t tdi, int check, uint32_t tdo, uint32_t mask)
{
    if (g->ok) g->ok = jtag_sdr32(g->s, 32, tdi, check, tdo, mask);
}

static void sdr(gen *g, unsigned long len, const uint8_t *tdi, const uint8_t *tdo, const uint8_t *mask)
{
    if (g->ok) g->ok = jtag_sdr(g->s, len, tdi, tdo, mask);
}

static void idle_wait(gen *g, unsigned long clocks, double seconds)
{
    if (g->ok) g->ok = jtag_runtest(g->s, clocks, seconds);
}

/* the fuses of a row, column 0 in bit 0 */
static void row_bits(const Lc4kDie *die, const uint8_t *fuses, int row, uint8_t *out)
{
    memset(out, 0, bit_bytes((size_t)die->cols));
    for (int c = 0; c < die->cols; c++) bit_put(out, (size_t)c, fuses[lc4k_fuse(die, row, c)] != 0);
}

/* read every row and compare it with the map (NULL: erased) */
static void read_rows(gen *g, const Lc4kDie *die, const uint8_t *fuses)
{
    size_t nb = bit_bytes((size_t)die->cols);
    uint8_t *zero = j2s_alloc(nb), *ones = j2s_alloc(nb), *row = j2s_alloc(nb);
    uint8_t *address = j2s_alloc(bit_bytes((size_t)die->rows));
    memset(ones, 0xff, nb);
    bit_put(address, (size_t)die->rows - 1, 1);       /* the first row */
    sir(g, IR_ADDRESS_SHIFT);
    sdr(g, (unsigned long)die->rows, address, NULL, NULL);
    sir(g, IR_READ);
    for (int r = 0; r < die->rows; r++) {
        if (fuses) row_bits(die, fuses, r, row);
        else memset(row, 0xff, nb);
        idle_wait(g, 3, W_READ);
        /* zeros in: a player that shifts a failed comparison again
         * cannot read the expected value back */
        sdr(g, (unsigned long)die->cols, zero, row, ones);
    }
    free(zero);
    free(ones);
    free(row);
    free(address);
}

static int lc4k_generate(const j2s_target *t, const uint8_t *fuses, const j2s_options *o, jtag_sink *s)
{
    const Lc4kDie *die = dev_of(t)->die;
    gen g = {s, 1};
    char text[256];
    static const char *const modes[] = {"program", "verify", "erase", "blank check"};
    int program = o->mode == J2S_PROGRAM;
    int verify = o->mode == J2S_VERIFY || (program && o->verify);

    if (o->protect && o->mode == J2S_VERIFY) {
        j2s_error("a read-protected %s reads back nothing to verify; leave out --protect "
                  "(or the G1 field)", t->name);
        return 0;
    }
    if (program)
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
    /* the end states keep the device out of Run-Test/Idle, where it
     * would act on the instruction, until a wait */
    if (g.ok) g.ok = jtag_trst_cmd(s, TRST_OFF) && jtag_end_states(s, JS_IRPAUSE, JS_DRPAUSE) &&
                     jtag_state(s, JS_RESET) && jtag_state(s, JS_IDLE) && jtag_frequency(s, 1e6);

    note(&g, "Check the IDCODE");
    sir(&g, IR_IDCODE);
    sdr32(&g, 0xffffffff, 1, t->idcode, t->idmask);

    note(&g, "The pins hold the boundary scan register while the device is programmed: zeros");
    {
        unsigned long n = bsr_length(die);
        uint8_t *zero = j2s_alloc(bit_bytes(n));
        sir(&g, IR_SAMPLE);
        sdr(&g, n, zero, NULL, NULL);
        free(zero);
    }

    note(&g, "Enter programming mode");
    sir(&g, IR_ENABLE);
    idle_wait(&g, 3, W_ENABLE);
    if (o->mode == J2S_ERASE || (program && o->erase)) {
        note(&g, "Erase");
        sir(&g, IR_ERASE);
        idle_wait(&g, 3, W_ERASE);
        sir(&g, IR_DISCHARGE);
        idle_wait(&g, 3, W_DISCHARGE);
    }
    if (program) {
        uint8_t *row = j2s_alloc(bit_bytes((size_t)die->cols));
        note(&g, "Program the rows; the address counts on by itself");
        sir(&g, IR_ADDRESS_INIT);
        /* through Update-IR: from Pause-IR the next instruction shift
         * would go straight back to Shift-IR */
        if (g.ok) g.ok = jtag_state(s, JS_IDLE);
        sir(&g, IR_PROGRAM);
        for (int r = 0; r < die->rows; r++) {
            row_bits(die, fuses, r, row);
            sdr(&g, (unsigned long)die->cols, row, NULL, NULL);
            idle_wait(&g, 3, W_PROGRAM);
        }
        free(row);
    }
    if (verify) {
        note(&g, "Verify");
        read_rows(&g, die, fuses);
    }
    if (o->mode == J2S_BLANK) {
        note(&g, "Check that every row is erased");
        read_rows(&g, die, NULL);
    }
    if (program && o->has_usercode) {
        snprintf(text, sizeof(text), "Program the USERCODE %08X", (unsigned)o->usercode);
        note(&g, text);
        sir(&g, IR_PROGRAM_USERCODE);
        sdr32(&g, o->usercode, 0, 0, 0);
        idle_wait(&g, 3, W_PROGRAM);
    }
    if ((verify && o->has_usercode) || o->mode == J2S_BLANK) {
        note(&g, "Check the USERCODE");
        sir(&g, IR_USERCODE);
        sdr32(&g, 0xffffffff, 1, o->mode == J2S_BLANK ? 0xffffffff : o->usercode, 0xffffffff);
    }
    if (program && o->protect) {
        note(&g, "Read protection");
        sir(&g, IR_PROGRAM_SECURITY);
        idle_wait(&g, 3, W_SECURITY);
    }
    if (program) {
        note(&g, "Program the DONE bit (twice)");
        sir(&g, IR_PROGRAM_DONE);
        idle_wait(&g, 5, W_DONE);
        sir(&g, IR_PROGRAM_DONE);
        idle_wait(&g, 5, W_DONE);
    }
    note(&g, "Leave programming mode");
    sir(&g, IR_DISABLE);
    idle_wait(&g, 5, W_DISABLE);
    if (program || o->mode == J2S_VERIFY) {
        note(&g, "Check the DONE bit in the instruction register");
        sir(&g, IR_BYPASS);
        idle_wait(&g, 32, W_BYPASS);
        if (g.ok) g.ok = jtag_sir_check(s, IR_LEN, IR_IDCODE, IR_CAPTURE | IR_CAPTURE_DONE, 0xff);
    }
    if (g.ok) g.ok = jtag_state(s, JS_IDLE);
    return g.ok;
}

/* ------------------------------------------------------------------ */
/* Model                                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    jtag_model m;
    const j2s_target *t;
    const Lc4kDevice *d;
    const Lc4kDie *die;
    uint8_t *val, *known;       /* rows * cols fuses */
    uint32_t ir;
    int isc;
    long addr;                  /* the addressed row; -1: none */
    int stepped;                /* a program or read at addr since it was set */
    /* the data register of ISC_PROGRAM and ISC_READ */
    uint8_t *pdata, *pknown;
    int pfresh;                 /* shifted in since the last program */
    int read_done;              /* the row was read since the last shift */
    long prow;                  /* the row a read put into it, -1: none */
    long captured_row;          /* the row captured last, for learn */
    int captured_uc;
    /* the USERCODE, the value shifted for ISC_PROGRAM_USERCODE */
    uint32_t uc, uc_known, ucdata;
    int uc_fresh;
    int security;
    int done;                   /* -1: unknown */
    /* the operation in progress */
    const char *op;
    char op_text[48];
    unsigned long op_where;
    double need, waited;
} lc_model;

/* 0 if the operation in progress had too little time */
static int op_check(lc_model *x)
{
    int ok = 1;
    if (!x->op) return 1;
    if (x->waited < x->need) {
        jtag_model_note(&x->m, "the %s started at %lu had %.3g ms; it needs %.3g ms", x->op, x->op_where,
                        x->waited * 1e3, x->need * 1e3);
        ok = 0;
    }
    x->op = NULL;
    return ok;
}

static void op_start(lc_model *x, const char *op, double need)
{
    op_check(x);
    snprintf(x->op_text, sizeof(x->op_text), "%s", op);
    x->op = x->op_text;
    x->op_where = x->m.where;
    x->need = need;
    x->waited = 0;
}

static int is_program(uint32_t ir) { return ir == IR_PROGRAM || ir == IR_PROGRAM_HERE; }
static int is_read(uint32_t ir) { return ir == IR_READ || ir == IR_READ_HERE; }

static const char *isc_name(uint32_t ir)
{
    switch (ir) {
    case IR_ADDRESS_SHIFT: return "ISC_ADDRESS_SHIFT";
    case IR_DATA_SHIFT: return "ISC_DATA_SHIFT";
    case IR_ERASE: return "ISC_ERASE";
    case IR_PROGRAM_HERE: case IR_PROGRAM: return "ISC_PROGRAM";
    case IR_PROGRAM_SECURITY: return "ISC_PROGRAM_SECURITY";
    case IR_READ_HERE: case IR_READ: return "ISC_READ";
    case IR_DISCHARGE: return "ISC_DISCHARGE";
    case IR_PROGRAM_USERCODE: return "ISC_PROGRAM_USERCODE";
    case IR_ADDRESS_INIT: return "ISC_ADDRESS_INIT";
    case IR_ERASE_DONE: return "ISC_ERASE_DONE";
    case IR_PROGRAM_DONE: return "ISC_PROGRAM_DONE";
    default: return NULL;
    }
}

static void m_reset(jtag_model *m)
{
    lc_model *x = (lc_model *)m;
    x->ir = IR_IDCODE;
}

static void m_capture_ir(jtag_model *m, uint8_t *bits, uint8_t *known)
{
    lc_model *x = (lc_model *)m;
    bits[0] = (uint8_t)(IR_CAPTURE | (x->done > 0 ? IR_CAPTURE_DONE : 0));
    known[0] = (uint8_t)(x->done < 0 ? 0xff & ~IR_CAPTURE_DONE : 0xff);
}

static void erase(lc_model *x)
{
    size_t n = (size_t)lc4k_n_fuses(x->die);
    memset(x->val, 1, n);
    memset(x->known, 1, n);
    x->uc = 0xffffffff;
    x->uc_known = 0xffffffff;
    x->security = 0;
    x->done = 0;
}

static void m_update_ir(jtag_model *m, const uint8_t *bits)
{
    lc_model *x = (lc_model *)m;
    const char *name;
    op_check(x);
    x->ir = bits[0];
    x->read_done = 0;
    name = isc_name(x->ir);
    if (name && !x->isc) {
        jtag_model_note(m, "%s outside programming mode", name);
        return;
    }
    switch (x->ir) {
    case IR_ENABLE:
        x->isc = 1;
        op_start(x, "ISC_ENABLE", W_ENABLE);
        break;
    case IR_DISABLE:
        if (x->isc) op_start(x, "ISC_DISABLE", W_DISABLE);
        x->isc = 0;
        break;
    case IR_ERASE:
        erase(x);
        op_start(x, "erase", T_ERASE);
        break;
    case IR_DISCHARGE:
        op_start(x, "ISC_DISCHARGE", T_DISCHARGE);
        break;
    case IR_ADDRESS_INIT:
        x->addr = 0;
        x->stepped = 0;
        break;
    case IR_PROGRAM_SECURITY:
        x->security = 1;
        op_start(x, "read protection", W_SECURITY);
        break;
    case IR_PROGRAM_DONE:
        x->done = 1;
        op_start(x, "ISC_PROGRAM_DONE", W_DONE);
        break;
    case IR_ERASE_DONE:
        x->done = 0;
        op_start(x, "ISC_ERASE_DONE", W_DONE);
        break;
    default:
        break;
    }
}

static unsigned long m_dr_length(jtag_model *m)
{
    lc_model *x = (lc_model *)m;
    switch (x->ir) {
    case IR_IDCODE: case IR_USERCODE: case IR_PROGRAM_USERCODE: return 32;
    case IR_ADDRESS_SHIFT: return (unsigned long)x->die->rows;
    case IR_DATA_SHIFT: case IR_PROGRAM: case IR_PROGRAM_HERE: case IR_READ: case IR_READ_HERE:
        return (unsigned long)x->die->cols;
    case IR_SAMPLE: case IR_EXTEST: return bsr_length(x->die);
    default: return 1;
    }
}

static void m_capture_dr(jtag_model *m, uint8_t *bits, uint8_t *known)
{
    lc_model *x = (lc_model *)m;
    int read_ok = op_check(x);
    x->captured_row = -1;
    x->captured_uc = 0;
    switch (x->ir) {
    case IR_IDCODE:
        for (int i = 0; i < 32; i++) {
            bit_put(bits, (size_t)i, (int)(x->d->idcode >> i & 1));
            bit_put(known, (size_t)i, (int)(x->d->idmask >> i & 1));
        }
        break;
    case IR_USERCODE:
        for (int i = 0; i < 32; i++) {
            bit_put(bits, (size_t)i, (int)(x->uc >> i & 1));
            bit_put(known, (size_t)i, (int)(x->uc_known >> i & 1));
        }
        x->captured_uc = 1;
        break;
    case IR_READ: case IR_READ_HERE: case IR_PROGRAM: case IR_PROGRAM_HERE:
        if (!read_ok && x->prow >= 0) {
            /* a read cut short gives nothing */
            memset(x->pknown, 0, bit_bytes((size_t)x->die->cols));
            x->prow = -1;
        }
        memcpy(bits, x->pdata, bit_bytes((size_t)x->die->cols));
        memcpy(known, x->pknown, bit_bytes((size_t)x->die->cols));
        if (is_read(x->ir)) x->captured_row = x->prow;
        break;
    case IR_ADDRESS_SHIFT: case IR_DATA_SHIFT: case IR_PROGRAM_USERCODE: case IR_SAMPLE: case IR_EXTEST:
        break;  /* not modelled: unknown */
    default:
        bit_put(known, 0, 1);   /* bypass: 0 */
    }
}

static void m_update_dr(jtag_model *m, const uint8_t *bits)
{
    lc_model *x = (lc_model *)m;
    int rows = x->die->rows, cols = x->die->cols;
    if (!x->isc && isc_name(x->ir)) return;
    x->read_done = 0;
    switch (x->ir) {
    case IR_ADDRESS_SHIFT: {
        long one = -1;
        int n = 0;
        for (int i = 0; i < rows; i++)
            if (bit_get(bits, (size_t)i)) {
                one = i;
                n++;
            }
        x->addr = n == 1 ? rows - 1 - one : -1;
        x->stepped = 0;
        if (n != 1) jtag_model_note(m, "ISC_ADDRESS_SHIFT with %d address bits set", n);
        break;
    }
    case IR_PROGRAM: case IR_READ: case IR_PROGRAM_HERE: case IR_READ_HERE:
        if (x->stepped && (x->ir == IR_PROGRAM || x->ir == IR_READ) && x->addr >= 0) x->addr++;
        x->stepped = 0;
        memcpy(x->pdata, bits, bit_bytes((size_t)cols));
        memset(x->pknown, 0xff, bit_bytes((size_t)cols));
        x->pfresh = 1;
        x->prow = -1;
        break;
    case IR_PROGRAM_USERCODE:
        x->ucdata = 0;
        for (int i = 0; i < 32; i++) x->ucdata |= (uint32_t)bit_get(bits, (size_t)i) << i;
        x->uc_fresh = 1;
        break;
    default:
        break;
    }
}

static int addressed(lc_model *x, const char *what)
{
    if (x->addr >= 0 && x->addr < x->die->rows) return 1;
    if (x->addr < 0) jtag_model_note(&x->m, "%s without an address", what);
    else jtag_model_note(&x->m, "%s past the last row", what);
    return 0;
}

/* ISC_PROGRAM: clears the fuses whose data bit is 0 */
static void program_row(lc_model *x)
{
    int cols = x->die->cols;
    char text[48];
    x->pfresh = 0;
    x->stepped = 1;
    if (!addressed(x, "ISC_PROGRAM")) return;
    for (int c = 0; c < cols; c++) {
        size_t f = (size_t)lc4k_fuse(x->die, (int)x->addr, c);
        if (!bit_get(x->pknown, (size_t)c)) {
            if (!(x->known[f] && !x->val[f])) x->known[f] = 0;
        } else if (!bit_get(x->pdata, (size_t)c)) {
            x->val[f] = 0;
            x->known[f] = 1;
        }
    }
    snprintf(text, sizeof(text), "program of row %ld", x->addr);
    op_start(x, text, W_PROGRAM);
}

/* ISC_READ: the addressed row into the data register */
static void read_row(lc_model *x)
{
    int cols = x->die->cols;
    x->read_done = 1;
    x->stepped = 1;
    x->pfresh = 0;
    x->prow = -1;
    memset(x->pknown, 0, bit_bytes((size_t)cols));
    if (!addressed(x, "ISC_READ")) return;
    if (!x->security) {
        for (int c = 0; c < cols; c++) {
            size_t f = (size_t)lc4k_fuse(x->die, (int)x->addr, c);
            bit_put(x->pdata, (size_t)c, x->val[f]);
            bit_put(x->pknown, (size_t)c, x->known[f]);
        }
        x->prow = x->addr;
    }
    op_start(x, "read", W_READ);
}

static void m_idle(jtag_model *m, double seconds)
{
    lc_model *x = (lc_model *)m;
    if (seconds < 0) seconds = 1e9;
    if (x->isc) {
        if (is_program(x->ir) && x->pfresh) program_row(x);
        else if (is_read(x->ir) && !x->read_done) read_row(x);
        else if (x->ir == IR_PROGRAM_USERCODE && x->uc_fresh) {
            x->uc &= x->ucdata;
            x->uc_known |= ~x->ucdata;
            x->uc_fresh = 0;
            op_start(x, "USERCODE program", W_PROGRAM);
        }
    }
    if (x->op) x->waited += seconds;
}

static void m_learn(jtag_model *m, const uint8_t *expected, const uint8_t *mask, const uint8_t *known)
{
    lc_model *x = (lc_model *)m;
    if (x->captured_row >= 0) {
        for (int c = 0; c < x->die->cols; c++)
            if (bit_get(mask, (size_t)c) && !bit_get(known, (size_t)c)) {
                size_t f = (size_t)lc4k_fuse(x->die, (int)x->captured_row, c);
                x->val[f] = (uint8_t)bit_get(expected, (size_t)c);
                x->known[f] = 1;
            }
    }
    if (x->captured_uc)
        for (int i = 0; i < 32; i++)
            if (bit_get(mask, (size_t)i) && !bit_get(known, (size_t)i)) {
                uint32_t b = 1u << i;
                x->uc = bit_get(expected, (size_t)i) ? x->uc | b : x->uc & ~b;
                x->uc_known |= b;
            }
}

static jtag_model *lc4k_model_new(const j2s_target *t)
{
    lc_model *x = j2s_alloc(sizeof(*x));
    const Lc4kDevice *d = dev_of(t);
    size_t n = (size_t)lc4k_n_fuses(d->die);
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
    x->die = d->die;
    x->val = j2s_alloc(n);          /* contents unknown */
    x->known = j2s_alloc(n);
    x->pdata = j2s_alloc(bit_bytes((size_t)d->die->cols));
    x->pknown = j2s_alloc(bit_bytes((size_t)d->die->cols));
    x->addr = x->prow = x->captured_row = -1;
    x->done = -1;
    x->ir = IR_IDCODE;
    return &x->m;
}

static void lc4k_model_fuses(jtag_model *m, uint8_t *fuses, unsigned long *unknown)
{
    lc_model *x = (lc_model *)m;
    size_t n = (size_t)lc4k_n_fuses(x->die);
    *unknown = 0;
    for (size_t f = 0; f < n; f++) {
        if (x->known[f]) {
            fuses[f] = x->val[f];
        } else {
            fuses[f] = 1;
            ++*unknown;
        }
    }
}

static void lc4k_model_info(jtag_model *m, j2s_model_info *info)
{
    lc_model *x = (lc_model *)m;
    info->usercode_known = x->uc_known == 0xffffffff;
    info->usercode = x->uc;
    info->protect = x->security;
}

static void lc4k_model_free(jtag_model *m)
{
    lc_model *x = (lc_model *)m;
    if (!m) return;
    op_check(x);
    free(x->val);
    free(x->known);
    free(x->pdata);
    free(x->pknown);
    free(x);
}

const j2s_family lc4k_family = {
    "ispMACH 4000", lc4k_generate, lc4k_model_new, lc4k_model_fuses, lc4k_model_free, lc4k_protect,
    lc4k_model_info, 1, 1,
};
