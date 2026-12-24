/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Changing fuses of a JEDEC file and writing it in canonical form, using
 * the shared reader (jedread.h) and writer (jedwrite.h).
 */
#include "platform.h"
#include "jedread.h"
#include "jedwrite.h"
#include "locate.h"
#include "cli.h"
#include "../lc4k/lc4k_cfg.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#endif

#define EXIT_UNWRITTEN 1            /* usage error, nothing written */
#define EXIT_ERROR 2

typedef enum { EDIT_SET, EDIT_CLEAR, EDIT_TOGGLE } edit_op_t;

typedef struct {
    edit_op_t op;
    unsigned long first, count;
} edit_t;

typedef struct {
    edit_t *edits;
    size_t nedits;
    int security;                   /* -1: as read */
    int normalize, standard_header, drop_notes, drop_vectors, format;
    jed_write_opts write;
    const char *in, *out, *config;
    int in_place;
} options_t;

static void usage(FILE *out)
{
    fprintf(out, "Usage: jededit [--set LIST] [--clear LIST] [--toggle LIST] [--security 0|1]\n"
                 "               [--normalize] [--width N] [--full] [--lf] [--standard-header]\n"
                 "               [--drop-notes] [--drop-vectors] [--keep-disabled]\n"
                 "               (-o OUT | --in-place) IN\n"
                 "       jededit --config CFG [edits] -o OUT\n"
                 "Change fuses of a JEDEC file and write it in canonical form.\n"
                 "LIST: fuse numbers, ranges A-B or START:COUNT, separated by commas;\n"
                 "the edits are applied in the order given.\n"
                 "--security sets the G field; --normalize rewrites without other changes.\n"
                 "--width sets the fuses per L field (default 32); --full writes L fields\n"
                 "without blown fuses too; --lf writes LF line ends instead of CR LF.\n"
                 "--standard-header rewrites the Name ... Location lines as cupl does.\n"
                 "--drop-notes removes N fields; --drop-vectors removes V, P and QV fields.\n"
                 "--keep-disabled keeps a 0000 transmission checksum.\n"
                 "--in-place replaces IN; -o never overwrites IN.\n"
                 "--config writes a new ispMACH 4000 map from configuration text (the form\n"
                 "jedinspect --config writes) instead of reading IN.\n"
                 "Exit status: 0 written, 1 usage error (nothing written), 2 error.\n");
}

static int parse_number(const char **text, unsigned long *out)
{
    const char *p = *text;
    unsigned long value = 0;
    if (*p < '0' || *p > '9') {
        return 0;
    }
    for (; *p >= '0' && *p <= '9'; p++) {
        value = value * 10 + (unsigned long)(*p - '0');
        if (value > JED_MAX_FUSES) {
            return 0;
        }
    }
    *out = value;
    *text = p;
    return 1;
}

/* Add the edits of a fuse list "3,10-12,64:32" */
static int parse_list(options_t *opt, edit_op_t op, const char *text)
{
    const char *p = text;
    for (;;) {
        unsigned long first, last, count = 1;
        edit_t *bigger;
        if (!parse_number(&p, &first)) {
            return 0;
        }
        if (*p == '-') {
            p++;
            if (!parse_number(&p, &last) || last < first) {
                return 0;
            }
            count = last - first + 1;
        } else if (*p == ':') {
            p++;
            if (!parse_number(&p, &count) || count == 0) {
                return 0;
            }
        }
        bigger = realloc(opt->edits, (opt->nedits + 1) * sizeof(*opt->edits));
        if (bigger == NULL) {
            return 0;
        }
        opt->edits = bigger;
        opt->edits[opt->nedits].op = op;
        opt->edits[opt->nedits].first = first;
        opt->edits[opt->nedits].count = count;
        opt->nedits++;
        if (*p == '\0') {
            return 1;
        }
        if (*p++ != ',') {
            return 0;
        }
    }
}

