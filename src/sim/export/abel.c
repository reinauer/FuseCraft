/* SPDX-License-Identifier: BSD-2-Clause
 * ABEL-HDL source of a decoded fuse map for the same device (jedsim
 * --format=abel), written so that FuseCraft's ABEL-HDL input (doc/abel.md)
 * reads it back as the equations of the map:
 *
 *   Pin 19 = !q;        !q pin 19 istype 'reg,invert';
 *   y = a & !b;         y = a & !b;
 *   !y = ...;           !y = ...;
 *   q.d = ...;          q := ...;
 *   q.t, .j, .k ...     q.T, q.J, q.K ...
 *   q.oe .ck .ar ...    q.OE q.CLK q.AR q.AP q.SR q.SP q.CE
 *   q.l, q.le           q := ..., q.LH
 *   q.io                q.PIN
 *
 * Both languages give a signal's value at its pin, so the equations keep
 * their form.  A register whose pin is the complement of its state gets
 * 'invert', one whose pin follows it 'buffer': where the device lets the
 * polarity be chosen, the ABEL-HDL input then chooses as the map did, so
 * a reset or preset still drives the pin to the same level.  The state is
 * complemented when exactly one of the active low label and the negated
 * data equation is present.  A registered output with an output enable is
 * read through its register (.FB).
 *
 * The ispLEVER Classic profile (eq_write_abel_isplever) writes the same
 * equations for ispLEVER's ABEL-HDL compiler: no device statement, pins
 * and nodes without numbers (the project's constraint file places them),
 * and every register 'buffer', since an ispMACH 4000 cell has no inverter
 * after its register; a complemented T, J, K, S or R equation (the
 * inverter before the input) is written as the complement of its sum,
 * q.T = !(...); a signal whose equation uses the XOR of the cell is
 * declared 'xor', so that the compiler keeps the XOR. The ispMACH 4000ZE oscillator and timer (the nodes
 * OSCOUT, TIMEROUT, DYNOSCDIS and TIMERRES of the decoder) become an
 * instance of ispLEVER's OSCTIMER macro, declared EXTERNAL so that the
 * linker keeps it as the primitive, with the timer divider of the map:
 *
 *   library 'lattice';
 *   OSCTIMER external (DYNOSCDIS, TIMERRES -> OSCOUT, TIMEROUT);
 *   osc_timer functional_block OSCTIMER;
 *   XLAT_OSCTIMER(osc_timer.DYNOSCDIS, ..., 1048576);
 *
 * and the equations read osc_timer.TIMEROUT and drive osc_timer.DYNOSCDIS
 * (0 when the map leaves the oscillator always on). lpf4k keeps a signal
 * that only repeats OSCOUT or TIMEROUT in the block of the oscillator
 * macrocell ("can only be assigned to block"), so where an equation is
 * just one of them, the output reaches it through a node
 * (osc_timer_TIMEROUT = osc_timer.TIMEROUT).
 *
 * The generic Boolean netlist of --profile=portable (boolean.c) is a
 * different writer.
 */
#include "source.h"

#include "abel_input.h"

#include <ctype.h>
#include <string.h>
#include "platform.h"

static const char *const k_keywords[] = {
    "async_reset", "case", "cycle", "declarations", "device", "else", "enable", "end",
    "endcase", "endwith", "equations", "external", "flag", "functional_block", "fuses",
    "goto", "if", "in", "interface", "istype", "library", "macro", "module", "node",
    "options", "pin", "property", "state", "state_diagram", "state_register", "sync_reset",
    "test_vectors", "then", "title", "trace", "truth_table", "wait", "when", "with",
    "xor_factors",
};

static const struct {
    const char *ext, *abel;
    int assign;                 /* 1 for :=, the next value */
} k_exts[] = {
    {"", "", 0}, {"d", "", 1}, {"l", "", 1}, {"t", ".T", 0}, {"j", ".J", 0}, {"k", ".K", 0},
    {"s", ".S", 0}, {"r", ".R", 0}, {"le", ".LH", 0}, {"oe", ".OE", 0}, {"ck", ".CLK", 0},
    {"ar", ".AR", 0}, {"ap", ".AP", 0}, {"sr", ".SR", 0}, {"sp", ".SP", 0}, {"ce", ".CE", 0},
};

