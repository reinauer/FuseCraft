/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_FEEDBACK_H
#define FUSECRAFT_DEVDECODE_FEEDBACK_H

#include <stddef.h>
#include <stdint.h>

enum {
    DEVDECODE_FEEDBACK_PAD,
    DEVDECODE_FEEDBACK_SUM,
    DEVDECODE_FEEDBACK_QBAR,
    DEVDECODE_FEEDBACK_INVALID = 255
};

/* The two output bits select the physical function and polarity. The
 * independent feedback field selects a source before the pad buffer. */
typedef struct {
    uint8_t pin, state_pin;
    uint32_t output_first, feedback_first;
    uint8_t feedback_bits;
    uint8_t sources[4][4];
} devdecode_feedback_cell_t;

typedef struct {
    const char *name;
    uint32_t fuses;
    uint64_t binding;
    uint8_t pins, cell_count;
    const devdecode_feedback_cell_t *cells;
} devdecode_feedback_device_t;

extern const devdecode_feedback_device_t fusecraft_feedback_decoders[];
extern const size_t fusecraft_feedback_decoder_count;

#endif
