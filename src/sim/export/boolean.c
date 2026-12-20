/* SPDX-License-Identifier: BSD-2-Clause
 * Boolean source profiles. Keep storage separate from the pad so that a
 * disabled driver cannot turn register feedback into an input reference.
 */
#include "../isplsi.h"
#include "graph.h"
#include <string.h>

enum language { OPAL, ALT, ABEL, AHDL, PLUSASM };

static const struct syntax {
    const char *low, *high, *inv, *product, *sum, *exclusive, *end;
} syntax[] = {
    {"gnd", "vcc", "/", "*", "+", ":+:", ""},
    {"gnd", "vcc", "!", "&", "#", "$", ""},
    {"0", "1", "!", "&", "#", "$", ";"},
    {"GND", "VCC", "!", "&", "#", "$", ";"},
    {"GND", "VCC", "/", "*", "+", ":+:", ";"}
};

/* The pins of an ispLEVER project are locked in its .xpn, which takes
 * ball names too, and its .par sets pull-up and slew. An XACT project
 * (xact) locks each pin in the source, as XEMAKE6 reads it. */
static void declarations(FILE *out, const graph_t *g, enum language lang, int isplever, int xact)
{
    if (lang == PLUSASM) fputs("TITLE RECOVER\nCHIP RECOVER XEPLD\n", out);
    else if (lang == AHDL) fputs("SUBDESIGN recovered\n(\n", out);
    else if (lang == ABEL) fputs("MODULE recovered\n", out);
    else fprintf(out, "chip recovered %s\n\n", g->device);
    for (unsigned i = 1; i <= g->npins; i++) {
        const pad_t *p = &g->pins[i];
        if (!p->input && !p->output) continue;
        if (lang == AHDL)
            fprintf(out, "  %s : %s;\n", p->name,
                    p->input && p->output ? "BIDIR" : p->output ? "OUTPUT" : "INPUT");
        else if (lang == PLUSASM && xact && p->ball[0])
            fprintf(out, "%s %s PIN %s\n", p->output ? "OUTPUTPIN" : "INPUTPIN", p->name, p->ball);
        else if (lang == PLUSASM && xact)
            fprintf(out, "%s %s PIN %u\n", p->output ? "OUTPUTPIN" : "INPUTPIN", p->name, i);
        else if (lang == PLUSASM) fprintf(out, "%s %s\n", p->output ? "OUTPUTPIN" : "INPUTPIN", p->name);
        else if (lang == ABEL && isplever) fprintf(out, "  %s pin;\n", p->name);
        else if (lang == ABEL) fprintf(out, "  %s pin %u;\n", p->name, i);
        else fprintf(out, "%s=%u\n", p->name, i);
    }
    if (lang == ABEL && !isplever && !strncmp(g->device, "isplsi", 6)) {
        /* The fitter takes both from its PULL and SLOWSLEW options. */
        for (unsigned i = 1; i <= g->npins; i++) {
            const pad_t *p = &g->pins[i];
            if (!p->input && !p->output) continue;
            if (p->termination == 2) fprintf(out, "  PLSI property 'PULLUP %s';\n", p->name);
            if (p->slow) fprintf(out, "  PLSI property 'SLOWSLEW %s';\n", p->name);
        }
    }
    if (lang == ABEL && isplever && !strncmp(g->device, "isplsi", 6)) {
        /* Fitter attributes: open drain of the ispLSI 2000, which the
         * fitter sets for the whole device (the project's options.par
         * carries it too), and the routing pool bypass of the 1048C. */
        if (lsi2_drain_marked()) fputs("  PLSI PROPERTY 'OPENDRAIN ON';\n", out);
        for (unsigned i = 1; i <= g->npins; i++)
            if (g->pins[i].output && lsi_bypass_pin(i))
                fprintf(out, "  PLSI PROPERTY 'CRIT %s';\n", g->pins[i].name);
    }
    if (lang == AHDL) fputs(")\nVARIABLE\n", out);
    if (lang == AHDL || lang == ABEL || lang == PLUSASM) {
        for (unsigned i = 0; i < g->count; i++) {
            if (!g->nets[i].op) continue;
            int reg = g->nets[i].op == G_STATE;
            if (lang == AHDL) fprintf(out, "  n%u : %s;\n", i, reg ? "DFF" : "NODE");
            else if (lang == PLUSASM) fprintf(out, "NODE n%u\n", i);
            else fprintf(out, "  n%u node istype '%s';\n", i, reg ? "reg" : "com");
        }
    }
    /* ispLSI storage is a latch only in an I/O cell, where the fitter
     * puts a node of REGTYPE IOC (lattice.tbl: 'REGTYPE %SIG %S'). */
    for (unsigned i = 0; lang == ABEL && isplever && i < g->nregs; i++)
        if (g->regs[i].q && g->regs[i].latch)
            fprintf(out, "  PLSI property 'REGTYPE n%u IOC';\n", g->regs[i].q);
    if (lang == AHDL) {
        for (unsigned i = 1; i <= g->npins; i++) {
            const pad_t *p = &g->pins[i];
            if (p->output && (p->drain || p->enable != 1 || p->input)) fprintf(out, "  t%u : TRI;\n", i);
        }
        fputs("BEGIN\n", out);
    } else fputs(xact ? "\nEQUATIONS\n" : "\nequations\n", out);
}

