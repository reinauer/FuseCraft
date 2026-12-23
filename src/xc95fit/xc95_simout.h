/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_simout.h - the Verilog netlist and SDF file of a fitted XC9500XL
 * or XC9500 design, for simulating it with its delays.
 */
#ifndef XC95_SIMOUT_H
#define XC95_SIMOUT_H

#include "xc95_timing.h"

/* <base>.vo, and <base>.sdo with with_sdf; the module is named module.
 * 1 on success. */
int xc95_simout_write(XTiming *t, const char *base, const char *module, int with_sdf, const char *version);

#endif
