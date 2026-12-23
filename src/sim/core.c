/*
 * sim_core - the simulation proper: evaluation of the product terms
 * of the compiled design against the input vector, the phases of one test
 * vector (set inputs, settle, clock, settle) and the comparison with the
 * expected values.
 *
 * Part of the CUPL simulator (see sim.c).
 */
#include "sim.h"
#include "env.h"

#define MAX_SETTLE_PASSES 20

/* value token for a logic level (index LV_*) */
static const int16_t k_level_token[9] = { -1, -1, T_VAL_L, T_VAL_H, -1, -1, T_VAL_X, T_VAL_Z, 0 };
/* the opposite logic level */
const uint16_t k_invert_level[8] = { 0, 0, LV_HIGH, LV_LOW, 0, 0, LV_UNKNOWN, LV_HIGHZ };

static int g_preload;               /* the vector is a register preload */
static int g_preload_pin;           /* preload enable pin is active */
static int g_abs_banks;             /* ABS: registers in preload banks */
static void prepare_abs_banks(void);
static uint32_t g_rand_seed;        /* state of the random generator (test value R) */

/* -------------------------------------------------------------------------
 * Input vector
 * ------------------------------------------------------------------------- */

/* Store LV_LOW, LV_HIGH or LV_UNKNOWN for symbol `index` in the three
 * planes of the input vector. */
void set_input_value(int value, int index)
{
    switch (value) {
    case LV_LOW:
        bit_clear(g_in_unknown, index);
        bit_set(g_in_valid, index);
        bit_clear(g_in_high, index);
        break;
    case LV_HIGH:
        bit_clear(g_in_unknown, index);
        bit_set(g_in_valid, index);
        bit_set(g_in_high, index);
        break;
    default:
        if (value != LV_UNKNOWN) {
            fatal_error(0x404, "");
        }
        bit_set(g_in_unknown, index);
        bit_set(g_in_valid, index);
        bit_clear(g_in_high, index);
        break;
    }
}

void set_input_from_reg(int src, int index)
{
    set_input_value((int8_t)g_reg_q[src], index);
}

static void set_input_unknown(int index)
{
    set_input_value(LV_UNKNOWN, index);
}

/* Level of symbol `index` in the input vector; `invert` swaps LV_LOW and
 * LV_HIGH. */
int get_input_value(int index, int invert)
{
    if (bit_test(g_in_unknown, index)) {
        return LV_UNKNOWN;
    }
    if (!bit_test(g_in_valid, index)) {
        return LV_UNKNOWN;
    }
    if (bit_test(g_in_high, index)) {
        return invert ? LV_LOW : LV_HIGH;
    }
    return invert ? LV_HIGH : LV_LOW;
}

/* Set the value of a symbol that is a pin of a kind that can be driven
 * from outside. */
static void set_pin_value(int sym_index, int value)
{
    const sym_t *s = &g_syms[sym_index];
    if (s->pin_rec < 0) {
        return;
    }
    if (g_vsima && g_dev_has_class) {
        g_sig_value[sym_index] = (uint8_t)value;
        return;
    }
    switch (dev_pin(s->pin_rec)[PIN_KIND]) {
    case 5: case 9: case 10: case 12: case 13: case 14: case 15: case 16:
    case 18: case 22: case 23: case 24:
        g_sig_value[sym_index] = (uint8_t)value;
        break;
    default:
        break;
    }
}

/* -------------------------------------------------------------------------
 * Allocation and reset
 * ------------------------------------------------------------------------- */

/* Initial state of the simulation core's globals. */
void sim_reset(void)
{
    jed150x_reset();
    jed95_reset();
    jed4k_reset();
    g_preload = 0;
    g_preload_pin = 0;
    g_abs_banks = 0;
    /* seeded with 1; the original draws once before the first R */
    g_rand_seed = 1u * 0x015a4e35u + 1u;
    g_cells = NULL;
    g_stuck = NULL;
    g_power_hold = NULL;
}

static int power_down_symbol(void)
{
    for (int i = 0; i < g_nsyms; i++) {
        if (g_syms[i].pin_rec >= 0 && dev_pin(g_syms[i].pin_rec)[PIN_KIND] == PIN_KIND_POWER_DOWN)
            return i;
    }
    return -1;
}

/* V8 CP (2195, 2707), 22V10 CP (5893) and ATF750C EXT (14504) maps. The
 * ATF750C data sheet does not describe EXT; it takes the ATF16V8C/22V10C
 * behavior as an assumption (doc/device-implementation.md). */
int sim_power_down_symbol(void)
{
    unsigned fuses = rd32(dev_header() + 0x15);
    if (fuses != 2195 && fuses != 2707 && fuses != 5893 && fuses != 14504) return -1;
    return power_down_symbol();
}

int vector_is_preload(void)
{
    return g_preload;
}

int cell_kind(int sym_index)
{
    return g_cells[sym_index].kind;
}

/* The XC9500 and XC9500XL macrocells have no latch: the fitter builds a
 * latch from logic that holds its value through its own feedback, and
 * such a loop has no defined level at power-up. In the equations of these
 * entries a latch therefore starts unknown, as in the fuse map (csim -f),
 * until .le opens it or a reset or preset sets it. */
static int latch_powers_up_unknown(int sym)
{
    return g_cells[sym].node_type == 0x1c && !(g_options & OPT_FUSEMAP) &&
           strncasecmp(g_device_name, "xc95", 4) == 0;
}

/* Power-up state of registers and outputs. */
static void init_levels(void)
{
    jed150x_powerup();
    jed95_powerup();
    jed4k_powerup();
    matrix_powerup();
    const uint8_t *hdr = dev_header();
    int pd = (g_options & OPT_FUSEMAP) ? power_down_symbol() : sim_power_down_symbol();
    /* An omitted PD column keeps the device awake, like an omitted OE
     * keeps its outputs enabled. Explicit X remains indeterminate. */
    if (pd >= 0) g_vec_level[pd] = LV_LOW;
    if (g_pad_kept != NULL) memset(g_pad_kept, LV_UNKNOWN, (size_t)g_nsyms);
    int level;
    switch (hdr[0x31]) {
    case 1: level = LV_LOW; break;
    case 2: level = LV_HIGH; break;
    default: level = LV_UNKNOWN; break;
    }
    if (g_vsima) {
        uint8_t *prev = g_reg_prev;
        for (int i = 0; i < g_nsyms; i++) {
            if (hdr[0x2f] == 2 && g_cells[i].true_out == 0) {
                g_reg_state[i] = (uint8_t)k_invert_level[level];
            } else {
                g_reg_state[i] = (uint8_t)level;
                *prev++ = (uint8_t)level;   /* deliberately not indexed by the symbol */
            }
            if (latch_powers_up_unknown(i)) {
                g_reg_state[i] = LV_UNKNOWN;
            }
        }
        if (design_has_registers()) {
            update_cells(0);
        }
    } else {
        for (int i = 0; i < g_nsyms; i++) {
            if ((int16_t)rd16(hdr + 8) < (int16_t)g_cells[i].number && hdr[0x2f] == 2 && g_cells[i].true_out != 0) {
                g_reg_state[i] = (uint8_t)k_invert_level[level];
            } else {
                g_reg_state[i] = (uint8_t)level;
            }
            g_reg_prev[i] = (uint8_t)level;
        }
        if (hdr[0x1b] != 0) {
            update_cells(0);
        }
    }
    for (int i = 0; i < g_nsyms; i++) {
        int t = g_cells[i].pin_type;
        g_reg_q[i] = (uint8_t)((t == 0x17 || t == 0x18) ? level : LV_UNKNOWN);
    }
    for (int i = 0; i < g_nsyms; i++) {
        int t = g_cells[i].pin_type;
        if (t == 0x33 || t == 0x34) {
            g_reg_state[i] = (uint8_t)level;
        }
        /* HD and ATV5000 specify flip-flop reset without establishing
         * the input latch power-up value. Keep latches unknown until
         * they sample a defined input. */
        if (!g_vsima && (rd32(hdr + 0x15) == 2226 ||
                        rd32(hdr + 0x15) == 163164)) {
            if (t == 0x18) g_reg_q[i] = LV_UNKNOWN;
            if (t == 0x34) g_reg_state[i] = LV_UNKNOWN;
        }
    }
    for (int i = 0; i < g_nsyms; i++) {
        switch (g_cells[i].node_type) {
        case 1: case 0x15: case 0x16: case 0x1b: case 8: case 9: case 10: case 11: case 0x1c:
            g_reg_before[i] = latch_powers_up_unknown(i) ? LV_UNKNOWN : (uint8_t)level;
            break;
        default:
            g_reg_before[i] = 0;
            break;
        }
    }
}

