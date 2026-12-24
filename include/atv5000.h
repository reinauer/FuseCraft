/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_ATV5000_H
#define FUSECRAFT_ATV5000_H
#include <stdint.h>

enum { V5000_CELLS = 241 };
enum { VC_PIN, VC_QUADRANT, VC_LOCAL, VC_GLOBAL, VC_LAYOUT, VC_FUSE, VC_MODE };
extern const int32_t v5000_cells[V5000_CELLS][7];
#endif
