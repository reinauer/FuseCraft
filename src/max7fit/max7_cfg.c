/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, LinCUPL team
 *
 * max7_cfg.c - encode a MAX 7000S, AE or B configuration and write its POF.
 *
 * The data stream holds, in this order: five product terms of 88 bits
 * per cell (two bits per PIA line, 01 the line, 10 its complement, 11
 * neither; then one bit per shared expander of the LAB, 0 where the term
 * reads it; a term erased to all 0 is absent), the 13-bit setting of
 * every cell (S; AE adds a bit whose 0 makes the register power up high,
 * B that bit and one more), the PIA (per LAB and line one selector bit
 * per source, 0 selecting it, and on the larger dies a switch bit, 1
 * keeping the line's own selection; B adds two bits), the six global
 * output enables (selector bits and an inversion bit; B adds two bits),
 * the bits of every pad (output enable, slew rate, drain: 6 on S, 7 on
 * AE, 12 on B) and 27, 36 or 46 device bits. This is the layout the MAX
 * 7000 reader of jedsim decodes (src/sim/max7000.c), which also holds
 * the routes.
 */
#include "max7_cfg.h"

#include <stdlib.h>
#include <string.h>

#include "max7000.h"
#include "pof.h"

enum { ROW_BITS = 88, CELL_BITS = 5 * ROW_BITS, MODE_BITS = 13 };

/* The widths of a cell setting, a pad and the device bits, and the two
 * more bits after every B selector. */
static unsigned cell_width(const max7_part_t *p) { return p->order[7] == 'S' ? 13 : p->order[7] == 'B' ? 15 : 14; }
static unsigned pad_width(const max7_part_t *p) { return p->order[7] == 'S' ? 6 : p->order[7] == 'B' ? 12 : 7; }
static unsigned tail_bits(const max7_part_t *p) { return p->order[7] == 'S' ? 27 : p->order[7] == 'B' ? 46 : 36; }
static unsigned b_extra(const max7_part_t *p) { return p->order[7] == 'B' ? 2 : 0; }

static unsigned reverse3(unsigned v) { return (v & 2) | (v >> 2 & 1) | (v << 2 & 4); }

/* The pad bits: S as the reader of S pads takes them; on AE and B as
 * the vendor fits write them, with the enable field in reverse order. */
static unsigned pad_field(const max7_part_t *p, const M7Pad *d)
{
    unsigned en = d->oe == M7_PAD_ON ? 7 : d->oe < 2 ? 5 + (unsigned)d->oe : (unsigned)d->oe - 2;
    switch (p->order[7]) {
    case 'S':
        switch (d->oe) {
        case M7_PAD_INPUT: return 0x3c;
        case M7_PAD_JTAG_IN: return 0x34;
        case M7_PAD_JTAG_OUT: return 0x37;
        }
        return en | (d->slow ? 8u : 0u) | 0x10u | (d->drain ? 0u : 0x20u);
    case 'B':
        switch (d->oe) {
        case M7_PAD_INPUT: return 0x7ce;
        case M7_PAD_JTAG_IN:
        case M7_PAD_JTAG_OUT: return 0xffe;
        }
        return (d->slow ? 1u : 0u) | (d->drain ? 0u : 2u) | 4u | reverse3(en) << 3 | 0xfc0u;
    default:
        switch (d->oe) {
        case M7_PAD_INPUT: return 0x1e;
        case M7_PAD_JTAG_IN:
        case M7_PAD_JTAG_OUT: return 0x7e;
        }
        return (d->slow ? 1u : 0u) | 2u | (d->drain ? 0u : 4u) | 8u | reverse3(en) << 4;
    }
}

static unsigned pad_count(const max7_part_t *p)
{
    unsigned n = p->cells;
    return n <= 64 ? n : n == 128 ? 96 : n == 160 ? 100 : n == 192 ? 120 : 160;
}

static int bonded(const max7_part_t *p, int cell)
{
    unsigned mask = p->cells <= 64 ? 0xffff : p->cells == 128 ? 0xbdbd : 0xb5b5;
    return (mask >> (cell % 16)) & 1;
}

int max7_pad_slot(const max7_part_t *p, int cell)
{
    if (cell < 0 || cell >= (int)p->cells || !bonded(p, cell)) return -1;
    int slot = 0;
    for (int i = 0; i < cell; i++) slot += bonded(p, i);
    return slot;
}

int max7_slot_pin(const max7_part_t *p, int slot)
{
    return slot >= 0 && slot < (int)pad_count(p) ? p->pads->pin[slot] : 0;
}

int max7_pin_cell(const max7_part_t *p, int pin)
{
    if (pin <= 0) return -1;
    for (int c = 0; c < (int)p->cells; c++) {
        int slot = max7_pad_slot(p, c);
        if (slot >= 0 && max7_slot_pin(p, slot) == pin) return c;
    }
    return -1;
}

int max7_pin_dedicated(const max7_part_t *p, int pin)
{
    for (int k = 0; k < 4; k++)
        if (pin > 0 && p->pads->dedicated[k] == pin) return p->cells == 256 ? 3 - k : k;
    return -1;
}

int max7_dedicated_pin(const max7_part_t *p, int role)
{
    return p->pads->dedicated[p->cells == 256 ? 3 - role : role];
}

void max7_jtag_slots(const max7_part_t *p, int slots[4])
{
    static const unsigned char test_pads[][4] = {
        {3, 8, 24, 19},   {7, 31, 47, 55},   {23, 35, 71, 83},  {16, 24, 74, 86},
        {8, 38, 88, 118}, {47, 67, 107, 87}, {19, 69, 109, 139}};
    unsigned n = p->cells;
    unsigned family = n == 32 ? 0 : n == 64 ? 1 : n == 128 ? 2 : n == 160 ? 3 : n == 192 ? 4
                      : p->pins == 208 ? 5 : 6;
    for (int k = 0; k < 4; k++) slots[k] = test_pads[family][k];
}

void max7_cfg_init(M7Config *cfg, const max7_part_t *part)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->part = part;
    snprintf(cfg->device, sizeof(cfg->device), "%s", part->order);
    for (int i = 0; i < M7_CELLS; i++) cfg->cell[i].mode = M7_IDLE;
    for (int l = 0; l < M7_CELLS / 16; l++)
        for (int j = 0; j < M7_LINES; j++) cfg->line[l][j] = -1;
    for (int k = 0; k < M7_OES; k++) {
        cfg->oe[k] = -1;
        cfg->oe_inv[k] = 1;
    }
    for (int s = 0; s < M7_PADS; s++) cfg->pad[s].oe = M7_PAD_INPUT;
    cfg->jtag = 1;
    cfg->second_inverted = 1;
}

