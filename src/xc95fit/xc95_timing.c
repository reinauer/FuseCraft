/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_timing.c - path delays of an XC9500XL or XC9500 configuration;
 * see xc95_timing.h.
 *
 * Arrival times are kept per source: every pad that a block input or a
 * global net reads, and every register output. A path starts at a pad
 * (time 0 at the pin) or at a register output (time 0 at the register's
 * output; the clock path and the clock-to-output delay are added where
 * the path is reported). It goes through block inputs, product terms,
 * export chains and combinational macrocells, and ends at an output pin,
 * a register's data, clock enable, clock or set/reset input, or an
 * output enable. Combinational loops (latches built from logic) are cut
 * where the evaluation meets a macrocell it is still evaluating.
 */
#include "xc95_timing.h"

#include <stdlib.h>
#include <string.h>

static void *xalloc(size_t n)
{
    void *p = calloc(1, n ? n : 1);
    if (!p) {
        fprintf(stderr, "xc95fit: out of memory\n");
        exit(2);
    }
    return p;
}

static int field_value(const Xc95Field *f, uint32_t raw)
{
    if (!f->n_bits) return -1;
    for (int i = 0; i < f->n_choices; i++)
        if (f->choices[i].bits == raw) return f->choices[i].value;
    return -1;
}

static int pt_live(const XTMc *m, int k)
{
    return m->alloc[k] != XC95_V_NONE && !(m->pos[k] & m->neg[k]);
}

static int pt_has_inputs(const XTMc *m, int k)
{
    return pt_live(m, k) && (m->pos[k] | m->neg[k]);
}

int xc95_timing_term(const XTiming *t, int m, int pt, int hops)
{
    const int *ps = t->sp->ps;
    int d = t->mc[m].hp[pt] ? ps[XC95_T_IMUX_D_HP] : ps[XC95_T_IMUX_D_LP];
    if (hops > 0) d += ps[XC95_T_EXP_D] + (hops - 1) * ps[XC95_T_EXP_EXP];
    return d;
}

int xc95_timing_sr_term(const XTiming *t, int m, int pt)
{
    return t->xc9500 ? xc95_timing_term(t, m, pt, 0) : t->sp->ps[XC95_T_IMUX_PT_SR];
}

/* ---- the model ---- */

static void imports(XTiming *t, int fb, const int *up, const int *down, const int *dir, int enable)
{
    for (int j = 0; j < XC95_MCS; j++) {
        XTMc *c = &t->mc[fb * XC95_MCS + j];
        for (int side = 0; side < 2; side++) {
            if ((side ? down[j] : up[j]) != XC95_V_SUM) continue;
            int queue[XC95_MCS], hop[XC95_MCS], head = 0, tail = 0;
            unsigned char seen[XC95_MCS] = { 0 };
            int first = side ? (j + 1) % XC95_MCS : (j + XC95_MCS - 1) % XC95_MCS;
            queue[tail] = first;
            hop[tail++] = 1;
            seen[first] = 1;
            while (head < tail) {
                int k = queue[head], h = hop[head++];
                const XTMc *m = &t->mc[fb * XC95_MCS + k];
                for (int p = 0; p < XC95_PTS; p++)
                    if (m->alloc[p] == XC95_V_EXPORT && pt_live(m, p) && c->n_imp < XC95_MCS * XC95_PTS)
                        c->imp[c->n_imp++] = (XTImport){ (short)(fb * XC95_MCS + k), (signed char)p,
                                                         (signed char)h };
                int below = (k + XC95_MCS - 1) % XC95_MCS, above = (k + 1) % XC95_MCS;
                if (up[k] == XC95_V_EXPORT && dir[below] == XC95_V_UP && (enable || below != 0) &&
                    !seen[below]) {
                    seen[below] = 1;
                    queue[tail] = below;
                    hop[tail++] = h + 1;
                }
                if (down[k] == XC95_V_EXPORT && dir[above] == XC95_V_DOWN && !seen[above]) {
                    seen[above] = 1;
                    queue[tail] = above;
                    hop[tail++] = h + 1;
                }
            }
        }
    }
}

