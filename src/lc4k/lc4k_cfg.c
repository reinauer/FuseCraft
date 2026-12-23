/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * lc4k_cfg.c - the text form of an ispMACH 4000 configuration.
 *
 * One statement per line; '#' followed by a blank or the end of the line
 * starts a comment:
 *
 *   device <part>                  LC4064ZE-TN100, lc4064ze-tq100,
 *                                  LC4256V-5FT256AC, ...
 *   fill pt 0                      all product terms off (every fuse 0)
 *                                  before the pt lines; without it the
 *                                  map starts erased (every fuse 1)
 *   global <setting>...            device fields
 *   glb <A> <setting>...           GLB fields
 *   input <CLKn|INn> <setting>...  clock and dedicated input pins
 *   mc <A3> <setting>...           macrocell fields
 *   io <A3> <setting>...           I/O cell fields
 *   gi <A> <n> <source>...         GLB input n selects source: A3 (the
 *                                  feedback of macrocell A3), A3.pin (its
 *                                  pad), CLK0, IN2 or none
 *   pt <A3> <k> <literal>...       term k (0-4) of macrocell A3
 *   pt <A> init|clock|oe <literal>...  the shared terms of GLB A
 *   fuse <n> 0|1                   a fuse the tables do not describe
 *
 * GLBs are A to P, then AX to PX on the LC4384 and LC4512 (AX3 is
 * macrocell 3 of GLB AX).
 *
 * A setting is name=value or name=#<raw value> (the fuse of weight 1
 * first). A literal is i<n> or !i<n> for GLB input n, a source (A3.pin,
 * !CLK0: the GLB input that selects it, else the first free one that
 * can), 1 (a term without inputs: its fuses erased) or 0 (every fuse
 * of the term 0). A term line lists all its inputs.
 *
 * Settings (raw values in lc4k_dev.h):
 *   mc:     xor=pt0|off invert=off|on cluster=minus2|self|plus1|minus1
 *           wide=plus4|self func=comb|latch|t|d
 *           clock=bclk0..bclk3|pt1|!pt1|shared|gnd ce=pt2|!pt2|shared|on
 *           init=set|reset initsrc=pt3|shared async=pt2|off pt4oe=on|off
 *           inreg=on|off
 *   io:     orp=0..7 mode=fast|!fast|orm|bypass (not on the ZE)
 *           oe=goe0..goe3|pt4|!pt4|on|off slew=fast|slow drive=od|pp
 *           threshold=high|low; ZE: pull=up|down|keeper|float guard=on|off
 *   glb:    bclk01=normal|pair0|pair1|inverted: block clocks 0 and 1
 *           are CLK0 and CLK1, CLK0 and !CLK0, !CLK1 and CLK1, or !CLK1
 *           and !CLK0; bclk23 the same for 2 and 3 (pair2, pair3);
 *           clkpol=neg|pos initpol=low|high oebus0..oebus3=on|off
 *   global: goepol0..goepol3=low|high goesrc0, goesrc1=pin|bus
 *           zerohold=on|off; pull=up|down|keeper|float (not on the ZE);
 *           ZE: oscen=dynamic|on oscreset=reset|free timerout=on|off
 *           oscout=on|off timerdiv=128|1048576|1024
 *   input:  threshold=high|low; ZE: pull=... guard=on|off
 *
 * The writer lists every field of a macrocell or I/O cell that has one
 * not erased, the GLBs, the device and the inputs in full, the terms and
 * GLB inputs that are not erased and the fuses not described that are 0.
 */
#include "lc4k_cfg.h"
#include "platform.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

enum { S_MC, S_IO, S_GLB, S_GLOBAL, S_INPUT };

typedef struct {
    int scope, field;
    const char *key;
    const char *values[8];      /* NULL: no name; pull: from the die */
} field_t;

