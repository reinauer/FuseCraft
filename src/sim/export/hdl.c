/* SPDX-License-Identifier: BSD-2-Clause
 * Portable functional models. Pin directions refer to the pad. Output
 * data and register feedback stay separate even on a bidirectional pad.
 */
#include "graph.h"
#include "source.h"
#include "../pld/cupl.h"
#include "sim_export.h"
#include "platform.h"
#include "sim_seq.h"
#include "devlib.h"
#include "locate.h"
#include "../../lc4k/lc4k_dev.h"
#include "max7.h"
#include "rtl_devices.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static void verilog_reg(FILE *f, const storage_t *r)
{
    unsigned q = r->q;
    if (r->latch) fputs("  always @* begin\n", f);
    else {
        /* Verilog posedge includes X -> 1, including initial settling
         * of an inverted clock. Require an observed low level first. */
        fprintf(f, "  reg prev%u;\n  always @(n%u", q, r->clock);
        if (r->clear) fprintf(f, " or n%u", r->clear);
        if (r->preset) fprintf(f, " or n%u", r->preset);
        fputs(") begin\n", f);
    }
    fputs("    ", f);
    if (!r->reset_first && r->clear && r->preset)
        fprintf(f, "if (n%u && n%u) n%u <= 1'bx;\n    else ", r->clear, r->preset, q);
    if (r->clear) fprintf(f, "if (n%u) n%u <= 1'b0;\n    else ", r->clear, q);
    if (r->preset) fprintf(f, "if (n%u) n%u <= 1'b1;\n    else ", r->preset, q);
    if (r->latch) fprintf(f, "if (n%u) ", r->clock);
    else if (r->dual)
        fprintf(f, "if ((prev%u === 1'b0 && n%u === 1'b1) || (prev%u === 1'b1 && n%u === 1'b0)) ",
                q, r->clock, q, r->clock);
    else fprintf(f, "if (prev%u === 1'b0 && n%u === 1'b1) ", q, r->clock);
    if (r->sync_set) fprintf(f, "if (n%u) n%u <= 1'b1;\n    else ", r->sync_set, q);
    if (r->enable != 1) fprintf(f, "if (n%u) ", r->enable);
    fprintf(f, "n%u <= ", q);
    if (r->toggle) fprintf(f, "n%u ^ ", q);
    fprintf(f, "n%u;\n", r->data);
    if (!r->latch) fprintf(f, "    prev%u = n%u;\n", q, r->clock);
    fputs("  end\n", f);
}

static void vhdl_reg(FILE *f, const storage_t *r)
{
    unsigned q = r->q;
    unsigned sense[] = {r->clock, r->clear, r->preset, r->data, r->enable, r->sync_set};
    fputs("  process(", f);
    for (int i = 0; i < (r->latch ? 6 : 3); i++) {
        if (i && !sense[i]) continue;
        int duplicate = 0;
        for (int j = 0; j < i; j++) if (sense[j] == sense[i]) duplicate = 1;
        if (!duplicate) fprintf(f, "%sn%u", i ? ", " : "", sense[i]);
    }
    fputs(")\n  begin\n    if ", f);
    if (!r->reset_first && r->clear && r->preset)
        fprintf(f, "n%u = '1' and n%u = '1' then n%u <= 'X';\n    elsif ", r->clear, r->preset, q);
    if (r->clear) fprintf(f, "n%u = '1' then n%u <= '0';\n    elsif ", r->clear, q);
    if (r->preset) fprintf(f, "n%u = '1' then n%u <= '1';\n    elsif ", r->preset, q);
    if (r->dual)
        fprintf(f, "rising_edge(n%u) or falling_edge(n%u) then\n", r->clock, r->clock);
    else fprintf(f, r->latch ? "n%u = '1' then\n" : "rising_edge(n%u) then\n", r->clock);
    if (r->sync_set) fprintf(f, "      if n%u = '1' then n%u <= '1';\n      else\n", r->sync_set, q);
    if (r->enable != 1) fprintf(f, "      if n%u = '1' then\n", r->enable);
    fprintf(f, "      n%u <= ", q);
    if (r->toggle) fprintf(f, "n%u xor ", q);
    fprintf(f, "n%u;\n", r->data);
    if (r->enable != 1) fputs("      end if;\n", f);
    if (r->sync_set) fputs("      end if;\n", f);
    fputs("    end if;\n  end process;\n", f);
}

/* Synthesizable storage for a vendor flow: asynchronous clear before
 * preset, then the rising clock edge. native_check() has refused the
 * forms these cannot express. */
static void native_verilog_reg(FILE *f, const storage_t *r)
{
    unsigned q = r->q;
    fprintf(f, "  always @(posedge n%u", r->clock);
    if (r->clear) fprintf(f, " or posedge n%u", r->clear);
    if (r->preset) fprintf(f, " or posedge n%u", r->preset);
    fputs(")\n    ", f);
    if (r->clear) fprintf(f, "if (n%u) n%u <= 1'b0;\n    else ", r->clear, q);
    if (r->preset) fprintf(f, "if (n%u) n%u <= 1'b1;\n    else ", r->preset, q);
    if (r->sync_set) fprintf(f, "if (n%u) n%u <= 1'b1;\n    else ", r->sync_set, q);
    if (r->enable != 1) fprintf(f, "if (n%u) ", r->enable);
    fprintf(f, "n%u <= ", q);
    if (r->toggle) fprintf(f, "n%u ^ ", q);
    fprintf(f, "n%u;\n", r->data);
}

static void native_vhdl_reg(FILE *f, const storage_t *r)
{
    unsigned q = r->q;
    fprintf(f, "  process(n%u", r->clock);
    if (r->clear && r->clear != r->clock) fprintf(f, ", n%u", r->clear);
    if (r->preset && r->preset != r->clock && r->preset != r->clear) fprintf(f, ", n%u", r->preset);
    fputs(")\n  begin\n    if ", f);
    if (r->clear) fprintf(f, "n%u = '1' then n%u <= '0';\n    elsif ", r->clear, q);
    if (r->preset) fprintf(f, "n%u = '1' then n%u <= '1';\n    elsif ", r->preset, q);
    fprintf(f, "rising_edge(n%u) then\n", r->clock);
    if (r->sync_set) fprintf(f, "      if n%u = '1' then n%u <= '1';\n      else\n", r->sync_set, q);
    if (r->enable != 1) fprintf(f, "      if n%u = '1' then\n", r->enable);
    fprintf(f, "      n%u <= ", q);
    if (r->toggle) fprintf(f, "n%u xor ", q);
    fprintf(f, "n%u;\n", r->data);
    if (r->enable != 1) fputs("      end if;\n", f);
    if (r->sync_set) fputs("      end if;\n", f);
    fputs("    end if;\n  end process;\n", f);
}

/* The native profile targets the XC9500 families in Xilinx ISE,
 * MAX 7000 in Quartus II and the GALs and PALs of FuseCraft's own Verilog
 * and VHDL front ends (cupl --top). */
enum { PORTABLE, NATIVE_ISE, NATIVE_QUARTUS, NATIVE_FUSECRAFT };
static int native_vendor(const graph_t *g)
{
    return !strncmp(g->device, "xc95", 4) ? NATIVE_ISE : !strncmp(g->device, "epm7", 4) ? NATIVE_QUARTUS : 0;
}

static int native_check(const graph_t *g, char *error, size_t size)
{
    int vendor = native_vendor(g);
    if (!vendor) {
        snprintf(error, size, "no native HDL profile for %s, use --profile=portable", g->device);
        return 0;
    }
    for (unsigned i = 0; i < g->nregs; i++) {
        const storage_t *r = &g->regs[i];
        if (!r->q) continue;
        if (r->latch || r->dual || r->sync_set || (!r->reset_first && r->clear && r->preset)) {
            snprintf(error, size, "%s: native HDL cannot express storage n%u", g->device, r->q);
            return 0;
        }
    }
    /* Quartus II has the OPNDRN primitive; ISE has no such form. */
    for (unsigned i = 1; i <= g->npins && vendor == NATIVE_ISE; i++) {
        if (g->pins[i].output && g->pins[i].drain) {
            snprintf(error, size, "%s: native HDL cannot express open drain on %s",
                     g->device, g->pins[i].name);
            return 0;
        }
    }
    return 1;
}

/* native is PORTABLE, NATIVE_ISE or NATIVE_QUARTUS. keep, NULL or one
 * flag per net, names the nets that synthesis must keep as cells. */