int xc95_timing_build(XTiming *t, const Xc95Config *cfg, int grade, char *err, size_t err_size)
{
    const Xc95Device *d = cfg->device;
    memset(t, 0, sizeof(*t));
    t->d = d;
    t->pkg = cfg->package;
    t->sp = xc95_speed(d, grade);
    if (!t->sp) {
        snprintf(err, err_size, "%s has no speed grade -%d", d->name, grade);
        return 0;
    }
    t->n_slots = d->n_fbs * XC95_MCS;
    t->n_src = 2 * t->n_slots;
    if (t->pkg)
        for (int p = 1; p <= t->pkg->n_pins; p++)
            if (t->pkg->pins[p - 1].kind == XC95_PAD_IOB && t->pkg->pins[p - 1].mc >= 0)
                t->pin_of_mc[t->pkg->pins[p - 1].mc] = p;
    const uint32_t *g = cfg->global;
    t->keeper = field_value(xc95_global_field(d, XC95_GF_TERM), g[XC95_GF_TERM]) == XC95_V_KEEPER;
    t->xc9500 = d->family->id == XC95_FAMILY_XC9500;
    for (int k = 0; k < 3; k++) {
        int pin = t->pkg ? t->pkg->gclk[k] : 0;
        if (t->xc9500) {
            /* the multiplexer of the global clock selects its pin */
            int v = field_value(xc95_global_field(d, XC95_GF_FCLK0_MUX + k), g[XC95_GF_FCLK0_MUX + k]);
            pin = t->pkg && v >= XC95_V_GCLK0 && v <= XC95_V_GCLK2 ? t->pkg->gclk[v - XC95_V_GCLK0] : 0;
            t->fclk_inv[k] = g[XC95_GF_FCLK0_INV + k] != 0;
            t->fclk[k] = pin ? t->pkg->pins[pin - 1].mc : -1;
        } else {
            t->fclk[k] = g[XC95_GF_FCLK0 + k] && pin ? t->pkg->pins[pin - 1].mc : -1;
        }
    }
    for (int k = 0; k < 4; k++) {
        int pin = t->pkg && k < d->n_goe ? t->pkg->goe[k] : 0;
        if (t->xc9500) {
            int v = k < d->n_goe ? field_value(xc95_global_field(d, XC95_GF_FOE0_MUX + k), g[XC95_GF_FOE0_MUX + k])
                                 : -1;
            pin = t->pkg && v >= XC95_V_GOE0 && v <= XC95_V_GOE3 ? t->pkg->goe[v - XC95_V_GOE0] : 0;
            t->foe_inv[k] = k < d->n_goe && g[XC95_GF_FOE0_INV + k] != 0;
            t->foe[k] = pin ? t->pkg->pins[pin - 1].mc : -1;
        } else {
            t->foe[k] = k < d->n_goe && g[XC95_GF_FOE0 + k] && pin ? t->pkg->pins[pin - 1].mc : -1;
        }
    }
    t->fsr = t->pkg && t->pkg->gsr ? t->pkg->pins[t->pkg->gsr - 1].mc : -1;
    t->fsr_inv = xc95_global_field(d, XC95_GF_FSR_INV)->n_bits ? (int)g[XC95_GF_FSR_INV] : 0;

    for (int fb = 0; fb < d->n_fbs; fb++) {
        const Xc95FbCfg *b = &cfg->fb[fb];
        if (t->xc9500) memcpy(t->uim[fb], b->uim, sizeof(t->uim[fb]));
        for (int im = 0; im < d->family->n_imux; im++) {
            const Xc95Imux *x = &d->imux[im];
            t->src_kind[fb][im] = -1;
            t->src_mc[fb][im] = -1;
            for (int c = 0; c < x->n_choices; c++)
                if (x->choices[c].bits == b->imux[im]) {
                    t->src_kind[fb][im] = (signed char)x->choices[c].kind;
                    t->src_mc[fb][im] = (short)x->choices[c].mc;
                    if (x->choices[c].kind == XC95_SRC_FBK)  /* a macrocell of this block */
                        t->src_mc[fb][im] = (short)(fb * XC95_MCS + x->choices[c].mc);
                }
        }
        int enabled = b->field[XC95_BF_ENABLE] != 0;
        int up[XC95_MCS], down[XC95_MCS], dir[XC95_MCS];
        for (int j = 0; j < XC95_MCS; j++) {
            const Xc95McCfg *mc = &b->mc[j];
            XTMc *m = &t->mc[fb * XC95_MCS + j];
#define V(id) field_value(xc95_mc_field(d, id), mc->field[id])
#define F(id) (xc95_mc_field(d, id)->n_bits ? mc->field[id] != 0 : 0)
            int any = 0;
            for (int id = 0; id < XC95_MF_COUNT; id++) any |= mc->field[id] != 0;
            for (int k = 0; k < XC95_PTS; k++) any |= (mc->pt[k].pos | mc->pt[k].neg) != 0;
            m->used = enabled && any;
            for (int k = 0; k < XC95_PTS; k++) {
                m->alloc[k] = enabled ? V(XC95_MF_PT_ALLOC0 + k) : XC95_V_NONE;
                if (m->alloc[k] < 0) m->alloc[k] = XC95_V_NONE;
                m->hp[k] = F(XC95_MF_PT_HP0 + k);
                m->pos[k] = mc->pt[k].pos;
                m->neg[k] = mc->pt[k].neg;
            }
            up[j] = V(XC95_MF_IMPORT_UP);
            down[j] = V(XC95_MF_IMPORT_DOWN);
            dir[j] = V(XC95_MF_EXPORT_DIR);
            if (!m->used) continue;
            m->comb = V(XC95_MF_OUT) == XC95_V_COMB;
            m->tff = V(XC95_MF_REG) == XC95_V_TFF;
            m->init = F(XC95_MF_INIT);
            m->inv = F(XC95_MF_INV);
            m->slow = V(XC95_MF_SLEW) == XC95_V_SLOW;
            m->gnd = F(XC95_MF_GND);
            m->xor_pt = m->alloc[4] == XC95_V_SPECIAL;
            int clk = V(XC95_MF_CLK);
            m->clk_inv = F(XC95_MF_CLK_INV);
            if (clk == XC95_V_PT) {
                m->clk = m->alloc[0] == XC95_V_SPECIAL ? XTC_PT : XTC_NONE;
            } else if (clk >= XC95_V_FCLK0 && clk <= XC95_V_FCLK2) {
                m->clk_k = clk - XC95_V_FCLK0;
                m->clk = t->fclk[m->clk_k] >= 0 ? XTC_GLOBAL : XTC_NONE;
            }
            int ce = V(XC95_MF_CE);
            if (ce == XC95_V_PT2 && m->alloc[2] == XC95_V_SPECIAL) m->ce_pt = 2;
            if (ce == XC95_V_PT3 && m->alloc[3] == XC95_V_SPECIAL) m->ce_pt = 3;
            int rst = V(XC95_MF_RST), set = V(XC95_MF_SET);
            m->rst = rst == XC95_V_FSR ? (t->fsr >= 0 ? XTC_GLOBAL : XTC_NONE) :
                     rst == XC95_V_PT && ce != XC95_V_PT2 && pt_has_inputs(m, 2) &&
                     m->alloc[2] == XC95_V_SPECIAL ? XTC_PT : XTC_NONE;
            m->set = set == XC95_V_FSR ? (t->fsr >= 0 ? XTC_GLOBAL : XTC_NONE) :
                     set == XC95_V_PT && ce != XC95_V_PT3 && pt_has_inputs(m, 3) &&
                     m->alloc[3] == XC95_V_SPECIAL ? XTC_PT : XTC_NONE;
            int oe = V(XC95_MF_OE), on;
            m->oe_inv = F(XC95_MF_OE_INV);
            if (oe == XC95_V_PT) {
                if (m->alloc[1] == XC95_V_SPECIAL && pt_has_inputs(m, 1)) {
                    m->oe = XTC_PT;
                    on = 1;
                } else {
                    /* a constant: an empty special term reads 1, an
                     * unused one 0 */
                    m->oe = XTC_NONE;
                    on = (m->alloc[1] == XC95_V_SPECIAL && pt_live(m, 1)) ^ m->oe_inv;
                }
            } else if (oe >= XC95_V_FOE0 && oe <= XC95_V_FOE3 && t->foe[oe - XC95_V_FOE0] >= 0) {
                m->oe = XTC_GLOBAL;
                m->oe_k = oe - XC95_V_FOE0;
                on = 1;
            } else {
                m->oe = XTC_NONE;
                on = m->oe_inv;
            }
            if (t->xc9500) {
                /* the enables of the pad and of the interconnect output:
                 * off, on, or the output enable above */
                int pad = V(XC95_MF_IOB_OE), drive = V(XC95_MF_UIM_OE);
                m->oe_mux = m->oe;
                m->oe_mux_k = m->oe_k;
                int mux_on = on;
                if (pad == XC95_V_GND || pad == XC95_V_VCC) {
                    m->oe = XTC_NONE;
                    on = pad == XC95_V_VCC;
                }
                m->uim_oe = drive == XC95_V_VCC ? XTC_GLOBAL :
                            drive != XC95_V_OE_MUX ? XTC_NONE :
                            m->oe_mux != XTC_NONE ? XTC_PT : mux_on ? XTC_GLOBAL : XTC_NONE;
                m->uim_inv = F(XC95_MF_UIM_INV);
            }
            m->pin = on ? t->pin_of_mc[fb * XC95_MCS + j] : 0;
#undef V
#undef F
        }
        imports(t, fb, up, down, dir, b->field[XC95_BF_EXPORT_ENABLE] != 0);
    }
    size_t cells = (size_t)t->n_slots * (size_t)t->n_src;
    t->d_max = xalloc(cells * sizeof(int));
    t->d_min = xalloc(cells * sizeof(int));
    t->c_max = xalloc(cells * sizeof(int));
    t->c_min = xalloc(cells * sizeof(int));
    t->state = xalloc((size_t)t->n_slots);
    return 1;
}

