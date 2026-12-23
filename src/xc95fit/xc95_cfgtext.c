/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_cfgtext.c - the text form of an XC9500XL or XC9500 configuration.
 *
 * One statement per line, '#' starts a comment:
 *
 *   device <part>                      xc95144xl-10-tq100, xc9572-15-pc84
 *   global <setting>...                XL: fclk0..fclk2, foe0..foe3,
 *                                      term=keeper|float; XC9500:
 *                                      fclk0..fclk2=none|gclk0..gclk2,
 *                                      foe0..foe3=none|goe0..goe3,
 *                                      fclk0inv.., foe0inv..; both: fsrinv,
 *                                      usercode=0x...
 *   fb <n> <setting>...                enable, export_enable,
 *                                      pullup_disable, read_prot, write_prot,
 *                                      read_prot_b (XC9500)
 *   input <fb> <im> <source>           block input im selects
 *                                      none, pad FB3_5, mc FB3_5 (XL),
 *                                      uim or fbk FB3_5 (XC9500)
 *                                      (raw <n>: selector fuses as a number)
 *   uim <fb> <im> <FBb_m>...|none      XC9500: the macrocells in the wired
 *                                      AND of block input im (all of them
 *                                      when not given)
 *   ibuf <FBb_m> [#<n>]                XC95288: the input buffer fuses of
 *                                      the pad programmed (#1, #2: only
 *                                      copy 0 or 1)
 *   mc <FBb_m> <setting>...            macrocell fields (below)
 *   pt <FBb_m> <n> <literal>...        inputs of product term n
 *
 * A setting is "name=value" for a multiplexer field, "name" alone for a
 * single fuse that is set, or "name=#<number>" for the raw fuse value of
 * any field (the first fuse is the most significant bit). Macrocell
 * fields: pt0..pt4=none|sum|export|special, pt0hp..pt4hp, sumhp, inv,
 * up=sum|export, down=sum|export (what the terms coming from the
 * macrocell below and above go to), dir=up|down (where this macrocell's
 * export chain goes), clk=fclk0|fclk1|fclk2|pt, clkinv, ce=none|pt2|pt3,
 * rst=pt|fsr, set=pt|fsr, reg=dff|tff, init, out=comb|ff,
 * oe=pt|foe0..foe3, oeinv, gnd, slew=fast|slow; on the XC9500 without
 * clkinv, ce and oeinv, and with ioboe=gnd|vcc|oe and uimoe=gnd|vcc|oe
 * (the output enable of the pad and of the interconnect output: off, on
 * or that of oe) and uiminv.
 *
 * A literal of a product term is "i<im>" or "!i<im>" for block input im,
 * or a source "pad:FB3_5", "mc:FB3_5", "fbk:FB3_5" (complemented
 * "!pad:FB3_5"); a source takes the block input that already selects it,
 * else the first free block input that can. On the XC9500 "mc:" is a
 * block input that reads the wired AND of that macrocell alone. "1"
 * stands for a term without inputs. Every field not named is 0: the fuses
 * are erased.
 *
 * The writer emits the explicit form: inputs as "input" lines and
 * literals as block inputs, multiplexer fields by name and raw values
 * where a combination has no name.
 */
#include "xc95_cfg.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static const char *const value_names[XC95_V_COUNT] = {
    [XC95_V_NONE] = "none", [XC95_V_PT] = "pt", [XC95_V_PT2] = "pt2", [XC95_V_PT3] = "pt3",
    [XC95_V_FCLK0] = "fclk0", [XC95_V_FCLK1] = "fclk1", [XC95_V_FCLK2] = "fclk2",
    [XC95_V_FOE0] = "foe0", [XC95_V_FOE1] = "foe1", [XC95_V_FOE2] = "foe2",
    [XC95_V_FOE3] = "foe3", [XC95_V_FSR] = "fsr", [XC95_V_SUM] = "sum",
    [XC95_V_EXPORT] = "export", [XC95_V_SPECIAL] = "special", [XC95_V_UP] = "up",
    [XC95_V_DOWN] = "down", [XC95_V_COMB] = "comb", [XC95_V_FF] = "ff", [XC95_V_DFF] = "dff",
    [XC95_V_TFF] = "tff", [XC95_V_FAST] = "fast", [XC95_V_SLOW] = "slow",
    [XC95_V_FLOAT] = "float", [XC95_V_KEEPER] = "keeper", [XC95_V_GND] = "gnd",
    [XC95_V_VCC] = "vcc", [XC95_V_OE_MUX] = "oe", [XC95_V_GCLK0] = "gclk0",
    [XC95_V_GCLK1] = "gclk1", [XC95_V_GCLK2] = "gclk2", [XC95_V_GOE0] = "goe0",
    [XC95_V_GOE1] = "goe1", [XC95_V_GOE2] = "goe2", [XC95_V_GOE3] = "goe3",
};

