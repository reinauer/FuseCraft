/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Explore paired reachable states without matching internal registers.
 */
#include "jedcompare_seq.h"
#include "jedrace.h"
#include "sim_seq.h"

#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SEQ_MEMORY_LIMIT ((size_t)512 * 1024 * 1024)
#define NO_PARENT UINT32_MAX

typedef struct {
    uint32_t parent;
    uint32_t input;
    uint32_t root;
} seq_node_t;

typedef struct {
    unsigned char *states;
    seq_node_t *nodes;
    uint32_t *slots;             /* zero or a node index plus one */
    size_t state_size, stride, capacity, count, max_states;
    size_t nslots, byte_limit;
} seq_graph_t;

static unsigned pin_role(unsigned role)
{
    /* A register is an implementation choice behind an observable pin. */
    return role == SIM_PIN_REGISTER ? SIM_PIN_OUTPUT : role;
}

static int valid_pins(const sim_seq_view_t *pins, unsigned char *seen)
{
    if (!pins->npins || pins->ninputs > pins->npins || pins->noutputs > pins->npins)
        return 0;
    for (unsigned i = 0; i < pins->ninputs; i++) {
        unsigned p = pins->inputs[i];
        if (!p || p > pins->npins || seen[p] || pins->role[p] != SIM_PIN_INPUT)
            return 0;
        seen[p] = 1;
    }
    for (unsigned i = 0; i < pins->noutputs; i++) {
        unsigned p = pins->outputs[i];
        if (!p || p > pins->npins || seen[p] || pin_role(pins->role[p]) != SIM_PIN_OUTPUT)
            return 0;
        seen[p] = 1;
    }
    for (unsigned p = 1; p <= pins->npins; p++) {
        if (pins->role[p] > SIM_PIN_REGISTER ||
            (pin_role(pins->role[p]) == SIM_PIN_OUTPUT && !seen[p]))
            return 0;
    }
    return 1;
}

static int reserve_states(seq_graph_t *graph)
{
    /* Reserve the bounded arena once. Growing it with realloc could
     * retain old and new arenas together and exceed the buffer budget. */
    if (graph->states) return 0;
    size_t capacity = graph->max_states;
    size_t allowed = graph->byte_limit / graph->stride;
    if (capacity > graph->max_states) capacity = graph->max_states;
    if (capacity > allowed) capacity = allowed;
    if (capacity <= graph->count) return 0;
    unsigned char *states = malloc(capacity * graph->stride);
    if (!states) return 0;
    graph->states = states;
    graph->capacity = capacity;
    return 1;
}

static size_t state_slot(const seq_graph_t *graph, const unsigned char *state, int *found)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < graph->state_size; i++) {
        hash ^= state[i];
        hash *= UINT64_C(1099511628211);
    }
    size_t slot = (size_t)hash & (graph->nslots - 1);
    while (graph->slots[slot]) {
        size_t index = graph->slots[slot] - 1;
        if (!memcmp(graph->states + index * graph->stride, state, graph->state_size)) {
            *found = 1;
            return slot;
        }
        slot = (slot + 1) & (graph->nslots - 1);
    }
    *found = 0;
    return slot;
}

static void add_state(seq_graph_t *graph, size_t slot, const unsigned char *state,
                      uint32_t parent, uint32_t input)
{
    memcpy(graph->states + graph->count * graph->stride, state, graph->state_size);
    graph->nodes[graph->count].parent = parent;
    graph->nodes[graph->count].input = input;
    graph->nodes[graph->count].root = parent == NO_PARENT ? input : graph->nodes[parent].root;
    graph->slots[slot] = (uint32_t)++graph->count;
}

#define MAX_SEEDS 20
#define MAX_ASSIGNMENTS 256

typedef struct {
    unsigned storage;
    int seed;                  /* -1 for a constant */
    unsigned invert;           /* constant value or seed inversion */
    char name[32];
} preload_assignment_t;
typedef struct {
    char seeds[MAX_SEEDS][32];
    unsigned nseeds, count[2];
    preload_assignment_t assignments[2][MAX_ASSIGNMENTS];
} preload_t;

static int parse_preload(preload_t *preload, int side, const char *text,
                          sim_seq_model_t *model, char *error, size_t size)
{
    if (!text) return 1;
    if (!*text) goto invalid;
    while (*text) {
        const char *end = strchr(text, ',');
        size_t len = end ? (size_t)(end - text) : strlen(text);
        char item[96], name[32];
        if (!len || len >= sizeof(item)) goto invalid;
        memcpy(item, text, len);
        item[len] = 0;
        char *eq = strchr(item, '=');
        if (!eq || eq == item || !eq[1]) goto invalid;
        *eq++ = 0;
        unsigned index, n = sim_seq_storage_count(model);
        for (index = 0; index < n; index++) {
            unsigned char level;
            if (!sim_seq_storage(model, index, name, sizeof(name), &level)) goto invalid;
            if (!strcmp(name, item)) break;
        }
        if (index == n) {
            snprintf(error, size, "unknown storage '%s'; use --list-state", item);
            return 0;
        }
        for (unsigned i = 0; i < preload->count[side]; i++) {
            if (preload->assignments[side][i].storage == index) {
                snprintf(error, size, "duplicate preload for %s", item);
                return 0;
            }
        }
        if (preload->count[side] == MAX_ASSIGNMENTS) goto invalid;
        preload_assignment_t *a = &preload->assignments[side][preload->count[side]++];
        a->storage = index;
        snprintf(a->name, sizeof(a->name), "%s", name);
        a->seed = -1;
        a->invert = 0;
        if (!strcmp(eq, "0") || !strcmp(eq, "1")) a->invert = (unsigned)(*eq - '0');
        else {
            if (*eq == '!') { a->invert = 1; eq++; }
            if ((!isalpha((unsigned char)*eq) && *eq != '_') || strlen(eq) >= sizeof(preload->seeds[0])) goto invalid;
            for (const char *p = eq; *p; p++)
                if (!isalnum((unsigned char)*p) && *p != '_') goto invalid;
            unsigned seed;
            for (seed = 0; seed < preload->nseeds; seed++) if (!strcmp(eq, preload->seeds[seed])) break;
            if (seed == preload->nseeds) {
                if (seed == MAX_SEEDS) {
                    snprintf(error, size, "more than %u preload seed bits", MAX_SEEDS);
                    return 0;
                }
                strcpy(preload->seeds[preload->nseeds++], eq);
            }
            a->seed = (int)seed;
        }
        if (!end) break;
        text = end + 1;
        if (!*text) goto invalid;
    }
    return 1;
invalid:
    snprintf(error, size, "invalid preload map; expected STORAGE=0, STORAGE=1 or STORAGE=[!]seed (without spaces)");
    return 0;
}

static unsigned preload_value(const preload_assignment_t *a, uint32_t root)
{ return a->invert ^ (a->seed < 0 ? 0U : ((root >> a->seed) & 1U)); }

