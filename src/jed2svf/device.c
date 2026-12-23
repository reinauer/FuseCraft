/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * device.c - finding the device of a fuse map or a programming file.
 */
#include "target.h"

int j2s_by_name(const char *name, unsigned long nfuses, j2s_target *t)
{
    int r = atf150x_by_name(name, t);     /* -1: a version that is refused */
    if (r) return r;
    return xc95_by_name(name, t) || lc4k_by_name(name, nfuses, t) || max7_by_name(name, t);
}

int j2s_by_fuses(unsigned long nfuses, j2s_target *t)
{
    return atf150x_by_fuses(nfuses, t) || xc95_by_fuses(nfuses, t) || max7_by_fuses(nfuses, t);
}

int j2s_by_idcode(unsigned ir_len, uint32_t ir_idcode, uint32_t idcode, uint32_t mask, j2s_target *t)
{
    if (ir_len == 10 && ir_idcode == 0x059) return atf150x_by_idcode(idcode, mask, t);
    if (ir_len == 8 && ir_idcode == 0xfe) return xc95_by_idcode(idcode, mask, t);
    if (ir_len == 8 && ir_idcode == 0x16) return lc4k_by_idcode(idcode, mask, t);
    return 0;
}

void j2s_list_devices(FILE *fp)
{
    fputs("ATF150x:", fp);
    atf150x_list(fp);
    fputs("\nXC9500XL:", fp);
    xc95_list(fp, 1);
    fputs("\nXC9500:", fp);
    xc95_list(fp, 0);
    fputs("\nispMACH 4000:", fp);
    lc4k_list(fp);
    fputs("\nMAX 7000S (from a POF):", fp);
    max7_list(fp);
    fputc('\n', fp);
}
