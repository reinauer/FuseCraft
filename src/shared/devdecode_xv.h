/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_XV_H
#define FUSECRAFT_DEVDECODE_XV_H
#include "devdecode.h"

typedef struct {
    uint8_t pin, high, low;
} devdecode_xv_route_t;

typedef struct {
    uint8_t pin;
    devdecode_select_t polarity, split, registered;
    devdecode_products_t sum, xor_terms, enable;
    uint8_t split_after, feedback_inverted, output_inverted;
} devdecode_xv_cell_t;

typedef struct {
    const char *name;
    uint32_t fuses;
    uint64_t binding;
    uint8_t pins, clock, disable, cell_count, route_count;
    devdecode_select_t routing;
    const devdecode_xv_cell_t *cells;
    const devdecode_xv_route_t *routes;
} devdecode_xv_t;

extern const devdecode_xv_t fusecraft_xv_decoders[];
extern const size_t fusecraft_xv_decoder_count;
#endif
