/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, the JED2PLD team
 */
/* JEDEC fuse map to WinCUPL source or OPAL equations converter. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "sim_pld.h"
#include "jedread.h"
#include "sim_export.h"
#include "sim_seq.h"
#include "locate.h"
#include "banner.h"
#include "cupl.h"
#include "pld_geometry.h"
#include "gal.h"
#include "galette.h"
#include "mapl.h"
#include "opal.h"
#include "pal.h"
#include "util.h"
#include "v10.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <stdarg.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#include <process.h>
#include <windows.h>
#define close  _close
#define fdopen _fdopen
#define fileno _fileno
#define getpid _getpid
#define open   _open
#else
#include <unistd.h>
#endif

#define MAX_FUSES 131072
#define MAX_FILE  (256L * 1024 * 1024) /* sanity limit */

struct jedec
{
    unsigned char fuse[MAX_FUSES];
    unsigned count;
    char device[80];
    label_t label[MAX_PINS];
    char label_words[256][160];
    unsigned label_count;
};

/* Device decoders, tried in order. */
static const struct decoder
{
    int (*supports)(const char *device);
    int (*decode)(const struct conversion *c, struct design *d);
} decoders[] = {
    {v10_supports_device, v10_decode},
    {pal_supports_device, pal_decode},
    {gal_supports_device, gal_decode},
    {mapl_supports_device, mapl_decode},
};

enum output_format
{
    FORMAT_OPAL,
    FORMAT_CUPL,
    FORMAT_GALETTE,
};

static int alternate, silent, announced, strict, to_stdout, ignore_labels;
static unsigned warnings;
static enum output_format output_format;
static const char *source_format, *library_arg, *profile;
static const struct { const char *name, *extension; } source_types[] = {
    {"abel", ".abl"}, {"palasm", ".pds"}, {"ahdl", ".tdf"}, {"plusasm", ".pld"}, {"verilog", ".v"}, {"vhdl", ".vhd"}, {"graph-json", ".json"},
    {"json", ".json"}, {"text", ".txt"}, {NULL, NULL}
};
static const char *pin_file; /* --pins: names that replace the file's labels */
static FILE *errors;
static const char *announce_device, *announce_path;

void pld_report_warning(FILE *err, const char *format, ...)
{
    va_list args;
    warnings++;
    va_start(args, format);
    vfprintf(err, format, args);
    va_end(args);
}

static int reject_warnings(void)
{
    if (!strict || !warnings)
        return 0;
    fputs("Strict mode rejects conversion warnings.\n", errors);
    return 1;
}

void announce_output(void)
{
    if (!announce_path || announced)
        return;
    announced = 1;
    if (!silent)
        fprintf(to_stdout ? stderr : stdout, "Device name    : %s\n%s : %s\n", announce_device,
               output_format == FORMAT_CUPL ? "Output file   " : "Equations file", announce_path);
}

static int starts_with_ignore_case(const char *s, const char *prefix)
{
    return !strncasecmp(s, prefix, strlen(prefix));
}

static void copy_substring(char *dst, size_t size, const char *begin, const char *end)
{
    size_t n = (size_t)(end - begin);
    if (n >= size)
        n = size - 1;
    memcpy(dst, begin, n);
    dst[n] = 0;
}

static const char *path_basename(const char *path)
{
    const char *p = path, *base = path;
    while (*p) {
        if (*p == '/' || *p == '\\' || *p == ':')
            base = p + 1;
        p++;
    }
    return base;
}

static void replace_extension(char *dst, size_t size, const char *src, const char *extension)
{
    const char *dot = strrchr(path_basename(src), '.');
    size_t n        = dot ? (size_t)(dot - src) : strlen(src);
    if (n + strlen(extension) + 1 > size)
        n = size - strlen(extension) - 1;
    memcpy(dst, src, n);
    strcpy(dst + n, extension);
}