static void storage(FILE *out, const storage_t *r, enum language lang)
{
    const struct syntax *s = &syntax[lang];
    unsigned q = r->q;
    if (r->latch) {
        /* Only ispLSI I/O cell latches get here, transparent while .LH
         * is high. Their clear is the global reset pin, which reaches
         * them through Y1_AS_RESET: an explicit .AR would make the
         * compiler build the latch from gates in a GLB instead. */
        fprintf(out, "  n%u := n%u;\n  n%u.lh = n%u;\n", q, r->data, q, r->clock);
        return;
    }
    fprintf(out, lang == PLUSASM ? "  n%u := " : "  n%u.d = ", q);
    if (r->sync_set) fprintf(out, "n%u %s ", r->sync_set, s->sum);
    if (r->enable != 1) fprintf(out, "(n%u %s ", r->enable, s->product);
    if (r->toggle) fprintf(out, "(n%u %s n%u)", q, s->exclusive, r->data);
    else fprintf(out, "n%u", r->data);
    if (r->enable != 1)
        fprintf(out, ") %s (%sn%u %s n%u)", s->sum, s->inv, r->enable, s->product, q);
    fprintf(out, "%s\n  n%u.%s = n%u%s\n", s->end, q, lang <= ALT ? "c" : lang == PLUSASM ? "CLKF" : "clk",
            r->clock, s->end);
    if (lang == AHDL) {
        /* A DFF whose clrn and prn are both low is unknown, as the
         * device is unless it resets first; then the preset gives way. */
        if (r->clear) fprintf(out, "  n%u.clrn = !n%u;\n", q, r->clear);
        if (r->preset && r->clear && r->reset_first)
            fprintf(out, "  n%u.prn = !(n%u & !n%u);\n", q, r->preset, r->clear);
        else if (r->preset) fprintf(out, "  n%u.prn = !n%u;\n", q, r->preset);
    } else if (lang == PLUSASM) {
        if (r->clear) fprintf(out, "  n%u.RSTF = n%u;\n", q, r->clear);
        if (r->preset) fprintf(out, "  n%u.SETF = n%u;\n", q, r->preset);
    } else {
        if (r->clear) fprintf(out, "  n%u.%s = n%u%s\n", q, lang == ABEL ? "ar" : "re", r->clear, s->end);
        if (r->preset) fprintf(out, "  n%u.%s = n%u%s\n", q, lang == ABEL ? "ap" : "pr", r->preset, s->end);
    }
}

static int pad_net(const graph_t *g, unsigned n)
{
    while (n < g->count && g->nets[n].op == G_WIRE) n = g->nets[n].a;
    return n < g->count && g->nets[n].op == G_PAD;
}

/* An ispLSI latch: an I/O cell latch of its pad, cleared by the active
 * low global reset pin at most. */
static int io_latch(const graph_t *g, const storage_t *r)
{
    return pad_net(g, r->data) && r->enable == 1 && !r->toggle && !r->preset && !r->sync_set &&
           (!r->clear || (r->clear < g->count && g->nets[r->clear].op == G_NOT &&
                          pad_net(g, g->nets[r->clear].a)));
}

