/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Read-only inspection of JEDEC fuse maps using the shared reader.
 */
#include "platform.h"
#include "jedread.h"
#include "pof.h"
#include "locate.h"
#include "cli.h"
#include "../lc4k/lc4k_cfg.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static void usage(FILE *out)
{
    fprintf(out, "Usage: jedinspect [--json] [--xepld PART | --pof] [--fuses START:COUNT]\n"
                 "                  [--diff OTHER] [--limit COUNT] FILE\n"
                 "       jedinspect --config [--device PART] FILE\n"
                 "--pof reads a single MAX 7000S or MAX 9000 programming stream and checks its CRC.\n"
                 "--xepld XC7336PC44 reads XACT MAKEJED or MAKEPRG in populated word order.\n"
                 "Show fuse counts, checksums, framing and design text.\n"
                 "--diff compares fuse states, ignoring text and record order.\n"
                 "--limit bounds listed differences (default 64; 0: summary only).\n"
                 "Nonzero transmission checksums are verified; absent or 0000 are unchecked.\n"
                 "JEDEC security settings, notes and test vectors are not interpreted.\n"
                 "--config writes the configuration of an ispMACH 4000 map as text\n"
                 "(jededit --config reads it back); the part comes from --device or the map;\n"
                 "a bad transmission checksum is only a warning there.\n"
                 "Exit status: 0 success/equal, 1 different fuses, 2 error.\n");
}

static int number(const char *text, unsigned long *out, const char **end)
{
    char *stop;
    if (*text < '0' || *text > '9')
        return 0;
    errno = 0;
    *out = strtoul(text, &stop, 10);
    if (errno || *out > JED_MAX_FUSES)
        return 0;
    *end = stop;
    return 1;
}

/* lenient: a bad transmission checksum is a warning (--config decodes
 * the fuses as the simulator does) */
static int read_map(const char *path, const char *xepld, jed_map_t *map, int lenient,
                    pof_info_t *pof)
{
    char error[256];
    FILE *fp = fusecraft_fopen_ci(path, "rb");
    int ok;
    if (!fp) {
        fprintf(stderr, "jedinspect: %s: %s\n", path, strerror(errno));
        return 0;
    }
    ok = pof ? pof_read_stream(fp, map, pof, error, sizeof(error)) :
         xepld ? jed_read_xepld(fp, xepld, map, error, sizeof(error)) :
                 jed_read(fp, map, error, sizeof(error));
    fclose(fp);
    if (ok && !jed_check_transmission(map, error, sizeof(error))) {
        if (lenient) {
            fprintf(stderr, "jedinspect: warning: %s: %s\n", path, error);
            return 1;
        }
        ok = 0;
    }
    if (!ok)
        fprintf(stderr, "jedinspect: %s: %s\n", path, error);
    return ok;
}

static void checks_json(const jed_map_t *map, const pof_info_t *pof)
{
    if (pof) {
        printf(",\"pof_crc\":\"%04X\",\"pof_security\":%u", pof->crc, pof->security);
        return;
    }
    int verified = map->transmission_status == JED_TRANSMISSION_VALID;
    int absent = map->transmission_status == JED_TRANSMISSION_ABSENT;
    printf(",\"transmission_checksum_checked\":%s,\"transmission_checksum_status\":\"%s\","
           "\"transmission_checksum\":", verified ? "true" : "false",
           verified ? "verified" : absent ? "absent" : "disabled");
    if (absent)
        printf("null");
    else
        printf("\"%04X\"", map->transmission_checksum);
    printf(",\"transmission_checksum_computed\":");
    if (map->has_stx && map->has_etx)
        printf("\"%04X\"", map->transmission_computed);
    else
        printf("null");
}

static void checks_text(const jed_map_t *map, const pof_info_t *pof)
{
    if (pof) {
        printf("POF CRC: %04X (verified)\nPOF security field: %u\n", pof->crc, pof->security);
        return;
    }
    if (map->transmission_status == JED_TRANSMISSION_VALID) {
        printf("Transmission checksum: %04X (verified)\n", map->transmission_checksum);
    } else {
        printf("Transmission checksum: %s (not checked",
               map->transmission_status == JED_TRANSMISSION_ABSENT ? "absent" : "0000; disabled");
        if (map->has_stx && map->has_etx)
            printf("; computed %04X", map->transmission_computed);
        printf(")\n");
    }
}