/* Clear the per-row and per-symbol values of the previous vector. */
static void clear_vector_state(void)
{
    memset(g_row_value, 0, (size_t)(g_total_rows & 0xffff));
    memset(g_row_stable, 0, (size_t)(g_total_rows & 0xffff));
    memset(g_sig_value, 0, g_nsyms);
    memset(g_sig_hiz, 0, g_nsyms);
    memset(g_sig_out, 0, g_nsyms);
}

/* Back to the power-up state. */
void reset_simulation(void)
{
    g_latch_settling = 0;
    memset(g_in_unknown, 0, (size_t)g_row_words * sizeof(uint16_t));
    init_levels();
    clear_vector_state();
    if (g_vsima && (g_options & OPT_JEDEC)) {
        jedec_find_power_pins();
    }
}

/* The equations of an ATF1502, ATF1504 or ATF1508 design (not a fuse
 * map: jed150x.c simulates those). */
static int atf150x_equations(void)
{
    return !(g_options & OPT_FUSEMAP) && (strncasecmp(g_device_name, "f1502", 5) == 0 ||
                                          strncasecmp(g_device_name, "f1504", 5) == 0 ||
                                          strncasecmp(g_device_name, "f1508", 5) == 0);
}

/* The ATF1502, ATF1504 and ATF1508 hold an undriven I/O pin at the last
 * level it had with their pin keeper. Their fitter switches it on unless
 * the design's PROPERTY ATMEL { pin_keep = off } or the fitter's extended
 * mode ($FUSECRAFT_FIT150X_MODE=extended) leaves it off; a fuse map says
 * itself whether it is on (jed150x.c). */
static int design_pin_keeper(void)
{
    const char *mode = fusecraft_getenv("FUSECRAFT_FIT150X_MODE");
    if (!atf150x_equations()) {
        return 0;
    }
    if (mode != NULL && strcmp(mode, "extended") == 0) {
        return 0;
    }
    return !pld_pin_keep_off();
}

/* Allocate the per-row and per-symbol state, bind the symbols to their
 * macrocell models and set the power-up levels. */
void sim_allocate(void)
{
    static const char *const what = "initialization";
    size_t n = g_nsyms;
    g_latch_settling = 0;
    size_t rows = (size_t)g_total_rows;
    g_row_value = alloc_tracked(rows, what);
    g_row_stable = alloc_tracked(rows, what);
    g_stuck = alloc_tracked(rows, what);
    g_sig_out = alloc_tracked(n, what);
    g_sig_value = alloc_tracked(n, what);
    g_sig_prev = alloc_tracked(n, what);
    g_reg_state = alloc_tracked(n, what);
    g_reg_prev = alloc_tracked(n, what);
    g_reg_q = alloc_tracked(n, what);
    g_pin_reg_input = alloc_tracked(n, what);
    g_sig_hiz = alloc_tracked(n, what);
    g_sig_unstable = alloc_tracked(n, what);
    g_reg_before = alloc_tracked(n, what);
    g_latch_held = alloc_tracked(n, what);
    g_vec_level = alloc_tracked(n, what);
    g_feedback_sym = alloc_tracked(n * sizeof(uint16_t), what);
    g_sig_is_clock = alloc_tracked(n, what);
    g_sig_saved = alloc_tracked(n, what);
    g_node_level = alloc_tracked(n, what);
    g_pad_kept = alloc_tracked(n, what);
    g_pin_keeper = design_pin_keeper();
    memset(g_sig_saved, LV_LOW, n);
    memset(g_vec_level, LV_UNKNOWN, n);
    /* The three planes of the input vector are one block; a few accesses
     * land just behind it, hence the slack. */
    g_in_unknown = alloc_tracked(((size_t)g_row_words + 16) * sizeof(uint16_t), what);
    g_in_valid = g_in_unknown + g_plane_words;
    g_in_high = g_in_valid + g_plane_words;
    g_fb_undefined = alloc_tracked(((size_t)g_plane_words + 8) * sizeof(uint16_t), what);
    g_fb_symbols = alloc_tracked(((size_t)g_plane_words + 8) * sizeof(uint16_t), what);
    g_term_outputs = alloc_tracked(((size_t)g_plane_words + 8) * sizeof(uint16_t), what);
    g_cells = alloc_tracked(n * sizeof(cell_t), what);
    bind_cells();
    pair_feedback_symbols();
    prepare_abs_banks();
    g_power_hold = sim_power_down_symbol() >= 0 ? alloc_tracked(2 * n, what) : NULL;
    init_levels();
    memset(g_pin_reg_input, LV_UNKNOWN, n);
    if (g_vsima) {
        warn_missing_registers();
    }
}

/* -------------------------------------------------------------------------
 * Macrocell dispatch
 * ------------------------------------------------------------------------- */

/* Compute the output of a symbol that is a node of the device.  Returns
 * non-zero if the output changed and is unstable. */
static int eval_node_cell(int sym, int pass)
{
    const cell_t *c = &g_cells[sym];
    const cell_type_t *type;
    uint8_t before;
    int r;
    if (!c->is_node) {
        return 0;
    }
    before = g_sig_out[sym];
    if (c->node_type >= CELL_TYPE_COUNT) {
        return 0;
    }
    type = &cell_types()[c->node_type < 0 ? 0 : c->node_type];
    if (type->state_size < 1 || type->eval == NULL) {
        g_sig_out[sym] = g_sig_value[sym];
        r = (int8_t)g_sig_unstable[sym];
    } else {
        r = (int8_t)type->eval(sym, pass);
    }
    if (r != 0 && g_sig_out[sym] == before) {
        r = 0;
    }
    return r;
}

/* A node without a stable value: mark the symbol it feeds as undefined. */
static void mark_undefined_feedback(int sym, int error)
{
    int target = (int16_t)g_feedback_sym[sym];
    if (target >= 0 && bit_test(g_fb_symbols, target)) {
        if (target == 0) {
            report_error(error, "");
        }
        bit_set(g_fb_undefined, target);
    }
}