/* Compare file identities, including hard links and symbolic links. */
static int stream_matches_path(FILE *stream, const char *path)
{
    if (!*path)
        return 0;
#ifdef _WIN32
    BY_HANDLE_FILE_INFORMATION a, b;
    HANDLE other = CreateFileA(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (other == INVALID_HANDLE_VALUE)
        return 0;
    int same = GetFileInformationByHandle((HANDLE)_get_osfhandle(fileno(stream)), &a) &&
               GetFileInformationByHandle(other, &b) && a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
               a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
    CloseHandle(other);
    return same;
#else
    struct stat a, b;
    return !fstat(fileno(stream), &a) && !stat(path, &b) && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
#endif
}

static void discard_equation_temporary(int fd, const char *path)
{
    int saved = errno;
    if (close(fd) != 0)
        fprintf(errors, "warning: cannot close temporary file '%s': %s\n", path, strerror(errno));
    fusecraft_discard_temp(path, errors);
    errno = saved;
}

/* Create beside the destination so that publishing the completed file is a
 * single rename. Exclusive creation also protects against existing links. */
static FILE *open_equation_temporary(const char *path, char *temporary, size_t size)
{
    for (unsigned attempt = 0; attempt < 100; attempt++) {
        if (snprintf(temporary, size, "%s.%lu.%u.tmp", path, (unsigned long)getpid(), attempt) >= (int)size) {
            errno = ENAMETOOLONG;
            return NULL;
        }
#ifdef _WIN32
        int fd = open(temporary, _O_WRONLY | _O_CREAT | _O_EXCL | _O_TEXT, _S_IREAD | _S_IWRITE);
#else
        int fd = open(temporary, O_WRONLY | O_CREAT | O_EXCL, 0666);
#endif
        if (fd < 0) {
            if (errno == EEXIST)
                continue;
            return NULL;
        }
#ifndef _WIN32
        /* Replacing a private file must not make it more widely readable. */
        struct stat previous;
        if (!stat(path, &previous) && S_ISREG(previous.st_mode) && fchmod(fd, previous.st_mode & 0777)) {
            discard_equation_temporary(fd, temporary);
            return NULL;
        }
#endif
        FILE *stream = fdopen(fd, "w");
        if (!stream) {
            discard_equation_temporary(fd, temporary);
        }
        return stream;
    }
    errno = EEXIST;
    return NULL;
}

static int publish_equations(const char *temporary, const char *path)
{
#ifdef _WIN32
    /* Unlike rename(), this also replaces an existing destination on Windows. */
    return MoveFileExA(temporary, path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
    return rename(temporary, path) == 0;
#endif
}

static char *read_file(const char *path, size_t *length)
{
    FILE *f = fopen(path, "rb");
    char *buf;
    long n;
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) || (n = ftell(f)) < 0 || n > MAX_FILE || fseek(f, 0, SEEK_SET)) {
        fclose(f);
        return NULL;
    }
    buf = malloc((size_t)n + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    /* Read as DOS text: Ctrl-Z ends the file and NUL bytes are skipped. */
    {
        size_t in, out = 0;
        for (in = 0; in < (size_t)n && buf[in] != 0x1a; in++)
            if (buf[in] != 0)
                buf[out++] = buf[in];
        n = (long)out;
    }
    buf[n]  = 0;
    *length = (size_t)n;
    return buf;
}

static void collect_label_tokens(struct jedec *j, const char *begin, const char *end)
{
    const char *p = begin;
    while (p < end && j->label_count < 256) {
        while (p < end && isspace((unsigned char)*p))
            p++;
        const char *word = p;
        while (p < end && !isspace((unsigned char)*p))
            p++;
        if (p > word)
            copy_substring(j->label_words[j->label_count++], 160, word, p);
    }
}

/* The highest pin or node number a label may name on DEVICE. */
static unsigned label_pin_limit(const char *device)
{
    unsigned pins   = MAX_PINS;
    const char *key = device;
    if (starts_with_ignore_case(key, "GAL") || starts_with_ignore_case(key, "PAL"))
        key += 3;
    for (size_t i = 0; i < sizeof(geometries) / sizeof(geometries[0]); i++)
        if (!strcasecmp(key, geometries[i].name)) {
            pins = geometries[i].pins;
            break;
        }
    if (strstr(key, "6001"))
        pins += 18;
    if (strstr(key, "MAPL"))
        pins += 64;
    return pins < MAX_PINS ? pins : MAX_PINS - 1;
}

static void assign_pin_labels(struct jedec *j, const char *device, const char *path)
{
    unsigned pins = label_pin_limit(device);
    for (unsigned i = 0; i < j->label_count; i++) {
        /* Split at the last colon: "a:1:2" is label "a:1" on pin 2. A label must be
         * non-empty (":2" cannot be assembled) and the pin must be positive. */
        char *word = j->label_words[i], *colon = strrchr(word, ':');
        int pin = colon ? atoi(colon + 1) : 0;
        if (pin <= 0 || pin > (int)pins || pin >= MAX_PINS || colon == word) {
            pld_report_warning(errors, "W0401: Missing/invalid pin number for label '%s' in file '%s'.\n", word, path);
        } else if (j->label[pin][0]) {
            pld_report_warning(errors, "W0403: More than one label assigned to pin %d in file '%s'.\n", pin, path);
        } else {
            copy_substring(j->label[pin], MAX_LABEL, word, colon);
            continue;
        }
        pld_report_warning(errors, "W0402: Default labels will be used for equations.\n");
        return;
    }
}

/* Name pins from PATH: "name:pin" entries as in NOTE PINS, separated by white
 * space, with "#" starting a comment to the end of the line. The names replace
 * the labels of the JEDEC file. Returns 0 after an error. */
static int read_pin_file(struct jedec *j, const char *device, const char *path)
{
    size_t length;
    char *buf           = read_file(path, &length);
    unsigned limit      = label_pin_limit(device);
    int named[MAX_PINS] = {0}, line = 1, ok = 1;
    if (!buf) {
        fprintf(errors, "E0001: Could not open file '%s'.\n", path);
        return 0;
    }
    for (char *p = buf; *p && ok;) {
        if (*p == '#') {
            while (*p && *p != '\n')
                p++;
            continue;
        }
        if (isspace((unsigned char)*p)) {
            line += *p++ == '\n';
            continue;
        }
        char *word = p, *colon = NULL, *digits;
        for (; *p && !isspace((unsigned char)*p); p++)
            if (*p == ':')
                colon = p;
        char saved = *p;
        *p         = 0;
        long pin   = colon ? strtol(colon + 1, &digits, 10) : 0;
        ok         = 0;
        if (!colon || colon == word + (*word == '/') || !isdigit((unsigned char)colon[1]) || *digits)
            fprintf(errors, "%s:%d: Expected name:pin, not '%s'.\n", path, line, word);
        else if (pin < 1 || pin > (long)limit)
            fprintf(errors, "%s:%d: The %s has no pin %ld.\n", path, line, device, pin);
        else if (colon - word >= MAX_LABEL)
            fprintf(errors, "%s:%d: The name for pin %ld is longer than %d characters.\n", path, line, pin,
                    MAX_LABEL - 1);
        else if (named[pin])
            fprintf(errors, "%s:%d: Pin %ld is named twice.\n", path, line, pin);
        else {
            copy_substring(j->label[pin], MAX_LABEL, word, colon);
            named[pin] = ok = 1;
        }
        *p = saved;
    }
    free(buf);
    return ok;
}

static int canonicalize_device_name(char device[80], int automatic);

/* Find the device name in the header (the text before the first '*'). */
static void scan_device(struct jedec *j, const char *buf, size_t length, int extended)
{
    const char *p, *first_star = memchr(buf, '*', length);
    const char *first = NULL, *first_end = NULL;
    memset(j, 0, sizeof(*j));
    if (!first_star)
        return;
    for (p = buf; p < first_star; p++) {
        const char *q;
        char candidate[80];
        if (!isalpha((unsigned char)*p))
            continue;
        if (!starts_with_ignore_case(p, "PAL") && !starts_with_ignore_case(p, "GAL") &&
            !starts_with_ignore_case(p, "MAPL") && !starts_with_ignore_case(p, "PLA") &&
            !starts_with_ignore_case(p, "ATF") && !(extended && starts_with_ignore_case(p, "EC16P8")))
            continue;
        q = p;
        while (q < first_star && (isalnum((unsigned char)*q) || *q == '_'))
            q++;
        /* A bare prefix such as the "gal" in "Legal" is not a device name;
         * keep scanning in that case. */
        if (q - p <= (starts_with_ignore_case(p, "MAPL") ? 4 : 3))
            continue;
        /* Words such as "GALEP" in a "GALEP Jedec-File" banner share the
         * prefix; prefer the first word that names a known device. */
        copy_substring(candidate, sizeof(candidate), p, q);
        for (char *c = candidate; *c; c++)
            *c = (char)toupper((unsigned char)*c);
        if (canonicalize_device_name(candidate, 1)) {
            copy_substring(j->device, sizeof(j->device), p, q);
            return;
        }
        if (!first) {
            first     = p;
            first_end = q;
        }
    }
    /* No known device: report the first candidate as before. */
    if (first) {
        copy_substring(j->device, sizeof(j->device), first, first_end);
        return;
    }
    /* CUPL headers name the part on a "Device  g22v10" line. Use it only when no
     * PAL/GAL/MAPL word was found. */
    for (p = buf; p + 6 < first_star; p++) {
        const char *q;
        if (!starts_with_ignore_case(p, "Device") || (p > buf && isalnum((unsigned char)p[-1])) ||
            !isspace((unsigned char)p[6]))
            continue;
        for (q = p + 6; q < first_star && isspace((unsigned char)*q); q++)
            ;
        p = q;
        while (q < first_star && (isalnum((unsigned char)*q) || *q == '_'))
            q++;
        if (q > p)
            copy_substring(j->device, sizeof(j->device), p, q);
        return;
    }
}

static const char *device_library_key(const char *d)
{
    if (starts_with_ignore_case(d, "PAL") || starts_with_ignore_case(d, "GAL"))
        return d + 3;
    return d;
}

/* Rewrite DEVICE to its library name. Returns 0 when it matches no known device. */
static int canonicalize_device_name(char device[80], int automatic)
{
    static const char *generic[] = {
        "10H8",    "10L8",   "10P8",   "12H10", "12H6",  "12L10",   "12L6",    "12P10",   "12P6",    "14H4",
        "14H8",    "14L4",   "14L8",   "14P4",  "14P8",  "16C1",    "16C4",    "16H2",    "16H6",    "16H8",
        "16L2",    "16L6",   "16L8",   "16P2",  "16P4",  "16P6",    "16P8",    "16PE8",   "16R4",    "16R6",
        "16R8",    "16RA8",  "16RD8",  "16RM4", "16RP4", "16RP6",   "16RP8",   "16V8QS",  "16V8A",   "16V8",
        "18L4",    "18H4",   "18P4",   "20C1",  "20H10", "20H2",    "20H8",    "20L10",   "20L2",    "20L8",
        "20P10",   "20P2",   "20P8",   "20R4",  "20R6",  "20R8",    "20RA10",  "20RP4",   "20RP6",   "20RP8",
        "20V8QSV", "20V8QS", "20V8AV", "20V8A", "20V8V", "20V8",    "20X10",   "20X4",    "20X8",    "22CV10V",
        "22CV10",  "22V10V", "22V10",  "6001V", "6001",  "MAPL128", "MAPL144", "MAPL244", "MAPL268",
    };
    /* ATF parts use the compatible GAL layout, including its signature. */
    static const char *const atf[] = {"16V8", "20V8", "22V10", "20RA10"};
    if (starts_with_ignore_case(device, "ATF")) {
        for (size_t i = 0; i < sizeof(atf) / sizeof(atf[0]); i++) {
            size_t n = strlen(atf[i]);
            if (!strncmp(device + 3, atf[i], n) && !isdigit((unsigned char)device[3 + n])) {
                snprintf(device, 80, "%s%s", i >= 2 ? "G" : "GAL", atf[i]);
                return 1;
            }
        }
        return 0;
    }
    char raw[80];
    snprintf(raw, sizeof(raw), "%s", device);
    /* The header scanner consumes only one package/speed suffix. */
    if (automatic) {
        char *v = strstr(raw, "V8");
        if (v && (v[2] == 'A' || v[2] == 'B'))
            v[3] = 0;
        else if (v && v[2] == 'Q' && v[3] == 'S')
            v[v[4] == 'V' ? 5 : 4] = 0; /* 20V8QSV is the 28-pin package */
    }
    for (size_t i = 0; i < sizeof(generic) / sizeof(generic[0]); i++) {
        const char *key = generic[i];
        if (!strstr(raw, key))
            continue;
        if (!strcmp(key, "16P8") && (strstr(raw, "EC") || strstr(raw, "10")))
            strcpy(device, "EC16P8");
        else if ((!strcmp(key, "22V10") || !strcmp(key, "22V10V") || !strcmp(key, "20RA10")) && strchr(raw, 'G'))
            snprintf(device, 80, "G%s", key);
        else if (strstr(key, "V8") || strstr(key, "CV10") || strstr(key, "6001"))
            snprintf(device, 80, "GAL%s", key);
        else if (strstr(key, "MAPL"))
            snprintf(device, 80, "%s", key);
        else
            snprintf(device, 80, "PAL%s", key);
        return 1;
    }
    return 0;
}

/* Library key for DEVICE: the name without its PAL/GAL prefix, except that the
 * GAL 22V10 and 20RA10 keep a leading G. KEY must hold 80 bytes. */
static const char *geometry_key(const char *device, char key_buffer[80])
{
    const char *key = device;
    if (starts_with_ignore_case(key, "PAL"))
        key += 3;
    else if (starts_with_ignore_case(key, "GAL")) {
        key += 3;
        if (starts_with_ignore_case(key, "22V10") || starts_with_ignore_case(key, "20RA10")) {
            snprintf(key_buffer, 80, "G%s", key);
            key = key_buffer;
        }
    }
    return key;
}

static const struct geometry *find_geometry(const char *device)
{
    char key_buffer[80];
    const char *key = geometry_key(device, key_buffer);
    for (size_t i = 0; i < sizeof(geometries) / sizeof(geometries[0]); i++)
        if (!strcasecmp(key, geometries[i].name))
            return &geometries[i];
    return NULL;
}

/* Whether COUNT and PINS (0 for any) are the fuse and pin counts of KEY. */
static int geometry_is(const char *key, unsigned count, unsigned pins)
{
    const struct geometry *g = find_geometry(key);
    return g && count == g->fuses && (!pins || pins == g->pins);
}

/* Accept maps with or without the 64-bit signature for the GAL 22V10
 * and CV10 variants, including the 28-pin packages, and the GAL20RA10 map
 * without its trailing unused fuses. */
static int qf_is_valid(const char *key, const struct geometry *g, unsigned count)
{
    int signature_count = (starts_with_ignore_case(key, "G22V10") || starts_with_ignore_case(key, "22CV10")) &&
                          (geometry_is("22V10", count, 0) || geometry_is("G22V10", count, 0));
    int ra10_count      = !strcasecmp(key, "G20RA10") && geometry_is(key, count + G20RA10_TRAILING_FUSES, 0);
    return !g || count == g->fuses || signature_count || ra10_count;
}

/* Check the wide result before narrowing it to a fuse address or count. */
static int parse_unsigned(const char *text, char **end, unsigned *result)
{
    while (isspace((unsigned char)*text))
        text++;
    errno               = 0;
    unsigned long value = strtoul(text, end, 10);
    if (*text == '-' || errno == ERANGE || value > UINT_MAX)
        return 0;
    *result = (unsigned)value;
    return 1;
}

/* Read a complete numeric metadata field without interpreting note text.
 * Conflicting or malformed copies cannot be used to infer a device. */
static int metadata_number(const char *buf, size_t length, const char *tag, unsigned *value)
{
    const char *end = buf + length, *p = memchr(buf, '*', length);
    int found = 0;
    while (p && ++p < end) {
        const char *star = memchr(p, '*', (size_t)(end - p));
        if (!star)
            break;
        while (p < star && isspace((unsigned char)*p))
            p++;
        if (star - p >= 2 && !strncasecmp(p, tag, 2)) {
            unsigned number;
            char *after;
            if (!isdigit((unsigned char)p[2]) || !parse_unsigned(p + 2, &after, &number))
                return -1;
            while (after < star && isspace((unsigned char)*after))
                after++;
            if (after != star || (found && number != *value))
                return -1;
            *value = number;
            found = 1;
        }
        p = star;
    }
    return found;
}

static int matches_metadata(const char *device, unsigned count, unsigned pins)
{
    char key[80];
    const struct geometry *g = find_geometry(device);
    return g && (!pins || pins == g->pins) && qf_is_valid(geometry_key(device, key), g, count);
}

/* Match a bare library name, optionally with an A or B revision suffix.
 * Try the full name first so existing GAL package names keep their meaning. */
static int bare_device_name(char candidate[80])
{
    if (find_geometry(candidate))
        return 1;
    size_t n = strlen(candidate);
    if (n < 2 || (candidate[n - 1] != 'A' && candidate[n - 1] != 'B'))
        return 0;
    candidate[n - 1] = 0;
    return find_geometry(candidate) != NULL;
}

/* Prefer a header part that fits QF/QP. PAL-to-GAL conversion headers often
 * mention both the new GAL and the original PAL. Bare part numbers are
 * accepted only as a complete token at the start of a header line. */
static int detect_from_metadata(char device[80], const char *buf, size_t length)
{
    unsigned count = 0, pins = 0;
    if (metadata_number(buf, length, "QF", &count) != 1)
        return 0;
    if (metadata_number(buf, length, "QP", &pins) < 0)
        return 0;
    if (*device && matches_metadata(device, count, pins))
        return 0;
    const char *end = memchr(buf, '*', length);
    if (!end)
        return 0;
    for (const char *p = buf; p < end;) {
        if (!isalnum((unsigned char)*p)) {
            p++;
            continue;
        }
        const char *start = p;
        while (p < end && (isalnum((unsigned char)*p) || *p == '_'))
            p++;
        char candidate[80];
        copy_substring(candidate, sizeof(candidate), start, p);
        for (char *c = candidate; *c; c++)
            *c = (char)toupper((unsigned char)*c);
        int bare = isdigit((unsigned char)*candidate);
        if (bare) {
            const char *line = start;
            while (line > buf && (line[-1] == ' ' || line[-1] == '\t'))
                line--;
            if (line > buf && line[-1] != '\n' && line[-1] != '\r' && line[-1] != '\002')
                continue;
            if (!bare_device_name(candidate))
                continue;
        } else if (strncmp(candidate, "PAL", 3) && strncmp(candidate, "GAL", 3) &&
                   !(candidate[0] == 'G' && isdigit((unsigned char)candidate[1])))
            continue;
        if (canonicalize_device_name(candidate, 1) && matches_metadata(candidate, count, pins)) {
            strcpy(device, candidate);
            return 1;
        }
    }
    /* These counts identify GAL families. PAL counts such as 2048 and 2560
     * are shared by incompatible devices and must never select a layout. */
    const char *inferred = NULL;
    if (geometry_is("16V8", count, pins))
        inferred = "GAL16V8";
    else if (geometry_is("20V8", count, pins) || geometry_is("20V8V", count, pins))
        inferred = pins == 28 ? "GAL20V8V" : "GAL20V8";
    else if (geometry_is("G22V10", count, pins) || geometry_is("G22V10V", count, pins))
        inferred = pins == 28 ? "G22V10V" : "G22V10";
    else if (geometry_is("G20RA10", count, pins) || geometry_is("G20RA10", count + G20RA10_TRAILING_FUSES, pins))
        inferred = "G20RA10";
    if (!inferred)
        return 0;
    strcpy(device, inferred);
    return 1;
}

/* The Wellon header uses *20PL or *28PL as a package suffix and
 * puts a QF0000 placeholder after the manufacturer line. Recognize only
 * this header shape, so ordinary malformed QF fields still fail. */
static const char *wellon_fields(const char *buf, const char *end, const char **device)
{
    const char *p = buf;
    if (p == end || *p++ != '\002' || !starts_with_ignore_case(p, "MODEL: Wellon programmer"))
        return NULL;
    p += sizeof("MODEL: Wellon programmer") - 1;
    if (*p != '\r' && *p != '\n')
        return NULL;
    while (p < end && (*p == '\r' || *p == '\n'))
        p++;
    if (!starts_with_ignore_case(p, "TYPE:GAL"))
        return NULL;
    p += sizeof("TYPE:GAL") - 1;
    int v8 = starts_with_ignore_case(p, "16V8");
    if (!v8 && !starts_with_ignore_case(p, "22V10"))
        return NULL;
    p += v8 ? 4 : 5;
    if (*p == 'A' || *p == 'B')
        p++;
    if (!starts_with_ignore_case(p, v8 ? " *20PL" : " *28PL"))
        return NULL;
    p += sizeof(" *20PL") - 1;
    if (*p != '\r' && *p != '\n')
        return NULL;
    while (p < end && (*p == '\r' || *p == '\n'))
        p++;
    if (!starts_with_ignore_case(p, "DM:"))
        return NULL;
    while (p < end && *p != '\r' && *p != '\n' && *p != '*')
        p++;
    while (p < end && (*p == '\r' || *p == '\n'))
        p++;
    if (!starts_with_ignore_case(p, "QF0000*"))
        return NULL;
    *device = v8 ? "GAL16V8" : "G22V10V";
    return p + sizeof("QF0000*") - 1;
}

struct compat_device {
    struct jedec *jed;
    const char *key;
    const struct geometry *geometry;
};

static int accept_count(void *user, unsigned count)
{
    const struct compat_device *d = user;
    return qf_is_valid(d->key, d->geometry, count);
}

static void ignore_character(void *user, unsigned char c)
{
    (void)user;
    pld_report_warning(errors, "W0407: Illegal character '%c' in JEDEC fusemap ignored.\n", c);
}

static void collect_note(void *user, const char *q, const char *end)
{
    struct compat_device *d = user;
    if (end - q < 5 || !starts_with_ignore_case(q, "NOTE") || !isspace((unsigned char)q[4])) return;
    /* Skip the whole keyword. NOTE PINSa:2 does not label pin 2. */
    const char *word = q + 4, *after;
    while (word < end && isspace((unsigned char)*word)) word++;
    for (after = word; after < end && !isspace((unsigned char)*after); after++) {}
    if (starts_with_ignore_case(word, "PIN") || starts_with_ignore_case(word, "NODE"))
        collect_label_tokens(d->jed, after, end);
}

static int parse_fields(struct jedec *j, const char *buf, size_t length, const char *device,
                        const char *path, const char *wellon)
{
    char key_buffer[80];
    const char *key = geometry_key(device, key_buffer);
    const struct geometry *g = find_geometry(device);
    struct compat_device context = {j, key, g};
    jed_compat_t c = {
        .fuses = j->fuse, .capacity = sizeof(j->fuse),
        .expected_fuses = g ? g->fuses : 0, .expected_pins = g ? g->pins : 0,
        .strict = strict, .user = &context, .accept_count = accept_count,
        .note = collect_note, .ignored = ignore_character
    };
    switch (jed_read_compat(&c, buf, length, wellon)) {
    case JED_COMPAT_FIELD:
        fputs("Malformed JEDEC field in strict mode.\n", errors);
        return 0;
    case JED_COMPAT_QF:
        fprintf(errors, "E0404: Incorrect QF value for '%s'. Correct value is %u.\n", key, c.expected_fuses);
        return 0;
    case JED_COMPAT_QP:
        fprintf(errors, "E0406: Incorrect QP value for '%s'. Correct value is %u.\n", key, c.expected_pins);
        return 0;
    case JED_COMPAT_CHECKSUM:
        fputs("Invalid or conflicting JEDEC fuse checksum.\n", errors);
        return 0;
    case JED_COMPAT_ORDER:
        fputs("E0411: F Field must appear before L Field in JEDEC file.\n", errors);
        return 0;
    case JED_COMPAT_RANGE:
        fputs("E0405: Fuse number in L field is greater than QF value.\n", errors);
        return 0;
    case JED_COMPAT_EOF:
        fprintf(errors, "E0010: Unexpected EOF encountered in file '%s'.\n", path);
        return 0;
    case JED_COMPAT_TAG:
        fprintf(errors, "E0410: Illegal JEDEC field character '%c' (%d).\n", c.tag, c.tag);
        return 0;
    case JED_COMPAT_NO_LIST:
        fprintf(errors, "E0409: No fuse number found in JEDEC file %s.\n", path);
        return 0;
    case JED_COMPAT_INCOMPLETE:
        fputs("Incomplete Wellon fuse map.\n", errors);
        return 0;
    case JED_COMPAT_LIMIT:
        fprintf(errors, "Invalid JEDEC fuse map: %s\n", path);
        return 0;
    case JED_COMPAT_OK:
        j->count = c.count;
        break;
    }
    if (c.has_checksum && c.checksum != c.computed)
        pld_report_warning(errors, "Warning: JEDEC fuse checksum mismatch: expected %04X, calculated %04X.\n",
                           c.checksum, c.computed);
    if (c.transmission == JED_TRANSMISSION_MALFORMED) {
        fputs("Invalid JEDEC transmission checksum.\n", errors);
        return 0;
    }
    if (c.transmission == JED_TRANSMISSION_UNFRAMED) {
        fputs("Cannot validate JEDEC transmission checksum without STX.\n", errors);
        return 0;
    }
    if (c.transmission == JED_TRANSMISSION_MISMATCH)
        pld_report_warning(errors, "Warning: JEDEC transmission checksum mismatch: expected %04X, calculated %04X.\n",
                           c.trailer, c.calculated);
    return 1;
}

/* Close the -e error log, if any, and pass the exit status through. */
static int finish(int status)
{
    if (errors && errors != stderr) {
        int failed = ferror(errors);
        if (fclose(errors) == EOF)
            failed = 1;
        if (failed) {
            fputs("Could not write error log.\n", stderr);
            status = 2;
        }
    }
    errors = stderr;
    return status;
}

struct options
{
    const char *input, *device, *output, *error, *pins;
    const char *unknown;       /* first unknown option or extra file name */
    const char *bad_format;    /* an unknown --format value */
    char missing[32];          /* the option missing its argument */
    enum output_format format; /* FORMAT_CUPL unless --format says otherwise */
    int help, version;
};

/* Options without a short form are told apart by codes that are not letters. */
enum
{
    OPT_FORMAT = 1,
    OPT_PINS,
    OPT_HELP,
    OPT_VERSION,
    OPT_STRICT,
    OPT_PROFILE,
};

/* Long options. The DOS tool knew none, so they are only recognised as "--"
 * followed by a letter, and take their argument as "--name=value" or as the
 * next word. */
static const struct long_option
{
    const char *name;
    int code, argument;
} long_options[] = {
    {"alternate", 'a', 0}, {"silent", 's', 0},     {"device", 'd', 1},
    {"output", 'o', 1},    {"error-file", 'e', 1}, {"format", OPT_FORMAT, 1},
    {"profile", OPT_PROFILE, 1}, {"strict", OPT_STRICT, 0}, {"library", 'u', 1},
    {"pins", OPT_PINS, 1}, {"help", OPT_HELP, 0},  {"version", OPT_VERSION, 0},
};

static void set_option(struct options *opt, int code, const char *value)
{
    switch (code) {
    case OPT_PROFILE:
        profile = value;
        break;
    case OPT_STRICT:
        strict = 1;
        break;
    case 'a':
        alternate = 1;
        break;
    case 's':
        silent = 1;
        break;
    case 'u':
        library_arg = value;
        break;
    case 'd':
        opt->device = value;
        break;
    case 'o':
        opt->output = value;
        break;
    case 'e':
        opt->error = value;
        break;
    case OPT_FORMAT:
        source_format = NULL;
        if (!strcasecmp(value, "opal") || !strcasecmp(value, "eqn"))
            opt->format = FORMAT_OPAL;
        else if (!strcasecmp(value, "cupl") || !strcasecmp(value, "pld"))
            opt->format = FORMAT_CUPL;
        else if (!strcasecmp(value, "galette") || !strcasecmp(value, "galasm"))
            opt->format = FORMAT_GALETTE;
        else {
            for (unsigned i = 0; source_types[i].name; i++)
                if (!strcasecmp(value, source_types[i].name)) source_format = source_types[i].name;
            if (!source_format && !opt->bad_format) opt->bad_format = value;
        }
        break;
    case OPT_PINS:
        opt->pins = value;
        break;
    case OPT_HELP:
        opt->help = 1;
        break;
    case OPT_VERSION:
        opt->version = 1;
        break;
    }
}

/* Parse "--name[=value]" at ARGV[*I]. Returns 0 after recording an error. */
static int parse_long_option(int argc, char **argv, int *i, struct options *opt)
{
    const char *name = argv[*i] + 2, *equals = strchr(name, '=');
    size_t length = equals ? (size_t)(equals - name) : strlen(name);
    for (size_t k = 0; k < sizeof(long_options) / sizeof(long_options[0]); k++) {
        const struct long_option *o = &long_options[k];
        const char *value           = NULL;
        if (strlen(o->name) != length || strncmp(o->name, name, length))
            continue;
        if (!o->argument && equals)
            break;
        if (o->argument) {
            value = equals ? equals + 1 : *i + 1 < argc ? argv[++*i] : NULL;
            if (!value) {
                snprintf(opt->missing, sizeof(opt->missing), "--%s", o->name);
                return 0;
            }
        }
        set_option(opt, o->code, value);
        return 1;
    }
    opt->unknown = argv[*i];
    return 0;
}

static void parse_command_line(int argc, char **argv, struct options *opt)
{
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (*arg != '-') {
            if (opt->input) {
                opt->unknown = arg; /* A second filename is reported as an unknown option */
                return;
            }
            opt->input = arg;
            continue;
        }
        if (arg[1] == '-' && isalpha((unsigned char)arg[2])) {
            if (!parse_long_option(argc, argv, &i, opt))
                return;
            continue;
        }
        char letter       = (char)tolower((unsigned char)arg[1]);
        const char *value = arg + 2;
        if ((letter == 'a' || letter == 's') && !arg[2])
            set_option(opt, letter, NULL);
        else if (letter == 'd' || letter == 'u' || letter == 'o' || letter == 'e') {
            if (!*value) {
                if (i + 1 == argc || (argv[i + 1][0] == '-' &&
                    !(letter == 'o' && !strcmp(argv[i + 1], "-")))) {
                    snprintf(opt->missing, sizeof(opt->missing), "-%c", letter);
                    return;
                }
                value = argv[++i];
            }
            set_option(opt, letter, value);
        } else {
            opt->unknown = arg;
            return;
        }
    }
}

