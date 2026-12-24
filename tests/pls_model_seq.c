/* SPDX-License-Identifier: BSD-2-Clause */
/* Alternate decoded families and replay independent sequential snapshots. */
#include "platform.h"
#include "sim_seq.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    sim_seq_model_t *model;
    unsigned char *state, *next, *saved;
    size_t size;
    unsigned pin, q;
} fixture_t;

static void step(fixture_t *f, unsigned a, unsigned clock,
                 unsigned preset, unsigned reset, unsigned enabled)
{
    unsigned char inputs[SIM_TRUTH_PINS] = {0}, outputs[SIM_TRUTH_PINS];
    char error[256];
    inputs[1] = (unsigned char)clock;
    inputs[2] = (unsigned char)a;
    inputs[3] = (unsigned char)preset;
    inputs[4] = (unsigned char)reset;
    inputs[11] = (unsigned char)!enabled;
    if (!sim_seq_step(f->model, f->state, inputs, f->next, outputs, error, sizeof(error))) {
        fprintf(stderr, "P%u transition failed: %s\n", f->pin, error);
        exit(1);
    }
    unsigned char expected = enabled ? (unsigned char)('0' + !f->q) : 'Z';
    if (outputs[f->pin] != expected) {
        fprintf(stderr, "P%u expected %c, got %c\n", f->pin, expected, outputs[f->pin]);
        exit(1);
    }
    memcpy(f->state, f->next, f->size);
}

int main(int argc, char **argv)
{
    fixture_t f[3] = {0};
    char error[256];
    if (argc != 5) return 2;
    fusecraft_init_file_mode();
    for (unsigned i = 0; i < 3; i++) {
        if (!sim_jed_seq_load(argv[i + 2], argv[1], "", &f[i].model, error, sizeof(error))) {
            fprintf(stderr, "load failed: %s\n", error);
            return 1;
        }
        f[i].pin = 14 - i;
        if (sim_seq_storage_count(f[i].model) != 4 + 2 * i) {
            fprintf(stderr, "model %u has %u storage cells\n", i, sim_seq_storage_count(f[i].model));
            return 1;
        }
        f[i].size = sim_seq_state_size(f[i].model);
        f[i].state = malloc(3 * f[i].size);
        if (!f[i].state) return 1;
        f[i].next = f[i].state + f[i].size;
        f[i].saved = f[i].next + f[i].size;
        sim_seq_initial(f[i].model, f[i].state);
        for (unsigned k = 0; k < sim_seq_storage_count(f[i].model); k++) {
            char name[64]; unsigned char powerup;
            if (!sim_seq_storage(f[i].model, k, name, sizeof(name), &powerup)) return 1;
            if (powerup != '0') {
                fprintf(stderr, "model %u storage %s starts at %c\n", i, name, powerup);
                return 1;
            }
            if (!sim_seq_preload(f[i].model, f[i].state, k, i % 2)) {
                fprintf(stderr, "model %u storage %s cannot preload\n", i, name);
                return 1;
            }
        }
        f[i].q = i % 2;
    }
    for (unsigned round = 0; round < 8; round++) {
        for (unsigned i = 0; i < 3; i++) {
            unsigned a = (i + round) % 2;
            step(&f[i], a, 0, 0, 0, 1);
            f[i].q = a;
            step(&f[i], a, 1, 0, 0, 1);
            memcpy(f[i].saved, f[i].state, f[i].size);
        }
        for (unsigned i = 0; i < 3; i++) {
            f[i].q = 1;
            step(&f[i], 0, 0, 1, 1, 1);
            f[i].q = 0;
            step(&f[i], 1, 0, 0, 1, 0);
        }
        for (unsigned i = 0; i < 3; i++) {
            memcpy(f[i].state, f[i].saved, f[i].size);
            f[i].q = (i + round) % 2;
            step(&f[i], !f[i].q, 0, 0, 0, 1);
        }
    }
    for (unsigned i = 0; i < 3; i++) {
        sim_seq_free(f[i].model);
        free(f[i].state);
    }
    puts("PASS: 120 mixed-family transitions with preload and snapshot replay");
    return 0;
}
