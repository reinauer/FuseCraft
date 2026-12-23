/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Equations of a decoded fuse map: the description layer, its printers
 * (text in the style of cupl's "Expanded Product Terms", a .pld cupl
 * compiles for the same device, JSON) and the walker over the product
 * term frames, cells and symbols that csim -f evaluates.
 */
#include "sim.h"
#include "equations.h"
#include "export/graph.h"

#include <ctype.h>

/* -------------------------------------------------------------------------
 * Building
 * ------------------------------------------------------------------------- */
static void *grow(void *data, unsigned count, size_t size)
{
    /* Room for one more element; capacities are powers of two. */
    if (count && (count & (count - 1))) return data;
    size_t capacity = count ? (size_t)count * 2 : 4;
    void *result = realloc(data, capacity * size);
    if (!result) fatal_error(ERR_OUT_OF_MEMORY, "equations");
    return result;
}

unsigned eq_signal(sim_equations_t *e, const char *name, const char *ext,
                   unsigned pin, int role, int low, int named)
{
    for (unsigned i = 0; i < e->nsignals; i++) {
        if (!strcmp(e->signals[i].name, name) && !strcmp(e->signals[i].ext, ext))
            return i;
    }
    e->signals = grow(e->signals, e->nsignals, sizeof(*e->signals));
    sim_eq_signal_t *s = &e->signals[e->nsignals];
    memset(s, 0, sizeof(*s));
    snprintf(s->name, sizeof(s->name), "%s", name);
    snprintf(s->ext, sizeof(s->ext), "%s", ext);
    s->pin = pin;
    s->role = (unsigned char)role;
    s->low = (unsigned char)(low != 0);
    s->named = (unsigned char)(named != 0);
    return e->nsignals++;
}

sim_eq_equation_t *eq_equation(sim_equations_t *e, unsigned signal, const char *ext)
{
    e->equations = grow(e->equations, e->nequations, sizeof(*e->equations));
    sim_eq_equation_t *eq = &e->equations[e->nequations++];
    memset(eq, 0, sizeof(*eq));
    eq->signal = signal;
    snprintf(eq->ext, sizeof(eq->ext), "%s", ext);
    eq->ngroups = 1;
    eq->clock = -1;
    return eq;
}

void eq_note(sim_equations_t *e, const char *text)
{
    if (strstr(e->note, text)) return;
    size_t used = strlen(e->note);
    snprintf(e->note + used, sizeof(e->note) - used, "%s%s", used ? " " : "", text);
}

static int compare_literal(const sim_equations_t *e, const sim_eq_literal_t *a,
                           const sim_eq_literal_t *b)
{
    const sim_eq_signal_t *x = &e->signals[a->signal], *y = &e->signals[b->signal];
    int c = strcmp(x->name, y->name);
    if (!c) c = strcmp(x->ext, y->ext);
    return c;
}

static int same_term(const sim_eq_term_t *t, const sim_eq_literal_t *l, unsigned n)
{
    if (t->nliterals != n) return 0;
    for (unsigned i = 0; i < n; i++)
        if (t->literals[i].signal != l[i].signal || t->literals[i].negated != l[i].negated)
            return 0;
    return 1;
}

void eq_add_term(sim_equations_t *e, sim_eq_equation_t *eq, int group,
                 const sim_eq_literal_t *literals, unsigned n, int shared)
{
    sim_eq_sum_t *sum = &eq->group[group];
    sim_eq_literal_t *sorted = malloc((n ? n : 1) * sizeof(*sorted));
    unsigned count = 0;
    if (!sorted) fatal_error(ERR_OUT_OF_MEMORY, "equations");
    for (unsigned i = 0; i < n; i++) {
        unsigned j = count;
        int repeated = 0;
        for (unsigned k = 0; k < count; k++) {
            if (sorted[k].signal != literals[i].signal) continue;
            if (sorted[k].negated != literals[i].negated) {
                free(sorted);           /* x & !x */
                return;
            }
            repeated = 1;
        }
        if (repeated) continue;
        while (j > 0 && compare_literal(e, &sorted[j - 1], &literals[i]) > 0) {
            sorted[j] = sorted[j - 1];
            j--;
        }
        sorted[j] = literals[i];
        count++;
    }
    for (unsigned t = 0; t < sum->nterms; t++) {
        /* A constant 1 absorbs the sum; a repeated product adds nothing. */
        if (!sum->terms[t].nliterals || same_term(&sum->terms[t], sorted, count)) {
            sum->terms[t].shared |= (unsigned char)(shared != 0);
            free(sorted);
            return;
        }
    }
    if (!count) {
        for (unsigned t = 0; t < sum->nterms; t++) free(sum->terms[t].literals);
        sum->nterms = 0;
    } else if (sum->nterms >= EQ_MAX_TERMS) {
        eq->truncated = 1;
        free(sorted);
        return;
    }
    sum->terms = grow(sum->terms, sum->nterms, sizeof(*sum->terms));
    sim_eq_term_t *term = &sum->terms[sum->nterms++];
    term->literals = sorted;
    term->nliterals = count;
    term->shared = (unsigned char)(shared != 0);
}