static void write_hdl(FILE *f, const graph_t *g, int vhdl, int native, const unsigned char *keep)
{
    if (native)
        fprintf(f, "%s %s synthesizable model for %s, package pins\n", vhdl ? "--" : "//",
                g->device, native == NATIVE_QUARTUS ? "Quartus II" :
                native == NATIVE_FUSECRAFT ? "FuseCraft (cupl --top recovered)" : "Xilinx ISE");
    else
        fprintf(f, "%s %s functional model, package pin levels\n", vhdl ? "--" : "//", g->device);
    int drains = 0;
    for (unsigned i = 1; i <= g->npins && native == NATIVE_QUARTUS; i++)
        drains += g->pins[i].output && g->pins[i].drain;
    if (vhdl)
        fprintf(f, "library ieee;\nuse ieee.std_logic_1164.all;\n%s\nentity recovered is\n  port (\n",
                drains ? "library altera;\nuse altera.altera_primitives_components.all;\n" : "");
    else
        fputs("module recovered (\n", f);
    int first = 1;
    for (unsigned i = 1; i <= g->npins; i++) {
        const pad_t *p = &g->pins[i];
        if (!p->input && !p->output) continue;
        if (!first) fputs(vhdl ? ";\n" : ",\n", f);
        first = 0;
        if (vhdl) fprintf(f, "    %s : %s std_logic", p->name, p->input ?
                          (p->output ? "inout" : "in") : "out");
        else fprintf(f, "    %s wire %s", p->input ?
                     (p->output ? "inout" : "input") : "output", p->name);
    }
    fputs(vhdl ? "\n  );\nend recovered;\n\narchitecture rtl of recovered is\n" : "\n);\n", f);
    for (unsigned i = 1; i <= g->npins && !vhdl && !native; i++) {
        /* A pull resistor is a weak driver on the pad. */
        const pad_t *p = &g->pins[i];
        if ((p->input || p->output) && (p->termination == 2 || p->termination == 3))
            fprintf(f, "  %s (%s);\n", p->termination == 2 ? "pullup" : "pulldown", p->name);
    }
    for (unsigned i = 0; i < g->count; i++) {
        net_t n = g->nets[i];
        if (!n.op) continue;
        if (vhdl) fprintf(f, "  signal n%u : std_logic", i);
        else fprintf(f, "  %s%s n%u", keep && keep[i] ? "(* keep *) " : "",
                     n.op == G_STATE ? "reg" : "wire", i);
        if (n.op == G_STATE) {
            int init = g->regs[n.a].init;
            /* An unknown power-up state has no synthesizable form;
             * FuseCraft takes the power-up state from the device. */
            if (!native || (init != SIM_SEQ_X && native != NATIVE_FUSECRAFT))
                fprintf(f, vhdl ? " := '%c'" : " = 1'b%c", init == SIM_SEQ_X ? 'X' : '0'+init);
        }
        fputs(";\n", f);
    }
    /* The data of an open-drain buffer with an enable. */
    for (unsigned i = 1; i <= g->npins && vhdl && drains; i++)
        if (g->pins[i].output && g->pins[i].drain && g->pins[i].enable != 1)
            fprintf(f, "  signal od%u : std_logic;\n", i);
    for (unsigned i = 0, n = 0; vhdl && keep && i < g->count; i++) {
        if (!keep[i]) continue;
        if (!n++) fputs("  attribute keep : boolean;\n", f);
        fprintf(f, "  attribute keep of n%u : signal is true;\n", i);
    }
    if (vhdl) fputs("begin\n", f);
    for (unsigned i = 0; i < g->count; i++) {
        net_t n = g->nets[i];
        if (!n.op || n.op == G_STATE) continue;
        fprintf(f, vhdl ? "  n%u <= " : "  assign n%u = ", i);
        switch (n.op) {
        case G_CONST: fprintf(f, vhdl ? "'%u'" : "1'b%u", n.a); break;
        case G_PAD: {
            const pad_t *p = &g->pins[n.a];
            const char *s = p->name;
            if (native) {
                /* Termination is a fitter option in the project. */
                fputs(s, f);
            } else if (p->termination == 1) {
                if (vhdl) fprintf(f, "n%u when %s = 'Z' else %s", i, s, s);
                else fprintf(f, "(%s === 1'bz) ? n%u : %s", s, i, s);
            } else {
                char off = p->termination == 2 ? '1' : p->termination == 3 ? '0' : 'X';
                if (vhdl) fprintf(f, "'%c' when %s = 'Z' else %s", off, s, s);
                else fprintf(f, "(%s === 1'bz) ? 1'b%c : %s", s, off, s);
            }
            break;
        }
        case G_NOT: fprintf(f, vhdl ? "not n%u" : "~n%u", n.a); break;
        case G_WIRE: fprintf(f, "n%u", n.a); break;
        case G_AND: fprintf(f, vhdl ? "n%u and n%u" : "n%u & n%u", n.a, n.b); break;
        case G_OR: fprintf(f, vhdl ? "n%u or n%u" : "n%u | n%u", n.a, n.b); break;
        case G_XOR: fprintf(f, vhdl ? "n%u xor n%u" : "n%u ^ n%u", n.a, n.b); break;
        default: break;
        }
        fputs(";\n", f);
    }
    for (unsigned i = 0; i < g->nregs; i++) {
        const storage_t *r = &g->regs[i];
        if (!r->q) continue;
        if (native && vhdl) native_vhdl_reg(f, r);
        else if (native) native_verilog_reg(f, r);
        else if (vhdl) vhdl_reg(f, r);
        else verilog_reg(f, r);
    }
    for (unsigned i = 1; i <= g->npins; i++) {
        const pad_t *p = &g->pins[i];
        if (!p->output) continue;
        if (native == NATIVE_QUARTUS && p->drain) {
            /* An open-drain pad drives low when enabled and low, else
             * floats: OPNDRN floats its output when its input is high. */
            if (p->enable == 1 && vhdl)
                fprintf(f, "  od_%s: opndrn port map (a_in => n%u, a_out => %s);\n", p->name, p->drive,
                        p->name);
            else if (p->enable == 1)
                fprintf(f, "  opndrn od_%s (.in(n%u), .out(%s));\n", p->name, p->drive, p->name);
            else if (vhdl)
                fprintf(f, "  od%u <= n%u or not n%u;\n"
                        "  od_%s: opndrn port map (a_in => od%u, a_out => %s);\n",
                        i, p->drive, p->enable, p->name, i, p->name);
            else
                fprintf(f, "  opndrn od_%s (.in(n%u | ~n%u), .out(%s));\n", p->name, p->drive, p->enable,
                        p->name);
        } else if (native && p->enable == 1) {
            fprintf(f, vhdl ? "  %s <= n%u;\n" : "  assign %s = n%u;\n", p->name, p->drive);
        } else if (native && vhdl) {
            fprintf(f, "  %s <= n%u when n%u = '1' else 'Z';\n", p->name, p->drive, p->enable);
        } else if (vhdl) {
            fprintf(f, "  %s <= 'Z' when n%u = '0' ", p->name, p->enable);
            if (p->drain) fprintf(f, "or n%u = '1' ", p->drive);
            fprintf(f, "else n%u when n%u = '1' else 'X';\n", p->drive, p->enable);
        } else {
            fprintf(f, "  assign %s = n%u ", p->name, p->enable);
            if (p->drain) fprintf(f, "& ~n%u ", p->drive);
            fprintf(f, "? n%u : 1'bz;\n", p->drive);
        }
    }
    fputs(vhdl ? "end rtl;\n" : "endmodule\n", f);
}

/* The package pin a control comes from through wires and inverters, or 0. */
static unsigned control_pin(const graph_t *g, unsigned id)
{
    for (unsigned depth = 0; id < g->count && depth < 64; depth++) {
        net_t n = g->nets[id];
        if (n.op == G_PAD) return n.a;
        if (n.op != G_WIRE && n.op != G_NOT) return 0;
        id = n.a;
    }
    return 0;
}

/* The state is read by logic: a gate, a control or data input of
 * storage, or the pad of another cell takes it through wires and
 * inverters. Its own pad does not count. */
static int fed_back(const graph_t *g, const storage_t *self)
{
    unsigned q = self->q;
    unsigned char *alias = calloc(g->count, 1);
    if (!alias) return 0;
    alias[q] = 1;
    for (int changed = 1; changed;) {
        changed = 0;
        for (unsigned i = 0; i < g->count; i++) {
            net_t n = g->nets[i];
            if (!alias[i] && (n.op == G_WIRE || n.op == G_NOT) && n.a < g->count && alias[n.a])
                alias[i] = changed = 1;
        }
    }
    int read = 0;
    for (unsigned i = 0; i < g->count && !read; i++) {
        net_t n = g->nets[i];
        if (n.op == G_AND || n.op == G_OR || n.op == G_XOR)
            read = (n.a < g->count && alias[n.a]) || (n.b < g->count && alias[n.b]);
    }
    for (unsigned i = 0; i < g->nregs && !read; i++) {
        const storage_t *r = &g->regs[i];
        if (!r->q) continue;
        unsigned in[] = {r->data, r->clock, r->enable, r->clear, r->preset, r->sync_set};
        for (size_t k = 0; k < sizeof(in) / sizeof(*in); k++)
            if (in[k] < g->count && alias[in[k]]) read = 1;
    }
    for (unsigned i = 1; i <= g->npins && !read; i++) {
        const pad_t *p = &g->pins[i];
        if (p->output && p->cell[0] && self->cell[0] && p->drive < g->count && alias[p->drive] &&
            strcmp(p->cell, self->cell))
            read = 1;
    }
    free(alias);
    return read;
}

