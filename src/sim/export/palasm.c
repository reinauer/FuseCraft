/* SPDX-License-Identifier: BSD-2-Clause
 * PALASM source of a decoded PAL or GAL fuse map (jedsim --format=palasm).
 *
 * The equations of the map are CUPL equations; PALASM as cupl reads it
 * (doc/palasm.md) gives them the same meaning, so the translation is one
 * of spelling:
 *
 *   Pin 19 = !Q;       PIN 19 /Q REGISTERED
 *   y = a & !b # c;    Y = A * /B + C
 *   !y = ...;          /Y = ...
 *   q.d = ...;         Q := ...
 *   q.oe, .ck          Q.TRST, Q.CLKF
 *   q.ar / q.sr        Q.RSTF (the device says which)
 *   q.ap / q.sp        Q.SETF
 *   (s1) $ (s2)        (S1) :+: (S2)
 *
 * What PALASM has no words for (pin feedback of a registered output,
 * T, JK and SR flip-flops, latches, clock enables, complemented
 * controls) is refused.
 */
#include "source.h"

#include <ctype.h>
#include <string.h>

/* Words of the language that cannot name a signal. */
static const char *const k_reserved[] = {
    "BEGIN", "CASE", "CHECK", "CHECKQ", "CHIP", "CLOCKF", "COMBINATORIAL", "COMPANY",
    "CONDITIONS", "DATE", "DEFAULT_BRANCH", "ELSE", "END", "EQUATIONS", "GLOBAL", "GND",
    "HOLD_STATE", "IF", "LATCHED", "MEALY_MACHINE", "MINIMIZE_OFF", "MINIMIZE_ON",
    "MOORE_MACHINE", "NC", "NEXT_STATE", "NODE", "OTHERWISE", "PATTERN", "PIN", "POWER_UP",
    "REG", "REGISTERED", "REVISION", "SETF", "SIMULATION", "START_UP", "STATE", "STRING",
    "THEN", "TITLE", "AUTHOR", "TRACE_OFF", "TRACE_ON", "VCC",
};

/* Controls and their PALASM spelling. */
static const struct {
    const char *ext, *palasm;
} k_controls[] = {
    {"oe", "TRST"}, {"ck", "CLKF"}, {"ar", "RSTF"}, {"sr", "RSTF"}, {"ap", "SETF"}, {"sp", "SETF"},
};

static const char *control(const char *ext)
{
    for (size_t i = 0; i < sizeof(k_controls) / sizeof(k_controls[0]); i++)
        if (!strcmp(ext, k_controls[i].ext)) return k_controls[i].palasm;
    return NULL;
}

int eq_source_hidden(const sim_equations_t *e, const sim_eq_equation_t *eq)
{
    if (e->signals[eq->signal].unused) return 1;
    const sim_eq_sum_t *s = &eq->group[0];
    int constant = eq->ngroups == 1 && s->nterms <= 1 && (!s->nterms || !s->terms[0].nliterals);
    int value = constant ? ((s->nterms == 1) ^ eq->negated) : -1;
    const char *x = eq->ext;
    if (!strcmp(x, "oe")) {
        /* always on; or always off on a pin that is only an input */
        if (value == 1) return 1;
        if (value == 0) {
            for (unsigned i = 0; i < e->nequations; i++) {
                const sim_eq_equation_t *o = &e->equations[i];
                if (o->signal == eq->signal && strcmp(o->ext, "oe") && !control(o->ext) &&
                    strcmp(o->ext, "ce"))
                    return 0;
            }
            return 1;
        }
        return 0;
    }
    if (!strcmp(x, "ce")) return value == 1;
    if (!strcmp(x, "ar") || !strcmp(x, "sp") || !strcmp(x, "ap") || !strcmp(x, "sr"))
        return value == 0;
    return 0;
}

int eq_source_storage(const sim_equations_t *e, unsigned signal)
{
    for (unsigned i = 0; i < e->nequations; i++) {
        const char *x = e->equations[i].ext;
        if (e->equations[i].signal == signal &&
            (!strcmp(x, "d") || !strcmp(x, "t") || !strcmp(x, "j") || !strcmp(x, "k") ||
             !strcmp(x, "s") || !strcmp(x, "r") || !strcmp(x, "l")))
            return 1;
    }
    return 0;
}