/* Copy PATH to DST, adding EXTENSION when the file name has none. */
static void with_default_extension(char *dst, size_t size, const char *path, const char *extension)
{
    if (strchr(path_basename(path), '.'))
        snprintf(dst, size, "%s", path);
    else
        replace_extension(dst, size, path, extension);
}

/* Open the -e error log as ERRORS. Returns 0, or 2 after a message on stderr. */
static int open_error_log(const char *path, const char *input_path, const char *output_path)
{
    /* Open without truncating until aliases of input and output have been
     * ruled out. Opening first also detects aliases of a newly created log. */
    FILE *log = fopen(path, "a");
    if (!log) {
        fprintf(stderr, "Cannot write error file %s: %s\n", path, strerror(errno));
        return 2;
    }
    if (stream_matches_path(log, input_path) || stream_matches_path(log, output_path) ||
        (to_stdout && stream_matches_path(stdout, path))) {
        fclose(log);
        fprintf(stderr, "Error log must be different from input and output files: %s\n", path);
        return 2;
    }
#ifdef _WIN32
    int failed = _chsize(fileno(log), 0);
#else
    int failed = ftruncate(fileno(log), 0);
#endif
    if (failed) {
        fprintf(stderr, "Cannot write error file %s: %s\n", path, strerror(errno));
        fclose(log);
        return 2;
    }
    errors = log;
    return 0;
}