static unsigned base_signal(const sim_equations_t *e, unsigned i)
{
    for (unsigned j = 0; j < e->nsignals; j++)
        if (!e->signals[j].ext[0] && !strcmp(e->signals[j].name, e->signals[i].name)) return j;
    return i;
}

static int is_constant(const sim_eq_equation_t *eq, int value);
static int is_main(const char *ext);

static void free_equation(sim_eq_equation_t *eq)
{
    for (int g = 0; g < 2; g++) {
        for (unsigned t = 0; t < eq->group[g].nterms; t++) free(eq->group[g].terms[t].literals);
        free(eq->group[g].terms);
        eq->group[g].terms = NULL;
        eq->group[g].nterms = 0;
    }
}

static void remove_equation(sim_equations_t *e, unsigned i)
{
    free_equation(&e->equations[i]);
    memmove(&e->equations[i], &e->equations[i + 1],
            (e->nequations - i - 1) * sizeof(*e->equations));
    e->nequations--;
}

/* What a buried combinational node stands for, when that is a constant
 * (kind 0 or 1) or one literal (kind 2): its uses can take it in. */
static int node_value(const sim_equations_t *e, unsigned i, sim_eq_literal_t *literal)
{
    const sim_eq_equation_t *eq = &e->equations[i];
    const sim_eq_signal_t *s = &e->signals[eq->signal];
    if ((s->role != SIM_EQ_NODE && s->role != SIM_EQ_INTERMEDIATE) || s->keep || s->ext[0] || eq->ext[0] ||
        eq->ngroups != 1 || eq->truncated)
        return -1;
    for (unsigned j = 0; j < e->nequations; j++)
        if (j != i && e->equations[j].signal == eq->signal) return -1;
    const sim_eq_sum_t *sum = &eq->group[0];
    if (!sum->nterms) return eq->negated;
    if (sum->nterms != 1 || sum->terms[0].nliterals > 1) return -1;
    if (!sum->terms[0].nliterals) return !eq->negated;
    *literal = sum->terms[0].literals[0];
    if (literal->signal == eq->signal) return -1;
    literal->negated ^= eq->negated;
    return 2;
}

/* Replace signal by a constant or a literal in every product. */
static int substitute(sim_equations_t *e, unsigned signal, int kind, sim_eq_literal_t with)
{
    int changed = 0;
    for (unsigned i = 0; i < e->nequations; i++) {
        sim_eq_equation_t *eq = &e->equations[i];
        for (int g = 0; g < eq->ngroups; g++) {
            sim_eq_sum_t old = eq->group[g];
            int uses = 0;
            for (unsigned t = 0; t < old.nterms && !uses; t++)
                for (unsigned l = 0; l < old.terms[t].nliterals; l++)
                    uses |= old.terms[t].literals[l].signal == signal;
            if (!uses) continue;
            changed = 1;
            memset(&eq->group[g], 0, sizeof(eq->group[g]));
            for (unsigned t = 0; t < old.nterms; t++) {
                sim_eq_term_t *term = &old.terms[t];
                unsigned n = 0;
                int keep = 1;
                for (unsigned l = 0; l < term->nliterals; l++) {
                    sim_eq_literal_t x = term->literals[l];
                    if (x.signal == signal) {
                        if (kind < 2) {
                            if ((kind ^ x.negated) == 0) keep = 0;
                            continue;
                        }
                        x.signal = with.signal;
                        x.negated ^= with.negated;
                    }
                    term->literals[n++] = x;
                }
                if (keep) eq_add_term(e, eq, g, term->literals, n, term->shared);
                free(term->literals);
            }
            free(old.terms);
        }
    }
    return changed;
}