static void print_preload(const preload_t *preload, uint32_t root)
{
    if (preload->nseeds) {
        printf("Preload seeds:");
        for (unsigned s = 0; s < preload->nseeds; s++)
            printf(" %s=%u", preload->seeds[s], (root >> s) & 1U);
        putchar('\n');
    }
    for (unsigned side = 0; side < 2; side++) {
        if (!preload->count[side]) continue;
        printf("Initial %s:", side ? "right" : "left");
        for (unsigned i = 0; i < preload->count[side]; i++) {
            const preload_assignment_t *a = &preload->assignments[side][i];
            printf("%s%s=%u", i ? "," : " ", a->name, preload_value(a, root));
        }
        putchar('\n');
    }
}

int jedcompare_list_state(const char *path, const char *library, const char *device)
{
    sim_seq_model_t *model = NULL;
    char error[256], name[32];
    if (!sim_jed_seq_load_n(path, library, device, SIM_LOAD_LOOP_STATE, &model, error, sizeof(error))) {
        fprintf(stderr, "jedcompare: inconclusive: %s: %s\n", path, error);
        return 2;
    }
    sim_seq_view_t view;
    sim_seq_view(model, &view);
    printf("%s: %s raw storage (before output polarity and enable)\n", path, view.device);
    unsigned count = sim_seq_storage_count(model);
    for (unsigned i = 0; i < count; i++) {
        unsigned char powerup;
        if (!sim_seq_storage(model, i, name, sizeof(name), &powerup)) {
            sim_seq_free(model);
            return 2;
        }
        printf("%s=%c\n", name, powerup);
    }
    if (!count) puts("(no storage)");
    sim_seq_free(model);
    return 0;
}

/* ---------------------------------------------------------------------
 * Pin interfaces shared by exhaustive and sampled comparisons
 * --------------------------------------------------------------------- */

static int used_input(const sim_seq_view_t *pins, unsigned p)
{
    for (unsigned i = 0; i < pins->ninputs; i++)
        if (pins->inputs[i] == p) return 1;
    return 0;
}

static int compare_views(const sim_seq_view_t *a, const sim_seq_view_t *b,
                         const jed_ignore_t *ignore, int map_registers)
{
    static const char *const roles[] = {"unused/supply", "input", "output", "register"};
    if (a->npins != b->npins) {
        printf("Different pin interfaces: %u pins versus %u pins\n", a->npins, b->npins);
        return 1;
    }
    for (unsigned p = a->npins + 1; ignore && p <= ignore->highest; p++) {
        if (jed_ignored(ignore, p)) {
            fprintf(stderr, "jedcompare: --ignore-pins: %s has no pin P%u (%u pins)\n",
                    a->device, p, a->npins);
            return 2;
        }
    }
    for (unsigned p = 1; p <= a->npins; p++) {
        unsigned ra = map_registers ? pin_role(a->role[p]) : a->role[p];
        unsigned rb = map_registers ? pin_role(b->role[p]) : b->role[p];
        if (jed_ignored(ignore, p)) {
            /* An ignored pin is still driven where either map reads it. */
            int out_a = pin_role(a->role[p]) == SIM_PIN_OUTPUT;
            int out_b = pin_role(b->role[p]) == SIM_PIN_OUTPUT;
            if ((used_input(a, p) && out_b) || (used_input(b, p) && out_a)) {
                fprintf(stderr, "jedcompare: inconclusive: interface conflict: P%u is an input "
                        "of one map and an output of the other; it cannot be ignored\n", p);
                return 2;
            }
            continue;
        }
        /* An input that the other map leaves unused is an undriven pad
         * in both: it is driven for both, and the logic decides. */
        if ((ra == SIM_PIN_INPUT && rb == SIM_PIN_NONE) || (ra == SIM_PIN_NONE && rb == SIM_PIN_INPUT))
            continue;
        if (ra != rb) {
            printf("Different pin interfaces: P%u is %s versus %s\n", p,
                   roles[a->role[p]], roles[b->role[p]]);
            return 1;
        }
    }
    return 0;
}

static sim_seq_view_t table_view(const sim_truth_t *t)
{
    return (sim_seq_view_t){t->device, t->npins, t->ninputs, t->noutputs,
                            t->role, t->inputs, t->outputs};
}

int jedcompare_interface(const sim_truth_t *a, const sim_truth_t *b,
                         const jed_ignore_t *ignore, int map_registers)
{
    sim_seq_view_t left = table_view(a), right = table_view(b);
    return compare_views(&left, &right, ignore, map_registers);
}

void jedcompare_print_ignored(unsigned compared, const jed_ignore_t *ignore)
{
    if (!ignore || !ignore->count) return;
    printf("Outputs compared: %u (ignored:", compared);
    const char *separator = " ";
    for (unsigned p = 1; p <= ignore->highest; p++) {
        if (!jed_ignored(ignore, p)) continue;
        printf("%sP%u", separator, p);
        separator = ", ";
    }
    printf(")\n");
}

/* Two loaded models with a common interface. */
typedef struct {
    const char *const *paths;
    const char *library, *device;
    sim_seq_model_t *models[2];
    sim_seq_view_t pins[2];
    unsigned char *drive, *output[2];
    size_t sizes[2];
    unsigned *inputs, ninputs, noutputs;
    const jed_ignore_t *ignore;
    unsigned flags;
    int match_unknown;           /* an output unknown in both maps agrees */
    int loops;                   /* a map holds levels of combinational loops */
    unsigned char *status[2];
    preload_t preload;
} pair_t;

static int load_pair(pair_t *pair, const char *const paths[2], const char *library,
                     const char *device, const jed_ignore_t *ignore, int quiet)
{
    char error[256];
    pair->paths = paths;
    pair->library = library;
    pair->device = device;
    pair->ignore = ignore;
    pair->flags = ignore && ignore->count ? SIM_SEQ_ALLOW_UNKNOWN : 0;
    for (int i = 0; i < 2; i++) {
        error[0] = '\0';
        if (!sim_jed_seq_load_n(paths[i], library, device, SIM_LOAD_LOOP_STATE, &pair->models[i],
                                error, sizeof(error))) {
            fprintf(stderr, "jedcompare: inconclusive: %s: %s\n", paths[i], error);
            return 2;
        }
        sim_seq_view(pair->models[i], &pair->pins[i]);
        pair->sizes[i] = sim_seq_state_size(pair->models[i]);
        if (sim_seq_loop_count(pair->models[i])) pair->loops = 1;
        pair->output[i] = calloc((size_t)pair->pins[i].npins + 1, 1);
        pair->status[i] = calloc((size_t)pair->pins[i].npins + 1, 1);
        if (!pair->output[i] || !pair->status[i] || !valid_pins(&pair->pins[i], pair->output[i])) {
            fprintf(stderr, "jedcompare: inconclusive: invalid decoded pin interface: %s\n", paths[i]);
            return 2;
        }
        if (!quiet)
            printf("%s: %s, %u used inputs, %u outputs\n", paths[i], pair->pins[i].device,
                   pair->pins[i].ninputs, pair->pins[i].noutputs);
    }
    return -1;
}