typedef struct {
    const char *file;
    int line;
    char *err;
    size_t err_size;
} Reader;

static int fail(Reader *r, const char *format, ...)
{
    char text[200];
    va_list ap;
    va_start(ap, format);
    vsnprintf(text, sizeof(text), format, ap);
    va_end(ap);
    snprintf(r->err, r->err_size, "%s:%d: %s", r->file, r->line, text);
    return 0;
}

static int parse_number(const char *text, unsigned long *value)
{
    char *end;
    errno = 0;
    *value = strtoul(text, &end, 0);
    return *text && !*end && !errno;
}

/* "name", "name=value" or "name=#raw" into the raw value of a field. */
static int parse_setting(Reader *r, const Xc95Field *field, const char *name,
                         const char *value, uint32_t *out)
{
    unsigned long n;
    if (!field->n_bits) return fail(r, "the device has no field '%s'", name);
    if (!value) {
        if (field->n_bits != 1 || field->n_choices)
            return fail(r, "'%s' needs a value", name);
        *out = 1;
        return 1;
    }
    if (*value == '#') {
        if (!parse_number(value + 1, &n) || (field->n_bits < 32 && n >> field->n_bits))
            return fail(r, "bad raw value '%s' of '%s'", value, name);
        *out = (uint32_t)n;
        return 1;
    }
    if (field->n_choices) {
        for (int v = 0; v < XC95_V_COUNT; v++) {
            if (!value_names[v] || strcmp(value, value_names[v])) continue;
            long bits = xc95_field_choice(field, v);
            if (bits < 0) break;
            *out = (uint32_t)bits;
            return 1;
        }
        return fail(r, "'%s' cannot be '%s'", name, value);
    }
    if (!parse_number(value, &n) || (field->n_bits < 32 && n >> field->n_bits))
        return fail(r, "bad value '%s' of '%s'", value, name);
    *out = (uint32_t)n;
    return 1;
}

static int settings(Reader *r, char **tokens, int n, const Xc95FieldDesc *desc, int count,
                    const Xc95Field *(*lookup)(const Xc95Device *, int),
                    const Xc95Device *device, uint32_t *fields)
{
    for (int i = 0; i < n; i++) {
        char *value = strchr(tokens[i], '=');
        if (value) *value++ = '\0';
        /* the field of that name the device has, else the first */
        int id = count;
        for (int k = count - 1; k >= 0; k--)
            if (!strcmp(desc[k].name, tokens[i]) && (id == count || lookup(device, k)->n_bits)) id = k;
        if (id == count) return fail(r, "unknown setting '%s'", tokens[i]);
        if (!parse_setting(r, lookup(device, id), tokens[i], value, &fields[id])) return 0;
    }
    return 1;
}

/* "pad FB3_5", "mc FB3_5", "fbk FB3_5", "uim", "none" */
static int parse_source(Reader *r, const Xc95Device *d, const char *kind, const char *name,
                        int *src_kind, int *src_mc)
{
    *src_mc = 0;
    if (!strcmp(kind, "none") || !strcmp(kind, "uim")) {
        *src_kind = kind[0] == 'n' ? XC95_SRC_NONE : XC95_SRC_UIM;
        return 1;
    }
    if (!strcmp(kind, "pad")) *src_kind = XC95_SRC_IOB;
    else if (!strcmp(kind, "mc")) *src_kind = XC95_SRC_MC;
    else if (!strcmp(kind, "fbk")) *src_kind = XC95_SRC_FBK;
    else return fail(r, "unknown source '%s'", kind);
    if (!name || (*src_mc = xc95_parse_mc_name(d, name)) < 0)
        return fail(r, "bad macrocell '%s'", name ? name : "");
    return 1;
}

