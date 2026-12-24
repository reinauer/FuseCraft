/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_PLANE_H
#define FUSECRAFT_DEVDECODE_PLANE_H
#include "devdecode.h"

typedef struct {
    uint8_t pin, high, low;
} devdecode_plane_route_t;

typedef struct {
    devdecode_products_t products, routing;
    uint8_t connected, stride, routing_stride;
} devdecode_plane_bank_t;

typedef struct {
    uint8_t pin, bank, column, function, gate;
    devdecode_select_t polarity, latch, input;
    devdecode_products_t enable;
    uint8_t feedback_inverted, output_inverted;
    /* MegaPAL banks: a register bypass fuse and the bank's clock, active-low
     * output enable, preload and reset pins (0: none). */
    devdecode_select_t bypass;
    uint8_t clock, output_enable, preload, reset;
} devdecode_plane_cell_t;

typedef struct {
    const char *name;
    uint32_t fuses;
    uint64_t binding;
    uint32_t active_fuses;
    uint8_t pins, family, exclusive, startup_low, gated, enable;
    uint8_t cell_count, bank_count, route_count;
    const devdecode_plane_cell_t *cells;
    const devdecode_plane_bank_t *banks;
    const devdecode_plane_route_t *routes;
} devdecode_plane_t;

extern const devdecode_plane_t fusecraft_plane_decoders[];
extern const size_t fusecraft_plane_decoder_count;
#endif
