/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_V5000_H
#define FUSECRAFT_DEVDECODE_V5000_H

#include "devdecode.h"

enum { DEVV5_DATA_TERMS = 13, DEVV5_ROUTES = 8 };
enum { DEVV5_PHYSICAL, DEVV5_PRIMARY, DEVV5_SECONDARY, DEVV5_BUS };

typedef struct {
    devdecode_select_t type, clock;
    devdecode_products_t clock_terms, reset, preset;
    uint8_t clock_pin;
} devdecode_v5_register_t;

typedef struct {
    uint16_t pin, primary, secondary, bus;
    uint8_t quadrant;
    uint8_t latch_clock, data_count, bus_modes;
    devdecode_select_t routes[3], polarity, latch;
    devdecode_products_t data[DEVV5_DATA_TERMS], enable;
    devdecode_v5_register_t registers[2];
    uint16_t masks[DEVV5_ROUTES][4];
} devdecode_v5_io_t;

typedef struct {
    uint16_t pin;
    uint8_t quadrant, data_count;
    devdecode_select_t mode;
    devdecode_v5_register_t state;
    devdecode_products_t data[5];
} devdecode_v5_buried_t;

typedef struct {
    const char *name;
    uint64_t binding, archive_binding;
    uint32_t fuses;
    uint16_t signals;
    uint8_t pins, input_column, universal_column, row_width;
    uint8_t io_count, buried_count;
    const devdecode_v5_io_t *io;
    const devdecode_v5_buried_t *buried;
} devdecode_v5000_t;

extern const devdecode_v5000_t fusecraft_v5000_decoders[];
extern const size_t fusecraft_v5000_decoder_count;

#endif
