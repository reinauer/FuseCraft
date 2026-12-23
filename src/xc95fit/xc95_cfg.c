/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_cfg.c - configuration of an XC9500XL or XC9500 device to and from
 * its fuse image (see xc95_cfg.h).
 */
#include "xc95_cfg.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MC_FIELD(name, member) { name, offsetof(Xc95McLayout, member) }
#define BLOCK_FIELD(name, member) { name, offsetof(Xc95BlockLayout, member) }
#define GLOBAL_FIELD(name, member) { name, offsetof(Xc95GlobalLayout, member) }

const Xc95FieldDesc xc95_mc_fields[XC95_MF_COUNT] = {
    MC_FIELD("pt0", pt_alloc[0]), MC_FIELD("pt1", pt_alloc[1]), MC_FIELD("pt2", pt_alloc[2]),
    MC_FIELD("pt3", pt_alloc[3]), MC_FIELD("pt4", pt_alloc[4]),
    MC_FIELD("pt0hp", pt_hp[0]), MC_FIELD("pt1hp", pt_hp[1]), MC_FIELD("pt2hp", pt_hp[2]),
    MC_FIELD("pt3hp", pt_hp[3]), MC_FIELD("pt4hp", pt_hp[4]),
    MC_FIELD("sumhp", sum_hp), MC_FIELD("inv", inv), MC_FIELD("up", import_up_alloc),
    MC_FIELD("down", import_down_alloc), MC_FIELD("dir", export_chain_dir),
    MC_FIELD("clk", clk_mux), MC_FIELD("clkinv", clk_inv), MC_FIELD("ce", ce_mux),
    MC_FIELD("rst", rst_mux), MC_FIELD("set", set_mux), MC_FIELD("reg", reg_mode),
    MC_FIELD("init", reg_init), MC_FIELD("out", out_mux), MC_FIELD("oe", oe_mux),
    MC_FIELD("oeinv", oe_inv), MC_FIELD("gnd", iob_gnd), MC_FIELD("slew", iob_slew),
    MC_FIELD("ioboe", iob_oe_mux), MC_FIELD("uimoe", uim_oe_mux), MC_FIELD("uiminv", uim_out_inv),
};

const Xc95FieldDesc xc95_block_fields[XC95_BF_COUNT] = {
    BLOCK_FIELD("enable", enable), BLOCK_FIELD("export_enable", export_enable),
    BLOCK_FIELD("pullup_disable", pullup_disable), BLOCK_FIELD("read_prot", read_prot),
    BLOCK_FIELD("write_prot", write_prot), BLOCK_FIELD("read_prot_b", read_prot_b),
};

const Xc95FieldDesc xc95_global_fields[XC95_GF_COUNT] = {
    GLOBAL_FIELD("fclk0", fclk_enable[0]), GLOBAL_FIELD("fclk1", fclk_enable[1]),
    GLOBAL_FIELD("fclk2", fclk_enable[2]),
    GLOBAL_FIELD("foe0", foe_enable[0]), GLOBAL_FIELD("foe1", foe_enable[1]),
    GLOBAL_FIELD("foe2", foe_enable[2]), GLOBAL_FIELD("foe3", foe_enable[3]),
    GLOBAL_FIELD("fsrinv", fsr_inv), GLOBAL_FIELD("term", term_mode),
    GLOBAL_FIELD("usercode", usercode),
    GLOBAL_FIELD("fclk0", fclk_mux[0]), GLOBAL_FIELD("fclk1", fclk_mux[1]),
    GLOBAL_FIELD("fclk2", fclk_mux[2]),
    GLOBAL_FIELD("fclk0inv", fclk_inv[0]), GLOBAL_FIELD("fclk1inv", fclk_inv[1]),
    GLOBAL_FIELD("fclk2inv", fclk_inv[2]),
    GLOBAL_FIELD("foe0", foe_mux[0]), GLOBAL_FIELD("foe1", foe_mux[1]),
    GLOBAL_FIELD("foe2", foe_mux[2]), GLOBAL_FIELD("foe3", foe_mux[3]),
    GLOBAL_FIELD("foe0inv", foe_inv[0]), GLOBAL_FIELD("foe1inv", foe_inv[1]),
    GLOBAL_FIELD("foe2inv", foe_inv[2]), GLOBAL_FIELD("foe3inv", foe_inv[3]),
};

