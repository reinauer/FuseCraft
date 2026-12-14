/*
 * sim_eval - the macrocell models: what a register, latch, output
 * buffer or feedback path of the device does with the values computed from
 * the product terms.
 *
 * Part of the CUPL simulator (see sim.c).
 *
 * Every model is called as eval(sym, pass): pass 0 only propagates, pass 1
 * also applies the asynchronous controls, passes 2 and 3 (clock phases)
 * additionally let a clock edge load the register.  The result (used only
 * for node cells) is non-zero if the output depends on an unstable signal.
 *
 * Slots of the cell state are filled by the init functions in
 * bind.c; -1 means "no such signal".
 */
#include "sim.h"

/* column / row of a logic level in the tables below */
static const uint8_t k_level_index[8] = { 0, 0, 0, 1, 1, 0, 2, 1 };
/* two output enables combined (device header +0x2e = 2 / 3) */
static const uint8_t k_enable_mix_2[9] = { 3, 2, 6, 2, 2, 2, 6, 2, 6 };
static const uint8_t k_enable_mix_3[9] = { 2, 3, 6, 2, 2, 2, 2, 6, 6 };
/* output of a three-state buffer, [value][enable] */
static const uint8_t k_buffer[9] = { LV_HIGHZ, LV_LOW, LV_UNKNOWN, LV_HIGHZ, LV_HIGH, LV_UNKNOWN,
                                     LV_HIGHZ, LV_UNKNOWN, LV_UNKNOWN };

static int level_index(int level)
{
    return k_level_index[level & 7];
}

static int invert(int level)
{
    return (level >= 0 && level < 8) ? k_invert_level[level] : 0;
}

/* Is the control signal in slot value `sym` present and high? */
static int is_high(int sym)
{
    return sym >= 0 && g_sig_value[sym] == LV_HIGH;
}

static int device_polarity(void)
{
    return dev_header()[0x2f];
}

/* Did the clock just make its active edge? */
static int clock_edge(int clock, int polarity)
{
    if (clock < 0) {
        return 0;
    }
    if (polarity == 0x0f && g_sig_prev[clock] == LV_LOW && g_sig_value[clock] == LV_HIGH) {
        return 1;
    }
    if (polarity == 0x27 && g_sig_prev[clock] == LV_HIGH && g_sig_value[clock] == LV_LOW) {
        return 1;
    }
    return 0;
}

/* clock_edge, or the clock resting low. */
static int clock_edge_or_low(int clock, int polarity)
{
    if (clock < 0) {
        return 0;
    }
    if (clock_edge(clock, polarity)) {
        return 1;
    }
    return g_sig_prev[clock] == LV_LOW && g_sig_value[clock] == LV_LOW;
}

enum { LATCH_CLOSED, LATCH_OPEN, LATCH_UNCERTAIN };

/* Missing controls retain their binding's hold policy. A present X or Z
 * can either open or close the latch; VSIMA keeps its legacy hold rule. */
static int latch_gate(int enable, int polarity)
{
    int level;
    if (enable < 0) {
        return 0;
    }
    level = (int8_t)((polarity & SIM_CONTROL_PAD) || g_sig_value[enable] == 0
                    ? g_vec_level[enable] : g_sig_value[enable]);
    polarity &= ~SIM_CONTROL_PAD;
    if (polarity == 0x1d || polarity == 0x0f) {
        if (level == LV_HIGH) return LATCH_OPEN;
        if (level == LV_LOW) return LATCH_CLOSED;
    } else if (polarity == 0x1e || polarity == 0x27) {
        if (level == LV_LOW) return LATCH_OPEN;
        if (level == LV_HIGH) return LATCH_CLOSED;
    } else {
        return LATCH_CLOSED;
    }
    return g_vsima ? LATCH_CLOSED : LATCH_UNCERTAIN;
}

/* The value a register of `sym` loads from symbol `src`. */
static int register_input(int sym, int src)
{
    int level = (int8_t)g_sig_value[src];
    int polarity = device_polarity();
    if (g_cells[sym].true_out == 0) {
        return polarity == 1 ? invert(level) : level;
    }
    return polarity == 2 ? invert(level) : level;
}

/* The level the test vector applies to pin `number`. */
static int vector_level_of_pin(int sym, int number)
{
    if (g_vsima) {
        /* vsima: by name, the first column that gives a level */
        int level = LV_UNKNOWN;
        for (int i = 0; i < g_value_count && level == LV_UNKNOWN; i++) {
            const order_t *o = &g_order[i];
            const sym_t *s = &g_syms[o->sym_index];
            if (strcmp(g_syms[sym].name, s->name) == 0) {
                if (o->value == T_VAL_0) {
                    level = (s->flags & 0x10) ? LV_HIGH : LV_LOW;
                } else if (o->value == T_VAL_1) {
                    level = (s->flags & 0x10) ? LV_LOW : LV_HIGH;
                }
            }
        }
        return level;
    }
    for (int i = 0; i < g_value_count; i++) {
        const order_t *o = &g_order[i];
        if (o->pin == number) {
            if (o->value == T_VAL_0) {
                return o->positive ? LV_LOW : LV_HIGH;
            }
            if (o->value == T_VAL_1) {
                return o->positive ? LV_HIGH : LV_LOW;
            }
            return LV_UNKNOWN;
        }
    }
    return LV_UNKNOWN;
}

/* Whether the test vector gives pin `number` the value X, an unknown
 * level that it drives. */
static int vector_drives_pin_unknown(int sym, int number)
{
    for (int i = 0; i < g_value_count; i++) {
        const order_t *o = &g_order[i];
        if ((g_vsima ? strcmp(g_syms[sym].name, g_syms[o->sym_index].name) == 0 : o->pin == number) &&
            o->value == T_VAL_X) {
            return 1;
        }
    }
    return 0;
}

/* Combine two output enable signals with one of the k_enable_mix tables. */
static int mix_enables(const uint8_t *table, int second, int first)
{
    int a = first < 0 ? LV_UNKNOWN : (int8_t)g_sig_value[first];
    int b = second < 0 ? LV_UNKNOWN : (int8_t)g_sig_value[second];
    return table[level_index(b) * 3 + level_index(a)];
}

/* Pass `value` through the output buffer of `sym`, which is enabled by a
 * pin, by a product term or by a second enable. */
