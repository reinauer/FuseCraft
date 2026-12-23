/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * lc4k_dev.c - ispMACH 4000 device lookup and fuse positions.
 */
#include "lc4k_dev.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static int prefix(const char *s, const char *p)
{
    for (; *p; s++, p++)
        if (toupper((unsigned char)*s) != toupper((unsigned char)*p)) return 0;
    return 1;
}

static int equal(const char *a, const char *b)
{
    return prefix(a, b) && strlen(a) == strlen(b);
}

const Lc4kPackage *lc4k_package(const Lc4kDevice *device, const char *name)
{
    for (int i = 0; i < device->n_packages; i++)
        if (equal(name, device->packages[i].name)) return &device->packages[i];
    /* "ft256" for "ft256a": the package of the die with the letter */
    for (int i = 0; i < device->n_packages; i++) {
        const Lc4kPackage *p = &device->packages[i];
        size_t n = strlen(p->name) - strlen(p->suffix);
        if (*p->suffix && strlen(name) == n && prefix(p->name, name)) return p;
    }
    return NULL;
}

/* "TQFP100", "csBGA56", "ucBGA132", "ftBGA256": the full package names */
static const Lc4kPackage *long_package(const Lc4kDevice *device, const char *name)
{
    static const char *const kinds[][2] = {
        {"TQFP", "tq"}, {"CSBGA", "cs"}, {"UCBGA", "uc"}, {"CABGA", "ca"}, {"FPBGA", "fp"},
        {"FTBGA", "ft"}
    };
    for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); k++) {
        size_t n = strlen(kinds[k][0]);
        if (!prefix(name, kinds[k][0]) || !isdigit((unsigned char)name[n])) continue;
        char shortname[16];
        snprintf(shortname, sizeof(shortname), "%s%s", kinds[k][1], name + n);
        return lc4k_package(device, shortname);
    }
    return NULL;
}

/* The package of a part number after the dash: speed grade (digits or
 * x, optional), package letters, N for lead-free, pin count, the letter
 * of the LC4256 die in the 256-ball packages (A: 128 I/O, B: 160 I/O;
 * optional) and temperature grade (optional): "7TN100C", "TN100",
 * "35M56C", "xUMN132", "5FTN256AC". */
static const Lc4kPackage *part_package(const Lc4kDevice *device, const char *s)
{
    static const char *const codes[] = { "UM", "FT", "T", "M", "F", "C" };
    while (isdigit((unsigned char)*s)) s++;
    if (*s == 'x' || *s == 'X') s++;
    const char *code = NULL;
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]) && !code; i++)
        if (prefix(s, codes[i])) code = codes[i];
    if (!code) return NULL;
    s += strlen(code);
    if (*s == 'N' || *s == 'n') s++;
    if (!isdigit((unsigned char)*s)) return NULL;
    int pins = 0;
    while (isdigit((unsigned char)*s) && pins < 10000) pins = pins * 10 + (*s++ - '0');
    char letter = 0;
    if (*s && strchr("ABab", *s)) letter = (char)toupper((unsigned char)*s++);
    if (*s && strchr("CIEcie", *s)) s++;
    if (*s) return NULL;
    for (int i = 0; i < device->n_packages; i++) {
        const Lc4kPackage *p = &device->packages[i];
        if (p->n_pins == pins && !strcmp(p->code, code) && (!letter || p->suffix[0] == letter))
            return p;
    }
    return NULL;
}

/* The package that rest (the name after the part) gives: 1 with
 * *package set, 0 for none given, -1 for an unknown one. */
static int package_of(const Lc4kDevice *device, const char *rest, const Lc4kPackage **package)
{
    *package = NULL;
    if (!*rest) return 0;
    if (*rest == '_') {
        *package = long_package(device, rest + 1);
        return *package ? 1 : -1;
    }
    if (*rest == '-') rest++;
    if ((*package = lc4k_package(device, rest)) != NULL) return 1;
    if ((*package = long_package(device, rest)) != NULL) return 1;
    if ((*package = part_package(device, rest)) != NULL) return 1;
    return -1;
}

const Lc4kDevice *lc4k_device_by_name(const char *name, unsigned long n_fuses,
                                      const Lc4kPackage **package)
{
    return lc4k_device_by_part(name, n_fuses, 0, package);
}

