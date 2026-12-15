/* SPDX-License-Identifier: BSD-2-Clause
 * Connect the csim ORDER/VECTORS interface to the same sequential
 * graph used by jedsim. The phase owns one model until sim_run exits.
 */
#include "sim.h"
#include "equations.h"
#include "export/graph.h"

static struct {
    sim_equations_t equations;
    graph_t graph;
    sim_seq_model_t *model;
    sim_seq_view_t pins;
    uint8_t *state, *next, *loaded;
    unsigned *binding;
    uint8_t *input, *output, *drive, *outputs, *status;
} matrix;

sim_equations_t *matrix_equations(void) { return &matrix.equations; }
int matrix_active(void) { return matrix.model != NULL; }

void matrix_close(void)
{
    sim_seq_free(matrix.model);
    graph_free(&matrix.graph);
    sim_equations_free(&matrix.equations);
    memset(&matrix, 0, sizeof(matrix));
}

void jed_device_view(int count, const int *pads, int sequential)
{
    size_t header = DL_SECTIONS * DL_SECTION_HEADER_SIZE;
    size_t pins = header + 152, size = pins + count * DEV_PIN_REC_SIZE;
    uint8_t *record = alloc_tracked(size, "JEDEC graph device");
    wr32(record + DEV_SEC_HEADER * DL_SECTION_HEADER_SIZE + 8, (uint32_t)header);
    wr16(record + DEV_SEC_HEADER * DL_SECTION_HEADER_SIZE + 4, 1);
    wr32(record + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 8, (uint32_t)pins);
    wr16(record + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)count);
    /* The synthetic record has one entry per package position.
     * Leave the legacy byte empty when the count only fits the section. */
    if (count <= UINT8_MAX) record[header + 8] = (uint8_t)count;
    wr16(record + header + 0x19, sequential ? 1 : 0);
    for (int p = 1; p <= count; p++) {
        uint8_t *pin = record + pins + (p - 1) * DEV_PIN_REC_SIZE;
        wr16(pin + 2, (uint16_t)p);
        if (pads[p]) pin[5] = 16;
    }
    use_device_image(record, size);
}

void jed_bind_pads(const uint8_t *output)
{
    for (int i = 0; i < g_nsyms; i++) {
        cell_t *c = &g_cells[i];
        int p = g_syms[i].pin;
        c->number = (uint16_t)p;
        c->clock_enable = -1;
        c->true_out = c->true_fb = 1;
        c->node_type = -1;
        c->bound = 1;
        c->kind = p > 0 && output[p] ? 3 : 1;
        g_feedback_sym[i] = (uint16_t)i;
    }
}

void matrix_open(void)
{
    char reason[256];
    sim_equations_t *e = &matrix.equations;
    if (!e->npins || e->npins > INT16_MAX - 2)
        fatal_error(ERR_JEDEC_DEVICE, "package exceeds csim pin capacity");
    eq_finish(e);
    graph_from_equations(&matrix.graph, e);
    size_t slots = e->npins + 1;
    int *pads = alloc_tracked(slots * sizeof(*pads), "package positions");
    matrix.input = alloc_tracked(slots, "graph inputs");
    matrix.output = alloc_tracked(slots, "graph outputs");
    matrix.drive = alloc_tracked(slots, "graph stimulus");
    matrix.outputs = alloc_tracked(slots, "graph response");
    matrix.status = alloc_tracked(slots, "graph pin state");
    for (unsigned p = 1; p <= e->npins; p++) {
        matrix.input[p] = matrix.graph.pins[p].input;
        matrix.output[p] = matrix.graph.pins[p].output;
        pads[p] = matrix.input[p] || matrix.output[p];
    }
    matrix.binding = alloc_tracked(slots * sizeof(*matrix.binding), "graph preload bindings");
    matrix.model = graph_sequence(&matrix.graph, matrix.binding, reason, sizeof(reason));
    if (!matrix.model) fatal_error(ERR_JEDEC_DEVICE, reason);
    sim_seq_view(matrix.model, &matrix.pins);
    matrix.loaded = alloc_tracked(sim_seq_storage_count(matrix.model) + 1, "graph preload values");
    size_t size = sim_seq_state_size(matrix.model);
    matrix.state = alloc_tracked(size, "graph state");
    matrix.next = alloc_tracked(size, "graph state");
    snprintf(g_device_name, sizeof(g_device_name), "%s", matrix.pins.device);
    jed_device_view(e->npins, pads, sim_seq_storage_count(matrix.model) != 0);
}

int matrix_ball_pin(const char *name)
{
    if (!matrix.model || strncasecmp(name, "BALL_", 5)) return 0;
    for (unsigned p = 1; p <= matrix.pins.npins; p++) {
        const char *ball = sim_seq_ball(matrix.model, p);
        if (ball && *ball && !strcasecmp(name+5, ball)) return (int)p;
    }
    return 0;
}