static int buffer_output(int sym, int value, int oe_pin, int oe_term, int oe_second)
{
    int mode = -1;
    int first = -1;
    int enable;
    int buffer = g_vsima ? -1 : g_cells[sym].buffer_control;
    if (buffer >= 0 && value != LV_LOW) {
        int choice = g_sig_value[buffer];
        if (choice == LV_LOW && value == LV_HIGH) value = LV_HIGHZ;
        else if (choice != LV_HIGH) value = LV_UNKNOWN;
    }
    if (oe_pin >= 0) {
        first = oe_pin;
        mode = 0;
    } else if (oe_term >= 0) {
        first = oe_term;
        mode = 1;
    }
    if (oe_second >= 0 && !g_vsima) {
        mode = 2;
    }
    switch (mode) {
    case -1:
        enable = LV_HIGH;
        break;
    case 0: {
        const sym_t *s = &g_syms[first];
        if (g_vsima) {
            /* vsima: an enable tied to ground or VCC */
            if (s->pin_rec >= 0 && g_dev_has_class && strcmp(s->name, "_gnd") == 0) {
                enable = LV_LOW;
            } else if (s->pin_rec >= 0 && g_dev_has_class && strcmp(s->name, "_vcc") == 0) {
                enable = LV_HIGH;
            } else if (s->pin_rec >= 0 && !g_dev_has_class && dev_pin(s->pin_rec)[PIN_KIND] == 2) {
                enable = LV_LOW;
            } else if (s->pin_rec >= 0 && !g_dev_has_class && dev_pin(s->pin_rec)[PIN_KIND] == 3) {
                enable = LV_HIGH;
            } else {
                enable = (int8_t)g_sig_value[first];
            }
        } else if (s->pin_rec < 0) {
            enable = (int8_t)g_sig_value[first];
            if (node_kind_default(dev_node(s->node_rec)[5]) == 0) {
                enable = invert(enable);
            }
        } else if (dev_pin(s->pin_rec)[PIN_KIND] == 2) {
            enable = LV_LOW;
        } else if (dev_pin(s->pin_rec)[PIN_KIND] == 3) {
            enable = LV_HIGH;
        } else {
            enable = (int8_t)g_sig_value[first];
        }
        break;
    }
    case 1:
        enable = (int8_t)g_vec_level[first];
        if (g_vsima) {
            if (g_syms[first].pin_rec >= 0 && (g_syms[first].flags & 0x10)) {
                enable = invert(enable);
            }
        } else if (dev_header()[0x2e] != 4) {
            enable = invert(enable);
        }
        break;
    default:
        if (dev_header()[0x2e] == 2) {
            enable = mix_enables(k_enable_mix_2, oe_second, first);
        } else if (dev_header()[0x2e] == 3) {
            enable = mix_enables(k_enable_mix_3, oe_second, first);
        } else {
            enable = LV_HIGH;
            report_error(0x40b, "");
        }
        break;
    }
    if (!g_vsima && g_cells[sym].prom_enable_count > 0) {
        enable = LV_HIGH;
        for (int i = 0; i < g_cells[sym].prom_enable_count; i++) {
            int source = g_cells[sym].prom_enables[i];
            int level = g_sig_value[source];
            if (g_syms[source].pin_rec >= 0) {
                int kind = dev_pin(g_syms[source].pin_rec)[PIN_KIND];
                if (kind == 2) level = LV_LOW;
                else if (kind == 3) level = LV_HIGH;
            }
            if (level == LV_LOW) {
                enable = LV_LOW;
                break;
            }
            if (level != LV_HIGH) enable = LV_UNKNOWN;
        }
    }
    /* Set from the generated ECL description, for absolute files too. */
    int ecl_mask = g_cells[sym].model_mask_low;
    if (!g_vsima && ecl_mask) {
        /* These ECL outputs use Q AND enable, not a tristate buffer.
         * A low operand dominates even when the other is unknown. */
        if (enable == LV_LOW || value == LV_LOW) return LV_LOW;
        return enable == LV_HIGH && value == LV_HIGH ? LV_HIGH : LV_UNKNOWN;
    }
    if (value == LV_HIGHZ && buffer >= 0) return LV_HIGHZ;
    return (int8_t)k_buffer[level_index(enable) + level_index(value) * 3];
}

/* PAL32VX10 bypass selects D before both the registered polarity mux
 * and the inverting pad driver. It never changes retained Q. An unknown
 * control has a known result only when both mux inputs agree. */
static int bypass_output(int sym, int registered_output)
{
    const cell_t *cell = &g_cells[sym];
    int control = cell->bypass_control;
    if (control < 0) return registered_output;
    int data = invert(register_input(sym, cell->node_state->s[0]));
    int select = g_sig_value[control];
    if (select == LV_HIGH) return data;
    if (select == LV_LOW || data == registered_output) return registered_output;
    return LV_UNKNOWN;
}

/* Observation changes only the pad path, before its output enable.
 * Dedicated Q feedback and retained register state remain independent. */
static int observed_output(int sym, int ordinary)
{
    const cell_t *c = &g_cells[sym];
    if (c->observe_control < 0) return ordinary;
    int select = g_sig_value[c->observe_control];
    int observed = c->observe_register < 0 ? LV_UNKNOWN :
                   invert(g_reg_state[c->observe_register]);
    if (select == LV_HIGH) return observed;
    if (select == LV_LOW || ordinary == observed) return ordinary;
    return LV_UNKNOWN;
}

/* Drive the pin of node `sym` with `value` (the state of its register if
 * `registered`), and feed the result back into the array. */
static int drive_output(int sym, int registered, int value, int oe_pin, int oe_term, int oe_second)
{
    const cell_t *c = &g_cells[sym];
    const sym_t *s = &g_syms[sym];
    int polarity = device_polarity();
    int out, pin_level, kind, feedback = 0, skip = 0;
    if (value < 0) {
        return 0;
    }
    g_node_level[sym] = (uint8_t)value;
    for (int alias = c->register_alias; alias != 0; alias = g_cells[alias].register_alias) {
        /* Aliases tap Q before the output inverter and enable buffer. */
        int feedback = value;
        if (!g_vsima && rd32(dev_header() + 0x15) == 163164 &&
            (g_syms[alias].flags & 0x10)) feedback = invert(feedback);
        g_node_level[alias] = (uint8_t)value;
        g_sig_out[alias] = g_sig_value[alias] = (uint8_t)feedback;
        set_input_value(feedback, alias);
    }
    if (g_vsima && dev_header()[0x12] == 10 && c->node_type == 0x1b && c->true_out == 0) {
        out = invert(value);
    } else if (c->true_out == 0) {
        out = (polarity == 0 || !registered || polarity == 2) ? invert(value) : value;
    } else {
        out = (polarity == 2 && registered) ? invert(value) : value;
    }
    int registered_output = out;
    if (registered) out = bypass_output(sym, out);
    pin_level = buffer_output(sym, observed_output(sym, out),
                              oe_pin, oe_term, oe_second);
    if (s->pin_rec < 0) {
        kind = -1;
    } else if (!g_vsima || (!g_dev_has_class && s->pin != 0)) {
        kind = dev_pin(s->pin_rec)[PIN_KIND];
    } else if (c->node_type == 0 || c->node_type == 0x25 || c->node_type == 0x33 || c->node_type == 0x34) {
        kind = 7;
    } else {
        kind = 0x0b;
    }
    if (g_feedback_sym[sym] == 0) {
        return pin_level;
    }
    if ((c->observe_control >= 0 && !registered) ||
        (!g_vsima && c->node_type == 1 && c->number >= 14 &&
         c->number <= 17 && strcmp(g_device_name, "p23s8") == 0 &&
         dev_header()[8] == 20 && rd32(dev_header() + 0x15) == 6234)) {
        /* These PAL23S8 outputs feed back from the selected physical
         * pad. An undriven disabled pad has no known logic level. */
        feedback = pin_level == LV_HIGHZ ?
                   vector_level_of_pin(sym, c->number) : pin_level;
    } else if (registered && c->bypass_control >= 0) {
        /* This output mux leaves the dedicated register path intact,
         * including when OE disables the physical pad. */
        feedback = registered_output;
    } else if (!g_vsima && c->node_type == 0x15 &&
        (rd32(dev_header() + 0x15) == 3210 || rd32(dev_header() + 0x15) == 3274 ||
         (rd32(dev_header() + 0x15) == 2056 && strcmp(g_device_name, "p16ra8") == 0))) {
        /* The register has no separate array feedback. A disabled pad
         * reads its external drive, or unknown when it is undriven. */
        feedback = pin_level == LV_HIGHZ ? vector_level_of_pin(sym, c->number) : pin_level;
    } else if (!g_vsima && !registered && pin_level == LV_HIGHZ &&
        (c->buffer_control >= 0 || rd32(dev_header() + 0x15) == 2226)) {
        /* Restore the external drive explicitly: an earlier settling
         * pass may have overwritten this pin's input plane. */
        feedback = vector_level_of_pin(sym, c->number);
    } else if (kind == 7 || kind == 0x10) {
        if (pin_level != LV_HIGHZ) {
            feedback = pin_level;
        } else if (g_vec_level[sym] == LV_HIGH || g_vec_level[sym] == LV_LOW) {
            skip = 1;
        } else {
            feedback = registered ? LV_HIGH : LV_UNKNOWN;
        }
    } else if (kind == 0x0b || kind == 0x17) {
        if (c->node_type == 0) {
            if (pin_level != LV_HIGHZ) {
                feedback = pin_level;
            } else if (g_sig_hiz[sym] == T_VAL_Z) {
                feedback = registered ? LV_HIGH : LV_UNKNOWN;
            } else {
                skip = 1;
            }
        } else if (c->node_type == 0x0d) {
            feedback = LV_UNKNOWN;
        } else {
            feedback = out;
        }
    } else {
        feedback = (out == 0) ? LV_UNKNOWN : out;
    }
    if (!skip) {
        if (c->true_fb != 1 && (c->node_type != 0x26 || dev_header()[0x30] != 1)) {
            feedback = invert(feedback);
        }
        set_input_value(feedback, (int16_t)g_feedback_sym[sym]);
    }
    return pin_level;
}