/* Find the device, select its decoder and read the fuse map and labels.
 * Returns the decoder, or NULL after a diagnostic. */
static const struct decoder *load_fuse_map(struct jedec *j, char device[80], const char *buf, size_t length,
                                           const char *device_arg, const char *path, int extended)
{
    const struct decoder *decoder = NULL;
    if (strict && !jed_single_frame(buf, length)) {
        fputs("Strict mode requires one STX followed by one ETX.\n", errors);
        return NULL;
    }
    /* Historically jed2pld requires -d for a bare EC16P8 header. */
    scan_device(j, buf, length, extended);
    const char *wellon_device = NULL;
    const char *wellon = strict ? NULL : wellon_fields(buf, buf + length, &wellon_device);
    if (wellon)
        snprintf(j->device, sizeof(j->device), "%s", wellon_device);
    if (device_arg)
        snprintf(j->device, sizeof(j->device), "%s", device_arg);
    snprintf(device, 80, "%s", j->device);
    for (char *c = device; *c; c++)
        *c = (char)toupper((unsigned char)*c);
    int known_device = canonicalize_device_name(device, device_arg == NULL);
    if (!device_arg && !wellon && detect_from_metadata(device, buf, length)) {
        if (known_device)
            pld_report_warning(errors, "Warning: using %s from JEDEC metadata instead of header name %s.\n",
                    device, j->device);
        known_device = 1;
    }
    if (!*device) {
        fprintf(errors, "E1804: Device name not found in file %s.\n", path);
        return NULL;
    }
    /* An unknown name in the file header is "not found" (E1804); a known device
     * that cannot be decoded, or any unknown -d name, is E0004. This is
     * checked before QF and QP are read. */
    for (size_t i = 0; i < sizeof(decoders) / sizeof(decoders[0]) && !decoder; i++)
        if (decoders[i].supports(device))
            decoder = &decoders[i];
    if (!decoder) {
        if (!device_arg && !known_device)
            fprintf(errors, "E1804: Device name not found in file %s.\n", path);
        else
            fprintf(errors, "E0004: Invalid/unsupported device name %s.\n",
                    known_device ? device_library_key(device) : device);
        return NULL;
    }
    const struct geometry *wellon_geometry = wellon ? find_geometry(wellon_device) : NULL;
    if (wellon_geometry) {
        const struct geometry *selected = find_geometry(device);
        if (!selected || selected->fuses != wellon_geometry->fuses || selected->pins != wellon_geometry->pins) {
            fputs("The selected device does not match the Wellon header.\n", errors);
            return NULL;
        }
    }
    if (!parse_fields(j, buf, length, device, path, wellon)) return NULL;
    if (!ignore_labels) assign_pin_labels(j, device, path);
    if (pin_file && !read_pin_file(j, device, pin_file))
        return NULL;
    return reject_warnings() ? NULL : decoder;
}