static void put(unsigned char *bits, unsigned pos, unsigned width, unsigned value)
{
    for (unsigned k = 0; k < width; k++) bits[pos + k] = (value >> k) & 1;
}

static void put_row(unsigned char *bits, unsigned pos, const M7Row *r, int ones)
{
    if (!r->present) {
        memset(bits + pos, ones, ROW_BITS);
        return;
    }
    for (int j = 0; j < M7_LINES; j++) {
        bits[pos + 2 * j] = r->lit[j] != M7_LIT_TRUE;
        bits[pos + 2 * j + 1] = r->lit[j] != M7_LIT_FALSE;
    }
    for (int j = 0; j < 16; j++) bits[pos + 72 + j] = !((r->expander >> j) & 1);
}

/* Rows the setting does not use are erased low, except where the reader
 * expects them erased high (unused clock rows of combinational cells and
 * the rows the single-term settings leave). */
static int unused_high(unsigned mode, int r)
{
    switch (mode) {
    case 0x14bf:
    case 0x163d:
        return r >= 2;
    case 0x1439:
    case 0x163b:
        return r >= 3;
    case 0x108b:
        return r == 2 || r == 4;
    case 0x108f:
        return r == 4;
    case 0x102f:
        return r >= 1;          /* a shared expander alone */
    }
    return (mode & 0x400) && (mode & 8) && r == 3;
}