const Lc4kDevice *lc4k_device_by_part(const char *name, unsigned long n_fuses, unsigned pins,
                                      const Lc4kPackage **package)
{
    const Lc4kDevice *found = NULL;
    const Lc4kPackage *found_package = NULL;
    int matches = 0;
    if (package) *package = NULL;
    if (!name) return NULL;
    while (isspace((unsigned char)*name)) name++;
    char text[64];
    size_t n = strlen(name);
    while (n && isspace((unsigned char)name[n - 1])) n--;
    if (n >= sizeof(text)) return NULL;
    memcpy(text, name, n);
    text[n] = 0;
    for (int i = 0; i < lc4k_n_devices; i++) {
        const Lc4kDevice *d = &lc4k_devices[i];
        if (!prefix(text, d->name)) continue;
        const char *rest = text + strlen(d->name);
        /* "LC4064ZC" does not continue a name "LC4064Z..." */
        if (isalpha((unsigned char)*rest) && !prefix(rest, "tq") && !prefix(rest, "cs") &&
            !prefix(rest, "uc") && !prefix(rest, "ca") && !prefix(rest, "fp") && !prefix(rest, "ft"))
            continue;
        const Lc4kPackage *p;
        int got = package_of(d, rest, &p);
        if (got < 0) continue;
        if (n_fuses && (unsigned long)lc4k_n_fuses(d->die) != n_fuses) continue;
        if (!p && pins) {
            /* a part named without its package: the die with a package of pins pins */
            int k = 0;
            while (k < d->n_packages && (unsigned)d->packages[k].n_pins != pins) k++;
            if (k == d->n_packages) continue;
        }
        found = d;
        found_package = p;
        matches++;
    }
    if (matches != 1) return NULL;
    if (package) *package = found_package;
    return found;
}

int lc4k_named_part(const char *text, char *out, size_t size)
{
    const char *s = text;
    while (s && *s) {
        const char *line = s;
        s = strchr(s, '\n');
        if (s) s++;
        while (*line == ' ' || *line == '\t') line++;
        if (!strncmp(line, "N DEVICE ", 9)) {
            line += 9;
        } else {
            if (prefix(line, "NOTE")) line += 4;
            while (*line == ' ' || *line == '\t') line++;
            if (!prefix(line, "DEVICE NAME")) continue;
            line += 11;
            while (*line == ' ' || *line == '\t') line++;
            if (*line != ':') continue;
            line++;
        }
        while (*line == ' ' || *line == '\t') line++;
        size_t n = 0;
        while (line[n] && !isspace((unsigned char)line[n]) && line[n] != '*' && n + 1 < size) n++;
        memcpy(out, line, n);
        out[n] = 0;
        if (n) return 1;
    }
    return 0;
}

const Lc4kDevice *lc4k_device_for_map(unsigned long n_fuses, unsigned pins, const char *name,
                                      const char *design, char *const *fields, size_t n_fields,
                                      const Lc4kPackage **package)
{
    char part[64];
    const Lc4kDevice *d = NULL;
    *package = NULL;
    if (name) {
        d = lc4k_device_by_part(name, n_fuses, pins, package);
    } else {
        for (size_t i = 0; i < n_fields && !d; i++)
            if (lc4k_named_part(fields[i], part, sizeof(part)))
                d = lc4k_device_by_part(part, n_fuses, pins, package);
        if (!d && design && lc4k_named_part(design, part, sizeof(part)))
            d = lc4k_device_by_part(part, n_fuses, pins, package);
    }
    for (int k = 0; d && !*package && pins && k < d->n_packages; k++)
        if ((unsigned)d->packages[k].n_pins == pins) *package = &d->packages[k];
    return d;
}

int lc4k_dies_by_fuses(unsigned long n_fuses, const Lc4kDie **out, int max)
{
    int n = 0;
    for (int i = 0; i < lc4k_n_devices; i++) {
        const Lc4kDie *die = lc4k_devices[i].die;
        if ((unsigned long)lc4k_n_fuses(die) != n_fuses) continue;
        int seen = 0;
        for (int k = 0; k < n && k < max; k++) seen |= out[k] == die;
        if (seen) continue;
        if (n < max) out[n] = die;
        n++;
    }
    return n;
}

void lc4k_part_name(const Lc4kDevice *device, const Lc4kPackage *package, char *out, size_t size)
{
    if (!package) {
        snprintf(out, size, "%s", device->name);
        return;
    }
    snprintf(out, size, "%s-%s%s%d%s", device->name, package->code,
             device->series == LC4K_SERIES_ZE ? "N" : "", package->n_pins, package->suffix);
}

