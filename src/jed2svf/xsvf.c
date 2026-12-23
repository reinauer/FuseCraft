/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xsvf.c - writing and reading XSVF, the compact binary form of SVF that
 * small JTAG players (microcontrollers) run.
 *
 * An XSVF file is a sequence of one-byte instructions with operands; bit
 * vectors are stored as whole bytes, most significant byte first.  The
 * instructions used here:
 *
 *   00 XCOMPLETE                end of the file
 *   01 XTDOMASK  v              mask of the TDO comparisons that follow
 *   02 XSIR      n v            shift n (1-255) instruction bits
 *   03 XSDR      v              shift data, compare TDO with the last
 *                               expected value under the mask
 *   04 XRUNTEST  t32            wait t microseconds in Run-Test/Idle after
 *                               every following shift
 *   07 XREPEAT   n8             retries of a failed TDO comparison
 *   08 XSDRSIZE  n32            length of the data shifts that follow
 *   09 XSDRTDO   v e            shift v, compare TDO with e under the mask
 *   0C-0E XSDRB/C/E v           a data shift in parts: begin, continue, end
 *   0F-11 XSDRTDOB/C/E v e      the same with a TDO comparison
 *   12 XSTATE    s8             go to TAP state s (numbered as jtag.h)
 *   13 XENDIR    s8             0: end instruction shifts in Run-Test/Idle,
 *                               1: in Pause-IR
 *   14 XENDDR    s8             the same for data shifts (1: Pause-DR)
 *   15 XSIR2     n16 v          an instruction of more than 255 bits
 *   16 XCOMMENT  text 00
 *   17 XWAIT     s8 e8 t32      go to s, wait t microseconds, go to e
 *
 * The writer takes the commands of an SVF file: a RUNTEST in Run-Test/Idle
 * that follows a shift becomes the XRUNTEST before it, a RUNTEST in
 * Pause-DR or Pause-IR an XWAIT (its clocks as microseconds at the
 * FREQUENCY, which the reference player clocks TCK for), instruction scans
 * lose their TDO check (XSIR has none) and comments are left out.  The reader turns the
 * file back into SVF commands for a sink.
 */
#include "jtag.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    XCOMPLETE = 0x00, XTDOMASK = 0x01, XSIR = 0x02, XSDR = 0x03, XRUNTEST = 0x04,
    XREPEAT = 0x07, XSDRSIZE = 0x08, XSDRTDO = 0x09, XSETSDRMASKS = 0x0a, XSDRINC = 0x0b,
    XSDRB = 0x0c, XSDRC = 0x0d, XSDRE = 0x0e, XSDRTDOB = 0x0f, XSDRTDOC = 0x10, XSDRTDOE = 0x11,
    XSTATE = 0x12, XENDIR = 0x13, XENDDR = 0x14, XSIR2 = 0x15, XCOMMENT = 0x16, XWAIT = 0x17
};

/* ------------------------------------------------------------------ */
/* Writer                                                              */
/* ------------------------------------------------------------------ */

struct xsvf_writer {
    jtag_sink sink;
    FILE *fp;
    double freq;                /* from FREQUENCY; 1 MHz if none */
    unsigned long sdr_size;     /* the last XSDRSIZE, 0: none yet */
    uint8_t *mask;              /* the last XTDOMASK (sdr_size bits) */
    unsigned long runtest;      /* the last XRUNTEST */
    int started;
    int repeat;
    /* a shift waiting for the RUNTEST that may follow it */
    int pending;
    jtag_cmd shift;
    uint8_t *tdi, *tdo, *tmask;
};

static void put_u32(FILE *fp, unsigned long v)
{
    fputc((int)(v >> 24 & 0xff), fp);
    fputc((int)(v >> 16 & 0xff), fp);
    fputc((int)(v >> 8 & 0xff), fp);
    fputc((int)(v & 0xff), fp);
}