static void put_cell(FILE *f, const char *cell)
{
    if (cell[0]) fprintf(f, ",\"cell\":\"%s\"", cell);
}

/* "clock_pin":n and the like, for controls that come straight from a pin. */
static void put_control(FILE *f, const graph_t *g, const char *key, unsigned id)
{
    unsigned pin = id > 1 ? control_pin(g, id) : 0;
    if (pin) fprintf(f, ",\"%s_pin\":%u", key, pin);
}

static void write_json(FILE *f, const graph_t *g)
{
    static const char *const kinds[] = {
        "unused", "constant", "wire", "not", "and", "or", "xor", "pad", "state"
    };
    fprintf(f, "{\"schema\":1,\"device\":\"%s\",\"npins\":%u,", g->device, g->npins);
    if (g->signature[0]) fprintf(f, "\"signature\":\"%s\",", g->signature);
    fputs("\"ports\":[", f);
    int first = 1;
    for (unsigned i = 1; i <= g->npins; i++) {
        const pad_t *p = &g->pins[i];
        if (!p->input && !p->output) continue;
        fprintf(f, "%s\n{\"pin\":%u,\"name\":\"%s\",\"read\":%d,\"output\":%d,"
                "\"data\":%u,\"enable\":%u,\"open_drain\":%d,\"termination\":%d,\"active_low_label\":%d,\"ball\":\"%s\"%s",
                first ? "" : ",", i, p->name, p->input, p->output, p->drive, p->enable,
                p->drain, p->termination, p->label_low, p->ball, p->slow ? ",\"slew\":\"slow\"" : "");
        put_cell(f, p->cell);
        if (p->output) put_control(f, g, "enable", p->enable);
        fputc('}', f);
        first = 0;
    }
    /* The package pins that are no port: supplies and unconnected pins. */
    fputs("],\"power\":[", f);
    first = 1;
    for (unsigned i = 1; i <= g->npins; i++) {
        const pad_t *p = &g->pins[i];
        if (!p->power || p->input || p->output) continue;
        fprintf(f, "%s\n{\"pin\":%u,\"net\":\"%s\",\"ball\":\"%s\"}", first ? "" : ",", i, p->power, p->ball);
        first = 0;
    }
    fputs("],\"nc\":[", f);
    first = 1;
    for (unsigned i = 1; i <= g->npins; i++) {
        const pad_t *p = &g->pins[i];
        if (!p->nc || p->power || p->input || p->output) continue;
        fprintf(f, "%s\n{\"pin\":%u,\"ball\":\"%s\"}", first ? "" : ",", i, p->ball);
        first = 0;
    }
    fputs("],\"nodes\":[", f);
    for (unsigned i = 0; i < g->count; i++) {
        net_t n = g->nets[i];
        if (n.op) fprintf(f, "%s\n[%u,\"%s\",%u,%u]", i ? "," : "", i, kinds[n.op], n.a, n.b);
    }
    fputs("],\"storage\":[", f);
    first = 1;
    for (unsigned i = 0; i < g->nregs; i++) {
        const storage_t *r = &g->regs[i];
        if (!r->q) continue;
        fprintf(f, "%s\n{\"id\":%u,\"q\":%u,\"data\":%u,\"clock\":%u,\"enable\":%u,"
                "\"clear\":%u,\"preset\":%u,\"sync_set\":%u,\"initial\":%s,"
                "\"toggle\":%d,\"latch\":%d,\"reset_first\":%d%s", first ? "" : ",",
                i, r->q, r->data, r->clock, r->enable, r->clear, r->preset, r->sync_set,
                r->init == SIM_SEQ_X ? "\"X\"" : r->init ? "1" : "0",
                r->toggle, r->latch, r->reset_first, r->dual ? ",\"dual_edge\":1" : "");
        put_cell(f, r->cell);
        put_control(f, g, "clock", r->clock);
        put_control(f, g, "enable", r->enable);
        put_control(f, g, "clear", r->clear);
        put_control(f, g, "preset", r->preset);
        put_control(f, g, "sync_set", r->sync_set);
        fprintf(f, ",\"feedback\":%d}", fed_back(g, r));
        first = 0;
    }
    fputs("]}\n", f);
}

static int read_names(graph_t *g, char *line, int explicit_names)
{
    for (char *w = strtok(line, " \r\n\t"); w; w = strtok(NULL, " \r\n\t")) {
        if (*w == '#' && explicit_names) break;
        char *colon = strrchr(w, ':');
        if (!colon || colon == w || colon - w > 79 || !isdigit((unsigned char)colon[1]))
            return 0;
        *colon++ = 0;
        char *end;
        unsigned long pin = strtoul(colon, &end, 10);
        if (*end || !pin || pin > g->npins || !strcmp(w, "/")) return 0;
        for (unsigned i = 1; i <= g->npins; i++) {
            const pad_t *other = &g->pins[i];
            if (other->named == explicit_names && other->name[0] &&
                !strcasecmp(other->name, w + (*w == '/'))) return 0;
        }
        pad_t *p = &g->pins[pin];
        if (p->name[0] && p->named == explicit_names) return 0;
        p->named = explicit_names;
        p->label_low = *w == '/';
        strcpy(p->name, w + p->label_low);
    }
    return 1;
}

/* "NAME : 18 : in", one pin per note, as "NAME:18"; the heading
 * "NOTE PIN ASSIGNMENTS" names no pin */
static void one_pin_note(char *note)
{
    char name[80], kind[16];
    unsigned pin;
    int end = 0;
    if (sscanf(note, " ASSIGNMENTS %n", &end) == 0 && end && !note[end]) {
        *note = 0;
        return;
    }
    end = 0;
    if (sscanf(note, " %79[^: \t] : %u : %15[A-Za-z] %n", name, &pin, kind, &end) == 3 &&
        !note[end])
        snprintf(note, strlen(note) + 1, "%s:%u", name, pin);
}

static int pin_names(graph_t *g, char **notes, const char *path, char *error, size_t size)
{
    for (unsigned i = 0; notes && notes[i]; i++) {
        one_pin_note(notes[i]);
        if (!read_names(g, notes[i], 0)) {
            snprintf(error, size, "NOTE PINS %u: invalid or duplicate pin assignment", i + 1);
            return 0;
        }
    }
    if (!path) return 1;
    FILE *f = fopen(path, "r");
    if (!f) {
        snprintf(error, size, "cannot open %s", path);
        return 0;
    }
    char line[4096];
    unsigned lineno = 0;
    int ok = 1;
    while (ok && fgets(line, sizeof(line), f)) {
        lineno++;
        ok = (strchr(line, '\n') || feof(f)) && read_names(g, line, 1);
    }
    if (ferror(f)) ok = 0;
    fclose(f);
    if (!ok) snprintf(error, size, "%s line %u: invalid or duplicate pin assignment", path, lineno);
    return ok;
}

/* A stable prefix keeps HDL keywords and internal net names out of the
 * port namespace. Numeric package names remain P1, P2, ... */
static int prepare_names(graph_t *g, char *error, size_t size)
{
    int ports = 0;
    for (unsigned i = 1; i <= g->npins; i++) {
        pad_t *p = &g->pins[i];
        if (!p->output && !p->input) continue;
        ports++;
        for (unsigned j = 1; j < i; j++) {
            if (!g->pins[j].input && !g->pins[j].output) continue;
            if (!strcasecmp(g->pins[j].name, p->name)) {
                snprintf(error, size, "duplicate name on pins %u and %u", j, i);
                return 0;
            }
        }
    }
    if (!ports) {
        snprintf(error, size, "no active pins");
        return 0;
    }
    for (unsigned i = 1; i <= g->npins; i++) {
        pad_t *p = &g->pins[i];
        if (!p->output && !p->input) continue;
        char id[sizeof(p->name)];
        size_t k = (size_t)snprintf(id, sizeof(id), "P%u", i);
        if (!strcmp(id, p->name)) continue;
        id[k++] = '_';
        for (const unsigned char *s = (unsigned char *)p->name; *s; s++) {
            if (k + 4 >= sizeof(id)) {
                snprintf(error, size, "encoded name too long for pin %u", i);
                return 0;
            }
            if (*s < 128 && isalnum(*s)) id[k++] = (char)*s;
            else k += (size_t)snprintf(id + k, sizeof(id) - k, "x%02X", *s);
        }
        id[k] = 0;
        strcpy(p->name, id);
    }
    return 1;
}