static const char *const pull_names[4] = {
    [LC4K_PULL_PULLUP] = "up", [LC4K_PULL_PULLDOWN] = "down",
    [LC4K_PULL_KEEPER] = "keeper", [LC4K_PULL_FLOAT] = "float"
};

#define PULL_VALUES {0}
static const field_t fields[] = {
    {S_MC, LC4K_MF_PT0_XOR, "xor", {"pt0", "off"}},
    {S_MC, LC4K_MF_INVERT, "invert", {"off", "on"}},
    {S_MC, LC4K_MF_CLUSTER, "cluster", {"minus2", "self", "plus1", "minus1"}},
    {S_MC, LC4K_MF_WIDE, "wide", {"plus4", "self"}},
    {S_MC, LC4K_MF_FUNC, "func", {"comb", "latch", "t", "d"}},
    {S_MC, LC4K_MF_CLOCK, "clock", {"bclk0", "bclk1", "bclk2", "bclk3", "pt1", "!pt1", "shared", "gnd"}},
    {S_MC, LC4K_MF_CE, "ce", {"pt2", "!pt2", "shared", "on"}},
    {S_MC, LC4K_MF_INIT_STATE, "init", {"set", "reset"}},
    {S_MC, LC4K_MF_INIT_SOURCE, "initsrc", {"pt3", "shared"}},
    {S_MC, LC4K_MF_ASYNC, "async", {"pt2", "off"}},
    {S_MC, LC4K_MF_PT4_OE, "pt4oe", {"on", "off"}},
    {S_MC, LC4K_MF_INPUT_REG, "inreg", {"on", "off"}},
    {S_IO, LC4K_IF_ORP, "orp", {"0", "1", "2", "3", "4", "5", "6", "7"}},
    {S_IO, LC4K_IF_ORP_MODE, "mode", {"fast", "!fast", "orm", "bypass"}},
    {S_IO, LC4K_IF_OE, "oe", {"goe0", "goe1", "goe2", "goe3", "pt4", "!pt4", "on", "off"}},
    {S_IO, LC4K_IF_SLEW, "slew", {"fast", "slow"}},
    {S_IO, LC4K_IF_DRIVE, "drive", {"od", "pp"}},
    {S_IO, LC4K_IF_THRESHOLD, "threshold", {"high", "low"}},
    {S_IO, LC4K_IF_PULL, "pull", PULL_VALUES},
    {S_IO, LC4K_IF_POWER_GUARD, "guard", {"on", "off"}},
    {S_GLB, LC4K_GF_BCLK01, "bclk01", {"inverted", "pair0", "pair1", "normal"}},
    {S_GLB, LC4K_GF_BCLK23, "bclk23", {"inverted", "pair2", "pair3", "normal"}},
    {S_GLB, LC4K_GF_CLK_POL, "clkpol", {"neg", "pos"}},
    {S_GLB, LC4K_GF_INIT_POL, "initpol", {"low", "high"}},
    {S_GLB, LC4K_GF_OE_BUS0, "oebus0", {"on", "off"}},
    {S_GLB, LC4K_GF_OE_BUS1, "oebus1", {"on", "off"}},
    {S_GLB, LC4K_GF_OE_BUS2, "oebus2", {"on", "off"}},
    {S_GLB, LC4K_GF_OE_BUS3, "oebus3", {"on", "off"}},
    {S_GLOBAL, LC4K_XF_GOE_POL0, "goepol0", {"low", "high"}},
    {S_GLOBAL, LC4K_XF_GOE_POL1, "goepol1", {"low", "high"}},
    {S_GLOBAL, LC4K_XF_GOE_POL2, "goepol2", {"low", "high"}},
    {S_GLOBAL, LC4K_XF_GOE_POL3, "goepol3", {"low", "high"}},
    {S_GLOBAL, LC4K_XF_GOE_SRC0, "goesrc0", {"pin", "bus"}},
    {S_GLOBAL, LC4K_XF_GOE_SRC1, "goesrc1", {"pin", "bus"}},
    {S_GLOBAL, LC4K_XF_ZERO_HOLD, "zerohold", {"on", "off"}},
    {S_GLOBAL, LC4K_XF_PULL, "pull", PULL_VALUES},
    {S_GLOBAL, LC4K_XF_OSC_ENABLE, "oscen", {"dynamic", "on"}},
    {S_GLOBAL, LC4K_XF_OSC_RESET, "oscreset", {"reset", "free"}},
    {S_GLOBAL, LC4K_XF_OSC_TIMER_OUT, "timerout", {"on", "off"}},
    {S_GLOBAL, LC4K_XF_OSC_OUT, "oscout", {"on", "off"}},
    {S_GLOBAL, LC4K_XF_OSC_DIV, "timerdiv", {"128", "1048576", "1024"}},
    {S_INPUT, LC4K_INF_THRESHOLD, "threshold", {"high", "low"}},
    {S_INPUT, LC4K_INF_PULL, "pull", PULL_VALUES},
    {S_INPUT, LC4K_INF_POWER_GUARD, "guard", {"on", "off"}},
};
enum { N_FIELDS = sizeof(fields) / sizeof(fields[0]) };