static void put_vec(FILE *fp, const uint8_t *v, unsigned long len)
{
    for (long b = (long)bit_bytes(len) - 1; b >= 0; b--) {
        unsigned byte = 0;
        for (int k = 7; k >= 0; k--) {
            unsigned long i = (unsigned long)b * 8 + (unsigned)k;
            byte = byte << 1 | (unsigned)(v && i < len && bit_get(v, i));
        }
        fputc((int)byte, fp);
    }
}

static unsigned long micros(const xsvf_writer *w, const jtag_cmd *c)
{
    double t = 0;
    if (c->run_count) t = c->run_count / (w->freq > 0 ? w->freq : 1e6);
    if (c->min_time > t) t = c->min_time;
    t = ceil(t * 1e6 - 1e-6);
    return t < 0 ? 0 : t > 4294967295.0 ? 4294967295UL : (unsigned long)t;
}

static void set_runtest(xsvf_writer *w, unsigned long us)
{
    if (us != w->runtest) {
        fputc(XRUNTEST, w->fp);
        put_u32(w->fp, us);
        w->runtest = us;
    }
}

static void start(xsvf_writer *w)
{
    if (w->started) return;
    w->started = 1;
    fputc(XREPEAT, w->fp);
    fputc(w->repeat, w->fp);
    fputc(XRUNTEST, w->fp);
    put_u32(w->fp, 0);
}

static void flush(xsvf_writer *w, unsigned long us)
{
    const jtag_cmd *c = &w->shift;
    if (!w->pending) return;
    w->pending = 0;
    set_runtest(w, us);
    if (c->kind == JC_SIR) {
        if (c->len > 255) {
            fputc(XSIR2, w->fp);
            fputc((int)(c->len >> 8 & 0xff), w->fp);
            fputc((int)(c->len & 0xff), w->fp);
        } else {
            fputc(XSIR, w->fp);
            fputc((int)c->len, w->fp);
        }
        put_vec(w->fp, c->tdi, c->len);
        return;
    }
    /* SDR: always XSDRTDO, with a zero mask where nothing is compared */
    size_t nb = bit_bytes(c->len);
    uint8_t *mask = j2s_alloc(nb);
    if (c->tdo) {
        if (c->mask) memcpy(mask, c->mask, nb);
        else memset(mask, 0xff, nb);
    }
    if (c->len % 8) mask[nb - 1] &= (uint8_t)((1u << (c->len % 8)) - 1);
    if (c->len != w->sdr_size) {
        fputc(XSDRSIZE, w->fp);
        put_u32(w->fp, c->len);
        w->sdr_size = c->len;
        free(w->mask);
        w->mask = NULL;
    }
    if (!w->mask || memcmp(w->mask, mask, nb) != 0) {
        fputc(XTDOMASK, w->fp);
        put_vec(w->fp, mask, c->len);
        free(w->mask);
        w->mask = j2s_alloc(nb);
        memcpy(w->mask, mask, nb);
    }
    fputc(XSDRTDO, w->fp);
    put_vec(w->fp, c->tdi, c->len);
    put_vec(w->fp, c->tdo, c->len);
    free(mask);
}