/* XC9500: the wired AND of block input im is macrocell mc alone */
static int uim_alone(const Xc95Config *cfg, int fb, int im, int mc)
{
    for (int src = 0; src < cfg->device->n_fbs; src++)
        if (cfg->fb[fb].uim[im][src] != (src == mc / XC95_MCS ? 1u << mc % XC95_MCS : 0)) return 0;
    return 1;
}

/* The block input of fb that selects a source, allocating a free one. */
static int source_input(Reader *r, Xc95Config *cfg, int fb, int kind, int mc)
{
    const Xc95Device *d = cfg->device;
    int n = d->family->n_imux;
    if (kind == XC95_SRC_FBK && mc / XC95_MCS != fb)
        return fail(r, "local feedback from another block"), -1;
    if (kind == XC95_SRC_MC && d->family->id == XC95_FAMILY_XC9500) {
        /* the wired AND of the macrocell alone */
        long none = xc95_imux_choice(d, 0, XC95_SRC_NONE, 0);
        for (int pass = 0; pass < 2; pass++)
            for (int im = 0; im < n; im++) {
                long uim = xc95_imux_choice(d, im, XC95_SRC_UIM, 0);
                none = xc95_imux_choice(d, im, XC95_SRC_NONE, 0);
                if (pass == 0 && cfg->fb[fb].imux[im] == uim && uim_alone(cfg, fb, im, mc)) return im;
                if (pass == 1 && uim >= 0 && cfg->fb[fb].imux[im] == none) {
                    cfg->fb[fb].imux[im] = (uint16_t)uim;
                    for (int src = 0; src < d->n_fbs; src++)
                        cfg->fb[fb].uim[im][src] = src == mc / XC95_MCS ? 1u << mc % XC95_MCS : 0;
                    return im;
                }
            }
        char name[16];
        xc95_mc_name(name, sizeof(name), mc);
        fail(r, "FB%d has no free input for mc %s", fb + 1, name);
        return -1;
    }
    for (int im = 0; im < n; im++) {
        long bits = xc95_imux_choice(d, im, kind, mc);
        if (bits >= 0 && cfg->fb[fb].imux[im] == bits) return im;
    }
    for (int im = 0; im < n; im++) {
        long bits = xc95_imux_choice(d, im, kind, mc);
        if (bits >= 0 && cfg->fb[fb].imux[im] == xc95_imux_choice(d, im, XC95_SRC_NONE, 0)) {
            cfg->fb[fb].imux[im] = (uint16_t)bits;
            return im;
        }
    }
    char name[16];
    xc95_mc_name(name, sizeof(name), mc);
    fail(r, "FB%d has no free input that can select %s %s", fb + 1,
         kind == XC95_SRC_IOB ? "pad" : kind == XC95_SRC_FBK ? "fbk" : "mc", name);
    return -1;
}

static int literal(Reader *r, Xc95Config *cfg, int fb, const char *text, Xc95Term *term)
{
    int negative = *text == '!';
    if (negative) text++;
    int im;
    const char *colon = strchr(text, ':');
    if (colon) {
        char kind[8];
        size_t len = (size_t)(colon - text);
        if (len >= sizeof(kind)) return fail(r, "bad literal '%s'", text);
        memcpy(kind, text, len);
        kind[len] = '\0';
        int src_kind, src_mc;
        if (!strcmp(kind, "none") || !strcmp(kind, "uim") ||
            !parse_source(r, cfg->device, kind, colon + 1, &src_kind, &src_mc))
            return fail(r, "bad literal '%s'", text);
        if ((im = source_input(r, cfg, fb, src_kind, src_mc)) < 0) return 0;
    } else {
        unsigned long n;
        if (text[0] != 'i' || !parse_number(text + 1, &n) ||
            n >= (unsigned long)cfg->device->family->n_imux)
            return fail(r, "bad literal '%s'", text);
        im = (int)n;
    }
    if (negative) term->neg |= 1ull << im;
    else term->pos |= 1ull << im;
    return 1;
}