static int is_pull(const field_t *f)
{
    return !strcmp(f->key, "pull");
}

static int field_bits(const Lc4kDie *die, const field_t *f, int where)
{
    int n = 0;
    long b;
    while (1) {
        switch (f->scope) {
        case S_MC: b = lc4k_mc_bit(die, f->field, where, n); break;
        case S_IO: b = lc4k_io_bit(die, f->field, where, n); break;
        case S_GLB: b = lc4k_glb_bit(die, f->field, where, n); break;
        case S_GLOBAL: b = lc4k_global_bit(die, f->field, n); break;
        default: b = lc4k_input_bit(die, f->field, where, n); break;
        }
        if (b < 0) return n;
        n++;
    }
}

static int get(const uint8_t *fuses, const Lc4kDie *die, const field_t *f, int where)
{
    switch (f->scope) {
    case S_MC: return lc4k_mc_value(fuses, die, f->field, where);
    case S_IO: return lc4k_io_value(fuses, die, f->field, where);
    case S_GLB: return lc4k_glb_value(fuses, die, f->field, where);
    case S_GLOBAL: return lc4k_global_value(fuses, die, f->field);
    default: return lc4k_input_value(fuses, die, f->field, where);
    }
}

static void put(uint8_t *fuses, const Lc4kDie *die, const field_t *f, int where, int value)
{
    switch (f->scope) {
    case S_MC: lc4k_set_mc(fuses, die, f->field, where, value); break;
    case S_IO: lc4k_set_io(fuses, die, f->field, where, value); break;
    case S_GLB: lc4k_set_glb(fuses, die, f->field, where, value); break;
    case S_GLOBAL: lc4k_set_global(fuses, die, f->field, value); break;
    default: lc4k_set_input(fuses, die, f->field, where, value); break;
    }
}

static const char *value_name(const Lc4kDie *die, const field_t *f, int value)
{
    if (is_pull(f)) return pull_names[die->pull[value & 3]];
    return value >= 0 && value < 8 ? f->values[value] : NULL;
}

/* ------------------------------------------------------------------------
 * Writer
 * ------------------------------------------------------------------------ */
/* The pin of an I/O cell (kind LC4K_PAD_IO) or of CLK n / IN n in a
 * package, or NULL */
static const char *pin_of(const Lc4kPackage *package, int kind, int index)
{
    const char *found = NULL;
    for (int p = 0; package && p < package->n_pins; p++) {
        const Lc4kPin *q = &package->pins[p];
        if (q->kind != kind || q->index != index) continue;
        if (kind != LC4K_PAD_IO || !q->input_only) return q->name;
        found = q->name;
    }
    return found;
}

