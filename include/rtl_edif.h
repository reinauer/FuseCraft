/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_RTL_EDIF_H
#define FUSECRAFT_RTL_EDIF_H

#include <stdio.h>

/* Convert a synthesized gate netlist to native compiler equations.
 * Pin constraints use one original top-level signal : pin per line.
 * No output is usable unless this function returns zero. */
int rtl_edif_to_cupl(const char *edif_path, const char *pins_path,
                     const char *library_path, const char *device,
                     const char *design_name, const char *equations_path,
                     const char *map_path, FILE *diagnostics);

#endif
