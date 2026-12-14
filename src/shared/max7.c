/* SPDX-License-Identifier: BSD-2-Clause
 * Each die has its own tag-17 bit count. Use complete order codes to
 * distinguish packages with the same number of pins.
 */
#include "max7.h"
#include "platform.h"
#include <string.h>

/* Direct routes measured by enabling one pad or selecting one PIA
 * input at a time. Pad and cell numbers are zero based. The first
 * three PIA lines have separate selects. FBGA pin indices count
 * positions in row order, starting with A1. */
static const max7_paths_t p32lc44 = {{0, 1, 2}, {0, 1, 2}, {4, 5, 6}, {1, 6, 10}, {2, 29, 28}};
static const max7_paths_t p32tc44 = {{0, 1, 2}, {0, 1, 2}, {42, 43, 44}, {1, 6, 10}, {40, 23, 22}};
static const max7_paths_t p64fc100 = {{0, 1, 2}, {0, 1, 2}, {54, 42, 41}, {3, 12, 20}, {18, 59, 8}};
static const max7_paths_t p64lc44 = {{0, 2, 3}, {0, 2, 3}, {12, 11, 9}, {4, 12, 22}, {32, 31, 14}};
static const max7_paths_t p64tc100 = {
    {0, 1, 2}, {0, 1, 2}, {14, 13, 12}, {3, 12, 20}, {80, 60, 79}};
static const max7_paths_t p64tc44 = {{0, 2, 3}, {0, 2, 3}, {6, 5, 3}, {4, 12, 22}, {26, 25, 8}};
static const max7_paths_t p64lc84 = {{0, 1, 2}, {0, 1, 2}, {22, 21, 20}, {3, 12, 20}, {76, 60, 75}};
static const max7_paths_t p128fc100 = {{0, 1, 3}, {0, 2, 4}, {21, 11, 12}, {7, 21, 36}, {5, 7, 10}};
static const max7_paths_t p128tc100 = {
    {0, 1, 3}, {0, 2, 4}, {2, 1, 100}, {7, 21, 36}, {90, 81, 73}};
static const max7_paths_t p128tc144 = {
    {0, 1, 2}, {0, 2, 3}, {143, 142, 141}, {7, 21, 35}, {128, 114, 116}};
static const max7_paths_t p128lc84 = {{1, 3, 4}, {2, 4, 5}, {12, 11, 10}, {7, 21, 36}, {2, 77, 71}};
static const max7_paths_t p128qc100 = {{0, 1, 3}, {0, 2, 4}, {4, 3, 2}, {7, 21, 36}, {92, 83, 75}};
static const max7_paths_t p128qc160 = {
    {0, 1, 2}, {0, 2, 3}, {160, 159, 158}, {7, 21, 35}, {142, 132, 134}};
static const max7_paths_t p160lc84 = {{0, 1, 4}, {0, 2, 7}, {11, 10, 9}, {8, 25, 41}, {2, 77, 73}};
static const max7_paths_t p160qc160 = {
    {0, 1, 2}, {0, 2, 4}, {158, 153, 152}, {8, 25, 41}, {142, 132, 122}};
static const max7_paths_t p160tc100 = {
    {0, 1, 3}, {0, 2, 5}, {100, 99, 98}, {8, 25, 41}, {90, 81, 76}};
static const max7_paths_t p192qc160 = {
    {0, 1, 2}, {0, 2, 4}, {156, 154, 153}, {10, 30, 49}, {131, 122, 142}};
static const max7_paths_t p256fc100 = {
    {0, 2, 6}, {0, 4, 10}, {21, 11, 12}, {15, 39, 66}, {9, 5, 47}};
static const max7_paths_t p256fc256 = {
    {0, 1, 2}, {0, 2, 4}, {35, 36, 69}, {14, 39, 65}, {10, 56, 28}};
static const max7_paths_t p256qc208 = {
    {0, 1, 2}, {0, 2, 4}, {153, 154, 159}, {14, 39, 65}, {192, 181, 201}};
static const max7_paths_t p256tc100 = {
    {4, 5, 6}, {7, 8, 10}, {2, 1, 100}, {15, 39, 66}, {78, 90, 68}};
static const max7_paths_t p256tc144 = {
    {1, 2, 3}, {2, 4, 5}, {2, 1, 143}, {14, 39, 66}, {119, 128, 97}};

