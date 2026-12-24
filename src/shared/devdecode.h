/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_H
#define FUSECRAFT_DEVDECODE_H

#include <stddef.h>
#include <stdint.h>

/* Immutable decoder data generated from the validated hardware models.
 * A selector's value names the enabled choice; UINT32_MAX means fixed. */
typedef struct {
    uint32_t first;
    uint8_t bits, value;
} devdecode_select_t;

/* A pin-controlled power option and its disconnected logic columns. */
typedef struct {
    devdecode_select_t option;
    uint8_t pin, high, low;
} devdecode_power_t;

typedef struct {
    uint32_t first;
    uint16_t rows;
    uint8_t columns;
} devdecode_products_t;

typedef struct {
    uint8_t pin, high, low;
    devdecode_select_t type, clock;
    devdecode_products_t data, reset, preset, clock_terms;
    uint8_t clock_pin, clock_gated;
} devdecode_register_t;

typedef struct {
    uint8_t pin;
    devdecode_select_t output, polarity, routing;
    devdecode_products_t products, enable;
    devdecode_register_t reg[2];
    /* Index: secondary type, output source, then routing selector bits.
     * UINT32_MAX identifies an encoding the model does not define. */
    uint32_t row_masks[16];
    uint8_t bypass_modes;
} devdecode_cell_t;

typedef struct {
    const char *name;
    uint32_t fuses;
    uint64_t binding;
    uint16_t family;
    uint8_t pins, cell_count;
    const devdecode_cell_t *cells;
    devdecode_select_t power_down, keeper;
    uint8_t power_pin, power_high, power_low;
    uint8_t power_option, keeper_option;
} devdecode_device_t;

extern const devdecode_device_t fusecraft_decoders[];
extern const size_t fusecraft_decoder_count;

typedef enum {
    DEVDECODE_BINDING_COMMON,
    DEVDECODE_BINDING_ATF
} devdecode_profile_t;

/* Admission checks are structural, not authentication of library data.
 * Section storage, plots and compiler-only workspace fields are excluded. */
uint64_t devdecode_binding(const uint8_t *header, const uint8_t *pins,
                          unsigned npins, const uint8_t *nodes,
                          unsigned nnodes, const uint8_t *links,
                          unsigned nlinks);
uint64_t devdecode_binding_profile(const uint8_t *header, const uint8_t *pins,
                                  unsigned npins, const uint8_t *nodes,
                                  unsigned nnodes, const uint8_t *links,
                                  unsigned nlinks, devdecode_profile_t profile);
#endif