void xc95_timing_free(XTiming *t)
{
    free(t->d_max);
    free(t->d_min);
    free(t->c_max);
    free(t->c_min);
    free(t->state);
    t->d_max = t->d_min = t->c_max = t->c_min = NULL;
    t->state = NULL;
}

/* ---- arrivals ---- */

static void merge(int *mx, int *mn, int s, int v)
{
    if (mx[s] < 0 || v > mx[s]) mx[s] = v;
    if (mn[s] < 0 || v < mn[s]) mn[s] = v;
}

static void evaluate(XTiming *t, int m);
static void mc_into(XTiming *t, int src, int add, int *mx, int *mn);
static void term_into(XTiming *t, int m, int k, int add, int *mx, int *mn);

/* Arrivals at block input im of block fb, plus add, merged into mx/mn
 * (per source). */
static void imux_into(XTiming *t, int fb, int im, int add, int *mx, int *mn)
{
    const int *ps = t->sp->ps;
    int src = t->src_mc[fb][im], kind = t->src_kind[fb][im];
    if (kind == XC95_SRC_UIM) {
        /* the wired AND: every macrocell that drives it, the data and,
         * for one that drives it only while its output is enabled, the
         * enable, which reaches the interconnect as it reaches a pin */
        for (int b = 0; b < t->d->n_fbs; b++)
            for (int j = 0; j < XC95_MCS; j++) {
                int m = b * XC95_MCS + j;
                const XTMc *c = &t->mc[m];
                if (!(t->uim[fb][im][b] >> j & 1) || c->uim_oe == XTC_NONE) continue;
                mc_into(t, m, ps[XC95_T_UIM_IMUX] + add, mx, mn);
                if (c->uim_oe != XTC_PT || !c->used) continue;
                if (c->oe_mux == XTC_PT)
                    term_into(t, m, 1, ps[XC95_T_IMUX_PT_OE] + ps[XC95_T_UIM_IMUX] + add, mx, mn);
                else if (c->oe_mux == XTC_GLOBAL && t->foe[c->oe_mux_k] >= 0)
                    merge(mx, mn, t->foe[c->oe_mux_k], ps[XC95_T_IBUF_FOE] + ps[XC95_T_UIM_IMUX] + add);
            }
        return;
    }
    if (src < 0) return;
    if (kind == XC95_SRC_IOB) {
        merge(mx, mn, src, ps[XC95_T_IBUF_IMUX] + add);
        return;
    }
    if (kind == XC95_SRC_FBK) mc_into(t, src, ps[XC95_T_FBK_IMUX] + add, mx, mn);
    else if (kind == XC95_SRC_MC) mc_into(t, src, ps[XC95_T_UIM_IMUX] + add, mx, mn);
}

