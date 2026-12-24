/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_GENERIC_H
#define FUSECRAFT_DEVDECODE_GENERIC_H

#include "devdecode.h"

enum {
    DEVDECODE_GENERIC_SIMPLE = 1,
    DEVDECODE_GENERIC_FIXED = 2,
    DEVDECODE_GENERIC_POLARITY = 4,
    DEVDECODE_GENERIC_INPUT_STORAGE = 8,
    DEVDECODE_GENERIC_XOR = 16,
    DEVDECODE_GENERIC_XRP = 32,
    DEVDECODE_GENERIC_XP = 64,
    DEVDECODE_GENERIC_RX = 128
};

/* Ordinary products and controls are already represented by the library.
 * These records supply admission capabilities and optional pin controls. */
typedef struct {
    const char *name;
    uint32_t fuses;
    uint32_t signature_first; /* optional trailing signature, zero if absent */
    uint8_t pins, flags, input_control, enable;
    devdecode_power_t power;
} devdecode_generic_t;

extern const devdecode_generic_t fusecraft_generic_decoders[];
extern const size_t fusecraft_generic_decoder_count;

#endif
