/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * lc4k_cfg.h - the text form of an ispMACH 4000 configuration: every
 * fuse of a map as named settings (see lc4k_cfg.c for the format).
 */
#ifndef LC4K_CFG_H
#define LC4K_CFG_H

#include <stdio.h>
#include "lc4k_dev.h"

/* Write the configuration of a fuse map. Returns 0 on an output error. */
int lc4k_cfg_write(FILE *out, const Lc4kDevice *device, const Lc4kPackage *package,
                   const uint8_t *fuses);

/* Read a configuration: the fuses (malloc'ed, lc4k_n_fuses of the die),
 * the device and package. Returns 0 with a message in error. */
int lc4k_cfg_read(const char *text, const char *file, uint8_t **fuses,
                  const Lc4kDevice **device, const Lc4kPackage **package,
                  char *error, size_t size);

#endif
