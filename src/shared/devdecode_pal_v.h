/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_PAL_V_H
#define FUSECRAFT_DEVDECODE_PAL_V_H

#include "devdecode.h"

typedef struct {
    uint32_t first, last;
    uint8_t value;
} devdecode_pal_v_mode_t;

typedef struct {
    const char *name;
    uint32_t fuses;
    uint64_t binding;
    uint8_t pins;
    uint16_t mode_count;
    const devdecode_pal_v_mode_t *mode;
} devdecode_pal_v_t;

extern const devdecode_pal_v_t fusecraft_pal_v_decoders[];
extern const size_t fusecraft_pal_v_decoder_count;
#endif