/* Decode the fuse map and write the design as equations to OUT. */
static int write_design(FILE *out, const struct conversion *c, const struct decoder *decoder, const char *input_path)
{
    if (!decoder) {
        char library[PATH_MAX], message[256], device[80];
        if (library_arg) {
            if (!fusecraft_resolve_explicit_dl(library_arg, library, sizeof(library)) || !fusecraft_is_reg_file(library)) {
                fprintf(c->err, "Cannot locate library %s.\n", library_arg);
                return 0;
            }
        } else if (!fusecraft_find_default_dl(library, sizeof(library)) || !fusecraft_is_reg_file(library)) {
            library[0] = 0;
        }
        snprintf(device, sizeof(device), "%s", c->device);
        for (char *p = device; *p; p++) *p = (char)tolower((unsigned char)*p);
        unsigned flags = SIM_EXPORT_LABELS | (strict ? SIM_LOAD_STRICT : 0);
        if (!sim_export(out, input_path, library, device, flags, source_format ? source_format : "cupl",
                        pin_file, message, sizeof(message))) {
            fprintf(c->err, "%s: %s\n", input_path, message);
            return 0;
        }
        return 1;
    }
    struct design *d = malloc(sizeof(*d));
    int ok           = d && decoder->decode(c, d);
    if (!d || (ok && d->overflow)) {
        fputs("E0100: Unknown internal error.\n", c->err);
        ok = 0;
    }
    if (ok && output_format == FORMAT_CUPL)
        ok = cupl_write(out, c->err, d, input_path);
    else if (ok && output_format == FORMAT_GALETTE)
        ok = galette_write(out, c->err, d);
    else if (ok)
        opal_write(out, d, input_path, alternate);
    free(d);
    return reject_warnings() ? 0 : ok;
}