/* Equations are in declared polarity. Rebase both the left side and
 * every use of a renamed active-low pin before printing the new names. */
int export_labels(graph_t *g, sim_equations_t *e, char **notes, const char *pins, eq_label_t **aliases,
                  char *error, size_t size)
{
    graph_t labels = {.npins = g ? g->npins : e->npins};
    labels.pins = calloc(labels.npins + 1, sizeof(*labels.pins));
    if (!labels.pins) {
        snprintf(error, size, "out of memory reading names");
        return 0;
    }
    int ok = pin_names(&labels, notes, pins, error, size);
    if (g) {
        for (unsigned i = 1; ok && i <= g->npins; i++) {
            const pad_t *p = &labels.pins[i];
            if (!p->name[0] || (!p->named && g->pins[i].named)) continue;
            strcpy(g->pins[i].name, p->name);
            g->pins[i].label_low = p->label_low;
        }
        free(labels.pins);
        return ok;
    }
    if (ok && aliases && e->nsignals) {
        *aliases = calloc(e->nsignals, sizeof(**aliases));
        if (!*aliases) {
            snprintf(error, size, "out of memory recording pin labels");
            ok = 0;
        }
    }
    for (unsigned i = 0; ok && i < e->nsignals; i++) {
        sim_eq_signal_t *s = &e->signals[i];
        if (!s->pin || s->pin > e->npins) continue;
        const pad_t *p = &labels.pins[s->pin];
        if (!p->name[0] || (!p->named && s->named)) continue;
        if (pld_cupl_identifier(p->name)) {
            strcpy(s->name, p->name);
        } else {
            if (!aliases) {
                snprintf(error, size, "invalid equation name for pin %u", s->pin);
                ok = 0;
                break;
            }
            strcpy((*aliases)[i], p->name);
            /* All extensions of this pin must agree. Avoid both current
             * signal names and explicit names still to be applied. */
            for (unsigned n = 0; ; n++) {
                char id[32];
                snprintf(id, sizeof(id), "JPin%u_%u", s->pin, n);
                unsigned k = 0;
                while (k < e->nsignals && (e->signals[k].pin == s->pin ||
                       strcasecmp(e->signals[k].name, id))) k++;
                if (k < e->nsignals) continue;
                for (k = 1; k <= labels.npins; k++)
                    if (!strcasecmp(labels.pins[k].name, id)) break;
                if (k > labels.npins) {
                    strcpy(s->name, id);
                    break;
                }
            }
        }
        s->named = 1;
        if (s->low == p->label_low) continue;
        s->low = p->label_low;
        for (unsigned k = 0; k < e->nequations; k++) {
            sim_eq_equation_t *q = &e->equations[k];
            if (q->signal == i && (!q->ext[0] || !strcmp(q->ext, "d") ||
                                  !strcmp(q->ext, "l") || !strcmp(q->ext, "t")))
                q->negated ^= 1;
            /* A reset of the signal in one polarity is a preset in the other. */
            if (q->signal == i && q->ext[0] && q->ext[2] == 0 &&
                (q->ext[0] == 'a' || q->ext[0] == 's') && (q->ext[1] == 'r' || q->ext[1] == 'p'))
                q->ext[1] = q->ext[1] == 'r' ? 'p' : 'r';
            if (q->clock == (int)i) q->clock_falling ^= 1;
            for (unsigned h = 0; h < q->ngroups; h++)
                for (unsigned t = 0; t < q->group[h].nterms; t++) {
                    sim_eq_term_t *term = &q->group[h].terms[t];
                    for (unsigned l = 0; l < term->nliterals; l++)
                        if (term->literals[l].signal == i) term->literals[l].negated ^= 1;
                }
        }
    }
    free(labels.pins);
    for (unsigned i = 0; ok && i < e->nsignals; i++)
        for (unsigned j = 0; j < i; j++)
            if (!e->signals[i].unused && !e->signals[j].unused &&
                !strcasecmp(e->signals[i].name, e->signals[j].name) &&
                e->signals[i].pin != e->signals[j].pin) {
                snprintf(error, size, "duplicate signal name %s", e->signals[i].name);
                ok = 0;
                break;
            }
    if (!ok && aliases) {
        free(*aliases);
        *aliases = NULL;
    }
    return ok;
}

void cupl_device_name(sim_equations_t *e)
{
    /* ispMACH 4000: the part name of the map ("LC4032V-T44") becomes
     * the catalog name ("lc4032v-tq44"). */
    const Lc4kPackage *package = NULL;
    const Lc4kDevice *part = (!strncasecmp(e->device, "lc4", 3) || !strncasecmp(e->device, "la4", 3)) ?
                             lc4k_device_by_name(e->device, 0, &package) : NULL;
    if (part && package) lc4k_short_name(part, package, e->device, sizeof(e->device));
    /* In the CUPL catalog the 100-lead PQFP is called qfp100. */
    if (!strncmp(e->device, "f150", 4) &&
        !strcmp(e->device+5, "pqfp100"))
        strcpy(e->device+5, "qfp100");
}

/* Preserve all representable package positions. Assign only higher
 * positions, in ascending order, to the holes left by unused pads. */
static int virtual_pins(const sim_equations_t *e, eq_metadata_t *meta, char *error, size_t size)
{
    enum { LIMIT = 200 };
    if (e->npins <= LIMIT) return 1;
    unsigned *map = calloc((size_t)e->npins + 1, sizeof(*map));
    if (!map) {
        snprintf(error, size, "out of memory mapping virtual pins");
        return 0;
    }
    meta->virtual_pins = map;
    for (unsigned i = 0; i < e->nsignals; i++) {
        const sim_eq_signal_t *s = &e->signals[i];
        if (s->unused || s->role == SIM_EQ_NODE || s->role == SIM_EQ_INTERMEDIATE) continue;
        if (s->pin && s->pin <= e->npins) map[s->pin] = s->pin;
    }
    unsigned next = 1;
    for (unsigned p = LIMIT + 1; p <= e->npins; p++) {
        if (!map[p]) continue;
        while (next <= LIMIT && map[next]) next++;
        if (next > LIMIT) {
            snprintf(error, size, "virtual CUPL supports at most %d used pins", LIMIT);
            return 0;
        }
        map[p] = next++;
    }
    return 1;
}

/* Same-device sources in the other languages cupl reads (source.h); they
 * take the device checks of the CUPL source. */
enum { SOURCE_PALASM = 100, SOURCE_ABEL };

int sim_library_entry(const char *library, const char *device)
{
    char path[PATH_MAX];
    int known = library && *library ? fusecraft_resolve_explicit_dl(library, path, sizeof(path)) :
                                      fusecraft_find_default_dl(path, sizeof(path));
    FILE *fp = known ? fopen(path, "rb") : NULL;
    uint8_t header[DL_HEADER_SIZE], entry[DL_ENTRY_SIZE];
    int found = fp && dl_read_header(fp, header) == DL_OK &&
                dl_find_device(fp, device, DL_IGNORE_CASE, entry);
    if (fp) fclose(fp);
    return found;
}