static int xsvf_put(jtag_sink *sink, const jtag_cmd *c)
{
    xsvf_writer *w = (xsvf_writer *)sink;
    start(w);
    if (c->kind == JC_RUNTEST) {
        unsigned long us = micros(w, c);
        int run = c->run_state >= 0 ? c->run_state : JS_IDLE;
        int end = c->end_state >= 0 ? c->end_state : run;
        if (run != JS_IDLE || end != JS_IDLE) {
            /* a wait in Pause-DR or Pause-IR: XWAIT, after the shift
             * before it has ended there (no XRUNTEST) */
            if (!jtag_state_stable(run) || !jtag_state_stable(end) || run == JS_RESET) {
                j2s_error("XSVF: RUNTEST in %s is not supported", jtag_state_name(run));
                return 0;
            }
            flush(w, 0);
            fputc(XWAIT, w->fp);
            fputc(run, w->fp);
            fputc(end, w->fp);
            put_u32(w->fp, us);
            return !ferror(w->fp);
        }
        if (w->pending) {
            flush(w, us);
        } else {
            fputc(XWAIT, w->fp);
            fputc(JS_IDLE, w->fp);
            fputc(JS_IDLE, w->fp);
            put_u32(w->fp, us);
        }
        return !ferror(w->fp);
    }
    flush(w, 0);
    switch (c->kind) {
    case JC_COMMENT:
    case JC_FREQUENCY:
        if (c->kind == JC_FREQUENCY) w->freq = c->freq;
        break;
    case JC_TRST:
        break;
    case JC_SIR: case JC_SDR: {
        size_t nb = bit_bytes(c->len);
        if (!c->len) {
            j2s_error("XSVF: a shift of no bits");
            return 0;
        }
        if (c->kind == JC_SIR && c->len > 65535) {
            j2s_error("XSVF: instruction of %lu bits", c->len);
            return 0;
        }
        free(w->tdi);
        free(w->tdo);
        free(w->tmask);
        w->shift = *c;
        w->tdi = j2s_alloc(nb);
        memcpy(w->tdi, c->tdi, nb);
        w->shift.tdi = w->tdi;
        w->tdo = w->tmask = NULL;
        if (c->tdo && c->kind == JC_SDR) {
            w->tdo = j2s_alloc(nb);
            memcpy(w->tdo, c->tdo, nb);
            if (c->mask) {
                w->tmask = j2s_alloc(nb);
                memcpy(w->tmask, c->mask, nb);
            }
        }
        w->shift.tdo = w->tdo;
        w->shift.mask = w->tmask;
        w->shift.smask = NULL;
        w->pending = 1;
        break;
    }
    case JC_HIR: case JC_TIR: case JC_HDR: case JC_TDR:
        if (c->len) {
            j2s_error("XSVF: header and trailer bits (other devices in the chain) are not supported");
            return 0;
        }
        break;
    case JC_STATE:
        fputc(XSTATE, w->fp);
        fputc(c->path[c->npath - 1], w->fp);
        break;
    case JC_ENDIR: case JC_ENDDR: {
        int pause = c->kind == JC_ENDIR ? JS_IRPAUSE : JS_DRPAUSE;
        if (c->path[0] != JS_IDLE && c->path[0] != pause) {
            j2s_error("XSVF: %s %s is not supported", c->kind == JC_ENDIR ? "ENDIR" : "ENDDR",
                      jtag_state_name(c->path[0]));
            return 0;
        }
        fputc(c->kind == JC_ENDIR ? XENDIR : XENDDR, w->fp);
        fputc(c->path[0] == pause, w->fp);
        break;
    }
    case JC_SDR_PART:
    case JC_RUNTEST:
        j2s_error("XSVF: partial data shifts are not written");
        return 0;
    }
    if (ferror(w->fp)) {
        j2s_error("error writing the XSVF file");
        return 0;
    }
    return 1;
}

xsvf_writer *xsvf_writer_new(FILE *fp, int repeat)
{
    xsvf_writer *w = j2s_alloc(sizeof(*w));
    w->sink.put = xsvf_put;
    w->fp = fp;
    w->repeat = repeat;
    return w;
}

jtag_sink *xsvf_writer_sink(xsvf_writer *w)
{
    return &w->sink;
}

int xsvf_writer_finish(xsvf_writer *w)
{
    int ok;
    start(w);
    flush(w, 0);
    fputc(XCOMPLETE, w->fp);
    ok = fflush(w->fp) == 0 && !ferror(w->fp);
    free(w->mask);
    free(w->tdi);
    free(w->tdo);
    free(w->tmask);
    free(w);
    return ok;
}

/* ------------------------------------------------------------------ */
/* Reader                                                              */
/* ------------------------------------------------------------------ */

int xsvf_detect(const uint8_t *data, size_t size)
{
    if (!size || data[0] > XWAIT) return 0;
    for (size_t i = 0; i < size && i < 512; i++)
        if (data[i] == 0) return 1;
    return 0;
}

typedef struct {
    const char *name;
    const uint8_t *p, *start, *end;
    unsigned long op_at;
} xreader;

