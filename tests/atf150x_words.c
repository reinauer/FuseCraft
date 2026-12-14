/* SPDX-License-Identifier: BSD-2-Clause */

/* Exercise the private word builder, including bits outside the scan. */
#include "../src/jed2svf/atf150x.c"

#include <stdio.h>

static int check_words(const char *name)
{
    j2s_target target;
    if (!atf150x_by_name(name, &target)) return 1;
    uint8_t *fuses = malloc(target.nfuses);
    if (!fuses) return 1;
    for (unsigned pattern = 0; pattern < 3; pattern++) {
        for (unsigned long f = 0; f < target.nfuses; f++)
            fuses[f] = pattern == 2 ? f % 2 : pattern;
        for (unsigned address = 0; address < N_ADDRESSES; address++) {
            unsigned width = atf150x_word_width(&target, address);
            if (!width) continue;
            uint8_t word[48];
            memset(word, 0xaa, sizeof(word));
            word_of(&target, fuses, address, word);
            for (unsigned bit = 0; bit < sizeof(word) * 8; bit++) {
                int expected;
                if (bit < width) {
                    long fuse = atf150x_flash_to_jed(&target, address, bit);
                    expected = fuse < 0 || fuses[fuse];
                } else if (bit < bit_bytes(width) * 8) {
                    expected = 0;
                } else {
                    expected = bit % 2;
                }
                if (bit_get(word, bit) != expected) {
                    fprintf(stderr, "%s word %u bit %u: expected %d\n",
                            name, address, bit, expected);
                    free(fuses);
                    return 1;
                }
            }
        }
    }
    free(fuses);
    return 0;
}

int main(void)
{
    return check_words("ATF1502AS") || check_words("ATF1504AS") ||
           check_words("ATF1508AS");
}