static int write_equations(FILE *out, const char *path, const char *library, const char *device,
                           unsigned flags, int format, const char *pins, char *error, size_t size)
{
    int language = format;
    if (format == SOURCE_PALASM || format == SOURCE_ABEL) format = SIM_EQ_PLD;
    sim_equations_t e;
    eq_metadata_t meta = {0};
    if (!sim_load_export(NULL, path, library, device, flags, &e, pins, &meta, error, size)) return 0;
    int ok = 1;
    for (unsigned i = 0; ok && i < e.nequations; i++) {
        if (e.equations[i].truncated && (format == -2 || format == SIM_EQ_PLD || (flags & SIM_LOAD_STRICT))) {
            snprintf(error, size, "cannot export truncated equation for %s",
                     e.signals[e.equations[i].signal].name);
            ok = 0;
        }
    }
    /* max7fit fits the MAX 7000 parts that have a CUPL entry. */
    if (ok && format == SIM_EQ_PLD && !strncmp(e.device, "epm", 3) &&
        (strncmp(e.device, "epm7", 4) || !sim_library_entry(library, e.device))) {
        snprintf(error, size, "%s %s, use --profile=portable", e.device,
                 strncmp(e.device, "epm7", 4) ? "requires a MAX fitter" : "has no CUPL device entry");
        ok = 0;
    }
    /* max7fit and machfitr start every register low. */
    if (ok && format == SIM_EQ_PLD && (!strncmp(e.device, "epm7", 4) || !strncasecmp(e.device, "lc4", 3) ||
                                       !strncasecmp(e.device, "la4", 3)))
        sim_max7_complement(&e);
    /* max7fit keeps the JTAG pins for the port unless the source frees
     * them, as a map with the port off does. */
    if (ok && format == SIM_EQ_PLD && !strncmp(e.device, "epm7", 4) && !e.property[0]) {
        sim_options_t o = {0};
        if (sim_max7_options(&o, path, &e)) {
            sim_option_t *jtag = sim_option_find(&o, "jtag");
            if (jtag && !strcmp(jtag->value, "off"))
                snprintf(e.property, sizeof(e.property), "ALTERA {jtag = off}");
        }
        sim_options_free(&o);
    }
    if (ok && format == SIM_EQ_PLD && !strncmp(e.device, "xc2c", 4)) {
        snprintf(error, size, "%s needs a CoolRunner-II fitter, use --profile=portable", e.device);
        ok = 0;
    }
    if (format == -2) {
        for (unsigned i = 0; ok && i < e.nsignals; i++) {
            const sim_eq_signal_t *s = &e.signals[i];
            if (!s->unused && (s->dual || s->initial || s->drain)) {
                snprintf(error, size, "virtual CUPL cannot preserve %s on %s",
                         s->dual ? "dual-edge storage" : s->initial ? "initial state" : "open drain",
                         s->name);
                ok = 0;
            }
        }
        if (ok) ok = virtual_pins(&e, &meta, error, size);
        format = SIM_EQ_PLD;
        snprintf(e.note, sizeof(e.note), "Portable virtual CUPL model of %s.", e.device);
        strcpy(e.device, "virtual");
    }
    if (format == SIM_EQ_PLD) cupl_device_name(&e);
    /* The same-device sources name a library entry for cupl to compile
     * for; a package that only the decoder knows has none. */
    if (ok && format == SIM_EQ_PLD && strcmp(e.device, "virtual") &&
        strncasecmp(e.device, "lc4", 3) && strncasecmp(e.device, "la4", 3) &&
        !sim_library_entry(library, e.device)) {
        snprintf(error, size, "%s has no CUPL device entry, use --profile=portable", e.device);
        ok = 0;
    }
    if (ok && format == SIM_EQ_PLD && (flags & SIM_LOAD_STRICT) &&
        meta.signature[0] && !meta.printable) {
        snprintf(error, size, "%s: binary signature cannot be encoded by PartNo", e.device);
        ok = 0;
    }
    if (ok && format == SIM_EQ_PLD && !meta.virtual_pins && e.npins >= SIM_TRUTH_PINS) {
        snprintf(error, size, "%s: native CUPL catalog cannot encode %u positions", e.device, e.npins);
        ok = 0;
    }
    if (ok && format == SIM_EQ_PLD &&
        (!strncmp(e.device, "xc73", 4) || !strncmp(e.device, "xc7236a", 7))) {
        snprintf(error, size, "%s needs an XEPLD fitter, use --profile=portable", e.device);
        ok = 0;
    }
    if (ok && format == SIM_EQ_PLD && !strncmp(e.device, "isplsi", 6)) {
        snprintf(error, size, "%s needs an ispLSI fitter, use --profile=portable", e.device);
        ok = 0;
    }
    if (ok && format == SIM_EQ_PLD && !strncmp(e.device, "cy7c37", 6)) {
        snprintf(error, size, "%s needs a FLASH370 fitter, use --profile=portable", e.device);
        ok = 0;
    }
    if (ok && format == SIM_EQ_PLD && !strncmp(e.device, "cy37", 4)) {
        snprintf(error, size, "%s needs an Ultra37000 fitter, use --profile=portable", e.device);
        ok = 0;
    }
    if (ok && format == SIM_EQ_PLD && !strcmp(e.device, "ep1810pga")) {
        snprintf(error, size, "no native PGA placement for %s, use --profile=portable", e.device);
        ok = 0;
    }
    if (ok && format == SIM_EQ_PLD && !strncmp(e.device, "mapl", 4)) {
        snprintf(error, size, "%s requires an external MAPL fitter", e.device);
        ok = 0;
    }
    if (ok && language == SOURCE_PALASM) ok = eq_write_palasm(out, &e, error, size);
    else if (ok && language == SOURCE_ABEL) ok = eq_write_abel(out, &e, library, error, size);
    else if (ok && !print_labeled_equations(out, &e, format, &meta)) {
        snprintf(error, size, "error writing equations");
        ok = 0;
    }
    free(meta.virtual_pins);
    free(meta.labels);
    sim_equations_free(&e);
    return ok;
}

int sim_ise_sources(FILE *hdl, FILE *ucf, const char *path, const char *library, const char *device,
                    unsigned flags, const char *pins, int vhdl, char *target, size_t target_size,
                    int *keeper, sim_options_t *opts, char *error, size_t size)
{
    graph_t g = {0};
    sim_equations_t e;
    if (!sim_load_export(&g, path, library, device, flags, &e, pins, NULL, error, size)) return 0;
    int ok = prepare_names(&g, error, size) && native_check(&g, error, size);
    if (ok && native_vendor(&g) != NATIVE_ISE) {
        snprintf(error, size, "%s is not an XC9500 part", g.device);
        ok = 0;
    }
    if (ok) {
        snprintf(target, target_size, "%s", g.device);
        *keeper = -1;
        write_hdl(hdl, &g, vhdl, NATIVE_ISE, NULL);
        fprintf(ucf, "# %s package pins recovered by jedsim\n", g.device);
        for (unsigned i = 1; i <= g.npins; i++) {
            const pad_t *p = &g.pins[i];
            if (!p->input && !p->output) continue;
            if (p->ball[0]) fprintf(ucf, "NET \"%s\" LOC = \"%s\";\n", p->name, p->ball);
            else fprintf(ucf, "NET \"%s\" LOC = \"P%u\";\n", p->name, i);
            *keeper = p->termination == 1;
            /* The slew rate and power mode of an output pin. */
            char key[40];
            sim_option_t *o;
            snprintf(key, sizeof(key), "pin %u slew", i);
            if (opts && (o = sim_option_find(opts, key)) != NULL) {
                fprintf(ucf, "NET \"%s\" SLEW = %s;\n", p->name, !strcmp(o->value, "slow") ? "SLOW" : "FAST");
                o->carried = 1;
            }
            snprintf(key, sizeof(key), "pin %u power", i);
            if (opts && (o = sim_option_find(opts, key)) != NULL) {
                fprintf(ucf, "NET \"%s\" PWR_MODE = %s;\n", p->name, !strcmp(o->value, "low") ? "LOW" : "STD");
                o->carried = 1;
            }
        }
        if (ferror(hdl) || ferror(ucf)) {
            snprintf(error, size, "error writing source");
            ok = 0;
        }
    }
    graph_free(&g);
    return ok;
}

/* A GAL or PAL that FuseCraft's own Verilog and VHDL front ends map
 * (cupl --top): the devices of the native RTL table that cupl compiles
 * itself, without a CPLD fitter. */
static const rtl_device_t *hdl_model(const char *device)
{
    for (size_t i = 0; device && i < fusecraft_rtl_device_count; i++)
        if (!strcasecmp(fusecraft_rtl_devices[i].name, device))
            return fusecraft_rtl_devices[i].flags & RTL_FITTER ? NULL : &fusecraft_rtl_devices[i];
    return NULL;
}

int sim_hdl_model(const char *device)
{
    return hdl_model(device) != NULL;
}

/* Whether net is storage seen through wires and inverters. */
static int stored(const graph_t *g, unsigned net)
{
    for (unsigned depth = 0; net < g->count && depth < 64; depth++) {
        net_t n = g->nets[net];
        if (n.op == G_STATE) return 1;
        if (n.op != G_WIRE && n.op != G_NOT) return 0;
        net = n.a;
    }
    return 0;
}

/* Append net n to the graph as *id; 0 when out of memory. */
static int append_net(graph_t *g, net_t n, unsigned *id)
{
    if (g->count == g->capacity) {
        net_t *grown = realloc(g->nets, (size_t)(g->capacity + 64) * sizeof(*grown));
        if (!grown) return 0;
        g->nets = grown;
        g->capacity += 64;
    }
    *id = g->count++;
    g->nets[*id] = n;
    return 1;
}

/* A GAL reads a combinational output through its pin. The decoder reads
 * the pin of an output as the logic that drives it; for cupl --top the
 * readers read the pin again (an inout port), so that an output enable or
 * another output reading it keeps the product terms of the original
 * instead of the expanded logic. Where the output can be disabled, the
 * source then reads what the device reads: the pin. Register feedback
 * stays internal, as in the device. Returns 0 when out of memory. */
