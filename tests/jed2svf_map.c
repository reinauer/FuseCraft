/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, LinCUPL team
 *
 * The mapping of jed2svf between JEDEC fuses and flash words.
 *
 * ATF150x: a sample of fuses of every region (the first and last fuses
 * of each region, the fuses around a change of column, and others at
 * random) with the word address and bit that the coordinate functions of
 * the Project Bureau documentation (docs/jtag/as.rst) give for them,
 * worked out from those formulas.  Then, for every fuse, the reverse
 * mapping must lead back to it, no two fuses may share a flash bit, and
 * every flash bit without a fuse must be one the documentation calls
 * "always 1".
 */
#include "target.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

typedef struct { long fuse; int address, bit; } sample;

/* {fuse, word address, bit}; -1: a reserved fuse without a flash bit */
static const sample s1502[] = {
    {0, 12, 79}, {1, 13, 79}, {95, 107, 79}, {96, 12, 78}, {97, 13, 78},
    {1341, 105, 66}, {1536, 12, 63}, {3721, 85, 41}, {5176, 100, 26}, {5545, 85, 22},
    {6075, 39, 16}, {6664, 52, 10}, {7679, 107, 0}, {7680, 128, 79}, {7681, 129, 79},
    {7775, 223, 79}, {7776, 128, 78}, {7777, 129, 78}, {8337, 209, 73}, {8682, 170, 69},
    {9448, 168, 61}, {10114, 162, 54}, {11480, 184, 40}, {11987, 211, 35}, {12094, 222, 34},
    {12961, 129, 24}, {14089, 201, 13}, {14386, 210, 10}, {14436, 164, 9}, {15300, 164, 0},
    {15359, 223, 0}, {15360, 0, 79}, {15361, 0, 78}, {15455, 1, 64}, {15456, 1, 63},
    {15457, 1, 62}, {15698, 4, 61}, {16319, 11, 0}, {16320, 224, 79}, {16321, 225, 79},
    {16415, 224, 60}, {16416, 225, 60}, {16417, 226, 60}, {16649, 228, 14}, {16719, 228, 0},
    {16720, 224, 85}, {16721, 225, 85}, {16749, 228, 80}, {16750, 256, 31}, {16751, 256, 30},
    {16770, 256, 11}, {16781, 256, 0}, {16782, 512, 3}, {16783, 512, 2}, {16785, 512, 0},
    {16786, 768, 15}, {16787, 768, 14}, {16801, 768, 0}, {16802, -1, -1}, {16803, -1, -1},
};

static const sample s1504[] = {
    {0, 12, 165}, {1, 13, 165}, {95, 107, 165}, {96, 12, 164}, {97, 13, 164},
    {282, 102, 163}, {1320, 84, 152}, {1337, 101, 152}, {6675, 63, 96}, {9261, 57, 69},
    {9423, 27, 67}, {11939, 47, 41}, {12511, 43, 35}, {13784, 68, 22}, {13964, 56, 20},
    {14366, 74, 16}, {15278, 26, 6}, {15359, 107, 6}, {15360, 128, 165}, {15361, 129, 165},
    {15455, 223, 165}, {15456, 128, 164}, {15457, 129, 164}, {15572, 148, 163}, {16068, 164, 158},
    {18005, 181, 138}, {19411, 147, 123}, {20302, 174, 114}, {21066, 170, 106}, {25780, 180, 57},
    {27156, 212, 43}, {28535, 151, 28}, {29180, 220, 22}, {29413, 165, 19}, {29716, 180, 16},
    {30719, 223, 6}, {30720, 0, 165}, {30721, 0, 164}, {30815, 0, 70}, {30816, 0, 69},
    {30817, 0, 68}, {32639, 11, 6}, {32640, 224, 165}, {32641, 225, 165}, {32735, 229, 155},
    {32736, 230, 155}, {32737, 231, 155}, {33251, 232, 98}, {34133, 232, 0}, {34134, 256, 31},
    {34135, 256, 30}, {34165, 256, 0}, {34166, 512, 3}, {34167, 512, 2}, {34169, 512, 0},
    {34170, 768, 15}, {34171, 768, 14}, {34185, 768, 0}, {34186, -1, -1}, {34187, -1, -1},
};