/* Run the node model of every symbol (eval_node_cell); for a result < 1
 * the fed-back symbol is passed to mark_undefined_feedback. */
void update_cells(int pass)
{
    if (jed150x_active()) { jed150x_step(pass); return; }
    if (jed95_active()) { jed95_step(pass); return; }
    if (jed4k_active()) { jed4k_step(pass); return; }
    if (matrix_active()) { matrix_step(pass); return; }
    for (int i = 0; i < g_nsyms; i++) {
        if (eval_node_cell(i, pass) < 1) {
            mark_undefined_feedback(i, 0x40a);
        }
    }
}

/* Run the models of the pin cells: counters only, all, or all but the D
 * registers. */
enum { PIN_CELLS_COUNTERS, PIN_CELLS_ALL, PIN_CELLS_NOT_D };
static void eval_pin_cells(int which, int pass)
{
    for (int i = 0; i < g_nsyms; i++) {
        int t = g_cells[i].pin_type;
        const cell_type_t *type;
        if (t <= 0 || t >= CELL_TYPE_COUNT) {
            continue;
        }
        if (which == PIN_CELLS_COUNTERS && t != 0x2e) {
            continue;
        }
        if (which == PIN_CELLS_NOT_D && (t == 0x17 || t == 0x18)) {
            continue;
        }
        if (g_vsima && !(g_syms[i].flags & 0x80)) {
            /* vsima runs the pin model only of a pin the design reads
             * (init_all_cells); an extension symbol bound to a pin
             * record, as q.t is on devices whose pins have a registered
             * view, runs its node model alone. Running it here too
             * toggled a T register twice at each clock. */
            continue;
        }
        type = &cell_types()[t];
        if (type->eval != NULL) {
            type->eval(i, pass);
        }
    }
}

/* -------------------------------------------------------------------------
 * Product terms
 * ------------------------------------------------------------------------- */

/* Evaluate all rows of one output against the input vector.  Symbols 0 and
 * 1 are the constants; word 0 of each plane is a header. */
static void eval_rows(const term_entry_t *t)
{
    const uint16_t *plane0 = t->frame->rows;
    const uint16_t *plane1 = plane0 + g_plane_words;
    const uint16_t *plane2 = plane1 + g_plane_words;
    int row = t->first_row;
    memset(g_term_outputs, 0, g_plane_words * sizeof(uint16_t));
    for (int r = 0; r < t->nrows; r++, row++) {
        int forced = 0;
        int n_true = 0, n_unknown = 0, n_false = 0, n_fb_bad = 0, n_fb_all = 0;
        if (g_stuck[row] != 0) {
            g_row_value[row] = g_stuck[row];
            g_row_stable[row] = 1;
            forced = 1;
        } else if (((plane1[1] & 1) && !(plane2[1] & 1)) || ((plane1[1] & 2) && (plane2[1] & 2))) {
            g_row_value[row] = LV_HIGH;
            g_row_stable[row] = 1;
            forced = 1;
        } else if ((plane1[1] & 1) || (plane1[1] & 2)) {
            g_row_value[row] = LV_LOW;
            g_row_stable[row] = 1;
            forced = 1;
        }
        for (int w = 1; w < g_plane_words; w++) {
            uint16_t used = plane1[w];
            uint16_t fb = g_fb_symbols[w - 1];
            uint16_t undefined = g_fb_undefined[w - 1];
            uint16_t unknown = (uint16_t)(((g_in_valid[w - 1] ^ used) | g_in_unknown[w - 1]) & used);
            uint16_t match = (uint16_t)(~(g_in_high[w - 1] ^ plane2[w]) & used & ~unknown);
            uint16_t need;
            if (used == match) {
                n_true++;
            } else if ((uint16_t)(match | unknown) == used) {
                n_unknown++;
            } else {
                n_false++;
            }
            need = (uint16_t)((~fb & used) | (undefined & used & fb));
            if (((match | unknown) & need) != need) {
                n_fb_bad++;
            }
            if ((used & fb) == (undefined & used & fb)) {
                n_fb_all++;
            }
            g_term_outputs[w - 1] |= plane0[w];
        }
        if (!forced) {
            if (n_false != 0) {
                g_row_value[row] = LV_LOW;
            } else if (n_true == g_plane_words - 1) {
                g_row_value[row] = LV_HIGH;
            } else if (n_unknown == 0) {
                report_error(0x3fd, "");
            } else {
                g_row_value[row] = LV_UNKNOWN;
            }
            if (n_fb_bad != 0) {
                g_row_stable[row] = 1;
            } else {
                g_row_stable[row] = (n_fb_all == g_plane_words - 1);
            }
        }
        if (g_trace_level == 3) {
            print_trace_line(plane0, plane1, plane2, (int8_t)g_row_value[row], 0);
        }
        plane0 += g_row_words;
        plane1 += g_row_words;
        plane2 += g_row_words;
    }
}

/* OR the rows that drive `sym`.  A row whose plane 1 header has bit 1 set
 * ends a group; the groups are XORed (two for the XOR of a macrocell, any
 * number for the XOR form of a fitter's equations). */
static void combine_rows(const term_entry_t *t, int sym)
{
    const uint16_t *plane0 = t->frame->rows;
    const uint16_t *plane1 = plane0 + g_plane_words;
    int n_unknown = 0, n_high = 0, n_high_unstable = 0, n_unstable = 0;
    int result = LV_LOW;
    int unstable = 0;
    int row = t->first_row;
    for (int r = 0; r < t->nrows; r++, row++) {
        int ends_group = r == t->nrows - 1;
        if (bit_test(plane0 + 1, sym)) {
            if (g_row_value[row] == LV_LOW) {
                /* nothing */
            } else if (g_row_value[row] == LV_HIGH) {
                n_high++;
                if (!g_row_stable[row]) {
                    n_high_unstable++;
                }
            } else {
                n_unknown++;
            }
            if (!g_row_stable[row]) {
                n_unstable++;
            }
            if (plane1[0] & 2) {
                ends_group = 1;
            }
        }
        if (ends_group) {
            int value = n_high != 0 ? LV_HIGH : (n_unknown != 0 ? LV_UNKNOWN : LV_LOW);
            if (value == LV_HIGH || n_unstable < 1) {
                if (n_high == n_high_unstable && n_high_unstable > 0) {
                    unstable = 1;
                }
            } else {
                unstable = 1;
            }
            if (result == LV_UNKNOWN || value == LV_UNKNOWN) {
                result = LV_UNKNOWN;
            } else if (value == LV_HIGH) {
                result = result == LV_HIGH ? LV_LOW : LV_HIGH;
            }
            n_unknown = n_high = n_high_unstable = n_unstable = 0;
        }
        plane0 += g_row_words;
        plane1 += g_row_words;
    }
    if (t->nrows <= 0) {
        result = LV_LOW;
    }
    g_sig_value[sym] = (uint8_t)result;
    g_sig_unstable[sym] = (uint8_t)unstable;
}

/* Values of the symbols driven by one output. */
static int eval_outputs(const term_entry_t *t, int pass)
{
    int changed = 0;
    for (int i = 0; i < g_nsyms; i++) {
        if (bit_test(g_term_outputs, i)) {
            int before = g_sig_value[i], pad = g_sig_out[i];
            combine_rows(t, i);
            if (eval_node_cell(i, pass) < 1) {
                mark_undefined_feedback(i, 0x409);
            } else {
                changed = 1;
            }
            /* A newly computed control or upstream pad can invalidate a
             * sample even when its dependency flags already look stable. */
            if (g_latch_settling &&
                (before != g_sig_value[i] || pad != g_sig_out[i])) changed = 1;
        }
    }
    return changed;
}