void eq_finish(sim_equations_t *e)
{
    /* Nodes that are constants or plain copies (the gates of a lowered
     * device, unused product terms) are taken into their uses. */
    for (int changed = 1; changed;) {
        changed = 0;
        for (unsigned i = 0; i < e->nequations; i++) {
            sim_eq_literal_t literal = {0, 0};
            int kind = node_value(e, i, &literal);
            if (kind < 0) continue;
            unsigned signal = e->equations[i].signal;
            remove_equation(e, i);
            substitute(e, signal, kind, literal);
            changed = 1;
            break;
        }
    }
    /* A combinational output that is never enabled and has no products is an
     * unprogrammed cell: the pin is at most an input. */
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *oe = &e->equations[i];
        unsigned signal = oe->signal;
        sim_eq_signal_t *s = &e->signals[signal];
        if (strcmp(oe->ext, "oe") || !is_constant(oe, 0) || s->role != SIM_EQ_OUTPUT) continue;
        int programmed = 0;
        for (unsigned j = 0; j < e->nequations; j++) {
            const sim_eq_equation_t *eq = &e->equations[j];
            if (eq->signal == signal && strcmp(eq->ext, "oe") &&
                (eq->ext[0] || eq->ngroups != 1 || eq->group[0].nterms)) programmed = 1;
        }
        if (programmed) continue;
        for (unsigned j = e->nequations; j-- > 0;)
            if (e->equations[j].signal == signal) remove_equation(e, j);
        s->role = SIM_EQ_INPUT;
        i = (unsigned)-1;
    }
    for (unsigned i = 0; i < e->nequations; i++) {
        if (!e->equations[i].truncated) continue;
        char text[96];
        snprintf(text, sizeof(text), "Sums beyond %d products were cut short.", EQ_MAX_TERMS);
        eq_note(e, text);
        break;
    }
    /* Signals no pin depends on are not shown. */
    unsigned char *live = calloc(e->nsignals + 1, 1);
    if (!live) fatal_error(ERR_OUT_OF_MEMORY, "equations");
    for (unsigned i = 0; i < e->nequations; i++) {
        unsigned b = base_signal(e, e->equations[i].signal);
        int role = e->signals[b].role;
        if ((role != SIM_EQ_NODE && role != SIM_EQ_INTERMEDIATE) || e->signals[b].keep) live[b] = 1;
    }
    for (int changed = 1; changed;) {
        changed = 0;
        for (unsigned i = 0; i < e->nequations; i++) {
            const sim_eq_equation_t *eq = &e->equations[i];
            if (!live[base_signal(e, eq->signal)]) continue;
            if (eq->clock >= 0 && !live[base_signal(e, (unsigned)eq->clock)])
                live[base_signal(e, (unsigned)eq->clock)] = changed = 1;
            for (int g = 0; g < eq->ngroups; g++) {
                for (unsigned t = 0; t < eq->group[g].nterms; t++) {
                    const sim_eq_term_t *term = &eq->group[g].terms[t];
                    for (unsigned l = 0; l < term->nliterals; l++) {
                        unsigned b = base_signal(e, term->literals[l].signal);
                        if (!live[b]) live[b] = changed = 1;
                    }
                }
            }
        }
    }
    for (unsigned i = 0; i < e->nsignals; i++)
        e->signals[i].unused = !live[base_signal(e, i)];
    free(live);
}

void sim_equations_free(sim_equations_t *e)
{
    if (!e) return;
    for (unsigned i = 0; i < e->nequations; i++) free_equation(&e->equations[i]);
    free(e->equations);
    free(e->signals);
    memset(e, 0, sizeof(*e));
}

/* -------------------------------------------------------------------------
 * Printing
 * ------------------------------------------------------------------------- */
static int is_constant(const sim_eq_equation_t *eq, int value)
{
    const sim_eq_sum_t *s = &eq->group[0];
    if (eq->ngroups != 1) return 0;
    int one = s->nterms == 1 && !s->terms[0].nliterals;
    if (!one && s->nterms) return 0;
    return (one ^ eq->negated) == value;
}

static int is_main(const char *ext)
{
    static const char *const main_ext[] = {"", "d", "t", "l", "j", "k", "s", "r", "dq", NULL};
    for (int i = 0; main_ext[i]; i++)
        if (!strcmp(ext, main_ext[i])) return 1;
    return 0;
}

static int has_main(const sim_equations_t *e, unsigned signal)
{
    for (unsigned i = 0; i < e->nequations; i++)
        if (e->equations[i].signal == signal && is_main(e->equations[i].ext)) return 1;
    return 0;
}

/* Controls at their default (enabled, no reset, no preset) say nothing;
 * an always-off enable of a pin without output makes it an input. */
static int hidden(const sim_equations_t *e, const sim_eq_equation_t *eq)
{
    const char *x = eq->ext;
    if (e->signals[eq->signal].unused) return 1;
    if (eq->comment[0]) return 0;
    if (!strcmp(x, "oe")) return is_constant(eq, 1) || (!has_main(e, eq->signal) && is_constant(eq, 0));
    if (!strcmp(x, "ce")) return is_constant(eq, 1);
    if (!strcmp(x, "ar") || !strcmp(x, "sp") || !strcmp(x, "ap") || !strcmp(x, "sr"))
        return is_constant(eq, 0);
    return 0;
}

