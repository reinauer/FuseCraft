/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * jtag.c - TAP states, the command helpers of the generators, the tee and
 * trace sinks and the messages of jed2svf.
 */
#include "jtag.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

static const char *const state_names[JS_COUNT] = {
    "RESET", "IDLE",
    "DRSELECT", "DRCAPTURE", "DRSHIFT", "DREXIT1", "DRPAUSE", "DREXIT2", "DRUPDATE",
    "IRSELECT", "IRCAPTURE", "IRSHIFT", "IREXIT1", "IRPAUSE", "IREXIT2", "IRUPDATE",
};

/* next state for TMS 0 and 1 */
static const signed char next_state[JS_COUNT][2] = {
    [JS_RESET] = {JS_IDLE, JS_RESET},
    [JS_IDLE] = {JS_IDLE, JS_DRSELECT},
    [JS_DRSELECT] = {JS_DRCAPTURE, JS_IRSELECT},
    [JS_DRCAPTURE] = {JS_DRSHIFT, JS_DREXIT1},
    [JS_DRSHIFT] = {JS_DRSHIFT, JS_DREXIT1},
    [JS_DREXIT1] = {JS_DRPAUSE, JS_DRUPDATE},
    [JS_DRPAUSE] = {JS_DRPAUSE, JS_DREXIT2},
    [JS_DREXIT2] = {JS_DRSHIFT, JS_DRUPDATE},
    [JS_DRUPDATE] = {JS_IDLE, JS_DRSELECT},
    [JS_IRSELECT] = {JS_IRCAPTURE, JS_RESET},
    [JS_IRCAPTURE] = {JS_IRSHIFT, JS_IREXIT1},
    [JS_IRSHIFT] = {JS_IRSHIFT, JS_IREXIT1},
    [JS_IREXIT1] = {JS_IRPAUSE, JS_IRUPDATE},
    [JS_IRPAUSE] = {JS_IRPAUSE, JS_IREXIT2},
    [JS_IREXIT2] = {JS_IRSHIFT, JS_IRUPDATE},
    [JS_IRUPDATE] = {JS_IDLE, JS_DRSELECT},
};

const char *jtag_state_name(int state)
{
    return state >= 0 && state < JS_COUNT ? state_names[state] : "?";
}

int jtag_state_by_name(const char *name)
{
    for (int i = 0; i < JS_COUNT; i++)
        if (strcasecmp(name, state_names[i]) == 0) return i;
    return -1;
}

int jtag_state_stable(int state)
{
    return state == JS_RESET || state == JS_IDLE || state == JS_DRPAUSE || state == JS_IRPAUSE;
}

int jtag_next_state(int state, int tms)
{
    return next_state[state][tms != 0];
}