/* Arrivals at the output of macrocell src, plus add, merged into mx/mn. */
static void mc_into(XTiming *t, int src, int add, int *mx, int *mn)
{
    if (!t->mc[src].used) return;
    if (!t->mc[src].comb) {
        merge(mx, mn, t->n_slots + src, add);
        return;
    }
    evaluate(t, src);
    const int *cx = t->c_max + (size_t)src * t->n_src, *cn = t->c_min + (size_t)src * t->n_src;
    for (int s = 0; s < t->n_src; s++)
        if (cx[s] >= 0) {
            merge(mx, mn, s, cx[s] + add);
            merge(mx, mn, s, cn[s] + add);
        }
}

/* Arrivals at the output of term k of macrocell m, plus add. */
static void term_into(XTiming *t, int m, int k, int add, int *mx, int *mn)
{
    const XTMc *c = &t->mc[m];
    uint64_t in = c->pos[k] | c->neg[k];
    int fb = m / XC95_MCS;
    for (int im = 0; im < t->d->family->n_imux; im++)
        if (in >> im & 1) imux_into(t, fb, im, add, mx, mn);
}

static void evaluate(XTiming *t, int m)
{
    if (t->state[m]) return;        /* done, or a loop: cut */
    t->state[m] = 1;
    int *dx = t->d_max + (size_t)m * t->n_src, *dn = t->d_min + (size_t)m * t->n_src;
    int *cx = t->c_max + (size_t)m * t->n_src, *cn = t->c_min + (size_t)m * t->n_src;
    for (int s = 0; s < t->n_src; s++) dx[s] = dn[s] = cx[s] = cn[s] = -1;
    const XTMc *c = &t->mc[m];
    if (c->used) {
        for (int k = 0; k < XC95_PTS; k++)
            if ((c->alloc[k] == XC95_V_SUM || (k == 4 && c->xor_pt)) && pt_live(c, k))
                term_into(t, m, k, xc95_timing_term(t, m, k, 0), dx, dn);
        for (int i = 0; i < c->n_imp; i++)
            term_into(t, c->imp[i].mc, c->imp[i].pt,
                      xc95_timing_term(t, c->imp[i].mc, c->imp[i].pt, c->imp[i].hops), dx, dn);
        if (c->comb)
            for (int s = 0; s < t->n_src; s++)
                if (dx[s] >= 0) {
                    cx[s] = dx[s] + t->sp->ps[XC95_T_D_Q_COMB];
                    cn[s] = dn[s] + t->sp->ps[XC95_T_D_Q_COMB];
                }
    }
    t->state[m] = 2;
}

const char *xc95_timing_source(const XTiming *t, int s, char *buf, size_t size)
{
    if (s >= t->n_slots) {
        int m = s - t->n_slots;
        if (t->mc_name[m]) return t->mc_name[m];
        xc95_mc_name(buf, size, m);
        return buf;
    }
    if (t->pad_name[s]) return t->pad_name[s];
    if (t->pin_of_mc[s] && t->pkg) snprintf(buf, size, "%s", t->pkg->pins[t->pin_of_mc[s] - 1].name);
    else xc95_mc_name(buf, size, s);
    return buf;
}

/* ---- the report ---- */

typedef struct {
    int max, min;       /* ps, -1 none */
    int from;           /* source of max */
} Worst;

static int at_least0(int v)
{
    return v > 0 ? v : 0;
}

static void worst_add(Worst *w, int v, int vmin, int from)
{
    if (v < 0) return;
    if (w->max < 0 || v > w->max) {
        w->max = v;
        w->from = from;
    }
    if (w->min < 0 || vmin < w->min) w->min = vmin;
}

/* The clocks of the registers at their clock inputs: the latest and
 * earliest arrival from a clock pad, the pad of the latest (-1 none), and
 * whether the clock passes through another register (a term clock from a
 * register output: the arrival is that register's clock, its clock to
 * output delay and the path from its output).  Such a register also has
 * a derived clock: the latest register its clock term reads (dreg) and
 * the delays from that register's clock to its own clock input. */