static int statement(Reader *r, Xc95Config *cfg, char **tok, int n)
{
    const Xc95Device *d = cfg->device;
    if (!strcmp(tok[0], "device")) {
        if (d) return fail(r, "a second 'device'");
        if (n != 2) return fail(r, "'device' takes one part name");
        if (!xc95_cfg_init(cfg, tok[1], r->err, r->err_size)) {
            char text[200];
            snprintf(text, sizeof(text), "%s", r->err);
            return fail(r, "%s", text);
        }
        return 1;
    }
    if (!d) return fail(r, "'device' must come first");
    if (!strcmp(tok[0], "global"))
        return settings(r, tok + 1, n - 1, xc95_global_fields, XC95_GF_COUNT,
                        xc95_global_field, d, cfg->global);
    unsigned long fb_number, im;
    if (!strcmp(tok[0], "fb")) {
        if (n < 2 || !parse_number(tok[1], &fb_number) || fb_number < 1 ||
            fb_number > (unsigned long)d->n_fbs)
            return fail(r, "bad function block");
        return settings(r, tok + 2, n - 2, xc95_block_fields, XC95_BF_COUNT, xc95_block_field,
                        d, cfg->fb[fb_number - 1].field);
    }
    if (!strcmp(tok[0], "input")) {
        int kind, mc;
        if (n < 4 || n > 5 || !parse_number(tok[1], &fb_number) || fb_number < 1 ||
            fb_number > (unsigned long)d->n_fbs || !parse_number(tok[2], &im) ||
            im >= (unsigned long)d->family->n_imux)
            return fail(r, "'input' takes a block, a block input and a source");
        if (!strcmp(tok[3], "raw")) {
            unsigned long raw;
            const Xc95Imux *m = &d->imux[im];
            if (n != 5 || !parse_number(tok[4], &raw) || raw >> m->n_bits)
                return fail(r, "bad raw selector of block input %lu", im);
            cfg->fb[fb_number - 1].imux[im] = (uint16_t)raw;
            return 1;
        }
        if (!parse_source(r, d, tok[3], n == 5 ? tok[4] : NULL, &kind, &mc)) return 0;
        if (kind == XC95_SRC_FBK && mc / XC95_MCS != (int)fb_number - 1)
            return fail(r, "local feedback from another block");
        long bits = xc95_imux_choice(d, (int)im, kind, mc);
        if (bits < 0)
            return fail(r, "block input %lu cannot select %s %s", im, tok[3], n == 5 ? tok[4] : "");
        cfg->fb[fb_number - 1].imux[im] = (uint16_t)bits;
        return 1;
    }
    if (!strcmp(tok[0], "uim")) {
        if (d->family->id != XC95_FAMILY_XC9500) return fail(r, "the device has no wired AND");
        if (n < 4 || !parse_number(tok[1], &fb_number) || fb_number < 1 ||
            fb_number > (unsigned long)d->n_fbs || !parse_number(tok[2], &im) ||
            im >= (unsigned long)d->family->n_imux)
            return fail(r, "'uim' takes a block, a block input and macrocells");
        uint32_t *mask = cfg->fb[fb_number - 1].uim[im];
        memset(mask, 0, sizeof(cfg->fb[0].uim[0]));
        if (n == 4 && !strcmp(tok[3], "none")) return 1;
        for (int i = 3; i < n; i++) {
            int mc = xc95_parse_mc_name(d, tok[i]);
            if (mc < 0) return fail(r, "bad macrocell '%s'", tok[i]);
            mask[mc / XC95_MCS] |= 1u << mc % XC95_MCS;
        }
        return 1;
    }
    if (!strcmp(tok[0], "ibuf")) {
        int mc = n >= 2 && n <= 3 ? xc95_parse_mc_name(d, tok[1]) : -1;
        unsigned long raw = 3;
        if (mc < 0) return fail(r, "'ibuf' takes a macrocell");
        if (n == 3 && (tok[2][0] != '#' || !parse_number(tok[2] + 1, &raw) || raw > 3))
            return fail(r, "bad input buffer value '%s'", tok[2]);
        if (raw && (xc95_ibuf_fuse(d, mc, 0) < 0 || xc95_ibuf_fuse(d, mc, 1) < 0))
            return fail(r, "%s has no input buffer fuses", tok[1]);
        cfg->ibuf[mc] = (uint8_t)raw;
        return 1;
    }
    if (!strcmp(tok[0], "mc") || !strcmp(tok[0], "pt")) {
        int mc = n >= 2 ? xc95_parse_mc_name(d, tok[1]) : -1;
        if (mc < 0) return fail(r, "bad macrocell '%s'", n >= 2 ? tok[1] : "");
        Xc95McCfg *m = &cfg->fb[mc / XC95_MCS].mc[mc % XC95_MCS];
        if (!strcmp(tok[0], "mc"))
            return settings(r, tok + 2, n - 2, xc95_mc_fields, XC95_MF_COUNT, xc95_mc_field, d,
                            m->field);
        unsigned long pt;
        if (n < 4 || !parse_number(tok[2], &pt) || pt >= XC95_PTS)
            return fail(r, "'pt' takes a macrocell, a term and its literals");
        Xc95Term term = {0, 0};
        if (!(n == 4 && !strcmp(tok[3], "1")))
            for (int i = 3; i < n; i++)
                if (!literal(r, cfg, mc / XC95_MCS, tok[i], &term)) return 0;
        m->pt[pt] = term;
        return 1;
    }
    return fail(r, "unknown statement '%s'", tok[0]);
}