void lc4k_short_name(const Lc4kDevice *device, const Lc4kPackage *package, char *out, size_t size)
{
    char name[32];
    size_t i;
    for (i = 0; device->name[i] && i < sizeof(name) - 1; i++)
        name[i] = (char)tolower((unsigned char)device->name[i]);
    name[i] = 0;
    if (package) snprintf(out, size, "%s-%s", name, package->name);
    else snprintf(out, size, "%s", name);
}

long lc4k_pt_fuse(const Lc4kDie *die, int glb, int pt, int gi, int complement)
{
    return lc4k_fuse(die, 2 * gi + (complement != 0), die->pt_col[glb] + pt);
}

const Lc4kGiFuse *lc4k_gi_options(const Lc4kDie *die, int glb, int gi)
{
    return &die->gi[(glb * LC4K_GIS + gi) * die->gi_mux];
}

static long cell_bit(const Lc4kDie *die, const Lc4kField *f, int cell, int i)
{
    if (i >= f->n || cell < 0 || cell >= die->n_glbs * LC4K_MCS) return -1;
    return lc4k_fuse(die, f->row[i], die->mc_col[cell] + f->col[i]);
}

long lc4k_mc_bit(const Lc4kDie *die, int field, int cell, int i)
{
    return cell_bit(die, &die->mc[field][cell & 1], cell, i);
}

long lc4k_io_bit(const Lc4kDie *die, int field, int cell, int i)
{
    if (cell < 0 || !lc4k_has_io(die, cell)) return -1;
    return cell_bit(die, &die->io[field][cell & 1], cell, i);
}

static long absolute_bit(const Lc4kDie *die, const Lc4kField *f, int i)
{
    if (i >= f->n) return -1;
    return lc4k_fuse(die, f->row[i], f->col[i]);
}

long lc4k_glb_bit(const Lc4kDie *die, int field, int glb, int i)
{
    if (glb < 0 || glb >= die->n_glbs) return -1;
    return absolute_bit(die, &die->glb[glb].f[field], i);
}

long lc4k_global_bit(const Lc4kDie *die, int field, int i)
{
    return absolute_bit(die, &die->global[field], i);
}

long lc4k_input_bit(const Lc4kDie *die, int field, int input, int i)
{
    if (input < 0 || input >= die->n_inputs) return -1;
    return absolute_bit(die, &die->inputs[input].f[field], i);
}

int lc4k_mc_bits(const Lc4kDie *die, int field, int cell)
{
    return die->mc[field][cell & 1].n;
}

int lc4k_io_bits(const Lc4kDie *die, int field, int cell)
{
    return lc4k_has_io(die, cell) ? die->io[field][cell & 1].n : 0;
}

typedef long (*bit_fn)(const Lc4kDie *, int, int, int);

static int read_value(const uint8_t *fuses, const Lc4kDie *die, bit_fn bit, int field, int where)
{
    int value = 0;
    long f = bit(die, field, where, 0);
    if (f < 0) return -1;
    for (int i = 0; f >= 0; f = bit(die, field, where, ++i))
        if (fuses[f]) value |= 1 << i;
    return value;
}

static void write_value(uint8_t *fuses, const Lc4kDie *die, bit_fn bit, int field, int where, int value)
{
    long f;
    for (int i = 0; (f = bit(die, field, where, i)) >= 0; i++) fuses[f] = (uint8_t)((value >> i) & 1);
}

static long global_bit2(const Lc4kDie *die, int field, int unused, int i)
{
    (void)unused;
    return lc4k_global_bit(die, field, i);
}

int lc4k_mc_value(const uint8_t *fuses, const Lc4kDie *die, int field, int cell)
{
    return read_value(fuses, die, lc4k_mc_bit, field, cell);
}

int lc4k_io_value(const uint8_t *fuses, const Lc4kDie *die, int field, int cell)
{
    return read_value(fuses, die, lc4k_io_bit, field, cell);
}

int lc4k_glb_value(const uint8_t *fuses, const Lc4kDie *die, int field, int glb)
{
    return read_value(fuses, die, lc4k_glb_bit, field, glb);
}

int lc4k_global_value(const uint8_t *fuses, const Lc4kDie *die, int field)
{
    return read_value(fuses, die, global_bit2, field, 0);
}

int lc4k_input_value(const uint8_t *fuses, const Lc4kDie *die, int field, int input)
{
    return read_value(fuses, die, lc4k_input_bit, field, input);
}

void lc4k_set_mc(uint8_t *fuses, const Lc4kDie *die, int field, int cell, int value)
{
    write_value(fuses, die, lc4k_mc_bit, field, cell, value);
}

void lc4k_set_io(uint8_t *fuses, const Lc4kDie *die, int field, int cell, int value)
{
    write_value(fuses, die, lc4k_io_bit, field, cell, value);
}

