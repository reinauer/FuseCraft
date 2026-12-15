/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef LINCUPL_ABEL_INPUT_H
#define LINCUPL_ABEL_INPUT_H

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

#endif