int xc95_cfg_read(FILE *fp, const char *file_name, Xc95Config *cfg, char *err, size_t err_size)
{
    Reader r = { file_name, 0, err, err_size };
    char line[8192];
    memset(cfg, 0, sizeof(*cfg));
    while (fgets(line, sizeof(line), fp)) {
        r.line++;
        if (!strchr(line, '\n') && !feof(fp)) return fail(&r, "line too long");
        char *hash = strchr(line, '#');
        /* '#' after '=' is a raw value, not a comment */
        while (hash && hash > line && hash[-1] == '=') hash = strchr(hash + 1, '#');
        if (hash) *hash = '\0';
        char *tok[256];
        int n = 0;
        for (char *p = strtok(line, " \t\r\n"); p; p = strtok(NULL, " \t\r\n")) {
            if (n == 256) return fail(&r, "too many words");
            tok[n++] = p;
        }
        if (n && !statement(&r, cfg, tok, n)) return 0;
    }
    if (!cfg->device) {
        r.line = 0;
        return fail(&r, "no 'device'");
    }
    return 1;
}

/* A field as a setting; nothing for an erased single fuse. */
static void write_setting(FILE *fp, const char *name, const Xc95Field *field, uint32_t bits,
                          int always)
{
    if (!field->n_bits || (!bits && !always)) return;
    if (field->n_choices) {
        for (int i = 0; i < field->n_choices; i++) {
            if (field->choices[i].bits == bits && value_names[field->choices[i].value]) {
                fprintf(fp, " %s=%s", name, value_names[field->choices[i].value]);
                return;
            }
        }
        fprintf(fp, " %s=#%lu", name, (unsigned long)bits);
    } else if (field->n_bits == 1) {
        if (bits) fprintf(fp, " %s", name);
    } else {
        fprintf(fp, " %s=0x%lx", name, (unsigned long)bits);
    }
}

static int mc_used(const Xc95McCfg *m)
{
    for (int i = 0; i < XC95_PTS; i++)
        if (m->pt[i].pos || m->pt[i].neg) return 1;
    for (int i = 0; i < XC95_MF_COUNT; i++)
        if (m->field[i]) return 1;
    return 0;
}