const Xc95Field *xc95_mc_field(const Xc95Device *device, int id)
{
    return (const Xc95Field *)((const char *)&device->family->mc + xc95_mc_fields[id].offset);
}

const Xc95Field *xc95_block_field(const Xc95Device *device, int id)
{
    return (const Xc95Field *)((const char *)&device->family->block +
                               xc95_block_fields[id].offset);
}

const Xc95Field *xc95_global_field(const Xc95Device *device, int id)
{
    return (const Xc95Field *)((const char *)&device->family->global +
                               xc95_global_fields[id].offset);
}

int xc95_cfg_init(Xc95Config *cfg, const char *part, char *err, size_t err_size)
{
    memset(cfg, 0, sizeof(*cfg));
    const Xc95Package *package;
    const Xc95Device *device = xc95_device_by_name(part, &package);
    if (!device) {
        snprintf(err, err_size, "unknown device '%s'", part);
        return 0;
    }
    if (strlen(part) >= sizeof(cfg->part)) {
        snprintf(err, err_size, "device name '%s' is too long", part);
        return 0;
    }
    cfg->device = device;
    cfg->package = package;
    if (device->family->id == XC95_FAMILY_XC9500)
        for (int fb = 0; fb < device->n_fbs; fb++)
            for (int im = 0; im < XC95_UIM_INPUTS; im++)
                for (int src = 0; src < device->n_fbs; src++) cfg->fb[fb].uim[im][src] = XC95_UIM_ALL;
    for (size_t i = 0; part[i]; i++) cfg->part[i] = (char)tolower((unsigned char)part[i]);
    return 1;
}

long xc95_field_choice(const Xc95Field *field, int value)
{
    for (int i = 0; i < field->n_choices; i++)
        if (field->choices[i].value == value) return field->choices[i].bits;
    return -1;
}

long xc95_imux_choice(const Xc95Device *device, int im, int kind, int mc)
{
    const Xc95Imux *m = &device->imux[im];
    for (int i = 0; i < m->n_choices; i++) {
        const Xc95ImuxChoice *c = &m->choices[i];
        if (c->kind != kind) continue;
        if (kind == XC95_SRC_NONE || kind == XC95_SRC_UIM || c->mc == mc ||
            (kind == XC95_SRC_FBK && c->mc == mc % XC95_MCS))
            return c->bits;
    }
    return -1;
}

static long field_fuse(const Xc95Device *device, const Xc95Field *field, int fb, int mc, int i)
{
    return mc >= 0 ? xc95_mc_fuse(device, fb, mc, field->row[i]) :
                     xc95_tile_fuse(device, fb, field->row[i], field->bit[i]);
}

/* Write the raw value of a field; 0 if a set bit has no fuse. */
static int set_field(uint8_t *fuses, const Xc95Device *device, const Xc95Field *field,
                     int fb, int mc, uint32_t value)
{
    if (field->n_bits < 32 && value >> field->n_bits) return 0;
    uint32_t bits = value ^ field->invert;
    for (int i = 0; i < field->n_bits; i++) {
        long f = field_fuse(device, field, fb, mc, i);
        int on = (int)(bits >> (field->n_bits - 1 - i) & 1);
        if (f < 0) {
            if (on) return 0;
            continue;
        }
        fuses[f] = (uint8_t)on;
    }
    return 1;
}

