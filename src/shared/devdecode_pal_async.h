/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_PAL_ASYNC_H
#define FUSECRAFT_DEVDECODE_PAL_ASYNC_H

#include "devdecode.h"

enum { DEVDECODE_PAL_XOR = 1, DEVDECODE_PAL_ASYNC };
typedef struct {
    uint8_t pin, alias, clock_pin;
    devdecode_products_t data, xor_term, enable, clock, reset, preset, bypass;
    devdecode_select_t polarity;
    uint8_t feedback_high, feedback_low, pad_high, pad_low;
} devdecode_pal_async_cell_t;

typedef struct {
    const char *name;
    uint32_t fuses;
    uint64_t binding;
    uint8_t family, pins, cell_count;
    const devdecode_pal_async_cell_t *cells;
} devdecode_pal_async_t;

extern const devdecode_pal_async_t fusecraft_pal_async[];
extern const size_t fusecraft_pal_async_count;
#endif