/* Report the outputs that did not settle; return how many. The
 * sequential API collects them in g_seq_unstable instead. */
static int report_unstable(void)
{
    int count = 0;
    for (int i = 0; i < g_value_count; i++) {
        if (g_sig_unstable[g_order[i].sym_index] != 0) {
            count++;
            if (g_seq_unstable) g_seq_unstable[i] = 1;
            else report_error_at(ERR_UNSTABLE, g_order[i].text_col, order_symbol_name(&g_order[i]));
        }
    }
    return count;
}

/* Latches feeding the array settle between combinational logic levels. */
static int settle_input_latches(int pass)
{
    int changed = 0;
    unsigned fuses = rd32(dev_header() + 0x15);
    if (g_vsima) return 0;
    for (int i = 0; i < g_nsyms; i++) {
        int type = g_cells[i].pin_type;
        if (type == 0x23) {
            int node = find_feedback_node(i);
            int source = g_cells[i].pin_state->s[0];
            /* A feedback alias of an output latch has no separate state. */
            if (node >= 0 && g_cells[node].node_type == 0x1c) continue;
            if (source < 0 || source >= g_nsyms ||
                g_sig_value[source] == LV_NONE) continue;
            int before = g_reg_state[i];
            eval_feedback_latch(i, pass);
            changed |= before != g_reg_state[i];
        } else if (type == 0x18 && (fuses == 2226 || fuses == 2443)) {
            int before = g_reg_q[i];
            eval_input_latch(i, pass);
            changed |= before != g_reg_q[i];
        } else if (type == 0x34 && (fuses == 2226 || fuses == 163164)) {
            int before = g_reg_state[i];
            eval_io_latch_sample(i, pass, g_latch_held[i]);
            changed |= before != g_reg_state[i];
        }
    }
    return changed;
}

/* Evaluate the whole design until nothing changes any more (at most
 * MAX_SETTLE_PASSES times). */
static void settle(int pass)
{
    if (jed150x_active()) { jed150x_step(pass); return; }
    if (jed95_active()) { jed95_step(pass); return; }
    if (jed4k_active()) { jed4k_step(pass); return; }
    if (matrix_active()) { matrix_step(pass); return; }
    int twice = dev_header()[0x11] == 3;
    /* Each clock phase starts from its acquired state. Re-evaluation of an
     * uncertain gate must not merge against an earlier transient sample. */
    g_latch_settling = !g_vsima;
    if (g_latch_settling) memcpy(g_latch_held, g_reg_state, g_nsyms);
    memset(g_fb_undefined, 0, g_plane_words * sizeof(uint16_t));
    settle_input_latches(pass);
    for (int iteration = 0;; ) {
        int changed = 0;
        for (int round = 0; round < (twice ? 2 : 1); round++) {
            for (int i = 0; i < g_nterms; i++) {
                const term_entry_t *t = &g_terms[i];
                if (t->frame != NULL && t->nrows != 0) {
                    eval_rows(t);
                    if (eval_outputs(t, pass)) {
                        changed = 1;
                    }
                }
            }
        }
        /* Transparent input paths settle before a clock captures D, and
         * between logic levels when feedback passes through more latches. */
        changed |= settle_input_latches(pass);
        if (!changed) {
            break;
        }
        compare_results(0);
        print_vector(0, 1);
        if (++iteration >= MAX_SETTLE_PASSES) {
            if (!report_unstable()) report_error(ERR_UNSTABLE, "internal feedback");
            g_latch_settling = 0;
            return;
        }
    }
    g_latch_settling = 0;
}

/* -------------------------------------------------------------------------
 * One test vector
 * ------------------------------------------------------------------------- */

static void copy_values_to_results(void)
{
    for (int i = 0; i < g_order_count; i++) {
        g_order[i].result = g_order[i].value;
    }
}

/* $TRACE 4: show the values in front of the output buffers. */
static void results_before_buffers(void)
{
    for (int i = 0; i < g_order_count; i++) {
        int level = (int8_t)g_node_level[g_order[i].sym_index];
        g_order[i].result = (level == 0) ? 0 : k_level_token[level & 7];
    }
}

/* Turn the simulated levels into result tokens and, if `check`, compare
 * them with the expected values. */
void compare_results(int check)
{
    for (int i = 0; i < g_order_count; i++) {
        order_t *o = &g_order[i];
        int level = (int8_t)(o->node_level ? g_node_level[o->sym_index] : g_sig_out[o->sym_index]);
        int token;
        if (level == 0) {
            o->result = o->value;
            continue;
        }
        if (level >= 9) {
            report_error(0x400, VTEXT("", "module CONVERT"));
            continue;
        }
        token = k_level_token[level];
        if (!o->positive) {
            if (token == T_VAL_H) {
                token = T_VAL_L;
            } else if (token == T_VAL_L) {
                token = T_VAL_H;
            }
        }
        if (token == T_VAL_Z &&
            (o->value == T_VAL_0 || o->value == T_VAL_1 || o->value == T_VAL_X || o->value == T_VAL_Z)) {
            o->result = o->value;
            continue;
        }
        if (check && o->value != token && o->value != T_VAL_STAR && o->value != T_VAL_N &&
            !g_seq_external_drive) {
            char expected[2] = { (char)value_token_char((int8_t)o->value), '\0' };
            report_expected(o->text_col, expected[0] != '\0' ? expected : NULL, order_symbol_name(o));
        }
        o->result = (int16_t)((o->value == T_VAL_N) ? T_VAL_N : token);
    }
}

/* Linear congruential generator for test value R (state * 0x015a4e35 + 1,
 * result bits 16..30).  The sequence is fixed so that R vectors are
 * reproducible and match the original's: sim_reset() starts it one draw
 * past seed 1. */
static int lcg_rand(void)
{
    g_rand_seed = g_rand_seed * 0x015a4e35u + 1u;
    return (int)((g_rand_seed >> 16) & 0x7fff);
}

static int pin_kind(const sym_t *s)
{
    return dev_pin(s->pin_rec)[PIN_KIND];
}

static void bad_test_value(const order_t *o, int index)
{
    char text[2] = { (char)value_token_char((int8_t)o->value), '\0' };
    if (g_vsima) {
        report_bad_value(o->text_col, text[0] != '\0' ? text : NULL, order_symbol_name(o));
    } else {
        report_error_at(ERR_BAD_TEST_VALUE, o->text_col, text[0] != '\0' ? text : NULL);
    }
    set_input_unknown(index);
}

/* -------------------------------------------------------------------------
 * Register banks with preload and reset pins (MMI MegaPAL)
 * ------------------------------------------------------------------------- */

/* The next raw Q of a bank register (MMI 1986 PAL/PLE Handbook, pp. 2-4
 * and 2-119; doc/device-implementation.md, "MMI MegaPAL"). Levels are
 * physical: `enable` is the bank's active-low output enable, `preload`
 * and `reset` its /PL and /PS (LV_HIGH if absent), `pad` the level driven
 * onto the register's pin. While /PL is low, a register of a disabled
 * bank takes the complement of its pad, as the output buffer inverts;
 * an enabled bank keeps its registers (assumption A2). /PS low holds the
 * register low and wins over /PL (assumption A3). An unknown control
 * gives an unknown register unless every choice gives the same level. */
