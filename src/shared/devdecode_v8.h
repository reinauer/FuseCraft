/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_V8_H
#define FUSECRAFT_DEVDECODE_V8_H

#include "devdecode.h"

enum { DEVDECODE_V8_REGISTERED, DEVDECODE_V8_COMPLEX, DEVDECODE_V8_SIMPLE };

typedef struct {
    uint8_t pin, high, low;
    devdecode_select_t latch_bypass;
    uint8_t latch_gate, transparent;
} devdecode_v8_route_t;

typedef struct {
    uint8_t pin;
    devdecode_select_t polarity, registered, simple_output;
    devdecode_products_t registered_terms, combinational_terms, enable_terms;
    uint8_t feedback_inverted, output_inverted;
    devdecode_select_t register_d, buffer;
    uint8_t unresolved_input;
} devdecode_v8_cell_t;

typedef struct {
    const char *name;
    uint32_t fuses;
    uint64_t binding;
    uint8_t pins, mode, complex_always;
    devdecode_select_t mode_select, product_enable;
    uint8_t clock_pin, enable_pin, enable_active;
    devdecode_power_t power;
    uint8_t cell_count, route_count;
    const devdecode_v8_cell_t *cells;
    const devdecode_v8_route_t *routes;
} devdecode_v8_t;

extern const devdecode_v8_t fusecraft_v8_decoders[];
extern const size_t fusecraft_v8_decoder_count;
#endif
