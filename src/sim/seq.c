/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Backend-independent front end of the sequential models: argument
 * checks, the unknown-value policy and load-time facts such as names.
 */
#include "seq.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct sim_seq_model {
    void *context;
    const sim_seq_ops_t *ops;
    int combinational;
    char reason[160];
    unsigned capacity;
    sim_seq_view_t layout;
    unsigned char *scratch;
    sim_seq_oscillator_t oscillator;
    unsigned loops;
    struct {
        char *name;
        const char *ball;
        unsigned char low, clock, pull;
    } pin[];
};

sim_seq_model_t *sim_seq_create_n(void *context, const sim_seq_ops_t *ops,
                                   const sim_seq_view_t *view)
{
    sim_seq_model_t *model;
    if (view && view->npins > UINT16_MAX) return NULL;
    unsigned n = view ? view->npins + 1 : SIM_TRUTH_PINS;
    model = calloc(1, sizeof(*model) + n * (sizeof(model->pin[0]) + 1));
    if (model) {
        model->context = context;
        model->ops = ops;
        model->capacity = n;
        model->scratch = (unsigned char *)(model->pin + n);
        if (view) model->layout = *view;
        snprintf(model->reason, sizeof(model->reason), "combinational admission was not checked");
    }
    return model;
}

sim_seq_model_t *sim_seq_create(void *context, const sim_seq_ops_t *ops)
{
    return sim_seq_create_n(context, ops, NULL);
}

void sim_seq_view(const sim_seq_model_t *m, sim_seq_view_t *v)
{
    if (m->layout.npins) {
        *v = m->layout;
        return;
    }
    const sim_truth_t *t = sim_seq_pins(m);
    *v = (sim_seq_view_t){t->device, t->npins, t->ninputs, t->noutputs, t->role,
                          t->inputs, t->outputs};
}

void sim_seq_set_ball(sim_seq_model_t *m, unsigned p, const char *ball)
{
    if (p && p < m->capacity) m->pin[p].ball = ball;
}

const char *sim_seq_ball(const sim_seq_model_t *m, unsigned p)
{
    return p && p < m->capacity ? m->pin[p].ball : NULL;
}

void sim_seq_set_combinational(sim_seq_model_t *m, int combinational, const char *reason)
{
    m->combinational = combinational;
    snprintf(m->reason, sizeof(m->reason), "%s", combinational ? "" : reason);
}

int sim_seq_set_pin_name(sim_seq_model_t *m, unsigned pin, const char *name, int active_low)
{
    if (!pin || pin >= m->capacity) return 0;
    size_t len = strlen(name);
    char *copy = malloc(len + 1);
    if (!copy) return 0;
    memcpy(copy, name, len + 1);
    free(m->pin[pin].name);
    m->pin[pin].name = copy;
    m->pin[pin].low = active_low != 0;
    return 1;
}

void sim_seq_set_clock(sim_seq_model_t *m, unsigned pin)
{
    if (pin && pin < m->capacity) m->pin[pin].clock = 1;
}

int sim_seq_is_clock(const sim_seq_model_t *m, unsigned pin)
{
    return pin < m->capacity && m->pin[pin].clock;
}

void sim_seq_set_pull(sim_seq_model_t *m, unsigned pin, int level)
{
    if (pin && pin < m->capacity) m->pin[pin].pull = (unsigned char)(1 + (level != 0));
}

int sim_seq_pull(const sim_seq_model_t *m, unsigned pin)
{
    return pin < m->capacity && m->pin[pin].pull ? m->pin[pin].pull - 1 : SIM_SEQ_X;
}

const char *sim_seq_pin_name(const sim_seq_model_t *m, unsigned pin, int *active_low)
{
    const char *name = pin < m->capacity ? m->pin[pin].name : NULL;
    if (active_low) *active_low = name ? m->pin[pin].low : 0;
    return name;
}

void sim_seq_set_loops(sim_seq_model_t *m, unsigned count) { m->loops = count; }
unsigned sim_seq_loop_count(const sim_seq_model_t *m) { return m->loops; }