/* After load_pair(): roles, the union of used inputs, compared outputs. */
static int pair_interface(pair_t *pair, int map_registers, int print_ignored)
{
    int result = compare_views(&pair->pins[0], &pair->pins[1], pair->ignore, map_registers);
    if (result) return result;
    /* The oscillator outputs are free inputs here; their divider is not. */
    sim_seq_oscillator_t osc[2];
    for (int i = 0; i < 2; i++) sim_seq_oscillator(pair->models[i], &osc[i]);
    if (osc[0].timerout && osc[1].timerout && osc[0].divider != osc[1].divider) {
        printf("Different oscillator timers: TIMER_DIV %lu versus %lu\n", osc[0].divider, osc[1].divider);
        return 1;
    }
    size_t count = (size_t)pair->pins[0].npins + 1;
    pair->inputs = calloc(count, sizeof(*pair->inputs));
    pair->drive = calloc(count, 1);
    if (!pair->inputs || !pair->drive) {
        fprintf(stderr, "jedcompare: cannot allocate pin vectors\n");
        return 2;
    }
    unsigned char *used = pair->drive;
    pair->noutputs = 0;
    for (unsigned p = 1; p <= pair->pins[0].npins; p++)
        if (pin_role(pair->pins[0].role[p]) == SIM_PIN_OUTPUT && !jed_ignored(pair->ignore, p))
            pair->noutputs++;
    for (int i = 0; i < 2; i++)
        for (unsigned j = 0; j < pair->pins[i].ninputs; j++) used[pair->pins[i].inputs[j]] = 1;
    pair->ninputs = 0;
    for (unsigned p = 1; p <= pair->pins[0].npins; p++)
        if (used[p]) pair->inputs[pair->ninputs++] = p;
    memset(used, 0, count);
    if (print_ignored) jedcompare_print_ignored(pair->noutputs, pair->ignore);
    return -1;
}

static int parse_pair_preload(pair_t *pair, const char *const text[2])
{
    char error[256];
    for (int i = 0; text && i < 2; i++) {
        if (!parse_preload(&pair->preload, i, text[i], pair->models[i], error, sizeof(error))) {
            fprintf(stderr, "jedcompare: inconclusive: %s: %s\n", pair->paths[i], error);
            return 0;
        }
    }
    return 1;
}

static int initial_pair(pair_t *pair, unsigned char *current, uint32_t root)
{
    for (int side = 0; side < 2; side++) {
        unsigned char *state = current + (side ? pair->sizes[0] : 0);
        sim_seq_initial(pair->models[side], state);
        for (unsigned i = 0; i < pair->preload.count[side]; i++) {
            const preload_assignment_t *a = &pair->preload.assignments[side][i];
            if (!sim_seq_preload(pair->models[side], state, a->storage, preload_value(a, root))) {
                fprintf(stderr, "jedcompare: inconclusive: cannot preload %s\n", a->name);
                return 0;
            }
        }
    }
    return 1;
}

/* 1 if a held level of a combinational loop is unknown in state. */
static int unknown_loops(const pair_t *pair, int side, const unsigned char *state)
{
    sim_seq_model_t *m = pair->models[side];
    unsigned n = sim_seq_storage_count(m), loops = sim_seq_loop_count(m);
    for (unsigned i = n - loops; i < n; i++)
        if (sim_seq_storage_value(m, state, i) == 'X') return 1;
    return 0;
}

/* One paired step. Returns -1 if both outputs agree on every compared
 * pin, 2 after a transition error or an indeterminate compared output,
 * or 1 with *pin, *left and *right describing a difference. With
 * match_unknown, an output that is unknown in both maps agrees, unless
 * it did not settle or is driven from outside. 3 with *pin: an output
 * is unknown in a state where a combinational loop of its map holds an
 * unknown level (from power-up); the step may still lead on. */
static int step_pair(pair_t *pair, const unsigned char *current, unsigned char *next,
                     const unsigned char *input, unsigned *pin, int *left, int *right)
{
    size_t count = (size_t)pair->pins[0].npins + 1;
    char error[256];
    for (int i = 0; i < 2; i++) {
        size_t offset = i ? pair->sizes[0] : 0;
        error[0] = '\0';
        memset(pair->output[i], 0, count);
        unsigned flags = pair->flags | (pair->loops ? SIM_SEQ_ALLOW_UNKNOWN : 0);
        if (!sim_seq_step_n(pair->models[i], current + offset, next + offset, input,
                             flags, pair->output[i], pair->status[i], count, error,
                             sizeof(error))) {
            fprintf(stderr, "jedcompare: inconclusive: transition of %s: %s\n", pair->paths[i], error);
            return 2;
        }
    }
    int unknown = 0;
    for (unsigned p = 1; p <= pair->pins[0].npins; p++) {
        if (pin_role(pair->pins[0].role[p]) != SIM_PIN_OUTPUT || jed_ignored(pair->ignore, p)) continue;
        int a = pair->output[0][p], b = pair->output[1][p];
        if (pair->match_unknown && a == 'X' && b == 'X' && !pair->status[0][p] && !pair->status[1][p])
            continue;
        if ((a != '0' && a != '1' && a != 'Z') || (b != '0' && b != '1' && b != 'Z')) {
            int side = (a != '0' && a != '1' && a != 'Z') ? 0 : 1;
            size_t offset = side ? pair->sizes[0] : 0;
            if (pair->loops && !(pair->flags & SIM_SEQ_ALLOW_UNKNOWN) &&
                (pair->status[side][p] & (SIM_SEQ_UNSTABLE | SIM_SEQ_CONFLICT))) {
                /* The model's own words: which loop did not settle. */
                error[0] = '\0';
                if (!sim_seq_step_n(pair->models[side], current + offset, next + offset, input,
                                    pair->flags, pair->output[side], pair->status[side], count,
                                    error, sizeof(error))) {
                    fprintf(stderr, "jedcompare: inconclusive: transition of %s: %s\n",
                            pair->paths[side], error);
                    return 2;
                }
            }
            if (pair->loops && !pair->status[side][p] &&
                unknown_loops(pair, side, current + offset)) {
                if (!unknown) *pin = p;
                unknown = 1;
                continue;
            }
            if (pair->status[side][p] & SIM_SEQ_UNSTABLE)
                fprintf(stderr, "jedcompare: inconclusive: P%u of %s did not settle\n", p,
                        pair->paths[side]);
            else
                fprintf(stderr, "jedcompare: inconclusive: indeterminate output at P%u\n", p);
            return 2;
        }
        if (a != b) {
            *pin = p;
            *left = a;
            *right = b;
            return 1;
        }
    }
    return unknown ? 3 : -1;
}

/* A difference at *pin after the input trace vectors[steps][ninputs]
 * (from the preload assignment root), found with each combinational loop
 * held at its cut nets: confirmed only if it holds for every order in
 * which the cells of a loop switch (jedrace_confirm). Returns 1 if it
 * does or no map has a loop (*pin, *left and *right as confirmed), else
 * 2 after reporting the race or the reason. */