static int either(int active, int when_active, int otherwise)
{
    if (active == LV_LOW) return when_active;
    if (active == LV_HIGH || when_active == otherwise) return otherwise;
    return LV_UNKNOWN;
}

int bank_register_next(int state, int enable, int preload, int reset, int pad)
{
    int loaded = pad == LV_HIGH ? LV_LOW : pad == LV_LOW ? LV_HIGH : LV_UNKNOWN;
    int next = either(preload, either(enable, state, loaded), state);
    return either(reset, LV_LOW, next);
}

/* The same banks in ABS simulation, from the connection table of the
 * device library (section 10, 13-byte records): a group whose head names
 * a pin (byte 10) in the role of output enable (0x11), preload (0x19) or
 * reset (0x1a) and whose members are D registers (role 1) on their pins.
 * Only registers with both a preload and an output-enable pin form a
 * bank. */
enum {
    BANK_SECTION = 10, BANK_RECORD = 13, BANK_MAX_PIN = 256,
    BANK_ROLE_REGISTER = 1, BANK_ROLE_ENABLE = 0x11,
    BANK_ROLE_PRELOAD = 0x19, BANK_ROLE_RESET = 0x1a
};

typedef struct {
    uint16_t enable, preload, reset;    /* control pins, 0: none */
} bank_pins_t;

static bank_pins_t g_bank_pins[BANK_MAX_PIN];  /* by register pin */

static void prepare_abs_banks(void)
{
    memset(g_bank_pins, 0, sizeof(g_bank_pins));
    g_abs_banks = 0;
    if (g_vsima || (g_options & OPT_FUSEMAP)) return;
    int count = dev_section_count(BANK_SECTION);
    const uint8_t *base = dev_section(BANK_SECTION);
    for (int i = 0; i < count; i++) {
        const uint8_t *head = base + (size_t)i * BANK_RECORD;
        int role = rd16(head + 5);
        if (head[10] != 1 || (role != BANK_ROLE_ENABLE && role != BANK_ROLE_PRELOAD &&
                              role != BANK_ROLE_RESET)) continue;
        for (int j = 0; j < count; j++) {
            const uint8_t *m = base + (size_t)j * BANK_RECORD;
            unsigned pin = rd16(m + 2);
            if (j == i || rd16(m + 7) != rd16(head + 7) || m[10] != 0 ||
                rd16(m + 5) != BANK_ROLE_REGISTER || pin == 0 || pin >= BANK_MAX_PIN) continue;
            bank_pins_t *b = &g_bank_pins[pin];
            uint16_t *slot = role == BANK_ROLE_ENABLE ? &b->enable :
                             role == BANK_ROLE_PRELOAD ? &b->preload : &b->reset;
            *slot = (uint16_t)rd16(head + 2);
        }
    }
    for (int p = 0; p < BANK_MAX_PIN; p++) {
        if (g_bank_pins[p].preload && g_bank_pins[p].enable) g_abs_banks = 1;
        else g_bank_pins[p].preload = 0;
    }
}

/* The vector's entry for the symbol of pin `pin`, NULL if none. */
static const order_t *bank_order_entry(unsigned pin)
{
    for (int i = 0; pin && i < g_value_count; i++)
        if (g_syms[g_order[i].sym_index].pin == pin) return &g_order[i];
    return NULL;
}

/* The physical level a vector puts on a control pin, `idle` when the
 * vector does not name it. A C or K pulse passes through low. */
static int bank_control_level(unsigned pin, int idle)
{
    const order_t *o = bank_order_entry(pin);
    if (!o) return idle;
    if (o->value == T_VAL_C || o->value == T_VAL_K) return LV_LOW;
    return g_vec_level[o->sym_index];
}

/* Is sym the output of a bank register? 0 and 1 drive its pad for a
 * preload without reaching the array. */
static int abs_bank_pad(int sym)
{
    if (!g_abs_banks || sym < 0 || sym >= g_nsyms) return 0;
    unsigned pin = g_syms[sym].pin;
    return pin < BANK_MAX_PIN && g_bank_pins[pin].preload != 0;
}

static int bank_pad(int sym)
{
    return (g_options & OPT_FUSEMAP) ? jedec_bank_pad(sym) : abs_bank_pad(sym);
}

/* Apply /PL and /PS after a vector; nonzero if a register changed. */
static int abs_apply_bank_controls(void)
{
    int changed = 0;
    if (!g_abs_banks) return 0;
    for (int i = 0; i < g_nsyms; i++) {
        const cell_t *c = &g_cells[i];
        if (!c->bound || !c->is_node || c->node_state == NULL ||
            (c->node_type != 1 && c->node_type != 0x15) || c->number >= BANK_MAX_PIN) continue;
        const bank_pins_t *b = &g_bank_pins[c->number];
        if (!b->preload) continue;
        /* Only 0 and 1 drive the pad; vector values are logical. */
        const order_t *o = bank_order_entry(c->number);
        int pad = !o || (o->value != T_VAL_0 && o->value != T_VAL_1) ? LV_UNKNOWN :
                  (o->value == T_VAL_1) != (o->positive != 1) ? LV_HIGH : LV_LOW;
        int r = c->node_state->s[1];
        int state = g_reg_state[r];
        int next = bank_register_next(state, bank_control_level(b->enable, LV_LOW),
                                      bank_control_level(b->preload, LV_HIGH),
                                      b->reset ? bank_control_level(b->reset, LV_HIGH) : LV_HIGH,
                                      pad);
        if (next != state) {
            g_reg_state[r] = g_reg_prev[r] = g_reg_before[r] = (uint8_t)next;
            changed = 1;
        }
    }
    return changed;
}

/* These ABS inputs retain logical variable polarity. Pin and clock
 * levels remain physical; only the equation input plane needs conversion. */
static void set_vector_input_value(int value, int sym)
{
    int pls_enable = !g_vsima && g_syms[sym].pin_rec >= 0 &&
        rd16(dev_pin(g_syms[sym].pin_rec) + 2) == 11 &&
        dev_pin(g_syms[sym].pin_rec)[PIN_KIND] == 9 &&
        dl_pls_sequencer_registers(g_device_name, dev_header()) != 0;
    if ((strcmp(g_device_name, "v5000") == 0 || pls_enable) &&
        !(g_options & OPT_FUSEMAP) &&
        (g_syms[sym].flags & 0x10)) {
        value = k_invert_level[value & 7];
    }
    set_input_value(value, sym);
}

/* The state a preload of `level` (LV_LOW or LV_HIGH) gives the register
 * of `sym`.  Most devices store the complement, as a PAL or GAL register
 * that drives its pin through an inverter; a library entry with
 * preload_polarity = 1 stores the level itself.
 *
 * The registers of the ATF1502, ATF1504 and ATF1508 drive their pins
 * directly, and their fuse maps are preloaded with the physical level
 * (jed150x.c).  Their library entries, as in Atmel.dl, say 0, which loaded
 * the complement into a register whose output is not inverted (true_out):
 * the design's equations started in the other state than its fuse map.
 * The register takes the state that puts `level` on its output. */
