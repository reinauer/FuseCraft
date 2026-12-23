/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Test vectors for a recovered project: a CUPL .si file whose expected
 * output levels come from stepping the original fuse map with the
 * sequential model csim -f uses. csim -f then checks the rebuilt map
 * against them.
 */
#include "graph.h"
#include "sim_export.h"
#include "sim_seq.h"
#include "sim_equations.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const sim_eq_signal_t *pin_signal(const sim_equations_t *e, unsigned pin)
{
    for (unsigned i = 0; i < e->nsignals; i++)
        if (e->signals[i].pin == pin && e->signals[i].role != SIM_EQ_NODE && !e->signals[i].ext[0])
            return &e->signals[i];
    return NULL;
}

/* A pseudo-random sequence that is the same on every host. */
static unsigned next_random(unsigned long *seed)
{
    *seed = (*seed * 1103515245ul + 12345ul) & 0x7ffffffful;
    return (unsigned)(*seed >> 16);
}

int sim_write_vectors(FILE *out, const char *path, const char *library, const char *device,
                      unsigned flags, const sim_equations_t *e, const char *partno,
                      char *error, size_t size)
{
    sim_seq_model_t *model = NULL;
    if (!sim_jed_seq_load_n(path, library, device, flags & SIM_LOAD_STRICT, &model, error, size))
        return 0;
    sim_seq_view_t v;
    sim_seq_view(model, &v);
    size_t slots = (size_t)v.npins + 1, state_size = sim_seq_state_size(model);
    unsigned *columns = calloc(slots, sizeof(*columns));
    unsigned char *buffer = calloc(slots, 6), *state = malloc(2 * state_size + 1);
    int ok = 0;
    if (!columns || !buffer || !state) {
        snprintf(error, size, "out of memory");
        goto done;
    }
    unsigned char *drive = buffer, *level = buffer + slots, *status = buffer + 2 * slots;
    unsigned char *input = buffer + 3 * slots, *output = buffer + 4 * slots, *hidden = buffer + 5 * slots;
    unsigned char *next = state + state_size;
    for (unsigned i = 0; i < v.ninputs; i++) input[v.inputs[i]] = 1;
    for (unsigned i = 0; i < v.noutputs; i++) output[v.outputs[i]] = 1;
    unsigned ncolumns = 0, ndata = 0, nclocks = 0;
    for (unsigned p = 1; p < slots; p++) {
        if (!input[p] && !output[p]) continue;
        /* A pin with an output is checked, not driven. */
        if (output[p]) input[p] = 0;
        if (!pin_signal(e, p)) {
            /* An input the .pld does not declare, such as the output
             * enable pin of a registered GAL: held low, as csim does. */
            if (output[p]) {
                snprintf(error, size, "pin %u has no name in the .pld", p);
                goto done;
            }
            hidden[p] = 1;
            continue;
        }
        columns[ncolumns++] = p;
        if (input[p] && sim_seq_is_clock(model, p)) nclocks++;
        else if (input[p]) ndata++;
    }
    char reason[128];
    int combinational = sim_seq_combinational(model, reason, sizeof(reason));
    unsigned count = combinational && ndata <= 8 ? 1u << ndata : 128;
    fprintf(out, "Name     recovered;\nPartNo   %s;\nDate     00/00/00;\nRevision 01;\n"
                 "Designer jedsim;\nCompany  FuseCraft;\nAssembly None;\nLocation None;\n"
                 "Device   %s;\n\n/* Expected levels of the original fuse map, from jedsim */\n\nORDER: ",
            partno, e->device);
    for (unsigned i = 0; i < ncolumns; i++)
        fprintf(out, "%s%s", i ? ", " : "", pin_signal(e, columns[i])->name);
    fputs(";\n\nVECTORS:\n", out);
    sim_seq_initial(model, state);
    unsigned long seed = 1;
    for (unsigned n = 0; n < count; n++) {
        /* The first vector settles power-up: inputs low, no clock edge.
         * Then every second vector pulses the clocks. */
        unsigned bits = n, bit = 0;
        int pulse = n > 0 && nclocks && n % 2 == 0;
        for (unsigned i = 0; i < ncolumns; i++) {
            unsigned p = columns[i];
            /* An output column with H, L or Z leaves a disabled pad
             * floating in csim; the expected levels are taken so. */
            if (!input[p]) drive[p] = SIM_SEQ_RELEASE;
            else if (sim_seq_is_clock(model, p)) drive[p] = 0;
            else if (!n) drive[p] = 0;
            else if (combinational && ndata <= 8) drive[p] = (unsigned char)((bits >> bit++) & 1);
            else drive[p] = (unsigned char)(next_random(&seed) & 1);
        }
        for (unsigned p = 1; p < slots; p++)
            if (hidden[p]) drive[p] = 0;
        unsigned flags_step = SIM_SEQ_ALLOW_UNKNOWN | SIM_SEQ_DRIVE_OUTPUTS;
        for (int phase = 0; phase < (pulse ? 3 : 1); phase++) {
            for (unsigned i = 0; i < ncolumns && phase; i++)
                if (input[columns[i]] && sim_seq_is_clock(model, columns[i]))
                    drive[columns[i]] = (unsigned char)(phase == 1);
            if (!sim_seq_step_n(model, state, next, drive, flags_step, level, status, slots,
                                error, size))
                goto done;
            memcpy(state, next, state_size);
        }
        /* csim reads and checks the value of the variable: the
         * complement of the pin level for a pin declared active low. */
        for (unsigned i = 0; i < ncolumns; i++) {
            unsigned p = columns[i];
            if (output[p] && (status[p] & SIM_SEQ_UNSTABLE)) {
                /* csim stops at an output that does not settle */
                snprintf(error, size, "%s does not settle in vector %u, which csim reports as an error",
                         pin_signal(e, p)->name, n + 1);
                goto done;
            }
        }
        for (unsigned i = 0; i < ncolumns; i++) {
            unsigned p = columns[i];
            int low = pin_signal(e, p)->low;
            int c = input[p] && sim_seq_is_clock(model, p) ? (pulse ? (low ? 'K' : 'C') : (low ? '1' : '0')) :
                    input[p] ? '0' + (drive[p] ^ low) :
                    status[p] & SIM_SEQ_CONFLICT ? '*' :
                    level[p] == '0' ? (low ? 'H' : 'L') : level[p] == '1' ? (low ? 'L' : 'H') :
                    level[p] == 'Z' ? 'Z' : '*';
            fprintf(out, "%s%c", i ? " " : "", c);
        }
        fputc('\n', out);
    }
    ok = !ferror(out);
done:
    free(columns);
    free(buffer);
    free(state);
    sim_seq_free(model);
    return ok;
}