static void write_fields(FILE *out, const Lc4kDie *die, const uint8_t *fuses, int scope,
                         int where, const char *head, int always, const char *pin)
{
    int any = always;
    for (int i = 0; i < N_FIELDS && !any; i++) {
        const field_t *f = &fields[i];
        int n = f->scope == scope ? field_bits(die, f, where) : 0;
        if (n && get(fuses, die, f, where) != (1 << n) - 1) any = 1;
    }
    if (!any) return;
    fputs(head, out);
    for (int i = 0; i < N_FIELDS; i++) {
        const field_t *f = &fields[i];
        if (f->scope != scope || !field_bits(die, f, where)) continue;
        int v = get(fuses, die, f, where);
        const char *name = value_name(die, f, v);
        if (name) fprintf(out, " %s=%s", f->key, name);
        else fprintf(out, " %s=#%d", f->key, v);
    }
    if (pin) fprintf(out, "  # pin %s", pin);
    fputc('\n', out);
}

static int pt_zero(const Lc4kDie *die, const uint8_t *fuses, int glb, int pt)
{
    for (int gi = 0; gi < LC4K_GIS; gi++)
        for (int c = 0; c < 2; c++)
            if (fuses[lc4k_pt_fuse(die, glb, pt, gi, c)]) return 0;
    return 1;
}

static int pt_erased(const Lc4kDie *die, const uint8_t *fuses, int glb, int pt)
{
    for (int gi = 0; gi < LC4K_GIS; gi++)
        for (int c = 0; c < 2; c++)
            if (!fuses[lc4k_pt_fuse(die, glb, pt, gi, c)]) return 0;
    return 1;
}

static void glb_name(int glb, char *out, size_t size)
{
    snprintf(out, size, "%c%s", 'A' + glb % 16, glb >= 16 ? "X" : "");
}

