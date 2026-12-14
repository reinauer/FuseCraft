/* SPDX-License-Identifier: BSD-2-Clause
 * XACT 5.0 XEPLD image containers. MAKEJED addresses words, not bits.
 * MAKEPRG stores the two bytes of XC73108 words in separate segments.
 * Keep the sparse physical addresses until both planes are validated.
 */
#include "platform.h"
#include "jedread.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *die, *package;
    unsigned qf, positions, id, pkg, bias;
} target_t;

/* Measured with independently fitted designs. The C field differs
 * from the sum of the populated bytes by a constant for each layout. */
static const target_t targets[] = {
    {"XC7318",  "PC44",  128960,  44, 14,  4, 0x4773},
    {"XC7336",  "PC44",  128960,  44, 14,  4, 0x4773},
    {"XC7354",  "PC44",  243648,  44, 12,  6, 0x0e38},
    {"XC7354",  "PC68",  243648,  68, 12,  7, 0x0e38},
    {"XC7354",  "PC84",  243648,  84, 12,  8, 0x0e38},
    {"XC7372",  "PC68",  260032,  68, 13, 10, 0x500e},
    {"XC7372",  "PC84",  260032,  84, 13, 11, 0x500e},
    {"XC73108", "PC84",  779136,  84, 11, 14, 0xa13c},
    {"XC73108", "PQ160", 779136, 160, 11, 18, 0xa13c},
    {"XC73108", "PG144", 779136, 144, 11, 16, 0xa13c},
    {"XC73108", "BG225", 779136, 225, 11, 23, 0xa13c},
    {"XC7236A", "PC44",  128400,  44,  8,  3, 0x778b},
};

enum { PLANE = 65536, EMPTY = 256, MAX_TEXT = 1024 * 1024 };
typedef struct {
    const target_t *target;
    unsigned short bytes[2 * PLANE];
    unsigned sum, count, check;
} image_t;

/* A bit marks one populated word of a 64-address row. The first 96
 * rows alternate between two different programming patterns. */
static uint64_t row_mask(unsigned id, unsigned row)
{
    if (row < 96) {
        if (!(row & 1))
            return id == 14 ? UINT64_C(0x1f1f1f1f1f000000) : UINT64_C(0x1f1f1f1f1f031f1f);
        if (id == 14) {
            if (row >= 49 || (row >= 17 && row <= 21)) return 0x3d1f1f1f;
            if (row == 23) return UINT64_C(0x11f3d1f1f1f);
            if (row >= 3 && row <= 15) return UINT64_C(0xf1e3d1f1f1f);
            return UINT64_C(0xf1f3d1f1f1f);
        }
        if (id == 8) {
            if (row == 17) return UINT64_C(0x8001f1f1f1f);
            if (row == 19 || row == 21 || row == 25) return 0x1f1f1f1f;
        } else if (row == 17 || row == 19) {
            if (id == 12) return UINT64_C(0xe031f1f1f1f);
            return id == 13 ? 0x3f1f1f1f : 0x1f1f1f1f;
        }
        return id == 13 ? UINT64_C(0xf1f3f1f1f1f) : UINT64_C(0xf1f1f1f1f1f);
    }
    if (id == 8) {
        if ((row >= 129 && row <= 145) || (row >= 161 && row <= 177) ||
            (row >= 192 && row < 256 && row % 16 < 9)) return UINT64_C(0x1fffff00000000);
        return 0;
    }
    unsigned bank = row / 256, group = (row % 256) / 16, slot = row % 16;
    if (group < 8 || bank > (id == 11 ? 2u : id == 14 ? 0u : 1u)) return 0;
    if (!bank && (id == 11 || id == 13) && group < 10) return 0;
    if (id == 14 && group == 9 && slot < 2) return 0;
    if (id == 12 && bank && (group & 2)) return 0;
    if (group < 12 ? slot >= 9 : (slot >= 6 && (slot < 9 || slot > 11))) return 0;
    return UINT64_C(0xffffff00000000);
}

static int put(image_t *im, unsigned addr, unsigned value)
{
    if (addr >= 2 * PLANE || im->bytes[addr] != EMPTY) return 0;
    im->bytes[addr] = (unsigned short)value;
    im->sum += value;
    im->count++;
    return 1;
}

static int hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int ihex(image_t *im, const char *p)
{
    unsigned segment = 0, headers = 0;
    while (*p) {
        if (*p++ != ':') return 0;
        unsigned char record[260];
        unsigned n = 0, sum = 0;
        while (*p && *p != '\r' && *p != '\n') {
            int a = hex(p[0]), b = hex(p[1]);
            if (a < 0 || b < 0 || n == sizeof(record)) return 0;
            record[n] = (unsigned char)(16*a + b);
            sum += record[n++];
            p += 2;
        }
        p += strspn(p, "\r\n");
        if (n < 5 || (sum & 255) || n != record[0] + 5u) return 0;
        unsigned len = record[0], addr = record[1]*256u + record[2];
        const unsigned char *data = record + 4;
        if (record[3] == 1) return headers == 2 && !*p && !len && !addr;
        if (record[3] == 2) {
            if (len != 2 || addr || headers != 2) return 0;
            segment = 16u * (256u * data[0] + data[1]);
            if (segment && (segment != PLANE || im->target->id != 11)) return 0;
        } else if (record[3] != 0 || !len || addr + len > PLANE) return 0;
        else if (headers < 2) {
            if (addr != 65535 - headers || len != 1 ||
                data[0] != (headers ? im->target->pkg : im->target->id)) return 0;
            headers++;
        } else {
            for (unsigned i = 0; i < len; i++)
                if (!put(im, segment + addr + i, data[i])) return 0;
        }
    }
    return 0;
}

