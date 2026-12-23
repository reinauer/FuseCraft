/* SPDX-License-Identifier: BSD-2-Clause
 * Adapt the GAL6001 and MAPL matrices to FuseCraft's equation builders.
 * The input has already been checked and unpacked by the common reader.
 */
#include "model.h"
#include "gal.h"
#include "mapl.h"
#include "../equations.h"

static unsigned signal_at(sim_equations_t *e, unsigned pin, int role)
{
    char name[20];
    snprintf(name, sizeof(name), "%c%u", pin > e->npins ? 'N' : 'P', pin);
    return eq_signal(e, name, "", pin, pin > e->npins ? SIM_EQ_NODE : role, 0, 0);
}

static void products(sim_equations_t *e, const struct design *d, const unsigned *source,
                     const struct equation *a, sim_eq_equation_t *q)
{
    for (int i = 0; i < a->sum.count; i++) {
        const struct sum_entry *entry = sum_entry(d, &a->sum, i);
        const struct term *term = &d->term[entry->term];
        sim_eq_literal_t literals[MAX_TERM_LITERALS + 4];
        unsigned n = 0;
        for (int j = 0; j < term->count; j++) {
            struct literal v = term->lit[j];
            literals[n++] = (sim_eq_literal_t){source[v.pin], v.negated};
        }
        if (a->gate.pin)
            literals[n++] = (sim_eq_literal_t){source[a->gate.pin], a->gate.negated};
        if (entry->page >= 0)
            for (int k = 0; k < 3; k++)
                literals[n++] = (sim_eq_literal_t){source[d->page_pin[k]], !(entry->page & (1 << k))};
        eq_add_term(e, q, 0, literals, n, 0);
    }
}

static unsigned intermediate(sim_equations_t *e, const char *prefix, int pin)
{
    char name[32];
    snprintf(name, sizeof(name), "%s%d", prefix, pin);
    return eq_signal(e, name, "", 0, SIM_EQ_INTERMEDIATE, 0, 0);
}