static int preload_state(int sym, int level)
{
    int complement = level == LV_HIGH ? LV_LOW : LV_HIGH;
    if (atf150x_equations()) {
        return g_cells[sym].true_out != 0 ? level : complement;
    }
    return dev_header()[0x42] == 1 ? level : complement;
}

/* Apply the test values of the vector to the inputs. */
static void apply_vector(void)
{
    g_preload = 0;
    g_preload_pin = 0;
    for (int i = 0; i < g_value_count; i++) {
        const order_t *o = &g_order[i];
        const sym_t *s = &g_syms[o->sym_index];
        int kind = pin_kind(s);
        if (o->value == T_VAL_P) {
            g_preload = 1;
            break;
        }
        if (g_vsima) {
            continue;
        }
        /* MegaPAL bank preload and reset pins act after the vector. */
        if (((g_options & OPT_FUSEMAP) && jedec_bank_controls()) || g_abs_banks) {
            continue;
        }
        if (kind == 0x11 &&
            ((o->value == T_VAL_K && o->positive == 1) || (o->value == T_VAL_C && o->positive == 0) ||
             (o->value == T_VAL_0 && o->positive == 1) || (o->value == T_VAL_1 && o->positive == 0))) {
            g_preload = 1;
        }
        if (kind == 0x12 &&
            ((o->value == T_VAL_0 && o->positive == 1) || (o->value == T_VAL_1 && o->positive == 0))) {
            g_preload_pin = 1;
        }
        if (kind == 0x18 &&
            ((o->value == T_VAL_0 && o->positive == 0) || (o->value == T_VAL_1 && o->positive == 1))) {
            g_preload_pin = 1;
        }
    }
    for (int i = 0; i < g_value_count; i++) {
        order_t *o = &g_order[i];
        int sym = o->sym_index;
        const sym_t *s = &g_syms[sym];
        int no_pin_cell = (g_cells[sym].pin_type == 0);
        int cell = g_cells[sym].kind;
        int value = (int8_t)o->value;
        int kind, fb;
        if (!g_preload && (o->positive != 1 || (g_vsima && g_cells[sym].true_out == 0))) {
            switch (value) {
            case T_VAL_1: value = T_VAL_0; break;
            case T_VAL_0: value = T_VAL_1; break;
            case T_VAL_C: value = T_VAL_K; break;
            case T_VAL_K: value = T_VAL_C; break;
            default: break;
            }
        }
        if (value == T_VAL_R) {
            value = (lcg_rand() & 1) ? T_VAL_1 : T_VAL_0;
            if (g_vsima) {
                o->value = (int16_t)value;
            }
        }
        kind = g_vsima ? 0 : pin_kind(s);
        switch (value) {
        case T_VAL_H:
        case T_VAL_L:
            g_vec_level[sym] = (value == T_VAL_H) ? LV_HIGH : LV_LOW;
            if (no_pin_cell && g_preload) {
                bad_test_value(o, sym);
            }
            break;
        case T_VAL_Z:
            g_sig_hiz[sym] = T_VAL_Z;
            g_vec_level[sym] = LV_UNKNOWN;
            break;
        case T_VAL_X:
            g_vec_level[sym] = LV_UNKNOWN;
            if (!no_pin_cell) {
                g_pin_reg_input[sym] = LV_UNKNOWN;
                if (!g_preload_pin) {
                    break;
                }
            }
            if (g_preload) {
                g_reg_state[sym] = LV_UNKNOWN;
                if (!g_preload_pin) {
                    break;
                }
            }
            fb = (int16_t)find_feedback_symbol(sym, 0x25);
            if (fb > 0) {
                set_input_unknown(fb);
                set_pin_value(fb, LV_UNKNOWN);
            }
            set_input_unknown(sym);
            set_pin_value(sym, LV_UNKNOWN);
            break;
        case T_VAL_P:
        case T_VAL_C:
        case T_VAL_K:
            if (g_vsima) {
                if (s->pin_rec < 0) {
                    bad_test_value(o, (int8_t)o->value);
                } else if (!g_preload) {
                    set_pin_value(sym, value == T_VAL_C ? LV_LOW : LV_HIGH);
                }
                set_vector_input_value(value == T_VAL_C ? LV_LOW : LV_HIGH, sym);
                break;
            }
            if (s->pin_rec < 0 ||
                (kind != 5 && kind != 0x10 && kind != 0x17 && kind != 0xc && kind != 0x16 && kind != 0x11)) {
                bad_test_value(o, (int8_t)o->value);
            } else if (kind == 0x11 &&
                       ((o->positive == 1 && value != T_VAL_K) || (o->positive == 0 && value != T_VAL_C))) {
                bad_test_value(o, (int8_t)o->value);
            } else if (!g_preload) {
                set_pin_value(sym, value == T_VAL_C ? LV_LOW : LV_HIGH);
            } else if (value == T_VAL_C && kind == 0x11) {
                value = T_VAL_K;
                o->value = T_VAL_K;
            }
            if (kind == 0xc || kind == 0x16 || kind == 0x10 || kind == 0x17 || kind == 0 || kind == 0x11) {
                set_vector_input_value(value == T_VAL_C ? LV_LOW : LV_HIGH, sym);
            }
            break;
        case T_VAL_N:
        case T_VAL_STAR:
            if (cell != 3 && cell != 2) {
                bad_test_value(o, sym);
            }
            g_vec_level[sym] = g_reg_state[sym];
            break;
        case T_VAL_0:
            g_vec_level[sym] = LV_LOW;
            if (!no_pin_cell) {
                g_pin_reg_input[sym] = LV_LOW;
                break;
            }
            if (g_preload) {
                g_reg_state[sym] = (uint8_t)preload_state(sym, LV_LOW);
                break;
            }
            if (bank_pad(sym)) {
                break;
            }
            if (cell != 3 && cell != 1) {
                bad_test_value(o, (int8_t)o->value);
            }
            fb = (int16_t)find_feedback_symbol(sym, 0x25);
            if (fb < 1) {
                set_vector_input_value(LV_LOW, sym);
                set_pin_value(sym, kind == 0x12 ? LV_HIGH : LV_LOW);
            } else {
                set_vector_input_value(LV_LOW, fb);
                set_pin_value(fb, LV_LOW);
            }
            break;
        case T_VAL_1:
            g_vec_level[sym] = LV_HIGH;
            if (!no_pin_cell) {
                g_pin_reg_input[sym] = LV_HIGH;
                break;
            }
            if (g_preload) {
                g_reg_state[sym] = (uint8_t)preload_state(sym, LV_HIGH);
                if (!g_preload_pin) {
                    break;
                }
            }
            if (!g_preload && bank_pad(sym)) {
                break;
            }
            if (cell != 3 && cell != 1 && !g_preload) {
                bad_test_value(o, (int8_t)o->value);
            }
            fb = (int16_t)find_feedback_symbol(sym, 0x25);
            if (fb < 1) {
                set_vector_input_value(LV_HIGH, sym);
                set_pin_value(sym, kind == 0x12 ? LV_LOW : LV_HIGH);
            } else {
                set_vector_input_value(LV_HIGH, fb);
                set_pin_value(fb, LV_HIGH);
            }
            break;
        default:
            fatal_error(0x3fe, VTEXT("", "module CONVERT"));
        }
    }
    if (g_options & OPT_FUSEMAP) {
        jedec_hold_undriven_enables();
    }
}

