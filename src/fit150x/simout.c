/*
 * simout.c - Verilog netlist (.vo) and SDF timing (.sdo) of the fitted
 * ATF1502 / ATF1504 / ATF1508 design (-str Verilog_sim sdf, PROPERTY ATMEL
 * timing_netlist = on).
 *
 * The netlist is built from the fuse image the JEDEC file is written from
 * (g_jed_map) and the routing of the fitter, so that it is the device as
 * programmed: every element of the macrocell architecture is an instance
 * of a cell of atf150x_cells.v, named after the macrocell, block input or
 * pin it sits on.  The elements are created from the outputs back, as far
 * as the outputs depend on them.
 *
 * The functions of the elements follow the fuses:
 *   - product term k of a macrocell: the AND of the literals its row
 *     connects (block inputs, true or complemented, and foldback lines);
 *     a term the file leaves at its default is constant 0, one with every
 *     fuse intact constant 1;
 *   - the sum: the terms not steered to a special function, and the
 *     cascade from the previous macrocell (in groups of eight);
 *   - the XOR gate, the register (D, T or latch) with clock, clock
 *     enable, reset and preset, the output and feedback selects and the
 *     output enable select of the configuration bits;
 *   - global clocks, clear and output enables with their polarity bits.
 *
 * The delays come from the timing model of timing.c (timing_cell_delays,
 * timing_input_delay): the same per-element delays the path delay report
 * adds up, so the IOPATH delays of the SDF file along a path add up to the
 * value the report prints for it.  The cells (atf150x_cells.v) have zero
 * delays of their own.
 *
 * Every name the writer makes contains a "$", which no design name has:
 * MC<n>$<element> for the elements of macrocell n, <block>$uim<n> for the
 * block inputs, P<n>$ibuf for the input buffer of pin n, GCLK<n>$glob,
 * GCLR$glob and GOE<n>$glob for the global drivers.  Ports and buried
 * nodes keep the design's names, escaped where Verilog needs it.
 *
 * The netlist annotates itself only when FUSECRAFT_SDF_ANNOTATE is defined:
 * a testbench usually annotates the instance itself, and an unconditional
 * $sdf_annotate would fail wherever the .sdo file is not in the current
 * directory.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "banner.h"
#include "base.h"
#include "cli.h"
#include "dev.h"
#include "dev_priv.h"
#include "fit.h"
#include "fit_priv.h"
#include "place.h"
#include "simout.h"
#include "timing.h"

/* logical configuration bits of a macrocell (jed_cell_config) */
enum {
    C_OE0, C_OE1, C_OE2, C_OUTPUT, C_DATA, C_CLOCK, C_CASCADE,
    C_GCLK0, C_LOW_POWER, C_PT1, C_XOR_B, C_INVERT,
    C_PT4, C_PT2, C_PT5, C_CLEAR, C_PT3, C_PRESET,
    C_FEEDBACK, C_GCLK1, C_OPEN_DRAIN, C_PT_POWER, C_SLEW, C_STORAGE
};

#define SO_CONST0 "1'b0"
#define SO_CONST1 "1'b1"

/* ------------------------------------------------------------------ */
/* Text buffers                                                        */
/* ------------------------------------------------------------------ */

typedef struct SoBuf {
    char  *s;
    size_t len, cap;
} SoBuf;

static void so_add(SoBuf *b, const char *fmt, ...)
{
    va_list ap;
    int n;

    for (;;) {
        size_t room = b->cap - b->len;
        va_start(ap, fmt);
        n = vsnprintf(b->s == NULL ? NULL : b->s + b->len, b->s == NULL ? 0 : room, fmt, ap);
        va_end(ap);
        if (n < 0)
            return;
        if (b->s != NULL && (size_t)n < room) {
            b->len += (size_t)n;
            return;
        }
        b->cap = (b->cap + (size_t)n + 1) * 2;
        b->s = util_realloc(b->s, b->cap);
    }
}

/* ------------------------------------------------------------------ */
/* The netlist                                                         */
/* ------------------------------------------------------------------ */

typedef struct SoCell {
    char cfg[FIT_MC_CFG_BITS];  /* '0' / '1', in the order above */
    int  toggle;            /* BE T register */
    int  pin;               /* 0: not bonded */
    /* net names, NULL until made */
    char *pt[5], *fold, *sum, *casc, *logic, *comb, *q, *fb, *data, *clr;
} SoCell;

typedef struct SoPin {
    char *name;             /* port name (Verilog), NULL: not a port */
    int  in, out;           /* read through its input buffer / driven */
    char *in_net;
} SoPin;

typedef struct SoCtx {
    FitTiming *timing;      /* NULL: no timing table */
    SoBuf decl, body, sdf;  /* wires; instances; SDF cells */
    SoCell mc[FIT_MAX_MACROCELLS + 1];
    SoPin *pins;
    int n_pins;
    const FitPackageDesc *pkg;
    FitUimSlot *uim[FIT_MAX_BLOCKS][FIT_UIM_PER_BLOCK];
    char *uim_net[FIT_MAX_BLOCKS][FIT_UIM_PER_BLOCK];
    char *gclk[3], *gclr, *goe[6];
} SoCtx;