static int has_control(const sim_equations_t *e, unsigned signal)
{
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *eq = &e->equations[i];
        if (eq->signal == signal && (!strcmp(eq->ext, "ck") || !strcmp(eq->ext, "ckmux")))
            return 1;
    }
    return 0;
}

static void signal_text(char *out, size_t size, const sim_eq_signal_t *s, int format)
{
    if (!s->ext[0]) snprintf(out, size, "%s", s->name);
    else snprintf(out, size, "%s%c%s", s->name,
                  format == SIM_EQ_PLD && s->role == SIM_EQ_INTERMEDIATE ? '_' : '.', s->ext);
}

/* A wide product continues on the next line after indent: cupl reads
 * lines of at most 256 characters. indent NULL keeps it on one line. */
static void print_term(FILE *out, const sim_equations_t *e, const sim_eq_term_t *t, int format,
                       const char *indent)
{
    char name[64];
    if (!t->nliterals) {
        fputs(format == SIM_EQ_PLD ? "'b'1" : "1", out);
        return;
    }
    int column = 0;
    for (unsigned i = 0; i < t->nliterals; i++) {
        signal_text(name, sizeof(name), &e->signals[t->literals[i].signal], format);
        const char *gap = i ? " & " : "";
        if (i && indent && column >= 80) {
            fprintf(out, " &%s  ", indent);
            gap = "";
            column = 0;
        }
        column += fprintf(out, "%s%s%s", gap, t->literals[i].negated ? "!" : "", name);
    }
}

/* One product per line, "  # " in front of all but the first. */
static void print_sum(FILE *out, const sim_equations_t *e, const sim_eq_sum_t *s,
                      int format, const char *first, const char *indent)
{
    if (!s->nterms) {
        fprintf(out, "%s%s", first, format == SIM_EQ_PLD ? "'b'0" : "0");
        return;
    }
    for (unsigned t = 0; t < s->nterms; t++) {
        fputs(t ? indent : first, out);
        if (t) fputs("# ", out);
        print_term(out, e, &s->terms[t], format, format == SIM_EQ_PLD ? indent : NULL);
        if (s->terms[t].shared) fputs("  /* shared */", out);
    }
}

static void lhs_text(char *out, size_t size, const sim_equations_t *e, const sim_eq_equation_t *eq,
                     int format)
{
    char name[64];
    signal_text(name, sizeof(name), &e->signals[eq->signal], format);
    snprintf(out, size, "%s%s%s%s", eq->negated ? "!" : "", name, eq->ext[0] ? "." : "", eq->ext);
}

static const char *role_name(int role)
{
    switch (role) {
    case SIM_EQ_INPUT: return "input";
    case SIM_EQ_OUTPUT: return "output";
    case SIM_EQ_REGISTERED: return "registered";
    case SIM_EQ_NODE: return "node";
    default: return "intermediate";
    }
}

/* The declarations of a .pld: pins, then nodes, by number. */
static int declared(const sim_equations_t *e, unsigned i)
{
    const sim_eq_signal_t *s = &e->signals[i];
    if (s->ext[0] || s->role == SIM_EQ_INTERMEDIATE || s->unused) return 0;
    for (unsigned j = 0; j < i; j++)
        if (!e->signals[j].ext[0] && !strcmp(e->signals[j].name, s->name)) return 0;
    return 1;
}

static void print_comment_text(FILE *out, const char *text)
{
    /* Comments must not end early. */
    for (; *text; text++) {
        if (text[0] == '*' && text[1] == '/') fputs("* /", out), text++;
        else fputc(*text, out);
    }
}