void j2s_error(const char *fmt, ...)
{
    va_list ap;
    fputs("jed2svf: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void *j2s_alloc(size_t size)
{
    void *p = calloc(1, size ? size : 1);
    if (!p) {
        j2s_error("out of memory");
        exit(2);
    }
    return p;
}

/* ------------------------------------------------------------------ */
/* Command helpers                                                     */
/* ------------------------------------------------------------------ */

static void cmd_init(jtag_cmd *c, enum jtag_kind kind)
{
    memset(c, 0, sizeof(*c));
    c->kind = kind;
    c->run_state = c->end_state = -1;
    c->min_time = c->max_time = -1;
}

int jtag_comment(jtag_sink *s, const char *text)
{
    jtag_cmd c;
    cmd_init(&c, JC_COMMENT);
    c.text = text;
    return s->put(s, &c);
}

static void pack32(uint8_t out[4], uint32_t v)
{
    for (int i = 0; i < 4; i++) out[i] = (uint8_t)(v >> (8 * i));
}

int jtag_sir_check(jtag_sink *s, unsigned long len, uint32_t tdi, uint32_t tdo, uint32_t mask)
{
    uint8_t a[4], b[4], m[4];
    jtag_cmd c;
    cmd_init(&c, JC_SIR);
    pack32(a, tdi);
    pack32(b, tdo);
    pack32(m, mask);
    c.len = len;
    c.tdi = a;
    c.tdo = b;
    c.mask = m;
    return s->put(s, &c);
}

int jtag_sir(jtag_sink *s, unsigned long len, uint32_t tdi)
{
    uint8_t a[4];
    jtag_cmd c;
    cmd_init(&c, JC_SIR);
    pack32(a, tdi);
    c.len = len;
    c.tdi = a;
    return s->put(s, &c);
}

int jtag_sdr(jtag_sink *s, unsigned long len, const uint8_t *tdi, const uint8_t *tdo, const uint8_t *mask)
{
    jtag_cmd c;
    cmd_init(&c, JC_SDR);
    c.len = len;
    c.tdi = tdi;
    c.tdo = tdo;
    c.mask = tdo ? mask : NULL;
    return s->put(s, &c);
}

int jtag_sdr32(jtag_sink *s, unsigned long len, uint32_t tdi, int check, uint32_t tdo, uint32_t mask)
{
    uint8_t a[4], b[4], m[4];
    pack32(a, tdi);
    pack32(b, tdo);
    pack32(m, mask);
    return jtag_sdr(s, len, a, check ? b : NULL, m);
}

int jtag_runtest_tck(jtag_sink *s, unsigned long count)
{
    jtag_cmd c;
    cmd_init(&c, JC_RUNTEST);
    c.run_count = count;
    return s->put(s, &c);
}

int jtag_runtest_sec(jtag_sink *s, double seconds)
{
    jtag_cmd c;
    cmd_init(&c, JC_RUNTEST);
    c.run_state = JS_IDLE;
    c.min_time = seconds;
    return s->put(s, &c);
}

int jtag_runtest(jtag_sink *s, unsigned long count, double seconds)
{
    jtag_cmd c;
    cmd_init(&c, JC_RUNTEST);
    c.run_state = JS_IDLE;
    c.run_count = count;
    c.min_time = seconds;
    return s->put(s, &c);
}

int jtag_state(jtag_sink *s, int state)
{
    jtag_cmd c;
    cmd_init(&c, JC_STATE);
    c.path[0] = state;
    c.npath = 1;
    return s->put(s, &c);
}

int jtag_end_states(jtag_sink *s, int endir, int enddr)
{
    jtag_cmd c;
    cmd_init(&c, JC_ENDIR);
    c.path[0] = endir;
    c.npath = 1;
    if (!s->put(s, &c)) return 0;
    c.kind = JC_ENDDR;
    c.path[0] = enddr;
    return s->put(s, &c);
}

int jtag_frequency(jtag_sink *s, double hz)
{
    jtag_cmd c;
    cmd_init(&c, JC_FREQUENCY);
    c.freq = hz;
    return s->put(s, &c);
}

int jtag_trst_cmd(jtag_sink *s, int mode)
{
    jtag_cmd c;
    cmd_init(&c, JC_TRST);
    c.trst = mode;
    return s->put(s, &c);
}

int jtag_chain_none(jtag_sink *s)
{
    static const enum jtag_kind kinds[4] = {JC_TIR, JC_HIR, JC_TDR, JC_HDR};
    jtag_cmd c;
    for (int i = 0; i < 4; i++) {
        cmd_init(&c, kinds[i]);
        if (!s->put(s, &c)) return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Tee                                                                 */
/* ------------------------------------------------------------------ */

static int tee_put(jtag_sink *sink, const jtag_cmd *c)
{
    jtag_tee *t = (jtag_tee *)sink;
    return t->a->put(t->a, c) && t->b->put(t->b, c);
}

void jtag_tee_init(jtag_tee *tee, jtag_sink *a, jtag_sink *b)
{
    tee->sink.put = tee_put;
    tee->a = a;
    tee->b = b;
}

/* ------------------------------------------------------------------ */
/* Trace                                                               */
/* ------------------------------------------------------------------ */

static void trace_hex(FILE *fp, const uint8_t *v, const uint8_t *and_mask, unsigned long len)
{
    for (long d = (long)((len + 3) / 4) - 1; d >= 0; d--) {
        unsigned nibble = 0;
        for (int b = 3; b >= 0; b--) {
            unsigned long i = (unsigned long)d * 4 + (unsigned)b;
            int bit = i < len && bit_get(v, i) && (!and_mask || bit_get(and_mask, i));
            nibble = nibble << 1 | (unsigned)bit;
        }
        fputc("0123456789abcdef"[nibble], fp);
    }
}

static int trace_put(jtag_sink *sink, const jtag_cmd *c)
{
    jtag_trace *t = (jtag_trace *)sink;
    static const char *const shift_names[] = {
        [JC_SIR] = "SIR", [JC_SDR] = "SDR", [JC_HIR] = "HIR",
        [JC_TIR] = "TIR", [JC_HDR] = "HDR", [JC_TDR] = "TDR",
    };
    FILE *fp = t->fp;
    switch (c->kind) {
    case JC_COMMENT:
        if (t->comments) fprintf(fp, "! %s\n", c->text);
        break;
    case JC_SIR: case JC_SDR: case JC_HIR: case JC_TIR: case JC_HDR: case JC_TDR:
    case JC_SDR_PART:
        if (c->kind == JC_SDR_PART)
            fprintf(fp, "SDR-PART%s%s %lu", c->part_begin ? " BEGIN" : "", c->part_end ? " END" : "", c->len);
        else
            fprintf(fp, "%s %lu", shift_names[c->kind], c->len);
        if (c->len) {
            fputs(" TDI ", fp);
            trace_hex(fp, c->tdi, NULL, c->len);
        }
        if (c->tdo && c->len) {
            uint8_t *ones = NULL;
            const uint8_t *mask = c->mask;
            if (!mask) {
                ones = j2s_alloc(bit_bytes(c->len));
                memset(ones, 0xff, bit_bytes(c->len));
                mask = ones;
            }
            fputs(" TDO ", fp);
            trace_hex(fp, c->tdo, mask, c->len);
            fputs(" MASK ", fp);
            trace_hex(fp, mask, NULL, c->len);
            free(ones);
        }
        fputc('\n', fp);
        break;
    case JC_RUNTEST:
        fputs("RUNTEST", fp);
        if (c->run_state >= 0) fprintf(fp, " %s", jtag_state_name(c->run_state));
        if (c->run_count) fprintf(fp, " %lu %s", c->run_count, c->run_sck ? "SCK" : "TCK");
        if (c->min_time >= 0) fprintf(fp, " %.6g SEC", c->min_time);
        if (c->max_time >= 0) fprintf(fp, " MAXIMUM %.6g SEC", c->max_time);
        if (c->end_state >= 0) fprintf(fp, " ENDSTATE %s", jtag_state_name(c->end_state));
        fputc('\n', fp);
        break;
    case JC_STATE:
        fputs("STATE", fp);
        for (int i = 0; i < c->npath; i++) fprintf(fp, " %s", jtag_state_name(c->path[i]));
        fputc('\n', fp);
        break;
    case JC_ENDIR: case JC_ENDDR:
        fprintf(fp, "%s %s\n", c->kind == JC_ENDIR ? "ENDIR" : "ENDDR", jtag_state_name(c->path[0]));
        break;
    case JC_FREQUENCY:
        if (c->freq > 0) fprintf(fp, "FREQUENCY %.6g HZ\n", c->freq);
        else fputs("FREQUENCY\n", fp);
        break;
    case JC_TRST: {
        static const char *const modes[] = {"ON", "OFF", "Z", "ABSENT"};
        fprintf(fp, "TRST %s\n", modes[c->trst]);
        break;
    }
    }
    return !ferror(fp);
}

void jtag_trace_init(jtag_trace *t, FILE *fp, int comments)
{
    t->sink.put = trace_put;
    t->fp = fp;
    t->comments = comments;
}
