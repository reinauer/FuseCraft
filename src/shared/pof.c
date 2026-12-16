/* SPDX-License-Identifier: BSD-2-Clause
 * Read-only Altera programming data. The packet CRC covers the
 * final record header and excludes the two CRC bytes themselves.
 */
#include "pof.h"
#include "max7.h"
#include "le.h"
#include "jedsum.h"
#include <stdlib.h>
#include <string.h>

unsigned pof_crc16(const unsigned char *data, size_t size)
{
    unsigned crc = 65535;
    while (size--) {
        unsigned byte = *data++;
        for (int mask = 1; mask != 256; mask <<= 1) {
            unsigned feedback = (crc & 1) ^ !!(byte & mask);
            crc >>= 1;
            if (feedback) crc ^= 0x8408;
        }
    }
    return crc ^ 65535;
}

/* Geometry measured on MAX+PLUS II and Quartus II programming files.
 * Do not infer the die from the byte count. Unused bits in the last
 * byte have been observed with both zero and one padding. */
typedef struct {
    const char *name;
    unsigned pins, selector, bits;
} part_t;

static const part_t *identify(const char *name)
{
    static const part_t parts[] = {
        {"EPM9320LC84", 84, 3, 201551},
        {"EPM9320RC208", 208, 3, 201551}, {"EPM9320GC280", 280, 3, 201551},
        {"EPM9320BC356", 356, 3, 201551}, {"EPM9320ALC84", 84, 3, 201567},
        {"EPM9320ARC208", 208, 3, 201567}, {"EPM9320ABC356", 356, 3, 201567}
    };
    for (size_t i = 0; i < sizeof(parts)/sizeof(parts[0]); i++) {
        size_t len = strlen(parts[i].name);
        if (strncmp(name, parts[i].name, len)) continue;
        const char *suffix = name + len;
        if (*suffix == '-') {
            size_t digits = strspn(++suffix, "0123456789");
            if (!digits || digits > 2) return NULL;
            suffix += digits;
        }
        if (!*suffix) return parts + i;
    }
    return NULL;
}

static const char *unpack(const unsigned char *data, size_t len, jed_map_t *map,
                          pof_info_t *info)
{
    static const unsigned order[] = {1, 2, 3, 5, 17, 8};
    if (len < 12 || memcmp(data, "POF\0", 4) || rd32(data + 4) != 65536 ||
        rd32(data + 8) != sizeof(order)/sizeof(order[0]))
        return "unsupported POF version or packet count";
    const char *name = NULL;
    part_t max7;
    const part_t *part = NULL;
    const unsigned char *bits = NULL;
    size_t offset = 12;
    for (size_t i = 0; i < sizeof(order)/sizeof(order[0]); i++) {
        if (len - offset < 6) return "short POF record header";
        unsigned tag = rd16(data + offset);
        size_t count = rd32(data + offset + 2);
        offset += 6;
        if (tag != order[i] || count > len - offset) return "invalid POF packet order or length";
        const unsigned char *p = data + offset;
        if (tag <= 3) {
            /* text ends in a zero; some files pad it with more zeros */
            size_t n = strnlen((const char *)p, count);
            if (n == count) return "invalid POF text";
            for (size_t k = n; k < count; k++)
                if (p[k]) return "invalid POF text";
            if (tag == 2) {
                name = (const char *)p;
                const max7_part_t *m = max7_part(name);
                if (m && !strncmp(name, m->order, strlen(m->order))) {
                    max7 = (part_t){m->order, m->pins, m->bits >> 16, m->bits};
                    part = &max7;
                } else {
                    part = identify(name);
                }
                if (!part) return "unsupported POF device or package";
            }
        } else if (tag == 5) {
            if (count != 2 || rd16(p) > 1) return "invalid POF security field";
            info->security = rd16(p);
        } else if (tag == 17) {
            /* MAX+PLUS II writes the high half of a MAX 7000 bit count
             * beside the count, Quartus II leaves it zero */
            if (!part || count != 12 + (part->bits + 7)/8 || rd32(p) ||
                (rd16(p + 4) != part->selector && !(part == &max7 && !rd16(p + 4))) ||
                rd32(p + 6) != part->bits || rd16(p + 10) != 1)
                return "POF programming data does not match the device";
            bits = p + 12;
        } else {
            if (count != 2 || offset + count != len) return "invalid POF trailer";
            info->crc = rd16(p);
            if (info->crc != pof_crc16(data, offset)) return "POF CRC mismatch";
        }
        offset += count;
    }
    if (!part || !bits) return "missing POF programming data";
    map->design = malloc(strlen(name) + 1);
    map->fuses = malloc(part->bits);
    if (!map->design || !map->fuses) {
        jed_free(map);
        return "out of memory";
    }
    strcpy(map->design, name);
    map->pins = part->pins;
    map->nfuses = part->bits;
    jedsum_fuses_t sum;
    jedsum_fuses_init(&sum);
    for (unsigned i = 0; i < part->bits; i++) {
        map->fuses[i] = (bits[i/8] >> (i%8)) & 1;
        jedsum_fuses_add(&sum, map->fuses[i]);
    }
    jedsum_fuses_flush(&sum);
    map->checksum = jedsum_fuses_value(&sum);
    return NULL;
}

int pof_read_stream(FILE *fp, jed_map_t *map, pof_info_t *info, char *err, size_t size)
{
    unsigned char data[65536];
    memset(map, 0, sizeof(*map));
    memset(info, 0, sizeof(*info));
    size_t len = fread(data, 1, sizeof(data), fp);
    const char *problem = len == sizeof(data) || ferror(fp) ? "oversized or unreadable POF" :
                          unpack(data, len, map, info);
    if (!problem) return 1;
    snprintf(err, size, "%s", problem);
    return 0;
}
