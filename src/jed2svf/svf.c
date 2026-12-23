/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * svf.c - writing and reading Serial Vector Format (SVF) files.
 *
 * The writer puts one command on a line and always spells out TDI, and
 * MASK whenever it gives TDO, so that a player need not carry values from
 * one command to the next.  Waits are written as "RUNTEST n TCK" (counted
 * at the FREQUENCY the file sets) or "RUNTEST IDLE t SEC".
 *
 * The reader takes the SVF of other tools too: keywords in any case,
 * comments ("!" or "//" to the end of the line), statements across lines
 * and values that leave out TDI, MASK or SMASK where the previous command
 * of the same kind had them (SVF carries TDI, MASK and SMASK over while
 * the length stays the same; TDO is compared only where it is given).
 * It refuses PIO and PIOMAP, which have no meaning for a JTAG chain.
 */
#include "jtag.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

/* ------------------------------------------------------------------ */
/* Writer                                                              */
/* ------------------------------------------------------------------ */

struct svf_writer {
    jtag_sink sink;
    FILE *fp;
};

static void put_hex(FILE *fp, const uint8_t *v, unsigned long len)
{
    fputc('(', fp);
    for (long d = (long)((len + 3) / 4) - 1; d >= 0; d--) {
        unsigned nibble = 0;
        for (int b = 3; b >= 0; b--) {
            unsigned long i = (unsigned long)d * 4 + (unsigned)b;
            nibble = nibble << 1 | (unsigned)(i < len && bit_get(v, i));
        }
        fputc("0123456789abcdef"[nibble], fp);
    }
    fputc(')', fp);
}

static void put_seconds(FILE *fp, double t)
{
    fprintf(fp, "%.2E SEC", t);
}

static int svf_put(jtag_sink *sink, const jtag_cmd *c)
{
    svf_writer *w = (svf_writer *)sink;
    FILE *fp = w->fp;
    static const char *const shift_names[] = {
        [JC_SIR] = "SIR", [JC_SDR] = "SDR", [JC_HIR] = "HIR",
        [JC_TIR] = "TIR", [JC_HDR] = "HDR", [JC_TDR] = "TDR",
    };
    switch (c->kind) {
    case JC_COMMENT: {
        const char *t = c->text;
        do {
            const char *nl = strchr(t, '\n');
            size_t n = nl ? (size_t)(nl - t) : strlen(t);
            fprintf(fp, "// %.*s\n", (int)n, t);
            t = nl ? nl + 1 : NULL;
        } while (t && *t);
        break;
    }
    case JC_SIR: case JC_SDR: case JC_HIR: case JC_TIR: case JC_HDR: case JC_TDR:
        fprintf(fp, "%s %lu", shift_names[c->kind], c->len);
        if (c->len) {
            fputs(" TDI ", fp);
            put_hex(fp, c->tdi, c->len);
            if (c->tdo) {
                fputs(" TDO ", fp);
                put_hex(fp, c->tdo, c->len);
                fputs(" MASK ", fp);
                if (c->mask) {
                    put_hex(fp, c->mask, c->len);
                } else {
                    uint8_t *ones = j2s_alloc(bit_bytes(c->len));
                    memset(ones, 0xff, bit_bytes(c->len));
                    put_hex(fp, ones, c->len);
                    free(ones);
                }
            }
            if (c->smask) {
                fputs(" SMASK ", fp);
                put_hex(fp, c->smask, c->len);
            }
        }
        fputs(";\n", fp);
        break;
    case JC_SDR_PART:
        j2s_error("SVF has no partial data shifts");
        return 0;
    case JC_RUNTEST:
        fputs("RUNTEST", fp);
        if (c->run_state >= 0) fprintf(fp, " %s", jtag_state_name(c->run_state));
        if (c->run_count) fprintf(fp, " %lu %s", c->run_count, c->run_sck ? "SCK" : "TCK");
        if (c->min_time >= 0) {
            fputc(' ', fp);
            put_seconds(fp, c->min_time);
        }
        if (c->max_time >= 0) {
            fputs(" MAXIMUM ", fp);
            put_seconds(fp, c->max_time);
        }
        if (c->end_state >= 0) fprintf(fp, " ENDSTATE %s", jtag_state_name(c->end_state));
        fputs(";\n", fp);
        break;
    case JC_STATE:
        fputs("STATE", fp);
        for (int i = 0; i < c->npath; i++) fprintf(fp, " %s", jtag_state_name(c->path[i]));
        fputs(";\n", fp);
        break;
    case JC_ENDIR: case JC_ENDDR:
        fprintf(fp, "%s %s;\n", c->kind == JC_ENDIR ? "ENDIR" : "ENDDR", jtag_state_name(c->path[0]));
        break;
    case JC_FREQUENCY:
        if (c->freq > 0) fprintf(fp, "FREQUENCY %.2E HZ;\n", c->freq);
        else fputs("FREQUENCY;\n", fp);
        break;
    case JC_TRST: {
        static const char *const modes[] = {"ON", "OFF", "Z", "ABSENT"};
        fprintf(fp, "TRST %s;\n", modes[c->trst]);
        break;
    }
    }
    if (ferror(fp)) {
        j2s_error("error writing the SVF file");
        return 0;
    }
    return 1;
}