static char *so_printf(const char *fmt, ...)
{
    va_list ap;
    char *s;
    int n;

    va_start(ap, fmt);
    n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    s = util_calloc(1, (size_t)n + 1);
    va_start(ap, fmt);
    vsnprintf(s, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return s;
}

static int so_is_free(const char *name)
{
    return name == NULL || util_str_icmp(name, FIT_FREE_NAME) == 0;
}

/* Verilog and SystemVerilog keywords: a design name equal to one is
 * written as an escaped identifier. */
static const char *const so_keywords[] = {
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
static char *so_ident(const char *name)
{
    const char *p;
    int simple = name[0] != '\0' && (name[0] == '_' || (name[0] >= 'A' && name[0] <= 'Z')
                                     || (name[0] >= 'a' && name[0] <= 'z'));
    int i;
    char *s, *d;

    for (p = name; *p != '\0' && simple; p++)
        simple = *p == '_' || *p == '$' || (*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z')
                 || (*p >= 'a' && *p <= 'z');
    for (i = 0; so_keywords[i] != NULL && simple; i++)
        if (strcmp(name, so_keywords[i]) == 0)
            simple = 0;
    if (simple)
        return util_strdup(name);
    /* an escaped identifier ends at white space; none can be part of it */
    s = util_calloc(1, strlen(name) + 3);
    d = s;
    *d++ = '\\';
    for (p = name; *p != '\0'; p++)
        *d++ = (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ? '_' : *p;
    *d++ = ' ';
    return s;
}

/* an instance name in the SDF file: "$" escaped */
static void so_sdf_name(SoBuf *b, const char *name)
{
    for (; *name != '\0'; name++) {
        if (*name == '$')
            so_add(b, "\\$");
        else
            so_add(b, "%c", *name);
    }
}

/* a delay in ns: "2.5", "0.75" */
static const char *so_ns(char *buf, size_t n, double t)
{
    size_t len;

    if (t < 0)
        t = 0;
    snprintf(buf, n, "%.3f", t);
    len = strlen(buf);
    while (len > 1 && buf[len - 1] == '0' && buf[len - 2] != '.')
        buf[--len] = '\0';
    return buf;
}

/* "(t:t:t)": the data sheets give maximum values only */
static void so_triple(SoBuf *b, double t)
{
    char x[32];

    so_ns(x, sizeof x, t);
    so_add(b, "(%s:%s:%s)", x, x, x);
}

/* starts the SDF cell of an instance */
static void so_sdf_cell(SoCtx *c, const char *cell, const char *inst)
{
    so_add(&c->sdf, "  (CELL (CELLTYPE \"%s\") (INSTANCE ", cell);
    so_sdf_name(&c->sdf, inst);
    so_add(&c->sdf, ")\n");
}

/* one IOPATH with the same delay for rise and fall */
static void so_iopath(SoCtx *c, const char *from, const char *to, double t)
{
    so_add(&c->sdf, "      (IOPATH %s %s ", from, to);
    so_triple(&c->sdf, t);
    so_add(&c->sdf, " ");
    so_triple(&c->sdf, t);
    so_add(&c->sdf, ")\n");
}

/* a cell with one path i -> o of delay t */
static void so_simple(SoCtx *c, const char *cell, const char *inst, const char *in_port,
                      const char *in, const char *out_port, const char *out, const char *params, double t)
{
    so_add(&c->decl, "    wire %s;\n", out);
    so_add(&c->body, "    %s %s%s (.%s(%s), .%s(%s));\n", cell, params != NULL ? params : "",
           inst, in_port, in, out_port, out);
    so_sdf_cell(c, cell, inst);
    so_add(&c->sdf, "    (DELAY (ABSOLUTE\n");
    so_iopath(c, in_port, out_port, t);
    so_add(&c->sdf, "    ))\n  )\n");
}

/* ------------------------------------------------------------------ */
/* Pins and global signals                                             */
/* ------------------------------------------------------------------ */

/* the port of pin `pin` */
static const char *so_port(SoCtx *c, int pin)
{
    SoPin *p = &c->pins[pin];

    if (p->name == NULL) {
        const FitSlot *s = place_slot_of_pin(pin);
        char *raw = s != NULL && !so_is_free(s->signal) ? util_strdup(s->signal) : so_printf("pin$%d", pin);
        p->name = so_ident(raw);
        free(raw);
    }
    return p->name;
}

/* the input buffer of a pin: its output net */
static const char *so_pin_in(SoCtx *c, int pin)
{
    SoPin *p = &c->pins[pin];
    const FitSlot *s;
    char *inst;
    double t = 0;

    if (p->in_net != NULL)
        return p->in_net;
    so_port(c, pin);
    p->in = 1;
    p->in_net = so_printf("P%d$in", pin);
    inst = so_printf("P%d$ibuf", pin);
    s = place_slot_of_pin(pin);
    if (c->timing != NULL && s != NULL)
        t = timing_input_delay(c->timing, s);
    char params[32];
    snprintf(params, sizeof(params), "#(.TERM(%d)) ", jed_pin_termination(pin));
    so_simple(c, "atf150x_ibuf", inst, "pad", p->name, "o", p->in_net, params, t);
    free(inst);
    return p->in_net;
}

static const char *so_fb(SoCtx *c, int mc);

/* the signal a node name of the routing selects ("A3fb", "A3p", "GCLK", ...):
 * the input buffer of a pin or the feedback of a macrocell */
static const char *so_node(SoCtx *c, const char *node, int *dedicated)
{
    char *name = NULL;
    FitSlot *s;
    size_t len;

    *dedicated = 0;
    if (so_is_free(node))
        return SO_CONST0;
    s = place_slot_of_node(node, &name);
    free(name);
    if (s == NULL)
        return SO_CONST0;
    len = strlen(node);
    if (s->block == 0) {
        *dedicated = 1;
        return s->pin > 0 ? so_pin_in(c, s->pin) : SO_CONST0;
    }
    if (len > 0 && (node[len - 1] == 'p' || node[len - 1] == 'P'))
        return s->pin > 0 ? so_pin_in(c, s->pin) : SO_CONST0;
    return so_fb(c, s->macrocell);
}

static double so_uim_delay(SoCtx *c)
{
    return c->timing != NULL ? timing_uim_delay(c->timing) : 0;
}

/* block input `index` of block `block` (0-based): the switch matrix */
static const char *so_uim(SoCtx *c, int block, int index)
{
    FitUimSlot *u = c->uim[block][index];
    const char *src;
    char *inst;
    int dedicated;

    if (c->uim_net[block][index] != NULL)
        return c->uim_net[block][index];
    if (u == NULL)
        return SO_CONST0;
    c->uim_net[block][index] = so_printf("%c$uim%d$o", 'A' + block, index);
    src = so_node(c, u->sel_node, &dedicated);
    inst = so_printf("%c$uim%d", 'A' + block, index);
    so_simple(c, "atf150x_uim", inst, "i", src, "o", c->uim_net[block][index], NULL, so_uim_delay(c));
    free(inst);
    return c->uim_net[block][index];
}

static double so_glob(SoCtx *c)
{
    return c->timing != NULL ? timing_global_delay(c->timing) : 0;
}

/* global clock k (0..2): the pin the configuration bits select, its
 * polarity */
static const char *so_gclk(SoCtx *c, int k)
{
    const char *bits = g_jed_map->cfg_bits;
    int offset = 18 - 3 * k;
    int value, index, pin;
    char *inst, params[32];

    if (c->gclk[k] != NULL)
        return c->gclk[k];
    value = (bits[offset] == '1') * 2 + (bits[offset + 1] == '1');
    index = value == 3 ? 0 : value == 1 ? 1 : value == 0 ? 2 : -1;
    pin = index < 0 || c->pkg == NULL ? 0 : c->pkg->gclk_pins[index];
    if (pin == 0)
        return SO_CONST0;
    c->gclk[k] = so_printf("GCLK%d$o", k + 1);
    inst = so_printf("GCLK%d$glob", k + 1);
    snprintf(params, sizeof params, "#(.INV(1'b%c)) ", bits[offset + 2] == '1' ? '1' : '0');
    so_simple(c, "atf150x_glob", inst, "i", so_pin_in(c, pin), "o", c->gclk[k], params, so_glob(c));
    free(inst);
    return c->gclk[k];
}

static const char *so_gclr(SoCtx *c)
{
    char params[32];
    int pin = c->pkg != NULL ? c->pkg->gclr_pin : 0;

    if (c->gclr != NULL)
        return c->gclr;
    if (pin == 0)
        return SO_CONST0;
    c->gclr = util_strdup("GCLR$o");
    snprintf(params, sizeof params, "#(.INV(1'b%c)) ", g_jed_map->cfg_bits[21] == '1' ? '0' : '1');
    so_simple(c, "atf150x_glob", "GCLR$glob", "i", so_pin_in(c, pin), "o", c->gclr, params, so_glob(c));
    return c->gclr;
}

/* global output enable k (0..5): a dedicated OE pin drives the global
 * driver directly, any other source through the OE multiplexer */
static const char *so_goe(SoCtx *c, int k)
{
    FitUimSlot *g = NULL;
    const char *src;
    char *inst, *net = NULL, params[32];
    int dedicated;

    if (c->goe[k] != NULL)
        return c->goe[k];
    if (g_jed_global_slots != NULL && k < LN(g_jed_global_slots))
        g = g_jed_global_slots->items[k];
    if (g == NULL || so_is_free(g->sel_node))
        return SO_CONST0;
    c->goe[k] = so_printf("GOE%d$o", k + 1);
    src = so_node(c, g->sel_node, &dedicated);
    if (!dedicated) {
        inst = so_printf("GOE%d$mux", k + 1);
        net = so_printf("GOE%d$mux$o", k + 1);
        so_simple(c, "atf150x_uim", inst, "i", src, "o", net, NULL, so_uim_delay(c));
        free(inst);
        src = net;
    }
    inst = so_printf("GOE%d$glob", k + 1);
    snprintf(params, sizeof params, "#(.INV(1'b%c)) ", g_jed_map->cfg_bits[27 - k] == '1' ? '0' : '1');
    so_simple(c, "atf150x_glob", inst, "i", src, "o", c->goe[k], params, so_glob(c));
    free(inst);
    free(net);
    return c->goe[k];
}

/* ------------------------------------------------------------------ */
/* Macrocells                                                          */
/* ------------------------------------------------------------------ */

static int so_bit(const SoCell *m, int k)
{
    return m->cfg[k] == '1';
}

static void so_cell_delays(SoCtx *c, int mc, FitTimingCell *d)
{
    if (c->timing != NULL)
        timing_cell_delays(c->timing, mc, d);
    else
        memset(d, 0, sizeof *d);
}


static const char *so_fold(SoCtx *c, int mc);

/* The literals of product term k of macrocell mc: 0 or 1 for a constant
 * term (a term the JEDEC file leaves at its default, one with every fuse
 * intact, one with a literal in both polarities, a powered-down term), -1
 * otherwise; the nets are then resolved into `ins` (a Verilog
 * concatenation, most significant first) and `neg` (the NEG parameter). */
static int so_pt_const(const SoCtx *c, int mc, int k)
{
    const SoCell *m = &c->mc[mc];
    const char *row = g_jed_map->pt[mc - 1][k];
    const char *extra = g_jed_map->pt_extra[mc - 1][k];
    int i;

    if (so_bit(m, C_PT_POWER))
        return 0;
    if (strchr(row, '0') == NULL && strchr(extra, '0') == NULL)
        return g_jed_map->pt_true[mc - 1][k] ? 1 : 0;
    for (i = 0; i < FIT_UIM_PER_BLOCK; i++)
        if (row[jed_literal_column(i, 0)] == '0' && row[jed_literal_column(i, 1)] == '0')
            return 0;
    return -1;
}

static int so_pt_literals(SoCtx *c, int mc, int k, SoBuf *ins, SoBuf *neg)
{
    const char *row = g_jed_map->pt[mc - 1][k];
    const char *extra = g_jed_map->pt_extra[mc - 1][k];
    int block = (mc - 1) / FIT_MC_PER_BLOCK;
    const char *nets[FIT_UIM_PER_BLOCK + FIT_PT_EXTRA_FUSES];
    int negs[FIT_UIM_PER_BLOCK + FIT_PT_EXTRA_FUSES];
    int n = 0, i;

    for (i = 0; i < FIT_PT_EXTRA_FUSES; i++) {
        if (extra[i] != '0')
            continue;
        nets[n] = so_fold(c, block * FIT_MC_PER_BLOCK + i + 1);
        negs[n++] = 0;
    }
    for (i = 0; i < FIT_UIM_PER_BLOCK; i++) {
        int t = row[jed_literal_column(i, 0)] == '0';
        int f = row[jed_literal_column(i, 1)] == '0';
        if (!t && !f)
            continue;
        nets[n] = so_uim(c, block, i);
        negs[n++] = f;
    }
    so_add(ins, "{");
    so_add(neg, "%d'b", n);
    for (i = n - 1; i >= 0; i--) {
        so_add(ins, "%s%s", nets[i], i > 0 ? ", " : "");
        so_add(neg, "%d", negs[i]);
    }
    so_add(ins, "}");
    return n;
}

/* the delay of product term k by what it drives */
static double so_pt_delay(SoCtx *c, int mc, int k)
{
    const SoCell *m = &c->mc[mc];
    FitTimingCell d;

    so_cell_delays(c, mc, &d);
    if (k == 2 && so_bit(m, C_PT3))
        return d.pt_reset;
    if (k == 3 && so_bit(m, C_PT4))
        return so_bit(m, C_CLOCK) ? d.pt_clock : d.pt_ce;
    if (k == 4 && so_bit(m, C_PT5))
        return so_bit(m, C_PRESET) ? d.pt_reset : d.pt_oe;
    return d.pt_sum;
}

/* product term k (0..4) of macrocell mc as an AND */
static const char *so_pterm(SoCtx *c, int mc, int k)
{
    SoCell *m = &c->mc[mc];
    SoBuf ins = { 0 }, neg = { 0 };
    char *inst;
    int v, n;

    if (m->pt[k] != NULL)
        return m->pt[k];
    v = so_pt_const(c, mc, k);
    if (v >= 0) {
        m->pt[k] = util_strdup(v ? SO_CONST1 : SO_CONST0);
        return m->pt[k];
    }
    m->pt[k] = so_printf("MC%d$pt%d$o", mc, k + 1);
    n = so_pt_literals(c, mc, k, &ins, &neg);
    inst = so_printf("MC%d$pt%d", mc, k + 1);
    so_add(&c->decl, "    wire %s;\n", m->pt[k]);
    so_add(&c->body, "    atf150x_pterm #(.N(%d), .NEG(%s)) %s (.i(%s), .o(%s));\n", n, neg.s, inst, ins.s,
           m->pt[k]);
    so_sdf_cell(c, "atf150x_pterm", inst);
    so_add(&c->sdf, "    (DELAY (ABSOLUTE\n");
    so_iopath(c, "i", "o", so_pt_delay(c, mc, k));
    so_add(&c->sdf, "    ))\n  )\n");
    free(inst);
    free(ins.s);
    free(neg.s);
    return m->pt[k];
}

/* the foldback line of macrocell mc: the complement of product term 1
 * when the term is steered to it, else 1 */
static const char *so_fold(SoCtx *c, int mc)
{
    SoCell *m = &c->mc[mc];
    SoBuf ins = { 0 }, neg = { 0 };
    FitTimingCell d;
    char *inst;
    int v, n;

    if (m->fold != NULL)
        return m->fold;
    if (!so_bit(m, C_PT1) || (so_bit(m, C_CASCADE) && !so_bit(m, C_XOR_B) && so_bit(m, C_INVERT))) {
        m->fold = util_strdup(SO_CONST1);
        return m->fold;
    }
    v = so_pt_const(c, mc, 0);
    if (v >= 0) {
        m->fold = util_strdup(v ? SO_CONST0 : SO_CONST1);
        return m->fold;
    }
    m->fold = so_printf("MC%d$fold$o", mc);
    n = so_pt_literals(c, mc, 0, &ins, &neg);
    inst = so_printf("MC%d$fold", mc);
    so_cell_delays(c, mc, &d);
    so_add(&c->decl, "    wire %s;\n", m->fold);
    so_add(&c->body, "    atf150x_foldback #(.N(%d), .NEG(%s)) %s (.i(%s), .o(%s));\n", n, neg.s, inst, ins.s,
           m->fold);
    so_sdf_cell(c, "atf150x_foldback", inst);
    so_add(&c->sdf, "    (DELAY (ABSOLUTE\n");
    so_iopath(c, "i", "o", d.foldback);
    so_add(&c->sdf, "    ))\n  )\n");
    free(inst);
    free(ins.s);
    free(neg.s);
    return m->fold;
}

static const char *so_casc(SoCtx *c, int mc);

/* the sum: the terms not steered to a special function and the cascade
 * from the previous macrocell of the group of eight */
static const char *so_sum(SoCtx *c, int mc)
{
    static const int steer[5] = { C_PT1, C_PT2, C_PT3, C_PT4, C_PT5 };
    SoCell *m = &c->mc[mc];
    SoBuf ins = { 0 };
    FitTimingCell d;
    const char *nets[5], *casc;
    char *inst;
    int n = 0, k;

    if (m->sum != NULL)
        return m->sum;
    m->sum = so_printf("MC%d$sum$o", mc);
    for (k = 0; k < 5; k++)
        if (!so_bit(m, steer[k]) && strcmp(so_pterm(c, mc, k), SO_CONST0) != 0)
            nets[n++] = so_pterm(c, mc, k);
    casc = (mc - 1) % 8 != 0 ? so_casc(c, mc - 1) : SO_CONST0;
    so_add(&ins, "{");
    for (k = n - 1; k >= 0; k--)
        so_add(&ins, "%s%s", nets[k], k > 0 ? ", " : "");
    if (n == 0)
        so_add(&ins, "%s", SO_CONST0);
    so_add(&ins, "}");
    inst = so_printf("MC%d$sum", mc);
    so_cell_delays(c, mc, &d);
    so_add(&c->decl, "    wire %s;\n", m->sum);
    so_add(&c->body, "    atf150x_sum #(.N(%d)) %s (.pt(%s), .casc(%s), .o(%s));\n", n > 0 ? n : 1, inst, ins.s,
           casc, m->sum);
    so_sdf_cell(c, "atf150x_sum", inst);
    so_add(&c->sdf, "    (DELAY (ABSOLUTE\n");
    so_iopath(c, "pt", "o", 0);
    so_iopath(c, "casc", "o", d.cascade);
    so_add(&c->sdf, "    ))\n  )\n");
    free(inst);
    free(ins.s);
    return m->sum;
}

/* the cascade output of macrocell mc */
static const char *so_casc(SoCtx *c, int mc)
{
    SoCell *m = &c->mc[mc];

    if (m->casc == NULL)
        m->casc = so_bit(m, C_CASCADE) ? util_strdup(so_sum(c, mc)) : util_strdup(SO_CONST0);
    return m->casc;
}

static const char *so_q(SoCtx *c, int mc);

/* the XOR gate: the logic of the macrocell before the register and the
 * combinational output */
static const char *so_logic(SoCtx *c, int mc)
{
    SoCell *m = &c->mc[mc];
    const char *a, *b;
    char *inst, params[32];
    int inv = !so_bit(m, C_INVERT);
    const char *y1 = so_bit(m, C_PT1) ? NULL : SO_CONST1;
    const char *y2 = so_bit(m, C_PT2) ? NULL : SO_CONST1;

    if (m->logic != NULL)
        return m->logic;
    m->logic = so_printf("MC%d$xor$o", mc);
    if (so_bit(m, C_CASCADE))
        a = y2 != NULL ? y2 : so_pterm(c, mc, 1);
    else
        a = so_sum(c, mc);
    if (so_bit(m, C_XOR_B)) {
        b = so_q(c, mc);        /* the complement of the register output */
        inv ^= 1;
    } else if (!so_bit(m, C_INVERT)) {
        b = SO_CONST1;
    } else if (so_bit(m, C_CASCADE)) {
        b = y1 != NULL ? y1 : so_pterm(c, mc, 0);
    } else {
        b = y2 != NULL ? y2 : so_pterm(c, mc, 1);
    }
    inst = so_printf("MC%d$xor", mc);
    snprintf(params, sizeof params, "#(.INV(1'b%d)) ", inv);
    so_add(&c->decl, "    wire %s;\n", m->logic);
    so_add(&c->body, "    atf150x_xor %s%s (.a(%s), .b(%s), .o(%s));\n", params, inst, a, b, m->logic);
    so_sdf_cell(c, "atf150x_xor", inst);
    so_add(&c->sdf, "    (DELAY (ABSOLUTE\n");
    so_iopath(c, "a", "o", 0);
    so_iopath(c, "b", "o", 0);
    so_add(&c->sdf, "    ))\n  )\n");
    free(inst);
    return m->logic;
}

/* the combinational output of the macrocell */
static const char *so_comb(SoCtx *c, int mc)
{
    SoCell *m = &c->mc[mc];
    FitTimingCell d;
    char *inst;

    if (m->comb != NULL)
        return m->comb;
    m->comb = so_printf("MC%d$comb$o", mc);
    inst = so_printf("MC%d$comb", mc);
    so_cell_delays(c, mc, &d);
    so_simple(c, "atf150x_comb", inst, "i", so_logic(c, mc), "o", m->comb, NULL, d.comb);
    free(inst);
    return m->comb;
}

/* the data input of the register: the logic, product term 2, or the pin
 * through the fast input path */
static const char *so_data(SoCtx *c, int mc)
{
    SoCell *m = &c->mc[mc];
    FitTimingCell d;
    char *inst;

    if (m->data != NULL)
        return m->data;
    if (so_bit(m, C_DATA)) {
        m->data = util_strdup(so_logic(c, mc));
    } else if (so_bit(m, C_OUTPUT)) {
        m->data = util_strdup(so_pterm(c, mc, 1));
    } else if (m->pin == 0) {
        m->data = util_strdup(SO_CONST0);
    } else {
        m->data = so_printf("MC%d$fin$o", mc);
        inst = so_printf("MC%d$fin", mc);
        so_cell_delays(c, mc, &d);
        so_simple(c, "atf150x_fin", inst, "i", so_pin_in(c, m->pin), "o", m->data, NULL, d.fin);
        free(inst);
    }
    return m->data;
}

/* the asynchronous reset: product term 3 and the global clear */
static const char *so_clear(SoCtx *c, int mc)
{
    SoCell *m = &c->mc[mc];
    const char *pt = so_bit(m, C_PT3) ? so_pterm(c, mc, 2) : SO_CONST0;
    const char *g = so_bit(m, C_CLEAR) ? SO_CONST0 : so_gclr(c);

    if (m->clr != NULL)
        return m->clr;
    if (strcmp(pt, SO_CONST0) == 0)
        m->clr = util_strdup(g);
    else if (strcmp(g, SO_CONST0) == 0)
        m->clr = util_strdup(pt);
    else {
        m->clr = so_printf("MC%d$clr$o", mc);
        so_add(&c->decl, "    wire %s;\n", m->clr);
        so_add(&c->body, "    or MC%d$clr (%s, %s, %s);\n", mc, m->clr, pt, g);
    }
    return m->clr;
}

/* the register of macrocell mc: D or T register or latch */
static const char *so_q(SoCtx *c, int mc)
{
    SoCell *m = &c->mc[mc];
    FitTimingCell d;
    const char *data, *clk, *ce, *clr, *pre, *cell;
    char *inst;
    int latch, sel;

    if (m->q != NULL)
        return m->q;
    m->q = so_printf("MC%d$q", mc);
    latch = !so_bit(m, C_STORAGE);
    cell = latch ? "atf150x_latch" : m->toggle ? "atf150x_tff" : "atf150x_dff";
    data = so_data(c, mc);
    if (so_bit(m, C_CLOCK)) {
        clk = so_bit(m, C_PT4) ? so_pterm(c, mc, 3) : SO_CONST1;
        ce = SO_CONST1;
    } else {
        sel = so_bit(m, C_GCLK1) ? (so_bit(m, C_GCLK0) ? 0 : 2) : 1;
        clk = !so_bit(m, C_GCLK1) && so_bit(m, C_GCLK0) ? SO_CONST0 : so_gclk(c, sel);
        ce = so_bit(m, C_PT4) ? so_pterm(c, mc, 3) : SO_CONST1;
    }
    clr = so_clear(c, mc);
    pre = so_bit(m, C_PT5) && so_bit(m, C_PRESET) ? so_pterm(c, mc, 4) : SO_CONST0;
    inst = so_printf("MC%d$reg", mc);
    so_cell_delays(c, mc, &d);
    so_add(&c->decl, "    wire %s;\n", m->q);
    so_add(&c->body, "    %s #(.INIT(1'b%d), .TIMING_CHECKS(%d), .SETUP_PS(%d), .HOLD_PS(%d), "
           ".CE_SETUP_PS(%d), .CE_HOLD_PS(%d)) %s (.%s(%s), .%s(%s), .ce(%s), .ar(%s), .ap(%s), .q(%s));\n", cell,
           so_bit(m, C_INVERT), c->timing != NULL, (int)(d.setup * 1000 + 0.5), (int)(d.hold * 1000 + 0.5),
           latch ? 0 : (int)(d.ce_setup * 1000 + 0.5), latch ? 0 : (int)(d.ce_hold * 1000 + 0.5), inst, latch ? "d" : m->toggle ? "t" : "d", data, latch ? "g" : "clk", clk, ce,
           clr, pre, m->q);
    so_sdf_cell(c, cell, inst);
    so_add(&c->sdf, "    (DELAY (ABSOLUTE\n");
    if (latch) {
        so_iopath(c, "g", "q", d.clk_q);
        so_iopath(c, "d", "q", d.clk_q);
    } else {
        so_iopath(c, "(posedge clk)", "q", d.clk_q);
    }
    so_iopath(c, "ar", "q", d.clr_q);
    so_iopath(c, "ap", "q", d.pre_q);
    so_add(&c->sdf, "    ))\n    (TIMINGCHECK\n");
    if (latch) {
        so_add(&c->sdf, "      (SETUP d (negedge g) ");
        so_triple(&c->sdf, d.setup);
        so_add(&c->sdf, ")\n      (HOLD d (negedge g) ");
        so_triple(&c->sdf, d.hold);
        so_add(&c->sdf, ")\n");
    } else {
        const char *in = m->toggle ? "t" : "d";
        so_add(&c->sdf, "      (SETUP %s (posedge clk) ", in);
        so_triple(&c->sdf, d.setup);
        so_add(&c->sdf, ")\n      (HOLD %s (posedge clk) ", in);
        so_triple(&c->sdf, d.hold);
        so_add(&c->sdf, ")\n      (SETUP ce (posedge clk) ");
        so_triple(&c->sdf, d.ce_setup);
        so_add(&c->sdf, ")\n      (HOLD ce (posedge clk) ");
        so_triple(&c->sdf, d.ce_hold);
        so_add(&c->sdf, ")\n");
    }
    so_add(&c->sdf, "    )\n  )\n");
    free(inst);
    return m->q;
}

/* the feedback of macrocell mc into the switch matrix */
static const char *so_fb(SoCtx *c, int mc)
{
    SoCell *m = &c->mc[mc];

    if (mc < 1 || mc > g_dev->n_macrocells)
        return SO_CONST0;
    if (m->fb == NULL)
        m->fb = util_strdup(so_bit(m, C_FEEDBACK) ? so_comb(c, mc) : so_q(c, mc));
    return m->fb;
}

/* the output buffer of macrocell mc, when it drives its pin */
static void so_output(SoCtx *c, int mc)
{
    SoCell *m = &c->mc[mc];
    FitTimingCell d;
    const char *in, *oe;
    char *inst, x[3][32];
    int sel = so_bit(m, C_OE0) * 4 + so_bit(m, C_OE1) * 2 + so_bit(m, C_OE2);
    int od = so_bit(m, C_OPEN_DRAIN);

    if (sel == 0 || m->pin == 0)
        return;
    so_port(c, m->pin);
    c->pins[m->pin].out = 1;
    in = so_bit(m, C_OUTPUT) ? so_comb(c, mc) : so_q(c, mc);
    if (sel < 7)
        oe = so_goe(c, sel - 1);
    else
        oe = so_bit(m, C_PRESET) ? SO_CONST1 : so_pterm(c, mc, 4);
    inst = so_printf("MC%d$obuf", mc);
    so_cell_delays(c, mc, &d);
    so_add(&c->body, "    atf150x_obuf #(.OD(1'b%d)) %s (.i(%s), .oe(%s), .pad(%s));\n", od, inst, in, oe,
           c->pins[m->pin].name);
    so_sdf_cell(c, "atf150x_obuf", inst);
    so_add(&c->sdf, "    (DELAY (ABSOLUTE\n");
    so_ns(x[0], sizeof x[0], d.od);
    so_ns(x[1], sizeof x[1], d.zx);
    so_ns(x[2], sizeof x[2], d.xz);
    /* 01 10 0z z1 1z z0: the data path, then enable (z1, z0) and disable
     * (0z, 1z) through oe */
    so_add(&c->sdf, "      (IOPATH i pad ");
    so_triple(&c->sdf, d.od);
    so_add(&c->sdf, " ");
    so_triple(&c->sdf, d.od);
    if (od) {
        int i;
        for (i = 0; i < 4; i++) {
            so_add(&c->sdf, " ");
            so_triple(&c->sdf, d.od);
        }
    }
    so_add(&c->sdf, ")\n      (IOPATH oe pad");
    {
        const double v[6] = { d.zx, d.zx, d.xz, d.zx, d.xz, d.zx };
        int i;
        for (i = 0; i < 6; i++) {
            so_add(&c->sdf, " ");
            so_triple(&c->sdf, v[i]);
        }
    }
    so_add(&c->sdf, ")\n    ))\n  )\n");
    free(inst);
}

/* ------------------------------------------------------------------ */
/* Files                                                               */
/* ------------------------------------------------------------------ */

/* JTAG and power-down pins are no outputs of the design */
static int so_reserved_pin(const SoCtx *c, int pin)
{
    int i;

    if (c->pkg == NULL)
        return 0;
    for (i = 0; i < 4 && g_opt.jtag != 0; i++)
        if (c->pkg->jtag_pins[i] == pin)
            return 1;
    return (g_opt.pd1 != 0 && c->pkg->pd_pins[0] == pin) || (g_opt.pd2 != 0 && c->pkg->pd_pins[1] == pin);
}

/* the configuration bits of every macrocell, its pin, the routing */
static void so_init(SoCtx *c, FitTiming *timing, FitList *uim)
{
    int mc, i, j;

    memset(c, 0, sizeof *c);
    c->timing = timing;
    c->pkg = dev_current_package();
    c->n_pins = c->pkg != NULL ? c->pkg->n_pins : 0;
    c->pins = util_calloc((size_t)c->n_pins + 1, sizeof *c->pins);
    for (mc = 1; mc <= g_dev->n_macrocells; mc++) {
        SoCell *m = &c->mc[mc];
        jed_cell_config(mc, m->cfg, &m->toggle);
        m->pin = dev_pin_of_macrocell(g_dev_package, mc - 1);
        if (m->pin < 0 || m->pin > c->n_pins)
            m->pin = 0;
    }
    for (i = 0; i < LN(uim); i++) {
        FitList *l = uim->items[i];
        for (j = 0; j < LN(l); j++) {
            FitUimSlot *u = l->items[j];
            /* the block numbers are 1-based by now (fit_drv_number_uim_blocks) */
            if (u->block >= 1 && u->block <= FIT_MAX_BLOCKS && u->index >= 0
                && u->index < FIT_UIM_PER_BLOCK && !so_is_free(u->signal))
                c->uim[u->block - 1][u->index] = u;
        }
    }
}

static void so_free(SoCtx *c)
{
    int mc, k, b, i;

    for (mc = 0; mc <= FIT_MAX_MACROCELLS; mc++) {
        SoCell *m = &c->mc[mc];
        for (k = 0; k < 5; k++)
            free(m->pt[k]);
        free(m->fold);
        free(m->sum);
        free(m->casc);
        free(m->logic);
        free(m->comb);
        free(m->q);
        free(m->fb);
        free(m->data);
        free(m->clr);
    }
    for (i = 0; i <= c->n_pins; i++) {
        free(c->pins[i].name);
        free(c->pins[i].in_net);
    }
    free(c->pins);
    for (b = 0; b < FIT_MAX_BLOCKS; b++)
        for (i = 0; i < FIT_UIM_PER_BLOCK; i++)
            free(c->uim_net[b][i]);
    for (i = 0; i < 3; i++)
        free(c->gclk[i]);
    free(c->gclr);
    for (i = 0; i < 6; i++)
        free(c->goe[i]);
    free(c->decl.s);
    free(c->body.s);
    free(c->sdf.s);
}

static char *so_file_name(const char *out_base, const char *ext)
{
    return so_printf("%s%s", out_base, ext);
}

/* Preload addresses are physical pads, including pads whose storage is
 * used only for buried feedback. Unbonded registers have no preload key. */
static void so_write_preload(FILE *f, const SoCtx *c)
{
    int mc;
    fprintf(f, "\n    // P vectors load raw register state through its bonded pad.\n");
    for (mc = 1; mc <= g_dev->n_macrocells; mc++) {
        const SoCell *m = &c->mc[mc];
        if (m->q == NULL || m->pin == 0) continue;
        const FitSlot *slot = place_slot_of_pin(m->pin);
        if (slot != NULL && !so_is_free(slot->signal))
            fprintf(f, "    // FUSECRAFT_PRELOAD %d %s\n", m->pin, slot->signal);
        else
            fprintf(f, "    // FUSECRAFT_PRELOAD %d pin$%d\n", m->pin, m->pin);
    }
    for (int i = 0; i < LN(g_fit_slots); i++) {
        const FitSlot *slot = g_fit_slots->items[i];
        mc = slot->macrocell;
        if (mc < 1 || mc > g_dev->n_macrocells || c->mc[mc].q == NULL) continue;
        const char *name = !so_is_free(slot->buried) ? slot->buried : slot->signal;
        if (!so_is_free(name)) fprintf(f, "    // FUSECRAFT_REGISTER MC%d$reg %s\n", mc, name);
    }
    fprintf(f, "    task fusecraft$preload_begin; begin\n");
    for (mc = 1; mc <= g_dev->n_macrocells; mc++)
        if (c->mc[mc].q != NULL) fprintf(f, "        MC%d$reg.preload_begin;\n", mc);
    fprintf(f, "    end endtask\n"
               "    task fusecraft$preload; input integer pin; input value; begin\n"
               "        case (pin)\n");
    for (mc = 1; mc <= g_dev->n_macrocells; mc++) {
        const SoCell *m = &c->mc[mc];
        if (m->q != NULL && m->pin != 0)
            fprintf(f, "        %d: MC%d$reg.preload(value);\n", m->pin, mc);
    }
    fprintf(f, "        default: $display(\"FUSECRAFT_PRELOAD_ERROR invalid pin %%0d\", pin);\n"
               "        endcase\n    end endtask\n"
               "    task fusecraft$preload_end; begin\n");
    for (mc = 1; mc <= g_dev->n_macrocells; mc++)
        if (c->mc[mc].q != NULL) fprintf(f, "        MC%d$reg.preload_end;\n", mc);
    fprintf(f, "    end endtask\n");
}

/* <out_base>.vo */
static int so_write_netlist(SoCtx *c, const char *out_base, const char *module, int with_sdf)
{
    char *path = so_file_name(out_base, ".vo");
    char *sdo = so_printf("%s.sdo", module);
    char *ident = so_ident(module);
    FILE *f = file_open_write(path);
    int pin, first = 1, mc, i;

    if (f == NULL) {
        fprintf(g_msg, "Cannot write %s\n", path);
        free(path);
        free(sdo);
        free(ident);
        return 0;
    }
    fprintf(f, "// %s.vo: Verilog netlist of %s, fitted into an ATF%s (%s)\n", module, module, g_family,
            g_dev_package != NULL ? g_dev_package : "");
    fprintf(f, "// Written by %s fit%s %s.\n", PROGRAM_NAME, g_family, g_version);
    fprintf(f, "//\n// The cells are those of atf150x_cells.v (share/fusecraft/verilog); the\n"
               "// instance names give the macrocell (MC<n>), block input (<block>$uim<n>)\n"
               "// or pin (P<n>) of each element.  Ports are pin levels.\n");
    if (with_sdf)
        fprintf(f, "// The delays are in %s (SDF 3.0).  Define FUSECRAFT_SDF_ANNOTATE\n"
                   "// to have the module annotate itself from it, or annotate the instance\n"
                   "// from the testbench.\n", sdo);
    else
        fprintf(f, "// Without an SDF file the netlist simulates the logic only.\n");
    fprintf(f, "\n`timescale 1ns/1ps\n\nmodule %s (", ident);
    for (pin = 1; pin <= c->n_pins; pin++) {
        SoPin *p = &c->pins[pin];
        if (p->name == NULL || (!p->in && !p->out))
            continue;
        fprintf(f, "%s%s", first ? "" : ", ", p->name);
        first = 0;
    }
    fprintf(f, ");\n");
    for (pin = 1; pin <= c->n_pins; pin++) {
        SoPin *p = &c->pins[pin];
        char label[16];
        if (p->name == NULL || (!p->in && !p->out))
            continue;
        fprintf(f, "    %s %s;   // pin %s\n", p->in && p->out ? "inout" : p->out ? "output" : "input", p->name,
                dev_pin_name(pin, label, sizeof label));
    }
    fprintf(f, "\n%s", c->decl.s != NULL ? c->decl.s : "");
    /* the buried nodes of the design, by name */
    for (i = 0; i < LN(g_fit_slots); i++) {
        const FitSlot *s = g_fit_slots->items[i];
        char *name;
        mc = s->macrocell;
        if (so_is_free(s->buried) || mc < 1 || mc > g_dev->n_macrocells || c->mc[mc].fb == NULL)
            continue;
        name = so_ident(s->buried);
        fprintf(f, "    wire %s = %s;   // node %d\n", name, c->mc[mc].fb, mc + 600);
        free(name);
    }
    fprintf(f, "\n%s", c->body.s != NULL ? c->body.s : "");
    so_write_preload(f, c);
    if (with_sdf)
        fprintf(f, "\n`ifdef FUSECRAFT_SDF_ANNOTATE\n    initial $sdf_annotate(\"%s\");\n`endif\n", sdo);
    fprintf(f, "endmodule\n");
    fclose(f);
    free(path);
    free(sdo);
    free(ident);
    return 1;
}

/* <out_base>.sdo */
static int so_write_sdf(SoCtx *c, const char *out_base, const char *module)
{
    char *path = so_file_name(out_base, ".sdo");
    FILE *f = file_open_write(path);
    const char *p;
    char date[64];

    if (f == NULL) {
        fprintf(g_msg, "Cannot write %s\n", path);
        free(path);
        return 0;
    }
    fprintf(f, "(DELAYFILE\n  (SDFVERSION \"3.0\")\n  (DESIGN \"");
    for (p = module; *p != '\0'; p++) {
        if (*p == '"' || *p == '\\')
            fputc('\\', f);
        fputc(*p, f);
    }
    /* the time of the JEDEC file (SOURCE_DATE_EPOCH), without the line end */
    snprintf(date, sizeof date, "%s", cli_output_ctime(cli_output_time()));
    date[strcspn(date, "\r\n")] = '\0';
    fprintf(f, "\")\n  (DATE \"%s\")\n", date);
    fprintf(f, "  (VENDOR \"%s\")\n  (PROGRAM \"fit%s\")\n  (VERSION \"%s\")\n", PROGRAM_NAME, g_family,
            g_version);
    fprintf(f, "  (DIVIDER .)\n  (PROCESS \"%s\")\n  (TIMESCALE 1ns)\n", timing_model_text(c->timing));
    fprintf(f, "%s)\n", c->sdf.s != NULL ? c->sdf.s : "");
    fclose(f);
    free(path);
    return 1;
}

int simout_write(const char *out_base, FitEntity *ent, FitList *slots, FitList *uim)
{
    static const char *const techs[] = { "AS", "ASV", "BE" };
    SoCtx *c = util_calloc(1, sizeof *c);
    int with_sdf = g_opt.verilog_sim == 2;
    FitTiming *timing = with_sdf ? timing_open(ent, slots, uim) : NULL;
    char *module = util_base_name(out_base);
    int mc, ok;

    if (with_sdf && timing == NULL) {
        fprintf(g_msg, " Timing data for ATF%s%s is not available yet: no SDF file is written\n", g_family,
                techs[timing_current_tech()]);
        with_sdf = 0;
    }
    so_init(c, timing, uim);
    for (mc = 1; mc <= g_dev->n_macrocells; mc++)
        if (!so_reserved_pin(c, c->mc[mc].pin))
            so_output(c, mc);
    ok = so_write_netlist(c, out_base, module, with_sdf);
    if (ok && with_sdf)
        ok = so_write_sdf(c, out_base, module);
    so_free(c);
    free(c);
    timing_close(&timing);
    free(module);
    return ok;
}
