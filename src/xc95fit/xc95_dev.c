/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_dev.c - device lookup and fuse addressing of the XC9500 families.
 * The tables are in xc95_tables.c; see xc95_dev.h.
 *
 * JEDEC order (XC9500XL/XV): the rows one after the other; within a row
 * the columns; within a column the blocks; within a block's column its
 * 8 or 6 bits. The JTAG word of (row, column) holds 8 bits of each block.
 *
 * JEDEC order (XC9500): the blocks one after the other. A block has its
 * 72 rows of 108 fuses (the columns in order, 8 or 6 bits each), then its
 * wired-AND area: per source block 18 rows, one per macrocell, of 36
 * fuses, one per block input im, in 5 columns (column im % 5, bit im / 5)
 * of 8 (column 0) or 7 bits. The JTAG address of a column is
 * fb << 13 | row << 5 | (column / 5) << 3 | column % 5.
 */
#include "xc95_dev.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static int lower_equal(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    return 1;
}

const Xc95Package *xc95_package(const Xc95Device *device, const char *name)
{
    if (!device || !name) return NULL;
    for (int i = 0; i < device->n_packages; i++) {
        const Xc95Package *p = &device->packages[i];
        if (strlen(name) == strlen(p->name) && lower_equal(name, p->name, strlen(name)))
            return p;
    }
    return NULL;
}

/* The package at the end of name: "...-tq100", "...tq100". The speed
 * grade between device and package ("-10-") is skipped. */
static const Xc95Package *package_suffix(const Xc95Device *device, const char *rest)
{
    if (*rest == '-') {
        rest++;
        const char *dash = strchr(rest, '-');
        if (dash) rest = dash + 1;
        else if (isdigit((unsigned char)*rest)) return NULL;
    }
    return xc95_package(device, rest);
}

const Xc95Device *xc95_device_by_name(const char *name, const Xc95Package **package)
{
    const Xc95Device *best = NULL;
    size_t best_len = 0;
    if (package) *package = NULL;
    if (!name) return NULL;
    /* "xa" parts are the same chips. */
    if ((name[0] == 'x' || name[0] == 'X') && (name[1] == 'a' || name[1] == 'A')) name += 2;
    else if ((name[0] == 'x' || name[0] == 'X') && (name[1] == 'c' || name[1] == 'C')) name += 2;
    else return NULL;
    for (int i = 0; i < xc95_n_devices; i++) {
        const char *d = xc95_devices[i].name + 2;
        size_t n = strlen(d);
        if (strlen(name) >= n && lower_equal(name, d, n) && n > best_len) {
            best = &xc95_devices[i];
            best_len = n;
        }
    }
    if (!best) return NULL;
    const char *rest = name + best_len;
    if (!*rest) return best;
    const Xc95Package *p = package_suffix(best, rest);
    if (!p) {
        /* "xc95144xl-10": a speed grade alone */
        const char *s = rest;
        if (*s == '-') s++;
        while (isdigit((unsigned char)*s)) s++;
        if (s == rest || *s) return NULL;
    }
    if (package) *package = p;
    return best;
}

int xc95_name_grade(const char *name)
{
    const Xc95Device *d = xc95_device_by_name(name, NULL);
    if (!d) return 0;
    /* after the device name: "-10", "-10-tq100", "-10tq100" */
    const char *s = strchr(name, '-');
    if (!s || !isdigit((unsigned char)s[1])) return 0;
    return atoi(s + 1);
}

const Xc95Speed *xc95_speed(const Xc95Device *device, int grade)
{
    if (!device || !device->n_speeds) return NULL;
    if (!grade) return &device->speeds[0];
    for (int i = 0; i < device->n_speeds; i++)
        if (device->speeds[i].grade == grade) return &device->speeds[i];
    return NULL;
}

const char *const xc95_delay_names[XC95_T_COUNT] = {
    "DEL_CLK_Q", "DEL_D_Q_COMB", "DEL_EXP_D", "DEL_EXP_EXP", "DEL_IBUF_FCLK", "DEL_IBUF_FOE",
    "DEL_IBUF_FSR", "DEL_IBUF_IMUX", "DEL_IMUX_D_HP", "DEL_IMUX_D_LP", "DEL_IMUX_PT_CE",
    "DEL_IMUX_PT_CLK", "DEL_IMUX_PT_OE", "DEL_IMUX_PT_SR", "DEL_OBUF_FAST", "DEL_OBUF_SLOW",
    "DEL_SR_Q", "DEL_UIM_IMUX", "RECREM_SR_CLK recovery", "RECREM_SR_CLK removal",
    "SETUPHOLD_CE_CLK setup", "SETUPHOLD_CE_CLK hold", "SETUPHOLD_D_CLK setup",
    "SETUPHOLD_D_CLK hold", "WIDTH_CLK", "WIDTH_CLK_PT", "WIDTH_SR",
};

int xc95_devices_by_fuses(unsigned long n_fuses, const Xc95Device **out, int max)
{
    int n = 0;
    for (int i = 0; i < xc95_n_devices; i++) {
        if ((unsigned long)xc95_devices[i].n_fuses != n_fuses) continue;
        if (n < max) out[n] = &xc95_devices[i];
        n++;
    }
    return n;
}