typedef struct {
    int *max, *min, *src, *reg;
    int *dreg, *dmax, *dmin;
    unsigned char *state;
    unsigned char *pads;        /* [m * n + p]: pad p reaches the clock of register m */
} Clocks;

static void reg_clock(XTiming *t, Clocks *k, int m)
{
    if (k->state[m]) return;        /* done, or a loop of clocks: cut */
    k->state[m] = 1;
    k->max[m] = k->min[m] = k->src[m] = k->dreg[m] = k->dmax[m] = k->dmin[m] = -1;
    k->reg[m] = 0;
    const XTMc *c = &t->mc[m];
    if (c->used && !c->comb && c->clk != XTC_NONE) {
        int n = t->n_slots;
        int *mx = xalloc((size_t)t->n_src * sizeof(int)), *mn = xalloc((size_t)t->n_src * sizeof(int));
        for (int s = 0; s < t->n_src; s++) mx[s] = mn[s] = -1;
        if (c->clk == XTC_GLOBAL) merge(mx, mn, t->fclk[c->clk_k], t->sp->ps[XC95_T_IBUF_FCLK]);
        else term_into(t, m, 0, t->sp->ps[XC95_T_IMUX_PT_CLK], mx, mn);
        for (int s = 0; s < t->n_src; s++) {
            if (mx[s] < 0) continue;
            int hi = mx[s], lo = mn[s], src = s;
            if (s < n) k->pads[(size_t)m * n + s] = 1;
            if (s >= n) {
                int r = s - n;
                k->reg[m] = 1;
                if (k->dreg[m] < 0 || hi + t->sp->ps[XC95_T_CLK_Q] > k->dmax[m]) {
                    k->dreg[m] = r;
                    k->dmax[m] = hi + t->sp->ps[XC95_T_CLK_Q];
                }
                if (k->dmin[m] < 0 || lo + t->sp->ps[XC95_T_CLK_Q] < k->dmin[m])
                    k->dmin[m] = lo + t->sp->ps[XC95_T_CLK_Q];
                reg_clock(t, k, r);
                if (k->max[r] < 0) continue;
                for (int p = 0; p < n; p++) k->pads[(size_t)m * n + p] |= k->pads[(size_t)r * n + p];
                hi += k->max[r] + t->sp->ps[XC95_T_CLK_Q];
                lo += k->min[r] + t->sp->ps[XC95_T_CLK_Q];
                src = k->src[r];
            }
            if (k->max[m] < 0 || hi > k->max[m]) {
                k->max[m] = hi;
                k->src[m] = src;
            }
            if (k->min[m] < 0 || lo < k->min[m]) k->min[m] = lo;
        }
        free(mx);
        free(mn);
    }
    k->state[m] = 2;
}

static void control_arrival(XTiming *t, int m, int kind, int global_delay, int global_src,
                            int pt, int pt_delay, int *mx, int *mn)
{
    for (int s = 0; s < t->n_src; s++) mx[s] = mn[s] = -1;
    if (kind == XTC_GLOBAL && global_src >= 0) merge(mx, mn, global_src, global_delay);
    else if (kind == XTC_PT) term_into(t, m, pt, pt_delay, mx, mn);
}

static void ns(char *buf, size_t size, int ps)
{
    if (ps < 0) snprintf(buf, size, "-");
    else snprintf(buf, size, "%d.%d", ps / 1000, ps % 1000 / 100);
}

int xc95_timing_worst(XTiming *t)
{
    const int *ps = t->sp->ps;
    int n = t->n_slots, ns_ = t->n_src, worst = -1;
    for (int m = 0; m < n; m++) evaluate(t, m);
    int *v = xalloc((size_t)n * 7 * sizeof(int));
    Clocks k = { v, v + n, v + 2 * n, v + 3 * n, v + 4 * n, v + 5 * n, v + 6 * n, xalloc((size_t)n),
                 xalloc((size_t)n * n) };
    for (int m = 0; m < n; m++) reg_clock(t, &k, m);
    for (int m = 0; m < n; m++) {
        const XTMc *c = &t->mc[m];
        if (!c->used) continue;
        /* the arrival at the output of a source: a pad at once, a
         * register its clock to output delay after its clock */
        if (c->pin && !c->gnd) {
            int obuf = ps[c->slow ? XC95_T_OBUF_SLOW : XC95_T_OBUF_FAST];
            if (c->comb) {
                const int *x = t->c_max + (size_t)m * ns_;
                for (int s = 0; s < ns_; s++) {
                    if (x[s] < 0) continue;
                    if (s < n) worst = x[s] + obuf > worst ? x[s] + obuf : worst;
                    else if (k.max[s - n] >= 0 && k.max[s - n] + ps[XC95_T_CLK_Q] + x[s] + obuf > worst)
                        worst = k.max[s - n] + ps[XC95_T_CLK_Q] + x[s] + obuf;
                }
            } else if (k.max[m] >= 0 && k.max[m] + ps[XC95_T_CLK_Q] + obuf > worst) {
                worst = k.max[m] + ps[XC95_T_CLK_Q] + obuf;
            }
        }
        if (c->comb) continue;
        const int *x = t->d_max + (size_t)m * ns_;
        for (int s = 0; s < ns_; s++) {
            if (x[s] < 0) continue;
            int at = s < n ? x[s] : k.max[s - n] >= 0 ? k.max[s - n] + ps[XC95_T_CLK_Q] + x[s] : -1;
            if (at >= 0 && at + ps[XC95_T_SETUP_D_CLK] > worst) worst = at + ps[XC95_T_SETUP_D_CLK];
        }
    }
    free(v);
    free(k.state);
    free(k.pads);
    return worst;
}