static int print_declarations(FILE *out, const sim_equations_t *e, int format,
                              const unsigned *virtual_pins)
{
    unsigned *order = calloc(e->nsignals ? e->nsignals : 1, sizeof(*order));
    unsigned n = 0;
    if (!order) return 0;
    for (unsigned i = 0; i < e->nsignals; i++)
        if (declared(e, i)) order[n++] = i;
    for (unsigned i = 1; i < n; i++) {
        unsigned v = order[i], j = i;
        const sim_eq_signal_t *s = &e->signals[v];
        unsigned key = s->pin ? s->pin : 100000u;
        while (j > 0) {
            const sim_eq_signal_t *p = &e->signals[order[j - 1]];
            unsigned pkey = p->pin ? p->pin : 100000u;
            if (pkey < key || (pkey == key && order[j - 1] < v)) break;
            order[j] = order[j - 1];
            j--;
        }
        order[j] = v;
    }
    for (unsigned k = 0; k < n; k++) {
        const sim_eq_signal_t *s = &e->signals[order[k]];
        /* Pad attributes follow the role. */
        static const char *const term[] = {"", ", keeper", ", pull-up", ", pull-down"};
        char role[48];
        snprintf(role, sizeof(role), "%s%s%s", role_name(s->role), term[s->termination & 3],
                 s->slow ? ", slow slew" : "");
        if (format == SIM_EQ_PLD) {
            int node = s->role == SIM_EQ_NODE;
            unsigned pin = virtual_pins && !node && s->pin <= e->npins ?
                           virtual_pins[s->pin] : s->pin;
            if (node && (!s->pin || !strcmp(e->device, "virtual"))) fprintf(out, "Pinnode = %s%s;", s->low ? "!" : "", s->name);
            else fprintf(out, "%s %u = %s%s;", node ? "Pinnode" : "Pin", pin,
                         s->low ? "!" : "", s->name);
            if (pin != s->pin) fprintf(out, "  /* package P%u */", s->pin);
            fprintf(out, "  /* %s */\n", role);
        } else {
            if (s->pin) fprintf(out, "%5u  ", s->pin);
            else fputs("    -  ", out);
            fprintf(out, "%s%-16s %s\n", s->low ? "!" : " ", s->name, role);
        }
    }
    free(order);
    return 1;
}

static void print_equation(FILE *out, const sim_equations_t *e, const sim_eq_equation_t *eq,
                           int format)
{
    char lhs[96];
    lhs_text(lhs, sizeof(lhs), e, eq, format);
    int clock = eq->clock >= 0 && !has_control(e, eq->signal);
    if (format == SIM_EQ_PLD) {
        if (eq->comment[0] || clock) {
            fputs("/* ", out);
            if (eq->comment[0]) print_comment_text(out, eq->comment);
            if (clock) fprintf(out, "%sclocked by %s%s", eq->comment[0] ? "; " : "",
                               e->signals[eq->clock].name, eq->clock_falling ? " (falling edge)" : "");
            fputs(" */\n", out);
        }
        fprintf(out, "%s = ", lhs);
        size_t width = strlen(lhs) + 1;
        char indent[128];
        snprintf(indent, sizeof(indent), "\n%*s", (int)(width < 100 ? width : 100), "");
        if (eq->ngroups == 2) {
            print_sum(out, e, &eq->group[0], format, "(", indent);
            fputs(")", out);
            fputs(indent, out);
            print_sum(out, e, &eq->group[1], format, "$ (", indent);
            fputs(")", out);
        } else {
            print_sum(out, e, &eq->group[0], format, "", indent);
        }
        fputs(";\n", out);
        /* A virtual device has no hardwired package clock. Materialize
         * the edge even when the physical writer can leave it implicit. */
        if (clock && !strcmp(e->device, "virtual")) {
            const sim_eq_signal_t *pin = &e->signals[eq->clock];
            fprintf(out, "%s.%s = %s%s;\n", e->signals[eq->signal].name,
                    !strcmp(eq->ext, "l") ? "le" : "ck",
                    eq->clock_falling ? "!" : "", pin->name);
        }
        if (eq->truncated) fputs("/* more products were dropped */\n", out);
        return;
    }
    fprintf(out, "%s  =>", lhs);
    if (eq->comment[0] || clock) {
        fputs("  /* ", out);
        if (eq->comment[0]) print_comment_text(out, eq->comment);
        if (clock) fprintf(out, "%sclock: %s%s", eq->comment[0] ? "; " : "",
                           e->signals[eq->clock].name, eq->clock_falling ? ", falling edge" : "");
        fputs(" */", out);
    }
    fputc('\n', out);
    if (eq->ngroups == 2) {
        print_sum(out, e, &eq->group[0], format, "    ( ", "\n    ");
        fputs(" )\n", out);
        print_sum(out, e, &eq->group[1], format, "  $ ( ", "\n    ");
        fputs(" )\n", out);
    } else {
        print_sum(out, e, &eq->group[0], format, "    ", "\n  ");
        fputc('\n', out);
    }
    if (eq->truncated) fputs("    /* more products were dropped */\n", out);
}

static void json_string(FILE *out, const char *s)
{
    fputc('"', out);
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') fprintf(out, "\\%c", *s);
        else if ((unsigned char)*s < 0x20) fprintf(out, "\\u%04x", (unsigned char)*s);
        else fputc(*s, out);
    }
    fputc('"', out);
}

