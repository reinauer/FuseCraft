/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_ABEL_INPUT_H
#define FUSECRAFT_ABEL_INPUT_H

#include <stddef.h>

struct cupl_options;

/* One for an ABEL-HDL source (.abl). */
int cupl_is_abel_source(const char *path);

/* Translate an ABEL-HDL module into CUPL equations (<base>.synth next to
 * the source). On success input_path is the absolute path of the
 * generated file, which the compiler phases read in place of a .pld, and
 * device is the device mnemonic (from the command line or the module's
 * device statement). Returns zero on success. */
int cupl_prepare_abel(const struct cupl_options *options,
                      char *input_path, size_t input_size,
                      char *device, size_t device_size);

/* One if ABEL-HDL input compiles for the CUPL device of the library.
 * *pin_level_registers (if not NULL) is set where the input keeps every
 * register at the level of its pin, with no inverter (ATF150x, CPLDs). */
int abel_device_supported(const char *library, const char *device, int *pin_level_registers);

/* The ABEL-HDL node number of CUPL node n of the device (ATV750 and
 * ATV2500 number their buried registers differently), 0 if none. */
int abel_node_number(const char *device, int n);

#endif