static int makejed(image_t *im, const char *text, size_t len)
{
    if (!jed_single_frame(text, len)) return 0;
    const char *p = strchr(text, 2) + 1;
    p += strspn(p, "\r\n");
    const target_t *t = im->target;
    size_t die = strlen(t->die), pkg = strlen(t->package);
    if (strncmp(p, t->die, die) || p[die] != '-') return 0;
    p += die + 1;
    size_t speed = strspn(p, "0123456789");
    if (!speed || speed > 2) return 0;
    p += speed;
    if (strncmp(p, t->package, pkg) || (p[pkg] != '\r' && p[pkg] != '\n')) return 0;
    p = strchr(p, '*');
    if (!p) return 0;
    p++;
    p += strspn(p, "\r\n");
    char qf[24];
    snprintf(qf, sizeof(qf), "QF%u*", t->qf);
    if (strncmp(p, qf, strlen(qf))) return 0;
    p += strlen(qf);
    p += strspn(p, "\r\n");
    if (strncmp(p, "F1*", 3)) return 0;
    p += 3;
    unsigned width = t->id == 11 ? 16 : 8;
    for (;;) {
        p += strspn(p, "\r\n");
        if (*p == 'C') break;
        if (*p++ != 'L') return 0;
        unsigned addr = 0;
        for (unsigned i = 0; i < 5; i++) {
            if (*p < '0' || *p > '9') return 0;
            addr = 10 * addr + (unsigned)(*p++ - '0');
        }
        do {
            if (*p++ != ' ' || addr >= PLANE) return 0;
            for (unsigned k = 0; k < width; k += 8) {
                unsigned byte = 0;
                for (unsigned bit = 0; bit < 8; bit++) {
                    if (*p != '0' && *p != '1') return 0;
                    byte |= (unsigned)(*p++ - '0') << bit;
                }
                if (!put(im, addr + (k ? PLANE : 0), byte)) return 0;
            }
            addr++;
        } while (*p != '*');
        p++;
    }
    p++;
    for (unsigned i = 0; i < 4; i++) {
        int digit = hex(*p++);
        if (digit < 0) return 0;
        im->check = 16 * im->check + (unsigned)digit;
    }
    if (*p++ != '*') return 0;
    p += strspn(p, "\r\n");
    return *p == 3 && !p[1 + strspn(p+1, "\r\n")] &&
           im->check == ((im->sum - t->bias) & 65535);
}

/* Return only populated words, ordered by physical word address and
 * then low bit first. QF includes holes and is not a bit index bound. */
int jed_read_xepld(FILE *fp, const char *device, jed_map_t *map, char *err, size_t size)
{
    return jed_xepld_words(fp, device, map, NULL, err, size);
}

int jed_xepld_words(FILE *fp, const char *device, jed_map_t *map, int *words,
                    char *err, size_t size)
{
    memset(map, 0, sizeof(*map));
    const target_t *target = NULL;
    char name[32];
    for (unsigned i = 0; i < sizeof(targets)/sizeof(*targets); i++) {
        snprintf(name, sizeof(name), "%s%s", targets[i].die, targets[i].package);
        if (!strcasecmp(device, name)) {
            target = &targets[i];
            break;
        }
    }
    if (!target) {
        snprintf(err, size, "unknown XEPLD device and package '%s'", device);
        return 0;
    }
    image_t *im = calloc(1, sizeof(*im));
    char *text = malloc(MAX_TEXT + 1);
    const char *problem = "out of memory";
    if (!im || !text) goto fail;
    im->target = target;
    for (unsigned a = 0; a < 2*PLANE; a++) im->bytes[a] = EMPTY;
    size_t len = fread(text, 1, MAX_TEXT + 1, fp);
    problem = "invalid or oversized XEPLD input";
    if (!len || len > MAX_TEXT || ferror(fp) || memchr(text, 0, len)) goto fail;
    text[len] = 0;
    int raw = text[0] == ':';
    problem = raw ? "invalid MAKEPRG record, package or Intel HEX checksum" :
                    "invalid MAKEJED geometry, records or fuse checksum";
    if (!(raw ? ihex(im, text) : makejed(im, text, len))) goto fail;
    problem = "incomplete or extraneous XEPLD programming data";
    unsigned planes = target->id == 11 ? 2 : 1;
    for (unsigned row = 0; row < PLANE/64; row++) {
        uint64_t mask = row_mask(target->id, row);
        for (unsigned col = 0; col < 64; col++)
            for (unsigned k = 0; k < planes; k++)
                if ((im->bytes[k*PLANE + row*64 + col] != EMPTY) != (int)((mask >> col) & 1))
                    goto fail;
    }
    problem = "out of memory";
    map->design = malloc(strlen(name) + 1);
    map->fuses = malloc(8 * im->count);
    if (!map->design || !map->fuses) goto fail;
    strcpy(map->design, name);
    for (unsigned a = 0; a < PLANE; a++) {
        if (words) {
            words[a] = im->bytes[a] == EMPTY ? -1 : im->bytes[a];
            if (words[a] >= 0 && planes == 2) words[a] |= im->bytes[a + PLANE] << 8;
        }
        if (im->bytes[a] == EMPTY) continue;
        for (unsigned k = 0; k < planes; k++)
            for (unsigned b = 0; b < 8; b++)
                map->fuses[map->nfuses++] = (im->bytes[a + k*PLANE] >> b) & 1;
    }
    map->checksum = (im->sum - target->bias) & 65535;
    map->qf = target->qf;
    map->pins = target->positions;
    map->has_stx = map->has_etx = map->has_checksum = !raw;
    free(im);
    free(text);
    return 1;
fail:
    snprintf(err, size, "%s", problem);
    free(im);
    free(text);
    jed_free(map);
    return 0;
}
