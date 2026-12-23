/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_fitout.c - the configuration and the report of a placed design.
 *
 * The configuration starts erased; only what the design uses is set:
 * the used blocks are enabled, every block input that carries a signal
 * selects its source, the others select nothing; the macrocells get
 * their terms and settings. Pins the design does not use stay erased,
 * their macrocells off, and the device holds them with its keepers. An
 * output pin without an output enable has its enable term unused and
 * inverted, so that it is always on; a buried macrocell has its output
 * off. Output pins have the fast slew rate.
 *
 * XC9500: a macrocell drives the interconnect only where a block reads
 * it there; a gated node through its output enable, a node in a wired
 * AND that needs its complement inverted (then every block that reads
 * it alone takes the complement of its input). A block input that
 * carries a wired AND selects the interconnect with all its macrocells.
 */
#include "xc95_place.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const Xc95Device *d;
    char *err;
    size_t err_size;
    int ok;
} Fill;

static void set_value(Fill *f, uint32_t *field, const Xc95Field *desc, int value, const char *what)
{
    long bits = xc95_field_choice(desc, value);
    if (bits < 0) {
        if (f->ok) snprintf(f->err, f->err_size, "the device has no setting for %s", what);
        f->ok = 0;
        return;
    }
    *field = (uint32_t)bits;
}

static void mc_value(Fill *f, Xc95McCfg *m, int id, int value)
{
    set_value(f, &m->field[id], xc95_mc_field(f->d, id), value, xc95_mc_fields[id].name);
}

static void mc_flag(Fill *f, Xc95McCfg *m, int id, int on)
{
    if (xc95_mc_field(f->d, id)->n_bits) m->field[id] = on ? 1 : 0;
}

/* a setting only some families have */
static void mc_value_if(Fill *f, Xc95McCfg *m, int id, int value)
{
    if (xc95_mc_field(f->d, id)->n_bits) mc_value(f, m, id, value);
}

/* XC9500: the block clock or output enable that carries the signal with
 * this polarity, -1 none */
static int global_mux(const int *pin_of, const int *inv_of, int n, const int *pin_sig, int s, int inv)
{
    for (int j = 0; j < n; j++)
        if (pin_of[j] >= 0 && pin_sig[pin_of[j]] == s && inv_of[j] == inv) return j;
    return -1;
}

/* XC9500: block input im of block fb reads macrocell mc through its
 * local feedback, which is faster than the interconnect */
static long local_feedback(const Xc95Device *d, int fb, int im, int mc)
{
    return mc / XC95_MCS == fb ? xc95_imux_choice(d, im, XC95_SRC_FBK, mc) : -1;
}

static int global_index(const int *sigs, int n, int s)
{
    for (int k = 0; k < n; k++)
        if (sigs[k] == s) return k;
    return -1;
}

static void put_cube(Xc95Term *t, const XCover *c, int cube, const int *im_of, uint64_t flip, Fill *f)
{
    t->pos = t->neg = 0;
    for (int l = c->start[cube]; l < c->start[cube + 1]; l++) {
        int s = c->lit[l] >> 1, im = im_of[s];
        if (im < 0) {
            if (f->ok) snprintf(f->err, f->err_size, "a signal is not routed into its block");
            f->ok = 0;
            return;
        }
        if ((c->lit[l] & 1) ^ (int)(flip >> im & 1)) t->neg |= 1ull << im;
        else t->pos |= 1ull << im;
    }
}