/* PLS155/157/159 specify Q=1 with preset and reset both asserted. Keep
 * their priority separate from cells whose reset dominates preset. */
static int pls_sequencer_controls(uint8_t *state, int reset, int preset,
                                  int clocked, int *unstable)
{
    const uint8_t *header = dev_header();
    if (g_vsima || (strcmp(g_device_name, "f155") &&
                    strcmp(g_device_name, "f157") &&
                    strcmp(g_device_name, "f159")) ||
        header[0x08] != 20 || header[0x11] != 3 ||
        rd32(header + 0x15) != 2108)
        return -1;
    int p = preset < 0 ? LV_LOW : g_sig_value[preset];
    int r = reset < 0 ? LV_LOW : g_sig_value[reset];
    /* Zero marks a control term that has not been evaluated this pass. */
    if (!p || !r || (p == LV_LOW && r == LV_LOW)) return 0;
    if (p == LV_HIGH) {
        *state = LV_HIGH;
    } else if (r == LV_HIGH) {
        *state = p == LV_LOW ? LV_LOW : LV_UNKNOWN;
    /* At a clock edge an ambiguous control may override the data
     * candidate, which is not available here. Keep that case unknown. */
    } else if (clocked || (p != LV_LOW && r != LV_LOW) ||
               (p != LV_LOW && *state != LV_HIGH) ||
               (r != LV_LOW && *state != LV_LOW)) {
        *state = LV_UNKNOWN;
    }
    if (unstable) {
        *unstable = (preset >= 0 ? g_sig_unstable[preset] : 0) |
                    (reset >= 0 ? g_sig_unstable[reset] : 0);
    }
    return 1;
}

/* The asynchronous part shared by most registers: reset, preset, and an
 * optional further reset.  Returns 1 if one of them was active. */
static int async_controls(uint8_t *state, int reset, int preset, int extra_reset, int *unstable)
{
    int handled = pls_sequencer_controls(state, reset, preset, 0, unstable);
    if (handled >= 0) return handled;
    if (is_high(reset)) {
        *state = LV_LOW;
        if (unstable != NULL) {
            *unstable = (int8_t)g_sig_unstable[reset];
        }
        return 1;
    }
    if (is_high(preset)) {
        *state = LV_HIGH;
        if (unstable != NULL) {
            *unstable = (int8_t)g_sig_unstable[preset];
        }
        return 1;
    }
    if (is_high(extra_reset)) {
        *state = LV_LOW;
        if (unstable != NULL) {
            *unstable = (int8_t)g_sig_unstable[extra_reset];
        }
        return 1;
    }
    return 0;
}

/* The synchronous overrides checked at a clock edge, in priority order.
 * Returns 1 if one of them set the state. */
static int clocked_controls(uint8_t *state, int reset, int preset, int sync_preset, int sync_reset,
                            int extra_reset)
{
    int handled = pls_sequencer_controls(state, reset, preset, 1, NULL);
    if (handled > 0) return 1;
    if (is_high(reset)) {
        *state = LV_LOW;
    } else if (is_high(preset)) {
        *state = LV_HIGH;
    } else if (is_high(sync_preset)) {
        *state = LV_HIGH;
    } else if (is_high(sync_reset)) {
        *state = LV_LOW;
    } else if (is_high(extra_reset)) {
        *state = LV_LOW;
    } else {
        return 0;
    }
    return 1;
}

/* Apply each branch's existing control priority before merging an
 * uncertain gate. Synchronous overrides belong only to the load branch. */
static void uncertain_latch(uint8_t *state, int held, int sampled,
                            int reset, int preset, int sync_preset,
                            int sync_reset, int extra_reset, int *unstable)
{
    uint8_t hold = (uint8_t)held;
    uint8_t load = (uint8_t)sampled;
    async_controls(&hold, reset, preset, extra_reset, unstable);
    clocked_controls(&load, reset, preset, sync_preset, sync_reset,
                     extra_reset);
    *state = hold == load ? hold : LV_UNKNOWN;
}

/* vsima: reset and preset active together leave the register undefined. */
static int both_high_vsima(int reset, int preset)
{
    return g_vsima && is_high(reset) && is_high(preset);
}

static void check_node_type(int sym, int a, int b, int c, int code, const char *name)
{
    int t = g_cells[sym].node_type;
    if (t != a && t != b && t != c) {
        fatal_error(code, name);
    }
}

static void check_pin_type(int sym, int type, int code, const char *name)
{
    if (g_cells[sym].pin_type != type) {
        fatal_error(code, name);
    }
}

/* combinational output (node types 0, 0x0d, 0x30) */
int eval_combinational(int sym, int pass)
{
    const int *s = g_cells[sym].node_state->s;
    if (pass == 2) {
        return 0;
    }
    check_node_type(sym, 0, 0x30, 0x0d, 0x408, VTEXT("", "combinatorial output evaluation"));
    g_sig_out[sym] = (uint8_t)drive_output(sym, 0, (int8_t)g_sig_value[s[0]], s[1], s[2], s[3]);
    return (int8_t)g_sig_unstable[sym];
}