static void json_sum(FILE *out, const sim_equations_t *e, const sim_eq_sum_t *s)
{
    char name[64];
    fputc('[', out);
    for (unsigned t = 0; t < s->nterms; t++) {
        fprintf(out, "%s{\"literals\": [", t ? ", " : "");
        for (unsigned i = 0; i < s->terms[t].nliterals; i++) {
            const sim_eq_literal_t *l = &s->terms[t].literals[i];
            char text[72];
            signal_text(name, sizeof(name), &e->signals[l->signal], SIM_EQ_JSON);
            snprintf(text, sizeof(text), "%s%s", l->negated ? "!" : "", name);
            if (i) fputs(", ", out);
            json_string(out, text);
        }
        fprintf(out, "], \"shared\": %s}", s->terms[t].shared ? "true" : "false");
    }
    fputc(']', out);
}

static void print_json(FILE *out, const sim_equations_t *e, const eq_metadata_t *meta)
{
    eq_label_t *labels = meta ? meta->labels : NULL;
    fputs("{\n  \"device\": ", out);
    json_string(out, e->device);
    if (meta && meta->signature[0]) fprintf(out, ",\n  \"signature\": \"%s\"", meta->signature);
    fputs(",\n  \"name\": ", out);
    json_string(out, e->name);
    fputs(",\n  \"signals\": [", out);
    for (unsigned i = 0; i < e->nsignals; i++) {
        const sim_eq_signal_t *s = &e->signals[i];
        fprintf(out, "%s\n    {\"name\": ", i ? "," : "");
        json_string(out, s->name);
        if (labels && labels[i][0]) {
            fputs(", \"label\": ", out);
            json_string(out, labels[i]);
        }
        fputs(", \"ext\": ", out);
        json_string(out, s->ext);
        fprintf(out, ", \"pin\": %u, \"role\": \"%s\", \"low\": %s, \"named\": %s, "
                "\"unused\": %s", s->pin, role_name(s->role), s->low ? "true" : "false",
                s->named ? "true" : "false", s->unused ? "true" : "false");
        if (s->initial == SIM_SEQ_X) fputs(", \"initial\": \"X\"", out);
        else if (s->initial) fputs(", \"initial\": 1", out);
        if (s->dual) fputs(", \"dual_edge\": true", out);
        if (s->drain) fputs(", \"open_drain\": true", out);
        if (s->termination) fprintf(out, ", \"termination\": %u", s->termination);
        if (s->slow) fputs(", \"slew\": \"slow\"", out);
        fputc('}', out);
    }
    fputs("\n  ],\n  \"equations\": [", out);
    int first = 1;
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *eq = &e->equations[i];
        if (hidden(e, eq)) continue;
        fprintf(out, "%s\n    {\"signal\": ", first ? "" : ",");
        first = 0;
        json_string(out, e->signals[eq->signal].name);
        fputs(", \"ext\": ", out);
        json_string(out, eq->ext);
        fprintf(out, ", \"negated\": %s, \"xor\": %s, \"truncated\": %s",
                eq->negated ? "true" : "false", eq->ngroups == 2 ? "true" : "false",
                eq->truncated ? "true" : "false");
        if (eq->clock >= 0 && !has_control(e, eq->signal)) {
            fputs(", \"clock\": ", out);
            json_string(out, e->signals[eq->clock].name);
            fprintf(out, ", \"clock_falling\": %s", eq->clock_falling ? "true" : "false");
        }
        if (eq->comment[0]) {
            fputs(", \"comment\": ", out);
            json_string(out, eq->comment);
        }
        fputs(", \"groups\": [", out);
        for (int g = 0; g < eq->ngroups; g++) {
            if (g) fputs(", ", out);
            json_sum(out, e, &eq->group[g]);
        }
        fputs("]}", out);
    }
    fputs("\n  ],\n  \"note\": ", out);
    json_string(out, e->note);
    if (e->property[0]) {
        fputs(",\n  \"property\": ", out);
        json_string(out, e->property);
    }
    fputs("\n}\n", out);
}

int sim_equations_print(FILE *out, const sim_equations_t *e, int format)
{
    return print_labeled_equations(out, e, format, NULL);
}

