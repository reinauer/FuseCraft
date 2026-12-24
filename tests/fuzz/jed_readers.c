/* SPDX-License-Identifier: BSD-2-Clause
 *
 * Feed one input to every fuse-map reader: the JEDEC reader under each
 * policy, the jed2pld compatibility reader, the XEPLD reader for several
 * dies, and the Altera POF readers. Each reader must accept or refuse the
 * input without a memory error, and an accepted map must be well formed.
 *
 * With FUSECRAFT_LIBFUZZER this is a libFuzzer target. Otherwise main()
 * runs every file named on the command line once, which lets an ordinary
 * build replay the seed corpus and any saved crash inputs.
 */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jedread.h"
#include "pof.h"
#include "classic.h"
#include "max5lab.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void check(int condition, const char *what)
{
    if (!condition) {
        fprintf(stderr, "jed_readers: %s\n", what);
        abort();
    }
}

static FILE *input(const uint8_t *data, size_t size)
{
#if defined(__linux__) || defined(__APPLE__)
    /* An in-memory stream keeps the fuzzer fast. Some C libraries
     * refuse an empty buffer, so that case uses a file. */
    if (size > 0) {
        FILE *mem = fmemopen((void *)data, size, "rb");
        check(mem != NULL, "cannot open an input stream");
        return mem;
    }
#endif
    FILE *fp = tmpfile();
    check(fp != NULL, "cannot create a temporary file");
    check(fwrite(data, 1, size, fp) == size, "cannot write a temporary file");
    rewind(fp);
    return fp;
}

/* An accepted map has bounded, binary fuses and readable text. */
static void accepted(jed_map_t *map)
{
    char err[256];
    jed_header_item_t items[JED_HEADER_ITEMS];
    check(map->nfuses <= JED_MAX_FUSES, "fuse count above the reader limit");
    check(map->nfuses == 0 || map->fuses != NULL, "fuses missing");
    for (unsigned long i = 0; i < map->nfuses; i++)
        check(map->fuses[i] <= 1, "fuse state other than 0 or 1");
    for (size_t i = 0; i < map->nfields; i++)
        check(map->fields[i] != NULL, "field missing");
    if (map->design)
        (void)jed_header_items(map->design, items);
    (void)jed_fuse_checksum(map->fuses, map->nfuses);
    (void)jed_check_transmission(map, err, sizeof(err));
    jed_free(map);
}

static void jedec(const uint8_t *data, size_t size)
{
    static const jed_read_policy_t policies[] = {
        JED_READ_DEFAULT, JED_READ_STRICT, JED_READ_WARP,
        (jed_read_policy_t)(JED_READ_STRICT | JED_READ_WARP)
    };
    for (size_t i = 0; i < sizeof(policies) / sizeof(policies[0]); i++) {
        char err[256];
        jed_map_t map;
        FILE *fp = input(data, size);
        memset(&map, 0, sizeof(map));
        if (jed_read_ex(fp, &map, policies[i], err, sizeof(err)))
            accepted(&map);
        else
            check(memchr(err, '\0', sizeof(err)) != NULL, "unterminated diagnostic");
        fclose(fp);
    }
}

static void compat(const uint8_t *data, size_t size)
{
    /* The converter passes NUL-terminated text and a bounded buffer. */
    static unsigned char fuses[70000];
    char *text = malloc(size + 1);
    check(text != NULL, "out of memory");
    memcpy(text, data, size);
    text[size] = '\0';
    for (int strict = 0; strict <= 1; strict++) {
        jed_compat_t c;
        memset(&c, 0, sizeof(c));
        c.fuses = fuses;
        c.capacity = sizeof(fuses);
        c.strict = strict;
        if (jed_read_compat(&c, text, size, NULL) == JED_COMPAT_OK)
            check(c.count <= c.capacity, "count above the buffer");
    }
    (void)jed_single_frame(text, size);
    free(text);
}

static void xepld(const uint8_t *data, size_t size)
{
    static const char *const dies[] = { "xc7336pc44", "xc7354pc68", "xc73108pg144" };
    static int words[65536];
    for (size_t i = 0; i < sizeof(dies) / sizeof(dies[0]); i++) {
        char err[256];
        jed_map_t map;
        FILE *fp = input(data, size);
        memset(&map, 0, sizeof(map));
        if (jed_xepld_words(fp, dies[i], &map, words, err, sizeof(err)))
            accepted(&map);
        fclose(fp);
    }
}

static void pof(const uint8_t *data, size_t size)
{
    char err[256];
    jed_map_t map;
    pof_info_t info;
    FILE *fp = input(data, size);
    memset(&map, 0, sizeof(map));
    if (pof_read_stream(fp, &map, &info, err, sizeof(err)))
        accepted(&map);
    fclose(fp);

    fp = input(data, size);
    if (classic_pof(fp, &map, err, sizeof(err)))
        accepted(&map);
    fclose(fp);

    memset(&map, 0, sizeof(map));
    if (max5lab_unpack(data, size, &map))
        accepted(&map);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    jedec(data, size);
    compat(data, size);
    xepld(data, size);
    pof(data, size);
    return 0;
}

#ifndef FUSECRAFT_LIBFUZZER
int main(int argc, char **argv)
{
    int count = 0;
    for (int i = 1; i < argc; i++) {
        FILE *fp = fopen(argv[i], "rb");
        uint8_t *data = NULL;
        size_t size = 0, cap = 0, n;
        if (!fp) {
            perror(argv[i]);
            return 2;
        }
        do {
            if (size == cap) {
                cap = cap ? cap * 2 : 65536;
                data = realloc(data, cap);
                check(data != NULL, "out of memory");
            }
            n = fread(data + size, 1, cap - size, fp);
            size += n;
        } while (n > 0);
        check(!ferror(fp), "cannot read an input");
        fclose(fp);
        LLVMFuzzerTestOneInput(data, size);
        free(data);
        count++;
    }
    printf("%d inputs\n", count);
    return count ? 0 : 2;
}
#endif