/* D register at an input pin (pin type 0x17) */
int eval_input_register(int sym, int pass)
{
    const int *s = g_cells[sym].pin_state->s;
    uint8_t *q = &g_reg_q[s[1]];
    check_pin_type(sym, 0x17, 0x407, VTEXT("di", "d-type input evaluation"));
    if (g_vsima && clock_edge(s[10], s[12])) {
        *q = g_pin_reg_input[s[0]];
    }
    if (both_high_vsima(s[6], s[7])) {
        *q = LV_UNKNOWN;
    } else if (g_dev_is_7c33x && is_high(s[6]) && is_high(s[7])) {
        *q = g_pin_reg_input[s[0]];
    } else if (!clock_edge(s[10], s[12])) {
        if (pass != 0) {
            async_controls(q, s[6], s[7], -1, NULL);
        }
    } else if (pass > 1) {
        if (!clocked_controls(q, s[6], s[7], s[9], s[8], s[13])) {
            *q = g_pin_reg_input[s[0]];
        }
    }
    set_input_from_reg(s[1], s[0]);
    return 0;
}

/* latch at an input pin (pin type 0x18) */
int eval_input_latch(int sym, int pass)
{
    const int *s = g_cells[sym].pin_state->s;
    uint8_t *q = &g_reg_q[s[1]];
    check_pin_type(sym, 0x18, 0x407, VTEXT("dl", "l-type input evaluation"));
    unsigned fuses = rd32(dev_header() + 0x15);
    if (!g_vsima && (fuses == 2226 || fuses == 2443)) {
        /* PAL19T latches are transparent low; HD latches are transparent
         * high. An unknown enable merges the sampled and held values. */
        int transparent = fuses == 2443 ? LV_LOW : LV_HIGH;
        int held = fuses == 2443 ? LV_HIGH : LV_LOW;
        if (pass != 0) {
            int enable = s[10] < 0 ? LV_UNKNOWN : g_vec_level[s[10]];
            int value = g_pin_reg_input[s[0]];
            if (value != LV_LOW && value != LV_HIGH) value = LV_UNKNOWN;
            if (enable == transparent) *q = (uint8_t)value;
            else if (enable != held && *q != value) *q = LV_UNKNOWN;
        }
        set_input_from_reg(s[1], s[0]);
        return 0;
    }
    int gate = latch_gate(s[10], s[11]);
    if (both_high_vsima(s[6], s[7])) {
        *q = LV_UNKNOWN;
    } else if (g_dev_is_7c33x && is_high(s[6]) && is_high(s[7])) {
        *q = g_pin_reg_input[s[0]];
    } else if (gate == LATCH_UNCERTAIN && pass > 1) {
        uncertain_latch(q, *q, g_pin_reg_input[s[0]], s[6], s[7],
                        s[9], s[8], -1, NULL);
    } else if (gate != LATCH_OPEN) {
        if (pass != 0) {
            async_controls(q, s[6], s[7], -1, NULL);
        }
    } else if (pass > 1) {
        if (!clocked_controls(q, s[6], s[7], s[9], s[8], -1)) {
            *q = g_pin_reg_input[s[0]];
        }
    }
    set_input_from_reg(s[1], s[0]);
    return 0;
}

/* An unknown enable merges the held and clocked states. Resets and presets
 * are handled before this selection and are independent of clock enable. */
static int enabled_register_value(int sym, int held, int clocked)
{
    int enable = g_cells[sym].clock_enable;
    if (enable < 0 || g_sig_value[enable] == LV_HIGH) {
        return clocked;
    }
    if (g_sig_value[enable] == LV_LOW || held == clocked) {
        return held;
    }
    return LV_UNKNOWN;
}

/* D flip-flop (node type 0x15) */
int eval_d(int sym, int pass)
{
    const int *s = g_cells[sym].node_state->s;
    uint8_t *state = &g_reg_state[s[1]];
    int unstable = 0;
    int edge = clock_edge(s[10], s[12]);
    unsigned fuses = rd32(dev_header() + 0x15);
    int bypass_mux = !g_vsima && (fuses == 3210 || fuses == 3274 ||
        (fuses == 2056 && strcmp(g_device_name, "p16ra8") == 0));
    int bypass = is_high(s[6]) && is_high(s[7]);
    check_node_type(sym, 0x15, 0x15, 0x15, 0x407, VTEXT("dt", "d-type output evaluation"));
    if ((!edge && pass != 0) || (edge && pass > 1)) {
        if (bypass) {
            /* RA8 and RA10 select D through a bypass mux. Simultaneous reset
             * and preset do not specify a stored Q on release. */
            *state = bypass_mux ? LV_UNKNOWN : (uint8_t)register_input(sym, s[0]);
            unstable = (int8_t)g_sig_unstable[s[0]];
        } else if (!edge) {
            if (!async_controls(state, s[6], s[7], g_vsima ? -1 : s[13], &unstable)) {
                unstable = (int8_t)g_sig_unstable[s[1]];
            }
        } else if (is_high(s[6])) {
            *state = LV_LOW;
        } else if (is_high(s[7])) {
            *state = LV_HIGH;
        } else if (!g_vsima && is_high(s[13])) {
            *state = LV_HIGH;       /* deliberate: the same signal resets when there is no edge */
        } else {
            *state = (uint8_t)enabled_register_value(sym, *state, register_input(sym, s[0]));
        }
    }
    int output = bypass_mux && bypass ? register_input(sym, s[0]) : (int8_t)*state;
    g_sig_out[sym] = (uint8_t)drive_output(sym, 1, output, s[2], s[3], s[4]);
    return unstable;
}

/* D flip-flop with optional second clock (node type 1) */
int eval_d_feedback(int sym, int pass)
{
    const int *s = g_cells[sym].node_state->s;
    uint8_t *state = &g_reg_state[s[1]];
    int unstable = 0;
    check_node_type(sym, 1, 1, 1, 0x407, VTEXT("df", "d-type output evaluation"));
    if (both_high_vsima(s[6], s[7])) {
        *state = LV_UNKNOWN;
    } else if (g_dev_is_7c33x && is_high(s[6]) && is_high(s[7])) {
        *state = (uint8_t)register_input(sym, s[0]);
    } else {
        int edge;
        g_reg_before[s[1]] = *state;
        if (s[11] == -1 || g_vsima) {
            edge = clock_edge(s[10], s[12]);
        } else {
            edge = (clock_edge(s[10], s[12]) & clock_edge_or_low(s[11], s[12])) |
                   (clock_edge_or_low(s[10], s[12]) & clock_edge(s[11], s[12]));
        }
        if (!edge) {
            if (pass != 0 && !async_controls(state, s[6], s[7], s[13], &unstable)) {
                unstable = (int8_t)g_sig_unstable[s[1]];
            }
        } else if (pass > 1) {
            if (!clocked_controls(state, s[6], s[7], s[9], s[8], g_vsima ? -1 : s[13])) {
                *state = (uint8_t)enabled_register_value(sym, *state, register_input(sym, s[0]));
            }
        }
    }
    g_sig_out[sym] = (uint8_t)drive_output(sym, 1, (int8_t)*state, s[2], s[3], -1);
    return unstable;
}