svf_writer *svf_writer_new(FILE *fp)
{
    svf_writer *w = j2s_alloc(sizeof(*w));
    w->sink.put = svf_put;
    w->fp = fp;
    return w;
}

jtag_sink *svf_writer_sink(svf_writer *w)
{
    return &w->sink;
}

int svf_writer_finish(svf_writer *w)
{
    int ok = fflush(w->fp) == 0 && !ferror(w->fp);
    free(w);
    return ok;
}

/* ------------------------------------------------------------------ */
/* Reader                                                              */
/* ------------------------------------------------------------------ */

enum { TOK_END, TOK_WORD, TOK_HEX, TOK_SEMI };

typedef struct {
    const char *name;
    const char *p, *end;
    unsigned long line;
    jtag_sink *sink;
    /* the current token */
    int tok;
    char word[64];
    char *hex;              /* digits of a (...) value */
    size_t hex_len, hex_cap;
    unsigned long tok_line;
    /* values carried over, per kind of shift (JC_SIR .. JC_TDR) */
    struct {
        int seen;
        unsigned long len;
        uint8_t *tdi, *mask, *smask;
    } carry[JC_TDR + 1];
    int run_state, end_state;
    int ok;
} reader;

static int fail(reader *r, const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "jed2svf: %s:%lu: ", r->name, r->tok_line);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    r->ok = 0;
    return 0;
}

/* Hand a comment to the sink (the trace shows them) */
static void comment(reader *r, const char *from, const char *to)
{
    char text[512];
    size_t n = (size_t)(to - from);
    jtag_cmd c;
    while (n && (from[n - 1] == '\r' || from[n - 1] == ' ' || from[n - 1] == '\t')) n--;
    while (n && (*from == ' ' || *from == '\t')) {
        from++;
        n--;
    }
    if (n >= sizeof(text)) n = sizeof(text) - 1;
    memcpy(text, from, n);
    text[n] = '\0';
    memset(&c, 0, sizeof(c));
    c.kind = JC_COMMENT;
    c.where = r->line;
    c.text = text;
    c.run_state = c.end_state = -1;
    if (!r->sink->put(r->sink, &c)) r->ok = 0;
}

