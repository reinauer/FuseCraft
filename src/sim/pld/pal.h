/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, the JED2PLD team
 */
#ifndef PAL_H
#define PAL_H
#include "design.h"
int pal_supports_device(const char *device);
int pal_decode(const struct conversion *c, struct design *d);
#endif
