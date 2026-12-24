/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_PAL_SEQUENCE_H
#define FUSECRAFT_DEVDECODE_PAL_SEQUENCE_H

#include "devdecode.h"

typedef struct {
    uint8_t pin, clock_pin, feedback_high, feedback_low;
    devdecode_products_t data, enable, reset, preset;
    devdecode_select_t combinational, polarity, enable_low, pad_feedback;
    uint8_t observe_node;
} devdecode_pal_sequence_cell_t;

typedef struct {
    const char *name;
    uint32_t fuses;
    uint64_t binding;
    uint8_t pins, outputs, cell_count;
    devdecode_products_t observation;
    const devdecode_pal_sequence_cell_t *cells;
} devdecode_pal_sequence_t;

extern const devdecode_pal_sequence_t fusecraft_pal_sequences[];
extern const size_t fusecraft_pal_sequence_count;
#endif