/* D flip-flop with clock enable (node type 0x16) */
int eval_d_enable(int sym, int pass)
{
    const int *s = g_cells[sym].node_state->s;
    const cell_t *c = &g_cells[sym];
    const uint8_t *hdr = dev_header();
    uint8_t *state = &g_reg_state[s[1]];
    int swapped = hdr[0x2f] == 2 && (int16_t)rd16(hdr + 8) < (int16_t)c->number;   /* csima only */
    int unstable = 0;
    int edge;
    check_node_type(sym, 0x16, 0x16, 0x16, 0x407, VTEXT("de", "de-type output evaluation"));
    if (g_vsima) {
        swapped = 0;
    }
    if (both_high_vsima(s[7], s[8])) {
        *state = LV_UNKNOWN;
        g_sig_out[sym] = (uint8_t)drive_output(sym, 1, (int8_t)*state, s[3], s[4], -1);
        return 0;
    }
    g_reg_before[s[1]] = *state;
    edge = clock_edge(s[11], s[12]);
    if (!edge) {
        if (pass != 0) {
            if (is_high(s[7])) {
                *state = swapped ? LV_HIGH : LV_LOW;
                unstable = (int8_t)g_sig_unstable[s[7]];
            } else if (is_high(s[8])) {
                *state = swapped ? LV_LOW : LV_HIGH;
                unstable = (int8_t)g_sig_unstable[s[8]];
            } else if (!g_vsima && is_high(s[13])) {
                *state = LV_LOW;
                unstable = (int8_t)g_sig_unstable[s[13]];
            } else {
                unstable = (int8_t)g_sig_unstable[s[1]];
            }
        }
    } else if (pass > 1) {
        if (is_high(s[7])) {
            *state = (swapped && c->true_out == 0) ? LV_HIGH : LV_LOW;
        } else if (is_high(s[8])) {
            *state = (swapped && c->true_out == 0) ? LV_LOW : LV_HIGH;
        } else if (is_high(s[10])) {
            *state = LV_HIGH;
        } else if (is_high(s[9])) {
            *state = LV_LOW;
        } else if (!g_vsima && is_high(s[13])) {
            *state = LV_LOW;
        } else if (s[2] == -1) {
            *state = (uint8_t)register_input(sym, s[0]);
        } else if (g_sig_value[s[2]] != LV_LOW) {
            if (g_sig_value[s[2]] == LV_HIGH) {
                *state = (uint8_t)register_input(sym, s[0]);
            } else if (g_vsima && g_sig_value[s[2]] != LV_UNKNOWN) {
                /* vsima: only an unknown enable makes the state unknown */
            } else if (*state == LV_LOW && g_reg_state[s[0]] == LV_LOW) {
                *state = LV_LOW;
            } else {
                *state = LV_UNKNOWN;
            }
        }
    }
    g_sig_out[sym] = (uint8_t)drive_output(sym, 1, (int8_t)*state, s[3], s[4], -1);
    return unstable;
}

/* SR (node type 8) and JK (node type 10) flip-flops;
 * slot 0 is S / J, slot 1 is R / K. */
static int eval_sr_jk(int sym, int pass, int jk)
{
    const int *s = g_cells[sym].node_state->s;
    uint8_t *state = &g_reg_state[s[2]];
    int unstable = 0;
    int edge;
    if (both_high_vsima(s[6], s[7])) {
        *state = LV_UNKNOWN;
        g_sig_out[sym] = (uint8_t)drive_output(sym, 0, (int8_t)*state, s[3], s[4], -1);
        return 0;
    }
    if (g_vsima) {
        g_reg_before[s[2]] = *state;
    }
    edge = clock_edge(s[10], s[11]);
    if (!edge) {
        if (pass != 0 && !async_controls(state, s[6], s[7], -1, &unstable)) {
            unstable = (int8_t)g_sig_unstable[s[2]];
        }
    } else if (pass > 1 && !clocked_controls(state, s[6], s[7], s[9], s[8], -1)) {
        int set = (int8_t)g_sig_value[s[0]];
        int reset = (int8_t)g_sig_value[s[1]];
        if (set == LV_LOW) {
            if (reset == LV_HIGH) {
                *state = LV_LOW;
            } else if (reset == LV_UNKNOWN && *state != LV_LOW) {
                *state = LV_UNKNOWN;
            }
        } else if (set == LV_HIGH) {
            if (reset == LV_LOW) {
                *state = LV_HIGH;
            } else if (!jk) {
                if (reset == LV_HIGH || reset == LV_UNKNOWN) {
                    *state = LV_UNKNOWN;
                }
            } else if (reset == LV_HIGH) {
                *state = (uint8_t)invert((int8_t)*state);
            } else if (reset == LV_UNKNOWN) {
                *state = (*state == LV_LOW) ? LV_HIGH : LV_UNKNOWN;
            }
        } else if (set == LV_UNKNOWN) {
            if (reset == LV_LOW) {
                if (*state != LV_HIGH) {
                    *state = LV_UNKNOWN;
                }
            } else if (!jk) {
                if (reset == LV_HIGH || reset == LV_UNKNOWN) {
                    *state = LV_UNKNOWN;
                }
            } else if (reset == LV_HIGH) {
                *state = (*state == LV_HIGH) ? LV_LOW : LV_UNKNOWN;
            } else if (reset == LV_UNKNOWN) {
                *state = LV_UNKNOWN;
            }
        }
    }
    g_sig_out[sym] = (uint8_t)drive_output(sym, 0, (int8_t)*state, s[3], s[4], -1);
    return unstable;
}

int eval_sr(int sym, int pass)
{
    check_node_type(sym, 8, 8, 8, 0x407, VTEXT("sr", "sr-type output evaluation"));
    return eval_sr_jk(sym, pass, 0);
}

int eval_jk(int sym, int pass)
{
    check_node_type(sym, 10, 10, 10, 0x407, VTEXT("jk", "jk-type output evaluation"));
    return eval_sr_jk(sym, pass, 1);
}

/* The next state of a T register: toggle if `t` is high. */
static int toggle(int t, int state)
{
    if (t == LV_HIGH) {
        if (state == LV_LOW) {
            return LV_HIGH;
        }
        if (state == LV_HIGH) {
            return LV_LOW;
        }
        return state;
    }
    if (t == LV_UNKNOWN) {
        return LV_UNKNOWN;
    }
    return state;
}

/* Polarity correction applied to the state of a T register after it
 * toggled. */
static int toggle_polarity(int sym, int state)
{
    int polarity = device_polarity();
    if (state == LV_UNKNOWN || g_vsima) {
        return state;
    }
    if ((g_cells[sym].true_out == 0 && polarity == 1) || (g_cells[sym].true_out != 0 && polarity == 2)) {
        return invert(state);
    }
    return state;
}

/* T flip-flop (node type 0x1b) */
int eval_t(int sym, int pass)
{
    const int *s = g_cells[sym].node_state->s;
    uint8_t *state = &g_reg_state[s[1]];
    int unstable = 0;
    int edge;
    int extra = g_vsima ? -1 : s[12];
    check_node_type(sym, 0x1b, 0x1b, 0x1b, 0x407, VTEXT("tf", "t-type output evaluation"));
    if (both_high_vsima(s[6], s[7])) {
        *state = LV_UNKNOWN;
        g_sig_out[sym] = (uint8_t)drive_output(sym, 1, (int8_t)*state, s[2], s[3], -1);
        return 0;
    }
    g_reg_before[s[1]] = *state;
    edge = clock_edge(s[10], s[11]);
    if (!edge) {
        if (pass != 0 && !async_controls(state, s[6], s[7], extra, &unstable)) {
            unstable = (int8_t)g_sig_unstable[s[1]];
        }
    } else if (pass > 1 && !clocked_controls(state, s[6], s[7], s[9], s[8], extra)) {
        int next = toggle((int8_t)g_sig_value[s[0]], (int8_t)*state);
        next = toggle_polarity(sym, next);
        *state = (uint8_t)enabled_register_value(sym, *state, next);
    }
    g_sig_out[sym] = (uint8_t)drive_output(sym, 1, (int8_t)*state, s[2], s[3], -1);
    return unstable;
}