int lc4k_cfg_write(FILE *out, const Lc4kDevice *device, const Lc4kPackage *package,
                   const uint8_t *fuses)
{
    const Lc4kDie *die = device->die;
    char name[48], head[64];
    int cells = die->n_glbs * LC4K_MCS, zero = 0, all = 0;
    lc4k_part_name(device, package, name, sizeof(name));
    fprintf(out, "# %s: %d GLBs, %d x %d fuses\n", die->name, die->n_glbs, die->rows, die->cols);
    fprintf(out, "device %s\n", name);
    for (int glb = 0; glb < die->n_glbs; glb++)
        for (int pt = 0; pt < LC4K_PTS; pt++, all++) zero += pt_zero(die, fuses, glb, pt);
    int fill = zero * 2 > all;
    if (fill) fprintf(out, "fill pt 0\n");
    write_fields(out, die, fuses, S_GLOBAL, 0, "global", 1, NULL);
    for (int i = 0; i < die->n_inputs; i++) {
        const Lc4kInput *in = &die->inputs[i];
        snprintf(head, sizeof(head), "input %s%d", in->kind == LC4K_PAD_CLK ? "CLK" : "IN", in->index);
        write_fields(out, die, fuses, S_INPUT, i, head, 1, pin_of(package, in->kind, in->index));
    }
    for (int glb = 0; glb < die->n_glbs; glb++) {
        char g[8];
        glb_name(glb, g, sizeof(g));
        snprintf(head, sizeof(head), "glb %s", g);
        write_fields(out, die, fuses, S_GLB, glb, head, 1, NULL);
    }
    for (int glb = 0; glb < die->n_glbs; glb++) {
        char g[8];
        glb_name(glb, g, sizeof(g));
        for (int gi = 0; gi < LC4K_GIS; gi++) {
            const Lc4kGiFuse *o = lc4k_gi_options(die, glb, gi);
            int any = 0;
            for (int k = 0; k < die->gi_mux; k++) any |= !fuses[lc4k_fuse(die, o[k].row, o[k].col)];
            if (!any) continue;
            fprintf(out, "gi %s %d", g, gi);
            for (int k = 0; k < die->gi_mux; k++) {
                if (fuses[lc4k_fuse(die, o[k].row, o[k].col)]) continue;
                char s[16];
                lc4k_source_name(o[k].src, s, sizeof(s));
                fprintf(out, " %s", s);
            }
            fputc('\n', out);
        }
    }
    for (int cell = 0; cell < cells; cell++) {
        char c[16];
        lc4k_cell_name(cell, c, sizeof(c));
        snprintf(head, sizeof(head), "mc %s", c);
        write_fields(out, die, fuses, S_MC, cell, head, 0, NULL);
        if (lc4k_has_io(die, cell)) {
            snprintf(head, sizeof(head), "io %s", c);
            write_fields(out, die, fuses, S_IO, cell, head, 0, pin_of(package, LC4K_PAD_IO, cell));
        }
    }
    static const char *const shared[3] = { "init", "clock", "oe" };
    for (int glb = 0; glb < die->n_glbs; glb++) {
        for (int pt = 0; pt < LC4K_PTS; pt++) {
            int z = pt_zero(die, fuses, glb, pt), e = pt_erased(die, fuses, glb, pt);
            if (fill ? z : e) continue;
            char where[24], c[16];
            if (pt < LC4K_PT_INIT) {
                lc4k_cell_name(glb * LC4K_MCS + pt / 5, c, sizeof(c));
                snprintf(where, sizeof(where), "%s %d", c, pt % 5);
            } else {
                glb_name(glb, c, sizeof(c));
                snprintf(where, sizeof(where), "%s %s", c, shared[pt - LC4K_PT_INIT]);
            }
            fprintf(out, "pt %s", where);
            if (z) fputs(" 0", out);
            else if (e) fputs(" 1", out);
            else
                for (int gi = 0; gi < LC4K_GIS; gi++)
                    for (int cpl = 0; cpl < 2; cpl++)
                        if (!fuses[lc4k_pt_fuse(die, glb, pt, gi, cpl)])
                            fprintf(out, " %si%d", cpl ? "!" : "", gi);
            fputc('\n', out);
        }
    }
    uint8_t *known = malloc((size_t)lc4k_n_fuses(die));
    if (!known) return 0;
    lc4k_known_fuses(die, known);
    for (long f = 0; f < lc4k_n_fuses(die); f++)
        if (!known[f] && !fuses[f]) fprintf(out, "fuse %ld 0\n", f);
    free(known);
    return !ferror(out);
}

/* ------------------------------------------------------------------------
 * Reader
 * ------------------------------------------------------------------------ */
typedef struct {
    const char *file;
    int line;
    char *error;
    size_t size;
    const Lc4kDevice *device;
    const Lc4kPackage *package;
    uint8_t *fuses;
    int pts_written;
} reader_t;

static int fail(reader_t *r, const char *format, ...)
{
    char text[200];
    va_list ap;
    va_start(ap, format);
    vsnprintf(text, sizeof(text), format, ap);
    va_end(ap);
    snprintf(r->error, r->size, "%s:%d: %s", r->file, r->line, text);
    return 0;
}

static int parse_glb(const Lc4kDie *die, const char *s, int *glb, const char **end)
{
    int c = toupper((unsigned char)*s);
    if (c < 'A' || c > 'P') return 0;
    int g = c - 'A';
    s++;
    if (*s == 'X' || *s == 'x') {
        g += 16;
        s++;
    }
    if (g >= die->n_glbs) return 0;
    *glb = g;
    *end = s;
    return 1;
}

static int parse_number(const char *s, int *value, const char **end)
{
    if (!isdigit((unsigned char)*s)) return 0;
    long v = 0;
    while (isdigit((unsigned char)*s)) {
        v = v * 10 + (*s++ - '0');
        if (v > 1000000000L) return 0;
    }
    *value = (int)v;
    *end = s;
    return 1;
}