static int confirm_difference(const pair_t *pair, uint32_t root, const unsigned char *vectors,
                              size_t steps, unsigned *pin, int *left, int *right)
{
    jedrace_level_t levels[2][MAX_ASSIGNMENTS];
    const jedrace_level_t *preload[2] = {levels[0], levels[1]};
    unsigned count[2];
    char error[512];
    for (int side = 0; side < 2; side++) {
        count[side] = pair->preload.count[side];
        for (unsigned i = 0; i < count[side]; i++) {
            const preload_assignment_t *a = &pair->preload.assignments[side][i];
            levels[side][i].name = a->name;
            levels[side][i].level = preload_value(a, root);
        }
    }
    int was_left = *left, was_right = *right;
    unsigned was = *pin;
    error[0] = '\0';
    int result = jedrace_confirm(pair->paths, pair->library, pair->device, pair->ignore, preload,
                                 count, pair->inputs, pair->ninputs, vectors, steps, pair->loops,
                                 pin, left, right, error, sizeof(error));
    if (result == 1 || result < 0) return 1;
    if (result == 0)
        fprintf(stderr, "jedcompare: inconclusive: race: P%u is %c versus %c with each "
                "combinational loop held at its cut nets, but not for every order in which the "
                "cells of a loop switch: %s\n", was, was_left, was_right, error);
    else
        fprintf(stderr, "jedcompare: inconclusive: P%u is %c versus %c with each combinational "
                "loop held at its cut nets; stepping it again with every cell of the loops as "
                "state failed: %s\n", was, was_left, was_right, error);
    return 2;
}

static void free_pair(pair_t *pair)
{
    free(pair->inputs);
    free(pair->drive);
    free(pair->output[0]);
    free(pair->output[1]);
    free(pair->status[0]);
    free(pair->status[1]);
    sim_seq_free(pair->models[0]);
    sim_seq_free(pair->models[1]);
}

/* ---------------------------------------------------------------------
 * Sampled sequences
 * --------------------------------------------------------------------- */

static uint64_t splitmix64(uint64_t *x)
{
    uint64_t z = (*x += UINT64_C(0x9E3779B97F4A7C15));
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    return z ^ (z >> 31);
}

/* Sequence k is independent of every other sequence and of how many
 * were run before it, so --sample-start replays it alone. */
static uint64_t sequence_seed(uint64_t seed, uint64_t k)
{
    uint64_t x = seed;
    x = splitmix64(&x) ^ k;
    return splitmix64(&x);
}

static unsigned below(uint64_t *rng, unsigned n)
{
    return (unsigned)(splitmix64(rng) % n);
}

/* A mix of uniform vectors, vectors biased to the density chosen for
 * the sequence, and corners: all zero, all one and one-hot. */
static void sample_vector(uint64_t *rng, unsigned density, unsigned char *bits, unsigned n)
{
    unsigned kind = below(rng, 16);
    if (n == 0) return;
    if (kind <= 1) {
        memset(bits, (int)kind, n);
    } else if (kind <= 3) {
        memset(bits, 0, n);
        bits[below(rng, n)] = 1;
    } else if (kind <= 8) {
        for (unsigned j = 0; j < n; j++) bits[j] = below(rng, 8) < density;
    } else {
        uint64_t word = 0;
        for (unsigned j = 0; j < n; j++) {
            if (j % 64 == 0) word = splitmix64(rng);
            bits[j] = (unsigned char)(word & 1);
            word >>= 1;
        }
    }
}

static void sample_trace(const pair_t *pair, const jed_sample_t *sample, uint64_t k,
                         const unsigned char *trace, size_t steps)
{
    printf("Sampled input trace: sequence %" PRIu64 " of seed %" PRIu64
           ", %zu steps (step 0 settles initial inputs)\n", k, sample->seed, steps);
    for (size_t i = 0; i < steps; i++) {
        printf("Step %zu:", i);
        for (unsigned j = 0; j < pair->ninputs; j++)
            printf(" P%u=%u", pair->inputs[j], trace[i * pair->ninputs + j]);
        if (!pair->ninputs) printf(" (none)");
        putchar('\n');
    }
    printf("Replay: --sample 1 --sample-start %" PRIu64 " --seed %" PRIu64
           " --sample-length %" PRIu64 "\n", k, sample->seed, sample->length);
}

static int sample_pair(pair_t *pair, const jed_sample_t *sample)
{
    size_t total = pair->sizes[0] + pair->sizes[1], stride = total ? total : 1;
    unsigned char *current = calloc(1, stride), *next = calloc(1, stride);
    size_t width = pair->ninputs ? pair->ninputs : 1;
    unsigned char *trace = sample->length > SEQ_MEMORY_LIMIT / width ? NULL :
                           malloc((size_t)sample->length * width);
    unsigned char *input = pair->drive;
    int result = 2;
    if (!current || !next || !trace) {
        fprintf(stderr, "jedcompare: inconclusive: cannot allocate sampled sequences\n");
        goto done;
    }
    printf("Sampling: %" PRIu64 " sequences x %" PRIu64 " steps, seed %" PRIu64
           ", first sequence %" PRIu64 "\n", sample->count, sample->length, sample->seed,
           sample->start);
    for (uint64_t n = 0; n < sample->count; n++) {
        uint64_t k = sample->start + n;
        uint64_t rng = sequence_seed(sample->seed, k);
        uint32_t root = (uint32_t)(splitmix64(&rng) & ((UINT64_C(1) << pair->preload.nseeds) - 1));
        unsigned density = 1 + below(&rng, 7);
        if (!initial_pair(pair, current, root)) goto done;
        for (size_t s = 0; s < sample->length; s++) {
            unsigned char *bits = trace + s * pair->ninputs;
            unsigned pin = 0;
            int left = 0, right = 0;
            sample_vector(&rng, density, bits, pair->ninputs);
            for (unsigned j = 0; j < pair->ninputs; j++) input[pair->inputs[j]] = bits[j];
            int step = step_pair(pair, current, next, input, &pin, &left, &right);
            if (step >= 0 && step != 3) {
                if (step == 1)
                    step = confirm_difference(pair, root, trace, s + 1, &pin, &left, &right);
                print_preload(&pair->preload, root);
                if (step == 1) printf("Not equivalent: P%u is %c versus %c\n", pin, left, right);
                sample_trace(pair, sample, k, trace, s + 1);
                result = step;
                goto done;
            }
            memcpy(current, next, total);
        }
    }
    printf("No difference in %" PRIu64 " sequences x %" PRIu64 " steps (seed %" PRIu64
           "). Not a proof.\n", sample->count, sample->length, sample->seed);
    result = JED_SAMPLED;
done:
    free(current);
    free(next);
    free(trace);
    return result;
}

/* Report a reached exploration limit: inconclusive, or the reason for
 * falling back to sampling. Returns nonzero if sampling should run. */
static int limit(const jed_sample_t *sample, const char *fmt, ...)
{
    va_list ap;
    int sampling = sample && sample->count;
    fprintf(stderr, sampling ? "jedcompare: exhaustive check incomplete: " :
                               "jedcompare: inconclusive: ");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    return sampling;
}

int jedcompare_sample_combinational(const char *const paths[2], const char *library,
                                    const char *device, const jed_ignore_t *ignore,
                                    const jed_sample_t *sample, int print_ignored)
{
    pair_t pair;
    char reason[160];
    memset(&pair, 0, sizeof(pair));
    int result = load_pair(&pair, paths, library, device, ignore, 1);
    if (result >= 0) goto done;
    for (int i = 0; i < 2; i++) {
        if (!sim_seq_combinational(pair.models[i], reason, sizeof(reason))) {
            fprintf(stderr, "jedcompare: inconclusive: %s: %s\n", paths[i], reason);
            result = 2;
            goto done;
        }
    }
    result = pair_interface(&pair, 0, print_ignored);
    if (result >= 0) goto done;
    result = sample_pair(&pair, sample);
done:
    free_pair(&pair);
    return result;
}

