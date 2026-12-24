/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_simout.c - the Verilog netlist (.vo) and SDF file (.sdo) of a
 * fitted XC9500XL or XC9500 design; see xc95_simout.h.
 *
 * The netlist is built from the timing model (xc95_timing.h), which is
 * built from the device configuration, so that it simulates the device as
 * programmed. Its cells are those of xc95xl_cells.v; each instance is one
 * element of the device, and the SDF file gives it the delay the path
 * delay report counts for it, so that the delays along a path add up to
 * the reported one.
 */
#include "xc95_simout.h"

#include "cli.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *s;
    size_t n, cap;
} Buf;

static void add(Buf *b, const char *fmt, ...)
{
    va_list ap;
    for (;;) {
        va_start(ap, fmt);
        int need = vsnprintf(b->s ? b->s + b->n : NULL, b->s ? b->cap - b->n : 0, fmt, ap);
        va_end(ap);
        if (need < 0) return;
        if (b->s && b->n + (size_t)need < b->cap) {
            b->n += (size_t)need;
            return;
        }
        size_t cap = b->cap ? b->cap * 2 : 4096;
        while (cap <= b->n + (size_t)need) cap *= 2;
        char *s = realloc(b->s, cap);
        if (!s) {
            fprintf(stderr, "xc95fit: out of memory\n");
            exit(2);
        }
        b->s = s;
        b->cap = cap;
    }
}

typedef struct {
    XTiming *t;
    int with_sdf;
    Buf decl, body, timing;
    unsigned char pin_in[XT_MAX_SLOTS + 1], pin_out[XT_MAX_SLOTS + 1];
    char *port[XT_MAX_SLOTS + 1];   /* per pin */
    unsigned char glob_made[8];
    unsigned char uim_made[XC95_MAX_FBS][XC95_MAX_IMUX];
    unsigned char drv_made[XT_MAX_SLOTS], oe_made[XT_MAX_SLOTS];
} Ctx;

/* Verilog and SystemVerilog keywords: a name equal to one is written as
 * an escaped identifier. */
static const char *const keywords[] = {
    "accept_on", "alias", "always", "always_comb", "always_ff", "always_latch", "and", "assert",
    "assign", "assume", "automatic", "before", "begin", "bind", "bins", "binsof", "bit", "break",
    "buf", "bufif0", "bufif1", "byte", "case", "casex", "casez", "cell", "chandle", "checker",
    "class", "clocking", "cmos", "config", "const", "constraint", "context", "continue", "cover",
    "covergroup", "coverpoint", "cross", "deassign", "default", "defparam", "design", "disable",
    "dist", "do", "edge", "else", "end", "endcase", "endchecker", "endclass", "endclocking",
    "endconfig", "endfunction", "endgenerate", "endgroup", "endinterface", "endmodule",
    "endpackage", "endprimitive", "endprogram", "endproperty", "endspecify", "endsequence",
    "endtable", "endtask", "enum", "event", "eventually", "expect", "export", "extends", "extern",
    "final", "first_match", "for", "force", "foreach", "forever", "fork", "forkjoin", "function",
    "generate", "genvar", "global", "highz0", "highz1", "if", "iff", "ifnone", "ignore_bins",
    "illegal_bins", "implements", "implies", "import", "incdir", "include", "initial", "inout",
    "input", "inside", "instance", "int", "integer", "interconnect", "interface", "intersect",
    "join", "join_any", "join_none", "large", "let", "liblist", "library", "local", "localparam",
    "logic", "longint", "macromodule", "matches", "medium", "modport", "module", "nand",
    "negedge", "nettype", "new", "nexttime", "nmos", "nor", "noshowcancelled", "not", "notif0",
    "notif1", "null", "or", "output", "package", "packed", "parameter", "pmos", "posedge",
    "primitive", "priority", "program", "property", "protected", "pull0", "pull1", "pulldown",
    "pullup", "pulsestyle_ondetect", "pulsestyle_onevent", "pure", "rand", "randc", "randcase",
    "randsequence", "rcmos", "real", "realtime", "ref", "reg", "reject_on", "release", "repeat",
    "restrict", "return", "rnmos", "rpmos", "rtran", "rtranif0", "rtranif1", "s_always",
    "s_eventually", "s_nexttime", "s_until", "s_until_with", "scalared", "sequence", "shortint",
    "shortreal", "showcancelled", "signed", "small", "soft", "solve", "specify", "specparam",
    "static", "string", "strong", "strong0", "strong1", "struct", "super", "supply0", "supply1",
    "sync_accept_on", "sync_reject_on", "table", "tagged", "task", "this", "throughout", "time",
    "timeprecision", "timeunit", "tran", "tranif0", "tranif1", "tri", "tri0", "tri1", "triand",
    "trior", "trireg", "type", "typedef", "union", "unique", "unique0", "unsigned", "until",
    "until_with", "untyped", "use", "uwire", "var", "vectored", "virtual", "void", "wait",
    "wait_order", "wand", "weak", "weak0", "weak1", "while", "wildcard", "wire", "with", "within",
    "wor", "xnor", "xor", NULL
};

