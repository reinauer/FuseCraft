/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * play.c - the TAP controller and the player of play.h.
 */
#include "play.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define MAX_MESSAGES 20

struct jtag_player {
    jtag_sink sink;
    jtag_model *m;
    int state;
    int endir, enddr;
    double freq;                /* 0: not given */
    uint8_t *ir, *ir_known;
    uint8_t *dr, *dr_known;
    unsigned long dr_len;
    int dr_fresh;               /* the data register was captured and not shifted yet */
    unsigned long mismatches;
    int untimed;
};

static const char *g_name = "";
static unsigned long g_notes;

void jtag_model_set_name(const char *name)
{
    g_name = name;
}

void jtag_model_note(jtag_model *m, const char *fmt, ...)
{
    va_list ap;
    if (++g_notes > MAX_MESSAGES) {
        if (g_notes == MAX_MESSAGES + 1) fprintf(stderr, "jed2svf: %s: further problems not shown\n", g_name);
        return;
    }
    fprintf(stderr, "jed2svf: %s:%lu: ", g_name, m->where);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* ------------------------------------------------------------------ */
/* TAP controller                                                      */
/* ------------------------------------------------------------------ */

static void enter(jtag_player *p, int state)
{
    jtag_model *m = p->m;
    p->state = state;
    switch (state) {
    case JS_RESET:
        m->reset(m);
        break;
    case JS_IRCAPTURE:
        memset(p->ir, 0, bit_bytes(m->ir_len));
        memset(p->ir_known, 0, bit_bytes(m->ir_len));
        m->capture_ir(m, p->ir, p->ir_known);
        break;
    case JS_IRUPDATE:
        m->update_ir(m, p->ir);
        break;
    case JS_DRCAPTURE:
        free(p->dr);
        free(p->dr_known);
        p->dr_len = m->dr_length(m);
        p->dr = j2s_alloc(bit_bytes(p->dr_len));
        p->dr_known = j2s_alloc(bit_bytes(p->dr_len));
        m->capture_dr(m, p->dr, p->dr_known);
        p->dr_fresh = 1;
        break;
    case JS_DRUPDATE:
        m->update_dr(m, p->dr);
        break;
    default:
        break;
    }
}

/* Shortest TMS path to `target` (the paths SVF prescribes between stable
 * states are shortest paths); every state on the way is entered. */
static void go(jtag_player *p, int target)
{
    int prev[JS_COUNT], queue[JS_COUNT], head = 0, tail = 0, path[JS_COUNT], n = 0;
    if (p->state == target) return;
    for (int i = 0; i < JS_COUNT; i++) prev[i] = -2;
    prev[p->state] = -1;
    queue[tail++] = p->state;
    while (head < tail) {
        int s = queue[head++];
        for (int tms = 0; tms < 2; tms++) {
            int t = jtag_next_state(s, tms);
            if (prev[t] == -2) {
                prev[t] = s;
                queue[tail++] = t;
            }
        }
    }
    for (int s = target; s != p->state; s = prev[s]) path[n++] = s;
    while (n) enter(p, path[--n]);
}

/* Shift n bits through a register of len bits: out[i] is what leaves
 * first; the register keeps the last len bits of (register, tdi). */
static void shift_reg(uint8_t *reg, uint8_t *known, unsigned long len, const uint8_t *tdi,
                      unsigned long n, uint8_t *out, uint8_t *out_known)
{
    unsigned long total = len + n;
    uint8_t *all = j2s_alloc(bit_bytes(total)), *allk = j2s_alloc(bit_bytes(total));
    for (unsigned long i = 0; i < len; i++) {
        bit_put(all, i, bit_get(reg, i));
        bit_put(allk, i, bit_get(known, i));
    }
    for (unsigned long i = 0; i < n; i++) {
        bit_put(all, len + i, bit_get(tdi, i));
        bit_put(allk, len + i, 1);
    }
    for (unsigned long i = 0; i < n; i++) {
        bit_put(out, i, bit_get(all, i));
        bit_put(out_known, i, bit_get(allk, i));
    }
    for (unsigned long i = 0; i < len; i++) {
        bit_put(reg, i, bit_get(all, n + i));
        bit_put(known, i, bit_get(allk, n + i));
    }
    free(all);
    free(allk);
}

static void compare(jtag_player *p, const jtag_cmd *c, const uint8_t *out, const uint8_t *out_known,
                    int ir)
{
    unsigned long bad = 0, first = 0;
    if (!c->tdo) return;
    for (unsigned long i = 0; i < c->len; i++) {
        if (c->mask && !bit_get(c->mask, i)) continue;
        if (!bit_get(out_known, i)) continue;
        if (bit_get(out, i) != bit_get(c->tdo, i)) {
            if (!bad) first = i;
            bad++;
        }
    }
    if (!bad) return;
    p->mismatches++;
    if (++g_notes <= MAX_MESSAGES)
        fprintf(stderr, "jed2svf: %s:%lu: TDO of the %s shift differs from the model in %lu bit%s "
                "(first: bit %lu)\n", g_name, c->where, ir ? "instruction" : "data", bad,
                bad == 1 ? "" : "s", first);
    else if (g_notes == MAX_MESSAGES + 1)
        fprintf(stderr, "jed2svf: %s: further problems not shown\n", g_name);
}

static void shift_dr(jtag_player *p, const jtag_cmd *c, int exit)
{
    jtag_model *m = p->m;
    size_t nb = bit_bytes(c->len);
    uint8_t *out = j2s_alloc(nb), *outk = j2s_alloc(nb);
    int whole = p->dr_fresh && c->len == p->dr_len && c->kind == JC_SDR;
    uint8_t *captured = NULL, *capk = NULL;
    if (whole) {
        captured = j2s_alloc(nb);
        capk = j2s_alloc(nb);
        memcpy(captured, p->dr, nb);
        memcpy(capk, p->dr_known, nb);
    }
    p->dr_fresh = 0;
    shift_reg(p->dr, p->dr_known, p->dr_len, c->tdi, c->len, out, outk);
    compare(p, c, out, outk, 0);
    if (whole && c->tdo && m->learn) {
        int unknown = 0;
        for (unsigned long i = 0; i < c->len; i++)
            if (!bit_get(capk, i) && (!c->mask || bit_get(c->mask, i))) unknown = 1;
        if (unknown) {
            uint8_t *ones = NULL;
            const uint8_t *mask = c->mask;
            if (!mask) {
                ones = j2s_alloc(nb);
                memset(ones, 0xff, nb);
                mask = ones;
            }
            m->learn(m, c->tdo, mask, capk);
            free(ones);
        }
    }
    free(captured);
    free(capk);
    free(out);
    free(outk);
    if (exit) p->state = JS_DREXIT1;
}

static int player_put(jtag_sink *sink, const jtag_cmd *c)
{
    jtag_player *p = (jtag_player *)sink;
    jtag_model *m = p->m;
    m->where = c->where;
    switch (c->kind) {
    case JC_COMMENT:
    case JC_HIR: case JC_TIR: case JC_HDR: case JC_TDR:
        break;
    case JC_SIR: {
        size_t nb = bit_bytes(c->len);
        uint8_t *out = j2s_alloc(nb), *outk = j2s_alloc(nb);
        go(p, JS_IRSHIFT);
        shift_reg(p->ir, p->ir_known, m->ir_len, c->tdi, c->len, out, outk);
        compare(p, c, out, outk, 1);
        free(out);
        free(outk);
        if (c->len) p->state = JS_IREXIT1;
        go(p, p->endir);
        break;
    }
    case JC_SDR:
        go(p, JS_DRSHIFT);
        shift_dr(p, c, c->len != 0);
        go(p, p->enddr);
        break;
    case JC_SDR_PART:
        if (c->part_begin) go(p, JS_DRSHIFT);
        if (p->state != JS_DRSHIFT) {
            j2s_error("%s:%lu: a continued data shift outside Shift-DR", g_name, c->where);
            return 0;
        }
        shift_dr(p, c, c->part_end);
        if (c->part_end) go(p, p->enddr);
        break;
    case JC_RUNTEST: {
        int run = c->run_state >= 0 ? c->run_state : JS_IDLE;
        double t = -1;
        go(p, run);
        if (c->run_count && !c->run_sck && p->freq > 0) t = c->run_count / p->freq;
        if (c->min_time >= 0 && c->min_time > t) t = c->min_time;
        if (t < 0 && c->run_count) p->untimed = 1;
        if (run == JS_IDLE) m->idle(m, t);
        go(p, c->end_state >= 0 ? c->end_state : run);
        break;
    }
    case JC_STATE:
        for (int i = 0; i < c->npath; i++) go(p, c->path[i]);
        break;
    case JC_ENDIR:
        p->endir = c->path[0];
        break;
    case JC_ENDDR:
        p->enddr = c->path[0];
        break;
    case JC_FREQUENCY:
        p->freq = c->freq;
        break;
    case JC_TRST:
        if (c->trst == TRST_ON) enter(p, JS_RESET);
        break;
    }
    return 1;
}

jtag_player *jtag_player_new(jtag_model *m, const char *name)
{
    jtag_player *p = j2s_alloc(sizeof(*p));
    p->sink.put = player_put;
    p->m = m;
    p->endir = p->enddr = JS_IDLE;
    p->ir = j2s_alloc(bit_bytes(m->ir_len));
    p->ir_known = j2s_alloc(bit_bytes(m->ir_len));
    g_name = name;
    g_notes = 0;
    enter(p, JS_RESET);
    return p;
}

jtag_sink *jtag_player_sink(jtag_player *p)
{
    return &p->sink;
}

unsigned long jtag_player_mismatches(const jtag_player *p)
{
    return g_notes;
}

int jtag_player_untimed(const jtag_player *p)
{
    return p->untimed;
}

void jtag_player_free(jtag_player *p)
{
    if (!p) return;
    free(p->ir);
    free(p->ir_known);
    free(p->dr);
    free(p->dr_known);
    free(p);
}