static int pad_feedback(graph_t *g)
{
    unsigned size = g->count + 2 * g->npins + 1;
    unsigned char *chain = calloc(size, 1), *live = calloc(size, 1);
    unsigned *stack = malloc(size * sizeof(*stack)), depth = 0;
    if (!chain || !live || !stack) {
        free(chain);
        free(live);
        free(stack);
        return 0;
    }
    /* The live nets: those that a pad or storage reads. */
#define LIVE(net) do { unsigned n_ = (net); if (n_ < g->count && !live[n_]) { live[n_] = 1; stack[depth++] = n_; } } while (0)
    for (unsigned i = 1; i <= g->npins; i++)
        if (g->pins[i].output) {
            LIVE(g->pins[i].drive);
            LIVE(g->pins[i].enable);
        }
    for (unsigned r = 0; r < g->nregs; r++) {
        const storage_t *t = &g->regs[r];
        if (!t->q) continue;
        LIVE(t->data);
        LIVE(t->clock);
        LIVE(t->enable);
        LIVE(t->clear);
        LIVE(t->preset);
        LIVE(t->sync_set);
    }
    while (depth) {
        net_t n = g->nets[stack[--depth]];
        if (n.op == G_NOT || n.op == G_WIRE || n.op == G_AND || n.op == G_OR || n.op == G_XOR) LIVE(n.a);
        if (n.op == G_AND || n.op == G_OR || n.op == G_XOR) LIVE(n.b);
    }
#undef LIVE
    for (unsigned i = 1; i <= g->npins; i++) {
        pad_t *p = &g->pins[i];
        if (!p->output || !p->enable || p->drive < 2 || p->drive >= g->count || stored(g, p->drive))
            continue;
        /* The drive and the nets it is a wire or an inversion of: 1 for
         * the level of the pin, 2 for its complement. */
        memset(chain, 0, g->count);
        unsigned char level = 1;
        int copy = 0;
        for (unsigned n = p->drive, steps = 0; n < g->count && steps < 64 && !chain[n]; steps++) {
            if (n < 2 || g->nets[n].op == G_CONST || g->nets[n].op == G_PAD) {
                copy = level == 1;
                break;
            }
            if (g->nets[n].op == G_STATE) break;
            chain[n] = level;
            if (g->nets[n].op == G_NOT) level = (unsigned char)(3 - level);
            else if (g->nets[n].op != G_WIRE) break;
            n = g->nets[n].a;
        }
        /* An always-enabled copy of another pin or of a constant stays
         * an output: synthesis would join the two ports into one net. */
        if (copy && p->enable == 1) continue;
        /* Only a pin that live logic, storage or an enable reads. */
        int read = 0;
        for (unsigned n = 0; n < g->count && !read; n++) {
            net_t t = g->nets[n];
            if (!live[n] || chain[n]) continue;
            if (t.op == G_NOT || t.op == G_WIRE || t.op == G_AND || t.op == G_OR || t.op == G_XOR)
                read = chain[t.a] || ((t.op == G_AND || t.op == G_OR || t.op == G_XOR) && chain[t.b]);
        }
        for (unsigned r = 0; r < g->nregs && !read; r++) {
            const storage_t *t = &g->regs[r];
            unsigned in[] = {t->data, t->clock, t->enable, t->clear, t->preset, t->sync_set};
            for (size_t k = 0; k < sizeof(in) / sizeof(*in); k++)
                if (t->q && in[k] < g->count && chain[in[k]]) read = 1;
        }
        for (unsigned j = 1; j <= g->npins && !read; j++)
            if (g->pins[j].output && g->pins[j].enable < g->count && chain[g->pins[j].enable]) read = 1;
        if (!read) continue;
        unsigned pad = 0;
        for (unsigned n = 0; n < g->count && !pad; n++)
            if (g->nets[n].op == G_PAD && g->nets[n].a == i) pad = n;
        /* The pin, and its complement for readers of a complement. */
        int complement = 0;
        for (unsigned n = 0; n < g->count; n++) complement |= chain[n] == 2;
        unsigned inverse = 0;
        if ((!pad && !append_net(g, (net_t){G_PAD, i, 0}, &pad)) ||
            (complement && !append_net(g, (net_t){G_NOT, pad, 0}, &inverse))) {
            free(chain);
            free(live);
            free(stack);
            return 0;
        }
        unsigned with[3] = {0, pad, inverse};
        for (unsigned n = 0; n < g->count; n++) {
            net_t *t = &g->nets[n];
            if (chain[n] || n == pad || n == inverse || t->op == G_PAD || t->op == G_CONST ||
                t->op == G_STATE || t->op == G_UNUSED) continue;
            if (t->a < g->count && chain[t->a]) t->a = with[chain[t->a]];
            if ((t->op == G_AND || t->op == G_OR || t->op == G_XOR) && t->b < g->count && chain[t->b])
                t->b = with[chain[t->b]];
        }
        for (unsigned r = 0; r < g->nregs; r++) {
            unsigned *in[] = {&g->regs[r].data, &g->regs[r].clock, &g->regs[r].enable, &g->regs[r].clear,
                              &g->regs[r].preset, &g->regs[r].sync_set};
            for (size_t k = 0; k < sizeof(in) / sizeof(*in); k++)
                if (g->regs[r].q && *in[k] < g->count && chain[*in[k]]) *in[k] = with[chain[*in[k]]];
        }
        for (unsigned j = 1; j <= g->npins; j++)
            if (g->pins[j].output && g->pins[j].enable < g->count && chain[g->pins[j].enable])
                g->pins[j].enable = with[chain[g->pins[j].enable]];
        live[pad] = 1;
        if (inverse) live[inverse] = 1;
        p->input = 1;
    }
    free(chain);
    free(live);
    free(stack);
    return 1;
}

/* GAL16V8 and GAL20V8: the registered outputs share the active-low
 * output enable pin. The decoder leaves them enabled when the map does
 * not name that pin; the model enables them by the pin, as cupl --top
 * expects of a registered output, so that a register that synthesis
 * folds into a constant still floats with the others. 0 when out of
 * memory. */
static int shared_enable(graph_t *g, const rtl_device_t *d, char *error, size_t size)
{
    if (!d || !(d->flags & RTL_SHARED_ENABLE) || !d->enable_pin || d->enable_pin > g->npins) return 1;
    unsigned pad = 0, enable = 0;
    for (unsigned i = 1; i <= g->npins; i++) {
        pad_t *p = &g->pins[i];
        if (!p->output || !stored(g, p->drive)) continue;
        /* A registered output is the register of its own signal (net
         * signal + 2); an output that copies another register is a
         * combinational output with its own enable. */
        unsigned q = p->drive;
        while (g->nets[q].op != G_STATE) q = g->nets[q].a;
        if (g->nets[q].a + 2 != p->drive) continue;
        /* A register whose data is a constant or its own state: synthesis
         * (without the power-up level, which cupl --top does not take)
         * replaces it by a constant, and a combinational output of the
         * registered mode cannot be enabled by the output enable pin. */
        const storage_t *r = &g->regs[g->nets[q].a];
        unsigned data = r->data;
        for (unsigned steps = 0; data < g->count && steps < 64 &&
             (g->nets[data].op == G_WIRE || g->nets[data].op == G_NOT); steps++) data = g->nets[data].a;
        if (!r->sync_set && !r->clear && (data < 2 || data == q)) {
            snprintf(error, size, "%s: the register of %s has %s data, so synthesis replaces it by a "
                     "constant, and a combinational output cannot use the output enable of pin %u that "
                     "the registered outputs share", g->device, p->name,
                     data < 2 ? "constant" : "its own state as", d->enable_pin);
            return 0;
        }
        if (p->enable != 1) continue;
        if (!pad) {
            for (unsigned n = 0; n < g->count && !pad; n++)
                if (g->nets[n].op == G_PAD && g->nets[n].a == d->enable_pin) pad = n;
            if ((!pad && !append_net(g, (net_t){G_PAD, d->enable_pin, 0}, &pad)) ||
                !append_net(g, (net_t){G_NOT, pad, 0}, &enable)) {
                snprintf(error, size, "out of memory");
                return 0;
            }
            /* A pin that was no port gets its port name (prepare_names). */
            pad_t *oe = &g->pins[d->enable_pin];
            if (!oe->input && !oe->output) snprintf(oe->name, sizeof(oe->name), "P%u", d->enable_pin);
            oe->input = 1;
        }
        p->enable = enable;
    }
    return 1;
}

/* What the FuseCraft front ends cannot take from the graph of a map:
 * storage other than a rising-edge register (cupl --top rejects
 * latches), and registers that read a pad of their own cell (registered
 * bidirectional pad feedback). */