/* latch (node type 0x1c) */
int eval_latch(int sym, int pass)
{
    const int *s = g_cells[sym].node_state->s;
    uint8_t *state = &g_reg_state[s[1]];
    int unstable = 0;
    int gate;
    check_node_type(sym, 0x1c, 0x1c, 0x1c, 0x407, VTEXT("lt", "l-type output evaluation"));
    if (both_high_vsima(s[6], s[7])) {
        *state = LV_UNKNOWN;
        g_sig_out[sym] = (uint8_t)drive_output(sym, 1, (int8_t)*state, s[2], s[3], -1);
        return 0;
    }
    if (g_latch_settling && pass != 0) *state = g_latch_held[s[1]];
    g_reg_before[s[1]] = *state;
    gate = latch_gate(s[10], s[11]);
    if (s[13] >= 0) {
        int common = latch_gate(s[13], 0x1e);
        if (gate == LATCH_CLOSED || common == LATCH_CLOSED)
            gate = LATCH_CLOSED;
        else if (gate == LATCH_UNCERTAIN || common == LATCH_UNCERTAIN)
            gate = LATCH_UNCERTAIN;
    }
    if (pass != 0) {
        if (gate == LATCH_UNCERTAIN) {
            if (g_latch_settling) {
                uncertain_latch(state, *state, register_input(sym, s[0]),
                                s[6], s[7], s[9], s[8], s[12], &unstable);
            } else {
                /* Data may still describe the preceding clock phase. */
                async_controls(state, s[6], s[7], s[12], &unstable);
            }
        } else if (gate == LATCH_CLOSED) {
            if (!async_controls(state, s[6], s[7], s[12], &unstable)) {
                unstable = (int8_t)g_sig_unstable[s[1]];
            }
        } else if (!clocked_controls(state, s[6], s[7], s[9], s[8], g_vsima ? -1 : s[12])) {
            *state = (uint8_t)register_input(sym, s[0]);
        }
    }
    g_sig_out[sym] = (uint8_t)drive_output(sym, 1, (int8_t)*state, s[2], s[3], s[4]);
    return unstable;
}

/* internal feedback (pin type 0x26) */
int eval_internal_feedback(int sym, int pass)
{
    const int *s = g_cells[sym].pin_state->s;
    (void)pass;
    check_pin_type(sym, 0x26, 0x408, VTEXT("", "internal feedback evaluation"));
    if (g_vsima) {
        /* vsima: corrects the polarity of an inverted output */
        int node = find_feedback_node(sym);
        int polarity = device_polarity();
        int level = (int8_t)g_sig_value[s[0]];
        if (node >= 0 && g_cells[node].true_out == 0 && (polarity == 2 || polarity == 1) && dev_header()[0x30] == 0) {
            level = invert(level);
        }
        set_input_value(level, sym);
    } else {
        int level = (int8_t)g_sig_value[s[0]];
        if (!(g_options & OPT_FUSEMAP) && strcmp(g_device_name, "p18n8") == 0) {
            /* The .int pin record swaps the raw product's literal
             * columns. ABS terms therefore name the inverted product. */
            level = invert(level);
        }
        set_input_value(level, sym);
    }
    g_sig_out[s[0]] = g_sig_value[s[0]];
    return (int8_t)g_sig_unstable[sym];
}

/* Feed the level at an I/O pin back: when the buffer is off, the level the
 * test vector applies to the pin; when the vector does not drive it, the
 * level a pin keeper holds (unknown without one). */
static void feed_back_pin(int sym, int pin_level)
{
    int level = pin_level;
    if (pin_level == LV_HIGHZ) {
        level = vector_level_of_pin(sym, g_cells[sym].number);
        if (level != LV_HIGH && level != LV_LOW) {
            level = g_pin_keeper && !vector_drives_pin_unknown(sym, g_cells[sym].number) ?
                    (int8_t)g_pad_kept[sym] : LV_UNKNOWN;
        }
    }
    if (g_pin_keeper && (level == LV_HIGH || level == LV_LOW)) {
        g_pad_kept[sym] = (uint8_t)level;
    }
    set_input_value(level, sym);
}

/* I/O pin (pin type 0x25) */
int eval_io(int sym, int pass)
{
    const int *s = g_cells[sym].pin_state->s;
    int node = find_feedback_node(sym);
    int true_out = node >= 0 ? g_cells[node].true_out : 0;
    int polarity = device_polarity();
    int value, pin_level;
    (void)pass;
    check_pin_type(sym, 0x25, 0x408, VTEXT("", "pin feedback evaluation"));
    if (node != -1 && g_cells[node].node_type != 0) {
        value = (int8_t)(g_vsima ? g_sig_out[s[0]] : g_reg_state[s[0]]);
        if (!g_vsima && g_cells[node].node_type == 0x15 &&
            (rd32(dev_header() + 0x15) == 3210 || rd32(dev_header() + 0x15) == 3274 ||
             (rd32(dev_header() + 0x15) == 2056 && strcmp(g_device_name, "p16ra8") == 0))) {
            /* Both asynchronous controls select the RA8/RA10 bypass mux.
             * Its output remains defined even when retained Q is not. */
            value = (int8_t)g_node_level[node];
        }
        if (true_out == 0) {
            if (polarity == 0 || polarity == 2) {
                value = invert(value);
            }
        } else if (polarity == 2) {
            value = invert(value);
        }
        value = bypass_output(node, value);
    } else {
        value = (int8_t)g_sig_value[s[0]];
        if (true_out == 0) {
            value = invert(value);
        }
    }
    if (node >= 0) value = observed_output(node, value);
    pin_level = buffer_output(sym, value, s[1], s[2], s[3]);
    feed_back_pin(sym, pin_level);
    g_sig_out[sym] = (uint8_t)pin_level;
    return 0;
}

/* register in the feedback path (pin types
 * 0x22 D, 0x23 latch, 0x24 T).  If the node itself is that kind of
 * register, its state is used. */