/* Is path the file open as fp? */
static int same_file(FILE *fp, const char *path)
{
    char resolved[PATH_MAX];
    if (fusecraft_resolve_ci_path(path, resolved, sizeof(resolved)) == 0) {
        path = resolved;
    }
#ifdef _WIN32
    BY_HANDLE_FILE_INFORMATION a, b;
    HANDLE other = CreateFileA(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (other == INVALID_HANDLE_VALUE) {
        return 0;
    }
    int ok = GetFileInformationByHandle((HANDLE)_get_osfhandle(fileno(fp)), &a) &&
             GetFileInformationByHandle(other, &b);
    CloseHandle(other);
    return ok && a.dwVolumeSerialNumber == b.dwVolumeSerialNumber && a.nFileIndexHigh == b.nFileIndexHigh &&
           a.nFileIndexLow == b.nFileIndexLow;
#else
    struct stat a, b;
    if (fstat(fileno(fp), &a) != 0 || stat(path, &b) != 0) {
        return 0;
    }
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
#endif
}

/* Remove the kept fields with identifier id */
static void drop_fields(jed_map_t *map, const char *id)
{
    size_t kept = 0;
    for (size_t i = 0; i < map->nfields; i++) {
        if (jed_field_is(map->fields[i], id)) {
            free(map->fields[i]);
        } else {
            map->fields[kept++] = map->fields[i];
        }
    }
    map->nfields = kept;
}

static int has_field(const jed_map_t *map, const char *id)
{
    for (size_t i = 0; i < map->nfields; i++) {
        if (jed_field_is(map->fields[i], id)) {
            return 1;
        }
    }
    return 0;
}

/* Replace the first G field, or add one; 0 if memory runs out */
static int set_security(jed_map_t *map, int value)
{
    char *text = malloc(3);
    if (text == NULL) {
        return 0;
    }
    snprintf(text, 3, "G%d", value);
    for (size_t i = 0; i < map->nfields; i++) {
        if (jed_field_is(map->fields[i], "G")) {
            free(map->fields[i]);
            map->fields[i] = text;
            return 1;
        }
    }
    char **bigger = realloc(map->fields, (map->nfields + 1) * sizeof(*map->fields));
    if (bigger == NULL) {
        free(text);
        return 0;
    }
    map->fields = bigger;
    map->fields[map->nfields++] = text;
    return 1;
}

/* The design text with the header items as cupl writes them
 * ("Name            text"), all eight in cupl's order, where the first
 * of them stood (or at the end); NULL if memory runs out */
static char *standard_header(const char *design)
{
    jed_header_item_t items[JED_HEADER_ITEMS];
    const char *insert = NULL;
    size_t length = strlen(design);
    char *text = malloc(2 * length + JED_HEADER_ITEMS * 20 + 4);
    char *out = text;
    if (text == NULL) {
        return NULL;
    }
    jed_header_items(design, items);
    for (int i = 0; i < JED_HEADER_ITEMS; i++) {
        if (items[i].line != NULL && (insert == NULL || items[i].line < insert)) {
            insert = items[i].line;
        }
    }
    if (insert == NULL) {
        insert = design + length;
    }
    for (const char *line = design;; ) {
        const char *end = strchr(line, '\n');
        const char *next = end != NULL ? end + 1 : line + strlen(line);
        int item = 0;
        if (line == insert) {
            if (out == text && line == design + length) {
                *out++ = '\n';      /* an empty design: STX on a line of its own */
            } else if (out > text && out[-1] != '\n') {
                *out++ = '\n';
            }
            for (int i = 0; i < JED_HEADER_ITEMS; i++) {
                out += sprintf(out, "%-16s%.*s\n", jed_header_labels[i], (int)items[i].value_length,
                               items[i].value != NULL ? items[i].value : "");
            }
        }
        if (*line == '\0') {
            break;
        }
        for (int i = 0; i < JED_HEADER_ITEMS; i++) {
            item |= items[i].line == line;
        }
        if (!item) {
            memcpy(out, line, (size_t)(next - line));
            out += next - line;
        }
        line = next;
    }
    *out = '\0';
    return text;
}

/* A temporary file next to target; NULL with errno on failure */
static FILE *open_temporary(const char *target, char *name, size_t size)
{
#ifdef _WIN32
    int fd;
    snprintf(name, size, "%s.%d.tmp", target, getpid());
    fd = _open(name, _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
    if (fd < 0) {
        return NULL;
    }
    return _fdopen(fd, "wb");
#else
    struct stat st;
    FILE *fp;
    int fd;
    mode_t old_mask;
    snprintf(name, size, "%s.XXXXXX", target);
    /* owner-only until the target's mode is copied below */
    old_mask = umask(077);
    fd = mkstemp(name);
    umask(old_mask);
    if (fd < 0) {
        return NULL;
    }
    if (stat(target, &st) == 0) {
        (void)fchmod(fd, st.st_mode & 07777);
    }
    fp = fdopen(fd, "wb");
    if (fp == NULL) {
        int saved = errno;
        close(fd);
        unlink(name);
        errno = saved;
    }
    return fp;
#endif
}

static int replace_file(const char *from, const char *to)
{
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
#else
    return rename(from, to);
#endif
}

/* A new map from the configuration text in path; 0 after a message */
static int config_map(const char *path, jed_map_t *map)
{
    char error[300], name[48];
    const Lc4kDevice *device;
    const Lc4kPackage *package;
    uint8_t *fuses;
    FILE *fp = fusecraft_fopen_ci(path, "rb");
    char *text;
    long size;
    if (fp == NULL || fseek(fp, 0, SEEK_END) != 0 || (size = ftell(fp)) < 0 ||
        fseek(fp, 0, SEEK_SET) != 0 || (text = malloc((size_t)size + 1)) == NULL) {
        fprintf(stderr, "jededit: %s: %s\n", path, strerror(errno));
        if (fp != NULL) {
            fclose(fp);
        }
        return 0;
    }
    size_t got = fread(text, 1, (size_t)size, fp);
    fclose(fp);
    text[got] = '\0';
    int ok = lc4k_cfg_read(text, path, &fuses, &device, &package, error, sizeof(error));
    free(text);
    if (!ok) {
        fprintf(stderr, "jededit: %s\n", error);
        return 0;
    }
    lc4k_part_name(device, package, name, sizeof(name));
    memset(map, 0, sizeof(*map));
    map->nfuses = (unsigned long)lc4k_n_fuses(device->die);
    map->fuses = fuses;
    map->design = malloc(strlen(name) + 32);
    map->fields = malloc(sizeof(*map->fields));
    if (map->design == NULL || map->fields == NULL || (map->fields[0] = malloc(4)) == NULL) {
        fprintf(stderr, "jededit: out of memory\n");
        return 0;
    }
    /* the part, where the decoders find it */
    snprintf(map->design, strlen(name) + 32, "\nDEVICE NAME:   %s\n", name);
    strcpy(map->fields[0], "G0");
    map->nfields = 1;
    map->pins = package != NULL ? (unsigned)package->n_pins : 0;
    map->checksum = jed_fuse_checksum(map->fuses, map->nfuses);
    return 1;
}

/* Parse the command line; 1 if it is fine, 0 on a usage error, -1 if
 * there is nothing to do */
static int parse_options(int argc, char **argv, options_t *opt)
{
    int options = 1;
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const char *value = i + 1 < argc ? argv[i + 1] : NULL;
        if (options && strcmp(arg, "--") == 0) {
            options = 0;
        } else if (options && value != NULL && strcmp(arg, "--set") == 0) {
            if (!parse_list(opt, EDIT_SET, argv[++i])) {
                return 0;
            }
        } else if (options && value != NULL && strcmp(arg, "--clear") == 0) {
            if (!parse_list(opt, EDIT_CLEAR, argv[++i])) {
                return 0;
            }
        } else if (options && value != NULL && strcmp(arg, "--toggle") == 0) {
            if (!parse_list(opt, EDIT_TOGGLE, argv[++i])) {
                return 0;
            }
        } else if (options && value != NULL && strcmp(arg, "--security") == 0) {
            if ((strcmp(value, "0") != 0 && strcmp(value, "1") != 0)) {
                return 0;
            }
            opt->security = value[0] - '0';
            i++;
        } else if (options && value != NULL && strcmp(arg, "--width") == 0) {
            const char *p = argv[++i];
            if (!parse_number(&p, &opt->write.width) || *p != '\0' || opt->write.width == 0) {
                return 0;
            }
            opt->format = 1;
        } else if (options && value != NULL && strcmp(arg, "--config") == 0 && opt->config == NULL) {
            opt->config = argv[++i];
        } else if (options && value != NULL && strcmp(arg, "-o") == 0 && opt->out == NULL) {
            opt->out = argv[++i];
        } else if (options && strcmp(arg, "--in-place") == 0) {
            opt->in_place = 1;
        } else if (options && strcmp(arg, "--normalize") == 0) {
            opt->normalize = 1;
        } else if (options && strcmp(arg, "--full") == 0) {
            opt->write.full = opt->format = 1;
        } else if (options && strcmp(arg, "--lf") == 0) {
            opt->write.lf = opt->format = 1;
        } else if (options && strcmp(arg, "--keep-disabled") == 0) {
            opt->write.keep_disabled = 1;
        } else if (options && strcmp(arg, "--standard-header") == 0) {
            opt->standard_header = 1;
        } else if (options && strcmp(arg, "--drop-notes") == 0) {
            opt->drop_notes = 1;
        } else if (options && strcmp(arg, "--drop-vectors") == 0) {
            opt->drop_vectors = 1;
        } else if ((options && arg[0] == '-' && arg[1] != '\0') || opt->in != NULL) {
            return 0;
        } else {
            opt->in = arg;
        }
    }
    if (opt->config != NULL) {
        return opt->in == NULL && opt->out != NULL && !opt->in_place;
    }
    if (opt->in == NULL || (opt->out != NULL) == opt->in_place) {
        return 0;
    }
    /* something to do: a bare rewrite needs --normalize */
    return opt->nedits != 0 || opt->security >= 0 || opt->normalize || opt->standard_header ||
           opt->drop_notes || opt->drop_vectors || opt->format ? 1 : -1;
}

int main(int argc, char **argv)
{
    fusecraft_init_file_mode();
    options_t opt;
    jed_map_t map = {0};
    unsigned char *before = NULL;
    unsigned long set = 0, cleared = 0;
    unsigned transmission = 0;
    char error[256];
    char target[PATH_MAX];
    char temporary[PATH_MAX + 16];
    const char *written;
    FILE *fp;
    int ok, result = EXIT_ERROR;

    if (cli_version_option(argc, argv, "jededit")) {
        return 0;
    }
    if (cli_has_option(argc, argv, "--help")) {
        usage(stdout);
        return 0;
    }
    memset(&opt, 0, sizeof(opt));
    opt.security = -1;
    ok = parse_options(argc, argv, &opt);
    if (ok <= 0) {
        if (ok < 0) {
            fprintf(stderr, "jededit: nothing to do; --normalize rewrites the file without changes\n");
        }
        usage(stderr);
        free(opt.edits);
        return EXIT_UNWRITTEN;
    }

    if (opt.config != NULL) {
        if (!config_map(opt.config, &map)) {
            goto done;
        }
        opt.in = opt.config;
        goto edits;
    }

    /* read the input */
    if (fusecraft_resolve_ci_path(opt.in, target, sizeof(target)) != 0) {
        fusecraft_normalize_slashes(opt.in, target, sizeof(target));
    }
#ifndef _WIN32
    if (opt.in_place) {
        /* replace the file a symbolic link points to, not the link */
        char real[PATH_MAX];
        if (realpath(target, real) != NULL) {
            snprintf(target, sizeof(target), "%s", real);
        }
    }
#endif
    fp = fopen(target, "rb");
    if (fp == NULL) {
        fprintf(stderr, "jededit: %s: %s\n", opt.in, strerror(errno));
        goto done;
    }
    if (opt.out != NULL && same_file(fp, opt.out)) {
        fprintf(stderr, "jededit: %s is the input file; use --in-place to replace it\n", opt.out);
        fclose(fp);
        result = EXIT_UNWRITTEN;
        goto done;
    }
    ok = jed_read(fp, &map, error, sizeof(error));
    fclose(fp);
    if (!ok) {
        fprintf(stderr, "jededit: %s: %s\n", opt.in, error);
        goto done;
    }
    if (!jed_check_transmission(&map, error, sizeof(error))) {
        fprintf(stderr, "jededit: warning: %s: %s; writing the computed checksum\n", opt.in, error);
    }

    /* the edits */
edits:
    for (size_t i = 0; i < opt.nedits; i++) {
        const edit_t *e = &opt.edits[i];
        if (e->first >= map.nfuses || e->count > map.nfuses - e->first) {
            unsigned long last = e->first + e->count - 1;
            fprintf(stderr, "jededit: fuse %lu does not exist: %s has %lu fuses (0-%lu)\n",
                    e->first >= map.nfuses ? e->first : last, opt.in, map.nfuses, map.nfuses - 1);
            goto done;
        }
    }
    before = malloc(map.nfuses);
    if (before == NULL) {
        fprintf(stderr, "jededit: out of memory\n");
        goto done;
    }
    memcpy(before, map.fuses, map.nfuses);
    for (size_t i = 0; i < opt.nedits; i++) {
        const edit_t *e = &opt.edits[i];
        for (unsigned long f = e->first; f < e->first + e->count; f++) {
            map.fuses[f] = e->op == EDIT_SET ? 1 : e->op == EDIT_CLEAR ? 0 : (unsigned char)!map.fuses[f];
        }
    }
    for (unsigned long f = 0; f < map.nfuses; f++) {
        set += !before[f] && map.fuses[f];
        cleared += before[f] && !map.fuses[f];
    }
    if (opt.security >= 0 && !set_security(&map, opt.security)) {
        fprintf(stderr, "jededit: out of memory\n");
        goto done;
    }
    if (opt.drop_notes) {
        drop_fields(&map, "N");
    }
    if (opt.drop_vectors) {
        drop_fields(&map, "V");
        drop_fields(&map, "P");
        drop_fields(&map, "QV");
    }
    if (opt.standard_header) {
        char *design = standard_header(map.design != NULL ? map.design : "");
        if (design == NULL) {
            fprintf(stderr, "jededit: out of memory\n");
            goto done;
        }
        free(map.design);
        map.design = design;
    }
    if (set + cleared != 0 && has_field(&map, "V")) {
        fprintf(stderr, "jededit: warning: the test vectors (V fields) were not checked against the "
                        "changed fuses; --drop-vectors removes them\n");
    }

    /* write the output */
    if (opt.in_place) {
        fp = open_temporary(target, temporary, sizeof(temporary));
        written = temporary;
    } else {
        fp = fusecraft_fopen_ci(opt.out, "wb");
        written = opt.out;
    }
    if (fp == NULL) {
        fprintf(stderr, "jededit: %s: %s\n", opt.in_place ? temporary : opt.out, strerror(errno));
        goto done;
    }
    ok = jed_write(fp, &map, &opt.write, &transmission);
    if (fclose(fp) != 0) {
        ok = 0;
    }
    if (ok && opt.in_place && replace_file(temporary, target) != 0) {
        fprintf(stderr, "jededit: %s: %s\n", target, strerror(errno));
        unlink(temporary);
        goto done;
    }
    if (!ok) {
        fprintf(stderr, "jededit: %s: write error\n", written);
        unlink(written);
        goto done;
    }
    printf("%lu fuse%s changed (set %lu, cleared %lu); C %04X -> %04X; transmission %04X%s\n", set + cleared,
           set + cleared == 1 ? "" : "s", set, cleared, map.checksum, jed_fuse_checksum(map.fuses, map.nfuses),
           transmission, transmission == 0 && opt.write.keep_disabled ? " (disabled)" : "");
    result = 0;
done:
    free(before);
    free(opt.edits);
    jed_free(&map);
    return result;
}