static int ext_index(const char *ext)
{
    for (size_t i = 0; i < sizeof(k_exts) / sizeof(k_exts[0]); i++)
        if (!strcmp(ext, k_exts[i].ext)) return (int)i;
    return -1;
}

static int is_keyword(const char *name)
{
    for (size_t i = 0; i < sizeof(k_keywords) / sizeof(k_keywords[0]); i++)
        if (!strcasecmp(name, k_keywords[i])) return 1;
    return 0;
}

/* The ABEL-HDL name: the CUPL name, '_' added to a keyword. */
void eq_abel_name(const char *name, char *out, size_t size)
{
    snprintf(out, size, "%s%s", name, is_keyword(name) ? "_" : "");
}

/* The OSCTIMER ports, in the order of the macro. */
static const char *const k_osc_ports[] = {"DYNOSCDIS", "TIMERRES", "OSCOUT", "TIMEROUT"};
static const char k_osc_instance[] = "osc_timer";

/* The OSCTIMER port that a decoder node stands for, or -1. */
static int osc_port(const sim_eq_signal_t *s)
{
    if (s->role != SIM_EQ_NODE || s->pin || s->ext[0]) return -1;
    for (int k = 0; k < 4; k++)
        if (!strcmp(s->name, k_osc_ports[k])) return k;
    return -1;
}

/* osc: the profile writes the oscillator nodes as ports of the OSCTIMER
 * instance (OSC_PORTS), and reads OSCOUT and TIMEROUT through a node
 * where OSC_BUFFER << port is set. */
enum { OSC_PORTS = 1, OSC_BUFFER = 2 };

static void abel_name(const sim_eq_signal_t *s, int osc, char *out, size_t size)
{
    int port = osc ? osc_port(s) : -1;
    if (port >= 2 && (osc & (OSC_BUFFER << port)))
        snprintf(out, size, "%s_%s", k_osc_instance, k_osc_ports[port]);
    else if (port >= 0) snprintf(out, size, "%s.%s", k_osc_instance, k_osc_ports[port]);
    else eq_abel_name(s->name, out, size);
}

/* The oscillator outputs that a combinational equation is just a copy
 * of (a clock or register input that reads one directly is placed). */
static int osc_buffers(const sim_equations_t *e)
{
    int osc = 0;
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *eq = &e->equations[i];
        if (eq_source_hidden(e, eq) || eq->ext[0] || eq->ngroups != 1 || eq->group[0].nterms != 1 ||
            eq->group[0].terms[0].nliterals != 1)
            continue;
        int port = osc_port(&e->signals[eq->group[0].terms[0].literals[0].signal]);
        if (port >= 2) osc |= OSC_BUFFER << port;
    }
    return osc;
}

/* The timer divider of an ispLEVER profile that uses the oscillator: 0 if
 * the map uses none, (unsigned long)-1 if its divider is unknown. */
static unsigned long osc_divider(const sim_equations_t *e)
{
    int used = 0;
    for (unsigned i = 0; i < e->nsignals; i++)
        if (!e->signals[i].unused && osc_port(&e->signals[i]) >= 0) used = 1;
    if (!used) return 0;
    unsigned long divider = 0;
    if (sscanf(e->property, "LATTICE { TIMER_DIV = %lu }", &divider) != 1 ||
        (divider != 128 && divider != 1024 && divider != 1048576))
        return (unsigned long)-1;
    return divider;
}

/* The signal of a pin or node itself (no extension) of the same name. */
static int base_of(const sim_equations_t *e, unsigned i)
{
    for (unsigned j = 0; j < e->nsignals; j++)
        if (!e->signals[j].ext[0] && !strcmp(e->signals[j].name, e->signals[i].name)) return (int)j;
    return -1;
}