/* ---------------------------------------------------------------------
 * Input cubes: proofs beyond the input limit (--wide)
 *
 * A cube drives some inputs with X. The device models are monotone in
 * X: a known level that they compute with an input at X is the level
 * that every binary level of that input gives. So where both maps give
 * known compared outputs and a next state without an unknown level,
 * every binary assignment in the cube has that same result, and one
 * step stands for all of them. Otherwise the cube is split on one of its
 * X inputs, down to binary assignments, which are stepped exactly as the
 * exhaustive check steps them. The successors and the outputs compared
 * are those of the exhaustive check; only the number of steps differs.
 * --------------------------------------------------------------------- */

#define CUBE_X SIM_SEQ_X

typedef struct {
    pair_t *pair;
    unsigned char *mask;        /* the larger state size */
    unsigned char *status;      /* npins + 1 */
    unsigned char *stack;       /* (ninputs + 1) cubes of ninputs levels and a flag */
    unsigned char *spare;       /* next states of the split probes */
    unsigned char *result;      /* the three-valued next states */
    unsigned char *witness;     /* the binary assignment of a cube */
    uint64_t evaluations, max_evaluations;
    uint64_t cubes;             /* accepted cubes and binary leaves */
    int combinational;          /* report inputs as the truth-table check does */
    size_t *dead, ndead;        /* keeper bytes of driven pins, in the pair state */
    unsigned unknown_pin;       /* first output unknown from a loop's power-up level */
    size_t unknown_head;        /* its state and binary assignment */
    unsigned char *unknown_input;
} cubes_t;

static int init_cubes(cubes_t *cx, pair_t *pair, uint64_t max_evaluations)
{
    memset(cx, 0, sizeof(*cx));
    cx->pair = pair;
    cx->max_evaluations = max_evaluations;
    size_t larger = pair->sizes[0] > pair->sizes[1] ? pair->sizes[0] : pair->sizes[1];
    size_t width = pair->ninputs ? pair->ninputs : 1;
    cx->mask = malloc(larger ? larger : 1);
    cx->status = malloc((size_t)pair->pins[0].npins + 1);
    cx->stack = malloc((width + 1) * (width + 1));
    cx->spare = malloc(pair->sizes[0] + pair->sizes[1] + 1);
    cx->result = malloc(pair->sizes[0] + pair->sizes[1] + 1);
    cx->witness = malloc(width);
    cx->unknown_input = malloc(width);
    if (!cx->mask || !cx->status || !cx->stack || !cx->spare || !cx->result || !cx->witness ||
        !cx->unknown_input) {
        fprintf(stderr, "jedcompare: inconclusive: cannot allocate input cubes\n");
        return 0;
    }
    /* The keeper of a pin that the comparison always drives, or of a pin
     * that neither map uses, is never read: its level, the last one
     * driven or the unknown one of power-up, would only multiply the
     * states or keep them unknown. Those bytes are cleared. */
    cx->dead = malloc((pair->sizes[0] + pair->sizes[1] + 1) * sizeof(*cx->dead));
    unsigned *keeper = malloc((larger ? larger : 1) * sizeof(*keeper));
    if (!cx->dead || !keeper) {
        free(keeper);
        fprintf(stderr, "jedcompare: inconclusive: cannot allocate input cubes\n");
        return 0;
    }
    for (int i = 0; i < 2; i++) {
        if (sim_seq_state_keepers(pair->models[i], keeper) <= 0) continue;
        for (size_t b = 0; b < pair->sizes[i]; b++) {
            /* An input pin is driven if either map reads it, else read
             * by neither; only an output pin reads its keeper. */
            unsigned p = keeper[b];
            if (p && p <= pair->pins[0].npins &&
                pin_role(pair->pins[0].role[p]) != SIM_PIN_OUTPUT &&
                pin_role(pair->pins[1].role[p]) != SIM_PIN_OUTPUT)
                cx->dead[cx->ndead++] = (i ? pair->sizes[0] : 0) + b;
        }
    }
    free(keeper);
    for (int i = 0; i < 2; i++) {
        /* The initial state need not have known levels; a probe only
         * asks whether the backend can tell. */
        unsigned char *state = calloc(1, pair->sizes[i] + 1);
        int known = state != NULL;
        if (state) {
            sim_seq_initial(pair->models[i], state);
            known = sim_seq_unknown_state(pair->models[i], state, cx->mask) >= 0;
        }
        free(state);
        if (!known) {
            fprintf(stderr, "jedcompare: inconclusive: %s: the %s model cannot report "
                    "unknown levels for --wide\n", pair->paths[i], pair->pins[i].device);
            return 0;
        }
    }
    return 1;
}

static void clear_dead(const cubes_t *cx, unsigned char *state)
{
    for (size_t i = 0; i < cx->ndead; i++) state[cx->dead[i]] = 0;
}

static void free_cubes(cubes_t *cx)
{
    free(cx->dead);
    free(cx->mask);
    free(cx->status);
    free(cx->stack);
    free(cx->spare);
    free(cx->result);
    free(cx->witness);
    free(cx->unknown_input);
}

/* Step both maps with the cube's levels. Returns -1 if a step fails even
 * with unknown levels allowed, else the number of compared outputs with
 * an unknown level plus the number of unknown bytes of the next states.
 * *pin is a compared pin with known, different levels, or 0. */
static long eval_cube(cubes_t *cx, const unsigned char *current, unsigned char *next,
                      const unsigned char *cube, unsigned *pin, int *left, int *right)
{
    pair_t *pair = cx->pair;
    size_t count = (size_t)pair->pins[0].npins + 1;
    char error[256];
    long unknown = 0;
    *pin = 0;
    for (unsigned j = 0; j < pair->ninputs; j++) pair->drive[pair->inputs[j]] = cube[j];
    for (int i = 0; i < 2; i++) {
        size_t offset = i ? pair->sizes[0] : 0;
        memset(pair->output[i], 0, count);
        cx->evaluations++;
        if (!sim_seq_step_n(pair->models[i], current + offset, next + offset, pair->drive,
                            pair->flags | SIM_SEQ_ALLOW_UNKNOWN, pair->output[i], cx->status,
                            count, error, sizeof(error)))
            return -1;
    }
    clear_dead(cx, next);
    for (int i = 0; i < 2; i++) {
        int u = sim_seq_unknown_state(pair->models[i], next + (i ? pair->sizes[0] : 0), cx->mask);
        if (u < 0) return -1;
        unknown += u;
    }
    for (unsigned p = 1; p <= pair->pins[0].npins; p++) {
        if (pin_role(pair->pins[0].role[p]) != SIM_PIN_OUTPUT || jed_ignored(pair->ignore, p)) continue;
        int a = pair->output[0][p], b = pair->output[1][p];
        if ((a != '0' && a != '1' && a != 'Z') || (b != '0' && b != '1' && b != 'Z')) unknown++;
        else if (a != b && !*pin) {
            *pin = p;
            *left = a;
            *right = b;
        }
    }
    return unknown;
}