int xc95_place_config(const XNet *net, const XPlace *pl, const char *design, Xc95Config *cfg,
                      char *err, size_t err_size)
{
    if (!xc95_cfg_init(cfg, pl->part, err, err_size)) return 0;
    const Xc95Device *d = cfg->device;
    Fill f = { d, err, err_size, 1 };
    int n_imux = d->family->n_imux;
    int xc9500 = d->family->id == XC95_FAMILY_XC9500;
    int *im_of = malloc((size_t)(net->n_sig + 1) * sizeof(int));
    if (!im_of) exit(2);
    /* XC9500: the macrocells that drive the interconnect, and those
     * that drive it inverted for a wired AND */
    unsigned char to_uim[XC95_SLOTS] = { 0 }, uim_inv[XC95_SLOTS] = { 0 };
    for (int fb = 0; fb < d->n_fbs && xc9500; fb++)
        for (int im = 0; im < n_imux; im++) {
            int s = pl->imux_sig[fb][im];
            if (s < 0) continue;
            const XSig *sig = &net->sig[s];
            if (sig->kind == XS_WAND) {
                for (int l = 0; l < xcover_lits(&sig->wand); l++) {
                    int node = net->sig[sig->wand.lit[l] >> 1].node;
                    int mc = node >= 0 ? pl->node_slot[node] : -1;
                    if (mc < 0) continue;
                    to_uim[mc] = 1;
                    uim_inv[mc] = (unsigned char)(sig->wand.lit[l] & 1);
                }
                continue;
            }
            if (sig->kind != XS_NODE) continue;
            int mc = pl->node_slot[sig->node];
            if (mc >= 0 && (net->node[sig->node].gated || local_feedback(d, fb, im, mc) < 0)) to_uim[mc] = 1;
        }

    for (int fb = 0; fb < d->n_fbs && f.ok; fb++) {
        Xc95FbCfg *b = &cfg->fb[fb];
        int used = 0, exports = 0;
        uint64_t flip = 0;      /* inputs that read a macrocell inverted on the interconnect */
        for (int s = 0; s < net->n_sig; s++) im_of[s] = -1;
        for (int im = 0; im < n_imux; im++) {
            int s = pl->imux_sig[fb][im];
            long bits;
            if (s < 0) {
                bits = xc95_imux_choice(d, im, XC95_SRC_NONE, 0);
            } else if (net->sig[s].kind == XS_WAND) {
                /* the wired AND of its macrocells */
                const XSig *sig = &net->sig[s];
                bits = xc9500 ? xc95_imux_choice(d, im, XC95_SRC_UIM, 0) : -1;
                for (int src = 0; src < d->n_fbs; src++) b->uim[im][src] = 0;
                for (int l = 0; l < xcover_lits(&sig->wand); l++) {
                    int node = net->sig[sig->wand.lit[l] >> 1].node;
                    int mc = node >= 0 ? pl->node_slot[node] : -1;
                    if (mc < 0) bits = -1;
                    else b->uim[im][mc / XC95_MCS] |= 1u << (mc % XC95_MCS);
                }
                im_of[s] = im;
            } else {
                const XSig *sig = &net->sig[s];
                int kind = sig->kind == XS_NODE ? XC95_SRC_MC : XC95_SRC_IOB;
                int mc = sig->kind == XS_PAD_IN ? pl->sig_slot[s] : pl->node_slot[sig->node];
                if (xc9500 && kind == XC95_SRC_MC) {
                    /* a gated node only through the interconnect, where
                     * its output enable acts */
                    bits = net->node[sig->node].gated ? -1 : local_feedback(d, fb, im, mc);
                    if (bits < 0 && mc >= 0) {
                        /* the wired AND of the interconnect with this macrocell alone */
                        bits = xc95_imux_choice(d, im, XC95_SRC_UIM, 0);
                        for (int src = 0; src < d->n_fbs; src++) b->uim[im][src] = 0;
                        b->uim[im][mc / XC95_MCS] = 1u << (mc % XC95_MCS);
                        if (uim_inv[mc]) flip |= 1ull << im;
                    }
                } else {
                    bits = xc95_imux_choice(d, im, kind, mc);
                    if (kind == XC95_SRC_IOB && d->n_ibuf && mc >= 0) cfg->ibuf[mc] = 3;
                }
                im_of[s] = im;
            }
            if (bits < 0) {
                snprintf(err, err_size, "FB%d input %d cannot select its source", fb + 1, im);
                f.ok = 0;
                break;
            }
            b->imux[im] = (uint16_t)bits;
        }
        for (int j = 0; j < XC95_MCS && f.ok; j++) {
            const XSlot *s = &pl->slot[fb * XC95_MCS + j];
            Xc95McCfg *m = &b->mc[j];
            if (xc9500) {
                /* the pad and the interconnect off unless used */
                mc_value(&f, m, XC95_MF_IOB_OE, XC95_V_GND);
                int k = fb * XC95_MCS + j, gated = s->node >= 0 && net->node[s->node].gated;
                mc_value(&f, m, XC95_MF_UIM_OE, !to_uim[k] ? XC95_V_GND : gated ? XC95_V_OE_MUX : XC95_V_VCC);
                mc_flag(&f, m, XC95_MF_UIM_INV, to_uim[k] && uim_inv[k]);
                mc_value(&f, m, XC95_MF_OUT, XC95_V_COMB);
            }
            int any = s->node >= 0;
            for (int t = 0; t < XC95_PTS; t++) any |= s->use[t] != XT_NONE;
            any |= s->chained;
            if (!any) continue;
            used = 1;
            for (int t = 0; t < XC95_PTS; t++) {
                static const int values[] = { XC95_V_NONE, XC95_V_SUM, XC95_V_EXPORT, XC95_V_SPECIAL };
                mc_value(&f, m, XC95_MF_PT_ALLOC0 + t, values[s->use[t]]);
                if (s->use[t] == XT_NONE) continue;
                mc_flag(&f, m, XC95_MF_PT_HP0 + t, 1);
                exports |= s->use[t] == XT_EXPORT;
                const XNode *x = &net->node[s->term_node[t]];
                if (s->use[t] == XT_SPECIAL) {
                    const XCover *c = s->term_cube[t] < 0 ? &x->xor_pt : &x->c[s->term_cube[t]].pt;
                    put_cube(&m->pt[t], c, 0, im_of, flip, &f);
                } else {
                    put_cube(&m->pt[t], &x->sum, s->term_cube[t], im_of, flip, &f);
                }
            }
            mc_value(&f, m, XC95_MF_IMPORT_UP, s->up_sum ? XC95_V_SUM : XC95_V_EXPORT);
            mc_value(&f, m, XC95_MF_IMPORT_DOWN, s->down_sum ? XC95_V_SUM : XC95_V_EXPORT);
            mc_value(&f, m, XC95_MF_EXPORT_DIR, s->dir_down ? XC95_V_DOWN : XC95_V_UP);
            mc_value(&f, m, XC95_MF_REG, XC95_V_DFF);
            if (s->node < 0) {
                /* a macrocell that only lends its terms: output off */
                mc_value(&f, m, XC95_MF_OUT, XC95_V_FF);
                mc_value(&f, m, XC95_MF_OE, XC95_V_PT);
                mc_value(&f, m, XC95_MF_SLEW, XC95_V_SLOW);
                continue;
            }
            const XNode *n = &net->node[s->node];
            mc_flag(&f, m, XC95_MF_SUM_HP, 1);
            mc_flag(&f, m, XC95_MF_INV, n->inv);
            if (n->reg) {
                mc_value(&f, m, XC95_MF_REG, n->reg == 2 ? XC95_V_TFF : XC95_V_DFF);
                mc_value(&f, m, XC95_MF_OUT, XC95_V_FF);
                mc_flag(&f, m, XC95_MF_INIT, n->init);
                const XCtl *c = &n->c[XC_CLK];
                if (c->kind == XCT_GLOBAL && xc9500) {
                    int k = global_mux(pl->fclk_gck, pl->fclk_inv, 3, pl->gck_sig, c->sig, c->inv);
                    mc_value(&f, m, XC95_MF_CLK, k == 0 ? XC95_V_FCLK0 : k == 1 ? XC95_V_FCLK1 :
                             k == 2 ? XC95_V_FCLK2 : -1);
                } else if (c->kind == XCT_GLOBAL) {
                    int k = global_index(pl->gck_sig, 3, c->sig);
                    mc_value(&f, m, XC95_MF_CLK, k == 0 ? XC95_V_FCLK0 : k == 1 ? XC95_V_FCLK1 :
                             k == 2 ? XC95_V_FCLK2 : -1);
                } else {
                    mc_value(&f, m, XC95_MF_CLK, XC95_V_PT);
                }
                mc_flag(&f, m, XC95_MF_CLK_INV, c->inv);
                mc_value_if(&f, m, XC95_MF_CE, n->c[XC_CE].kind != XCT_PT ? XC95_V_NONE :
                            s->ce_pt3 ? XC95_V_PT3 : XC95_V_PT2);
                mc_value(&f, m, XC95_MF_RST, n->c[XC_AR].kind == XCT_GLOBAL ? XC95_V_FSR : XC95_V_PT);
                mc_value(&f, m, XC95_MF_SET, n->c[XC_AP].kind == XCT_GLOBAL ? XC95_V_FSR : XC95_V_PT);
            } else {
                mc_value(&f, m, XC95_MF_OUT, XC95_V_COMB);
            }
            const XCtl *oe = &n->c[XC_OE];
            if (xc9500 && n->pad) {
                /* the enable of the pad: on, or the one the macrocell selects */
                int k = oe->kind != XCT_GLOBAL ? -1 :
                        global_mux(pl->foe_goe, pl->foe_inv, 4, pl->gts_sig, oe->sig, oe->inv);
                mc_value(&f, m, XC95_MF_OE, oe->kind != XCT_GLOBAL ? XC95_V_PT : k == 0 ? XC95_V_FOE0 :
                         k == 1 ? XC95_V_FOE1 : k == 2 ? XC95_V_FOE2 : k == 3 ? XC95_V_FOE3 : -1);
                mc_value(&f, m, XC95_MF_IOB_OE, oe->kind == XCT_NONE ? XC95_V_VCC : XC95_V_OE_MUX);
            } else if (xc9500) {
                mc_value(&f, m, XC95_MF_OE, XC95_V_PT);
            } else if (!n->pad) {
                mc_value(&f, m, XC95_MF_OE, XC95_V_PT);
            } else if (oe->kind == XCT_GLOBAL) {
                int k = global_index(pl->gts_sig, 4, oe->sig);
                mc_value(&f, m, XC95_MF_OE, k == 0 ? XC95_V_FOE0 : k == 1 ? XC95_V_FOE1 :
                         k == 2 ? XC95_V_FOE2 : k == 3 ? XC95_V_FOE3 : -1);
                mc_flag(&f, m, XC95_MF_OE_INV, oe->inv);
            } else if (oe->kind == XCT_PT) {
                mc_value(&f, m, XC95_MF_OE, XC95_V_PT);
                mc_flag(&f, m, XC95_MF_OE_INV, oe->inv);
            } else {
                /* always on: the unused term 1 reads 0, inverted */
                mc_value(&f, m, XC95_MF_OE, XC95_V_PT);
                mc_flag(&f, m, XC95_MF_OE_INV, 1);
            }
            mc_value(&f, m, XC95_MF_SLEW, n->pad ? XC95_V_FAST : XC95_V_SLOW);
        }
        if (used) b->field[XC95_BF_ENABLE] = 1;
        if (exports) b->field[XC95_BF_EXPORT_ENABLE] = 1;
        b->field[XC95_BF_PULLUP_DISABLE] = 1;
    }
    free(im_of);
    if (!f.ok) return 0;

    if (xc9500) {
        for (int j = 0; j < 3; j++) {
            if (pl->fclk_gck[j] < 0) continue;
            set_value(&f, &cfg->global[XC95_GF_FCLK0_MUX + j], xc95_global_field(d, XC95_GF_FCLK0_MUX + j),
                      XC95_V_GCLK0 + pl->fclk_gck[j], "fclk");
            cfg->global[XC95_GF_FCLK0_INV + j] = (uint32_t)pl->fclk_inv[j];
        }
        for (int j = 0; j < d->n_goe; j++) {
            if (pl->foe_goe[j] < 0) continue;
            set_value(&f, &cfg->global[XC95_GF_FOE0_MUX + j], xc95_global_field(d, XC95_GF_FOE0_MUX + j),
                      XC95_V_GOE0 + pl->foe_goe[j], "foe");
            cfg->global[XC95_GF_FOE0_INV + j] = (uint32_t)pl->foe_inv[j];
        }
    } else {
        for (int k = 0; k < 3; k++) cfg->global[XC95_GF_FCLK0 + k] = pl->gck_sig[k] >= 0;
        for (int k = 0; k < 4 && k < d->n_goe; k++) cfg->global[XC95_GF_FOE0 + k] = pl->gts_sig[k] >= 0;
    }
    if (pl->gsr_sig >= 0 && xc95_global_field(d, XC95_GF_FSR_INV)->n_bits)
        cfg->global[XC95_GF_FSR_INV] = (uint32_t)pl->gsr_inv;
    if (xc95_global_field(d, XC95_GF_TERM)->n_bits)
        set_value(&f, &cfg->global[XC95_GF_TERM], xc95_global_field(d, XC95_GF_TERM), XC95_V_KEEPER,
                  "term");
    /* the user code: the first four characters of the design's name */
    const char *base = strrchr(design, '/');
    base = base ? base + 1 : design;
    uint32_t code = 0;
    int end = 0;
    for (int i = 0; i < 4; i++) {
        unsigned char ch = 0;
        if (!end && base[i] && base[i] != '.') ch = (unsigned char)base[i];
        else end = 1;
        code = code << 8 | ch;
    }
    if (xc95_global_field(d, XC95_GF_USERCODE)->n_bits) cfg->global[XC95_GF_USERCODE] = code;
    return f.ok;
}

