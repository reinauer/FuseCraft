/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_SEQ_INTERNAL_H
#define FUSECRAFT_SEQ_INTERNAL_H
#include "sim_seq.h"

/* Backend operations. step receives validated drive codes: 0, 1 or
 * SIM_SEQ_X for used inputs and, with SIM_SEQ_DRIVE_OUTPUTS, also
 * SIM_SEQ_RELEASE, SIM_SEQ_HOLD or SIM_SEQ_UNDRIVEN for outputs. It reports 'X' outputs and status bits;
 * the front end applies SIM_SEQ_ALLOW_UNKNOWN. set_storage receives 0, 1
 * or SIM_SEQ_X; storage_value returns '0', '1' or 'X'. */
#define SIM_SEQ_UNDRIVEN_CODE(c) \
    ((c) == SIM_SEQ_RELEASE || (c) == SIM_SEQ_HOLD || (c) == SIM_SEQ_UNDRIVEN)

typedef struct sim_seq_ops {
    const sim_truth_t *(*pins)(const void *);
    size_t (*size)(const void *);
    void (*initial)(void *, unsigned char *);
    int (*step)(void *, const unsigned char *, unsigned char *,
                const unsigned char *, unsigned, unsigned char *,
                unsigned char *, char *, size_t);
    void (*free)(void *);
    unsigned (*storage_count)(const void *);
    int (*storage)(const void *, unsigned, char *, size_t, unsigned char *);
    int (*set_storage)(void *, unsigned char *, unsigned, int);
    int (*storage_value)(const void *, const unsigned char *, unsigned);
    /* Optional: see sim_seq_unknown_state(). */
    int (*unknown)(const void *, const unsigned char *, unsigned char *);
    /* Optional: see sim_seq_state_keepers(). */
    int (*keepers)(const void *, unsigned *);
} sim_seq_ops_t;

sim_seq_model_t *sim_seq_create(void *context, const sim_seq_ops_t *ops);
sim_seq_model_t *sim_seq_create_n(void *context, const sim_seq_ops_t *ops,
                                   const sim_seq_view_t *view);
void sim_seq_set_ball(sim_seq_model_t *model, unsigned pin, const char *ball);
/* Load-time facts that do not depend on the backend. */
void sim_seq_set_combinational(sim_seq_model_t *model, int combinational,
                               const char *reason);
int sim_seq_set_pin_name(sim_seq_model_t *model, unsigned pin,
                         const char *name, int active_low);
void sim_seq_set_clock(sim_seq_model_t *model, unsigned pin);
/* The level a pull resistor gives an undriven input pin, 0 or 1. */
void sim_seq_set_pull(sim_seq_model_t *model, unsigned pin, int level);
void sim_seq_set_loops(sim_seq_model_t *model, unsigned count);
void sim_seq_set_oscillator(sim_seq_model_t *model, const sim_seq_oscillator_t *oscillator);
sim_seq_model_t *sim_legacy_seq_copy(char *error, size_t size);
#endif