static int eval_feedback_register(int sym, int pass, int pin_type, int node_type, const char *name)
{
    int node = find_feedback_node(sym);
    const cell_t *nc = &g_cells[node >= 0 ? node : sym];
    const int *s;
    check_pin_type(sym, pin_type, 0x407, name);
    if (feedback_is_750_register(sym, node)) {
        /* Use the selected register's feedback polarity, matching the
         * mapper even when loading older device descriptions. */
        int value = (int8_t)g_reg_state[nc->node_state->s[1]];
        if ((nc->true_out == 0) != (nc->true_fb == 0)) {
            value = invert(value);
        }
        set_input_value(value, sym);
        return 0;
    }
    if (nc->node_type == node_type) {
        s = nc->node_state->s;
    } else {
        uint8_t *state;
        int active;
        s = g_cells[sym].pin_state->s;
        state = &g_reg_state[s[1]];
        if (pin_type == 0x23 && g_latch_settling && pass != 0)
            *state = g_latch_held[s[1]];
        if (pin_type == 0x22) {
            active = clock_edge(s[10], s[12]);
        } else if (pin_type == 0x23) {
            active = latch_gate(s[10], s[11]);
        } else {
            active = clock_edge(s[10], s[11]);
        }
        if (pin_type == 0x23 && active == LATCH_UNCERTAIN && pass != 0) {
            if (g_latch_settling) {
                int sampled = (int8_t)g_sig_value[s[0]];
                if (nc->true_out == 0) sampled = invert(sampled);
                uncertain_latch(state, *state, sampled, s[6], s[7],
                                s[9], s[8], -1, NULL);
            } else {
                async_controls(state, s[6], s[7], -1, NULL);
            }
        } else if (!active) {
            if (pass != 0) {
                async_controls(state, s[6], s[7], pin_type == 0x24 ? s[12] : -1, NULL);
            }
        } else if (pin_type == 0x22 ? pass > 1 : pass != 0) {
            if (!clocked_controls(state, s[6], s[7], s[9], s[8], (pin_type == 0x24 && !g_vsima) ? s[12] : -1)) {
                if (pin_type == 0x24) {
                    *state = (uint8_t)toggle((int8_t)g_sig_value[s[0]], (int8_t)*state);
                    *state = (uint8_t)toggle_polarity(sym, (int8_t)*state);
                } else if (pin_type == 0x22 && !g_vsima) {
                    /* Hidden D storage precedes a post-register output
                     * inverter, just like an ordinary D register. */
                    *state = (uint8_t)register_input(node >= 0 ? node : sym, s[0]);
                } else if (nc->true_out == 0) {
                    *state = (uint8_t)invert((int8_t)g_sig_value[s[0]]);
                } else {
                    *state = g_sig_value[s[0]];
                }
            }
        }
    }
    int true_feedback = nc->true_fb;
    if (!g_vsima && !(g_options & OPT_FUSEMAP) && pin_type == 0x22 &&
        nc->node_type == 0 &&
        (nc->number == 12 || nc->number == 13 ||
         nc->number == 18 || nc->number == 19) &&
        strcmp(g_device_name, "p23s8") == 0 &&
        dev_header()[8] == 20 && rd32(dev_header() + 0x15) == 6234) {
        /* The retained register feeds Q-bar into the array independently
         * of the combinational output's polarity and physical pad. */
        true_feedback = 0;
    }
    if (true_feedback == 1) {
        g_reg_q[s[1]] = g_reg_state[s[1]];
    } else {
        g_reg_q[s[1]] = (uint8_t)invert((int8_t)g_reg_state[s[1]]);
    }
    if (!g_vsima && nc->node_type == node_type && device_polarity() == 0 && nc->true_out == 0) {
        /* Explicit feedback must see the same pre-enable level as the
         * ordinary register feedback path, including output polarity. */
        g_reg_q[s[1]] = (uint8_t)invert((int8_t)g_reg_q[s[1]]);
    }
    set_input_from_reg(s[1], sym);
    if (pin_type == 0x22) {
        g_sig_out[sym] = LV_LOW;
    }
    return 0;
}

int eval_feedback_d(int sym, int pass)
{
    return eval_feedback_register(sym, pass, 0x22, 1, VTEXT("dfb", "d-type feedback evaluation"));
}

int eval_feedback_latch(int sym, int pass)
{
    return eval_feedback_register(sym, pass, 0x23, 0x1c, VTEXT("lfb", "l-type feedback evaluation"));
}

int eval_feedback_t(int sym, int pass)
{
    return eval_feedback_register(sym, pass, 0x24, 0x1b, VTEXT("tfb", "t-type feedback evaluation"));
}

/* counter stage of the f507 (pin type 0x2e; csima only) */
int eval_counter(int sym, int pass)
{
    const int *s = g_cells[sym].pin_state->s;
    uint8_t *state = &g_reg_state[s[0]];
    uint8_t before = g_reg_prev[s[0]];
    (void)pass;
    check_pin_type(sym, 0x2e, 0x407, "cnt2");
    if (!clock_edge(s[5], s[6])) {
        *state = before;
    } else if (is_high(s[1]) || (s[2] >= 0 && g_reg_prev[s[2]] == LV_HIGH)) {
        *state = LV_LOW;
    } else if (is_high(s[3]) || (s[4] >= 0 && g_reg_prev[s[4]] == LV_HIGH)) {
        /* held: the state is left as it is */
    } else {
        int carry = 1;
        for (int i = s[8] - 1; i >= 0; i--) {
            if (g_reg_prev[g_counter_cells[i]] == LV_LOW) {
                carry = 0;
                break;
            }
        }
        if (!carry) {
            *state = before;
        } else if (before == LV_LOW) {
            *state = LV_HIGH;
        } else if (before == LV_HIGH) {
            *state = LV_LOW;
        } else {
            fatal_error(0x407, "cnt_q");
        }
    }
    g_reg_q[s[0]] = *state;
    set_input_from_reg(s[0], sym);
    return 0;
}

/* The value an I/O register loads at its clock edge. */
static int io_register_input(int sym, const int *s, int state)
{
    int polarity = device_polarity();
    if (buffer_output(sym, state, s[2], s[3], s[4]) == LV_HIGHZ) {
        return g_vec_level[s[0]] == 0 ? LV_UNKNOWN : (int8_t)g_vec_level[s[0]];
    }
    if (g_vsima) {
        /* vsima */
        int v = (int8_t)((int8_t)g_reg_before[s[0]] < 1 ? g_sig_value[s[0]] : g_reg_before[s[0]]);
        return g_cells[s[0]].true_out == 0 ? invert(v) : v;
    }
    if ((int8_t)g_reg_before[s[0]] < 1) {
        return (int8_t)g_sig_out[s[0]];
    }
    if (g_cells[s[0]].true_out == 0) {
        int v = (int8_t)g_reg_before[s[1]];
        return (polarity == 0 || polarity == 2) ? invert(v) : v;
    }
    return polarity == 2 ? (int8_t)g_reg_before[s[0]] : invert((int8_t)g_reg_before[s[0]]);
}

/* I/O pin with D register (pin type 0x33) or latch
 * (pin type 0x34) */
