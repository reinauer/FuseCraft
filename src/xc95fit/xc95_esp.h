/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_esp.h - Espresso on one sum of products (xc95_esp.c).
 */
#ifndef XC95_ESP_H
#define XC95_ESP_H

#include "xc95_bdd.h"

/* A cover of the same function as in, minimised by Espresso, into out:
 * its number of cubes, or -1 if the library gave up. */
int xc95_esp_minimize(const XCover *in, XCover *out);

#endif