static int xfail(xreader *r, const char *what)
{
    j2s_error("%s: byte %lu: %s", r->name, r->op_at, what);
    return 0;
}

static int get(xreader *r, unsigned long nbytes, unsigned long *v)
{
    if ((size_t)(r->end - r->p) < nbytes) return xfail(r, "the file ends inside an instruction");
    *v = 0;
    for (unsigned long i = 0; i < nbytes; i++) *v = *v << 8 | *r->p++;
    return 1;
}

static int get_vec(xreader *r, uint8_t *v, unsigned long len)
{
    size_t nb = bit_bytes(len);
    if ((size_t)(r->end - r->p) < nb) return xfail(r, "the file ends inside a vector");
    memset(v, 0, nb);
    for (size_t b = 0; b < nb; b++) {
        unsigned byte = r->p[nb - 1 - b];
        for (int k = 0; k < 8; k++) {
            size_t i = b * 8 + (size_t)k;
            if (byte >> k & 1) {
                if (i >= len) return xfail(r, "a vector has bits beyond its length");
                bit_put(v, i, 1);
            }
        }
    }
    r->p += nb;
    return 1;
}

static void cmd_reset(jtag_cmd *c, enum jtag_kind kind, unsigned long where)
{
    memset(c, 0, sizeof(*c));
    c->kind = kind;
    c->where = where;
    c->run_state = c->end_state = -1;
    c->min_time = c->max_time = -1;
}

static int runtest_after(jtag_sink *sink, unsigned long us, unsigned long where)
{
    jtag_cmd c;
    if (!us) return 1;
    cmd_reset(&c, JC_RUNTEST, where);
    c.run_state = c.end_state = JS_IDLE;
    c.min_time = us / 1e6;
    return sink->put(sink, &c);
}