/* ABEL-HDL numbers the buried registers of the ATV750 and ATV2500 apart
 * from CUPL (abel_emit.c). */
static unsigned abel_node(const char *device, unsigned n)
{
    return (unsigned)abel_node_number(device, (int)n);
}

/* isplever: ispLEVER's compiler, which takes any device and leaves open
 * drain and placement to the constraint file. */
static int check(const sim_equations_t *e, const char *library, int isplever, char *error, size_t size)
{
    const char *d = e->device;
    int pin_level = 0;
    if (!isplever && (!strcmp(d, "virtual") || !abel_device_supported(library, d, &pin_level))) {
        snprintf(error, size, "%s: the ABEL-HDL input does not support the device", d);
        return 0;
    }
    for (unsigned i = 0; i < e->nsignals; i++) {
        const sim_eq_signal_t *s = &e->signals[i];
        if (s->unused) continue;
        char name[48];
        abel_name(s, 0, name, sizeof(name));
        if (isplever && osc_divider(e) &&
            (!strcasecmp(name, k_osc_instance) || !strcasecmp(name, "osc_timer_OSCOUT") ||
             !strcasecmp(name, "osc_timer_TIMEROUT"))) {
            snprintf(error, size, "%s: a name of the OSCTIMER instance", s->name);
            return 0;
        }
        if (strlen(name) > 31) {
            snprintf(error, size, "%s: ABEL-HDL names have at most 31 characters", s->name);
            return 0;
        }
        if (s->dual || (s->initial && !isplever) || (s->drain && !isplever)) {
            snprintf(error, size, "%s: the ABEL-HDL input cannot preserve %s", s->name,
                     s->dual ? "dual-edge storage" : s->initial ? "a nonzero power-up state"
                                                                : "an open-drain output");
            return 0;
        }
        if (s->ext[0] && strcmp(s->ext, "io")) {
            snprintf(error, size, "%s.%s: the ABEL-HDL input cannot read the extension", s->name,
                     s->ext);
            return 0;
        }
        if (isplever && s->low && eq_source_storage(e, i)) {
            snprintf(error, size, "%s: an ispMACH 4000 cell has no inverter after its register, "
                     "so an active-low register cannot be written", s->name);
            return 0;
        }
        if (pin_level && s->low && s->role == SIM_EQ_REGISTERED) {
            snprintf(error, size, "%s: the ABEL-HDL input puts no inverter after a register of "
                     "the %s, so the active-low output would power up low, not high", s->name, d);
            return 0;
        }
        if (!isplever && s->role == SIM_EQ_NODE && s->pin && !abel_node(d, s->pin)) {
            snprintf(error, size, "%s: node %u has no ABEL-HDL number", s->name, s->pin);
            return 0;
        }
    }
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *eq = &e->equations[i];
        if (eq_source_hidden(e, eq)) continue;
        const char *name = e->signals[eq->signal].name;
        int x = ext_index(eq->ext);
        if (eq->truncated) {
            snprintf(error, size, "cannot export truncated equation for %s", name);
            return 0;
        }
        if (x < 0) {
            snprintf(error, size, "%s.%s: the ABEL-HDL input has no equivalent of .%s", name,
                     eq->ext, eq->ext);
            return 0;
        }
        if (eq->negated && x > 2 && !isplever) {
            snprintf(error, size, "%s.%s: complemented %s equation", name, eq->ext, eq->ext);
            return 0;
        }
    }
    return 1;
}

static void put_term(FILE *out, const sim_equations_t *e, const sim_eq_term_t *t, int osc)
{
    char name[48];
    if (!t->nliterals) {
        fputs("1", out);
        return;
    }
    for (unsigned i = 0; i < t->nliterals; i++) {
        const sim_eq_signal_t *s = &e->signals[t->literals[i].signal];
        int base = base_of(e, t->literals[i].signal);
        abel_name(s, osc, name, sizeof(name));
        const char *ext = "";
        if (!strcmp(s->ext, "io")) ext = ".PIN";
        else if (base >= 0 && eq_source_storage(e, (unsigned)base) &&
                 eq_source_has_oe(e, (unsigned)base))
            ext = ".FB";
        fprintf(out, "%s%s%s%s", i ? " & " : "", t->literals[i].negated ? "!" : "", name, ext);
    }
}