static int parse_cell(const Lc4kDie *die, const char *s, int *cell)
{
    int glb, mc;
    if (!parse_glb(die, s, &glb, &s) || !parse_number(s, &mc, &s) || *s || mc >= LC4K_MCS) return 0;
    *cell = glb * LC4K_MCS + mc;
    return 1;
}

static int parse_input(const Lc4kDie *die, const char *s, int *input)
{
    int n;
    const char *end;
    if (!strncasecmp(s, "CLK", 3) && parse_number(s + 3, &n, &end) && !*end && n < 4) {
        *input = n;
        return 1;
    }
    if (!strncasecmp(s, "IN", 2) && parse_number(s + 2, &n, &end) && !*end && 4 + n < die->n_inputs) {
        *input = 4 + n;
        return 1;
    }
    return 0;
}

static int parse_source(const Lc4kDie *die, const char *s, int *src)
{
    int input, cell;
    char text[32];
    if (!strcasecmp(s, "none")) {
        *src = LC4K_SRC_NONE;
        return 1;
    }
    if (parse_input(die, s, &input)) {
        *src = input < 4 ? LC4K_SRC_CLK | input : LC4K_SRC_IN | (input - 4);
        return 1;
    }
    size_t n = strlen(s);
    if (n >= sizeof(text)) return 0;
    memcpy(text, s, n + 1);
    if (n > 4 && !strcasecmp(text + n - 4, ".pin")) {
        text[n - 4] = 0;
        if (!parse_cell(die, text, &cell)) return 0;
        *src = LC4K_SRC_IO | cell;
        return 1;
    }
    if (!parse_cell(die, text, &cell)) return 0;
    *src = LC4K_SRC_MC | cell;
    return 1;
}

static int settings(reader_t *r, int scope, int where, char **tokens, int n)
{
    const Lc4kDie *die = r->device->die;
    for (int t = 0; t < n; t++) {
        char *eq = strchr(tokens[t], '=');
        if (!eq) return fail(r, "expected name=value, found %s", tokens[t]);
        *eq = 0;
        const char *value = eq + 1;
        const field_t *f = NULL;
        for (int i = 0; i < N_FIELDS && !f; i++)
            if (fields[i].scope == scope && !strcasecmp(fields[i].key, tokens[t])) f = &fields[i];
        if (!f) return fail(r, "unknown setting %s", tokens[t]);
        int bits = field_bits(die, f, where);
        if (!bits) return fail(r, "%s has no setting %s", die->name, tokens[t]);
        int v = -1;
        const char *end;
        if (*value == '#') {
            if (!parse_number(value + 1, &v, &end) || *end || v >= 1 << bits)
                return fail(r, "bad raw value %s", value);
        } else {
            for (int k = 0; k < 1 << bits && v < 0; k++) {
                const char *name = value_name(die, f, k);
                if (name && !strcasecmp(name, value)) v = k;
            }
            if (v < 0) return fail(r, "unknown value %s=%s", f->key, value);
        }
        put(r->fuses, die, f, where, v);
    }
    return 1;
}

/* The GLB input of glb that reads src: one that selects it already, else
 * the first unused one that can. */
static int input_for(reader_t *r, int glb, int src)
{
    const Lc4kDie *die = r->device->die;
    for (int gi = 0; gi < LC4K_GIS; gi++)
        if (lc4k_gi_source(r->fuses, die, glb, gi) == src) return gi;
    for (int gi = 0; gi < LC4K_GIS; gi++) {
        if (lc4k_gi_source(r->fuses, die, glb, gi) != LC4K_SRC_NONE) continue;
        int used = 0;
        for (int pt = 0; pt < LC4K_PTS && !used; pt++)
            for (int c = 0; c < 2; c++)
                if (!r->fuses[lc4k_pt_fuse(die, glb, pt, gi, c)] && !pt_zero(die, r->fuses, glb, pt))
                    used = 1;
        if (!used && lc4k_set_gi(r->fuses, die, glb, gi, src)) return gi;
    }
    return -1;
}