void lc4k_set_glb(uint8_t *fuses, const Lc4kDie *die, int field, int glb, int value)
{
    write_value(fuses, die, lc4k_glb_bit, field, glb, value);
}

void lc4k_set_global(uint8_t *fuses, const Lc4kDie *die, int field, int value)
{
    write_value(fuses, die, global_bit2, field, 0, value);
}

void lc4k_set_input(uint8_t *fuses, const Lc4kDie *die, int field, int input, int value)
{
    write_value(fuses, die, lc4k_input_bit, field, input, value);
}

int lc4k_gi_source(const uint8_t *fuses, const Lc4kDie *die, int glb, int gi)
{
    const Lc4kGiFuse *o = lc4k_gi_options(die, glb, gi);
    int src = LC4K_SRC_NONE;
    for (int k = 0; k < die->gi_mux; k++) {
        if (fuses[lc4k_fuse(die, o[k].row, o[k].col)]) continue;
        if (src != LC4K_SRC_NONE) return -1;
        src = o[k].src;
    }
    return src;
}

int lc4k_set_gi(uint8_t *fuses, const Lc4kDie *die, int glb, int gi, int src)
{
    const Lc4kGiFuse *o = lc4k_gi_options(die, glb, gi);
    int found = src == LC4K_SRC_NONE;
    for (int k = 0; k < die->gi_mux; k++) found |= o[k].src == src;
    if (!found) return 0;
    for (int k = 0; k < die->gi_mux; k++)
        fuses[lc4k_fuse(die, o[k].row, o[k].col)] = (uint8_t)(o[k].src != src);
    return 1;
}

void lc4k_known_fuses(const Lc4kDie *die, uint8_t *map)
{
    long f;
    memset(map, 0, (size_t)lc4k_n_fuses(die));
    for (int glb = 0; glb < die->n_glbs; glb++) {
        for (int row = 0; row < LC4K_PT_ROWS; row++)
            for (int pt = 0; pt < LC4K_PTS; pt++) map[lc4k_fuse(die, row, die->pt_col[glb] + pt)] = 1;
        for (int gi = 0; gi < LC4K_GIS; gi++) {
            const Lc4kGiFuse *o = lc4k_gi_options(die, glb, gi);
            for (int k = 0; k < die->gi_mux; k++) map[lc4k_fuse(die, o[k].row, o[k].col)] = 1;
        }
        for (int field = 0; field < LC4K_GF_COUNT; field++)
            for (int i = 0; (f = lc4k_glb_bit(die, field, glb, i)) >= 0; i++) map[f] = 1;
    }
    for (int cell = 0; cell < die->n_glbs * LC4K_MCS; cell++) {
        for (int field = 0; field < LC4K_MF_COUNT; field++)
            for (int i = 0; (f = lc4k_mc_bit(die, field, cell, i)) >= 0; i++) map[f] = 1;
        for (int field = 0; field < LC4K_IF_COUNT; field++)
            for (int i = 0; (f = lc4k_io_bit(die, field, cell, i)) >= 0; i++) map[f] = 1;
    }
    for (int field = 0; field < LC4K_XF_COUNT; field++)
        for (int i = 0; (f = lc4k_global_bit(die, field, i)) >= 0; i++) map[f] = 1;
    for (int input = 0; input < die->n_inputs; input++)
        for (int field = 0; field < LC4K_INF_COUNT; field++)
            for (int i = 0; (f = lc4k_input_bit(die, field, input, i)) >= 0; i++) map[f] = 1;
}

void lc4k_cell_name(int cell, char *out, size_t size)
{
    int glb = cell / LC4K_MCS;
    snprintf(out, size, "%c%s%d", 'A' + glb % 16, glb >= 16 ? "X" : "", cell % LC4K_MCS);
}

void lc4k_source_name(int src, char *out, size_t size)
{
    char cell[16];
    int n = src & ~LC4K_SRC_KIND;
    switch (src & LC4K_SRC_KIND) {
    case LC4K_SRC_MC: lc4k_cell_name(n, cell, sizeof(cell)); snprintf(out, size, "%s", cell); break;
    case LC4K_SRC_IO: lc4k_cell_name(n, cell, sizeof(cell)); snprintf(out, size, "%s.pin", cell); break;
    case LC4K_SRC_CLK: snprintf(out, size, "CLK%d", n); break;
    case LC4K_SRC_IN: snprintf(out, size, "IN%d", n); break;
    default: snprintf(out, size, "none"); break;
    }
}