int print_labeled_equations(FILE *out, const sim_equations_t *e, int format,
                            const eq_metadata_t *meta)
{
    eq_label_t *labels = meta ? meta->labels : NULL;
    if (format == SIM_EQ_JSON) {
        print_json(out, e, meta);
        return !ferror(out);
    }
    const char *partno = "00";
    if (format == SIM_EQ_PLD && meta && meta->signature[0]) {
        if (meta->printable) partno = meta->partno;
        else {
            partno = "";
            fprintf(out, "/* Binary signature @ues %s cannot be encoded by PartNo. */\n", meta->signature);
        }
    }
    for (unsigned i = 0; labels && i < e->nsignals; i++) {
        const sim_eq_signal_t *s = &e->signals[i];
        if (!labels[i][0] || s->ext[0]) continue;
        fprintf(out, "/* Pin %u %s label ", s->pin, s->name);
        for (const unsigned char *c = (unsigned char *)labels[i]; *c; c++) {
            if (*c < 33 || *c > 126 || *c == '*' || *c == '%') fprintf(out, "%%%02X", *c);
            else fputc(*c, out);
        }
        fputs(" */\n", out);
    }
    if (format == SIM_EQ_PLD) {
        fprintf(out, "Name     %s;\nPartNo   %s;\nDate     00/00/00;\nRevision 01;\n"
                     "Designer jedsim;\nCompany  FuseCraft;\nAssembly None;\nLocation None;\n"
                     "Device   %s;\n\n/* The logic of the fuse map, read back by jedsim --equations",
                e->name, partno, e->device);
        if (e->note[0]) {
            fputs(".\n   ", out);
            print_comment_text(out, e->note);
        }
        fputs(" */\n\n", out);
        if (!print_declarations(out, e, format, meta ? meta->virtual_pins : NULL)) return 0;
        if (e->property[0]) fprintf(out, "\nPROPERTY %s;\n", e->property);
        fputc('\n', out);
    } else {
        fprintf(out, "Device   %s\n\n  Pin  Name              Role\n", e->device);
        if (!print_declarations(out, e, format, NULL)) return 0;
        if (e->note[0]) fprintf(out, "\nNote: %s\n", e->note);
        fputs("\n===============================================================================\n"
              "                            Expanded Product Terms\n"
              "===============================================================================\n\n",
              out);
    }
    int first = 1;
    for (unsigned i = 0; i < e->nequations; i++) {
        if (hidden(e, &e->equations[i])) continue;
        if (!first) fputc('\n', out);
        first = 0;
        print_equation(out, e, &e->equations[i], format);
    }
    return !ferror(out);
}

/* -------------------------------------------------------------------------
 * The walker over the frames csim -f evaluates (core.c eval_rows and
 * combine_rows, eval.c drive_output and register_input).
 * ------------------------------------------------------------------------- */

/* Extensions whose value reaches the pin through the polarity of the
 * cell; the controls are read as they are (async_controls, clock_edge,
 * enabled_register_value). The enable follows its node's polarity. */
static int follows_polarity(const char *ext)
{
    return is_main(ext) || !strcmp(ext, "oe");
}

static int storage_ext(const char *ext)
{
    return !strcmp(ext, "d") || !strcmp(ext, "t") || !strcmp(ext, "dq");
}

/* The array reads a fed-back output inverted when its cell says so. */
static int feedback_inverted(int sym)
{
    for (int n = 2; n < g_nsyms; n++) {
        const cell_t *c = &g_cells[n];
        if (!c->is_node || g_feedback_sym[n] != sym) continue;
        if (c->node_type == 0x26 && dev_header()[0x30] == 1) return 0;
        return c->true_fb != 1;
    }
    return 0;
}

typedef struct {
    sim_equations_t *e;
    int *signal;               /* per symbol, -1 until made */
    int npins;
} walk_t;

static void lower_copy(char *out, size_t size, const char *in)
{
    size_t i = 0;
    for (; in[i] && i + 1 < size; i++) out[i] = (char)tolower((unsigned char)in[i]);
    out[i] = '\0';
}

static int pin_low(unsigned pin, int *named)
{
    int low = 0;
    *named = jedec_pin_name(pin, &low) != NULL;
    return *named && low;
}

/* The signal of a symbol as an array input, or with ext "" as the pin of
 * an equation. */
static unsigned symbol_signal(walk_t *w, int sym, int base)
{
    const sym_t *s = &g_syms[sym];
    char ext[16];
    int named;
    int low = pin_low(s->pin, &named);
    if (base) ext[0] = '\0';
    else lower_copy(ext, sizeof(ext), s->type);
    /* The nodes of a lowered PLS sequencer are gates of the decoder, not
     * nodes of the device: a .pld writes them as intermediate variables. */
    int role = s->pin <= (unsigned)w->npins ? SIM_EQ_INPUT :
               jedec_lowered_jk() ? SIM_EQ_INTERMEDIATE : SIM_EQ_NODE;
    if (!base && w->signal[sym] >= 0) return (unsigned)w->signal[sym];
    unsigned i = eq_signal(w->e, s->name, ext, s->pin, role, low, named);
    if (ext[0]) eq_signal(w->e, s->name, "", s->pin, role, low, named);
    if (!base) w->signal[sym] = (int)i;
    return i;
}