static int term(reader_t *r, char **tokens, int n)
{
    const Lc4kDie *die = r->device->die;
    int glb, pt, cell, k;
    const char *end;
    static const char *const shared[3] = { "init", "clock", "oe" };
    if (n < 3) return fail(r, "pt needs a place and literals");
    if (parse_cell(die, tokens[0], &cell)) {
        if (!parse_number(tokens[1], &k, &end) || *end || k > 4) return fail(r, "bad term %s", tokens[1]);
        glb = cell / LC4K_MCS;
        pt = 5 * (cell % LC4K_MCS) + k;
    } else if (parse_glb(die, tokens[0], &glb, &end) && !*end) {
        pt = -1;
        for (int i = 0; i < 3; i++)
            if (!strcasecmp(tokens[1], shared[i])) pt = LC4K_PT_INIT + i;
        if (pt < 0) return fail(r, "bad shared term %s", tokens[1]);
    } else {
        return fail(r, "bad term place %s", tokens[0]);
    }
    if (n == 3 && (!strcmp(tokens[2], "0") || !strcmp(tokens[2], "1"))) {
        for (int gi = 0; gi < LC4K_GIS; gi++)
            for (int c = 0; c < 2; c++)
                r->fuses[lc4k_pt_fuse(die, glb, pt, gi, c)] = (uint8_t)(tokens[2][0] - '0');
        return 1;
    }
    for (int gi = 0; gi < LC4K_GIS; gi++)
        for (int c = 0; c < 2; c++) r->fuses[lc4k_pt_fuse(die, glb, pt, gi, c)] = 1;
    for (int t = 2; t < n; t++) {
        const char *s = tokens[t];
        int cpl = *s == '!', gi, src;
        s += cpl;
        if ((*s == 'i' || *s == 'I') && parse_number(s + 1, &gi, &end) && !*end) {
            if (gi >= LC4K_GIS) return fail(r, "no GLB input %d", gi);
        } else if (parse_source(die, s, &src) && src != LC4K_SRC_NONE) {
            gi = input_for(r, glb, src);
            if (gi < 0) return fail(r, "no GLB input of %c can read %s", 'A' + glb, s);
        } else {
            return fail(r, "bad literal %s", tokens[t]);
        }
        r->fuses[lc4k_pt_fuse(die, glb, pt, gi, cpl)] = 0;
    }
    return 1;
}

