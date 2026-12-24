/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_POF_H
#define FUSECRAFT_POF_H
#include "jedread.h"

typedef struct {
    unsigned crc, security;
} pof_info_t;

unsigned pof_crc16(const unsigned char *data, size_t size);
/* Altera single tag-17 data stream, in programming bit order. */
int pof_read_stream(FILE *fp, jed_map_t *map, pof_info_t *info, char *err, size_t size);
#endif