void xc95_cfg_write(FILE *fp, const Xc95Config *cfg)
{
    const Xc95Device *d = cfg->device;
    fprintf(fp, "device %s\n", cfg->part);
    fprintf(fp, "global");
    for (int id = 0; id < XC95_GF_COUNT; id++)
        write_setting(fp, xc95_global_fields[id].name, xc95_global_field(d, id), cfg->global[id],
                      id == XC95_GF_TERM);
    fprintf(fp, "\n");
    for (int fb = 0; fb < d->n_fbs; fb++) {
        const Xc95FbCfg *b = &cfg->fb[fb];
        fprintf(fp, "\nfb %d", fb + 1);
        for (int id = 0; id < XC95_BF_COUNT; id++)
            write_setting(fp, xc95_block_fields[id].name, xc95_block_field(d, id), b->field[id], 0);
        fprintf(fp, "\n");
        for (int im = 0; im < d->family->n_imux; im++) {
            const Xc95Imux *m = &d->imux[im];
            if (b->imux[im] == xc95_imux_choice(d, im, XC95_SRC_NONE, 0)) continue;
            int i = 0;
            while (i < m->n_choices && m->choices[i].bits != b->imux[im]) i++;
            if (i == m->n_choices) {
                /* not a combination of the multiplexer: kept as is */
                fprintf(fp, "input %d %d raw %u\n", fb + 1, im, b->imux[im]);
                continue;
            }
            char name[16];
            int kind = m->choices[i].kind;
            if (kind == XC95_SRC_UIM) {
                fprintf(fp, "input %d %d uim\n", fb + 1, im);
                continue;
            }
            xc95_mc_name(name, sizeof(name), m->choices[i].mc + (kind == XC95_SRC_FBK ? fb * XC95_MCS : 0));
            fprintf(fp, "input %d %d %s %s\n", fb + 1, im,
                    kind == XC95_SRC_IOB ? "pad" : kind == XC95_SRC_FBK ? "fbk" : "mc", name);
        }
        for (int im = 0; d->family->id == XC95_FAMILY_XC9500 && im < d->family->n_imux; im++) {
            int all = 1, any = 0;
            for (int src = 0; src < d->n_fbs; src++) {
                all &= b->uim[im][src] == XC95_UIM_ALL;
                any |= b->uim[im][src] != 0;
            }
            if (all) continue;
            fprintf(fp, "uim %d %d", fb + 1, im);
            if (!any) fprintf(fp, " none");
            for (int mc = 0; mc < d->n_fbs * XC95_MCS; mc++) {
                if (!(b->uim[im][mc / XC95_MCS] >> mc % XC95_MCS & 1)) continue;
                char name[16];
                xc95_mc_name(name, sizeof(name), mc);
                fprintf(fp, " %s", name);
            }
            fprintf(fp, "\n");
        }
        for (int mc = 0; mc < XC95_MCS; mc++) {
            const Xc95McCfg *m = &b->mc[mc];
            if (!mc_used(m)) continue;
            char name[16];
            xc95_mc_name(name, sizeof(name), fb * XC95_MCS + mc);
            fprintf(fp, "mc %s", name);
            for (int id = 0; id < XC95_MF_COUNT; id++) {
                const Xc95Field *field = xc95_mc_field(d, id);
                write_setting(fp, xc95_mc_fields[id].name, field, m->field[id], field->n_choices > 0);
            }
            fprintf(fp, "\n");
            for (int pt = 0; pt < XC95_PTS; pt++) {
                if (!m->pt[pt].pos && !m->pt[pt].neg) continue;
                fprintf(fp, "pt %s %d", name, pt);
                for (int im = 0; im < d->family->n_imux; im++) {
                    if (m->pt[pt].pos >> im & 1) fprintf(fp, " i%d", im);
                    if (m->pt[pt].neg >> im & 1) fprintf(fp, " !i%d", im);
                }
                fprintf(fp, "\n");
            }
        }
    }
    int first = 1;
    for (int mc = 0; mc < d->n_fbs * XC95_MCS; mc++) {
        if (!cfg->ibuf[mc]) continue;
        char name[16];
        xc95_mc_name(name, sizeof(name), mc);
        fprintf(fp, "%sibuf %s", first ? "\n" : "", name);
        if (cfg->ibuf[mc] != 3) fprintf(fp, " #%u", cfg->ibuf[mc]);
        fprintf(fp, "\n");
        first = 0;
    }
}
