/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_PLC_H
#define FUSECRAFT_DEVDECODE_PLC_H

#include "devdecode.h"

enum { DEVDECODE_PLC_BIDIRECTIONAL, DEVDECODE_PLC_OUTPUT,
       DEVDECODE_PLC_INPUT, DEVDECODE_PLC_REGISTERED };

typedef struct {
    uint8_t pin, high, low;
} devdecode_plc_route_t;

typedef struct {
    uint8_t pin;
    devdecode_select_t polarity, mode;
    uint8_t modes[4];
    devdecode_products_t sum, enable;
    uint8_t feedback_inverted, output_inverted, disabled_feedback;
} devdecode_plc_cell_t;

typedef struct {
    const char *name;
    uint32_t fuses;
    uint64_t binding;
    uint8_t pins, ground, supply, clock, enable, enable_active;
    uint8_t combinational_view, cell_count, route_count;
    devdecode_select_t controls;
    devdecode_products_t preset, reset;
    const devdecode_plc_cell_t *cells;
    const devdecode_plc_route_t *routes;
} devdecode_plc_t;

extern const devdecode_plc_t fusecraft_plc_decoders[];
extern const size_t fusecraft_plc_decoder_count;
#endif
