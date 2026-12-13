/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, the JED2PLD team
 */
/* WinCUPL source (.pld) writer. */
#ifndef JED2PLD_CUPL_H
#define JED2PLD_CUPL_H

#include <stdio.h>

struct design;

int pld_signature_text(const unsigned char *bits, int count, char *dst, size_t size);
int pld_cupl_identifier(const char *name);

/* Write design D as a CUPL source file. INPUT is the JEDEC file name. Returns
 * 0 after a message on ERR when the device has no CUPL equivalent. */
int cupl_write(FILE *out, FILE *err, const struct design *d, const char *input);

#endif
