/* SPDX-License-Identifier: BSD-2-Clause */
#include "../src/sim/export/graph.h"
#include <stdlib.h>
#include <string.h>

/* Exercise counted vectors without requiring a real 512-cell fitter. */
static int exercise(unsigned n)
{
    graph_t g = {0};
    graph_init(&g, "test", 515, n, 512);
    graph_pin(&g, n-1, "clock", 1, 0);
    graph_pin(&g, n, "last", 0, 1);
    strcpy(g.pins[n].ball, "AA17");
    g.pins[n].drive = 514;
    g.pins[n].enable = 1;
    g.nets[2] = (net_t){G_PAD, n-1, 0};
    for (unsigned i = 0; i < 512; i++) {
        g.nets[3+i] = (net_t){G_STATE, i, 0};
        g.regs[i] = (storage_t){.q = 3+i, .data = 1, .clock = 2, .enable = 1};
    }
    char err[128] = "";
    sim_seq_model_t *m = graph_sequence(&g, NULL, err, sizeof(err));
    if (!m) { graph_free(&g); return 0; }
    sim_seq_view_t v;
    sim_seq_view(m, &v);
    size_t bytes = sim_seq_state_size(m);
    unsigned char *state = calloc(2, bytes), *drive = calloc(n+1, 2);
    if (!state || !drive) exit(1);
    unsigned char *out = drive + n + 1;
    sim_seq_initial(m, state);
    int ok = v.npins == n && v.ninputs == 1 && v.noutputs == 1 &&
             v.role[n] == SIM_PIN_REGISTER && sim_seq_is_clock(m, n-1) &&
             sim_seq_storage_count(m) == 512 && sim_seq_ball(m, n) &&
             !strcmp(sim_seq_ball(m, n), "AA17") &&
             !!sim_seq_pins(m) == (n < SIM_TRUTH_PINS) &&
             sim_seq_step_n(m, state, state+bytes, drive, 0, out, NULL, n+1, err, sizeof(err)) &&
             out[n] == '0';
    drive[n-1] = 1;
    ok = ok && sim_seq_step_n(m, state+bytes, state, drive, 0, out, NULL, n+1, err, sizeof(err)) &&
         out[n] == '1' && sim_seq_storage_value(m, state, 511) == '1';
    if (!ok) fprintf(stderr, "package size %u failed: %s\n", n, err);
    free(state);
    free(drive);
    sim_seq_free(m);
    return ok;
}

int main(void)
{
    return !(exercise(255) && exercise(256) && exercise(324) && exercise(352) && exercise(356));
}