void sim_seq_set_oscillator(sim_seq_model_t *m, const sim_seq_oscillator_t *oscillator)
{
    m->oscillator = *oscillator;
}

int sim_seq_oscillator(const sim_seq_model_t *m, sim_seq_oscillator_t *oscillator)
{
    *oscillator = m->oscillator;
    return oscillator->oscout || oscillator->timerout;
}

int sim_seq_combinational(const sim_seq_model_t *m, char *reason, size_t size)
{
    if (reason && size) snprintf(reason, size, "%s", m->reason);
    return m->combinational;
}

const sim_truth_t *sim_seq_pins(const sim_seq_model_t *m)
{ return m->layout.npins >= SIM_TRUTH_PINS ? NULL : m->ops->pins(m->context); }
size_t sim_seq_state_size(const sim_seq_model_t *m)
{ return m->ops->size(m->context); }
void sim_seq_initial(sim_seq_model_t *m, unsigned char *s)
{ m->ops->initial(m->context, s); }

int sim_seq_step(sim_seq_model_t *m, const unsigned char *s,
                 const unsigned char *in, unsigned char *next,
                 unsigned char *out, char *error, size_t size)
{
    const sim_truth_t *pins = sim_seq_pins(m);
    if (!pins) {
        snprintf(error, size, "package requires the counted step API");
        return 0;
    }
    for (unsigned i = 0; i < pins->ninputs; i++) {
        if (in[pins->inputs[i]] > 1) {
            snprintf(error, size, "P%u requires a binary input", pins->inputs[i]);
            return 0;
        }
    }
    return sim_seq_step_ex(m, s, next, in, 0, out, NULL, error, size);
}

int sim_seq_step_ex(sim_seq_model_t *m, const unsigned char *state,
                    unsigned char *next, const unsigned char *drive,
                    unsigned flags, unsigned char *outputs,
                    unsigned char *status, char *error, size_t size)
{
    return sim_seq_step_n(m, state, next, drive, flags, outputs, status,
                          SIM_TRUTH_PINS, error, size);
}

static int done(unsigned char *pulled, int ok)
{
    free(pulled);
    return ok;
}

static int checked_step(sim_seq_model_t *m, const sim_seq_view_t *pins,
                        const unsigned char *state, unsigned char *next,
                        const unsigned char *drive, unsigned flags, unsigned char *outputs,
                        unsigned char *status, char *error, size_t size)
{
    if (flags & ~(unsigned)(SIM_SEQ_ALLOW_UNKNOWN | SIM_SEQ_DRIVE_OUTPUTS)) {
        snprintf(error, size, "invalid step flags");
        return 0;
    }
    unsigned char *pulled = NULL;
    for (unsigned i = 0; i < pins->ninputs; i++) {
        unsigned p = pins->inputs[i];
        if (drive[p] == SIM_SEQ_RELEASE && !pulled) {
            /* The backends see an undriven input at its pull level. */
            pulled = malloc(m->capacity);
            if (!pulled) {
                snprintf(error, size, "out of memory");
                return 0;
            }
            memcpy(pulled, drive, m->capacity);
        }
        if (drive[p] == SIM_SEQ_RELEASE) {
            pulled[p] = (unsigned char)sim_seq_pull(m, p);
        } else if (drive[p] > 1 && drive[p] != SIM_SEQ_X) {
            snprintf(error, size, "P%u: drive an input with 0, 1, X or Z", p);
            free(pulled);
            return 0;
        }
    }
    if (pulled) drive = pulled;
    if (flags & SIM_SEQ_DRIVE_OUTPUTS) {
        for (unsigned i = 0; i < pins->noutputs; i++) {
            unsigned p = pins->outputs[i];
            if (drive[p] > 1 && drive[p] != SIM_SEQ_X && !SIM_SEQ_UNDRIVEN_CODE(drive[p])) {
                snprintf(error, size, "P%u: drive an output pin with 0, 1, X, Z, H or *", p);
                return done(pulled, 0);
            }
        }
    }
    memset(status, 0, m->capacity);
    if (!m->ops->step(m->context, state, next, drive, flags, outputs, status, error, size))
        return done(pulled, 0);
    if (flags & SIM_SEQ_DRIVE_OUTPUTS) {
        for (unsigned i = 0; i < pins->noutputs; i++) {
            unsigned p = pins->outputs[i];
            if (!SIM_SEQ_UNDRIVEN_CODE(drive[p]) && outputs[p] != 'Z') {
                status[p] |= SIM_SEQ_CONFLICT;
                outputs[p] = 'X';
            }
        }
    }
    if (flags & SIM_SEQ_ALLOW_UNKNOWN) return done(pulled, 1);
    for (unsigned i = 0; i < pins->noutputs; i++) {
        unsigned p = pins->outputs[i];
        if (status[p] & SIM_SEQ_CONFLICT) {
            snprintf(error, size, "P%u is driven from outside while its output is enabled", p);
            return done(pulled, 0);
        }
        if (outputs[p] == 'X') {
            snprintf(error, size, "P%u is indeterminate in a reachable state", p);
            return done(pulled, 0);
        }
    }
    return done(pulled, 1);
}