static void put_sum(FILE *out, const sim_equations_t *e, const sim_eq_sum_t *s, unsigned indent,
                    int osc)
{
    if (!s->nterms) {
        fputs("0", out);
        return;
    }
    for (unsigned t = 0; t < s->nterms; t++) {
        if (t) fprintf(out, "\n%*s# ", (int)indent, "");
        put_term(out, e, &s->terms[t], osc);
    }
}

/* Declared signals: pins, nodes and the intermediates the equations use. */
static int declared(const sim_equations_t *e, unsigned i)
{
    const sim_eq_signal_t *s = &e->signals[i];
    return !s->ext[0] && !s->unused;
}

/* The data equation of the signal uses the XOR of the cell (two sums).
 * ispLEVER keeps that XOR only for a signal declared 'xor': otherwise
 * its D/T synthesis may expand both sums into one, which can take twice
 * the product terms of the map and no longer fit under its pin locks. */
static int xor_form(const sim_equations_t *e, unsigned signal)
{
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *eq = &e->equations[i];
        if (eq->signal == signal && eq->ngroups == 2 && ext_index(eq->ext) <= 3) return 1;
    }
    return 0;
}

/* The pin of a register shows the complement of its state. */
static int inverted(const sim_equations_t *e, unsigned signal)
{
    const sim_eq_signal_t *s = &e->signals[signal];
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *eq = &e->equations[i];
        if (eq->signal == signal && (!strcmp(eq->ext, "d") || !strcmp(eq->ext, "t") ||
                                     !strcmp(eq->ext, "l")))
            return s->low ^ eq->negated;
    }
    return s->low;
}

static int has_equation(const sim_equations_t *e, unsigned signal)
{
    for (unsigned i = 0; i < e->nequations; i++)
        if (e->equations[i].signal == signal && !eq_source_hidden(e, &e->equations[i])) return 1;
    return 0;
}

