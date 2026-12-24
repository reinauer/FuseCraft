/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_MAX7_H
#define FUSECRAFT_MAX7_H
#include <stddef.h>

typedef struct {
    unsigned short dedicated[4], pin[208];
} max7_pads_t;

typedef struct {
    const char *order, *name;
    unsigned cells, pins, bits;
    const max7_pads_t *pads;
} max7_part_t;
extern const max7_part_t max7_parts[];
extern const size_t max7_count;
const max7_part_t *max7_part(const char *s);
/* Whether cell (0 based) has a pad; pads are numbered in cell order. */
int max7_bonded(const max7_part_t *p, unsigned cell);
#endif
