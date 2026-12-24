/* SPDX-License-Identifier: BSD-2-Clause */
/* Keep generated cell semantics local while restoring unrelated models. */
#include "platform.h"
#include "sim_seq.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *name;
    unsigned data, output, clock, common, mask, reset, latch, low_mask;
} profile_t;
static const profile_t profiles[] = {
    {"p1016lm4", 2, 20, 16, 13, 0, 1, 1, 0},
    {"p1016rd8", 2, 21, 16, 0, 13, 1, 0, 1},
    {"p1020g8", 2, 4, 1, 0, 0, 0, 1, 0},
    {"g16v8hms", 2, 23, 1, 0, 10, 0, 0, 0},
    {"g22v10", 2, 23, 0, 0, 3, 0, 0, 0},
    {"p1016rm4", 2, 20, 16, 13, 0, 1, 0, 0}
};
typedef struct {
    sim_seq_model_t *model;
    unsigned char *state, *next, *saved;
    size_t size;
} fixture_t;

static void step(fixture_t *f, unsigned which, unsigned data,
                 unsigned event, unsigned masked, unsigned reset,
                 int expected)
{
    const profile_t *p = &profiles[which];
    unsigned char in[SIM_TRUTH_PINS] = {0}, out[SIM_TRUTH_PINS];
    char error[256];
    in[p->data] = (unsigned char)data;
    if (p->clock) in[p->clock] = (unsigned char)(p->latch ? !event : event == 1);
    if (p->common)
        in[p->common] = (unsigned char)(p->latch ? !event : event == 2);
    if (p->mask) in[p->mask] = (unsigned char)masked;
    if (p->reset) in[p->reset] = (unsigned char)reset;
    if (which == 3) in[4] = 1; /* transparent HD input latch */
    if (!sim_seq_step(f->model, f->state, in, f->next, out, error, sizeof(error))) {
        fprintf(stderr, "%s transition: %s\n", p->name, error);
        exit(1);
    }
    if (expected >= 0 && out[p->output] != (unsigned char)expected) {
        fprintf(stderr, "%s P%u expected %c, got %c\n", p->name,
                p->output, expected, out[p->output]);
        exit(1);
    }
    memcpy(f->state, f->next, f->size);
}

int main(int argc, char **argv)
{
    if (argc != 8) return 2;
    fusecraft_init_file_mode();
    for (unsigned reverse = 0; reverse < 2; reverse++) {
        fixture_t f[6] = {0};
        for (unsigned j = 0; j < 6; j++) {
            unsigned i = reverse ? 5 - j : j;
            char error[256];
            if (!sim_jed_seq_load(argv[i + 2], argv[1], profiles[i].name,
                                  &f[i].model, error, sizeof(error))) {
                fprintf(stderr, "%s load: %s\n", profiles[i].name, error);
                return 1;
            }
            f[i].size = sim_seq_state_size(f[i].model);
            f[i].state = malloc(3 * f[i].size);
            if (!f[i].state) return 1;
            f[i].next = f[i].state + f[i].size;
            f[i].saved = f[i].next + f[i].size;
            sim_seq_initial(f[i].model, f[i].state);
            for (unsigned n = 0; n < sim_seq_storage_count(f[i].model); n++)
                if (!sim_seq_preload(f[i].model, f[i].state, n, (i + reverse) & 1)) return 1;
        }
        for (unsigned i = 0; i < 6; i++) step(&f[i], i, (i + reverse) & 1, 0, 0, 0, -1);
        for (unsigned i = 0; i < 6; i++) {
            unsigned value = (i + reverse) & 1;
            step(&f[i], i, value, 1, 0, 0, '0' + (int)value);
            memcpy(f[i].saved, f[i].state, f[i].size);
        }
        for (unsigned i = 0; i < 6; i++) {
            unsigned value = (i + reverse) & 1;
            int expected = profiles[i].mask ? (profiles[i].low_mask ? '0' : 'Z') :
                           '0' + (int)(i == 4 ? !value : value);
            step(&f[i], i, !value, 0, 1, 0, expected);
        }
        for (unsigned i = 0; i < 6; i++) step(&f[i], i, !((i + reverse) & 1), 1, 0, 0, '0' + !((i + reverse) & 1));
        for (unsigned i = 0; i < 6; i++) {
            unsigned value = (i + reverse) & 1;
            memcpy(f[i].state, f[i].saved, f[i].size);
            step(&f[i], i, !value, 0, 0, 0, '0' + (int)(i == 4 ? !value : value));
            if (i == 5)
                step(&f[i], i, !value, 2, 0, 0, '0' + (int)!value);
            if (profiles[i].reset) step(&f[i], i, 1, 0, 0, 1, '0');
            sim_seq_free(f[i].model);
            free(f[i].state);
        }
    }
    return 0;
}