/* Write the equations to a temporary file and move it into place once it is
 * complete. Returns 1 on success. */
static int write_equation_file(const struct jedec *j, const char *device, const struct decoder *decoder,
                               const char *input_path, const char *output_path)
{
    if (to_stdout) {
        if (stream_matches_path(stdout, input_path) ||
            (pin_file && stream_matches_path(stdout, pin_file))) {
            fputs("Standard output must differ from input and pin files.\n", errors);
            return 0;
        }
        FILE *spool = tmpfile();
        if (!spool) {
            fputs("Could not create output spool.\n", errors);
            return 0;
        }
        announce_device = device_library_key(device);
        announce_path = "standard output";
        const struct conversion conversion = {
            .err = errors, .device = device, .fuses = j->fuse,
            .count = j->count, .labels = (const label_t *)j->label,
        };
        int ok = write_design(spool, &conversion, decoder, input_path);
        if (ferror(spool) || fflush(spool) || fseek(spool, 0, SEEK_SET))
            ok = 0;
        if (ok) {
            char buffer[8192];
            size_t n;
            while ((n = fread(buffer, 1, sizeof(buffer), spool)) != 0)
                if (fwrite(buffer, 1, n, stdout) != n) {
                    ok = 0;
                    break;
                }
            if (ferror(spool) || fflush(stdout) || ferror(stdout))
                ok = 0;
        }
        if (fclose(spool))
            ok = 0;
        if (!ok)
            fputs("Could not convert or write standard output.\n", errors);
        return ok;
    }
    char temporary_path[1080];
    /* Never replace the input, including through a hard link or symlink. */
    FILE *input       = fopen(input_path, "rb");
    int aliases_input = !strcmp(input_path, output_path) || (input && stream_matches_path(input, output_path));
    if (input)
        fclose(input);
    if (aliases_input) {
        fprintf(errors, "Refusing to overwrite the input file %s with equations.\n", input_path);
        return 0;
    }
    FILE *pins       = pin_file ? fopen(pin_file, "rb") : NULL;
    int aliases_pins = pins && stream_matches_path(pins, output_path);
    if (pins)
        fclose(pins);
    if (aliases_pins) {
        fprintf(errors, "Refusing to overwrite the pin file %s with equations.\n", pin_file);
        return 0;
    }
    FILE *output = open_equation_temporary(output_path, temporary_path, sizeof(temporary_path));
    if (!output) {
        fprintf(errors, "E0001: Could not open file '%s'.\n", output_path);
        return 0;
    }
    announce_device                    = device_library_key(device);
    announce_path                      = output_path;
    const struct conversion conversion = {
        .err    = errors,
        .device = device,
        .fuses  = j->fuse,
        .count  = j->count,
        .labels = (const label_t *)j->label,
    };
    int ok           = write_design(output, &conversion, decoder, input_path);
    int write_failed = ferror(output);
    if (fclose(output) == EOF)
        write_failed = 1;
    if (write_failed) {
        fprintf(errors, "Could not write output file '%s'.\n", output_path);
        ok = 0;
    } else if (ok && !publish_equations(temporary_path, output_path)) {
        fprintf(errors, "Could not replace output file '%s'.\n", output_path);
        ok = 0;
    }
    if (!ok)
        fusecraft_discard_temp(temporary_path, errors);
    return ok;
}