static void next(reader *r)
{
    for (;;) {
        while (r->p < r->end && isspace((unsigned char)*r->p)) {
            if (*r->p == '\n') r->line++;
            r->p++;
        }
        if (r->p >= r->end) {
            r->tok = TOK_END;
            r->tok_line = r->line;
            return;
        }
        if (*r->p == '!' || (*r->p == '/' && r->p + 1 < r->end && r->p[1] == '/')) {
            const char *start = r->p + (*r->p == '!' ? 1 : 2);
            while (r->p < r->end && *r->p != '\n') r->p++;
            comment(r, start, r->p);
            continue;
        }
        break;
    }
    r->tok_line = r->line;
    if (*r->p == ';') {
        r->p++;
        r->tok = TOK_SEMI;
        return;
    }
    if (*r->p == '(') {
        r->p++;
        r->hex_len = 0;
        while (r->p < r->end && *r->p != ')') {
            char ch = *r->p++;
            if (ch == '\n') r->line++;
            if (isspace((unsigned char)ch)) continue;
            if (!isxdigit((unsigned char)ch)) {
                char bad[2] = {ch, 0};
                fail(r, "'%s' in a hexadecimal value", bad);
                r->tok = TOK_END;
                return;
            }
            if (r->hex_len == r->hex_cap) {
                r->hex_cap = r->hex_cap ? 2 * r->hex_cap : 256;
                r->hex = realloc(r->hex, r->hex_cap);
                if (!r->hex) {
                    j2s_error("out of memory");
                    exit(2);
                }
            }
            r->hex[r->hex_len++] = ch;
        }
        if (r->p >= r->end) {
            fail(r, "value without ')'");
            r->tok = TOK_END;
            return;
        }
        r->p++;
        r->tok = TOK_HEX;
        return;
    }
    size_t n = 0;
    while (r->p < r->end && !isspace((unsigned char)*r->p) && *r->p != ';' && *r->p != '(' &&
           *r->p != '!' && !(*r->p == '/' && r->p + 1 < r->end && r->p[1] == '/')) {
        if (n + 1 < sizeof(r->word)) r->word[n++] = *r->p;
        r->p++;
    }
    r->word[n] = '\0';
    r->tok = TOK_WORD;
}

static int is_word(reader *r, const char *w)
{
    return r->tok == TOK_WORD && strcasecmp(r->word, w) == 0;
}

static int number(reader *r, double *out)
{
    char *stop;
    if (r->tok != TOK_WORD) return fail(r, "expected a number");
    *out = strtod(r->word, &stop);
    if (stop == r->word || *stop || *out < 0) return fail(r, "'%s' is not a number", r->word);
    next(r);
    return 1;
}

static int state_word(reader *r, int *state)
{
    if (r->tok != TOK_WORD || (*state = jtag_state_by_name(r->word)) < 0)
        return fail(r, "'%s' is not a TAP state", r->tok == TOK_WORD ? r->word : ";");
    next(r);
    return 1;
}

static int end_of_statement(reader *r)
{
    if (r->tok != TOK_SEMI) {
        return fail(r, "'%s' where the statement should end", r->tok == TOK_WORD ? r->word :
                    r->tok == TOK_HEX ? "(...)" : "end of file");
    }
    next(r);
    return 1;
}

/* the current (...) value as len bits; excess digits must be zero */
static uint8_t *hex_bits(reader *r, unsigned long len)
{
    uint8_t *v = j2s_alloc(bit_bytes(len));
    for (size_t k = 0; k < r->hex_len; k++) {
        char ch = r->hex[r->hex_len - 1 - k];
        unsigned d = (unsigned)(isdigit((unsigned char)ch) ? ch - '0' : tolower((unsigned char)ch) - 'a' + 10);
        for (int b = 0; b < 4; b++) {
            unsigned long i = (unsigned long)k * 4 + (unsigned)b;
            if (!(d >> b & 1)) continue;
            if (i >= len) {
                free(v);
                fail(r, "a value has more bits than the length");
                return NULL;
            }
            bit_put(v, i, 1);
        }
    }
    return v;
}