/* A clock pin that the vector drives to its other level with 0 or 1,
 * not with a C or K pulse: the symbol, and the kind of its pin; -1 for
 * any other column. Its level of the last vector is in g_sig_saved. */
static int changing_clock(const order_t *o, int *kind)
{
    int sym = o->sym_index;
    const sym_t *s = &g_syms[sym];
    int old = g_sig_saved[sym], level = g_vec_level[sym];
    if ((o->value != T_VAL_0 && o->value != T_VAL_1) || g_sig_is_clock[sym] != 1 || s->pin_rec < 0 ||
        g_cells[sym].pin_type != 0)
        return -1;
    *kind = pin_kind(s);
    if (*kind != 5 && *kind != 0xc && *kind != 0x16 && *kind != 0x10 && *kind != 0x17) return -1;
    if ((old != LV_LOW && old != LV_HIGH) || (level != LV_LOW && level != LV_HIGH) || old == level) return -1;
    return sym;
}

/* Such a clock pin changes after the other inputs have settled, as a C or
 * K pulse does: a register that reads the clock pin in its data stores
 * what the array made of the level before the edge. The path from the
 * pin through the array to D is slower than the clock path (the hold time
 * is 0), so the device does the same. The clock keeps its old level until
 * drive_clocks takes it to the new one in phase 2. */
static void hold_changing_clocks(void)
{
    for (int i = 0; i < g_value_count; i++) {
        int kind, sym = changing_clock(&g_order[i], &kind);
        if (sym < 0 || g_sig_value[sym] != g_vec_level[sym]) continue;
        g_sig_value[sym] = g_sig_saved[sym];
        if (kind != 5) set_vector_input_value(g_sig_saved[sym], sym);
    }
}

/* Drive the clock pins to their level before (phase 2) or after (phase 3)
 * the active edge. */
static int drive_clocks(int phase)
{
    int any = 0;
    for (int i = 0; i < g_value_count && phase == 2 && !g_vsima; i++) {
        int kind, sym = changing_clock(&g_order[i], &kind);
        if (sym < 0 || g_sig_value[sym] == g_vec_level[sym]) continue;
        g_sig_value[sym] = g_vec_level[sym];
        if (kind != 5) set_vector_input_value(g_vec_level[sym], sym);
        any = 1;
    }
    for (int i = 0; i < g_value_count; i++) {
        const order_t *o = &g_order[i];
        int sym = o->sym_index;
        const sym_t *s = &g_syms[sym];
        int kind;
        int value = o->value;
        /* a pulse of an active-low variable is the inverted pulse of its
         * pin (apply_vector starts it so), and ends where it started */
        if (((strcmp(g_device_name, "v5000") == 0 && !(g_options & OPT_FUSEMAP)) ||
             (strcmp(g_device_name, "v5000") != 0 && !g_vsima)) && !o->positive) {
            if (value == T_VAL_C) value = T_VAL_K;
            else if (value == T_VAL_K) value = T_VAL_C;
        }
        if (s->pin_rec < 0) {
            continue;
        }
        if (g_vsima) {
            if ((value == T_VAL_C && phase == 3) || (value == T_VAL_K && phase == 2)) {
                g_sig_value[sym] = LV_LOW;
            } else if ((value == T_VAL_C && phase == 2) || (value == T_VAL_K && phase == 3)) {
                g_sig_value[sym] = LV_HIGH;
                if (value == T_VAL_C) {
                    g_sig_prev[sym] = LV_LOW;
                }
            }
            any = 1;
            continue;
        }
        kind = pin_kind(s);
        if (kind != 5 && kind != 0xc && kind != 0x16 && kind != 0x10 && kind != 0x17) {
            continue;
        }
        if ((value == T_VAL_C && phase == 3) || (value == T_VAL_K && phase == 2)) {
            g_sig_value[sym] = LV_LOW;
            if (kind != 5) {
                set_vector_input_value(LV_LOW, sym);
            }
        } else if ((value == T_VAL_C && phase == 2) || (value == T_VAL_K && phase == 3)) {
            g_sig_value[sym] = LV_HIGH;
            if (value == T_VAL_C && phase == 2 && g_sig_prev[sym] == LV_UNKNOWN) {
                g_sig_prev[sym] = LV_LOW;
            }
            if (kind != 5) {
                set_vector_input_value(LV_HIGH, sym);
            }
        }
        any = 1;
    }
    return any;
}

static void remember_levels(void)
{
    memcpy(g_sig_prev, g_sig_value, g_nsyms);
    memcpy(g_reg_prev, g_reg_state, g_nsyms);
}

/* Is a clock at its rising edge? */
static int clock_edge_pending(void)
{
    for (int i = 0; i < g_nsyms; i++) {
        if (g_sig_is_clock[i] == 1 && g_sig_value[i] == LV_HIGH && g_sig_prev[i] == LV_LOW) {
            return 1;
        }
    }
    return 0;
}

static int tracing_steps(void)
{
    return g_trace_level > 1 && g_trace_level < 4;
}

/* One clock phase of simulate_vector: drive the clocks, then settle until
 * no clock edge is pending. */
static void clock_phase(int phase, int loop_pass)
{
    drive_clocks(phase);
    update_cells(phase);
    eval_pin_cells(PIN_CELLS_ALL, phase);
    remember_levels();
    settle(1);
    for (int iteration = 0; clock_edge_pending(); iteration++) {
        if (iteration == MAX_SETTLE_PASSES) {
            report_error(ERR_UNSTABLE, "clock feedback");
            return;
        }
        update_cells(phase);
        eval_pin_cells(PIN_CELLS_ALL, phase);
        remember_levels();
        settle(loop_pass);
    }
}