static int classic_or_large(const char *buf, size_t length)
{
    /* The largest legacy layout is MAPL128. Larger maps are decoded
     * by FuseCraft, without imposing the compatibility buffer limit. */
    unsigned nfuses = 0;
    const char *start = memchr(buf, 2, length);
    if (start && !strncasecmp(start + 1, "QF", 2)) {
        if (!parse_unsigned(start + 3, NULL, &nfuses))
            nfuses = 0;
    } else if (metadata_number(buf, length, "QF", &nfuses) != 1) {
        nfuses = 0;
    }
    int classic = !strncmp(buf, "POF", 3) || nfuses == 6482 || nfuses == 17402 || nfuses == 42490;
    return classic || nfuses == 13124 || nfuses == 13274 || nfuses == 12274 || nfuses == 12278 || nfuses > 14833;
}

static int convert(const char *input_path, const char *output_path, const char *device_arg)
{
    const struct decoder *decoder = NULL;
    char device[80];
    size_t length;
    char *buf = read_file(input_path, &length);
    if (!buf) {
        fprintf(errors, "E0001: Could not open file '%s'.\n", input_path);
        return 0;
    }
    int large = classic_or_large(buf, length);
    if (!source_format && output_format == FORMAT_OPAL && large)
        source_format = alternate ? "opal-alt" : "opal";
    int native = source_format || (output_format == FORMAT_CUPL &&
                                   (library_arg || large || profile));
    struct jedec *j = calloc(1, sizeof(*j));
    if (native)
        snprintf(device, sizeof(device), "%s", device_arg ? device_arg : "");
    else if (j)
        decoder = load_fuse_map(j, device, buf, length, device_arg, input_path, 0);
    free(buf);
    int ok = j && (native || decoder) && write_equation_file(j, device, decoder, input_path, output_path);
    free(j);
    return ok;
}