/* The X input to split a cube on: the one whose two levels leave the
 * fewest unknown levels, or one that shows a difference. */
static int split_input(cubes_t *cx, const unsigned char *current, unsigned char *cube)
{
    long best = -1;
    int choice = -1;
    for (unsigned j = 0; j < cx->pair->ninputs; j++) {
        if (cube[j] != CUBE_X) continue;
        long score = 0;
        int found = 0;
        for (unsigned char level = 0; level <= 1; level++) {
            unsigned pin;
            int left, right;
            cube[j] = level;
            long u = eval_cube(cx, current, cx->spare, cube, &pin, &left, &right);
            /* a failed step counts as worst */
            score += u < 0 ? LONG_MAX / 4 : u;
            found |= pin != 0;
        }
        cube[j] = CUBE_X;
        if (found) return (int)j;
        if (choice < 0 || score < best) {
            best = score;
            choice = (int)j;
        }
    }
    return choice;
}

/* ---------------------------------------------------------------------
 * Exhaustive reachable-state exploration
 * --------------------------------------------------------------------- */

static int input_trace(const pair_t *pair, const seq_graph_t *graph, size_t parent,
                       uint32_t input, const unsigned *pins, unsigned count,
                       unsigned output, int left, int right, const preload_t *preload)
{
    uint32_t root = graph->nodes[parent].root;
    size_t depth = 0;
    for (size_t n = parent; graph->nodes[n].parent != NO_PARENT; n = graph->nodes[n].parent)
        depth++;
    uint32_t *trace = malloc((depth + 1) * sizeof(*trace));
    if (!trace) {
        fprintf(stderr, "jedcompare: inconclusive: cannot allocate the input trace\n");
        return 2;
    }
    trace[depth] = input;
    /* the same chain again: it fills trace[depth - 1] down to trace[0] */
    size_t i = depth;
    for (size_t n = parent; i > 0; n = graph->nodes[n].parent)
        trace[--i] = graph->nodes[n].input;
    int result = 1;
    if (output) {
        unsigned char *vectors = malloc((depth + 1) * (count ? count : 1));
        if (!vectors) {
            free(trace);
            fprintf(stderr, "jedcompare: inconclusive: cannot allocate the input trace\n");
            return 2;
        }
        for (i = 0; i <= depth; i++)
            for (unsigned j = 0; j < count; j++)
                vectors[i * count + j] = (unsigned char)((trace[i] >> j) & 1);
        result = confirm_difference(pair, root, vectors, depth + 1, &output, &left, &right);
        free(vectors);
        if (result != 1) output = 0;
    }
    print_preload(preload, root);
    if (output) printf("Not equivalent: P%u is %c versus %c\n", output, left, right);
    printf("Shortest input trace: %zu steps (step 0 settles initial inputs)\n", depth + 1);
    for (i = 0; i <= depth; i++) {
        printf("Step %zu:", i);
        for (unsigned j = 0; j < count; j++)
            printf(" P%u=%u", pins[j], (unsigned)((trace[i] >> j) & 1));
        if (!count) printf(" (none)");
        putchar('\n');
    }
    free(trace);
    return result;
}

/* The input trace to a node and one more step; with input cubes each
 * node keeps the binary assignment that reached it after its state. */
static int cube_trace(const pair_t *pair, const seq_graph_t *graph, size_t parent,
                      const unsigned char *input, const unsigned *pins, unsigned count,
                      unsigned output, int left, int right, const preload_t *preload,
                      int combinational)
{
    if (combinational) {
        if (output) printf("Not equivalent: P%u is %c versus %c\n", output, left, right);
        printf("Inputs:");
        for (unsigned j = 0; j < count; j++) printf(" P%u=%u", pins[j], (unsigned)input[j]);
        if (!count) printf(" (none)");
        putchar('\n');
        return 1;
    }
    size_t depth = 0;
    for (size_t n = parent; graph->nodes[n].parent != NO_PARENT; n = graph->nodes[n].parent)
        depth++;
    size_t *chain = malloc((depth + 1) * sizeof(*chain));
    if (!chain) {
        fprintf(stderr, "jedcompare: inconclusive: cannot allocate the input trace\n");
        return 2;
    }
    size_t i = depth;
    for (size_t n = parent; i > 0; n = graph->nodes[n].parent) chain[--i] = n;
    int result = 1;
    if (output) {
        unsigned char *vectors = malloc((depth + 1) * (count ? count : 1));
        if (!vectors) {
            free(chain);
            fprintf(stderr, "jedcompare: inconclusive: cannot allocate the input trace\n");
            return 2;
        }
        for (i = 0; i <= depth; i++)
            memcpy(vectors + i * count, i < depth ?
                   graph->states + chain[i] * graph->stride + graph->state_size : input, count);
        result = confirm_difference(pair, graph->nodes[parent].root, vectors, depth + 1, &output,
                                    &left, &right);
        free(vectors);
        if (result != 1) output = 0;
    }
    print_preload(preload, graph->nodes[parent].root);
    if (output) printf("Not equivalent: P%u is %c versus %c\n", output, left, right);
    printf("Shortest input trace: %zu steps (step 0 settles initial inputs)\n", depth + 1);
    for (i = 0; i <= depth; i++) {
        const unsigned char *levels = i < depth ?
            graph->states + chain[i] * graph->stride + graph->state_size : input;
        printf("Step %zu:", i);
        for (unsigned j = 0; j < count; j++) printf(" P%u=%u", pins[j], (unsigned)levels[j]);
        if (!count) printf(" (none)");
        putchar('\n');
    }
    free(chain);
    return result;
}

enum { EXPLORE_ON = -1, EXPLORE_SAMPLE = -2, EXPLORE_MEMORY = -3 };

/* Every successor of node head, by input cubes. Returns EXPLORE_ON, an
 * exit status after its report, or EXPLORE_SAMPLE or EXPLORE_MEMORY at
 * a limit. */
