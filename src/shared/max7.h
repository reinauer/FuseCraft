/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef LINCUPL_MAX7_H
#define LINCUPL_MAX7_H
#include <stddef.h>

typedef struct {
    unsigned char pad[3], cell[3], output[3];
    unsigned char select[3], input[3];
} max7_paths_t;

typedef struct {
    const char *order, *name;
    unsigned cells, pins, bits;
    const max7_paths_t *paths;
} max7_part_t;
extern const max7_part_t max7_parts[];
extern const size_t max7_count;
const max7_part_t *max7_part(const char *s);
#endif
