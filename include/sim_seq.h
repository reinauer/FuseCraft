/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Deterministic transitions of a decoded JEDEC design. These operations
 * share simulator internals and must not run concurrently with csim.
 */
#ifndef FUSECRAFT_SIM_SEQ_H
#define FUSECRAFT_SIM_SEQ_H

#include "sim_truth.h"

typedef struct sim_seq_model sim_seq_model_t;

/* Load flags for sim_jed_seq_load_ex(). */
enum {
    /* Read pin names from the .pld next to the map (same directory and
     * base name). Names never select the device, polarity or wiring: the
     * device choice is the same as without this flag, and the names of
     * a .pld for a device with another pin count are not used. */
    SIM_LOAD_PLD_NAMES = 1u << 0,
    SIM_LOAD_STRICT = 1u << 1,
    /* Combinational loops of the graph models (MAX 7000 and the other
     * devices decoded to logic equations) hold the levels they last
     * settled at, as storage after the registers (L<net>, unknown at
     * power-up), instead of settling from unknown at every step. An
     * output that a loop without a settled level reaches is unsettled.
     * The ispMACH 4000 model always holds its loops. */
    SIM_LOAD_LOOP_STATE = 1u << 4
};

int sim_jed_seq_load(const char *path, const char *library, const char *device,
                     sim_seq_model_t **model, char *error, size_t size);
int sim_jed_seq_load_ex(const char *path, const char *library, const char *device,
                        unsigned flags, sim_seq_model_t **model,
                        char *error, size_t size);
/* Counted API. The view borrows arrays owned by the model. Positions
 * start at 1. Reserve npins + 1 bytes per drive/output/status vector.
 * A position is a JEDEC vector index, including unbonded positions. */
typedef struct {
    const char *device;
    unsigned npins, ninputs, noutputs;
    const unsigned char *role;
    const unsigned *inputs, *outputs;
} sim_seq_view_t;

int sim_jed_seq_load_n(const char *path, const char *library, const char *device,
                       unsigned flags, sim_seq_model_t **model, char *error, size_t size);
void sim_seq_view(const sim_seq_model_t *model, sim_seq_view_t *view);
const char *sim_seq_ball(const sim_seq_model_t *model, unsigned position);
int sim_seq_step_n(sim_seq_model_t *model, const unsigned char *state,
                   unsigned char *next, const unsigned char *drive, unsigned flags,
                   unsigned char *outputs, unsigned char *status, size_t count,
                   char *error, size_t size);

/* The original loaders reject oversized packages. On a large model
 * returned by sim_jed_seq_load_n, this accessor returns NULL and both
 * fixed-width step functions return an error. */
const sim_truth_t *sim_seq_pins(const sim_seq_model_t *model);
/* The .pld name of a physical pin, or NULL without one (no
 * SIM_LOAD_PLD_NAMES, no file, or no declaration for the pin).
 * *active_low, if given, is set for a declaration such as "Pin 18 = !y". */
const char *sim_seq_pin_name(const sim_seq_model_t *model, unsigned pin,
                             int *active_low);
/* 1 if every output is a function of the current inputs alone: no
 * registers, latches, power-down state or output feedback. This is the
 * admission rule of sim_jed_truth(). Otherwise 0 with the reason. */
int sim_seq_combinational(const sim_seq_model_t *model, char *reason, size_t size);
/* 1 if the physical pin clocks storage directly: a dedicated or global
 * clock input, not a product-term clock. */
int sim_seq_is_clock(const sim_seq_model_t *model, unsigned pin);
/* The level an undriven input pin reads through its pull resistor: 0 or
 * 1, or SIM_SEQ_X without one. */
int sim_seq_pull(const sim_seq_model_t *model, unsigned pin);
size_t sim_seq_state_size(const sim_seq_model_t *model);
void sim_seq_initial(sim_seq_model_t *model, unsigned char *state);
/* State buffers have sim_seq_state_size() bytes. Inputs and outputs are
 * indexed by physical pin, with SIM_TRUTH_PINS entries. Drive every used
 * input with 0 or 1; outputs are ASCII '0', '1' or 'Z'. An indeterminate
 * result or unsupported transition returns zero with an explanation.
 * The first transition settles inputs at power-up; subsequent transitions
 * include clock edges and asynchronous controls, as csim binary vectors do.
 */
int sim_seq_step(sim_seq_model_t *model, const unsigned char *state,
                 const unsigned char *inputs, unsigned char *next,
                 unsigned char *outputs, char *error, size_t size);