const Xc95Device *xc95_device_by_fuses(unsigned long n_fuses)
{
    const Xc95Device *d;
    return xc95_devices_by_fuses(n_fuses, &d, 1) == 1 ? d : NULL;
}

enum { ROW_BITS = 8 * 9 + 6 * 6, UIM_ROW_BITS = 36 };

/* fuses of one XC9500 block: its rows and its wired-AND area */
static long block_bits(const Xc95Device *device)
{
    return (long)device->family->n_rows * ROW_BITS + (long)device->n_fbs * XC95_MCS * UIM_ROW_BITS;
}

long xc95_fuse(const Xc95Device *device, int fb, int row, int column, int bit)
{
    int blocks = device->n_fbs;
    if (fb < 0 || fb >= blocks || row < 0 || row >= device->family->n_rows ||
        column < 0 || column >= 15 || bit < 0 || bit >= (column < 9 ? 8 : 6))
        return -1;
    if (device->family->id == XC95_FAMILY_XC9500)
        return fb * block_bits(device) + (long)row * ROW_BITS +
               (column < 9 ? column * 8 + bit : 72 + (column - 9) * 6 + bit);
    long row_bits = (long)ROW_BITS * blocks;
    long offset = column < 9 ? (long)column * 8 * blocks + fb * 8 + bit :
                  (long)72 * blocks + (long)(column - 9) * 6 * blocks + fb * 6 + bit;
    return row * row_bits + offset;
}

long xc95_jtag_address(const Xc95Device *device, int fb, int row, int column)
{
    if (fb < 0 || fb >= device->n_fbs || row < 0 || row >= device->family->n_rows ||
        column < 0 || column >= 15)
        return -1;
    long address = (long)row << 5 | (long)(column / 5) << 3 | column % 5;
    return device->family->id == XC95_FAMILY_XC9500 ? (long)fb << 13 | address : address;
}

long xc95_uim_fuse(const Xc95Device *device, int fb, int im, int src_fb, int mc)
{
    if (device->family->id != XC95_FAMILY_XC9500 || fb < 0 || fb >= device->n_fbs ||
        src_fb < 0 || src_fb >= device->n_fbs || mc < 0 || mc >= XC95_MCS || im < 0 ||
        im >= device->family->n_imux)
        return -1;
    int column = im % 5, bit = im / 5;
    return fb * block_bits(device) + (long)device->family->n_rows * ROW_BITS +
           ((long)src_fb * XC95_MCS + mc) * UIM_ROW_BITS + (column ? 8 + (column - 1) * 7 + bit : bit);
}

long xc95_ibuf_fuse(const Xc95Device *device, int mc, int copy)
{
    for (int i = 0; i < device->n_ibuf; i++) {
        const Xc95IbufFuse *f = &device->ibuf[i];
        if (f->mc == mc && f->copy == copy) return xc95_tile_fuse(device, f->fb, f->row, f->bit);
    }
    return -1;
}

long xc95_pt_fuse(const Xc95Device *device, int fb, int mc, int pt, int im, int positive)
{
    return xc95_fuse(device, fb, im * 2 + (positive != 0), pt + (mc % 3) * 5, mc / 3);
}

long xc95_mc_fuse(const Xc95Device *device, int fb, int mc, int row)
{
    return xc95_fuse(device, fb, row, mc % 9, 6 + mc / 9);
}

long xc95_tile_fuse(const Xc95Device *device, int fb, int row, int tile_bit)
{
    return xc95_fuse(device, fb, row, tile_bit % 9, 6 + tile_bit / 9);
}

uint32_t xc95_field_bits(const uint8_t *fuses, const Xc95Device *device,
                         const Xc95Field *field, int fb, int mc)
{
    uint32_t value = 0;
    for (int i = 0; i < field->n_bits; i++) {
        long f = mc >= 0 ? xc95_mc_fuse(device, fb, mc, field->row[i]) :
                           xc95_tile_fuse(device, fb, field->row[i], field->bit[i]);
        value = value << 1 | (f >= 0 && fuses[f] ? 1u : 0u);
    }
    return value ^ field->invert;
}

int xc95_field_value(const uint8_t *fuses, const Xc95Device *device,
                     const Xc95Field *field, int fb, int mc)
{
    uint32_t bits = xc95_field_bits(fuses, device, field, fb, mc);
    for (int i = 0; i < field->n_choices; i++)
        if (field->choices[i].bits == bits) return field->choices[i].value;
    return -1;
}

int xc95_imux_source(const uint8_t *fuses, const Xc95Device *device, int fb, int im, int *mc)
{
    const Xc95Imux *m = &device->imux[im];
    unsigned bits = 0;
    for (int i = 0; i < m->n_bits; i++) {
        long f = xc95_tile_fuse(device, fb, m->row, m->bit[i]);
        bits = bits << 1 | (f >= 0 && fuses[f] ? 1u : 0u);
    }
    bits ^= m->invert;
    for (int i = 0; i < m->n_choices; i++) {
        if (m->choices[i].bits != bits) continue;
        *mc = m->choices[i].mc;
        if (m->choices[i].kind == XC95_SRC_FBK) *mc += fb * XC95_MCS;
        return m->choices[i].kind;
    }
    *mc = -1;
    return -1;
}
