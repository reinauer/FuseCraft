/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_GALASM_INPUT_H
#define FUSECRAFT_GALASM_INPUT_H

#include <stddef.h>
#include <stdio.h>

struct cupl_options;

/* One for text that starts like a GALasm source: its first line that is
 * neither blank nor a ';' comment names a GAL16V8, GAL20V8, GAL22V10 or
 * GAL20RA10 and holds nothing else. No CUPL source starts that way. */
int cupl_is_galasm_text(const char *text, size_t length);

/* One for a GALasm (galette) source: a .pld file whose text starts like
 * one (cupl_is_galasm_text). */
int cupl_is_galasm_source(const char *path);

/* Translate a GALasm source into the CUPL source <design>.cupl next to it.
 * On success, input_path is the absolute path of the generated source.
 * Returns zero on success. */
int cupl_prepare_galasm(const struct cupl_options *options,
                        char *input_path, size_t input_size);

/* The translation itself: read `source` and write CUPL source to
 * `output`, with `name` as its Name and `device` (from the command line)
 * or else the GAL of the source as its Device. Diagnostics go to `err`.
 * Returns zero on success. */
int galasm_to_cupl(const char *source, const char *device, const char *name,
                   const char *output, FILE *err);

#endif