static int fusecraft_check(const graph_t *g, char *error, size_t size)
{
    for (unsigned i = 0; i < g->nregs; i++) {
        const storage_t *r = &g->regs[i];
        char name[64];
        if (!r->q) continue;
        graph_net_name(g, r->q, name, sizeof(name));
        if (r->latch || r->dual) {
            snprintf(error, size, "%s: the %s of %s has no form in FuseCraft Verilog or VHDL",
                     g->device, r->latch ? "latch" : "dual-edge register", name);
            return 0;
        }
        if (r->preset && r->clear && !r->reset_first) {
            snprintf(error, size, "%s: the register of %s goes unknown when clear and preset are both "
                     "active, which FuseCraft Verilog and VHDL cannot express", g->device, name);
            return 0;
        }
        if (r->preset) {
            snprintf(error, size, "%s: the register of %s has an asynchronous preset, which the "
                     "FuseCraft GAL mapper does not take", g->device, name);
            return 0;
        }
    }
    for (unsigned i = 1; i <= g->npins; i++) {
        if (g->pins[i].output && g->pins[i].drain) {
            snprintf(error, size, "%s: FuseCraft Verilog and VHDL cannot express open drain on %s",
                     g->device, g->pins[i].name);
            return 0;
        }
    }
    /* A latch of gates, such as two cross-coupled outputs: Yosys and
     * cupl --top reject the combinational cycle. */
    /* A loop through the pin of an output that can be disabled passes a
     * tristate buffer, which the front ends take as pad feedback. */
    graph_loops_t loops;
    unsigned char *tristate = calloc(g->count + 1, 1);
    for (unsigned n = 0; tristate && n < g->count; n++) {
        net_t t = g->nets[n];
        tristate[n] = t.op == G_PAD && t.a <= g->npins && g->pins[t.a].output && g->pins[t.a].enable != 1;
    }
    if (!tristate || !graph_find_loops_prefer(g, &loops, tristate)) {
        free(tristate);
        snprintf(error, size, "out of memory");
        return 0;
    }
    unsigned cut = 0;
    int cyclic = 0;
    for (unsigned k = 0; k < loops.ncuts && !cyclic; k++)
        if (!tristate[loops.cuts[k]]) {
            cyclic = 1;
            cut = loops.cuts[k];
        }
    free(tristate);
    if (cyclic) {
        char name[64];
        graph_net_name(g, cut, name, sizeof(name));
        snprintf(error, size, "%s: the map holds a combinational loop through %s (a latch of gates), "
                 "and FuseCraft Verilog and VHDL reject combinational cycles", g->device, name);
    }
    graph_loops_free(&loops);
    return !cyclic;
}

/* Copy the model from in to out with the nets named net<N> instead of
 * n<N>: upstream GHDL's Verilog netlist names its own nets n<N> and
 * declares a VHDL signal of the same name twice, which Yosys then reads
 * as two drivers of one net. The bundled runtime writes its nets as
 * _n<N> (packaging/ghdl/names.patch); net<N> also keeps a runtime built
 * before that patch working. */
static int rename_nets(FILE *in, FILE *out)
{
    int c, previous = '\n';
    rewind(in);
    while ((c = getc(in)) != EOF) {
        if (c == 'n' && !isalnum(previous) && previous != '_') {
            int next = getc(in);
            if (next != EOF) ungetc(next, in);
            if (next != EOF && isdigit(next)) {
                fputs("net", out);
                previous = 't';
                continue;
            }
        }
        putc(c, out);
        previous = c;
    }
    return !ferror(in) && !ferror(out);
}

int sim_fusecraft_hdl_sources(FILE *hdl, FILE *constraints, const char *path, const char *library,
                            const char *device, unsigned flags, const char *pins, int vhdl,
                            char *target, size_t target_size, char *error, size_t size)
{
    graph_t g = {0};
    sim_equations_t e;
    if (!sim_load_export(&g, path, library, device, flags, &e, pins, NULL, error, size)) return 0;
    /* The equations are gone with the graph: the device is the graph's. */
    int ok = 1;
    if (!sim_hdl_model(g.device)) {
        snprintf(error, size, "%s has no FuseCraft Verilog or VHDL mapping (cupl --top maps GAL16V8, "
                 "GAL20V8, GAL22V10, PAL22V10 and the small combinational PALs, PAL10L8 to PAL20P2)",
                 g.device);
        ok = 0;
    }
    if (ok && !pad_feedback(&g)) {
        snprintf(error, size, "out of memory");
        ok = 0;
    }
    if (ok) ok = prepare_names(&g, error, size) && shared_enable(&g, hdl_model(g.device), error, size) &&
                 fusecraft_check(&g, error, size);
    if (ok) {
        snprintf(target, target_size, "%s", g.device);
        FILE *model = tmpfile();
        if (model) {
            write_hdl(model, &g, vhdl, NATIVE_FUSECRAFT, NULL);
            ok = rename_nets(model, hdl);
            fclose(model);
        }
        if (!model || !ok) {
            snprintf(error, size, "cannot write the HDL model");
            ok = 0;
        }
        fprintf(constraints, "# %s package pins recovered by jedsim\n", g.device);
        for (unsigned i = 1; ok && i <= g.npins; i++) {
            const pad_t *p = &g.pins[i];
            if (p->input || p->output) fprintf(constraints, "%s : %u\n", p->name, i);
        }
        if (ok && (ferror(hdl) || ferror(constraints))) {
            snprintf(error, size, "error writing source");
            ok = 0;
        }
    }
    graph_free(&g);
    return ok;
}

/* The option KIND of pin, NULL if opts has none. */
static sim_option_t *pin_option(sim_options_t *opts, unsigned pin, const char *kind)
{
    char key[40];
    snprintf(key, sizeof(key), "pin %u %s", pin, kind);
    return opts ? sim_option_find(opts, key) : NULL;
}

/* The cell (from 1) of a MAX 7000 pin, 0 for none. */
static unsigned pin_cell(const max7_part_t *d, unsigned pin)
{
    for (unsigned i = 0, slot = 0; d && i < d->cells; i++) {
        if (!max7_bonded(d, i)) continue;
        if (d->pads->pin[slot++] == pin) return i + 1;
    }
    return 0;
}

/* The net that names the cell of output pin: 0 for a constant, which
 * Quartus II leaves to AUTO_TURBO_BIT; the register that drives it
 * through wires, where that register is the pin's own cell; else the
 * drive net itself, which is then kept. (Kept drive nets of registered
 * pins cost cells: a design that uses nearly every pin then no longer
 * fits.) A register of another cell (a pin's, or LCn: e holds the
 * signals of the graph) reaches the pin through a cell of its own that
 * only repeats it, as in the original fit, with a turbo bit of its own. */
static unsigned turbo_net(const graph_t *g, const sim_equations_t *e, const max7_part_t *d, unsigned pin,
                          unsigned char *keep)
{
    const pad_t *p = &g->pins[pin];
    unsigned n = p->drive, cell = 0;
    while (g->nets[n].op == G_WIRE) n = g->nets[n].a;
    if (g->nets[n].op == G_CONST) return 0;
    if (g->nets[n].op == G_STATE) {
        unsigned r = g->nets[n].a;
        if (e && r < e->nsignals && e->signals[r].pin) cell = pin_cell(d, e->signals[r].pin);
        else if (e && r < e->nsignals && sscanf(e->signals[r].name, "LC%u", &cell) != 1) cell = 0;
        if (!cell || cell == pin_cell(d, pin)) return g->regs[r].q;
    }
    if (keep) keep[p->drive] = 1;
    return p->drive;
}