static void usage(void)
{
    fputs(JED2PLD_BANNER("") "Usage:\n    jed2pld [Options] jedfile\n"
                             "\t    where jedfile is the JEDEC file to be disassembled.\n\n"
                             "Options:\n    -a           Select alternate operator set i.e.,\n"
                             "\t\t     ! = NOT, & = AND, # = OR and $ = XOR\n"
                             "    -d device    Override the device name in JEDEC file (if any).\n"
                             "    -e errfile   Specify the error log file for error messages.\n"
                             "    -o outfile   Specify the output file (- for standard output).\n"
                             "    -s           Shut off diagnostic messages.\n"
                             "    --strict     Reject warnings and malformed JEDEC fields.\n"
                             "    --pins file  Name pins from file, as name:pin entries.\n"
                             "    -u library   Use an explicit FuseCraft library.\n"
                             "    --profile=portable enables abel, ahdl, plusasm and virtual CUPL.\n"
                             "                 Without it, abel is ABEL-HDL for the same device.\n"
                             "    --format=cupl|opal|galette|palasm|abel|text|json|graph-json|verilog|vhdl\n"
                             "                 Write a WinCUPL source file (default) OPAL equations, or galette source.\n"
                             "    --help, --version\n"
                             "                 Show this text or the version.\n\n"
                             "Long forms: --alternate, --device, --error-file, --output, --silent.\n\n"
                             "Default extensions:\n"
                             "JEDEC file=jed          Output file=pld (eqn with --format=opal)\n"
                             "Error file=err\n",
          stdout);
}

int jed2pld_cli(int argc, char **argv)
{
    source_format = library_arg = profile = NULL;
    silent = strict = announced = alternate = ignore_labels = 0;
    warnings = 0;
    struct options opt    = {.format = FORMAT_CUPL};
    char input_path[1024] = "", output_path[1024] = "", error_path[1024];
    if (argc == 1) {
        usage();
        return 1;
    }
    parse_command_line(argc, argv, &opt);
    if (opt.help && !opt.unknown && !opt.missing[0]) {
        usage();
        return 0;
    }
    if (opt.version && !opt.unknown && !opt.missing[0]) {
        fputs(JED2PLD_BANNER(""), stdout);
        return 0;
    }
    output_format         = opt.format;
    pin_file              = opt.pins;
    const char *extension = opt.format == FORMAT_OPAL ? ".eqn" : ".pld";
    if (source_format)
        for (unsigned i = 0; source_types[i].name; i++)
            if (!strcmp(source_format, source_types[i].name)) extension = source_types[i].extension;
    if (opt.input)
        with_default_extension(input_path, sizeof(input_path), opt.input, ".jed");
    to_stdout = opt.output && !strcmp(opt.output, "-");
    if (opt.output && !to_stdout)
        with_default_extension(output_path, sizeof(output_path), opt.output, extension);
    else if (opt.input && !to_stdout)
        replace_extension(output_path, sizeof(output_path), input_path, extension);
    errors = stderr;
    if (opt.error) {
        with_default_extension(error_path, sizeof(error_path), opt.error, ".err");
        if (open_error_log(error_path, input_path, output_path))
            return 2;
    }
    if (opt.unknown) {
        fprintf(errors, "E0012: Unknown option %s on command line.\n", opt.unknown);
        return finish(2);
    }
    if (opt.missing[0]) {
        fprintf(errors, "E0013: Expect an argument after %s option on command line.\n", opt.missing);
        return finish(2);
    }
    /* abel without a profile: ABEL-HDL for the same device */
    if (source_format && !strcmp(source_format, "abel") && !profile) source_format = "abel-native";
    int portable_only = source_format && (!strcmp(source_format, "abel") ||
                                          !strcmp(source_format, "ahdl") ||
                                          !strcmp(source_format, "plusasm"));
    if (portable_only &&
        (!profile || strcmp(profile, "portable"))) {
        fprintf(errors, "No native %s profile. Use --profile=portable for Boolean source.\n", source_format);
        return finish(2);
    }
    if (profile && !source_format && output_format == FORMAT_CUPL && !strcmp(profile, "portable"))
        source_format = "virtual";
    else if (profile && !(source_format && !strcmp(profile, "portable") &&
                          (!strcmp(source_format, "verilog") || !strcmp(source_format, "vhdl") ||
                           portable_only)) &&
             !(!source_format && output_format == FORMAT_CUPL && !strcmp(profile, "native"))) {
        fputs("Unsupported source profile.\n", errors);
        return finish(2);
    }
    if (library_arg && !source_format && output_format != FORMAT_CUPL) {
        fprintf(errors, "-u requires a FuseCraft source format.\n");
        return finish(2);
    }
    if (opt.bad_format) {
        fprintf(errors, "Unknown output format %s on command line; use opal, cupl or galette.\n", opt.bad_format);
        return finish(2);
    }
    if (!opt.input) {
        fputs("E1801: Missing JEDEC filename on command line.\n", errors);
        return finish(2);
    }
    if (!silent)
        fprintf(to_stdout ? stderr : stdout, "\n" JED2PLD_BANNER("") "\nJEDEC file     : %s\n", input_path);
    return finish(convert(input_path, output_path, opt.device) ? 0 : 2);
}

/* Use the same parse and conversion checks for discovery and export.
 * The caller owns its output spool and diagnostic stream. */
int sim_pld_write(FILE *out, FILE *err, const char *path, const char *device,
                  const char *format, const char *pins, int check, int alt, int labels)
{
    source_format = library_arg = profile = NULL;
    errors = err;
    silent = to_stdout = 1;
    strict = check;
    ignore_labels = !labels;
    warnings = announced = 0;
    alternate = alt;
    pin_file = pins;
    output_format = !strcmp(format, "opal") ? FORMAT_OPAL : FORMAT_GALETTE;
    size_t length;
    char *buf = read_file(path, &length);
    struct jedec *j = calloc(1, sizeof(*j));
    char name[80];
    int ok = 0;
    if (buf && j) {
        if (classic_or_large(buf, length)) {
            free(j);
            free(buf);
            errors = stderr;
            if (output_format == FORMAT_OPAL) return -1;
            fputs("galette requires a DIP GAL16V8, GAL20V8, GAL22V10 or GAL20RA10\n", err);
            return 0;
        }
        const struct decoder *d = load_fuse_map(j, name, buf, length, *device ? device : NULL, path, 1);
        struct conversion c = {err, name, j->fuse, j->count, (const label_t *)j->label};
        if (d) ok = write_design(out, &c, d, path);
    } else fprintf(err, "cannot read %s\n", path);
    free(j);
    free(buf);
    errors = stderr;
    return ok && !ferror(out);
}