/* Simulate the vector whose values are in g_order[].value. */
void simulate_vector(void)
{
    int pd = sim_power_down_symbol();
    if (pd >= 0) {
        memcpy(g_power_hold, g_sig_value, g_nsyms);
        memcpy(g_power_hold + g_nsyms, g_sig_out, g_nsyms);
    }
    clear_vector_state();
    apply_vector();
    if (g_sim_on) {
        int clocked;
        /* A reserved control is not an ordinary input. Only evaluate its
         * active mode until the device's sleep behavior is modeled. */
        if ((g_options & OPT_FUSEMAP) && pd < 0) {
            int control = power_down_symbol();
            if (control >= 0 && g_vec_level[control] != LV_LOW) {
                char detail[96];
                snprintf(detail, sizeof(detail),
                         "power-down behavior is not modeled; keep P%u low",
                         (unsigned)g_syms[control].pin);
                fatal_error(ERR_JEDEC_DEVICE, detail);
            }
        }
        if (pd >= 0 && !g_preload && g_vec_level[pd] != LV_LOW) {
            /* No ordinary input or clock reaches the sleeping logic.
             * Keep buffered levels, including Z, and clock history. The
             * current vector's input levels remain available for reports. */
            memcpy(g_sig_value, g_power_hold, g_nsyms);
            memcpy(g_sig_out, g_power_hold + g_nsyms, g_nsyms);
            if (g_vec_level[pd] != LV_HIGH) {
                memset(g_reg_state, LV_UNKNOWN, g_nsyms);
                memset(g_reg_prev, LV_UNKNOWN, g_nsyms);
                memset(g_reg_q, LV_UNKNOWN, g_nsyms);
                memset(g_sig_saved, LV_UNKNOWN, g_nsyms);
                memset(g_sig_prev, LV_UNKNOWN, g_nsyms);
                memset(g_reg_before, LV_UNKNOWN, g_nsyms);
            }
            for (int i = 0; i < g_nsyms; i++) {
                if (g_cells[i].kind != 2 && g_cells[i].kind != 3) continue;
                if (!g_sig_out[i] || g_vec_level[pd] != LV_HIGH) {
                    g_sig_out[i] = g_node_level[i] = LV_UNKNOWN;
                }
            }
            if (g_trace_level == 4) {
                results_before_buffers();
                print_vector(0, 1);
            }
            compare_results(1);
            return;
        }
        if (g_preload) {
            copy_values_to_results();
            update_cells(0);
            if (tracing_steps()) {
                print_trace_title("****** Preload ******");
            }
            return;
        }
        clocked = design_has_registers();
        if (tracing_steps() && clocked) {
            print_trace_title("****** Before Clock ******");
        }
        memset(g_sig_out, 0, g_nsyms);
        if (!g_vsima && clocked) {
            hold_changing_clocks();
        }
        if (!g_vsima) {
            eval_pin_cells(PIN_CELLS_COUNTERS, 0);
        }
        settle(1);
        eval_pin_cells(PIN_CELLS_NOT_D, 1);
        settle(1);
        remember_levels();
        if (g_trace_level == 2) {
            compare_results(0);
            print_vector(0, 1);
        }
        if (g_vsima ? design_has_registers() : clocked) {
            if (tracing_steps()) {
                print_trace_title("****** At Clock ******");
            }
            if (!g_vsima) {
                /* clocks start from the level they ended at */
                for (int i = 0; i < g_nsyms; i++) {
                    if (g_sig_is_clock[i] == 1) {
                        g_sig_prev[i] = g_sig_saved[i];
                    }
                }
            }
            eval_pin_cells(PIN_CELLS_ALL, 0);
            settle(1);
            if (g_vsima) {
                for (int i = 0; i < g_nsyms; i++) {
                    if (g_sig_is_clock[i] == 1) {
                        g_sig_prev[i] = g_sig_saved[i];
                    }
                }
            }
            clock_phase(2, g_vsima ? 2 : 1);
            if (tracing_steps()) {
                print_trace_line(NULL, NULL, NULL, 0, 1);
            }
            memset(g_sig_out, 0, g_nsyms);
            if (tracing_steps()) {
                print_trace_title("****** After Clock ******");
            }
            if (g_vsima) {
                settle(3);
            }
            clock_phase(3, 1);
            memcpy(g_sig_saved, g_sig_value, g_nsyms);
            if (tracing_steps()) {
                compare_results(0);
                print_vector(0, 1);
            }
        }
    }
    /* Asynchronous bank preload and reset win over the clock. */
    if (g_sim_on && ((g_options & OPT_FUSEMAP) ? jedec_apply_bank_controls()
                                               : abs_apply_bank_controls())) {
        update_cells(0);
        eval_pin_cells(PIN_CELLS_ALL, 0);
        remember_levels();
        settle(1);
    }
    if (g_trace_level == 4) {
        print_trace_title("\n****** before output buffer ******");
        results_before_buffers();
        print_vector(0, 1);
    }
    compare_results(1);
}

/* -------------------------------------------------------------------------
 * Stuck-at faults (csima only)
 * ------------------------------------------------------------------------- */

/* First fuse number and fuses per row of output `term`. */
static int64_t term_first_fuse(int term, long *step)
{
    int count = dev_section_count(DEV_SEC_NODES);
    for (int i = 0; i < count; i++) {
        const uint8_t *node = dev_node(i);
        if ((int)rd16(node) == term && node[4] == 0x0e) {
            *step = node[0x1b];
            /* Compiled IFL rows interleave AND and OR fuses. JEDEC
             * decoders already store the complete physical stride. */
            if (!(g_options & OPT_FUSEMAP) && dev_header()[0x11] == 3)
                *step += node[0x1c];
            return (int32_t)rd32(node + 10);
        }
    }
    *step = 0;
    return -1;
}

/* The product term row a fault id (fuse number) belongs to, -1 if none. */
int stuck_fault_row(unsigned long id)
{
    for (int i = 0; i < g_nterms; i++) {
        const term_entry_t *t = &g_terms[i];
        if (t->frame != NULL && t->nrows != 0) {
            long step = 0;
            int64_t fuse = term_first_fuse(i, &step);
            if (fuse < 0 || step <= 0) continue;
            for (int r = 0; r < t->nrows; r++) {
                /* JEDEC frames can append a false row for an empty
                 * steered sum. It has no physical fault address. */
                if ((g_options & OPT_FUSEMAP) && t->frame->wa && r >= t->frame->wa) break;
                if ((uint64_t)fuse == id) {
                    return t->first_row + r;
                }
                fuse += step;
            }
        }
    }
    return -1;
}


/* -------------------------------------------------------------------------
 * Register and latch detection
 * ------------------------------------------------------------------------- */
static int is_register_extension(int code)
{
    switch (code) {
    case 0x01: case 0x1b: case 0x1c: case 0x16: case 0x17: case 0x18: case 0x0a: case 0x0b:
    case 0x08: case 0x09: case 0x31: case 0x32: case 0x22: case 0x24: case 0x23: case 0x33:
    case 0x35: case 0x34:
        return 1;
    default:
        return 0;
    }
}

/* Does the design have anything that is clocked? */
int design_has_registers(void)
{
    if (!g_dev_has_class) {
        if (rd16(dev_header() + 0x19) != 0) {
            return 1;
        }
        /* Combinational output modes can still have input latches.
         * The library's output-register count does not describe them. */
        for (int i = 0; g_cells != NULL && i < g_nsyms; i++) {
            const cell_t *c = &g_cells[i];
            if (c->bound && (is_register_extension(c->pin_type) ||
                             is_register_extension(c->node_type))) {
                return 1;
            }
        }
        return 0;
    }
    for (int i = 0; i < g_nsyms; i++) {
        if (is_register_extension(sym_type_code(&g_syms[i]))) {
            return 1;
        }
    }
    return 0;
}

/* Warn about names that have a clock (.ck, .ce, .ckmux,
 * .iock, .lemux) but no register.  The loop counts from 2 but starts at
 * the first symbol, so the last two symbols are never looked at. */
void warn_missing_registers(void)
{
    char name[80] = "";
    int has_register = 0;
    int has_clock = 0;
    for (int i = 0; i + 2 < g_nsyms; i++) {
        const sym_t *s = &g_syms[i];
        int code;
        if (s->kind == 3) {
            /* a variable, such as the ".q.s" REGISTER_SELECT leaves
             * between q.d and q.ck; it would split q's symbols */
            continue;
        }
        if (strcmp(s->name, name) != 0) {
            if (has_clock && !has_register) {
                print_warning_now(ERR_REGISTER_TYPE, name);
            }
            snprintf(name, sizeof(name), "%s", s->name);
            has_register = 0;
            has_clock = 0;
        }
        code = sym_type_code(s);
        if (is_register_extension(code)) {
            has_register = 1;
        }
        if (code == 0x0f || code == 0x1f || code == 0x2a || code == 0x3a || code == 0x2c) {
            has_clock = 1;
        }
    }
    if (has_clock && !has_register) {
        print_warning_now(ERR_REGISTER_TYPE, name);
    }
}