int sim_quartus_sources(FILE *hdl, FILE *qsf, const char *path, const char *library, const char *device,
                        unsigned flags, const char *pins, int vhdl, char *target, size_t target_size,
                        sim_options_t *opts, char *error, size_t size)
{
    graph_t g = {0};
    sim_equations_t e;
    unsigned char *keep = NULL;
    if (!sim_load_export(&g, path, library, device, flags, &e, pins, NULL, error, size)) return 0;
    int ok = prepare_names(&g, error, size) && native_check(&g, error, size);
    if (ok && native_vendor(&g) != NATIVE_QUARTUS) {
        snprintf(error, size, "%s is not a MAX 7000 part", g.device);
        ok = 0;
    }
    if (ok && !(keep = calloc(g.count ? g.count : 1, 1))) {
        snprintf(error, size, "out of memory");
        ok = 0;
    }
    /* the signal names, which the graph does not keep: the cells of
     * the registers */
    sim_equations_t names;
    char ignored[200];
    int named = ok && sim_load_export(NULL, path, library, device, flags, &names, NULL, NULL, ignored,
                                      sizeof(ignored));
    const max7_part_t *part = max7_part(g.device);
    if (ok) {
        /* The turbo bit: AUTO_TURBO_BIT sets it in every cell or none.
         * MAX7000_INDIVIDUAL_TURBO_BIT sets it in a cell of its own, which
         * Quartus II takes for a register or a kept node, not for a pin
         * or a constant. When the cells differ, the global setting is
         * that of the outputs driven by a constant if they agree, else
         * on; the others get a setting of their own. */
        unsigned outputs = 0, low = 0, fixed = 0, fixed_low = 0;
        for (unsigned i = 1; i <= g.npins; i++) {
            sim_option_t *o = g.pins[i].output ? pin_option(opts, i, "power") : NULL;
            int is_low = o && !strcmp(o->value, "low");
            int constant = o && !turbo_net(&g, named ? &names : NULL, part, i, NULL);
            outputs += o != NULL;
            low += is_low;
            fixed += constant;
            fixed_low += constant && is_low;
        }
        int mixed = low && low < outputs;
        int global_low;
        if (!mixed) global_low = low != 0;
        else if (fixed && (fixed_low == 0 || fixed_low == fixed)) global_low = fixed_low != 0;
        else global_low = 0;
        unsigned *cell = calloc(g.npins + 1, sizeof(*cell));
        if (!cell) {
            snprintf(error, size, "out of memory");
            if (named) sim_equations_free(&names);
            free(keep);
            graph_free(&g);
            return 0;
        }
        for (unsigned i = 1; mixed && i <= g.npins; i++) {
            sim_option_t *o = g.pins[i].output ? pin_option(opts, i, "power") : NULL;
            if (o && (strcmp(o->value, "low") == 0) != global_low)
                cell[i] = turbo_net(&g, named ? &names : NULL, part, i, keep);
        }
        snprintf(target, target_size, "%s", g.device);
        write_hdl(hdl, &g, vhdl, NATIVE_QUARTUS, keep);
        fprintf(qsf, "set_global_assignment -name AUTO_TURBO_BIT %s\n", global_low ? "OFF" : "ON");
        if (mixed) fputs("set_global_assignment -name MAX7000_IGNORE_LCELL_BUFFERS OFF\n", qsf);
        fputs("\n# Package pins recovered by jedsim\n", qsf);
        for (unsigned i = 1; i <= g.npins; i++) {
            const pad_t *p = &g.pins[i];
            if (!p->input && !p->output) continue;
            if (p->ball[0]) fprintf(qsf, "set_location_assignment PIN_%s -to %s\n", p->ball, p->name);
            else fprintf(qsf, "set_location_assignment PIN_%u -to %s\n", i, p->name);
        }
        /* The slew rate, open drain and turbo bit of the output pins. */
        fputs("\n# Output pin options read from the programming file\n", qsf);
        for (unsigned i = 1; i <= g.npins; i++) {
            const pad_t *p = &g.pins[i];
            sim_option_t *o;
            if (!p->output) continue;
            if ((o = pin_option(opts, i, "slew")) != NULL) {
                if (!strcmp(o->value, "slow"))
                    fprintf(qsf, "set_instance_assignment -name SLOW_SLEW_RATE ON -to %s\n", p->name);
                o->carried = 1;
            }
            /* The HDL has an OPNDRN for each open-drain pin. */
            if ((o = pin_option(opts, i, "open-drain")) != NULL)
                o->carried = (strcmp(o->value, "on") == 0) == (p->drain != 0);
            if ((o = pin_option(opts, i, "power")) != NULL) {
                if (cell[i])
                    fprintf(qsf, "set_instance_assignment -name MAX7000_INDIVIDUAL_TURBO_BIT %s -to n%u\n",
                            global_low ? "ON" : "OFF", cell[i]);
                o->carried = (strcmp(o->value, "low") == 0) == global_low || cell[i];
            }
        }
        free(cell);
        if (ferror(hdl) || ferror(qsf)) {
            snprintf(error, size, "error writing source");
            ok = 0;
        }
    }
    if (named) sim_equations_free(&names);
    free(keep);
    graph_free(&g);
    return ok;
}

/* The MAX+PLUS II logic option of a MAX 7000 output pin that differs
 * from the default: slow slew or the turbo bit off. */
static const char *maxplus_option(sim_options_t *opts, unsigned pin, const char *kind)
{
    sim_option_t *o = pin_option(opts, pin, kind);
    if (!o) return NULL;
    o->carried = 1;
    if (!strcmp(kind, "slew")) return strcmp(o->value, "slow") ? NULL : "SLOW_SLEW_RATE = ON";
    return strcmp(o->value, "low") ? NULL : "TURBO_BIT = OFF";
}

int sim_boolean_sources(FILE *src, FILE *locks, const char *path, const char *library,
                        const char *device, unsigned flags, const char *pins, const char *format,
                        char *target, size_t target_size, sim_options_t *opts, char **logic,
                        int *unknown, char *error, size_t size)
{
    size_t used = 0, capacity = 0;
    if (logic) *logic = NULL;
    if (unknown) *unknown = 0;
    graph_t g = {0};
    sim_equations_t e;
    int ahdl = !strcmp(format, "ahdl"), xact = !strcmp(format, "plusasm-xact");
    if (!sim_load_export(&g, path, library, device, flags, &e, pins, NULL, error, size)) return 0;
    int ok = prepare_names(&g, error, size);
    if (ok) {
        snprintf(target, target_size, "%s", g.device);
        ok = graph_boolean(src, &g, format, error, size);
    }
    for (unsigned i = 0; unknown && i < g.nregs; i++)
        if (g.regs[i].q && g.regs[i].clear && g.regs[i].preset && !g.regs[i].reset_first) *unknown = 1;
    for (unsigned i = 1; ok && i <= g.npins; i++) {
        const pad_t *p = &g.pins[i];
        char where[24];
        if (!p->input && !p->output) continue;
        if (p->ball[0]) snprintf(where, sizeof(where), "%s", p->ball);
        else snprintf(where, sizeof(where), "%u", i);
        if (ahdl)
            fprintf(locks, "  |%s : %s_PIN = %s;\n", p->name,
                    p->input && p->output ? "BIDIR" : p->output ? "OUTPUT" : "INPUT", where);
        else if (xact && p->ball[0])
            /* A VMF for FITEQN -f names a ball with a two-digit column. */
            fprintf(locks, "%s PIN%c%02u\r\n", p->name, p->ball[0], (unsigned)atoi(p->ball + 1));
        else if (xact) fprintf(locks, "%s PIN%u\r\n", p->name, i);
        else fprintf(locks, "%s\t\t%s\t%s\n", p->name, p->output ? "OUT" : "IN", where);
        for (int k = 0; ahdl && logic && p->output && k < 2; k++) {
            const char *setting = maxplus_option(opts, i, k ? "power" : "slew");
            size_t need = setting ? strlen(p->name) + strlen(setting) + 8 : 0;
            if (!need) continue;
            if (used + need >= capacity) {
                size_t grown = (used + need) * 2 + 256;
                char *bigger = realloc(*logic, grown);
                if (!bigger) {
                    snprintf(error, size, "out of memory");
                    ok = 0;
                    break;
                }
                *logic = bigger;
                capacity = grown;
            }
            used += (size_t)snprintf(*logic + used, capacity - used, "  |%s : %s;\n", p->name, setting);
        }
    }
    if (!ok && logic) {
        free(*logic);
        *logic = NULL;
    }
    if (ok && (ferror(src) || ferror(locks))) {
        snprintf(error, size, "error writing source");
        ok = 0;
    }
    graph_free(&g);
    return ok;
}

int sim_export(FILE *out, const char *path, const char *library, const char *device,
               unsigned flags, const char *format, const char *pins, char *error, size_t size)
{
    int view = !strcmp(format, "text") ? SIM_EQ_TEXT : !strcmp(format, "json") ? SIM_EQ_JSON :
               !strcmp(format, "cupl") ? SIM_EQ_PLD : !strcmp(format, "palasm") ? SOURCE_PALASM :
               !strcmp(format, "abel-native") ? SOURCE_ABEL : -1;
    if (!strcmp(format, "virtual")) view = -2;
    if (view != -1) return write_equations(out, path, library, device, flags, view, pins, error, size);
    graph_t g = {0};
    sim_equations_t e;
    int native = !strcmp(format, "vhdl-native") || !strcmp(format, "verilog-native");
    int vhdl = !strcmp(format, "vhdl") || !strcmp(format, "vhdl-native");
    int json = !strcmp(format, "graph-json");
    int boolean = !strcmp(format, "plusasm") || !strcmp(format, "abel") || !strcmp(format, "ahdl") ||
                  !strcmp(format, "opal") || !strcmp(format, "opal-alt");
    if (!(vhdl || json || boolean || native || !strcmp(format, "verilog"))) {
        snprintf(error, size, "unknown source format %s", format);
        return 0;
    }
    if (!sim_load_export(&g, path, library, device, flags, &e, pins, NULL, error, size)) return 0;
    int ok = prepare_names(&g, error, size);
    /* The Quartus II model is written only into a project. */
    if (ok && native && native_vendor(&g) != NATIVE_ISE) {
        snprintf(error, size, "no native HDL profile for %s, use --profile=portable", g.device);
        ok = 0;
    }
    if (ok && native) ok = native_check(&g, error, size);
    if (ok) {
        if (boolean) ok = graph_boolean(out, &g, format, error, size);
        else if (json) write_json(out, &g);
        else write_hdl(out, &g, vhdl, native ? NATIVE_ISE : PORTABLE, NULL);
        if (ferror(out)) {
            snprintf(error, size, "error writing source");
            ok = 0;
        }
    }
    graph_free(&g);
    return ok;
}