static void translate(sim_equations_t *e, const struct design *d)
{
    static const char *const ext[] = {
        [EQ_COMBINATORIAL] = "", [EQ_REGISTERED] = "d", [EQ_J] = "j", [EQ_K] = "k",
        [EQ_CLOCK] = "ck", [EQ_CLOCK_ENABLE] = "ce", [EQ_RESET] = "ar",
        [EQ_PRESET] = "ap", [EQ_SYNC_PRESET] = "sp", [EQ_OUTPUT_ENABLE] = "oe"
    };
    int mapl = d->family == FAMILY_MAPL;
    int clock = mapl ? 1 : d->package_pins == 28 ? 16 : 13;
    int iclk = d->package_pins == 28 ? 2 : 1;
    int role[MAX_PINS] = {0}, local_clock[MAX_PINS] = {0};
    unsigned target[MAX_PINS] = {0}, source[MAX_PINS] = {0};
    e->npins = d->package_pins;
    for (int i = 0; i < d->neq; i++) {
        const struct equation *a = &d->eq[i];
        if (a->kind == EQ_COMBINATORIAL) role[a->pin] = SIM_EQ_OUTPUT;
        if (a->kind == EQ_REGISTERED || a->kind == EQ_J || a->kind == EQ_K) role[a->pin] = SIM_EQ_REGISTERED;
        if (a->kind == EQ_CLOCK) local_clock[a->pin] = 1;
    }
    for (int p = 1; p <= d->npins; p++)
        target[p] = source[p] = signal_at(e, p, role[p]);

    /* Separate pad input storage from the output feedback plane. */
    for (int i = 0; i < d->ninputs; i++) {
        const struct input_group *in = &d->input[i];
        for (int j = 0; j < in->count; j++) {
            int p = in->pin[j];
            unsigned pad = target[p];
            if (role[p]) {
                char name[24];
                snprintf(name, sizeof(name), "P%d", p);
                pad = eq_signal(e, name, "io", p, SIM_EQ_INPUT, 0, 0);
            }
            source[p] = intermediate(e, "input", p);
            sim_eq_equation_t *q = eq_equation(e, source[p], in->latched ? "l" : "d");
            sim_eq_literal_t literal = {pad, 0};
            eq_add_term(e, q, 0, &literal, 1, 0);
            q->clock = (int)target[iclk];
        }
    }
    if (!mapl) {
        int offset = d->package_pins - 24;
        for (int i = 0; i < 10; i++) {
            int p = offset ? dip24_to_plcc28_pin(14 + i) : 14 + i;
            if (!role[p]) continue;
            source[33 + offset + i] = target[p];
            if (source[p] == target[p]) {
                char name[24];
                snprintf(name, sizeof(name), "P%d", p);
                source[p] = eq_signal(e, name, "io", p, SIM_EQ_INPUT, 0, 0);
            }
        }
    }
    unsigned j_input[MAX_PINS] = {0}, k_input[MAX_PINS] = {0};
    for (int i = 0; i < d->neq; i++) {
        const struct equation *a = &d->eq[i];
        if (a->kind == EQ_BREAK) continue;
        for (int p = 1; p <= d->npins; p++) {
            if (a->pin ? p != a->pin : role[p] != SIM_EQ_REGISTERED) continue;
            if (a->kind == EQ_J || a->kind == EQ_K) {
                unsigned v = intermediate(e, a->kind == EQ_J ? "J" : "K", p);
                if (a->kind == EQ_J) j_input[p] = v;
                else k_input[p] = v;
                sim_eq_equation_t *q = eq_equation(e, v, "");
                q->negated = a->negated;
                products(e, d, source, a, q);
                continue;
            }
            sim_eq_equation_t *q = eq_equation(e, target[p], ext[a->kind]);
            q->negated = a->negated;
            if ((a->kind == EQ_REGISTERED || a->kind == EQ_J) && !local_clock[p])
                q->clock = (int)target[clock];
            products(e, d, source, a, q);
        }
    }
    /* J and K are independent sums. The equivalent D function is
     * J & !Q # !K & Q, with the same clock, reset and pad enable. */
    for (int p = 1; p <= d->npins; p++) {
        if (!j_input[p] && !k_input[p]) continue;
        sim_eq_equation_t *q = eq_equation(e, target[p], "d");
        q->clock = (int)target[clock];
        sim_eq_literal_t set[] = {{target[p], 1}, {j_input[p], 0}};
        sim_eq_literal_t keep[] = {{target[p], 0}, {k_input[p], 1}};
        if (j_input[p]) eq_add_term(e, q, 0, set, 2, 0);
        eq_add_term(e, q, 0, keep, k_input[p] ? 2 : 1, 0);
    }
}

/* The package pins and fuse count of each part, generated by
 * tools/pld_geometry.py from the library entry. */
#include "pld_geometry.h"

static const struct {
    const char *entry, *part, *key;
} models[] = {
    {"g6001", "GAL6001", "6001"}, {"g6001lcc", "GAL6001V", "6001V"},
    {"mapl128", "MAPL128", "MAPL128"}, {"mapl144", "MAPL144", "MAPL144"}
};

static const struct geometry *model_geometry(unsigned i)
{
    for (unsigned k = 0; k < sizeof(geometries) / sizeof(*geometries); k++)
        if (!strcmp(geometries[k].name, models[i].key)) return &geometries[k];
    return NULL;
}

void pld_devices(FILE *out)
{
    for (unsigned i = 0; i < sizeof(models) / sizeof(*models); i++)
        fprintf(out, "%s\t%u\t%u\tdecode,step,export\n",
                models[i].entry, model_geometry(i)->pins, model_geometry(i)->fuses);
}

int pld_equations(sim_equations_t *e, const char *device, unsigned pins,
                  const unsigned char *fuses, unsigned count)
{
    for (unsigned i = 0; i < sizeof(models) / sizeof(*models); i++) {
        if (strcasecmp(device, models[i].entry)) continue;
        const struct geometry *g = model_geometry(i);
        if ((pins && pins != g->pins) || count != g->fuses) return -1;
        static const label_t labels[MAX_PINS] = {{0}};
        struct conversion c = {stderr, models[i].part, fuses, count, labels};
        struct design d;
        if (!(mapl_supports_device(c.device) ? mapl_decode(&c, &d) : gal_decode(&c, &d)) || d.overflow)
            return -1;
        snprintf(e->device, sizeof(e->device), "%s", models[i].entry);
        translate(e, &d);
        return 1;
    }
    return 0;
}