int xsvf_read(const char *name, const uint8_t *data, size_t size, jtag_sink *sink)
{
    xreader r = {name, data, data, data + size, 0};
    unsigned long sdr_size = 0, runtest = 0, v;
    uint8_t *mask = j2s_alloc(1), *expected = j2s_alloc(1), *tdi = j2s_alloc(1);
    int ok = 0, ended = 0;
    jtag_cmd c;

    while (r.p < r.end && !ended) {
        int op = *r.p;
        r.op_at = (unsigned long)(r.p - r.start);
        r.p++;
        switch (op) {
        case XCOMPLETE:
            ended = 1;
            break;
        case XTDOMASK:
            if (!get_vec(&r, mask, sdr_size)) goto out;
            break;
        case XSIR: case XSIR2: {
            unsigned long len;
            uint8_t *ir;
            if (!get(&r, op == XSIR ? 1 : 2, &len)) goto out;
            ir = j2s_alloc(bit_bytes(len));
            if (!get_vec(&r, ir, len)) {
                free(ir);
                goto out;
            }
            cmd_reset(&c, JC_SIR, r.op_at);
            c.len = len;
            c.tdi = ir;
            if (!sink->put(sink, &c) || !runtest_after(sink, runtest, r.op_at)) {
                free(ir);
                goto out;
            }
            free(ir);
            break;
        }
        case XSDR: case XSDRTDO:
        case XSDRB: case XSDRC: case XSDRE:
        case XSDRTDOB: case XSDRTDOC: case XSDRTDOE: {
            int with_tdo = op == XSDR || op == XSDRTDO || op >= XSDRTDOB;
            if (!sdr_size) { xfail(&r, "a data shift before XSDRSIZE"); goto out; }
            if (!get_vec(&r, tdi, sdr_size)) goto out;
            if (op == XSDRTDO || op >= XSDRTDOB)
                if (!get_vec(&r, expected, sdr_size)) goto out;
            if (op == XSDR || op == XSDRTDO) {
                cmd_reset(&c, JC_SDR, r.op_at);
            } else {
                cmd_reset(&c, JC_SDR_PART, r.op_at);
                c.part_begin = op == XSDRB || op == XSDRTDOB;
                c.part_end = op == XSDRE || op == XSDRTDOE;
            }
            c.len = sdr_size;
            c.tdi = tdi;
            if (with_tdo) {
                int any = 0;
                for (size_t i = 0; i < bit_bytes(sdr_size); i++) any |= mask[i];
                if (any) {
                    c.tdo = expected;
                    c.mask = mask;
                }
            }
            if (!sink->put(sink, &c)) goto out;
            if ((op == XSDR || op == XSDRTDO) && !runtest_after(sink, runtest, r.op_at)) goto out;
            break;
        }
        case XRUNTEST:
            if (!get(&r, 4, &runtest)) goto out;
            break;
        case XREPEAT:
            /* retries of a failed comparison: the model never needs one */
            if (!get(&r, 1, &v)) goto out;
            break;
        case XSDRSIZE:
            if (!get(&r, 4, &sdr_size)) goto out;
            if (sdr_size > 100000000UL) { xfail(&r, "XSDRSIZE too large"); goto out; }
            free(mask);
            free(expected);
            free(tdi);
            mask = j2s_alloc(bit_bytes(sdr_size));
            expected = j2s_alloc(bit_bytes(sdr_size));
            tdi = j2s_alloc(bit_bytes(sdr_size));
            break;
        case XSTATE:
            if (!get(&r, 1, &v)) goto out;
            if (v >= JS_COUNT) { xfail(&r, "XSTATE with an unknown state"); goto out; }
            cmd_reset(&c, JC_STATE, r.op_at);
            c.path[0] = (int)v;
            c.npath = 1;
            if (!sink->put(sink, &c)) goto out;
            break;
        case XENDIR: case XENDDR:
            if (!get(&r, 1, &v)) goto out;
            if (v > 1) { xfail(&r, "XENDIR/XENDDR with a state other than 0 or 1"); goto out; }
            cmd_reset(&c, op == XENDIR ? JC_ENDIR : JC_ENDDR, r.op_at);
            c.path[0] = v ? (op == XENDIR ? JS_IRPAUSE : JS_DRPAUSE) : JS_IDLE;
            c.npath = 1;
            if (!sink->put(sink, &c)) goto out;
            break;
        case XCOMMENT: {
            const uint8_t *z = memchr(r.p, 0, (size_t)(r.end - r.p));
            char text[512];
            size_t n;
            if (!z) { xfail(&r, "a comment without its end"); goto out; }
            n = (size_t)(z - r.p);
            if (n >= sizeof(text)) n = sizeof(text) - 1;
            memcpy(text, r.p, n);
            text[n] = '\0';
            r.p = z + 1;
            cmd_reset(&c, JC_COMMENT, r.op_at);
            c.text = text;
            if (!sink->put(sink, &c)) goto out;
            break;
        }
        case XWAIT: {
            unsigned long ws, es, us;
            if (!get(&r, 1, &ws) || !get(&r, 1, &es) || !get(&r, 4, &us)) goto out;
            if (ws >= JS_COUNT || es >= JS_COUNT || !jtag_state_stable((int)ws) || !jtag_state_stable((int)es))
                { xfail(&r, "XWAIT with a state that is not stable"); goto out; }
            cmd_reset(&c, JC_RUNTEST, r.op_at);
            c.run_state = (int)ws;
            c.end_state = (int)es;
            c.min_time = us / 1e6;
            if (!sink->put(sink, &c)) goto out;
            break;
        }
        case XSETSDRMASKS: case XSDRINC:
            xfail(&r, "XSETSDRMASKS and XSDRINC are not supported");
            goto out;
        default: {
            char what[64];
            snprintf(what, sizeof(what), "unknown XSVF instruction 0x%02x", op);
            xfail(&r, what);
            goto out;
        }
        }
    }
    if (!ended) {
        r.op_at = (unsigned long)size;
        xfail(&r, "no XCOMPLETE at the end");
        goto out;
    }
    ok = 1;
out:
    free(mask);
    free(expected);
    free(tdi);
    return ok;
}