static int eval_io_register(int sym, int pass, int latch)
{
    const int *s = g_cells[sym].pin_state->s;
    int active = 0;
    int value, pin_level;
    if (both_high_vsima(s[5], s[6])) {
        value = LV_UNKNOWN;
    } else if (g_dev_is_7c33x && is_high(s[5]) && is_high(s[6])) {
        value = register_input(sym, s[0]);
    } else {
        value = (int8_t)g_reg_state[s[1]];
        active = latch ? latch_gate(s[9], s[10]) : clock_edge(s[9], s[10]);
        if (latch && active == LATCH_UNCERTAIN && pass > 1) {
            int sampled = io_register_input(sym, s, value);
            if (sampled == LV_HIGHZ)
                sampled = vector_level_of_pin(sym, g_cells[sym].number);
            /* Zero is an unevaluated driver, not a logic-level sample. */
            if (sampled != 0) {
                uint8_t next;
                uncertain_latch(&next, value, sampled, s[5], s[6],
                                s[8], s[7], s[11], NULL);
                value = next;
            } else {
                uint8_t held = (uint8_t)value;
                async_controls(&held, s[5], s[6], -1, NULL);
                value = held;
            }
        } else if (!active || (latch && active == LATCH_UNCERTAIN)) {
            if (pass != 0) {
                if (is_high(s[5])) {
                    value = LV_LOW;
                } else if (is_high(s[6])) {
                    value = LV_HIGH;
                }
            }
        } else if (pass > 1) {
            if (is_high(s[5])) {
                value = LV_LOW;
            } else if (is_high(s[6])) {
                value = LV_HIGH;
            } else if (is_high(s[8])) {
                value = LV_HIGH;
            } else if (is_high(s[7])) {
                value = LV_LOW;
            } else if (is_high(s[11])) {
                value = LV_LOW;
            } else {
                value = io_register_input(sym, s, value);
            }
        }
    }
    if (g_vsima) {
        /* vsima has no output buffer here */
        set_input_value(value, sym);
        g_reg_state[s[1]] = (uint8_t)value;
        g_sig_out[sym] = (uint8_t)value;
        return 0;
    }
    pin_level = buffer_output(sym, value, s[2], s[3], s[4]);
    if (latch && active == LATCH_UNCERTAIN) {
        /* Buffer uncertainty cannot overwrite the hold/load decision.
         * In particular, pass zero has not sampled the physical pad. */
        set_input_value(value, sym);
        g_reg_state[s[1]] = (uint8_t)value;
        g_sig_out[sym] = (uint8_t)pin_level;
        return 0;
    }
    if (pin_level == LV_HIGHZ) {
        int given = vector_level_of_pin(sym, g_cells[sym].number);
        if (given != LV_HIGH && given != LV_LOW) {
            set_input_value(LV_UNKNOWN, sym);
        } else if (!active || pass == 0) {
            set_input_value((int8_t)g_reg_state[s[1]], sym);
        } else {
            set_input_value(given, sym);
            g_reg_state[s[1]] = (uint8_t)given;
        }
    } else {
        set_input_value(pin_level, sym);
        g_reg_state[s[1]] = (uint8_t)pin_level;
    }
    g_sig_out[sym] = (uint8_t)pin_level;
    return 0;
}

int eval_io_d(int sym, int pass)
{
    check_pin_type(sym, 0x33, 0x407, VTEXT("iod", "iod feedback evaluation"));
    return eval_io_register(sym, pass, 0);
}

/* Specialized I/O latches are sampled only by settle(), against the state
 * held at the start of that phase. Ordinary pin passes only propagate it. */
int eval_io_latch_sample(int sym, int pass, int held)
{
    const int *s = g_cells[sym].pin_state->s;
    int source = s[0];
    const cell_t *cell = &g_cells[source];
    int pad = g_sig_out[source];
    unsigned fuses = rd32(dev_header() + 0x15);
    int registered = cell->node_type == 1 || cell->node_type == 0x1b;
    if (fuses == 163164 && cell->node_state && registered) {
        const int *n = cell->node_state->s;
        int value = g_reg_state[n[1]];
        if (!cell->true_out) value = invert(value);
        pad = buffer_output(source, value, n[2], n[3], n[4]);
    }
    /* HD's registered view taps Q before the output buffer. Its
     * combinational view and ATV5000 sample the physical pad. */
    int value = fuses == 2226 && registered ? invert(g_reg_state[source]) : pad;
    int sampled = value != LV_NONE;
    if (value == LV_HIGHZ) value = vector_level_of_pin(sym, cell->number);
    if (value != LV_LOW && value != LV_HIGH) value = LV_UNKNOWN;
    if (pass != 0 && sampled) {
        int enable = s[9] < 0 ? LV_UNKNOWN : g_vec_level[s[9]];
        int open = fuses == 163164 ? LV_LOW : LV_HIGH;
        int closed = fuses == 163164 ? LV_HIGH : LV_LOW;
        if (enable == closed) value = held;
        else if (enable != open && held != value) value = LV_UNKNOWN;
        g_reg_state[sym] = (uint8_t)value;
    }
    value = g_reg_state[sym];
    /* ATV5000 ABS equations use declaration polarity; fuse arrays use pads. */
    if (fuses == 163164 && !(g_options & OPT_FUSEMAP) &&
        (g_syms[sym].flags & 0x10)) value = invert(value);
    set_input_value(value, sym);
    g_sig_out[sym] = (uint8_t)pad;
    return 0;
}

int eval_io_latch(int sym, int pass)
{
    unsigned fuses = rd32(dev_header() + 0x15);
    check_pin_type(sym, 0x34, 0x407, VTEXT("iol", "iol feedback evaluation"));
    if (!g_vsima && (fuses == 163164 || fuses == 2226))
        return eval_io_latch_sample(sym, 0, g_reg_state[sym]);
    return eval_io_register(sym, pass, 1);
}

/* I/O pin with T register (pin type 0x35) */
int eval_io_t(int sym, int pass)
{
    const int *s = g_cells[sym].pin_state->s;
    int value;
    check_pin_type(sym, 0x35, 0x407, VTEXT("iot", "iot feedback evaluation"));
    if (both_high_vsima(s[5], s[6])) {
        value = LV_UNKNOWN;
    } else if (g_dev_is_7c33x && is_high(s[5]) && is_high(s[6])) {
        value = register_input(sym, s[0]);
    } else {
        int edge;
        value = (int8_t)g_reg_state[s[1]];
        edge = clock_edge(s[9], s[10]);
        if (!edge) {
            if (pass != 0) {
                if (is_high(s[5])) {
                    value = LV_LOW;
                } else if (is_high(s[6])) {
                    value = LV_HIGH;
                }
            }
        } else if (pass > 1) {
            int t = (int8_t)g_sig_value[s[0]];
            if (g_vsima && (int8_t)g_reg_before[s[0]] >= 1) {
                t = (int8_t)g_reg_before[s[0]];
            }
            if (g_cells[s[0]].true_out == 0) {
                t = invert(t);
            }
            t = buffer_output(sym, t, s[2], s[3], s[4]);
            if (t == LV_HIGHZ) {
                t = (int8_t)g_vec_level[s[0]];
            }
            value = t;
            if (t == LV_LOW) {
                if (g_reg_state[s[1]] == LV_HIGH || g_reg_state[s[1]] == LV_UNKNOWN) {
                    value = (int8_t)g_reg_state[s[1]];
                }
            } else if (t == LV_HIGH) {
                value = toggle(LV_HIGH, (int8_t)g_reg_state[s[1]]);
                if (value != LV_LOW && value != LV_HIGH && value != LV_UNKNOWN) {
                    value = LV_HIGH;
                }
            }
        }
    }
    set_input_value(value, sym);
    g_reg_state[s[1]] = (uint8_t)value;
    g_sig_out[sym] = (uint8_t)value;
    return 0;
}

/* vsima: pin type 0x0c has no model */
int eval_none(int sym, int pass)
{
    (void)pass;
    check_pin_type(sym, 0x0c, 0x407, "flip-flop mode evaluation");
    return 0;
}