int graph_boolean(FILE *out, const graph_t *g, const char *format, char *error, size_t size)
{
    int isplever = !strcmp(format, "abel-isplever");
    /* plusasm-xact: the source of an XACT project, which the vendor
     * fitter rebuilds and jedcompare checks, so output enables may be
     * written. A register that powers up high passes without a
     * statement: XEMAKE6 picks the polarity of each register, so the
     * source cannot set the level (project.json warns), and validation
     * shows whether the refit powers up alike. */
    int xact = !strcmp(format, "plusasm-xact");
    enum language lang = !strcmp(format, "plusasm") || xact ? PLUSASM :
                         !strcmp(format, "ahdl") ? AHDL : !strcmp(format, "abel") || isplever ? ABEL :
                         !strcmp(format, "opal-alt") ? ALT : OPAL;
    const struct syntax *s = &syntax[lang];
    for (unsigned i = 0; i < g->nregs; i++) {
        const storage_t *r = &g->regs[i];
        if (!r->q) continue;
        const char *reason = r->dual ? "dual-edge storage" :
                             r->init == SIM_SEQ_X ? "an unknown power-up level" :
                             r->init && !xact ? "nonzero register initialization" :
                             r->latch && !(isplever && io_latch(g, r)) ? "transparent latch" :
                             r->clear && r->preset && lang != AHDL ?
                             "simultaneous asynchronous controls" : NULL;
        if (reason) {
            snprintf(error, size, "%s n%u: %s cannot preserve %s", g->device, r->q, format, reason);
            return 0;
        }
    }
    for (unsigned i = 1; i <= g->npins; i++) {
        const pad_t *p = &g->pins[i];
        if (lang == PLUSASM && p->output && (p->drain || (p->enable != 1 && !xact))) {
            snprintf(error, size, "%s P%u: PLUSASM tristate control is unverified", g->device, i);
            return 0;
        }
        if (lang == PLUSASM && (p->input || p->output) && strlen(p->name) > 31) {
            snprintf(error, size, "%s P%u: PLUSASM identifier exceeds 31 characters", g->device, i);
            return 0;
        }
        if (p->input && p->output && lang != AHDL) {
            snprintf(error, size, "%s P%u: %s cannot preserve pad readback", g->device, i, format);
            return 0;
        }
    }
    declarations(out, g, lang, isplever, xact);
    for (unsigned i = 0; i < g->count; i++) {
        net_t n = g->nets[i];
        if (!n.op) continue;
        if (n.op == G_STATE) {
            storage(out, &g->regs[n.a], lang);
            continue;
        }
        fprintf(out, "  n%u = ", i);
        switch (n.op) {
        case G_CONST: fputs(n.a ? s->high : s->low, out); break;
        case G_PAD: fputs(g->pins[n.a].name, out); break;
        case G_NOT: fprintf(out, "%sn%u", s->inv, n.a); break;
        case G_WIRE: fprintf(out, "n%u", n.a); break;
        default:
            fprintf(out, "n%u %s n%u", n.a, n.op == G_OR ? s->sum :
                    n.op == G_AND ? s->product : s->exclusive, n.b);
        }
        fprintf(out, "%s\n", s->end);
    }
    /* With the ispLSI 2000 device-wide open-drain option the pads
     * themselves drive low only. */
    int native_drain = lang == ABEL && isplever && !strncmp(g->device, "isplsi", 6) && lsi2_drain_marked();
    for (unsigned i = 1; i <= g->npins; i++) {
        const pad_t *p = &g->pins[i];
        if (!p->output) continue;
        /* A pad that logic reads back is a BIDIR port driven through a
         * TRI, so that reading the port reads the pad. */
        if (lang == AHDL && (p->enable != 1 || p->drain || p->input)) {
            fprintf(out, "  %s = t%u;\n  t%u.in = n%u;\n  t%u.oe = n%u",
                    p->name, i, i, p->drive, i, p->enable);
        } else {
            fprintf(out, "  %s = n%u%s\n", p->name, p->drive, s->end);
            if (p->enable == 1 && (!p->drain || native_drain)) continue;
            fprintf(out, "  %s.%s = n%u", p->name, lang == PLUSASM ? "TRST" : "oe", p->enable);
        }
        if (p->drain && !native_drain) fprintf(out, " %s %sn%u", s->product, s->inv, p->drive);
        fprintf(out, "%s\n", s->end);
    }
    if (lang == AHDL) fputs("END;\n", out);
    if (lang == ABEL) fputs("END recovered\n", out);
    return !ferror(out);
}