static int shift_statement(reader *r, enum jtag_kind kind)
{
    double d;
    unsigned long len;
    uint8_t *val[4] = {NULL, NULL, NULL, NULL};   /* TDI TDO MASK SMASK */
    static const char *const names[4] = {"TDI", "TDO", "MASK", "SMASK"};
    jtag_cmd c;
    int ok = 0;

    if (!number(r, &d)) return 0;
    if (d != (double)(unsigned long)d || d > 1e8) return fail(r, "the length is not a whole number");
    len = (unsigned long)d;
    while (r->tok == TOK_WORD) {
        int k;
        for (k = 0; k < 4; k++)
            if (is_word(r, names[k])) break;
        if (k == 4) {
            fail(r, "'%s' in a shift statement", r->word);
            goto done;
        }
        next(r);
        if (r->tok != TOK_HEX) {
            fail(r, "%s needs a value in parentheses", names[k]);
            goto done;
        }
        free(val[k]);
        if (!(val[k] = hex_bits(r, len))) goto done;
        next(r);
    }
    if (!end_of_statement(r)) goto done;

    /* carried-over values */
    {
        int same = r->carry[kind].seen && r->carry[kind].len == len;
        if (!val[0] && len) {
            if (!same) {
                fail(r, "TDI is missing and the length differs from the last one");
                goto done;
            }
            val[0] = j2s_alloc(bit_bytes(len));
            memcpy(val[0], r->carry[kind].tdi, bit_bytes(len));
        }
        for (int k = 2; k < 4; k++) {
            uint8_t **prev = k == 2 ? &r->carry[kind].mask : &r->carry[kind].smask;
            if (!val[k]) {
                val[k] = j2s_alloc(bit_bytes(len));
                if (same && *prev) memcpy(val[k], *prev, bit_bytes(len));
                else memset(val[k], 0xff, bit_bytes(len));
            }
        }
        free(r->carry[kind].tdi);
        free(r->carry[kind].mask);
        free(r->carry[kind].smask);
        r->carry[kind].seen = 1;
        r->carry[kind].len = len;
        r->carry[kind].tdi = j2s_alloc(bit_bytes(len));
        if (len) memcpy(r->carry[kind].tdi, val[0], bit_bytes(len));
        r->carry[kind].mask = j2s_alloc(bit_bytes(len));
        memcpy(r->carry[kind].mask, val[2], bit_bytes(len));
        r->carry[kind].smask = j2s_alloc(bit_bytes(len));
        memcpy(r->carry[kind].smask, val[3], bit_bytes(len));
    }
    memset(&c, 0, sizeof(c));
    c.kind = kind;
    c.where = r->tok_line;
    c.len = len;
    c.tdi = val[0];
    c.tdo = val[1];
    c.mask = val[2];
    c.smask = val[3];
    c.run_state = c.end_state = -1;
    c.min_time = c.max_time = -1;
    ok = r->sink->put(r->sink, &c);
    if (!ok) r->ok = 0;
done:
    for (int k = 0; k < 4; k++) free(val[k]);
    return ok;
}

/* RUNTEST [run_state] [run_count run_clk] [min_time SEC [MAXIMUM max_time SEC]] [ENDSTATE end_state] */
static int runtest_statement(reader *r, unsigned long where)
{
    jtag_cmd c;
    memset(&c, 0, sizeof(c));
    c.kind = JC_RUNTEST;
    c.where = where;
    c.run_state = c.end_state = -1;
    c.min_time = c.max_time = -1;
    if (r->tok == TOK_WORD && jtag_state_by_name(r->word) >= 0) {
        if (!state_word(r, &c.run_state)) return 0;
        if (!jtag_state_stable(c.run_state)) return fail(r, "the run state must be stable");
    }
    for (int have_count = 0, have_time = 0;;) {
        double d;
        if (r->tok != TOK_WORD || !(isdigit((unsigned char)r->word[0]) || r->word[0] == '.')) break;
        if (!number(r, &d)) return 0;
        if (r->tok == TOK_WORD && (is_word(r, "TCK") || is_word(r, "SCK")) && !have_count && !have_time) {
            if (d != (double)(unsigned long)d) return fail(r, "a clock count must be whole");
            c.run_count = (unsigned long)d;
            c.run_sck = is_word(r, "SCK");
            have_count = 1;
            next(r);
        } else if (is_word(r, "SEC") && !have_time) {
            c.min_time = d;
            have_time = 1;
            next(r);
        } else {
            return fail(r, "RUNTEST needs TCK, SCK or SEC after a number");
        }
    }
    if (is_word(r, "MAXIMUM")) {
        double d;
        next(r);
        if (!number(r, &d)) return 0;
        if (!is_word(r, "SEC")) return fail(r, "MAXIMUM needs SEC");
        c.max_time = d;
        next(r);
    }
    if (is_word(r, "ENDSTATE")) {
        next(r);
        if (!state_word(r, &c.end_state)) return 0;
        if (!jtag_state_stable(c.end_state)) return fail(r, "the end state must be stable");
    }
    if (!end_of_statement(r)) return 0;
    if (!c.run_count && c.min_time < 0) return fail(r, "RUNTEST without a count or a time");
    /* the run and end states are kept from one RUNTEST to the next */
    if (c.run_state >= 0) {
        r->run_state = c.run_state;
        if (c.end_state < 0) r->end_state = c.run_state;
    }
    if (c.end_state >= 0) r->end_state = c.end_state;
    c.run_state = r->run_state;
    c.end_state = r->end_state;
    if (!r->sink->put(r->sink, &c)) return r->ok = 0;
    return 1;
}