void xc95_timing_report(FILE *fp, XTiming *t)
{
    const int *ps = t->sp->ps;
    int n = t->n_slots, ns_ = t->n_src;
    for (int m = 0; m < n; m++) evaluate(t, m);
    int *cx = xalloc((size_t)ns_ * sizeof(int)), *cn = xalloc((size_t)ns_ * sizeof(int));
    int *ax = xalloc((size_t)ns_ * sizeof(int)), *an = xalloc((size_t)ns_ * sizeof(int));
    /* per register: clock arrival (worst over its clock pads) */
    int *clk_max = xalloc((size_t)n * sizeof(int)), *clk_min = xalloc((size_t)n * sizeof(int));
    int *clk_src = xalloc((size_t)n * sizeof(int)), *clk_reg = xalloc((size_t)n * sizeof(int));
    int *sr_max = xalloc((size_t)n * sizeof(int)), *sr_src = xalloc((size_t)n * sizeof(int));
    int *dreg = xalloc((size_t)n * sizeof(int)), *dmax = xalloc((size_t)n * sizeof(int));
    int *dmin = xalloc((size_t)n * sizeof(int));
    Clocks clocks = { clk_max, clk_min, clk_src, clk_reg, dreg, dmax, dmin, xalloc((size_t)n),
                      xalloc((size_t)n * n) };
    const unsigned char *on = clocks.pads;
    for (int m = 0; m < n; m++) reg_clock(t, &clocks, m);
    for (int m = 0; m < n; m++) {
        sr_max[m] = sr_src[m] = -1;
        const XTMc *c = &t->mc[m];
        if (!c->used || c->comb) continue;
        for (int which = 0; which < 2; which++) {
            control_arrival(t, m, which ? c->set : c->rst, ps[XC95_T_IBUF_FSR], t->fsr, which ? 3 : 2,
                            xc95_timing_sr_term(t, m, which ? 3 : 2), ax, an);
            for (int s = 0; s < n; s++)
                if (ax[s] >= 0 && ax[s] + ps[XC95_T_SR_Q] > sr_max[m]) {
                    sr_max[m] = ax[s] + ps[XC95_T_SR_Q];
                    sr_src[m] = s;
                }
        }
    }

    char b1[64], b2[64], b3[64], b4[64], b5[64], b6[64], b7[64], b8[64];
    fprintf(fp, "\n** Path Delays **\n\n");
    fprintf(fp, "Timing model : %s, speed grade -%d", t->d->name, t->sp->grade);
    fprintf(fp, t->sp == &t->d->speeds[0] ? " (the fastest; tPD = N selects grade -N)\n" : "\n");
    fprintf(fp, "Grades       :");
    for (int i = 0; i < t->d->n_speeds; i++) fprintf(fp, " -%d", t->d->speeds[i].grade);
    fprintf(fp, "\n");
    ns(b1, sizeof(b1), ps[XC95_T_OBUF_FAST]);
    ns(b2, sizeof(b2), ps[XC95_T_OBUF_SLOW]);
    fprintf(fp, "Output buffer: fast slew %s, slow slew %s ns\n", b1, b2);
    fprintf(fp, "The delays follow the internal timing model of the device: worst-case\n"
                "estimates in ns, summed along the paths of the fitted design.\n\n");

    /* outputs */
    fprintf(fp, "Outputs\n%-5s %-12s %-4s %-5s %6s %-12s %6s %-12s %6s %-12s %6s %6s %s\n", "Pin",
            "Output", "Type", "Slew", "tPD", "from", "tCO", "clock", "tAO", "from", "tOE", "tOD", "OE");
    for (int m = 0; m < n; m++) {
        const XTMc *c = &t->mc[m];
        if (!c->used || !c->pin) continue;
        Worst pd = { -1, -1, -1 }, co = { -1, -1, -1 }, ao = { -1, -1, -1 }, oe = { -1, -1, -1 };
        int obuf = ps[c->slow ? XC95_T_OBUF_SLOW : XC95_T_OBUF_FAST];
        if (c->gnd) {
            /* a constant low level: no path to the pin */
        } else if (c->comb) {
            const int *x = t->c_max + (size_t)m * ns_, *y = t->c_min + (size_t)m * ns_;
            for (int s = 0; s < n; s++) worst_add(&pd, x[s] >= 0 ? x[s] + obuf : -1, y[s] + obuf, s);
            for (int s = n; s < ns_; s++) {
                int r = s - n;
                if (x[s] < 0) continue;
                if (clk_max[r] >= 0)
                    worst_add(&co, clk_max[r] + ps[XC95_T_CLK_Q] + x[s] + obuf,
                              clk_min[r] + ps[XC95_T_CLK_Q] + y[s] + obuf, clk_src[r]);
                if (sr_max[r] >= 0) worst_add(&ao, sr_max[r] + x[s] + obuf, sr_max[r] + y[s] + obuf, sr_src[r]);
            }
        } else if (clk_max[m] >= 0) {
            worst_add(&co, clk_max[m] + ps[XC95_T_CLK_Q] + obuf, clk_min[m] + ps[XC95_T_CLK_Q] + obuf,
                      clk_src[m]);
        }
        if (!c->comb && !c->gnd && sr_max[m] >= 0) worst_add(&ao, sr_max[m] + obuf, sr_max[m] + obuf, sr_src[m]);
        control_arrival(t, m, c->oe, ps[XC95_T_IBUF_FOE], t->foe[c->oe_k], 1, ps[XC95_T_IMUX_PT_OE], ax, an);
        for (int s = 0; s < n; s++) worst_add(&oe, ax[s], an[s], s);
        /* an output enable from a register output: clock to output */
        for (int s = n; s < ns_; s++)
            if (ax[s] >= 0 && clk_max[s - n] >= 0)
                worst_add(&co, clk_max[s - n] + ps[XC95_T_CLK_Q] + ax[s], clk_min[s - n] + ps[XC95_T_CLK_Q] + an[s],
                          clk_src[s - n]);
        char pin[16];
        snprintf(pin, sizeof(pin), "%s", t->pkg->pins[c->pin - 1].name);
        ns(b1, sizeof(b1), pd.max);
        ns(b2, sizeof(b2), co.max);
        ns(b3, sizeof(b3), ao.max);
        ns(b4, sizeof(b4), oe.max);
        char f1[64], f2[64], f3[64];
        fprintf(fp, "%-5s %-12s %-4s %-5s %6s %-12s %6s %-12s %6s %-12s %6s %6s %s\n", pin,
                xc95_timing_source(t, n + m, b5, sizeof(b5)), c->gnd ? "GND" : c->comb ? "C" : c->tff ? "T" : "D",
                c->slow ? "slow" : "fast", b1, pd.max >= 0 ? xc95_timing_source(t, pd.from, f1, sizeof(f1)) : "-",
                b2, co.max >= 0 ? xc95_timing_source(t, co.from, f2, sizeof(f2)) : "-", b3,
                ao.max >= 0 ? xc95_timing_source(t, ao.from, f3, sizeof(f3)) : "-", b4, b4,
                c->oe == XTC_PT ? "PT" : c->oe == XTC_GLOBAL ? "global" : "on");
    }

    /* registers */
    fprintf(fp, "\nRegisters\n%-7s %-12s %-4s %-12s %-7s %6s %6s %-12s %6s %6s\n", "MC", "Register", "Type",
            "Clock", "Kind", "tSU", "tH", "data", "tSU CE", "tH CE");
    for (int m = 0; m < n; m++) {
        const XTMc *c = &t->mc[m];
        if (!c->used || c->comb) continue;
        Worst su = { -1, -1, -1 }, ce = { -1, -1, -1 };
        int hold = -1, ce_hold = -1;
        const int *x = t->d_max + (size_t)m * ns_, *y = t->d_min + (size_t)m * ns_;
        /* setup and hold of the inputs against a clock pad, or, for a
         * clock that passes through a register, against the clock of
         * that register (the derived clock) */
        int kmax = clk_reg[m] ? dmax[m] : clk_max[m], kmin = clk_reg[m] ? dmin[m] : clk_min[m];
        if (clk_max[m] >= 0 && kmax >= 0) {
            for (int s = 0; s < n; s++) {
                if (x[s] < 0) continue;
                worst_add(&su, at_least0(x[s] + ps[XC95_T_SETUP_D_CLK] - kmin), 0, s);
                int h = kmax + ps[XC95_T_HOLD_D_CLK] - y[s];
                if (h > hold) hold = h;
            }
            if (c->ce_pt) {
                control_arrival(t, m, XTC_PT, 0, -1, c->ce_pt, ps[XC95_T_IMUX_PT_CE], ax, an);
                for (int s = 0; s < n; s++) {
                    if (ax[s] < 0) continue;
                    worst_add(&ce, at_least0(ax[s] + ps[XC95_T_SETUP_CE_CLK] - kmin), 0, s);
                    int h = kmax + ps[XC95_T_HOLD_CE_CLK] - an[s];
                    if (h > ce_hold) ce_hold = h;
                }
            }
        }
        xc95_mc_name(b8, sizeof(b8), m);
        ns(b1, sizeof(b1), su.max >= 0 ? su.max : -1);
        ns(b2, sizeof(b2), su.max >= 0 || hold >= 0 ? (hold > 0 ? hold : 0) : -1);
        ns(b3, sizeof(b3), ce.max);
        ns(b4, sizeof(b4), ce.max >= 0 ? (ce_hold > 0 ? ce_hold : 0) : -1);
        fprintf(fp, "%-7s %-12s %-4s %-12s %-7s %6s %6s %-12s %6s %6s\n", b8,
                xc95_timing_source(t, n + m, b5, sizeof(b5)), c->tff ? "T" : "D",
                clk_reg[m] && dreg[m] >= 0 ? xc95_timing_source(t, n + dreg[m], b6, sizeof(b6)) :
                clk_src[m] >= 0 ? xc95_timing_source(t, clk_src[m], b6, sizeof(b6)) : "-",
                c->clk == XTC_GLOBAL ? "global" : c->clk == XTC_PT ? (clk_reg[m] ? "derived" : "PT") : "none",
                b1, b2, su.max >= 0 ? xc95_timing_source(t, su.from, b7, sizeof(b7)) : "-", b3, b4);
    }

    /* clock frequency: per clock pad, the registers it clocks (a term
     * clock of several pads counts for each of them) */
    fprintf(fp, "\nClock frequency\n");
    int any = 0;
    for (int clk = 0; clk < n; clk++) {
        int regs = 0, path = -1, global = 0, from = -1, to = -1;
        for (int m = 0; m < n; m++) {
            if (!on[(size_t)m * n + clk]) continue;
            regs++;
            global |= t->mc[m].clk == XTC_GLOBAL;
            const int *x = t->d_max + (size_t)m * ns_;
            for (int r = 0; r < n; r++) {
                if (!on[(size_t)r * n + clk] || x[n + r] < 0) continue;
                int p = clk_max[r] + ps[XC95_T_CLK_Q] + x[n + r] + ps[XC95_T_SETUP_D_CLK] - clk_min[m];
                if (p > path) {
                    path = p;
                    from = r;
                    to = m;
                }
            }
            if (t->mc[m].ce_pt) {
                control_arrival(t, m, XTC_PT, 0, -1, t->mc[m].ce_pt, ps[XC95_T_IMUX_PT_CE], ax, an);
                for (int r = 0; r < n; r++) {
                    if (!on[(size_t)r * n + clk] || ax[n + r] < 0) continue;
                    int p = clk_max[r] + ps[XC95_T_CLK_Q] + ax[n + r] + ps[XC95_T_SETUP_CE_CLK] - clk_min[m];
                    if (p > path) {
                        path = p;
                        from = r;
                        to = m;
                    }
                }
            }
        }
        if (!regs) continue;
        any = 1;
        int width = 2 * ps[global ? XC95_T_WIDTH_CLK : XC95_T_WIDTH_CLK_PT];
        int period = path > width ? path : width;
        ns(b1, sizeof(b1), path);
        ns(b2, sizeof(b2), period);
        fprintf(fp, "%s (%s, %d registers): ", xc95_timing_source(t, clk, b3, sizeof(b3)),
                global ? "global" : "PT", regs);
        if (path >= 0)
            fprintf(fp, "register to register %s ns (%s to %s), ", b1,
                    xc95_timing_source(t, n + from, b4, sizeof(b4)), xc95_timing_source(t, n + to, b5, sizeof(b5)));
        fprintf(fp, "minimum clock period %s ns, fMAX %.1f MHz\n", b2, 1e6 / period);
    }
    if (!any) fprintf(fp, "(no registers on clocks from pins)\n");
    /* derived clocks: per register whose output clocks other registers,
     * the registers it clocks, against its clock */
    int derived = 0;
    for (int r0 = 0; r0 < n; r0++) {
        int regs = 0, path = -1, from = -1, to = -1;
        for (int m = 0; m < n; m++) {
            if (!clk_reg[m] || dreg[m] != r0) continue;
            regs++;
            const int *x = t->d_max + (size_t)m * ns_;
            for (int r = 0; r < n; r++) {
                if (!clk_reg[r] || dreg[r] != r0 || x[n + r] < 0) continue;
                int p = dmax[r] + ps[XC95_T_CLK_Q] + x[n + r] + ps[XC95_T_SETUP_D_CLK] - dmin[m];
                if (p > path) {
                    path = p;
                    from = r;
                    to = m;
                }
            }
        }
        if (!regs) continue;
        if (!derived++) fprintf(fp, "\nDerived clocks\n");
        int width = 2 * ps[XC95_T_WIDTH_CLK_PT];
        int period = path > width ? path : width;
        ns(b1, sizeof(b1), path);
        ns(b2, sizeof(b2), period);
        fprintf(fp, "%s (derived, %d registers): ", xc95_timing_source(t, n + r0, b3, sizeof(b3)), regs);
        if (path >= 0)
            fprintf(fp, "register to register %s ns (%s to %s), ", b1,
                    xc95_timing_source(t, n + from, b4, sizeof(b4)), xc95_timing_source(t, n + to, b5, sizeof(b5)));
        fprintf(fp, "minimum clock period %s ns, fMAX %.1f MHz\n", b2, 1e6 / period);
    }
    fprintf(fp, "\ntPD: input to output through logic only.  tCO: clock input to output,\n"
                "also through the output enable.\n"
                "tAO: set or reset input to output.  tOE, tOD: output enable input to\n"
                "output enabled, disabled.  tSU, tH: data or clock enable inputs against\n"
                "the clock input of the register (CE: of the clock enable term).  A\n"
                "negative setup or hold time is shown as 0.  - : no such path.\n"
                "A derived clock is a product-term clock from a register output; its\n"
                "times count from the clock of that register.\n");
    free(cx);
    free(cn);
    free(ax);
    free(an);
    free(clk_max);
    free(clk_min);
    free(clk_src);
    free(clk_reg);
    free(dreg);
    free(dmax);
    free(dmin);
    free(sr_max);
    free(sr_src);
    free(clocks.state);
    free(clocks.pads);
}