static int statement(reader_t *r, char **tokens, int n)
{
    const char *kw = tokens[0];
    int where;
    const char *end;
    if (!strcasecmp(kw, "device")) {
        if (n != 2 || r->device) return fail(r, "device once, with one name");
        r->device = lc4k_device_by_name(tokens[1], 0, &r->package);
        if (!r->device) return fail(r, "unknown device %s", tokens[1]);
        size_t count = (size_t)lc4k_n_fuses(r->device->die);
        r->fuses = malloc(count);
        if (!r->fuses) return fail(r, "out of memory");
        memset(r->fuses, 1, count);
        return 1;
    }
    if (!r->device) return fail(r, "device first");
    const Lc4kDie *die = r->device->die;
    if (!strcasecmp(kw, "fill")) {
        if (n != 3 || strcasecmp(tokens[1], "pt") || strcmp(tokens[2], "0") || r->pts_written)
            return fail(r, "fill pt 0, before the terms");
        for (int glb = 0; glb < die->n_glbs; glb++)
            for (int pt = 0; pt < LC4K_PTS; pt++)
                for (int gi = 0; gi < LC4K_GIS; gi++)
                    for (int c = 0; c < 2; c++) r->fuses[lc4k_pt_fuse(die, glb, pt, gi, c)] = 0;
        return 1;
    }
    if (!strcasecmp(kw, "global")) return settings(r, S_GLOBAL, 0, tokens + 1, n - 1);
    if (n < 2) return fail(r, "%s needs a place", kw);
    if (!strcasecmp(kw, "glb")) {
        if (!parse_glb(die, tokens[1], &where, &end) || *end) return fail(r, "bad GLB %s", tokens[1]);
        return settings(r, S_GLB, where, tokens + 2, n - 2);
    }
    if (!strcasecmp(kw, "input")) {
        if (!parse_input(die, tokens[1], &where)) return fail(r, "bad input %s", tokens[1]);
        return settings(r, S_INPUT, where, tokens + 2, n - 2);
    }
    if (!strcasecmp(kw, "mc") || !strcasecmp(kw, "io")) {
        if (!parse_cell(die, tokens[1], &where)) return fail(r, "bad macrocell %s", tokens[1]);
        if (kw[0] == 'i' && !lc4k_has_io(die, where)) return fail(r, "%s has no I/O cell", tokens[1]);
        return settings(r, kw[0] == 'm' ? S_MC : S_IO, where, tokens + 2, n - 2);
    }
    if (!strcasecmp(kw, "gi")) {
        int glb, gi, src;
        if (n < 4 || !parse_glb(die, tokens[1], &glb, &end) || *end ||
            !parse_number(tokens[2], &gi, &end) || *end || gi >= LC4K_GIS)
            return fail(r, "gi <GLB> <input> <source>...");
        const Lc4kGiFuse *o = lc4k_gi_options(die, glb, gi);
        for (int k = 0; k < die->gi_mux; k++) r->fuses[lc4k_fuse(die, o[k].row, o[k].col)] = 1;
        for (int t = 3; t < n; t++) {
            if (!parse_source(die, tokens[t], &src)) return fail(r, "bad source %s", tokens[t]);
            if (src == LC4K_SRC_NONE) continue;
            int found = 0;
            for (int k = 0; k < die->gi_mux; k++)
                if (o[k].src == src) {
                    r->fuses[lc4k_fuse(die, o[k].row, o[k].col)] = 0;
                    found = 1;
                }
            if (!found) return fail(r, "GLB input %d cannot select %s", gi, tokens[t]);
        }
        return 1;
    }
    if (!strcasecmp(kw, "pt")) {
        r->pts_written = 1;
        return term(r, tokens + 1, n - 1);
    }
    if (!strcasecmp(kw, "fuse")) {
        int f, v;
        if (n != 3 || !parse_number(tokens[1], &f, &end) || *end || f >= lc4k_n_fuses(die) ||
            !parse_number(tokens[2], &v, &end) || *end || v > 1)
            return fail(r, "fuse <n> 0|1");
        r->fuses[f] = (uint8_t)v;
        return 1;
    }
    return fail(r, "unknown statement %s", kw);
}

int lc4k_cfg_read(const char *text, const char *file, uint8_t **fuses,
                  const Lc4kDevice **device, const Lc4kPackage **package,
                  char *error, size_t size)
{
    reader_t r = { file, 0, error, size, NULL, NULL, NULL, 0 };
    const char *s = text;
    int ok = 1;
    while (ok && *s) {
        const char *eol = strchr(s, '\n');
        size_t len = eol ? (size_t)(eol - s) : strlen(s);
        char *line = malloc(len + 1);
        char *tokens[256];
        int n = 0;
        r.line++;
        if (!line) {
            ok = fail(&r, "out of memory");
            break;
        }
        memcpy(line, s, len);
        line[len] = 0;
        for (char *t = strtok(line, " \t\r"); t; t = strtok(NULL, " \t\r")) {
            if (t[0] == '#' && !isdigit((unsigned char)t[1])) break;
            if (n == 256) {
                ok = fail(&r, "line too long");
                break;
            }
            tokens[n++] = t;
        }
        if (ok && n) ok = statement(&r, tokens, n);
        free(line);
        s += len + (eol != NULL);
    }
    if (ok && !r.device) ok = fail(&r, "no device statement");
    if (!ok) {
        free(r.fuses);
        return 0;
    }
    *fuses = r.fuses;
    *device = r.device;
    *package = r.package;
    return 1;
}
