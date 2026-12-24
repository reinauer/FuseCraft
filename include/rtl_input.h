/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_RTL_INPUT_H
#define FUSECRAFT_RTL_INPUT_H

#include <stddef.h>

struct cupl_options;

/* One for a Verilog, SystemVerilog or VHDL source. */
int cupl_is_rtl_source(const char *path);
int cupl_is_vhdl_source(const char *path);

/* Synthesize/import RTL and write .synth and .rtlmap artifacts. On success,
 * input_path is the absolute path of the generated equations, or empty
 * for an ordinary CUPL input. Returns zero on success. */
int cupl_prepare_rtl(const struct cupl_options *options,
                     char *input_path, size_t input_size);

#endif