/* ---- the report ---- */

static const char *slot_name(char *buf, size_t size, int slot)
{
    xc95_mc_name(buf, size, slot);
    return buf;
}

void xc95_place_report(FILE *fp, const XNet *net, const XMapStats *st, const XPlace *pl,
                       const char *design)
{
    const Xc95Device *d = pl->device;
    char name[16];
    int part_len = (int)strlen(pl->part);
    fprintf(fp, "xc95fit fit report\n\n");
    fprintf(fp, "Design:  %s\n", design);
    fprintf(fp, "Device:  %.*s\n", part_len, pl->part);
    if (pl->spread > 0) fprintf(fp, "Placement: spread over the function blocks\n");
    else if (pl->spread < 0) fprintf(fp, "Placement: packed; the design does not fit spread\n");
    fprintf(fp, "\n");

    int total_mc = 0, total_pt = 0, total_in = 0, total_pins = 0;
    int pins_in = 0, pins_out = 0;
    for (int j = 0; j < pl->n_slots; j++) total_mc += pl->slot[j].node >= 0;
    for (int s = 0; s < net->n_sig; s++) pins_in += net->sig[s].kind == XS_PAD_IN && pl->sig_slot[s] >= 0;
    for (int i = 0; i < net->n_node; i++) pins_out += !net->node[i].dead && net->node[i].pad;
    total_pins = pins_in + pins_out;

    fprintf(fp, "Resources by function block\n\n");
    fprintf(fp, "  Block  Macrocells  Product terms  Inputs  Pins\n");
    for (int fb = 0; fb < d->n_fbs; fb++) {
        int mcs = 0, pts = 0, ins = 0, pins = 0;
        for (int j = 0; j < XC95_MCS; j++) {
            const XSlot *s = &pl->slot[fb * XC95_MCS + j];
            mcs += s->node >= 0;
            for (int t = 0; t < XC95_PTS; t++) pts += s->use[t] != XT_NONE;
            pins += s->pad_sig >= 0;
        }
        for (int im = 0; im < d->family->n_imux; im++) ins += pl->imux_sig[fb][im] >= 0;
        total_pt += pts;
        total_in += ins;
        fprintf(fp, "  FB%-4d %4d/%-2d      %4d/%-3d       %3d/%-3d %3d\n", fb + 1, mcs, XC95_MCS,
                pts, XC95_MCS * XC95_PTS, ins, d->family->n_imux, pins);
    }
    fprintf(fp, "  Total  %4d/%-3d     %4d/%-4d      %4d     %3d\n\n", total_mc,
            pl->n_slots, total_pt, pl->n_slots * XC95_PTS, total_in, total_pins);
    fprintf(fp, "Logic: %d macrocells, %d registers, %d product terms (%d in sums, %d XOR, "
            "%d control)\n", st->macrocells, st->registers, st->pterms, st->sum_terms,
            st->xor_terms, st->control_terms);
    if (pl->split)
        fprintf(fp, "Pins split from their logic (too many inputs for their block): %d\n", pl->split);
    if (pl->demoted)
        fprintf(fp, "Global nets given as product terms: %d\n", pl->demoted);
    if (st->wired)
        fprintf(fp, "Wired ANDs on the interconnect: %d, in place of %d macrocell%s and %d product term%s\n",
                st->wired, st->wired_mcs, st->wired_mcs == 1 ? "" : "s", st->wired_pts,
                st->wired_pts == 1 ? "" : "s");
    if (st->gated)
        fprintf(fp, "Nodes whose output enable gates the interconnect: %d\n", st->gated);
    if (st->wired_reads)
        fprintf(fp, "Wired ANDs read in place of macrocell outputs (too many inputs for the blocks): %d\n",
                st->wired_reads);
    fprintf(fp, "\nGlobal nets\n\n");
    for (int k = 0; k < 3; k++)
        if (pl->gck_sig[k] >= 0)
            fprintf(fp, "  GCK%d  %s\n", k + 1, net->sig[pl->gck_sig[k]].name);
    if (pl->gsr_sig >= 0)
        fprintf(fp, "  GSR   %s%s\n", pl->gsr_inv ? "!" : "", net->sig[pl->gsr_sig].name);
    for (int k = 0; k < 4; k++)
        if (pl->gts_sig[k] >= 0)
            fprintf(fp, "  GTS%d  %s\n", k + 1, net->sig[pl->gts_sig[k]].name);
    if (d->family->id == XC95_FAMILY_XC9500) {
        /* the block clocks and output enables, with their polarity */
        for (int j = 0; j < 3; j++)
            if (pl->fclk_gck[j] >= 0)
                fprintf(fp, "  FCLK%d %s%s (GCK%d)\n", j, pl->fclk_inv[j] ? "!" : "",
                        net->sig[pl->gck_sig[pl->fclk_gck[j]]].name, pl->fclk_gck[j] + 1);
        for (int j = 0; j < 4; j++)
            if (pl->foe_goe[j] >= 0)
                fprintf(fp, "  FOE%d  %s%s (GTS%d)\n", j, pl->foe_inv[j] ? "!" : "",
                        net->sig[pl->gts_sig[pl->foe_goe[j]]].name, pl->foe_goe[j] + 1);
    }

    if (st->wired || st->gated || st->wired_reads) {
        /* XC9500: what the interconnect carries besides single outputs */
        fprintf(fp, "\nInterconnect\n\n");
        for (int fb = 0; fb < d->n_fbs; fb++)
            for (int im = 0; im < d->family->n_imux; im++) {
                int s = pl->imux_sig[fb][im];
                if (s < 0 || net->sig[s].kind != XS_WAND) continue;
                const XSig *sig = &net->sig[s];
                fprintf(fp, "  FB%d input %-3d wired AND %s =", fb + 1, im, sig->name);
                for (int l = 0; l < xcover_lits(&sig->wand); l++) {
                    int node = net->sig[sig->wand.lit[l] >> 1].node;
                    int slot = node >= 0 ? pl->node_slot[node] : -1;
                    fprintf(fp, "%s %s%s", l ? " &" : "", sig->wand.lit[l] & 1 ? "!" : "",
                            net->sig[sig->wand.lit[l] >> 1].name);
                    if (slot >= 0) fprintf(fp, " (%s)", slot_name(name, sizeof(name), slot));
                }
                fputc('\n', fp);
            }
        for (int i = 0; i < net->n_node; i++) {
            const XNode *n = &net->node[i];
            if (n->dead || !n->gated || pl->node_slot[i] < 0) continue;
            fprintf(fp, "  %-10s drives %s while its output enable is on\n",
                    slot_name(name, sizeof(name), pl->node_slot[i]), net->sig[n->sig].name);
        }
    }

    fprintf(fp, "\nPins\n\n  Pin   Macrocell  Use     Signal\n");
    for (int pin = 1; pin <= pl->package->n_pins; pin++) {
        const Xc95Pin *q = &pl->package->pins[pin - 1];
        if (q->kind != XC95_PAD_IOB || q->mc < 0) continue;
        const XSlot *s = &pl->slot[q->mc];
        if (s->pad_sig < 0) continue;
        const XSig *sig = &net->sig[s->pad_sig];
        const char *use = sig->kind == XS_PAD_IN ? "input" : "output";
        if (sig->kind == XS_NODE && sig->node >= 0 && net->node[sig->node].c[XC_OE].kind != XCT_NONE)
            use = "3-state";
        fprintf(fp, "  %-5s %-10s %-7s %s\n", q->name, slot_name(name, sizeof(name), q->mc), use,
                sig->name);
    }
    fprintf(fp, "\nMacrocells\n\n  Macrocell  Kind  Terms  Signal\n");
    for (int j = 0; j < pl->n_slots; j++) {
        const XSlot *s = &pl->slot[j];
        int terms = 0;
        for (int t = 0; t < XC95_PTS; t++) terms += s->use[t] != XT_NONE;
        if (s->node < 0 && !terms) continue;
        if (s->node < 0) {
            fprintf(fp, "  %-10s lends %d terms\n", slot_name(name, sizeof(name), j), terms);
            continue;
        }
        const XNode *n = &net->node[s->node];
        fprintf(fp, "  %-10s %-5s %5d  %s%s\n", slot_name(name, sizeof(name), j),
                n->reg == 0 ? "comb" : n->reg == 1 ? "D" : "T", n->sum.n + n->has_xor,
                net->sig[n->sig].name, n->pad ? "" : " (buried)");
    }
}
