/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_DEVDECODE_PLS_H
#define FUSECRAFT_DEVDECODE_PLS_H

#include <stddef.h>
#include <stdint.h>

enum {
    DEVPLS_CONSTANT, DEVPLS_PRODUCT, DEVPLS_ROUTED_SUM,
    DEVPLS_OR, DEVPLS_AND, DEVPLS_MUX
};
enum {
    DEVPLS_OUTPUT, DEVPLS_REGISTER, DEVPLS_ENABLE,
    DEVPLS_RESET, DEVPLS_PRESET
};
enum {
    DEVPLS_INPUT_PIN, DEVPLS_OUTPUT_PIN, DEVPLS_REGISTER_PIN,
    DEVPLS_CLOCK_PIN, DEVPLS_ENABLE_PIN, DEVPLS_GROUND, DEVPLS_SUPPLY
};
/* Signed references select an expression, raw pin signal or physical pad.
 * Expression references are one based; zero is an undefined mux choice. */
enum { DEVPLS_PIN = 1024, DEVPLS_PAD = 2048 };

typedef struct {
    uint32_t first;
    uint16_t width, count, references;
    uint8_t operation, value;
} devdecode_pls_expr_t;

typedef struct {
    uint8_t pin, high, low;
} devdecode_pls_column_t;

typedef struct {
    int16_t source;
    uint8_t pin, function, negative, feedback_inverted, clock;
} devdecode_pls_endpoint_t;

typedef struct {
    const char *name;
    uint64_t binding;
    uint32_t fuses;
    uint16_t expression_count, reference_count, endpoint_count;
    uint8_t pins, column_count, complement_column;
    int16_t complement;
    const devdecode_pls_expr_t *expressions;
    const int16_t *references;
    const devdecode_pls_endpoint_t *endpoints;
    const devdecode_pls_column_t *columns;
    const uint8_t *pin_kinds;
} devdecode_pls_t;

extern const devdecode_pls_t fusecraft_pls_decoders[];
extern const size_t fusecraft_pls_decoder_count;

#endif
