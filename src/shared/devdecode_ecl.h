/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_ECL_H
#define FUSECRAFT_DEVDECODE_ECL_H
#include "devdecode.h"

typedef struct {
    uint8_t pin, high, low;
} devdecode_ecl_route_t;

typedef struct {
    uint8_t pin, function, fixed_polarity;
    devdecode_select_t polarity;
    devdecode_products_t products;
    uint8_t clock, common, reset, enable, latch_low, mask_low;
} devdecode_ecl_cell_t;

typedef struct {
    const char *name;
    uint32_t fuses;
    uint64_t binding;
    uint8_t pins, latches, combined_clock, cell_count, route_count;
    const devdecode_ecl_cell_t *cells;
    const devdecode_ecl_route_t *routes;
} devdecode_ecl_t;

extern const devdecode_ecl_t fusecraft_ecl_decoders[];
extern const size_t fusecraft_ecl_decoder_count;
#endif
