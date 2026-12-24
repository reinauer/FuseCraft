/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_M16_H
#define FUSECRAFT_DEVDECODE_M16_H

#include "devdecode.h"

typedef struct {
    uint32_t positions[2];
    uint8_t bits, value;
} devdecode_m16_select_t;

typedef struct {
    uint8_t pin, high, low;
} devdecode_m16_input_t;

typedef struct {
    uint16_t array;
    devdecode_products_t products;
    uint8_t literal_columns, or_columns;
} devdecode_m16_bank_t;

typedef struct {
    uint8_t pin;
    devdecode_m16_bank_t combinational, registered, enable;
    devdecode_m16_select_t output_active, registered_active;
    uint8_t combinational_column, registered_column, allowed_output_choices;
    uint32_t first_fuse;
    uint16_t rows;
} devdecode_m16_cell_t;

typedef struct {
    uint32_t first, last;
    uint8_t value;
} devdecode_m16_fixed_t;

typedef struct {
    const char *name;
    uint32_t fuses;
    uint64_t binding;
    uint8_t mode, pins, literal_columns, row_stride, cell_count, input_count;
    uint16_t fixed_count;
    const devdecode_m16_cell_t *cells;
    const devdecode_m16_input_t *inputs;
    const devdecode_m16_fixed_t *fixed;
} devdecode_m16_t;

extern const devdecode_m16_t fusecraft_m16_decoders[];
extern const size_t fusecraft_m16_decoder_count;
#endif