int sim_seq_step_n(sim_seq_model_t *m, const unsigned char *state,
                   unsigned char *next, const unsigned char *drive, unsigned flags,
                   unsigned char *outputs, unsigned char *status, size_t count,
                   char *error, size_t size)
{
    sim_seq_view_t pins;
    sim_seq_view(m, &pins);
    if (count <= pins.npins || !state || !next || !drive || !outputs) {
        snprintf(error, size, "step requires state and vectors of %u positions", pins.npins + 1);
        return 0;
    }
    if (count >= m->capacity)
        return checked_step(m, &pins, state, next, drive, flags, outputs,
                            status ? status : m->scratch, error, size);

    /* Legacy backends can clear a full SIM_TRUTH_PINS array. */
    unsigned char in[SIM_TRUTH_PINS] = {0}, out[SIM_TRUTH_PINS] = {0};
    memcpy(in, drive, count);
    int ok = checked_step(m, &pins, state, next, in, flags, out, m->scratch, error, size);
    if (ok) {
        memcpy(outputs, out, count);
        if (status) memcpy(status, m->scratch, count);
    }
    return ok;
}

void sim_seq_free(sim_seq_model_t *m)
{
    if (!m) return;
    m->ops->free(m->context);
    for (unsigned p = 0; p < m->capacity; p++) free(m->pin[p].name);
    free(m);
}
unsigned sim_seq_storage_count(const sim_seq_model_t *m)
{ return m->ops->storage_count(m->context); }
int sim_seq_storage(const sim_seq_model_t *m, unsigned i, char *name,
                    size_t size, unsigned char *powerup)
{ return m->ops->storage(m->context, i, name, size, powerup); }
int sim_seq_preload(sim_seq_model_t *m, unsigned char *s,
                    unsigned i, unsigned value)
{ return value <= 1 && !s[0] && m->ops->set_storage(m->context, s, i, (int)value); }
int sim_seq_storage_value(const sim_seq_model_t *m, const unsigned char *s, unsigned i)
{ return i < sim_seq_storage_count(m) ? m->ops->storage_value(m->context, s, i) : 0; }
int sim_seq_unknown_state(const sim_seq_model_t *m, const unsigned char *s, unsigned char *unknown)
{ return m->ops->unknown ? m->ops->unknown(m->context, s, unknown) : -1; }
int sim_seq_state_keepers(const sim_seq_model_t *m, unsigned *pin)
{ return m->ops->keepers ? m->ops->keepers(m->context, pin) : -1; }
int sim_seq_set_storage(sim_seq_model_t *m, unsigned char *s, unsigned i, int value)
{
    if (value != 0 && value != 1 && value != SIM_SEQ_X) return 0;
    return i < sim_seq_storage_count(m) && m->ops->set_storage(m->context, s, i, value);
}