int xc95_cfg_encode(const Xc95Config *cfg, uint8_t *fuses, char *err, size_t err_size)
{
    const Xc95Device *d = cfg->device;
    const Xc95FamilyDesc *fam = d->family;
    int xc9500 = fam->id == XC95_FAMILY_XC9500;
    /* fuses no field covers stay erased */
    memset(fuses, xc9500, (size_t)d->n_fuses);
    for (int fb = 0; fb < d->n_fbs; fb++) {
        const Xc95FbCfg *b = &cfg->fb[fb];
        for (int im = 0; im < fam->n_imux; im++) {
            const Xc95Imux *m = &d->imux[im];
            unsigned bits = b->imux[im];
            if (m->n_bits > sizeof(m->bit) / sizeof(m->bit[0])) {
                snprintf(err, err_size, "FB%d input %d: invalid selector width %u",
                         fb + 1, im, (unsigned)m->n_bits);
                return 0;
            }
            if (bits >> m->n_bits) {
                snprintf(err, err_size, "FB%d input %d: selector %u has too many bits",
                         fb + 1, im, bits);
                return 0;
            }
            bits ^= m->invert;
            for (int i = 0; i < m->n_bits; i++) {
                long f = xc95_tile_fuse(d, fb, m->row, m->bit[i]);
                if (f >= 0) fuses[f] = (uint8_t)(bits >> (m->n_bits - 1 - i) & 1);
            }
            for (int src = 0; xc9500 && src < d->n_fbs; src++) {
                if (b->uim[im][src] > XC95_UIM_ALL) {
                    snprintf(err, err_size, "FB%d input %d: wired AND of FB%d beyond macrocell 18",
                             fb + 1, im, src + 1);
                    return 0;
                }
                for (int mc = 0; mc < XC95_MCS; mc++)
                    fuses[xc95_uim_fuse(d, fb, im, src, mc)] = (uint8_t)(b->uim[im][src] >> mc & 1);
            }
        }
        for (int id = 0; id < XC95_BF_COUNT; id++) {
            if (!set_field(fuses, d, xc95_block_field(d, id), fb, -1, b->field[id])) {
                snprintf(err, err_size, "FB%d: %s = %lu does not fit its fuses", fb + 1,
                         xc95_block_fields[id].name, (unsigned long)b->field[id]);
                return 0;
            }
        }
        for (int mc = 0; mc < XC95_MCS; mc++) {
            const Xc95McCfg *m = &b->mc[mc];
            for (int pt = 0; pt < XC95_PTS; pt++) {
                uint64_t used = m->pt[pt].pos | m->pt[pt].neg;
                if (fam->n_imux < 64 && used >> fam->n_imux) {
                    snprintf(err, err_size, "FB%d_%d term %d: input beyond %d", fb + 1, mc + 1,
                             pt, fam->n_imux - 1);
                    return 0;
                }
                for (int im = 0; im < fam->n_imux; im++) {
                    fuses[xc95_pt_fuse(d, fb, mc, pt, im, 1)] = (uint8_t)(m->pt[pt].pos >> im & 1);
                    fuses[xc95_pt_fuse(d, fb, mc, pt, im, 0)] = (uint8_t)(m->pt[pt].neg >> im & 1);
                }
            }
            for (int id = 0; id < XC95_MF_COUNT; id++) {
                if (!set_field(fuses, d, xc95_mc_field(d, id), fb, mc, m->field[id])) {
                    snprintf(err, err_size, "FB%d_%d: %s = %lu does not fit its fuses",
                             fb + 1, mc + 1, xc95_mc_fields[id].name,
                             (unsigned long)m->field[id]);
                    return 0;
                }
            }
        }
    }
    for (int id = 0; id < XC95_GF_COUNT; id++) {
        if (!set_field(fuses, d, xc95_global_field(d, id), 0, -1, cfg->global[id])) {
            snprintf(err, err_size, "%s = %lu does not fit its fuses", xc95_global_fields[id].name,
                     (unsigned long)cfg->global[id]);
            return 0;
        }
    }
    for (int mc = 0; mc < d->n_fbs * XC95_MCS; mc++) {
        for (int copy = 0; copy < 2; copy++) {
            long f = xc95_ibuf_fuse(d, mc, copy);
            int on = cfg->ibuf[mc] >> copy & 1;
            if (f >= 0) {
                fuses[f] = (uint8_t)!on;    /* programmed: 0 */
            } else if (on) {
                char name[16];
                xc95_mc_name(name, sizeof(name), mc);
                snprintf(err, err_size, "%s has no input buffer fuse", name);
                return 0;
            }
        }
        if (cfg->ibuf[mc] > 3) {
            snprintf(err, err_size, "input buffer fuses %u of macrocell %d", cfg->ibuf[mc], mc);
            return 0;
        }
    }
    return 1;
}