int eq_source_has_oe(const sim_equations_t *e, unsigned signal)
{
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *eq = &e->equations[i];
        if (eq->signal == signal && !strcmp(eq->ext, "oe") && !eq_source_hidden(e, eq)) return 1;
    }
    return 0;
}

/* The PALASM name of signal i: its name in upper case (PALASM names are
 * not case sensitive), with '_' added to a reserved word. */
static int palasm_name(const sim_equations_t *e, unsigned i, char *out, size_t size,
                       char *error, size_t esize)
{
    const sim_eq_signal_t *s = &e->signals[i];
    size_t n = strlen(s->name);
    if (n + 2 > size) {
        snprintf(error, esize, "the name %s is too long", s->name);
        return 0;
    }
    for (size_t k = 0; k <= n; k++) out[k] = (char)toupper((unsigned char)s->name[k]);
    for (size_t k = 0; k < sizeof(k_reserved) / sizeof(k_reserved[0]); k++) {
        if (!strcmp(out, k_reserved[k])) {
            out[n] = '_';
            out[n + 1] = 0;
            break;
        }
    }
    return 1;
}

/* Is the signal written: a pin or node of the map that no other entry
 * (an extension of it) stands for? */
static int base_signal(const sim_eq_signal_t *s)
{
    return !s->ext[0] && !s->unused;
}

static int check(const sim_equations_t *e, char *error, size_t size)
{
    const char *d = e->device;
    /* MACH designs are MachXL to the PALASM input; the CPLDs, which a
     * fitter places, and the virtual device have no PALASM */
    if (!strncmp(d, "mach", 4) || !strncmp(d, "f150", 4) || !strncmp(d, "xc", 2) ||
        !strncmp(d, "lc4", 3) || !strncmp(d, "epm", 3) || !strcmp(d, "virtual")) {
        snprintf(error, size, "%s: PALASM describes PAL and GAL devices", d);
        return 0;
    }
    for (unsigned i = 0; i < e->nsignals; i++) {
        const sim_eq_signal_t *s = &e->signals[i];
        if (s->unused) continue;
        if (s->role == SIM_EQ_INTERMEDIATE) {
            snprintf(error, size, "%s: PALASM has no intermediate variables", s->name);
            return 0;
        }
        if (s->dual || s->initial || s->drain) {
            snprintf(error, size, "%s: PALASM cannot preserve %s", s->name,
                     s->dual ? "dual-edge storage" : s->initial ? "a nonzero power-up state"
                                                                : "an open-drain output");
            return 0;
        }
        if (base_signal(s)) continue;
        snprintf(error, size, "%s.%s: PALASM cannot read the %s", s->name, s->ext,
                 !strcmp(s->ext, "io") ? "pin of a registered output"
                 : !strcmp(s->ext, "dq") ? "input register of a pin" : "extension");
        return 0;
    }
    char a[48], b[48];
    for (unsigned i = 0; i < e->nsignals; i++) {
        if (!base_signal(&e->signals[i])) continue;
        if (!palasm_name(e, i, a, sizeof(a), error, size)) return 0;
        for (unsigned j = 0; j < i; j++) {
            if (!base_signal(&e->signals[j])) continue;
            if (!palasm_name(e, j, b, sizeof(b), error, size)) return 0;
            if (!strcmp(a, b)) {
                snprintf(error, size, "%s and %s are one name in PALASM", e->signals[j].name,
                         e->signals[i].name);
                return 0;
            }
        }
    }
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *eq = &e->equations[i];
        if (eq_source_hidden(e, eq)) continue;
        const char *name = e->signals[eq->signal].name;
        if (eq->truncated) {
            snprintf(error, size, "cannot export truncated equation for %s", name);
            return 0;
        }
        if (!strcmp(eq->ext, "dq")) {
            snprintf(error, size, "%s: PALASM has no input registers", name);
            return 0;
        }
        if (eq->ext[0] && strcmp(eq->ext, "d") && !control(eq->ext)) {
            snprintf(error, size, "%s.%s: PALASM has no equivalent of .%s", name, eq->ext, eq->ext);
            return 0;
        }
        if (control(eq->ext) && eq->negated) {
            snprintf(error, size, "%s.%s: PALASM cannot complement a functional equation", name,
                     eq->ext);
            return 0;
        }
    }
    return 1;
}