static int cube_successors(cubes_t *cx, seq_graph_t *graph, size_t head,
                           const unsigned char *current, unsigned char *next,
                           uint64_t *transitions, uint64_t max_transitions,
                           const jed_sample_t *sample, int successors)
{
    pair_t *pair = cx->pair;
    unsigned n = pair->ninputs;
    /* A cube, then whether its binary assignment has been stepped. */
    size_t width = (n ? n : 1) + 1, top = 1, total = graph->state_size;
    unsigned char *stack = cx->stack, *witness = cx->witness;
    memset(stack, CUBE_X, width - 1);
    stack[width - 1] = 0;
    while (top) {
        unsigned char *cube = stack + --top * width;
        if (cx->evaluations >= cx->max_evaluations) {
            if (limit(sample, "limit of %" PRIu64 " three-valued steps reached with unexplored "
                      "input cubes (%zu state pairs found)\n", cx->max_evaluations / 2,
                      graph->count)) return EXPLORE_SAMPLE;
            return 2;
        }
        unsigned pin = 0, binary = 1;
        int left = 0, right = 0;
        long unknown = eval_cube(cx, current, next, cube, &pin, &left, &right);
        for (unsigned j = 0; j < n; j++) binary &= cube[j] != CUBE_X;
        for (unsigned j = 0; j < n; j++) witness[j] = cube[j] == CUBE_X ? 0 : cube[j];
        if (!binary && !pin && unknown) {
            /* Before the cube is split, its binary assignment: an unknown
             * output or a difference there ends the search without
             * splitting down to it. The half with the split input at 0
             * has the same assignment. */
            if (!cube[width - 1]) {
                for (unsigned j = 0; j < n; j++) pair->drive[pair->inputs[j]] = witness[j];
                int step = step_pair(pair, current, cx->spare, pair->drive, &pin, &left, &right);
                if (step == 1 || step == 2) {
                    if (step == 1)
                        return cube_trace(pair, graph, head, witness, pair->inputs, n, pin, left,
                                          right, &pair->preload, cx->combinational);
                    cube_trace(pair, graph, head, witness, pair->inputs, n, 0, 0, 0,
                               &pair->preload, cx->combinational);
                    return 2;
                }
            }
            int j = split_input(cx, current, cube);
            unsigned char *one = stack + (top + 1) * width;
            memcpy(one, cube, width);
            cube[j] = 0;
            cube[width - 1] = 1;
            one[j] = 1;
            one[width - 1] = 0;
            top += 2;
            continue;
        }
        /* One binary assignment stands for the cube; stepping it as the
         * exhaustive check does also confirms the three-valued step. */
        if (*transitions == max_transitions) {
            if (limit(sample, "transition limit of %" PRIu64
                      " reached with unexplored input cubes (%zu state pairs found)\n",
                      max_transitions, graph->count)) return EXPLORE_SAMPLE;
            return 2;
        }
        (*transitions)++;
        cx->cubes++;
        int differs = pin != 0;
        if (total) memcpy(cx->result, next, total);
        for (unsigned j = 0; j < n; j++) pair->drive[pair->inputs[j]] = witness[j];
        int step = step_pair(pair, current, next, pair->drive, &pin, &left, &right);
        clear_dead(cx, next);
        if (step == 2) {
            cube_trace(pair, graph, head, witness, pair->inputs, n, 0, 0, 0,
                       &pair->preload, cx->combinational);
            return 2;
        }
        if (step == 1)
            return cube_trace(pair, graph, head, witness, pair->inputs, n, pin, left, right,
                              &pair->preload, cx->combinational);
        if (step == 3 && !cx->unknown_pin) {
            /* As in the exhaustive check: noted, and the search goes on. */
            cx->unknown_pin = pin;
            cx->unknown_head = head;
            memcpy(cx->unknown_input, witness, n);
        }
        if (!binary && (differs || (total && memcmp(next, cx->result, total)))) {
            fprintf(stderr, "jedcompare: inconclusive: a three-valued step disagrees with "
                    "the binary step of its cube\n");
            cube_trace(pair, graph, head, witness, pair->inputs, n, 0, 0, 0,
                       &pair->preload, cx->combinational);
            return 2;
        }
        if (!successors) continue;
        int found;
        size_t slot = state_slot(graph, next, &found);
        if (found) continue;
        if (graph->count == graph->max_states) {
            if (limit(sample, "state limit of %zu reached with unexplored states\n",
                      graph->max_states)) return EXPLORE_SAMPLE;
            return 2;
        }
        if (graph->count == graph->capacity && !reserve_states(graph)) return EXPLORE_MEMORY;
        add_state(graph, slot, next, (uint32_t)head, 0);
        memcpy(graph->states + (graph->count - 1) * graph->stride + total, witness, n);
    }
    return EXPLORE_ON;
}