void matrix_symbols(void)
{
    for (int i = 2; i < g_nsyms; i++) {
        unsigned p = g_syms[i].pin;
        if (!p || p > matrix.pins.npins) continue;
        g_syms[i].flags &= 0x10;
        if (matrix.output[p]) g_syms[i].flags |= 0x40;
        if (matrix.input[p]) g_syms[i].flags |= 0x80;
    }
}

void matrix_bind(void) { jed_bind_pads(matrix.output); }

void matrix_powerup(void)
{
    if (matrix.model) sim_seq_initial(matrix.model, matrix.state);
}

static int level(int value)
{
    return value == 0 || value == '0' ? LV_LOW :
           value == 1 || value == '1' ? LV_HIGH :
           value == SIM_SEQ_RELEASE ? LV_HIGHZ : LV_UNKNOWN;
}

void matrix_step(int pass)
{
    uint8_t *drive = matrix.drive, *outputs = matrix.outputs, *status = matrix.status;
    size_t slots = matrix.pins.npins + 1;
    char reason[256];
    if (!pass) {
        if (!sim_seq_storage_count(matrix.model))
            fatal_error(ERR_JEDEC_DEVICE, "no storage to preload");
        memset(matrix.loaded, 0xff, sim_seq_storage_count(matrix.model) + 1);
    }
    memset(drive, SIM_SEQ_X, slots);
    memset(outputs, 0, slots);
    for (unsigned i = 0; i < matrix.pins.noutputs; i++)
        drive[matrix.pins.outputs[i]] = SIM_SEQ_RELEASE;
    for (int i = 0; i < g_value_count; i++) {
        const order_t *o = &g_order[i];
        unsigned p = o->sym->pin;
        if (!p || p > matrix.pins.npins) continue;
        if (!pass && matrix.output[p] &&
            (o->value == T_VAL_0 || o->value == T_VAL_1 || o->value == T_VAL_X)) {
            unsigned q = matrix.binding[p];
            int raw = o->value == T_VAL_X ? SIM_SEQ_X : o->value == T_VAL_1;
            if (!q) {
                if (o->value == T_VAL_X) continue;
                fatal_error(ERR_JEDEC_DEVICE, "preload output has no direct storage binding");
            }
            if (matrix.loaded[q] != 0xff && matrix.loaded[q] != raw)
                fatal_error(ERR_JEDEC_DEVICE, "conflicting preload values for one register");
            matrix.loaded[q] = (uint8_t)raw;
            if (!sim_seq_set_storage(matrix.model, matrix.state, q-1, raw))
                fatal_error(ERR_JEDEC_DEVICE, "invalid preload storage binding");
            continue;
        }
        if (!pass && o->value == T_VAL_P) {
            drive[p] = 0;
            continue;
        }
        if (o->value == T_VAL_Z && !matrix.output[p]) {
            drive[p] = SIM_SEQ_RELEASE;     /* reads its pull level */
            continue;
        }
        int value;
        if (o->value == T_VAL_C || o->value == T_VAL_K)
            value = g_sig_value[o->sym_index];
        else if (o->value == T_VAL_0 || o->value == T_VAL_1 || o->value == T_VAL_R)
            value = g_vec_level[o->sym_index];
        else continue;
        drive[p] = value == LV_HIGH ? 1 : value == LV_LOW ? 0 : SIM_SEQ_X;
    }
    if (!pass) graph_preload_cycle(matrix.state);
    if (!sim_seq_step_n(matrix.model, matrix.state, matrix.next, drive,
                        SIM_SEQ_ALLOW_UNKNOWN | SIM_SEQ_DRIVE_OUTPUTS,
                        outputs, status, slots, reason, sizeof(reason)))
        fatal_error(ERR_JEDEC_DEVICE, reason);
    uint8_t *old = matrix.state;
    matrix.state = matrix.next;
    matrix.next = old;
    for (int i = 2; i < g_nsyms; i++) {
        unsigned p = g_syms[i].pin;
        if (!p || p > matrix.pins.npins) continue;
        if (status[p] & SIM_SEQ_CONFLICT)
            fatal_error(ERR_JEDEC_DEVICE, "vector drives an enabled output");
        if (status[p] & SIM_SEQ_UNSTABLE)
            fatal_error(ERR_JEDEC_DEVICE, "logic did not settle");
        int value = matrix.output[p] ? level(outputs[p]) : level(drive[p]);
        if (value == LV_HIGHZ && drive[p] <= 1) value = level(drive[p]);
        g_node_level[i] = g_sig_value[i] = value;
        g_sig_out[i] = matrix.output[p] ? value : LV_NONE;
    }
}