static void put_term(FILE *out, const sim_equations_t *e, const sim_eq_term_t *t)
{
    char name[48], error[8];
    if (!t->nliterals) {
        fputs("VCC", out);
        return;
    }
    for (unsigned i = 0; i < t->nliterals; i++) {
        palasm_name(e, t->literals[i].signal, name, sizeof(name), error, sizeof(error));
        fprintf(out, "%s%s%s", i ? " * " : "", t->literals[i].negated ? "/" : "", name);
    }
}

static void put_sum(FILE *out, const sim_equations_t *e, const sim_eq_sum_t *s, unsigned indent)
{
    if (!s->nterms) {
        fputs("GND", out);
        return;
    }
    for (unsigned t = 0; t < s->nterms; t++) {
        if (t) fprintf(out, "\n%*s+ ", (int)indent, "");
        put_term(out, e, &s->terms[t]);
    }
}

int eq_write_palasm(FILE *out, const sim_equations_t *e, char *error, size_t size)
{
    if (!check(e, error, size)) return 0;
    char name[48];
    fprintf(out, "TITLE    %s\nPATTERN  %s\nREVISION 01\nAUTHOR   jedsim\nCOMPANY  FuseCraft\n"
                 "DATE     00/00/00\n\n",
            e->name[0] ? e->name : "recovered", e->name[0] ? e->name : "00");
    fputs("; The logic of the fuse map, read back by jedsim --equations.\n", out);
    if (e->note[0]) fprintf(out, "; %s\n", e->note);
    fprintf(out, "\nCHIP %s %s\n\n", e->name[0] ? e->name : "recovered", e->device);
    /* pins, then nodes, by number */
    for (int node = 0; node < 2; node++) {
        for (unsigned pin = 1; pin < 100000; pin++) {
            int more = 0;
            for (unsigned i = 0; i < e->nsignals; i++) {
                const sim_eq_signal_t *s = &e->signals[i];
                if (!base_signal(s) || s->role == SIM_EQ_INTERMEDIATE) continue;
                if ((s->role == SIM_EQ_NODE) != node) continue;
                if (s->pin > pin) more = 1;
                if (s->pin != pin) continue;
                palasm_name(e, i, name, sizeof(name), error, size);
                fprintf(out, "%s %u %s%s%s\n", node ? "NODE" : "PIN ", pin, s->low ? "/" : "", name,
                        s->role == SIM_EQ_REGISTERED ? " REGISTERED"
                        : s->role == SIM_EQ_OUTPUT ? " COMBINATORIAL" : "");
            }
            if (!more) break;
        }
    }
    fputs("\nEQUATIONS\n", out);
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *eq = &e->equations[i];
        if (eq_source_hidden(e, eq)) continue;
        palasm_name(e, eq->signal, name, sizeof(name), error, size);
        char lhs[64];
        const char *c = control(eq->ext);
        if (c) snprintf(lhs, sizeof(lhs), "%s.%s =", name, c);
        else snprintf(lhs, sizeof(lhs), "%s%s %s", eq->negated ? "/" : "", name,
                      eq->ext[0] ? ":=" : "=");
        fprintf(out, "\n%s ", lhs);
        unsigned indent = (unsigned)strlen(lhs) - 1;
        if (eq->ngroups == 2) {
            fputs("(", out);
            put_sum(out, e, &eq->group[0], indent);
            fprintf(out, ")\n%*s:+: (", (int)indent - 2, "");
            put_sum(out, e, &eq->group[1], indent);
            fputs(")", out);
        } else {
            put_sum(out, e, &eq->group[0], indent);
        }
        fputc('\n', out);
    }
    if (ferror(out)) {
        snprintf(error, size, "error writing source");
        return 0;
    }
    return 1;
}
