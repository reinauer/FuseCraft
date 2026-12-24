/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_PALASM_INPUT_H
#define FUSECRAFT_PALASM_INPUT_H

#include <stddef.h>
#include <stdio.h>

struct cupl_options;

/* One for a PALASM source (.pds). */
int cupl_is_palasm_source(const char *path);

/* Translate a PALASM source into the CUPL source <design>.cupl next to it.
 * On success, input_path is the absolute path of the generated source, or
 * empty for another input language. Returns zero on success. */
int cupl_prepare_palasm(const struct cupl_options *options,
                        char *input_path, size_t input_size);

/* The translation itself: read `source`, look the device up in `library`
 * (`device` from the command line, or NULL for the one the CHIP line
 * names) and write CUPL source to `output`. `name` is the Name of the
 * generated design. With `vectors`, the SIMULATION section becomes test
 * vectors in that file. Diagnostics go to `err`. Returns zero on success. */
int palasm_to_cupl(const char *source, const char *library, const char *device,
                   const char *name, const char *output, const char *vectors, FILE *err);

/* Translate the PALASM source of `options` again, with the combinational
 * outputs among `names` (CUPL names, separated by spaces) written as the
 * complement of their equations: "!Y = f'" with f' the complement of f,
 * the same function, which an output with programmable polarity may fit
 * with fewer product terms. `done` receives the outputs complemented
 * ("Y, Z"). Returns their number, or -1 on an error. */
int cupl_palasm_complement(const struct cupl_options *options, const char *names, char *done,
                           size_t done_size);

#endif