static int write_abel(FILE *out, const sim_equations_t *e, const char *library, int isplever,
                      char *error, size_t size)
{
    if (!check(e, library, isplever, error, size)) return 0;
    unsigned long divider = isplever ? osc_divider(e) : 0;
    if (divider == (unsigned long)-1) {
        snprintf(error, size, "%s: the timer divider fuses of the oscillator select none of the "
                 "dividers of OSCTIMER (128, 1024, 1048576)", e->device);
        return 0;
    }
    int osc = divider ? OSC_PORTS | osc_buffers(e) : 0, driven[2] = {0, 0};
    int pin_level = isplever;
    if (!isplever) abel_device_supported(library, e->device, &pin_level);
    char name[48];
    fputs("module recovered\n", out);
    fputs("\" The logic of the fuse map, read back by jedsim --equations.\n", out);
    if (e->note[0]) fprintf(out, "\" %s\n", e->note);
    if (isplever) fputs("\" recovered.lct names the device and places the pins.\n\ndeclarations\n", out);
    else fprintf(out, "\ndeclarations\n  device '%s';\n", e->device);
    if (osc)
        fprintf(out, "  library 'lattice';\n"
                "  OSCTIMER external (DYNOSCDIS, TIMERRES -> OSCOUT, TIMEROUT);\n"
                "  %s functional_block OSCTIMER;\n"
                "  XLAT_OSCTIMER(%s.DYNOSCDIS, %s.TIMERRES, %s.OSCOUT, %s.TIMEROUT, %lu);\n",
                k_osc_instance, k_osc_instance, k_osc_instance, k_osc_instance, k_osc_instance, divider);
    for (int k = 2; k < 4; k++)
        if (osc & (OSC_BUFFER << k))
            fprintf(out, "  %s_%s node istype 'com';\n", k_osc_instance, k_osc_ports[k]);
    /* pins by number, then nodes, then intermediates */
    for (int kind = 0; kind < 3; kind++) {
        int first = 1;
        for (unsigned pin = kind == 0 ? 1 : 0; pin < 100000; pin++) {
            int more = 0;
            for (unsigned i = 0; i < e->nsignals; i++) {
                const sim_eq_signal_t *s = &e->signals[i];
                if (!declared(e, i) || (osc && osc_port(s) >= 0)) continue;
                int k = s->role == SIM_EQ_INTERMEDIATE ? 2 : s->role == SIM_EQ_NODE ? 1 : 0;
                if (k != kind) continue;
                if (kind == 2 && pin) continue;
                if (kind < 2) {
                    if (s->pin > pin) more = 1;
                    if (s->pin != pin) continue;
                }
                if (first && kind) fputc('\n', out);
                first = 0;
                abel_name(s, 0, name, sizeof(name));
                fprintf(out, "  %s%s %s", s->low ? "!" : "", name, kind ? "node" : "pin");
                if (kind < 2 && s->pin && !isplever)
                    fprintf(out, " %u", kind == 1 ? abel_node(e->device, s->pin) : s->pin);
                const char *x = isplever && xor_form(e, i) ? ",xor" : "";
                if (eq_source_storage(e, i))
                    fprintf(out, " istype 'reg,%s%s'",
                            (pin_level ? s->low : inverted(e, i)) ? "invert" : "buffer", x);
                else if (has_equation(e, i))
                    fprintf(out, " istype 'com%s'", x);
                fputs(";\n", out);
            }
            if (kind == 2 || !more) break;
        }
    }
    fputs("\nequations\n", out);
    for (int k = 2; k < 4; k++)
        if (osc & (OSC_BUFFER << k))
            fprintf(out, "  %s_%s = %s.%s;\n", k_osc_instance, k_osc_ports[k], k_osc_instance, k_osc_ports[k]);
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *eq = &e->equations[i];
        if (eq_source_hidden(e, eq)) continue;
        int x = ext_index(eq->ext);
        int port = osc ? osc_port(&e->signals[eq->signal]) : -1;
        if (port >= 0 && port < 2) driven[port] = 1;
        abel_name(&e->signals[eq->signal], osc, name, sizeof(name));
        /* a complemented T (J, K, S, R) input: the complement of the sum
         * (the ispLEVER profile only, where a register has no inverter
         * after it, so the flag is the inverter before the input) */
        int rhs_not = eq->negated && x > 2;
        char lhs[64];
        snprintf(lhs, sizeof(lhs), "  %s%s%s %s %s", eq->negated && !rhs_not ? "!" : "", name,
                 k_exts[x].abel, k_exts[x].assign ? ":=" : "=", rhs_not ? "!(" : "");
        fputs(lhs, out);
        unsigned indent = (unsigned)strlen(lhs) - 2;
        if (eq->ngroups == 2) {
            fputs("(", out);
            put_sum(out, e, &eq->group[0], indent, osc);
            fprintf(out, ")\n%*s$ (", (int)indent - 2, "");
            put_sum(out, e, &eq->group[1], indent, osc);
            fputs(")", out);
        } else {
            put_sum(out, e, &eq->group[0], indent, osc);
        }
        fputs(rhs_not ? ");\n" : ";\n", out);
    }
    /* an input the map does not drive: the oscillator always on, the
     * timer free running */
    for (int k = 0; osc && k < 2; k++)
        if (!driven[k]) fprintf(out, "  %s.%s = 0;\n", k_osc_instance, k_osc_ports[k]);
    fputs("\nend recovered\n", out);
    if (ferror(out)) {
        snprintf(error, size, "error writing source");
        return 0;
    }
    return 1;
}

int eq_write_abel(FILE *out, const sim_equations_t *e, const char *library, char *error,
                  size_t size)
{
    return write_abel(out, e, library, 0, error, size);
}

int eq_write_abel_isplever(FILE *out, const sim_equations_t *e, char *error, size_t size)
{
    return write_abel(out, e, NULL, 1, error, size);
}