static int row_count_outputs(const uint16_t *plane0)
{
    int n = 0;
    for (int i = 0; i < g_nsyms && n < 2; i++) n += bit_test(plane0 + 1, i);
    return n;
}

static void walk_symbol(walk_t *w, int sym, const term_entry_t *t)
{
    const sym_t *s = &g_syms[sym];
    char ext[16];
    lower_copy(ext, sizeof(ext), s->type);
    unsigned base = symbol_signal(w, sym, 1);
    sim_eq_equation_t *eq = eq_equation(w->e, base, ext);
    int named;
    int low = pin_low(s->pin, &named);
    if (follows_polarity(ext)) eq->negated = g_cells[sym].true_out == 0;
    if (is_main(ext)) eq->negated ^= (unsigned char)low;
    if (storage_ext(ext)) {
        int clock = jedec_clock_symbol(sym);
        if (clock >= 2) eq->clock = (int)symbol_signal(w, clock, 0);
    }
    if (jedec_lowered_jk() && !strcmp(ext, "d"))
        snprintf(eq->comment, sizeof(eq->comment), "JK flip-flop as D = J & !Q # !K & Q");
    const uint16_t *plane0 = t->frame->rows;
    int group = 0;
    sim_eq_literal_t *literals = malloc((size_t)g_nsyms * sizeof(*literals));
    if (!literals) fatal_error(ERR_OUT_OF_MEMORY, "equations");
    for (int r = 0; r < t->nrows; r++, plane0 += g_row_words) {
        const uint16_t *plane1 = plane0 + g_plane_words, *plane2 = plane1 + g_plane_words;
        if (!bit_test(plane0 + 1, sym)) continue;
        int shared = row_count_outputs(plane0) > 1;
        int c0 = bit_test(plane1 + 1, 0), c1 = bit_test(plane1 + 1, 1);
        if (c0 || c1) {
            /* A constant symbol decides the row (eval_rows). */
            if ((c0 && !bit_test(plane2 + 1, 0)) || (c1 && bit_test(plane2 + 1, 1)))
                eq_add_term(w->e, eq, group, NULL, 0, shared);
        } else {
            unsigned n = 0;
            for (int i = 2; i < g_nsyms; i++) {
                if (!bit_test(plane1 + 1, i)) continue;
                unsigned signal = symbol_signal(w, i, 0);
                int high = bit_test(plane2 + 1, i) ^ feedback_inverted(i);
                literals[n].signal = signal;
                literals[n].negated = (unsigned char)(!high ^ w->e->signals[signal].low);
                n++;
            }
            eq_add_term(w->e, eq, group, literals, n, shared);
        }
        if ((plane1[0] & 2) && group == 0) {
            group = 1;
            eq->ngroups = 2;
        }
    }
    free(literals);
}

void equations_legacy(sim_equations_t *e)
{
    sim_truth_t pins;
    memset(&pins, 0, sizeof(pins));
    jedec_truth_pins(&pins);
    e->npins = pins.npins;
    snprintf(e->device, sizeof(e->device), "%s", g_device_name);
    walk_t w;
    w.e = e;
    w.npins = (int)pins.npins;
    w.signal = alloc_tracked((size_t)g_nsyms * sizeof(int), "equations");
    for (int i = 0; i < g_nsyms; i++) w.signal[i] = -1;
    for (int sym = 2; sym < g_nsyms; sym++) {
        for (int a = 0; a < g_nterms; a++) {
            const term_entry_t *t = &g_terms[a];
            if (!t->frame) continue;
            const uint16_t *plane0 = t->frame->rows;
            int drives = 0;
            for (int r = 0; r < t->nrows && !drives; r++, plane0 += g_row_words)
                drives = bit_test(plane0 + 1, sym);
            if (!drives) continue;
            walk_symbol(&w, sym, t);
            break;
        }
    }
    /* Roles of the pins from their equations. */
    for (unsigned i = 0; i < e->nequations; i++) {
        sim_eq_equation_t *eq = &e->equations[i];
        sim_eq_signal_t *s = &e->signals[eq->signal];
        if (s->role == SIM_EQ_NODE || s->role == SIM_EQ_INTERMEDIATE) continue;
        if (!strcmp(eq->ext, "")) s->role = SIM_EQ_OUTPUT;
        else if (is_main(eq->ext)) s->role = SIM_EQ_REGISTERED;
    }
    for (unsigned i = 0; i < e->nsignals; i++) {
        sim_eq_signal_t *s = &e->signals[i];
        if (!s->ext[0]) continue;
        for (unsigned j = 0; j < e->nsignals; j++)
            if (!e->signals[j].ext[0] && !strcmp(e->signals[j].name, s->name))
                s->role = e->signals[j].role;
    }
}