int jedcompare_sequential(const char *const paths[2], const char *library,
                          const char *device, unsigned max_inputs,
                          size_t max_states, uint64_t max_transitions,
                          const char *const preload_text[2], const jed_ignore_t *ignore,
                          const jed_sample_t *sample, int match_unknown, int wide)
{
    pair_t pair;
    cubes_t cubes;
    int by_cubes = 0;
    unsigned char *current = NULL, *next = NULL;
    size_t fixed_bytes;
    seq_graph_t graph = {0};
    uint64_t transitions = 0;
    uint32_t roots = 1;
    int result, sampling = 0, found;
    unsigned unknown_pin = 0;
    size_t unknown_head = 0;
    uint32_t unknown_row = 0;
    size_t slot;

    memset(&pair, 0, sizeof(pair));
    memset(&cubes, 0, sizeof(cubes));
    if (!max_states || max_states > JED_SEQ_MAX_STATES || !max_transitions ||
        max_transitions > JED_SEQ_MAX_TRANSITIONS || max_inputs > SIM_TRUTH_MAX_INPUTS) {
        fprintf(stderr, "jedcompare: inconclusive: invalid exploration limits\n");
        return 2;
    }
    result = load_pair(&pair, paths, library, device, ignore, 0);
    if (result >= 0) goto done;
    if (match_unknown) {
        pair.match_unknown = 1;
        pair.flags |= SIM_SEQ_ALLOW_UNKNOWN;
    }
    result = pair_interface(&pair, 1, 1);
    if (result >= 0) goto done;
    result = 2;
    unsigned char *input = pair.drive;
    unsigned ninputs = pair.ninputs;
    const unsigned *inputs = pair.inputs;
    if (ninputs > max_inputs && wide) {
        by_cubes = 1;
        if (!init_cubes(&cubes, &pair, JED_WIDE_EVALUATIONS)) goto done;
    } else if (ninputs > max_inputs) {
        sampling = limit(sample, "%u combined inputs exceed the limit of %u\n", ninputs, max_inputs);
        if (!sampling) goto done;
    }
    if (!parse_pair_preload(&pair, preload_text)) goto done;
    if (sampling) goto sample;
    roots = UINT32_C(1) << pair.preload.nseeds;
    if (roots > max_states || roots > max_transitions) {
        if (limit(sample, "%u preload assignments exceed exploration limits\n", roots)) goto sample;
        goto done;
    }
    if (pair.sizes[0] > SIZE_MAX - pair.sizes[1]) goto memory_limit;
    graph.state_size = pair.sizes[0] + pair.sizes[1];
    graph.stride = graph.state_size ? graph.state_size : 1;
    /* With input cubes, each node also keeps the assignment that reached it. */
    if (by_cubes) graph.stride = graph.state_size + (ninputs ? ninputs : 1);
    graph.max_states = max_states;
    graph.nslots = 1;
    while (graph.nslots < 2 * max_states) graph.nslots *= 2;
    /* The validated count limits keep these products small on 32-bit
     * hosts too. Reserve space for the longest counterexample as well. */
    fixed_bytes = max_states * sizeof(*graph.nodes) +
                  graph.nslots * sizeof(*graph.slots) + (max_states + 1) * sizeof(uint32_t);
    if (graph.stride > (SEQ_MEMORY_LIMIT - fixed_bytes) / 3) goto memory_limit;
    graph.byte_limit = SEQ_MEMORY_LIMIT - fixed_bytes - 2 * graph.stride;
    graph.nodes = calloc(max_states, sizeof(*graph.nodes));
    graph.slots = calloc(graph.nslots, sizeof(*graph.slots));
    current = calloc(1, graph.stride);
    next = calloc(1, graph.stride);
    if (!graph.nodes || !graph.slots || !current || !next || !reserve_states(&graph)) goto memory_limit;
    for (uint32_t root = 0; root < roots; root++) {
        if (!initial_pair(&pair, current, root)) goto done;
        if (by_cubes) clear_dead(&cubes, current);
        slot = state_slot(&graph, current, &found);
        if (found) continue;
        if (graph.count == graph.capacity) goto memory_limit;
        add_state(&graph, slot, current, NO_PARENT, root);
    }
    for (size_t head = 0; head < graph.count; head++) {
        /* Keep a stable parent snapshot for the outgoing edge loop. */
        memcpy(current, graph.states + head * graph.stride, graph.state_size);
        if (by_cubes) {
            int step = cube_successors(&cubes, &graph, head, current, next, &transitions,
                                       max_transitions, sample, 1);
            if (step == EXPLORE_SAMPLE) goto sample;
            if (step == EXPLORE_MEMORY) goto memory_limit;
            if (step >= 0) {
                result = step;
                goto done;
            }
            continue;
        }
        for (uint32_t row = 0; row < (UINT32_C(1) << ninputs); row++) {
            if (transitions == max_transitions) {
                if (limit(sample, "transition limit of %" PRIu64
                          " reached with unexplored transitions (%zu state pairs found)\n",
                          max_transitions, graph.count)) goto sample;
                goto done;
            }
            transitions++;
            for (unsigned j = 0; j < ninputs; j++) input[inputs[j]] = (unsigned char)((row >> j) & 1);
            unsigned pin = 0;
            int left = 0, right = 0;
            int step = step_pair(&pair, current, next, input, &pin, &left, &right);
            if (step == 2) {
                input_trace(&pair, &graph, head, row, inputs, ninputs, 0, 0, 0,
                            &pair.preload);
                goto done;
            }
            if (step == 3 && !unknown_pin) {
                /* Not comparable here, but the search goes on: a
                 * difference elsewhere is one for every power-up level. */
                unknown_pin = pin;
                unknown_head = head;
                unknown_row = row;
            }
            if (step == 1) {
                result = input_trace(&pair, &graph, head, row, inputs, ninputs, pin, left, right,
                                     &pair.preload);
                goto done;
            }
            slot = state_slot(&graph, next, &found);
            if (found) continue;
            if (graph.count == max_states) {
                if (limit(sample, "state limit of %zu reached with unexplored states\n",
                          max_states)) goto sample;
                goto done;
            }
            if (graph.count == graph.capacity && !reserve_states(&graph)) goto memory_limit;
            add_state(&graph, slot, next, (uint32_t)head, row);
        }
    }
    if (unknown_pin || cubes.unknown_pin) {
        fprintf(stderr, "jedcompare: inconclusive: P%u is indeterminate in a reachable state: it "
                "reads a combinational loop whose power-up level is unknown (%zu state pairs, "
                "no difference)\n", unknown_pin ? unknown_pin : cubes.unknown_pin, graph.count);
        if (by_cubes)
            cube_trace(&pair, &graph, cubes.unknown_head, cubes.unknown_input, inputs, ninputs,
                       0, 0, 0, &pair.preload, cubes.combinational);
        else
            input_trace(&pair, &graph, unknown_head, unknown_row, inputs, ninputs, 0, 0, 0,
                        &pair.preload);
        goto done;
    }
    if (by_cubes)
        printf("Equivalent: %zu reachable state pairs, %" PRIu64 " input cubes of %u inputs "
               "(%" PRIu64 " three-valued steps), %u outputs (including high impedance), "
               "%u initial assignments\n", graph.count, transitions, ninputs,
               cubes.evaluations / 2, pair.noutputs, roots);
    else
        printf("Equivalent: %zu reachable state pairs, %" PRIu64
               " transitions, %u outputs (including high impedance), %u initial assignments\n",
               graph.count, transitions, pair.noutputs, roots);
    result = 0;
    goto done;
memory_limit:
    if (!limit(sample, "cannot allocate states within the 512 MiB memory limit\n")) goto done;
sample:
    /* Release the exploration buffers before running the sequences. */
    free(graph.states);
    free(graph.nodes);
    free(graph.slots);
    memset(&graph, 0, sizeof(graph));
    result = sample_pair(&pair, sample);
done:
    free(graph.states);
    free(graph.nodes);
    free(graph.slots);
    free(current);
    free(next);
    free_cubes(&cubes);
    free_pair(&pair);
    return result;
}

int jedcompare_wide_combinational(const char *const paths[2], const char *library,
                                  const char *device, const jed_ignore_t *ignore,
                                  const jed_sample_t *sample, int print_ignored, int headers)
{
    pair_t pair;
    cubes_t cubes;
    seq_graph_t graph = {0};
    unsigned char *next = NULL;
    uint64_t transitions = 0;
    char reason[160];
    memset(&pair, 0, sizeof(pair));
    memset(&cubes, 0, sizeof(cubes));
    int result = load_pair(&pair, paths, library, device, ignore, !headers);
    if (result >= 0) goto done;
    result = 2;
    for (int i = 0; i < 2; i++) {
        if (!sim_seq_combinational(pair.models[i], reason, sizeof(reason))) {
            fprintf(stderr, "jedcompare: inconclusive: %s: %s\n", paths[i], reason);
            goto done;
        }
    }
    result = pair_interface(&pair, 0, print_ignored);
    if (result >= 0) goto done;
    result = 2;
    if (!init_cubes(&cubes, &pair, JED_WIDE_EVALUATIONS)) goto done;
    cubes.combinational = 1;
    /* One node, the initial state, from which every row starts afresh. */
    graph.state_size = pair.sizes[0] + pair.sizes[1];
    graph.stride = graph.state_size + (pair.ninputs ? pair.ninputs : 1);
    graph.max_states = graph.capacity = graph.count = 1;
    graph.states = calloc(1, graph.stride);
    graph.nodes = calloc(1, sizeof(*graph.nodes));
    next = calloc(1, graph.stride);
    if (!graph.states || !graph.nodes || !next) {
        fprintf(stderr, "jedcompare: inconclusive: cannot allocate input cubes\n");
        goto done;
    }
    graph.nodes[0].parent = NO_PARENT;
    if (!initial_pair(&pair, graph.states, 0)) goto done;
    clear_dead(&cubes, graph.states);
    result = cube_successors(&cubes, &graph, 0, graph.states, next, &transitions,
                             JED_SEQ_MAX_TRANSITIONS, sample, 0);
    if (result == EXPLORE_SAMPLE) {
        free_cubes(&cubes);
        memset(&cubes, 0, sizeof(cubes));
        result = sample_pair(&pair, sample);
    } else if (result == EXPLORE_ON) {
        printf("Equivalent: %" PRIu64 " input cubes of %u inputs (%" PRIu64 " three-valued "
               "steps), %u outputs (including high impedance)\n", transitions, pair.ninputs,
               cubes.evaluations / 2, pair.noutputs);
        result = 0;
    } else if (result < 0) {
        result = 2;
    }
done:
    free(graph.states);
    free(graph.nodes);
    free(next);
    free_cubes(&cubes);
    free_pair(&pair);
    return result;
}