int max7_cfg_encode(const M7Config *cfg, unsigned char *bits, char *err, size_t size)
{
    const max7_part_t *p = cfg->part;
    unsigned n = p->cells, width = max7_route_width(p), step = width + (n >= 128) + b_extra(p);
    unsigned pads = pad_count(p), cw = cell_width(p);
    memset(bits, 1, p->bits);
    for (unsigned i = 0; i < n; i++) {
        const M7Cell *c = &cfg->cell[i];
        put(bits, n * CELL_BITS + cw * i, MODE_BITS, c->mode);
        if (c->high) {
            if (cw == 13 || (c->mode & 0x400)) {
                snprintf(err, size, "cell %u cannot power up high", i + 1);
                return 0;
            }
            bits[n * CELL_BITS + cw * i + 13] = 0;
        }
        if (c->mode == M7_IDLE) continue;
        for (int r = 0; r < M7_ROWS; r++)
            put_row(bits, i * CELL_BITS + r * ROW_BITS, &c->row[r], unused_high(c->mode, r));
    }
    unsigned pos = n * (CELL_BITS + cw);
    for (unsigned l = 0; l < n / 16; l++)
        for (unsigned j = 0; j < M7_LINES; j++, pos += step) {
            int sel = cfg->line[l][j];
            if (sel >= (int)width) {
                snprintf(err, size, "PIA line %u of LAB %c selects position %d", j, 'A' + l, sel);
                return 0;
            }
            if (sel >= 0) bits[pos + sel] = 0;
            if (cfg->take[l][j]) {
                if (n < 128) {
                    snprintf(err, size, "PIA line %u of LAB %c has no partner", j, 'A' + l);
                    return 0;
                }
                bits[pos + width] = 0;
            }
        }
    for (int k = 0; k < M7_OES; k++) {
        int sel = cfg->oe[k];
        if (sel >= (int)width) {
            snprintf(err, size, "global output enable %d selects position %d", k + 1, sel);
            return 0;
        }
        if (sel >= 0) bits[pos + sel] = 0;
        bits[pos + width] = sel < 0 ? 1 : cfg->oe_inv[k];
        pos += width + 1 + b_extra(p);
    }
    unsigned pw = pad_width(p), first_pad = p->bits - tail_bits(p) - pw * pads;
    for (unsigned s = 0; s < pads; s++) {
        const M7Pad *d = &cfg->pad[s];
        if (d->oe >= M7_OES || (d->oe >= 0 && cfg->oe[d->oe] < 0)) {
            snprintf(err, size, "pad %u uses global output enable %d, which has no source", s,
                     d->oe + 1);
            return 0;
        }
        put(bits, first_pad + pw * s, pw, pad_field(p, d));
    }
    unsigned count = p->bits;
    if (p->order[7] == 'S') {
        bits[count - 27] = 0;
        bits[count - 26] = cfg->second_inverted;
        bits[count - 17] = cfg->jtag;
    } else {
        bits[count - 36] = 0;
        bits[count - 35] = cfg->second_inverted;
        bits[count - 33] = cfg->jtag;
    }
    return 1;
}

static int put_packet(unsigned char *out, size_t *len, size_t cap, unsigned tag, const void *data,
                      size_t count)
{
    if (*len + 6 + count > cap) return 0;
    unsigned char *q = out + *len;
    q[0] = (unsigned char)tag;
    q[1] = (unsigned char)(tag >> 8);
    for (int k = 0; k < 4; k++) q[2 + k] = (unsigned char)(count >> (8 * k));
    if (count) memcpy(q + 6, data, count);
    *len += 6 + count;
    return 1;
}

int max7_pof_write(FILE *fp, const M7Config *cfg, const unsigned char *bits, const char *creator,
                   const char *design)
{
    unsigned count = cfg->part->bits;
    size_t cap = 1024 + strlen(creator) + strlen(design) + (count + 7) / 8 + 12;
    unsigned char *out = calloc(cap, 1), *data = calloc((count + 7) / 8 + 12, 1);
    if (!out || !data) {
        free(out);
        free(data);
        return 0;
    }
    size_t len = 12;
    memcpy(out, "POF\0", 4);
    out[6] = 1;                     /* version 65536 */
    out[8] = 6;                     /* packets */
    static const unsigned char security[2] = {0, 0};
    data[4] = (unsigned char)(count >> 16);
    data[5] = (unsigned char)(count >> 24);
    for (int k = 0; k < 4; k++) data[6 + k] = (unsigned char)(count >> (8 * k));
    data[10] = 1;
    for (unsigned i = 0; i < count; i++)
        if (bits[i]) data[12 + i / 8] |= (unsigned char)(1u << (i % 8));
    int ok = put_packet(out, &len, cap, 1, creator, strlen(creator) + 1) &&
             put_packet(out, &len, cap, 2, cfg->device, strlen(cfg->device) + 1) &&
             put_packet(out, &len, cap, 3, design, strlen(design) + 1) &&
             put_packet(out, &len, cap, 5, security, 2) &&
             put_packet(out, &len, cap, 17, data, (count + 7) / 8 + 12) &&
             put_packet(out, &len, cap, 8, security, 2);
    if (ok) {
        unsigned crc = pof_crc16(out, len - 2);
        out[len - 2] = (unsigned char)crc;
        out[len - 1] = (unsigned char)(crc >> 8);
        ok = fwrite(out, 1, len, fp) == len;
    }
    free(out);
    free(data);
    return ok;
}