static const sample s1508[] = {
    {0, 12, 325}, {1, 13, 325}, {95, 107, 325}, {96, 12, 324}, {97, 13, 324},
    {3951, 27, 284}, {4538, 38, 278}, {13238, 98, 188}, {13471, 43, 185}, {14858, 86, 171},
    {16378, 70, 155}, {16558, 58, 153}, {17643, 87, 142}, {22796, 56, 88}, {23339, 23, 82},
    {26063, 59, 54}, {30719, 107, 6}, {30720, 128, 325}, {30721, 129, 325}, {30815, 223, 325},
    {30816, 128, 324}, {30817, 129, 324}, {31347, 179, 319}, {32754, 146, 304}, {35455, 159, 276},
    {37242, 218, 258}, {40271, 175, 226}, {49140, 212, 134}, {49148, 220, 134}, {55268, 196, 70},
    {60376, 216, 17}, {60593, 145, 14}, {61439, 223, 6}, {61440, 0, 325}, {61441, 0, 324},
    {61535, 0, 230}, {61536, 0, 229}, {61537, 0, 228}, {65279, 11, 6}, {65280, 224, 325},
    {65281, 225, 325}, {65375, 238, 322}, {65376, 239, 322}, {65377, 240, 322}, {65908, 231, 302},
    {69580, 231, 166}, {71076, 242, 111}, {72981, 230, 40}, {74081, 250, 0}, {74082, 256, 31},
    {74083, 256, 30}, {74113, 256, 0}, {74114, 512, 3}, {74115, 512, 2}, {74117, 512, 0},
    {74118, 768, 15}, {74119, 768, 14}, {74133, 768, 0}, {74134, -1, -1}, {74135, -1, -1},
};

/* the flash bits that hold no fuse ("always 1"): columns outside the
 * product term and macrocell columns, in rows 0-223 */
static int always_one(const char *device, unsigned a, unsigned b)
{
    unsigned lo = strstr(device, "1502") ? 0 : 6, hi = strstr(device, "1502") ? 79 : strstr(device, "1504") ? 165 : 325;
    return a < 224 && (b < lo || b > hi);
}

static void check_atf(const char *device, const sample *s, size_t n)
{
    j2s_target t;
    unsigned char *seen;
    unsigned long mapped = 0, flash_bits = 0;
    if (atf150x_by_name(device, &t) != 1) {
        CHECK(0, "%s: not found", device);
        return;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned a = 0, b = 0;
        int ok = atf150x_jed_to_flash(&t, (unsigned long)s[i].fuse, &a, &b);
        if (s[i].address < 0) {
            CHECK(!ok, "%s: fuse %ld should be reserved", device, s[i].fuse);
            continue;
        }
        CHECK(ok && (int)a == s[i].address && (int)b == s[i].bit,
              "%s: fuse %ld -> %u/%u, expected %d/%d", device, s[i].fuse, a, b, s[i].address, s[i].bit);
        CHECK(atf150x_flash_to_jed(&t, (unsigned)s[i].address, (unsigned)s[i].bit) == s[i].fuse,
              "%s: word %d bit %d -> fuse %ld, expected %ld", device, s[i].address, s[i].bit,
              atf150x_flash_to_jed(&t, (unsigned)s[i].address, (unsigned)s[i].bit), s[i].fuse);
    }
    /* every fuse: there and back; no flash bit twice */
    seen = calloc(1024 * 512, 1);
    for (unsigned long f = 0; f < t.nfuses; f++) {
        unsigned a, b;
        if (!atf150x_jed_to_flash(&t, f, &a, &b)) continue;
        mapped++;
        CHECK(b < atf150x_word_width(&t, a), "%s: fuse %lu outside word %u", device, f, a);
        CHECK(!seen[a * 512 + b], "%s: word %u bit %u holds two fuses", device, a, b);
        seen[a * 512 + b] = 1;
        CHECK(atf150x_flash_to_jed(&t, a, b) == (long)f, "%s: fuse %lu does not map back", device, f);
    }
    for (unsigned a = 0; a < 1024; a++)
        for (unsigned b = 0; b < atf150x_word_width(&t, a); b++) {
            flash_bits++;
            if (!seen[a * 512 + b])
                CHECK(always_one(device, a, b) && atf150x_flash_to_jed(&t, a, b) < 0,
                      "%s: word %u bit %u holds no fuse", device, a, b);
        }
    printf("%s: %lu fuses on %lu flash bits, %zu samples\n", device, mapped, flash_bits, n);
    free(seen);
}

int main(void)
{
    j2s_target t;
    check_atf("ATF1502AS", s1502, sizeof(s1502) / sizeof(s1502[0]));
    check_atf("ATF1504AS", s1504, sizeof(s1504) / sizeof(s1504[0]));
    check_atf("ATF1508AS", s1508, sizeof(s1508) / sizeof(s1508[0]));

    /* names */
    CHECK(atf150x_by_name("f1504plcc84", &t) == 1 && t.nfuses == 34192, "f1504plcc84");
    CHECK(atf150x_by_name("ATF1508ASV-15JU84", &t) == 1 && t.idcode == 0x0151803f, "ATF1508ASV");
    CHECK(atf150x_by_name("f1502isptqfp44", &t) == 1 && (t.idmask >> 16 & 1) == 0, "f1502isptqfp44");
    CHECK(atf150x_by_name("ATF1502BE", &t) < 0, "ATF1502BE must be refused");
    CHECK(atf150x_by_name("g22v10", &t) == 0, "g22v10 is no ATF150x");
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    return 0;
}