const max7_part_t max7_parts[] = {
    {"EPM7032AELC44", "epm7032aeplcc44", 32, 44, 15106, &p32lc44},
    {"EPM7032AETC44", "epm7032aetqfp44", 32, 44, 15106, &p32tc44},
    {"EPM7032BTC44", "epm7032btqfp44", 32, 44, 15464, &p32tc44},
    {"EPM7032SLC44", "epm7032splcc44", 32, 44, 15033, &p32lc44},
    {"EPM7032STC44", "epm7032stqfp44", 32, 44, 15033, &p32tc44},
    {"EPM7064AEFC100", "epm7064aefbga100", 64, 100, 30746, &p64fc100},
    {"EPM7064AELC44", "epm7064aeplcc44", 64, 44, 30746, &p64lc44},
    {"EPM7064AETC100", "epm7064aetqfp100", 64, 100, 30746, &p64tc100},
    {"EPM7064AETC44", "epm7064aetqfp44", 64, 44, 30746, &p64tc44},
    {"EPM7064BFC100", "epm7064bfbga100", 64, 100, 31440, &p64fc100},
    {"EPM7064BTC100", "epm7064btqfp100", 64, 100, 31440, &p64tc100},
    {"EPM7064BTC44", "epm7064btqfp44", 64, 44, 31440, &p64tc44},
    {"EPM7064SLC44", "epm7064splcc44", 64, 44, 30609, &p64lc44},
    {"EPM7064SLC84", "epm7064splcc84", 64, 84, 30609, &p64lc84},
    {"EPM7064STC100", "epm7064stqfp100", 64, 100, 30609, &p64tc100},
    {"EPM7064STC44", "epm7064stqfp44", 64, 44, 30609, &p64tc44},
    {"EPM7128AEFC100", "epm7128aefbga100", 128, 100, 62936, &p128fc100},
    {"EPM7128AETC100", "epm7128aetqfp100", 128, 100, 62936, &p128tc100},
    {"EPM7128AETC144", "epm7128aetqfp144", 128, 144, 62936, &p128tc144},
    {"EPM7128BTC100", "epm7128btqfp100", 128, 100, 64142, &p128tc100},
    {"EPM7128BTC144", "epm7128btqfp144", 128, 144, 64142, &p128tc144},
    {"EPM7128SLC84", "epm7128splcc84", 128, 84, 62703, &p128lc84},
    {"EPM7128SQC100", "epm7128spqfp100", 128, 100, 62703, &p128qc100},
    {"EPM7128SQC160", "epm7128spqfp160", 128, 160, 62703, &p128qc160},
    {"EPM7128STC100", "epm7128stqfp100", 128, 100, 62703, &p128tc100},
    {"EPM7160SLC84", "epm7160splcc84", 160, 84, 78963, &p160lc84},
    {"EPM7160SQC160", "epm7160spqfp160", 160, 160, 78963, &p160qc160},
    {"EPM7160STC100", "epm7160stqfp100", 160, 100, 78963, &p160tc100},
    {"EPM7192SQC160", "epm7192spqfp160", 192, 160, 96045, &p192qc160},
    {"EPM7256AEFC100", "epm7256aefbga100", 256, 100, 131930, &p256fc100},
    {"EPM7256AEFC256", "epm7256aefbga256", 256, 256, 131930, &p256fc256},
    {"EPM7256AEQC208", "epm7256aepqfp208", 256, 208, 131930, &p256qc208},
    {"EPM7256AETC100", "epm7256aetqfp100", 256, 100, 131930, &p256tc100},
    {"EPM7256AETC144", "epm7256aetqfp144", 256, 144, 131930, &p256tc144},
    {"EPM7256BFC256", "epm7256bfbga256", 256, 256, 134160, &p256fc256},
    {"EPM7256BTC100", "epm7256btqfp100", 256, 100, 134160, &p256tc100},
    {"EPM7256BTC144", "epm7256btqfp144", 256, 144, 134160, &p256tc144},
    {"EPM7256SQC208", "epm7256spqfp208", 256, 208, 131505, &p256qc208},
    {"EPM7256SRC208", "epm7256srqfp208", 256, 208, 131505, &p256qc208},
};
const size_t max7_count = sizeof(max7_parts) / sizeof(max7_parts[0]);

const max7_part_t *max7_part(const char *s)
{
    size_t len = strcspn(s, "-");
    if (s[len]) {
        const char *p = s + len + 1;
        size_t n = strspn(p, "0123456789");
        if (!n || n > 2 || p[n]) return NULL;
    }
    for (size_t i = 0; i < max7_count; i++) {
        const max7_part_t *d = max7_parts + i;
        if ((strlen(d->order) == len && !strncasecmp(s, d->order, len)) ||
            (strlen(d->name) == len && !strncasecmp(s, d->name, len)))
            return d;
    }
    return NULL;
}
