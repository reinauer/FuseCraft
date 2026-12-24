/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_LATCH_H
#define FUSECRAFT_DEVDECODE_LATCH_H

#include "devdecode.h"

/* A fixed-polarity latch fed by its product terms; it drives its pin
 * at all times and has no feedback path. */
typedef struct {
    uint8_t pin, polarity;
    devdecode_products_t products;
} devdecode_latch_cell_t;

typedef struct {
    uint8_t pin, high, low;
} devdecode_latch_route_t;

/* A device whose latches share one gate, transparent while the gate pin
 * is high (gate_low 0) or low (gate_low 1). */
typedef struct {
    const char *name;
    uint32_t fuses;
    uint64_t binding;
    uint8_t pins, gate, gate_low, cell_count, route_count;
    const devdecode_latch_cell_t *cells;
    const devdecode_latch_route_t *routes;
} devdecode_latch_t;

extern const devdecode_latch_t fusecraft_latch_decoders[];
extern const size_t fusecraft_latch_decoder_count;
#endif
