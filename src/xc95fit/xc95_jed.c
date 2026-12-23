/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_jed.c - the JEDEC file of an XC9500XL or XC9500 fuse image.
 *
 *   <note>                     a line of text and an empty line before
 *                              STX: iMPACT refuses a design
 *                              specification after STX
 *   STX QF<fuses>*
 *   QP<pins>*  QV0*  F0*
 *   N DEVICE <PART>*           "XC95144XL-10-TQ100": device, speed grade
 *                              and package, as the readers of these maps
 *                              expect it
 *   L<address> <group> <group> ...*
 *   C<fuse checksum>*
 *   ETX <transmission checksum>
 *
 * XC9500XL: one L field per row and column of the bitstream (xc95_dev.h):
 * the 8 or 6 fuses of that column in every function block, a group per
 * block. XC9500: per block, one L field per row and five columns (0-4,
 * 5-9, 10-14), a group per column, then one per row of the wired-AND
 * area, its five columns of 8 and 7 fuses as groups. The
 * fuse checksum is the 16-bit sum of the fuses packed into bytes, fuse 0
 * as the least significant bit; the transmission checksum the 16-bit sum
 * of the bytes from STX through ETX.
 */
#include "xc95_cfg.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    FILE *fp;
    unsigned sum;
    int ok;
} Out;

static void put(Out *o, const char *text)
{
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) o->sum += *p;
    if (fputs(text, o->fp) == EOF) o->ok = 0;
}

static void putf(Out *o, const char *format, ...)
{
    char text[600];
    va_list ap;
    va_start(ap, format);
    vsnprintf(text, sizeof(text), format, ap);
    va_end(ap);
    put(o, text);
}

int xc95_jed_write(FILE *fp, const Xc95Config *cfg, const uint8_t *fuses, const char *note)
{
    const Xc95Device *d = cfg->device;
    Out o = { fp, 0, 1 };
    char part[sizeof(cfg->part)];
    size_t i;
    for (i = 0; cfg->part[i]; i++) part[i] = (char)toupper((unsigned char)cfg->part[i]);
    part[i] = '\0';

    if (fprintf(fp, "%s\n\n", note && *note ? note : d->family->id == XC95_FAMILY_XC9500 ? "XC9500 fuse map" : "XC9500XL fuse map") < 0) o.ok = 0;
    put(&o, "\002");
    putf(&o, "QF%d*\n", d->n_fuses);
    if (cfg->package) putf(&o, "QP%d*\n", cfg->package->n_pins);
    put(&o, "QV0*\nF0*\n");
    putf(&o, "N DEVICE %s*\n", part);
    if (d->family->id == XC95_FAMILY_XC9500) {
        for (int fb = 0; fb < d->n_fbs; fb++) {
            for (int row = 0; row < d->family->n_rows; row++) {
                for (int column = 0; column < 15; column += 5) {
                    char line[80];
                    int n = snprintf(line, sizeof(line), "L%07ld", xc95_fuse(d, fb, row, column, 0));
                    for (int c = column; c < column + 5; c++) {
                        line[n++] = ' ';
                        long first = xc95_fuse(d, fb, row, c, 0);
                        for (int bit = 0; bit < (c < 9 ? 8 : 6); bit++)
                            line[n++] = fuses[first + bit] ? '1' : '0';
                    }
                    line[n] = '\0';
                    putf(&o, "%s*\n", line);
                }
            }
            for (int src = 0; src < d->n_fbs; src++) {
                for (int mc = 0; mc < XC95_MCS; mc++) {
                    long first = xc95_uim_fuse(d, fb, 0, src, mc);
                    char line[80];
                    int n = snprintf(line, sizeof(line), "L%07ld", first);
                    for (int f = 0; f < 36; f++) {
                        if (f == 0 || f == 8 || f == 15 || f == 22 || f == 29) line[n++] = ' ';
                        line[n++] = fuses[first + f] ? '1' : '0';
                    }
                    line[n] = '\0';
                    putf(&o, "%s*\n", line);
                }
            }
        }
    }
    for (int row = 0; d->family->id != XC95_FAMILY_XC9500 && row < d->family->n_rows; row++) {
        for (int column = 0; column < 15; column++) {
            int width = column < 9 ? 8 : 6;
            char line[16 + XC95_MAX_FBS * 9];
            int n = snprintf(line, sizeof(line), "L%07ld", xc95_fuse(d, 0, row, column, 0));
            for (int fb = 0; fb < d->n_fbs; fb++) {
                line[n++] = ' ';
                long first = xc95_fuse(d, fb, row, column, 0);
                for (int bit = 0; bit < width; bit++) line[n++] = fuses[first + bit] ? '1' : '0';
            }
            line[n] = '\0';
            putf(&o, "%s*\n", line);
        }
    }
    unsigned checksum = 0;
    for (long f = 0; f < d->n_fuses; f += 8) {
        unsigned byte = 0;
        for (int b = 0; b < 8 && f + b < d->n_fuses; b++)
            if (fuses[f + b]) byte |= 1u << b;
        checksum += byte;
    }
    putf(&o, "C%04X*\n", checksum & 0xffff);
    put(&o, "\003");
    if (fprintf(fp, "%04X\n", o.sum & 0xffff) < 0) o.ok = 0;
    return o.ok;
}