/* Escape bytes outside ASCII too: design text need not be UTF-8. */
static void json_string(const char *text)
{
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (*p == '"' || *p == '\\')
            printf("\\%c", *p);
        else if (*p < 32 || *p >= 127)
            printf("\\u%04x", *p);
        else
            putchar(*p);
    }
    putchar('"');
}

static int state(const jed_map_t *map, unsigned long i)
{
    return i < map->nfuses ? map->fuses[i] : -1;
}

static void design_text(const char *text)
{
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if ((*p < 32 && *p != '\n' && *p != '\t') || *p >= 127)
            printf("\\x%02x", *p);
        else
            putchar(*p);
    }
    putchar('\n');
}

int main(int argc, char **argv)
{
    fusecraft_init_file_mode();
    const char *path = NULL, *other = NULL, *xepld = NULL;
    unsigned long first = 0, count = 0, limit = 64, ones = 0, differences = 0;
    int json = 0, range = 0, options = 1, result = 2, config = 0;
    const char *device = NULL;
    jed_map_t map = {0}, rhs = {0};
    pof_info_t info, other_info;
    int pof = 0;

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i], *end;
        if (options && strcmp(arg, "--") == 0) {
            options = 0;
        } else if (options && strcmp(arg, "--help") == 0) {
            usage(stdout);
            return 0;
        } else if (options && (strcmp(arg, "--version") == 0 || strcmp(arg, "-V") == 0)) {
            cli_print_version("jedinspect");
            return 0;
        } else if (options && strcmp(arg, "--config") == 0) {
            config = 1;
        } else if (options && strcmp(arg, "--device") == 0 && i + 1 < argc && !device) {
            device = argv[++i];
        } else if (options && strcmp(arg, "--json") == 0) {
            json = 1;
        } else if (options && strcmp(arg, "--pof") == 0 && !pof) {
            pof = 1;
        } else if (options && strcmp(arg, "--xepld") == 0 && i + 1 < argc && !xepld) {
            xepld = argv[++i];
        } else if (options && strcmp(arg, "--diff") == 0 && i + 1 < argc && !other) {
            other = argv[++i];
        } else if (options && strcmp(arg, "--limit") == 0 && i + 1 < argc) {
            if (!number(argv[++i], &limit, &end) || *end)
                goto bad_usage;
        } else if (options && strcmp(arg, "--fuses") == 0 && i + 1 < argc && !range) {
            if (!number(argv[++i], &first, &end) || *end != ':' ||
                !number(end + 1, &count, &end) || *end || !count)
                goto bad_usage;
            range = 1;
        } else if ((options && arg[0] == '-') || path) {
            goto bad_usage;
        } else {
            path = arg;
        }
    }
    if (!path || (pof && (xepld || config)) || (config && (json || other || range || xepld)) || (device && !config))
        goto bad_usage;
    if (config) {
        const Lc4kPackage *package;
        const Lc4kDevice *part;
        if (!read_map(path, NULL, &map, 1, NULL))
            goto done;
        part = lc4k_device_for_map(map.nfuses, map.pins, device, map.design, map.fields, map.nfields, &package);
        if (!part) {
            fprintf(stderr, "jedinspect: %s: %s\n", path,
                    device ? "the device is not an ispMACH 4000 part of this fuse count" :
                    "the map names no ispMACH 4000 part of its fuse count; give --device");
            goto done;
        }
        result = lc4k_cfg_write(stdout, part, package, map.fuses) && fflush(stdout) != EOF ? 0 : 2;
        if (result)
            fprintf(stderr, "jedinspect: output error\n");
        goto done;
    }
    if (!read_map(path, xepld, &map, 0, pof ? &info : NULL) ||
        (other && !read_map(other, xepld, &rhs, 0, pof ? &other_info : NULL)))
        goto done;
    if (range && (first >= map.nfuses || count > map.nfuses - first)) {
        fprintf(stderr, "jedinspect: fuse range exceeds %lu fuses\n", map.nfuses);
        goto done;
    }
    for (unsigned long i = 0; i < map.nfuses; i++)
        ones += map.fuses[i];
    if (json) {
        printf("{\"file\":");
        json_string(path);
        printf(",\"fuses\":%lu,\"pins\":%u,\"zeros\":%lu,\"ones\":%lu,"
               "\"checksum\":\"%04X\",\"checksum_present\":%s,"
               "\"stx\":%s,\"etx\":%s",
               map.nfuses, map.pins, map.nfuses - ones, ones, map.checksum,
               map.has_checksum ? "true" : "false", map.has_stx ? "true" : "false",
               map.has_etx ? "true" : "false");
        if (xepld) printf(",\"xepld_qf\":%lu", map.qf);
        checks_json(&map, pof ? &info : NULL);
        printf(",\"design\":");
        json_string(map.design ? map.design : "");
    } else {
        printf("File: %s\nFuses: %lu (%lu zero, %lu one)\nPins (QP): %u\n"
               "Fuse checksum: %04X (%s)\nFraming: STX %s, ETX %s\n",
               path, map.nfuses, map.nfuses - ones, ones, map.pins, map.checksum,
               map.has_checksum ? "verified" : "computed; no C field",
               map.has_stx ? "present" : "absent", map.has_etx ? "present" : "absent");
        if (xepld) printf("XEPLD QF: %lu (fuse offsets omit unpopulated words)\n", map.qf);
        checks_text(&map, pof ? &info : NULL);
        printf("Design: ");
        design_text(map.design ? map.design : "");
    }
    if (range) {
        if (json)
            printf(",\"range\":{\"start\":%lu,\"count\":%lu,\"bits\":\"", first, count);
        for (unsigned long i = 0; i < count; i++) {
            if (!json && i % 64 == 0)
                printf("L%06lu ", first + i);
            putchar('0' + map.fuses[first + i]);
            if (!json && (i % 64 == 63 || i + 1 == count))
                putchar('\n');
        }
        if (json)
            printf("\"}");
    }
    if (other) {
        unsigned long length = map.nfuses > rhs.nfuses ? map.nfuses : rhs.nfuses;
        if (json) {
            printf(",\"comparison\":{\"file\":");
            json_string(other);
            printf(",\"fuses\":%lu", rhs.nfuses);
            checks_json(&rhs, pof ? &other_info : NULL);
            printf(",\"differences\":[");
        } else {
            printf("Compare: %s (%lu fuses)\n", other, rhs.nfuses);
            checks_text(&rhs, pof ? &other_info : NULL);
        }
        for (unsigned long i = 0; i < length; i++) {
            int a = state(&map, i), b = state(&rhs, i);
            if (a == b)
                continue;
            if (differences < limit) {
                if (json) {
                    printf("%s{\"fuse\":%lu,\"left\":", differences ? "," : "", i);
                    if (a < 0) printf("null"); else printf("%d", a);
                    printf(",\"right\":");
                    if (b < 0) printf("null"); else printf("%d", b);
                    printf("}");
                } else {
                    printf("%lu: %c -> %c\n", i, a < 0 ? '-' : '0' + a, b < 0 ? '-' : '0' + b);
                }
            }
            differences++;
        }
        if (json)
            printf("],\"count\":%lu,\"truncated\":%s}", differences, differences > limit ? "true" : "false");
        else
            printf("Different fuses: %lu%s\n", differences, differences > limit ? " (listing limited)" : "");
    }
    if (json)
        printf("}\n");
    result = differences ? 1 : 0;
    if (fflush(stdout) == EOF) {
        fprintf(stderr, "jedinspect: output error\n");
        result = 2;
    }
done:
    jed_free(&map);
    jed_free(&rhs);
    return result;
bad_usage:
    usage(stderr);
    return 2;
}