/* Drive codes and flags of sim_seq_step_ex(). */
#define SIM_SEQ_X 'X'          /* unknown level */
#define SIM_SEQ_RELEASE 'Z'    /* not driven: a disabled pad or an input floats */
#define SIM_SEQ_HOLD 'H'       /* output pin: not driven, the array keeps its level */
#define SIM_SEQ_UNDRIVEN '*'   /* output pin: not driven, as without the flag */
enum {
    /* Report indeterminate or unsettled outputs as 'X' instead of failing. */
    SIM_SEQ_ALLOW_UNKNOWN = 1u << 0,
    /* drive[] also applies to output pins. Codes that leave the pin to
     * the device follow the csim test values of output columns:
     * SIM_SEQ_RELEASE as Z, a disabled pad floats and reads unknown;
     * SIM_SEQ_HOLD as H and L, the array keeps the level it last read
     * from the disabled pad; SIM_SEQ_UNDRIVEN as '*'. 0, 1 or SIM_SEQ_X
     * drive the pin from outside, which the device sees through its pin
     * feedback while the output is disabled. Without this flag the
     * entries of output pins are ignored and act as SIM_SEQ_UNDRIVEN.
     * The ATF150x backend treats all three alike: its pads keep levels
     * only by their configured keeper. */
    SIM_SEQ_DRIVE_OUTPUTS = 1u << 1
};
/* Bits of the status[] entries of sim_seq_step_ex(). */
enum {
    SIM_SEQ_UNSTABLE = 1u << 0,  /* the output did not settle */
    SIM_SEQ_CONFLICT = 1u << 1   /* driven from outside while enabled */
};
/* sim_seq_step() with three-valued inputs: drive[p] of a used input is 0,
 * 1 or SIM_SEQ_X. outputs[p] is '0', '1', 'Z', or 'X' when the flags
 * include SIM_SEQ_ALLOW_UNKNOWN; without that flag an 'X', an unsettled
 * output or a drive conflict fails the step. status, if not NULL, gets
 * SIM_TRUTH_PINS entries of SIM_SEQ_UNSTABLE/SIM_SEQ_CONFLICT bits; such
 * outputs are reported as 'X'. A conflict leaves the device's response
 * unspecified beyond that pin: treat the next state as suspect. */
int sim_seq_step_ex(sim_seq_model_t *model, const unsigned char *state,
                    unsigned char *next, const unsigned char *drive,
                    unsigned flags, unsigned char *outputs,
                    unsigned char *status, char *error, size_t size);

/* Storage names identify raw register Q, before output polarity and OE.
 * powerup is ASCII '0', '1' or 'X'. Preload changes storage only, before
 * the first input-settling step; it does not apply controls or clock it.
 */
unsigned sim_seq_storage_count(const sim_seq_model_t *model);
int sim_seq_storage(const sim_seq_model_t *model, unsigned index,
                    char *name, size_t size, unsigned char *powerup);
int sim_seq_preload(sim_seq_model_t *model, unsigned char *state,
                    unsigned index, unsigned value);
/* With SIM_LOAD_LOOP_STATE: how many of the storage entries, the last
 * ones, are held levels of combinational loops; else 0. */
unsigned sim_seq_loop_count(const sim_seq_model_t *model);
/* Raw Q of storage element index in state: '0', '1' or 'X'; 0 for an
 * invalid index. */
int sim_seq_storage_value(const sim_seq_model_t *model,
                          const unsigned char *state, unsigned index);
/* Set raw Q to 0, 1 or SIM_SEQ_X in any state, before or after the
 * first step. Like preload, it neither clocks nor applies controls; the
 * outputs follow at the next step. Repeat the previous drive levels to
 * re-settle without a clock edge. Returns 0 for an invalid index or value. */
int sim_seq_set_storage(sim_seq_model_t *model, unsigned char *state,
                        unsigned index, int value);
/* Set unknown[i] (sim_seq_state_size() entries) to 1 where byte i of
 * state holds an unknown level, of a register, its clock history, a pin
 * keeper or a loop, and to 0 elsewhere. Returns the number of unknown
 * bytes, or -1 if the backend cannot tell. */
int sim_seq_unknown_state(const sim_seq_model_t *model, const unsigned char *state,
                          unsigned char *unknown);
/* Set pin[i] (sim_seq_state_size() entries) to the pin whose keeper
 * (bus hold) level byte i of a state holds, and to 0 for every other
 * byte. A keeper is read only while nothing drives its pin. Returns the
 * number of keeper bytes, or -1 if the backend cannot tell. */
int sim_seq_state_keepers(const sim_seq_model_t *model, unsigned *pin);
/* The ZE oscillator and timer of an ispMACH 4000 map. The model has no
 * time: OSCOUT and TIMEROUT are extra input positions after the package
 * pins, which the caller drives (jedsim's osc command runs the oscillator
 * and the divider), and DYNOSCDIS and TIMERRES extra output positions
 * that show what the logic drives into the block. A position is 0 when
 * the map does not use it: OSCOUT or TIMEROUT not routed, the oscillator
 * always running (no DYNOSCDIS), the timer running free (no TIMERRES).
 * Returns 0 when the map uses neither output. */
typedef struct {
    unsigned oscout, timerout;  /* inputs */
    unsigned disable, reset;    /* outputs: DYNOSCDIS, TIMERRES */
    unsigned long divider;      /* TIMER_DIV: 128, 1024 or 1048576 */
} sim_seq_oscillator_t;
int sim_seq_oscillator(const sim_seq_model_t *model, sim_seq_oscillator_t *oscillator);
void sim_seq_free(sim_seq_model_t *model);

#endif