/* a design name as a Verilog identifier: as it is when it is a simple
 * identifier and no keyword, else escaped ("\name ") */
static char *ident(const char *name)
{
    int simple = (name[0] == '_' || (name[0] >= 'A' && name[0] <= 'Z') ||
                  (name[0] >= 'a' && name[0] <= 'z'));
    for (const char *p = name; *p && simple; p++)
        simple = *p == '_' || *p == '$' || (*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') ||
                 (*p >= 'a' && *p <= 'z');
    for (int i = 0; keywords[i] && simple; i++)
        if (!strcmp(name, keywords[i])) simple = 0;
    char *s = malloc(strlen(name) + 3);
    if (!s) exit(2);
    if (simple) {
        strcpy(s, name);
        return s;
    }
    char *d = s;
    *d++ = '\\';
    for (const char *p = name; *p; p++) *d++ = (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ? '_' : *p;
    *d++ = ' ';
    *d = 0;
    return s;
}

/* ---- SDF ---- */

static void triple(Buf *b, int ps)
{
    char x[32];
    if (ps < 0) ps = 0;
    snprintf(x, sizeof(x), "%d.%03d", ps / 1000, ps % 1000);
    size_t len = strlen(x);
    while (len > 1 && x[len - 1] == '0' && x[len - 2] != '.') x[--len] = 0;
    add(b, "(%s:%s:%s)", x, x, x);
}

static void sdf_cell(Ctx *c, const char *cell, const char *inst)
{
    add(&c->timing, "  (CELL (CELLTYPE \"%s\") (INSTANCE ", cell);
    for (const char *p = inst; *p; p++) add(&c->timing, *p == '$' ? "\\$" : "%c", *p);
    add(&c->timing, ")\n");
}

static void iopath(Ctx *c, const char *from, const char *to, int ps)
{
    add(&c->timing, "      (IOPATH %s %s ", from, to);
    triple(&c->timing, ps);
    add(&c->timing, " ");
    triple(&c->timing, ps);
    add(&c->timing, ")\n");
}

/* a cell with one path i -> o */
static void simple(Ctx *c, const char *cell, const char *params, const char *inst, const char *in_port,
                   const char *in, const char *out_port, int ps)
{
    add(&c->decl, "    wire %s_o;\n", inst);
    add(&c->body, "    %s %s%s (.%s(%s), .%s(%s_o));\n", cell, params ? params : "", inst, in_port, in,
        out_port, inst);
    sdf_cell(c, cell, inst);
    add(&c->timing, "    (DELAY (ABSOLUTE\n");
    iopath(c, in_port, out_port, ps);
    add(&c->timing, "    ))\n  )\n");
}

/* ---- names of the elements ---- */

static const char *pin_label(const XTiming *t, int pin)
{
    return t->pkg->pins[pin - 1].name;
}

/* ---- pins and global nets ---- */

static const char *port(Ctx *c, int pin)
{
    if (!c->port[pin]) {
        XTiming *t = c->t;
        int mc = t->pkg->pins[pin - 1].mc;
        char raw[64];
        if (mc >= 0 && t->pad_name[mc]) snprintf(raw, sizeof(raw), "%s", t->pad_name[mc]);
        else snprintf(raw, sizeof(raw), "pin$%s", pin_label(t, pin));
        c->port[pin] = ident(raw);
    }
    return c->port[pin];
}

/* the input buffer of a pin; the name of its output net in buf */
static const char *pin_in(Ctx *c, int pin, char *buf, size_t size)
{
    snprintf(buf, size, "%s$ibuf", pin_label(c->t, pin));
    if (!c->pin_in[pin]) {
        c->pin_in[pin] = 1;
        add(&c->decl, "    wire %s_o;\n", buf);
        add(&c->body, "    xc95xl_ibuf #(.KEEPER(%d)) %s (.pad(%s), .o(%s_o));\n", c->t->keeper, buf, port(c, pin), buf);
        sdf_cell(c, "xc95xl_ibuf", buf);
        add(&c->timing, "    (DELAY (ABSOLUTE\n");
        iopath(c, "pad", "o", 0);
        add(&c->timing, "    ))\n  )\n");
    }
    size_t n = strlen(buf);
    snprintf(buf + n, size - n, "_o");
    return buf;
}

static int pin_of(const XTiming *t, int mc)
{
    return mc >= 0 ? t->pin_of_mc[mc] : 0;
}

/* a global driver: GCK1..3, GTS1..4, GSR */
static const char *global(Ctx *c, const char *kind, int k, int mc, int inv, int delay, char *buf, size_t size)
{
    int index = !strcmp(kind, "GCK") ? k : !strcmp(kind, "GTS") ? 3 + k : 7;
    char name[16], in[48];
    if (index == 7) snprintf(name, sizeof(name), "GSR$glob");
    else snprintf(name, sizeof(name), "%s%d$glob", kind, k + 1);
    snprintf(buf, size, "%s_o", name);
    if (!c->glob_made[index]) {
        c->glob_made[index] = 1;
        int pin = pin_of(c->t, mc);
        char params[32];
        snprintf(params, sizeof(params), "#(.INV(1'b%d)) ", inv);
        simple(c, "xc95xl_glob", params, name, "i", pin ? pin_in(c, pin, in, sizeof(in)) : "1'bx", "o", delay);
    }
    return buf;
}

/* ---- macrocells ---- */

static void mc_out(Ctx *c, int m, char *buf, size_t size)
{
    char name[16];
    xc95_mc_name(name, sizeof(name), m);
    if (!c->t->mc[m].used) snprintf(buf, size, "1'b0");
    else snprintf(buf, size, "%s$%s_o", name, c->t->mc[m].comb ? "comb" : "reg");
}

static void enable(Ctx *c, int m, int kind, int k, char *buf, size_t size);

/* XC9500: the output of macrocell m onto the interconnect */
static void uim_driver(Ctx *c, int m, char *buf, size_t size)
{
    const XTMc *x = &c->t->mc[m];
    char name[32], mc[16], in[48], oe[64] = "1'b1", params[32];
    mc_out(c, m, in, sizeof(in));
    if (x->uim_oe == XTC_GLOBAL && !x->uim_inv) {
        snprintf(buf, size, "%s", in);
        return;
    }
    xc95_mc_name(mc, sizeof(mc), m);
    snprintf(name, sizeof(name), "%s$uimdrv", mc);
    snprintf(buf, size, "%s_o", name);
    if (c->drv_made[m]) return;
    c->drv_made[m] = 1;
    if (x->uim_oe == XTC_NONE) snprintf(oe, sizeof(oe), "1'b0");
    else if (x->uim_oe == XTC_PT) enable(c, m, x->oe_mux, x->oe_mux_k, oe, sizeof(oe));
    snprintf(params, sizeof(params), "#(.INV(1'b%d)) ", x->uim_inv);
    add(&c->decl, "    wire %s_o;\n", name);
    add(&c->body, "    xc95xl_uimdrv %s%s (.i(%s), .oe(%s), .o(%s_o));\n", params, name, in, oe, name);
    sdf_cell(c, "xc95xl_uimdrv", name);
    add(&c->timing, "    (DELAY (ABSOLUTE\n");
    iopath(c, "i", "o", 0);
    iopath(c, "oe", "o", 0);
    add(&c->timing, "    ))\n  )\n");
}

/* XC9500: block input im of block fb from the wired AND */
static void wired_and(Ctx *c, int fb, int im, const char *name)
{
    XTiming *t = c->t;
    Buf ins = { 0 };
    int n = 0;
    for (int b = t->d->n_fbs - 1; b >= 0; b--)
        for (int j = XC95_MCS - 1; j >= 0; j--) {
            int m = b * XC95_MCS + j;
            if (!(t->uim[fb][im][b] >> j & 1) || (t->mc[m].uim_oe == XTC_NONE && !t->mc[m].uim_inv)) continue;
            char net[64];
            uim_driver(c, m, net, sizeof(net));
            add(&ins, "%s%s", n ? ", " : "", net);
            n++;
        }
    add(&c->decl, "    wire %s_o;\n", name);
    if (!n) {
        add(&c->body, "    xc95xl_const #(.V(1'b1)) %s (.o(%s_o));\n", name, name);
        return;
    }
    add(&c->body, "    xc95xl_wand #(.N(%d)) %s (.i({%s}), .o(%s_o));\n", n, name, ins.s, name);
    free(ins.s);
    sdf_cell(c, "xc95xl_wand", name);
    add(&c->timing, "    (DELAY (ABSOLUTE\n");
    iopath(c, "i", "o", t->sp->ps[XC95_T_UIM_IMUX]);
    add(&c->timing, "    ))\n  )\n");
}

/* the block input im of block fb */
static void uim(Ctx *c, int fb, int im, char *buf, size_t size)
{
    XTiming *t = c->t;
    char name[32], in[48];
    snprintf(name, sizeof(name), "FB%d$uim%d", fb + 1, im);
    snprintf(buf, size, "%s_o", name);
    if (c->uim_made[fb][im]) return;
    c->uim_made[fb][im] = 1;
    int src = t->src_mc[fb][im];
    if (t->src_kind[fb][im] == XC95_SRC_IOB) {
        int pin = pin_of(t, src);
        simple(c, "xc95xl_uim", NULL, name, "i", pin ? pin_in(c, pin, in, sizeof(in)) : "1'bx", "o",
               t->sp->ps[XC95_T_IBUF_IMUX]);
    } else if (t->src_kind[fb][im] == XC95_SRC_MC || t->src_kind[fb][im] == XC95_SRC_FBK) {
        mc_out(c, src, in, sizeof(in));
        simple(c, "xc95xl_uim", NULL, name, "i", in, "o",
               t->sp->ps[t->src_kind[fb][im] == XC95_SRC_FBK ? XC95_T_FBK_IMUX : XC95_T_UIM_IMUX]);
    } else if (t->src_kind[fb][im] == XC95_SRC_UIM) {
        wired_and(c, fb, im, name);
    } else {
        simple(c, "xc95xl_uim", NULL, name, "i", "1'bx", "o", 0);
    }
}

/* product term k of macrocell m with the delay of what it drives */
static void pterm(Ctx *c, int m, int k, int delay, char *buf, size_t size)
{
    XTiming *t = c->t;
    const XTMc *x = &t->mc[m];
    char name[32], mc[16];
    xc95_mc_name(mc, sizeof(mc), m);
    snprintf(name, sizeof(name), "%s$pt%d", mc, k);
    snprintf(buf, size, "%s_o", name);
    uint64_t in = x->pos[k] | x->neg[k];
    if (x->pos[k] & x->neg[k] || !in) {
        add(&c->decl, "    wire %s_o;\n", name);
        add(&c->body, "    xc95xl_const #(.V(1'b%d)) %s (.o(%s_o));\n", in ? 0 : 1, name, name);
        return;
    }
    Buf ins = { 0 }, neg = { 0 };
    int n = 0;
    /* the highest block input first: bit n-1 of i */
    for (int im = t->d->family->n_imux - 1; im >= 0; im--) {
        if (!(in >> im & 1)) continue;
        char net[48];
        uim(c, m / XC95_MCS, im, net, sizeof(net));
        add(&ins, "%s%s", n ? ", " : "", net);
        add(&neg, "%d", (int)(x->neg[k] >> im & 1));
        n++;
    }
    add(&c->decl, "    wire %s_o;\n", name);
    add(&c->body, "    xc95xl_pterm #(.N(%d), .NEG(%d'b%s)) %s (.i({%s}), .o(%s_o));\n", n, n, neg.s, name,
        ins.s, name);
    sdf_cell(c, "xc95xl_pterm", name);
    add(&c->timing, "    (DELAY (ABSOLUTE\n");
    iopath(c, "i", "o", delay);
    add(&c->timing, "    ))\n  )\n");
    free(ins.s);
    free(neg.s);
}

static int live(const XTMc *x, int k)
{
    return x->alloc[k] != XC95_V_NONE && !(x->pos[k] & x->neg[k]);
}

static void macrocell(Ctx *c, int m)
{
    XTiming *t = c->t;
    const XTMc *x = &t->mc[m];
    const int *ps = t->sp->ps;
    char mc[16], name[48], net[64], params[256];
    xc95_mc_name(mc, sizeof(mc), m);
    Buf sum = { 0 };
    int n = 0;
    /* the imported terms first (the highest bits), then the own terms */
    for (int i = x->n_imp - 1; i >= 0; i--) {
        const XTImport *p = &x->imp[i];
        char term[48];
        pterm(c, p->mc, p->pt, xc95_timing_term(t, p->mc, p->pt, 0), term, sizeof(term));
        snprintf(name, sizeof(name), "%s$exp%d", mc, i);
        simple(c, "xc95xl_exp", NULL, name, "i", term, "o",
               xc95_timing_term(t, p->mc, p->pt, p->hops) - xc95_timing_term(t, p->mc, p->pt, 0));
        add(&sum, "%s%s_o", n ? ", " : "", name);
        n++;
    }
    for (int k = XC95_PTS - 1; k >= 0; k--) {
        if (x->alloc[k] != XC95_V_SUM || !live(x, k)) continue;
        pterm(c, m, k, xc95_timing_term(t, m, k, 0), net, sizeof(net));
        add(&sum, "%s%s", n ? ", " : "", net);
        n++;
    }
    char sum_net[48];
    if (n) {
        snprintf(name, sizeof(name), "%s$sum", mc);
        snprintf(sum_net, sizeof(sum_net), "%s_o", name);
        add(&c->decl, "    wire %s;\n", sum_net);
        add(&c->body, "    xc95xl_sum #(.N(%d)) %s (.pt({%s}), .o(%s));\n", n, name, sum.s, sum_net);
        sdf_cell(c, "xc95xl_sum", name);
        add(&c->timing, "    (DELAY (ABSOLUTE\n");
        iopath(c, "pt", "o", 0);
        add(&c->timing, "    ))\n  )\n");
    } else {
        snprintf(sum_net, sizeof(sum_net), "1'b0");
    }
    free(sum.s);
    char xor_b[48] = "1'b0";
    if (x->xor_pt && live(x, 4)) pterm(c, m, 4, xc95_timing_term(t, m, 4, 0), xor_b, sizeof(xor_b));
    snprintf(name, sizeof(name), "%s$xor", mc);
    add(&c->decl, "    wire %s_o;\n", name);
    add(&c->body, "    xc95xl_xor #(.INV(1'b%d)) %s (.a(%s), .b(%s), .o(%s_o));\n", x->inv, name, sum_net, xor_b,
        name);
    sdf_cell(c, "xc95xl_xor", name);
    add(&c->timing, "    (DELAY (ABSOLUTE\n");
    iopath(c, "a", "o", 0);
    iopath(c, "b", "o", 0);
    add(&c->timing, "    ))\n  )\n");
    char xor_net[56];
    snprintf(xor_net, sizeof(xor_net), "%s_o", name);
    if (x->comb) {
        snprintf(name, sizeof(name), "%s$comb", mc);
        simple(c, "xc95xl_comb", NULL, name, "i", xor_net, "o", ps[XC95_T_D_Q_COMB]);
        return;
    }
    /* the register and its controls */
    char clk[64] = "1'b0", ce[64] = "1'b1", ar[64] = "1'b0", ap[64] = "1'b0";
    if (x->clk == XTC_GLOBAL)
        global(c, "GCK", x->clk_k, t->fclk[x->clk_k], t->fclk_inv[x->clk_k], ps[XC95_T_IBUF_FCLK], clk,
               sizeof(clk));
    else if (x->clk == XTC_PT)
        pterm(c, m, 0, ps[XC95_T_IMUX_PT_CLK], clk, sizeof(clk));
    if (x->clk != XTC_NONE && x->clk_inv) {
        snprintf(name, sizeof(name), "%s$clkinv", mc);
        simple(c, "xc95xl_pol", "#(.INV(1'b1)) ", name, "i", clk, "o", 0);
        snprintf(clk, sizeof(clk), "%s_o", name);
    }
    if (x->ce_pt) pterm(c, m, x->ce_pt, ps[XC95_T_IMUX_PT_CE], ce, sizeof(ce));
    char gsr[48];
    for (int which = 0; which < 2; which++) {
        int kind = which ? x->set : x->rst;
        char *dst = which ? ap : ar;
        if (kind == XTC_GLOBAL) {
            global(c, "GSR", 0, t->fsr, t->fsr_inv, ps[XC95_T_IBUF_FSR], gsr, sizeof(gsr));
            snprintf(dst, 64, "%s", gsr);
        } else if (kind == XTC_PT) {
            pterm(c, m, which ? 3 : 2, xc95_timing_sr_term(t, m, which ? 3 : 2), dst, 64);
        }
    }
    /* the XC9500 has no clock enable: no limits for it */
    int ce_setup = ps[XC95_T_SETUP_CE_CLK] < 0 ? 0 : ps[XC95_T_SETUP_CE_CLK];
    int ce_hold = ps[XC95_T_HOLD_CE_CLK] < 0 ? 0 : ps[XC95_T_HOLD_CE_CLK];
    snprintf(name, sizeof(name), "%s$reg", mc);
    snprintf(params, sizeof(params), "#(.INIT(1'b%d), .TIMING_CHECKS(%d), .SETUP_PS(%d), .HOLD_PS(%d), "
             ".CE_SETUP_PS(%d), .CE_HOLD_PS(%d)) ", x->init, c->with_sdf,
             ps[XC95_T_SETUP_D_CLK], ps[XC95_T_HOLD_D_CLK], ce_setup, ce_hold);
    const char *cell = x->tff ? "xc95xl_tff" : "xc95xl_dff";
    add(&c->decl, "    wire %s_o;\n", name);
    add(&c->body, "    %s %s%s (.%s(%s), .clk(%s), .ce(%s), .ar(%s), .ap(%s), .q(%s_o));\n", cell, params, name,
        x->tff ? "t" : "d", xor_net, clk, ce, ar, ap, name);
    sdf_cell(c, cell, name);
    add(&c->timing, "    (DELAY (ABSOLUTE\n");
    add(&c->timing, "      (IOPATH (posedge clk) q ");
    triple(&c->timing, ps[XC95_T_CLK_Q]);
    add(&c->timing, " ");
    triple(&c->timing, ps[XC95_T_CLK_Q]);
    add(&c->timing, ")\n");
    iopath(c, "ar", "q", ps[XC95_T_SR_Q]);
    iopath(c, "ap", "q", ps[XC95_T_SR_Q]);
    add(&c->timing, "    ))\n    (TIMINGCHECK\n");
    const char *d = x->tff ? "t" : "d";
    add(&c->timing, "      (SETUP %s (posedge clk) ", d);
    triple(&c->timing, ps[XC95_T_SETUP_D_CLK]);
    add(&c->timing, ")\n      (HOLD %s (posedge clk) ", d);
    triple(&c->timing, ps[XC95_T_HOLD_D_CLK]);
    add(&c->timing, ")\n      (SETUP ce (posedge clk) ");
    triple(&c->timing, ce_setup);
    add(&c->timing, ")\n      (HOLD ce (posedge clk) ");
    triple(&c->timing, ce_hold);
    add(&c->timing, ")\n    )\n  )\n");
}

/* the output enable of macrocell m: kind XTC_*, k the global enable */
static void enable(Ctx *c, int m, int kind, int k, char *buf, size_t size)
{
    XTiming *t = c->t;
    const XTMc *x = &t->mc[m];
    const int *ps = t->sp->ps;
    char mc[16], name[48];
    snprintf(buf, size, "1'b1");
    xc95_mc_name(mc, sizeof(mc), m);
    if (kind == XTC_PT && c->oe_made[m]) {
        /* made already for the pin or the interconnect output */
        snprintf(buf, size, "%s$%s_o", mc, x->oe_inv ? "oeinv" : "pt1");
        return;
    }
    if (kind == XTC_PT) c->oe_made[m] = 1;
    if (kind == XTC_GLOBAL)
        global(c, "GTS", k, t->foe[k], t->foe_inv[k], ps[XC95_T_IBUF_FOE], buf, size);
    else if (kind == XTC_PT)
        pterm(c, m, 1, ps[XC95_T_IMUX_PT_OE], buf, size);
    if (kind != XTC_NONE && x->oe_inv) {
        snprintf(name, sizeof(name), "%s$oeinv", mc);
        simple(c, "xc95xl_pol", "#(.INV(1'b1)) ", name, "i", buf, "o", 0);
        snprintf(buf, size, "%s_o", name);
    }
}

/* the output buffer of the pin of macrocell m */
static void output(Ctx *c, int m)
{
    XTiming *t = c->t;
    const XTMc *x = &t->mc[m];
    const int *ps = t->sp->ps;
    int pin = x->pin;
    char mc[16], name[48], in[64], oe[64] = "1'b1";
    xc95_mc_name(mc, sizeof(mc), m);
    if (x->gnd) snprintf(in, sizeof(in), "1'b0");
    else mc_out(c, m, in, sizeof(in));
    enable(c, m, x->oe, x->oe_k, oe, sizeof(oe));
    snprintf(name, sizeof(name), "%s$obuf", pin_label(t, pin));
    add(&c->body, "    xc95xl_obuf %s (.i(%s), .oe(%s), .pad(%s));\n", name, in, oe, port(c, pin));
    c->pin_out[pin] = 1;
    sdf_cell(c, "xc95xl_obuf", name);
    add(&c->timing, "    (DELAY (ABSOLUTE\n");
    int od = ps[x->slow ? XC95_T_OBUF_SLOW : XC95_T_OBUF_FAST];
    add(&c->timing, "      (IOPATH i pad ");
    for (int i = 0; i < 6; i++) {
        triple(&c->timing, od);
        if (i < 5) add(&c->timing, " ");
    }
    add(&c->timing, ")\n      (IOPATH oe pad ");
    for (int i = 0; i < 6; i++) {
        triple(&c->timing, 0);
        if (i < 5) add(&c->timing, " ");
    }
    add(&c->timing, ")\n    ))\n  )\n");
}

/* ---- files ---- */

static FILE *open_write(const char *path)
{
    FILE *f = fopen(path, "w");
    if (!f) fprintf(stderr, "xc95fit: cannot write %s\n", path);
    return f;
}

/* A buried register is preloaded through its bonded pad as well. */
static void write_preload(FILE *f, const XTiming *t)
{
    fprintf(f, "\n    // P vectors load raw register state through its bonded pad.\n");
    for (int m = 0; m < t->n_slots; m++) {
        if (!t->mc[m].used || t->mc[m].comb || !t->pin_of_mc[m]) continue;
        if (t->pad_name[m])
            fprintf(f, "    // FUSECRAFT_PRELOAD %d %s\n", t->pin_of_mc[m], t->pad_name[m]);
        else
            fprintf(f, "    // FUSECRAFT_PRELOAD %d pin$%s\n", t->pin_of_mc[m], pin_label(t, t->pin_of_mc[m]));
    }
    for (int m = 0; m < t->n_slots; m++) {
        if (!t->mc[m].used || t->mc[m].comb) continue;
        const char *name = t->mc_name[m] ? t->mc_name[m] : t->pad_name[m];
        char mc[16]; xc95_mc_name(mc, sizeof(mc), m);
        if (name) fprintf(f, "    // FUSECRAFT_REGISTER %s$reg %s\n", mc, name);
    }
    fprintf(f, "    task fusecraft$preload_begin; begin\n");
    for (int m = 0; m < t->n_slots; m++) {
        if (!t->mc[m].used || t->mc[m].comb) continue;
        char mc[16]; xc95_mc_name(mc, sizeof(mc), m);
        fprintf(f, "        %s$reg.preload_begin;\n", mc);
    }
    fprintf(f, "    end endtask\n"
               "    task fusecraft$preload; input integer pin; input value; begin\n"
               "        case (pin)\n");
    for (int m = 0; m < t->n_slots; m++) {
        if (!t->mc[m].used || t->mc[m].comb || !t->pin_of_mc[m]) continue;
        char mc[16]; xc95_mc_name(mc, sizeof(mc), m);
        fprintf(f, "        %d: %s$reg.preload(value);\n", t->pin_of_mc[m], mc);
    }
    fprintf(f, "        default: $display(\"FUSECRAFT_PRELOAD_ERROR invalid pin %%0d\", pin);\n"
               "        endcase\n    end endtask\n"
               "    task fusecraft$preload_end; begin\n");
    for (int m = 0; m < t->n_slots; m++) {
        if (!t->mc[m].used || t->mc[m].comb) continue;
        char mc[16]; xc95_mc_name(mc, sizeof(mc), m);
        fprintf(f, "        %s$reg.preload_end;\n", mc);
    }
    fprintf(f, "    end endtask\n");
}

int xc95_simout_write(XTiming *t, const char *base, const char *module, int with_sdf, const char *version)
{
    Ctx *c = calloc(1, sizeof(*c));
    if (!c) exit(2);
    c->t = t;
    c->with_sdf = with_sdf;
    for (int m = 0; m < t->n_slots; m++)
        if (t->mc[m].used) macrocell(c, m);
    for (int m = 0; m < t->n_slots; m++)
        if (t->mc[m].used && t->mc[m].pin) output(c, m);

    size_t n = strlen(base);
    char *vo = malloc(n + 5), *sdo_path = malloc(n + 5);
    if (!vo || !sdo_path) exit(2);
    snprintf(vo, n + 5, "%s.vo", base);
    snprintf(sdo_path, n + 5, "%s.sdo", base);
    char *mod = ident(module);
    int ok = 0;
    FILE *f = open_write(vo);
    if (f) {
        fprintf(f, "// %s.vo: Verilog netlist of %s, fitted into an %s\n", module, module, t->d->name);
        fprintf(f, "// Written by xc95fit %s.\n", version);
        fprintf(f, "//\n// The cells are those of xc95xl_cells.v (share/fusecraft/verilog); the\n"
                   "// instance names give the macrocell (FB<b>_<n>), block input (FB<b>$uim<n>)\n"
                   "// or pin (P<n>) of each element.  Ports are pin levels.\n");
        if (with_sdf)
            fprintf(f, "// The delays are in %s.sdo (SDF 3.0), speed grade -%d.  Define\n"
                       "// FUSECRAFT_SDF_ANNOTATE to have the module annotate itself from it, or\n"
                       "// annotate the instance from the testbench.\n", module, t->sp->grade);
        else
            fprintf(f, "// Without an SDF file the netlist simulates the logic only.\n");
        fprintf(f, "\n`timescale 1ns/1ps\n\nmodule %s (", mod);
        int first = 1;
        for (int p = 1; p <= t->pkg->n_pins; p++) {
            if (!c->pin_in[p] && !c->pin_out[p]) continue;
            fprintf(f, "%s%s", first ? "" : ", ", port(c, p));
            first = 0;
        }
        fprintf(f, ");\n");
        for (int p = 1; p <= t->pkg->n_pins; p++) {
            if (!c->pin_in[p] && !c->pin_out[p]) continue;
            fprintf(f, "    %s %s;   // pin %s\n", c->pin_in[p] && c->pin_out[p] ? "inout" :
                    c->pin_out[p] ? "output" : "input", port(c, p), pin_label(t, p));
        }
        fprintf(f, "\n%s", c->decl.s ? c->decl.s : "");
        /* the nodes of the design by name, where no port has the name */
        fprintf(f, "\n");
        for (int m = 0; m < t->n_slots; m++) {
            if (!t->mc[m].used || !t->mc_name[m]) continue;
            char *name = ident(t->mc_name[m]);
            int taken = 0;
            for (int p = 1; p <= t->pkg->n_pins && !taken; p++)
                taken = c->port[p] && !strcmp(c->port[p], name);
            char out[64], mc[16];
            mc_out(c, m, out, sizeof(out));
            xc95_mc_name(mc, sizeof(mc), m);
            if (!taken) fprintf(f, "    wire %s = %s;   // %s\n", name, out, mc);
            free(name);
        }
        fprintf(f, "\n%s", c->body.s ? c->body.s : "");
        write_preload(f, t);
        if (with_sdf)
            fprintf(f, "\n`ifdef FUSECRAFT_SDF_ANNOTATE\n    initial $sdf_annotate(\"%s.sdo\");\n`endif\n", module);
        fprintf(f, "endmodule\n");
        ok = fclose(f) == 0;
    }
    if (ok && with_sdf && (f = open_write(sdo_path)) != NULL) {
        fprintf(f, "(DELAYFILE\n  (SDFVERSION \"3.0\")\n  (DESIGN \"");
        for (const char *p = module; *p; p++) {
            if (*p == '"' || *p == '\\') fputc('\\', f);
            fputc(*p, f);
        }
        char date[64];
        snprintf(date, sizeof(date), "%s", cli_output_ctime(cli_output_time()));
        date[strcspn(date, "\r\n")] = 0;
        fprintf(f, "\")\n  (DATE \"%s\")\n", date);
        fprintf(f, "  (VENDOR \"FuseCraft\")\n  (PROGRAM \"xc95fit\")\n  (VERSION \"%s\")\n", version);
        fprintf(f, "  (DIVIDER .)\n  (PROCESS \"%s speed grade -%d\")\n  (TIMESCALE 1ns)\n", t->d->name,
                t->sp->grade);
        fprintf(f, "%s)\n", c->timing.s ? c->timing.s : "");
        ok = fclose(f) == 0;
    } else if (with_sdf) {
        ok = 0;
    }
    for (int p = 0; p <= XT_MAX_SLOTS; p++) free(c->port[p]);
    free(c->decl.s);
    free(c->body.s);
    free(c->timing.s);
    free(c);
    free(vo);
    free(sdo_path);
    free(mod);
    return ok;
}
