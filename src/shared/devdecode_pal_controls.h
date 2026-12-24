/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_PAL_CONTROLS_H
#define FUSECRAFT_DEVDECODE_PAL_CONTROLS_H

#include "devdecode.h"

enum { DEVDECODE_PAL_G = 1, DEVDECODE_PAL26, DEVDECODE_PAL_N8, DEVDECODE_PAL_PU };
enum { DEVDECODE_PAL_PAD, DEVDECODE_PAL_QBAR, DEVDECODE_PAL_SUM };

typedef struct {
    uint8_t pin;
    devdecode_products_t data, enable;
    devdecode_select_t registered, polarity, global_enable, feedback, clock;
    uint8_t clock_pins[2], enable_pin, enable_active;
    uint8_t feedback_high, feedback_low;
    /* Index: registered output, then the named feedback selector choice. */
    uint8_t feedback_paths[4];
} devdecode_pal_cell_t;

typedef struct {
    const char *name;
    uint32_t fuses;
    uint64_t binding;
    uint8_t family, pins, cell_count;
    const devdecode_pal_cell_t *cells;
} devdecode_pal_controls_t;

extern const devdecode_pal_controls_t fusecraft_pal_controls[];
extern const size_t fusecraft_pal_control_count;
#endif
