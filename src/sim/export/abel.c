/* SPDX-License-Identifier: BSD-2-Clause
 * ABEL-HDL source of a decoded fuse map for the same device (jedsim
 * --format=abel), written so that LinCUPL's ABEL-HDL input (doc/abel.md)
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
 * after its register.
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

static void abel_name(const sim_eq_signal_t *s, char *out, size_t size)
{
    eq_abel_name(s->name, out, size);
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
        abel_name(s, name, sizeof(name));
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
        if (eq->negated && x > 2) {
            snprintf(error, size, "%s.%s: complemented %s equation", name, eq->ext, eq->ext);
            return 0;
        }
    }
    return 1;
}

static void put_term(FILE *out, const sim_equations_t *e, const sim_eq_term_t *t)
{
    char name[48];
    if (!t->nliterals) {
        fputs("1", out);
        return;
    }
    for (unsigned i = 0; i < t->nliterals; i++) {
        const sim_eq_signal_t *s = &e->signals[t->literals[i].signal];
        int base = base_of(e, t->literals[i].signal);
        abel_name(s, name, sizeof(name));
        const char *ext = "";
        if (!strcmp(s->ext, "io")) ext = ".PIN";
        else if (base >= 0 && eq_source_storage(e, (unsigned)base) &&
                 eq_source_has_oe(e, (unsigned)base))
            ext = ".FB";
        fprintf(out, "%s%s%s%s", i ? " & " : "", t->literals[i].negated ? "!" : "", name, ext);
    }
}

static void put_sum(FILE *out, const sim_equations_t *e, const sim_eq_sum_t *s, unsigned indent)
{
    if (!s->nterms) {
        fputs("0", out);
        return;
    }
    for (unsigned t = 0; t < s->nterms; t++) {
        if (t) fprintf(out, "\n%*s# ", (int)indent, "");
        put_term(out, e, &s->terms[t]);
    }
}

/* Declared signals: pins, nodes and the intermediates the equations use. */
static int declared(const sim_equations_t *e, unsigned i)
{
    const sim_eq_signal_t *s = &e->signals[i];
    return !s->ext[0] && !s->unused;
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
    int pin_level = isplever;
    if (!isplever) abel_device_supported(library, e->device, &pin_level);
    char name[48];
    fputs("module recovered\n", out);
    fputs("\" The logic of the fuse map, read back by jedsim --equations.\n", out);
    if (e->note[0]) fprintf(out, "\" %s\n", e->note);
    if (isplever) fputs("\" recovered.lct names the device and places the pins.\n\ndeclarations\n", out);
    else fprintf(out, "\ndeclarations\n  device '%s';\n", e->device);
    /* pins by number, then nodes, then intermediates */
    for (int kind = 0; kind < 3; kind++) {
        int first = 1;
        for (unsigned pin = kind == 0 ? 1 : 0; pin < 100000; pin++) {
            int more = 0;
            for (unsigned i = 0; i < e->nsignals; i++) {
                const sim_eq_signal_t *s = &e->signals[i];
                if (!declared(e, i)) continue;
                int k = s->role == SIM_EQ_INTERMEDIATE ? 2 : s->role == SIM_EQ_NODE ? 1 : 0;
                if (k != kind) continue;
                if (kind == 2 && pin) continue;
                if (kind < 2) {
                    if (s->pin > pin) more = 1;
                    if (s->pin != pin) continue;
                }
                if (first && kind) fputc('\n', out);
                first = 0;
                abel_name(s, name, sizeof(name));
                fprintf(out, "  %s%s %s", s->low ? "!" : "", name, kind ? "node" : "pin");
                if (kind < 2 && s->pin && !isplever)
                    fprintf(out, " %u", kind == 1 ? abel_node(e->device, s->pin) : s->pin);
                if (eq_source_storage(e, i))
                    fprintf(out, " istype 'reg,%s'",
                            (pin_level ? s->low : inverted(e, i)) ? "invert" : "buffer");
                else if (has_equation(e, i))
                    fputs(" istype 'com'", out);
                fputs(";\n", out);
            }
            if (kind == 2 || !more) break;
        }
    }
    fputs("\nequations\n", out);
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *eq = &e->equations[i];
        if (eq_source_hidden(e, eq)) continue;
        int x = ext_index(eq->ext);
        abel_name(&e->signals[eq->signal], name, sizeof(name));
        char lhs[64];
        snprintf(lhs, sizeof(lhs), "  %s%s%s %s ", eq->negated ? "!" : "", name, k_exts[x].abel,
                 k_exts[x].assign ? ":=" : "=");
        fputs(lhs, out);
        unsigned indent = (unsigned)strlen(lhs) - 2;
        if (eq->ngroups == 2) {
            fputs("(", out);
            put_sum(out, e, &eq->group[0], indent);
            fprintf(out, ")\n%*s$ (", (int)indent - 2, "");
            put_sum(out, e, &eq->group[1], indent);
            fputs(")", out);
        } else {
            put_sum(out, e, &eq->group[0], indent);
        }
        fputs(";\n", out);
    }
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
