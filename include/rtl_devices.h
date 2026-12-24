/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_RTL_DEVICES_H
#define FUSECRAFT_RTL_DEVICES_H

#include <stddef.h>
#include <stdint.h>

enum {
    RTL_PIN_INPUT = 1,
    RTL_PIN_OUTPUT = 2,
    RTL_PIN_REGISTER = 4,
    RTL_PIN_TRISTATE = 8,
    RTL_PIN_REGISTERED_INPUT = 16
};

enum {
    RTL_SHARED_RESET = 1,
    RTL_SHARED_ENABLE = 2,
    RTL_FITTER = 4,
    RTL_SYNC_PRESET = 8
};

typedef struct {
    uint8_t pin, flags, products;
} rtl_pin_t;

/* Compiler capabilities derived from the same hardware models as the DL.
 * The binding checks the selected library before using its pin resources. */
typedef struct {
    const char *name;
    uint64_t binding;
    uint8_t pins, clock_pin, enable_pin, flags, pin_count;
    const rtl_pin_t *pin;
    uint16_t nodes;
} rtl_device_t;

extern const rtl_device_t fusecraft_rtl_devices[];
extern const size_t fusecraft_rtl_device_count;

#endif