static int statement(reader *r)
{
    char key[64];
    unsigned long where = r->tok_line;
    jtag_cmd c;
    static const struct { const char *name; enum jtag_kind kind; } shifts[] = {
        {"SIR", JC_SIR}, {"SDR", JC_SDR}, {"HIR", JC_HIR}, {"TIR", JC_TIR}, {"HDR", JC_HDR}, {"TDR", JC_TDR},
    };
    if (r->tok != TOK_WORD) return fail(r, "expected a statement");
    snprintf(key, sizeof(key), "%s", r->word);
    next(r);
    for (size_t i = 0; i < sizeof(shifts) / sizeof(shifts[0]); i++)
        if (strcasecmp(key, shifts[i].name) == 0) return shift_statement(r, shifts[i].kind);
    if (strcasecmp(key, "RUNTEST") == 0) return runtest_statement(r, where);

    memset(&c, 0, sizeof(c));
    c.where = where;
    c.run_state = c.end_state = -1;
    c.min_time = c.max_time = -1;
    if (strcasecmp(key, "STATE") == 0) {
        c.kind = JC_STATE;
        while (r->tok == TOK_WORD) {
            if (c.npath == JTAG_MAX_PATH) return fail(r, "STATE path too long");
            if (!state_word(r, &c.path[c.npath++])) return 0;
        }
        if (!c.npath) return fail(r, "STATE without a state");
        if (!jtag_state_stable(c.path[c.npath - 1])) return fail(r, "STATE must end in a stable state");
    } else if (strcasecmp(key, "ENDIR") == 0 || strcasecmp(key, "ENDDR") == 0) {
        c.kind = toupper((unsigned char)key[3]) == 'I' ? JC_ENDIR : JC_ENDDR;
        if (!state_word(r, &c.path[0])) return 0;
        c.npath = 1;
        if (!jtag_state_stable(c.path[0])) return fail(r, "%s needs a stable state", key);
    } else if (strcasecmp(key, "FREQUENCY") == 0) {
        c.kind = JC_FREQUENCY;
        if (r->tok == TOK_WORD) {
            if (!number(r, &c.freq)) return 0;
            if (!is_word(r, "HZ")) return fail(r, "FREQUENCY needs HZ");
            next(r);
        }
    } else if (strcasecmp(key, "TRST") == 0) {
        static const char *const modes[] = {"ON", "OFF", "Z", "ABSENT"};
        c.kind = JC_TRST;
        c.trst = -1;
        for (int i = 0; i < 4; i++)
            if (is_word(r, modes[i])) c.trst = i;
        if (c.trst < 0) return fail(r, "TRST needs ON, OFF, Z or ABSENT");
        next(r);
    } else if (strcasecmp(key, "PIO") == 0 || strcasecmp(key, "PIOMAP") == 0) {
        return fail(r, "%s (parallel vectors) is not supported", key);
    } else {
        return fail(r, "unknown statement '%s'", key);
    }
    if (!end_of_statement(r)) return 0;
    if (!r->sink->put(r->sink, &c)) return r->ok = 0;
    return 1;
}

int svf_read(const char *name, const char *text, size_t size, jtag_sink *sink)
{
    reader r;
    memset(&r, 0, sizeof(r));
    r.name = name;
    r.p = text;
    r.end = text + size;
    r.line = 1;
    r.sink = sink;
    r.ok = 1;
    r.run_state = r.end_state = JS_IDLE;
    next(&r);
    while (r.ok && r.tok != TOK_END) {
        if (r.tok == TOK_SEMI) {
            next(&r);
            continue;
        }
        if (!statement(&r)) break;
    }
    for (int k = 0; k <= JC_TDR; k++) {
        free(r.carry[k].tdi);
        free(r.carry[k].mask);
        free(r.carry[k].smask);
    }
    free(r.hex);
    return r.ok;
}
