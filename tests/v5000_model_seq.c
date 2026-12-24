/* SPDX-License-Identifier: BSD-2-Clause */
/* Replay snapshots after alternating regional and other-family models. */
#include "platform.h"
#include "sim_seq.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    sim_seq_model_t *model;
    unsigned char *state, *next, *saved;
    size_t size;
    unsigned pin, clock, data, inverted, q;
} fixture_t;

static void step(fixture_t *f, unsigned a, unsigned clock)
{
    unsigned char inputs[SIM_TRUTH_PINS] = {0}, outputs[SIM_TRUTH_PINS];
    char error[256];
    inputs[f->clock] = (unsigned char)clock;
    inputs[f->data] = (unsigned char)a;
    if (!sim_seq_step(f->model, f->state, inputs, f->next, outputs, error, sizeof(error))) {
        fprintf(stderr, "P%u transition failed: %s\n", f->pin, error);
        exit(1);
    }
    unsigned char expected = (unsigned char)('0' + (f->q ^ f->inverted));
    if (outputs[f->pin] != expected) {
        fprintf(stderr, "P%u expected %c, got %c\n", f->pin, expected, outputs[f->pin]);
        exit(1);
    }
    memcpy(f->state, f->next, f->size);
}

int main(int argc, char **argv)
{
    fixture_t f[3] = {0};
    const unsigned pins[] = {4, 38, 12}, clocks[] = {2, 36, 1}, data[] = {1, 1, 2};
    char error[256];
    if (argc != 6) return 2;
    fusecraft_init_file_mode();
    for (unsigned k = 0; k < 3; k++) {
        unsigned i = atoi(argv[5]) ? 2-k : k;
        if (!sim_jed_seq_load(argv[i+2], argv[1], "", &f[i].model, error, sizeof(error))) {
            fprintf(stderr, "load failed: %s\n", error);
            return 1;
        }
        f[i].pin = pins[i]; f[i].clock = clocks[i]; f[i].data = data[i]; f[i].inverted = i == 2;
        unsigned cells = sim_seq_storage_count(f[i].model);
        if (cells != (i == 2 ? 8 : 1)) {
            fprintf(stderr, "model %u has %u storage cells\n", i, cells);
            return 1;
        }
        f[i].size = sim_seq_state_size(f[i].model);
        f[i].state = malloc(3*f[i].size);
        if (!f[i].state) return 1;
        f[i].next = f[i].state + f[i].size;
        f[i].saved = f[i].next + f[i].size;
        sim_seq_initial(f[i].model, f[i].state);
        for (unsigned n = 0; n < cells; n++)
            if (!sim_seq_preload(f[i].model, f[i].state, n, i % 2)) return 1;
        f[i].q = i % 2;
    }
    for (unsigned round = 0; round < 12; round++) {
        for (unsigned i = 0; i < 3; i++) {
            unsigned a = (i+round) % 2;
            step(&f[i], a, 0);
            f[i].q = a;
            step(&f[i], a, 1);
            memcpy(f[i].saved, f[i].state, f[i].size);
        }
        for (unsigned i = 0; i < 3; i++) {
            unsigned a = !f[i].q;
            step(&f[i], a, 0);
            f[i].q = a;
            step(&f[i], a, 1);
        }
        for (unsigned i = 0; i < 3; i++) {
            memcpy(f[i].state, f[i].saved, f[i].size);
            f[i].q = (i+round) % 2;
            step(&f[i], !f[i].q, 0);
        }
    }
    for (unsigned i = 0; i < 3; i++) {
        sim_seq_free(f[i].model);
        free(f[i].state);
    }
    puts("PASS: 180 mixed-model transitions with preload and snapshot replay");
    return 0;
}