void xc95_cfg_decode(Xc95Config *cfg, const uint8_t *fuses)
{
    const Xc95Device *d = cfg->device;
    const Xc95FamilyDesc *fam = d->family;
    for (int fb = 0; fb < d->n_fbs; fb++) {
        Xc95FbCfg *b = &cfg->fb[fb];
        memset(b, 0, sizeof(*b));
        for (int im = 0; im < fam->n_imux; im++) {
            const Xc95Imux *m = &d->imux[im];
            unsigned bits = 0;
            for (int i = 0; i < m->n_bits; i++) {
                long f = xc95_tile_fuse(d, fb, m->row, m->bit[i]);
                bits = bits << 1 | (f >= 0 && fuses[f] ? 1u : 0u);
            }
            b->imux[im] = (uint16_t)(bits ^ m->invert);
            for (int src = 0; fam->id == XC95_FAMILY_XC9500 && src < d->n_fbs; src++)
                for (int mc = 0; mc < XC95_MCS; mc++)
                    if (fuses[xc95_uim_fuse(d, fb, im, src, mc)]) b->uim[im][src] |= 1u << mc;
        }
        for (int id = 0; id < XC95_BF_COUNT; id++)
            b->field[id] = xc95_field_bits(fuses, d, xc95_block_field(d, id), fb, -1);
        for (int mc = 0; mc < XC95_MCS; mc++) {
            Xc95McCfg *m = &b->mc[mc];
            for (int pt = 0; pt < XC95_PTS; pt++) {
                for (int im = 0; im < fam->n_imux; im++) {
                    if (fuses[xc95_pt_fuse(d, fb, mc, pt, im, 1)]) m->pt[pt].pos |= 1ull << im;
                    if (fuses[xc95_pt_fuse(d, fb, mc, pt, im, 0)]) m->pt[pt].neg |= 1ull << im;
                }
            }
            for (int id = 0; id < XC95_MF_COUNT; id++)
                m->field[id] = xc95_field_bits(fuses, d, xc95_mc_field(d, id), fb, mc);
        }
    }
    for (int id = 0; id < XC95_GF_COUNT; id++)
        cfg->global[id] = xc95_field_bits(fuses, d, xc95_global_field(d, id), 0, -1);
    memset(cfg->ibuf, 0, sizeof(cfg->ibuf));
    for (int mc = 0; mc < d->n_fbs * XC95_MCS; mc++)
        for (int copy = 0; copy < 2; copy++) {
            long f = xc95_ibuf_fuse(d, mc, copy);
            if (f >= 0 && !fuses[f]) cfg->ibuf[mc] |= (uint8_t)(1u << copy);
        }
}

void xc95_mc_name(char *out, size_t size, int number)
{
    snprintf(out, size, "FB%d_%d", number / XC95_MCS + 1, number % XC95_MCS + 1);
}

int xc95_parse_mc_name(const Xc95Device *device, const char *name)
{
    int fb, mc, n = 0;
    if ((name[0] != 'F' && name[0] != 'f') || (name[1] != 'B' && name[1] != 'b')) return -1;
    if (sscanf(name + 2, "%d_%d%n", &fb, &mc, &n) != 2 || name[2 + n]) return -1;
    if (fb < 1 || fb > device->n_fbs || mc < 1 || mc > XC95_MCS) return -1;
    return (fb - 1) * XC95_MCS + mc - 1;
}
