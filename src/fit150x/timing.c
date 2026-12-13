/*
 * timing.c - path delays of the fitted ATF1502 / ATF1504 / ATF1508 design
 * from the internal timing model of the data sheets.
 *
 * The model (data sheet "Timing Model" figure):
 *
 *   dedicated input pin --tIN--+--tUIM--> logic array inputs
 *                              +--tGLOB--> global clock, clear, OE
 *   I/O pin -------------tIO---+--tUIM--> logic array inputs
 *                              +--tFIN--> register (fast input)
 *   macrocell feedback ------------tUIM--> logic array inputs
 *
 *   logic array inputs --tLAD--> OR/XOR --tCOMB--> combinational output
 *                      --tLAD--> OR/XOR ---------> register data
 *                      --tSEXP-> foldback term, back to the array inputs
 *   cascade from a neighbour: tPEXP per macrocell step
 *   logic array inputs --tIC--> register clock (product-term clock)
 *                      --tLAC-> register reset / preset (product terms)
 *                      --tEN--> register clock enable
 *                      --tIOE-> output enable (product term)
 *   register clock --tRD--> register output; reset --tCLR--, preset --tPRE--
 *   macrocell output --tOD--> pin; output enable --tZX-- (enable),
 *                                                --tXZ-- (disable)
 *   reduced-power macrocells: + tRPA on tLAD, tLAC, tIC and tSEXP
 *
 * BE parts: an input buffer with the Schmitt trigger on adds tSCH, an SSTL
 * input the SSTL input adder.  The output buffer delays are those of the
 * VCCIO of the pin's bank (voltage_level_A, voltage_level_B) and of its
 * drive strength (slew rate).
 *
 * The figure feeds tGLOB from the dedicated inputs only.  A global OE that
 * the fitter takes from an I/O pin or a macrocell feedback passes the
 * multiplexer of the global OE first; it is timed as tUIM + tGLOB.  A
 * feedback routed through the pin of an output (a "p" node) passes the
 * output buffer and the pin's input buffer: tOD + tIO.
 *
 * The structure of the fitted design is read from the fuse image
 * (g_jed_map: which block inputs and foldbacks each product term uses, the
 * slew rate and power bits), the routing (the node each block input
 * selects) and the placement slots (product term uses, clock, reset and OE
 * sources, cascade neighbours).
 *
 * Every signal gets arrival times relative to each input pin of the
 * design (its "launch" pin), the latest (hi) and the earliest (lo) over
 * the paths, in three classes: through combinational logic only, through
 * a register clock (clock to output), and through an asynchronous reset or
 * preset.
 */
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "base.h"
#include "dev.h"
#include "dev_priv.h"
#include "fit.h"
#include "fit_priv.h"
#include "place.h"
#include "timing.h"

/* ------------------------------------------------------------------ */
/* Parameter tables                                                    */
/* ------------------------------------------------------------------ */

#define NA FIT_T_NA

/* Field order of the AS and ASV grade tables below.  Output delays: od1/
 * zx1 are fast slew at VCCIO 5.0 V, od2/zx2 fast slew at VCCIO 3.3 V, od3/
 * zx3 slow slew at either supply. */
#define GRADE(ns_, in, io, fin, sexp, pexp, lad, lac, ioe,                       \
              od1, od2, od3, zx1, zx2, zx3, xz, su, h, fsu, fh,                  \
              rd, comb, ic, en, glob, pre, clr, uim, rpa, ch, cl, ach, acl,      \
              pd1, xsu, xh, cop, asu, ah, acop, fmax)                            \
    { ns_, { .t_in = in, .t_io = io, .t_fin = fin, .t_sexp = sexp,               \
             .t_pexp = pexp, .t_lad = lad, .t_lac = lac, .t_ioe = ioe,           \
             .t_od = { NA, od1, od2, NA, NA, NA },                               \
             .t_od_slow = { NA, od3, od3, NA, NA, NA },                          \
             .t_sso = { NA, NA, NA, NA, NA, NA },                                \
             .t_zx = { NA, zx1, zx2, NA, NA, NA },                               \
             .t_zx_slow = { NA, zx3, zx3, NA, NA, NA }, .t_xz = xz,              \
             .t_su = su, .t_h = h, .t_fsu = fsu, .t_fh = fh,                     \
             .t_rd = rd, .t_comb = comb, .t_ic = ic, .t_en = en,                 \
             .t_glob = glob, .t_pre = pre, .t_clr = clr, .t_uim = uim,           \
             .t_rpa = rpa, .t_sch = NA, .t_sstl_iad = NA,                        \
             .t_ch = ch, .t_cl = cl, .t_ach = ach, .t_acl = acl,                 \
             .x_pd1 = pd1, .x_su = xsu, .x_h = xh, .x_cop = cop,                 \
             .x_asu = asu, .x_ah = ah, .x_acop = acop, .x_fmax = fmax } }

/*
 * One table per data sheet ("AC Characteristics").  The low-power (L)
 * parts are speed grades of the same table: the ATF1502ASL and
 * ATF1504ASL are the -25 grade, the ATF1508ASL the -20 and -25 grades, the
 * ATF1504ASVL and ATF1508ASVL the -20 grade.
 *
 *          in   io   fin  sexp pexp lad  lac  ioe
 *          od1  od2  od3  zx1  zx2  zx3  xz   su   h    fsu  fh
 *          rd   comb ic   en   glob pre  clr  uim  rpa  ch   cl   ach  acl
 *          tPD1 tSU  tH   tCOP tASU tAH  tACOP fMAX
 */

/* ATF1502AS(L).  Its data sheet gives no tOD2 and tOD3.  Its -7 and -10
 * columns are the same as those of the ATF1504AS(L) and ATF1508AS(L) in
 * every parameter, and those two data sheets agree on tOD2 and tOD3 for
 * -7 and -10 and on tOD2 for -25: their values are used.  For -25 they
 * give different tOD3 (10 and 12 ns); the larger one is used, as the
 * delays are worst-case estimates. */
static const FitTimingGrade timing_1502as[] = {
    GRADE(7,  0.5, 0.5, 1,   4,   0.8, 3,   3,   2,
              2,   2.5, 5,   4,   4.5, 9,   4,   3,   2,   3,   0.5,
              1,   1,   3,   3,   1,   2,   2,   1,   10,  3,   3,   3,   3,
              7.5, 6,   0,   4.5, 3,   2,   7.5, 166.7),
    GRADE(10, 0.5, 0.5, 1,   5,   0.8, 5,   5,   2,
              1.5, 2.0, 5.5, 5,   5.5, 9,   5,   3,   3,   3,   0.5,
              2,   2,   5,   5,   1,   3,   3,   1,   11,  4,   4,   4,   4,
              10,  7,   0,   5,   3,   3,   10,  125),
    GRADE(25, 2,   2,   2,   12,  2,   8,   8,   4,
              6,   7,   12,  10,  10,  12,  8,   6,   6,   3,   5,
              2,   2,   8,   8,   1,   6,   6,   2,   15,  7,   7,   10,  10,
              25,  20,  0,   13,  5,   6,   25,  60),
};

/* ATF1504AS(L) */
static const FitTimingGrade timing_1504as[] = {
    GRADE(7,  0.5, 0.5, 1,   4,   0.8, 3,   3,   2,
              2,   2.5, 5,   4,   4.5, 9,   4,   3,   2,   3,   0.5,
              1,   1,   3,   3,   1,   2,   2,   1,   10,  3,   3,   3,   3,
              7.5, 6,   0,   4.5, 3,   2,   7.5, 166.7),
    GRADE(10, 0.5, 0.5, 1,   5,   0.8, 5,   5,   2,
              1.5, 2.0, 5.5, 5,   5.5, 9,   5,   3,   3,   3,   0.5,
              2,   2,   5,   5,   1,   3,   3,   1,   11,  4,   4,   4,   4,
              10,  7,   0,   5,   3,   3,   10,  125),
    GRADE(25, 2,   2,   2,   12,  1.2, 8,   8,   4,
              6,   7,   10,  10,  10,  12,  8,   6,   6,   3,   2.5,
              2,   2,   8,   8,   1,   6,   6,   2,   15,  7,   7,   10,  10,
              25,  20,  0,   13,  5,   6,   25,  60),
};

/* ATF1508AS(L) */
static const FitTimingGrade timing_1508as[] = {
    GRADE(7,  0.5, 0.5, 1,   4,   0.8, 3,   3,   2,
              2,   2.5, 5,   4,   4.5, 9,   4,   3,   2,   3,   0.5,
              1,   1,   3,   3,   1,   2,   2,   1,   10,  3,   3,   3,   3,
              7.5, 6,   0,   4.5, 3,   2,   7.5, 166.7),
    GRADE(10, 0.5, 0.5, 1,   5,   0.8, 5,   5,   2,
              1.5, 2.0, 5.5, 5,   5.5, 9,   5,   2,   3,   3,   0.5,
              2,   2,   5,   5,   1,   3,   3,   1,   11,  4,   4,   4,   4,
              10,  7,   0,   5,   3,   3,   10,  125),
    GRADE(15, 2,   2,   2,   8,   1,   6,   6,   3,
              4,   5,   8,   7,   7,   10,  6,   4,   4,   2,   2,
              1,   1,   6,   6,   1,   4,   4,   2,   13,  5,   5,   6,   6,
              15,  11,  0,   8,   4,   4,   15,  100),
    GRADE(20, 2,   2,   2,   10,  1,   7,   7,   3,
              5,   6,   10,  9,   9,   11,  7,   5,   5,   2,   2,
              2,   2,   7,   7,   1,   5,   5,   2,   14,  6,   6,   8,   8,
              20,  16,  0,   10,  4,   5,   20,  41.7),
    GRADE(25, 2,   2,   2,   12,  1.2, 8,   8,   4,
              6,   7,   12,  10,  10,  12,  8,   6,   6,   3,   2.5,
              2,   2,   8,   8,   1,   6,   6,   2,   15,  7,   7,   10,  10,
              25,  20,  0,   13,  5,   6,   25,  33.3),
};

/* ATF1502ASV(L).  The data sheet gives the fast output delays for VCCIO
 * 3.3 V only (it names them tOD1 and tZX1). */
static const FitTimingGrade timing_1502asv[] = {
    GRADE(15, 2,   2,   2,   8,   1,   6,   6,   3,
              NA,  3,   5,   NA,  7,   10,  6,   4,   4,   2,   2,
              1,   1,   6,   6,   1,   4,   4,   2,   13,  5,   5,   6,   6,
              15,  11,  0,   8,   4,   4,   15,  100),
};

/* ATF1504ASV(L), output delays as for the ATF1502ASV(L) */
static const FitTimingGrade timing_1504asv[] = {
    GRADE(15, 2,   2,   2,   8,   1,   6,   3.5, 3,
              NA,  3,   5,   NA,  7,   10,  6,   5,   4,   2,   2,
              2,   2,   6,   6,   2,   4,   4,   2,   10,  5,   5,   6,   6,
              15,  11,  0,   9,   5,   4,   15,  100),
    GRADE(20, 2.5, 2.5, 2,   10,  1,   8,   4.5, 3,
              NA,  4,   6,   NA,  9,   11,  7,   6,   5,   2,   2,
              2.5, 3,   7,   7,   3,   5,   5,   2.5, 13,  6,   6,   8,   8,
              20,  13.5, 0,  12,  7,   4,   18.5, 83.3),
};

/* ATF1508ASV(L) */
static const FitTimingGrade timing_1508asv[] = {
    GRADE(15, 2,   2,   2,   8,   1,   6,   3.5, 3,
              3,   3,   5,   7,   7,   10,  6,   5,   4,   2,   2,
              2,   2,   6,   6,   2,   4,   4,   2,   10,  5,   5,   6,   6,
              15,  11,  0,   9,   5,   4,   15,  100),
    GRADE(20, 2.5, 2.5, 2,   10,  1,   8,   4.5, 3,
              4,   4,   6,   9,   9,   11,  7,   6,   5,   2,   2,
              2.5, 3,   7,   7,   3,   5,   5,   2.5, 13,  6,   6,   8,   8,
              20,  13.5, 0,  12,  7,   4,   18.5, 83.3),
};

/* Field order of the BE grade tables.  The output buffer delays are given
 * per bank voltage, V(3.3 V, 2.5 V, 1.8 V, 1.5 V): od and zx for high
 * drive (fast slew), ods, sso and zxs for low drive (slow slew). */
#define V(v33, v25, v18, v15) { NA, NA, v33, v25, v18, v15 }
#define BE_GRADE(ns_, in, io, fin, sexp, pexp, lad, lac, ioe,                    \
                 od, ods, sso, zx, zxs, xz, su, h, fsu, fh,                      \
                 rd, comb, ic, en, glob, pre, clr, uim, sch, iad,                \
                 ch, cl, ach, acl, pd1, xsu, xh, cop, asu, ah, acop)             \
    { ns_, { .t_in = in, .t_io = io, .t_fin = fin, .t_sexp = sexp,               \
             .t_pexp = pexp, .t_lad = lad, .t_lac = lac, .t_ioe = ioe,           \
             .t_od = od, .t_od_slow = ods, .t_sso = sso,                         \
             .t_zx = zx, .t_zx_slow = zxs, .t_xz = xz,                           \
             .t_su = su, .t_h = h, .t_fsu = fsu, .t_fh = fh,                     \
             .t_rd = rd, .t_comb = comb, .t_ic = ic, .t_en = en,                 \
             .t_glob = glob, .t_pre = pre, .t_clr = clr, .t_uim = uim,           \
             .t_rpa = NA, .t_sch = sch, .t_sstl_iad = iad,                       \
             .t_ch = ch, .t_cl = cl, .t_ach = ach, .t_acl = acl,                 \
             .x_pd1 = pd1, .x_su = xsu, .x_h = xh, .x_cop = cop,                 \
             .x_asu = asu, .x_ah = ah, .x_acop = acop, .x_fmax = NA } }

/*
 * The BE parts have a 1.8 V core and two I/O banks; the output delays
 * depend on the bank's VCCIO (voltage_level_A, voltage_level_B) and on the
 * drive strength, which the slew rate option selects.  They have no
 * reduced-power macrocells (tRPA) and no fMAX of the AS kind.  The
 * register setup and hold times are the data sheets' tSUI, tHI, tFSUI and
 * tFHI.  Where a data sheet prints tIN or tIO in the Min column of a grade,
 * that value is the delay.
 *
 *             in   io   fin  sexp pexp lad  lac  ioe
 *             od  ods  sso  zx  zxs (each V(3.3, 2.5, 1.8, 1.5))
 *             xz   su   h    fsu  fh
 *             rd   comb ic   en   glob pre  clr  uim  sch  iad
 *             ch   cl   ach  acl
 *             tPD1 tSU  tH   tCOP tASU tAH  tACOP
 */

/* ATF1502BE.  The data sheet gives the high-drive tOD1 for VCCIO 1.8 V
 * only, and nothing for 2.5 V.  Low drive is its slow-slew tOD3, plus tSSO,
 * which it gives for VCCIO 1.8 V. */
static const FitTimingGrade timing_1502be[] = {
    BE_GRADE(5, 0.5, 0.5, 1,   2,   0.5, 1.2, 1.5, 2,
                V(NA, NA, 2, NA), V(1.5, NA, 2.5, NA), V(NA, NA, 5, NA),
                V(2, NA, 3, NA), V(4, NA, 5, NA),
                4,   1.0, 0.5, 0.5, 0.5,
                0.8, 0.8, 2.5, 2.5, 0.75, 1.75, 1.75, 0.75, 1.5, NA,
                1.25, 1.25, 1.75, 1.75,
                7,   2.5, 0,   6,   1.5, 0.5, 6),
    BE_GRADE(7, 0.7, 0.5, 1,   3,   1.0, 1.5, 2,   2,
                V(NA, NA, 2.5, NA), V(2.5, NA, 3.5, NA), V(NA, NA, 7, NA),
                V(3, NA, 4, NA), V(5, NA, 6, NA),
                4,   1.5, 0.5, 1,   0.5,
                1.2, 1.2, 3,   3,   1,    2,    2,    1,    2.0, NA,
                2.15, 2.15, 2.5, 2.5,
                7.5, 3.0, 0,   7,   2.0, 0.5, 7.5),
};

/* ATF1504BE.  Low drive is the high-drive tOD1 plus tSSO; tZX2 is the
 * low-drive enable delay.  The SSTL-2 and SSTL-3 input adders are equal. */
static const FitTimingGrade timing_1504be[] = {
    BE_GRADE(5, 0.7, 0.7, 1,   2,   0.5, 1.8, 1.5, 2,
                V(2.8, 3.5, 4.0, 4.5), V(2.8, 3.5, 4.0, 4.5), V(5, 5.25, 5.5, 6.5),
                V(3.0, 3.5, 4.5, 5.0), V(4.0, 4.5, 5.5, 6.0),
                4,   1.7, 0.5, 0.5, 0.5,
                0.7, 1.2, 1.8, 2.5, 1.8,  1.75, 1.75, 0.5,  1.5, 1.5,
                1.25, 1.25, 1.75, 1.75,
                7,   2.2, 0,   6,   1.7, 0.5, 6.5),
    BE_GRADE(7, 0.9, 0.9, 1,   3,   1.0, 1.8, 2,   2,
                V(2.8, 3.5, 4.0, 4.5), V(2.8, 3.5, 4.0, 4.5), V(7, 7.25, 7.5, 8.5),
                V(4.0, 4.5, 5.5, 6.0), V(5.0, 5.5, 6.5, 7.0),
                4,   2.2, 0.6, 0.6, 0.6,
                1.2, 1.2, 1.8, 3,   2,    2,    2,    0.8,  2,   1.5,
                2,   2,   2.5, 2.5,
                7.5, 2.8, 0,   6.9, 2.2, 0.6, 7.5),
};

#undef BE_GRADE
#undef V
#undef GRADE

#define GRADES(t) t, (int)(sizeof t / sizeof t[0])

/* One entry per device and technology with a data sheet table.  A new
 * device is a new grade table and a line here. */
static const FitTimingDevice timing_devices[] = {
    { FIT_DEV_1502, FIT_TECH_AS,  "ATF1502AS(L)",  FIT_VCCIO_50, 0, GRADES(timing_1502as) },
    { FIT_DEV_1504, FIT_TECH_AS,  "ATF1504AS(L)",  FIT_VCCIO_50, 0, GRADES(timing_1504as) },
    { FIT_DEV_1508, FIT_TECH_AS,  "ATF1508AS(L)",  FIT_VCCIO_50, 0, GRADES(timing_1508as) },
    { FIT_DEV_1502, FIT_TECH_ASV, "ATF1502ASV(L)", FIT_VCCIO_33, 1, GRADES(timing_1502asv) },
    { FIT_DEV_1504, FIT_TECH_ASV, "ATF1504ASV(L)", FIT_VCCIO_33, 1, GRADES(timing_1504asv) },
    { FIT_DEV_1508, FIT_TECH_ASV, "ATF1508ASV(L)", FIT_VCCIO_33, 0, GRADES(timing_1508asv) },
    { FIT_DEV_1502, FIT_TECH_BE,  "ATF1502BE",     FIT_VCCIO_18, 0, GRADES(timing_1502be) },
    { FIT_DEV_1504, FIT_TECH_BE,  "ATF1504BE",     FIT_VCCIO_33, 0, GRADES(timing_1504be) },
};

#undef GRADES

#undef NA

const FitTimingDevice *timing_device(enum FitDevice device, enum FitTimingTech tech)
{
    size_t i;

    for (i = 0; i < sizeof timing_devices / sizeof timing_devices[0]; i++)
        if (timing_devices[i].device == device && timing_devices[i].tech == tech)
            return &timing_devices[i];
    return NULL;
}

const FitTimingGrade *timing_grade(const FitTimingDevice *dev, int ns, int *exact)
{
    int i;

    for (i = 0; i < dev->n_grades; i++) {
        if (dev->grades[i].ns == ns) {
            *exact = 1;
            return &dev->grades[i];
        }
    }
    *exact = 0;
    return &dev->grades[0];
}

static int timing_given(double v)
{
    return v >= 0;
}

double timing_output_delay(const FitTimingParams *p, enum FitTimingVccio vccio, int fast)
{
    double t;

    if (vccio < FIT_VCCIO_50 || vccio >= FIT_VCCIO_N)
        return FIT_T_NA;
    if (fast)
        return p->t_od[vccio];
    t = p->t_od_slow[vccio];
    if (timing_given(t) && timing_given(p->t_sso[vccio]))
        t += p->t_sso[vccio];
    return t;
}

double timing_enable_delay(const FitTimingParams *p, enum FitTimingVccio vccio, int fast)
{
    if (vccio < FIT_VCCIO_50 || vccio >= FIT_VCCIO_N)
        return FIT_T_NA;
    return fast ? p->t_zx[vccio] : p->t_zx_slow[vccio];
}

enum FitTimingTech timing_current_tech(void)
{
    if (FIT_EXT && g_opt.be)
        return FIT_TECH_BE;
    if (FIT_EXT && g_opt.asv)
        return FIT_TECH_ASV;
    return FIT_TECH_AS;
}

/* ------------------------------------------------------------------ */
/* Arrival vectors                                                     */
/* ------------------------------------------------------------------ */

enum { TM_COMB = 0, TM_CLK = 1, TM_ASYNC = 2, TM_CLASSES = 3 };

/* how classes carry through an element */
enum { TM_MAP_SAME, TM_MAP_CLOCK, TM_MAP_ASYNC };

#define TM_NONE_HI (-1e30)
#define TM_NONE_LO (1e30)

/* marks of a delay that uses a stand-in for an output delay the data
 * sheet does not give */
enum {
    TM_SUB_SLOW = 1,    /* a slow-slew pad timed with the fast-slew delay ("+") */
    TM_SUB_VCCIO = 2    /* a pad timed with the delay of another VCCIO ("~") */
};

typedef struct TmVec {
    double *hi;   /* [class * n_launch + launch] */
    double *lo;
    int sub;      /* TM_SUB_* of the pads the paths go through */
} TmVec;

/* quantities of a macrocell; Q_PT0..Q_PT0+4 are the inputs of its product terms */
enum {
    Q_FOLD,       /* foldback term, on the foldback bus */
    Q_SUM,        /* OR / XOR output, cascaded terms included */
    Q_D18,        /* separate product term of the register (second function) */
    Q_COMB,       /* combinational macrocell output */
    Q_CLK,        /* register clock */
    Q_RST,        /* register reset */
    Q_PRE,        /* register preset */
    Q_CE,         /* register clock enable */
    Q_D,          /* register data */
    Q_Q,          /* register output */
    Q_DRV,        /* signal at the output buffer */
    Q_FB,         /* feedback node */
    Q_PAD,        /* signal at the pin */
    Q_OE,         /* output enable at the output buffer */
    Q_PT0,
    Q_N = Q_PT0 + FIT_PT_PER_MC
};

typedef struct TmCell {
    FitSlot *slot;          /* NULL: no slot */
    int      launch;        /* index of the slot in the slot list */
    int      state[Q_N];    /* 0 not computed, 1 being computed, 2 done */
    TmVec   *v[Q_N];
    const char *cfg;        /* macrocell configuration bits */
    int fast;               /* fast slew */
    int lowpower;           /* reduced-power bit */
    int has_reg;            /* the macrocell's register is used */
    int latch;              /* the register is a latch */
    int fastin;             /* the register takes its pin directly (fast input) */
    int pin_reg;            /* the pin is driven by the register */
    enum FitTimingVccio vccio;  /* the I/O supply of the cell's output buffer */
} TmCell;

typedef struct TmCtx {
    const FitTimingParams *p;
    enum FitTimingVccio vccio;  /* AS, ASV: the I/O supply of all outputs */
    enum FitTimingVccio ref;    /* the supply whose delays stand in for those
                                   another one lacks */
    enum FitTimingVccio bank[2];    /* BE: the supplies of banks A and B */
    int be;
    int rpa_en;             /* tRPA also on tEN */
    FitList *slots;
    int n_launch;
    TmCell cells[FIT_MAX_MACROCELLS + 1];   /* by macrocell number */
    FitUimSlot *uim[FIT_MAX_BLOCKS][FIT_UIM_PER_BLOCK];
    TmVec *empty;
    int slow_na;            /* TM_SUB_* of the printed values */
} TmCtx;

static TmVec *tm_vec_new(TmCtx *c)
{
    TmVec *v = util_calloc(1, sizeof *v);
    int n = TM_CLASSES * c->n_launch;
    int i;

    v->hi = util_calloc((size_t)n, sizeof(double));
    v->lo = util_calloc((size_t)n, sizeof(double));
    for (i = 0; i < n; i++) {
        v->hi[i] = TM_NONE_HI;
        v->lo[i] = TM_NONE_LO;
    }
    return v;
}

static void tm_vec_free(TmVec **ref)
{
    if (*ref == NULL)
        return;
    free((*ref)->hi);
    free((*ref)->lo);
    free(*ref);
    *ref = NULL;
}

static int tm_has(double hi)
{
    return hi > TM_NONE_HI / 2;
}

/* the class a path of class `cls` has after an element of kind `map` */
static int tm_map_class(int cls, int map)
{
    if (map == TM_MAP_CLOCK)
        return TM_CLK;
    if (map == TM_MAP_ASYNC && cls == TM_COMB)
        return TM_ASYNC;
    return cls;
}

/* dst = max/min(dst, src + add) with the classes carried by `map` */
static void tm_merge(TmCtx *c, TmVec *dst, const TmVec *src, double add, int map)
{
    int cls, l;

    for (cls = 0; cls < TM_CLASSES; cls++) {
        int to = tm_map_class(cls, map);
        for (l = 0; l < c->n_launch && src->sub; l++)
            if (tm_has(src->hi[cls * c->n_launch + l]))
                dst->sub |= src->sub;
        for (l = 0; l < c->n_launch; l++) {
            double hi = src->hi[cls * c->n_launch + l];
            double lo = src->lo[cls * c->n_launch + l];
            int k = to * c->n_launch + l;
            if (!tm_has(hi))
                continue;
            if (hi + add > dst->hi[k])
                dst->hi[k] = hi + add;
            if (lo + add < dst->lo[k])
                dst->lo[k] = lo + add;
        }
    }
}

/* a path from input pin `launch` that takes `t` */
static void tm_launch(TmCtx *c, TmVec *dst, int launch, double t)
{
    int k = TM_COMB * c->n_launch + launch;

    if (launch < 0)
        return;
    if (t > dst->hi[k])
        dst->hi[k] = t;
    if (t < dst->lo[k])
        dst->lo[k] = t;
}

/* ------------------------------------------------------------------ */
/* The fitted structure                                                */
/* ------------------------------------------------------------------ */

static int tm_launch_of(TmCtx *c, const FitSlot *s)
{
    int i;

    for (i = 0; i < LN(c->slots); i++)
        if (c->slots->items[i] == s)
            return i;
    return -1;
}

static int tm_is_free(const char *name)
{
    return name == NULL || util_str_icmp(name, FIT_FREE_NAME) == 0;
}

static int tm_is_reg_kind(int kind)
{
    return kind == FIT_GATE_TFF || kind == FIT_GATE_DFF || kind == FIT_GATE_LATCH
        || kind == FIT_GATE_JK || kind == FIT_GATE_RS;
}

static double tm_rpa(TmCtx *c, const TmCell *cell)
{
    return cell->lowpower && timing_given(c->p->t_rpa) ? c->p->t_rpa : 0;
}

/* the output buffer delay (enable: 0) or enable delay (1) of the cell's
 * pin.  Where the data sheet gives none for the cell's I/O supply, the
 * delay of the reference supply (*substituted TM_SUB_VCCIO); where it gives
 * none for slow slew, the fast-slew delay (TM_SUB_SLOW). */
static double tm_buffer(TmCtx *c, const TmCell *cell, int enable, int *substituted)
{
    double (*delay)(const FitTimingParams *, enum FitTimingVccio, int) =
        enable ? timing_enable_delay : timing_output_delay;
    double t = delay(c->p, cell->vccio, cell->fast);

    *substituted = 0;
    if (!timing_given(t) && cell->vccio != c->ref) {
        t = delay(c->p, c->ref, cell->fast);
        *substituted = TM_SUB_VCCIO;
    }
    if (!timing_given(t) && !cell->fast) {
        t = delay(c->p, c->ref, 1);
        *substituted |= TM_SUB_SLOW;
    }
    return t;
}

static double tm_od(TmCtx *c, const TmCell *cell, int *substituted)
{
    double t = tm_buffer(c, cell, 0, substituted);

    return timing_given(t) ? t : 0;
}

/* the input buffer of a pin: tIN or tIO, and the adders of a Schmitt
 * trigger or an SSTL input (BE) */
static double tm_in(TmCtx *c, const FitSlot *s)
{
    double t = s->block == 0 ? c->p->t_in : c->p->t_io;

    if (c->be && timing_given(c->p->t_sch) && jed_be_schmitt_pin(s->pin))
        t += c->p->t_sch;
    if (c->be && timing_given(c->p->t_sstl_iad) && s->sstl_input)
        t += c->p->t_sstl_iad;
    return t;
}

/* the delays of the elements of a macrocell: the one place the roles of
 * the data sheet parameters are assigned, for the report and the SDF file */
static void tm_cell_delays(TmCtx *c, const TmCell *cell, FitTimingCell *d)
{
    const FitTimingParams *p = c->p;
    double rpa = tm_rpa(c, cell);
    double t;

    memset(d, 0, sizeof *d);
    d->pt_sum = p->t_lad + rpa;
    d->pt_clock = p->t_ic + rpa;
    d->pt_reset = p->t_lac + rpa;
    d->pt_ce = p->t_en + (c->rpa_en ? rpa : 0);
    d->pt_oe = p->t_ioe;
    d->foldback = p->t_sexp + rpa;
    d->cascade = p->t_pexp;
    d->comb = p->t_comb;
    d->fin = p->t_fin;
    d->clk_q = p->t_rd;
    d->clr_q = p->t_clr;
    d->pre_q = p->t_pre;
    d->setup = cell->fastin ? p->t_fsu : p->t_su;
    d->hold = cell->fastin ? p->t_fh : p->t_h;
    d->ce_setup = p->t_su;
    d->ce_hold = p->t_h;
    d->od = tm_od(c, cell, &d->od_sub);
    t = tm_buffer(c, cell, 1, &d->zx_sub);
    d->zx = timing_given(t) ? t : 0;
    d->xz = timing_given(p->t_xz) ? p->t_xz : 0;
}

static TmVec *tm_get(TmCtx *c, int mc, int q);

/* the signal a block input or global OE multiplexer selects, plus `add` */
static void tm_merge_node(TmCtx *c, TmVec *dst, const char *node, const char *signal, double add)
{
    char *name = NULL;
    FitSlot *s;
    size_t len;

    if (tm_is_free(node))
        return;
    s = place_slot_of_node(node, &name);
    if (s == NULL) {
        free(name);
        return;
    }
    len = strlen(node);
    if (s->block == 0) {
        tm_launch(c, dst, tm_launch_of(c, s), tm_in(c, s) + add);
    } else if (len > 0 && (node[len - 1] == 'p' || node[len - 1] == 'P')) {
        /* the pad: an input pin, or the macrocell's own output through
         * the output and input buffers */
        if (s->fct_id != 0 && signal != NULL && util_str_icmp(signal, s->signal) == 0)
            tm_merge(c, dst, tm_get(c, s->macrocell, Q_PAD), tm_in(c, s) + add, TM_MAP_SAME);
        else
            tm_launch(c, dst, tm_launch_of(c, s), tm_in(c, s) + add);
    } else {
        tm_merge(c, dst, tm_get(c, s->macrocell, Q_FB), add, TM_MAP_SAME);
    }
    free(name);
}

/* the inputs of product term k of macrocell mc: block inputs through
 * the switch matrix and foldback terms of the block */
static void tm_pt_inputs(TmCtx *c, TmVec *dst, int mc, int k)
{
    const TmCell *cell = &c->cells[mc];
    const char *row = g_jed_map->pt[mc - 1][k];
    const char *extra = g_jed_map->pt_extra[mc - 1][k];
    int block = cell->slot->block;
    int i;

    if (block < 1 || block > FIT_MAX_BLOCKS)
        return;
    for (i = 0; i < FIT_UIM_PER_BLOCK; i++) {
        FitUimSlot *u = c->uim[block - 1][i];
        if (row[2 * i] != '0' && row[2 * i + 1] != '0')
            continue;
        if (u != NULL)
            tm_merge_node(c, dst, u->sel_node, u->signal, c->p->t_uim);
    }
    for (i = 0; i < FIT_PT_EXTRA_FUSES; i++) {
        int fb = (block - 1) * FIT_MC_PER_BLOCK + i + 1;
        if (extra[i] == '0' && fb <= g_dev->n_macrocells && c->cells[fb].slot != NULL)
            tm_merge(c, dst, tm_get(c, fb, Q_FOLD), 0, TM_MAP_SAME);
    }
}

/* the launch slot of a global clock (index 0..2) or of the global clear */
static FitSlot *tm_global_pin_slot(int clear, int index)
{
    FitList *pins = clear ? dev_gclr_pin_list() : dev_gclk_pin_list();
    FitSlot *s = NULL;

    if (index >= 0 && index < LN(pins))
        s = place_slot_of_pin(FIT_PTR2INT(pins->items[index]));
    list_destroy(&pins);
    return s;
}

/* a global clock or clear: the pin's input buffer and tGLOB */
static void tm_global_pin(TmCtx *c, TmVec *dst, FitSlot *s)
{
    if (s == NULL)
        return;
    tm_launch(c, dst, tm_launch_of(c, s), tm_in(c, s) + c->p->t_glob);
}

static void tm_compute(TmCtx *c, int mc, int q, TmVec *v)
{
    TmCell *cell = &c->cells[mc];
    FitSlot *s = cell->slot;
    const FitTimingParams *p = c->p;
    FitTimingCell d;
    int k;

    tm_cell_delays(c, cell, &d);
    if (q >= Q_PT0) {
        tm_pt_inputs(c, v, mc, q - Q_PT0);
        return;
    }
    switch (q) {
    case Q_FOLD:
        if (s->pt_use[0] == 2)
            tm_merge(c, v, tm_get(c, mc, Q_PT0), d.foldback, TM_MAP_SAME);
        break;
    case Q_SUM: {
        FitList *lenders;
        int j;
        for (k = 0; k < FIT_PT_PER_MC; k++)
            if (s->pt_use[k] == 1 || s->pt_use[k] == 0x13)
                tm_merge(c, v, tm_get(c, mc, Q_PT0 + k), d.pt_sum, TM_MAP_SAME);
        lenders = jed_cascade_slots(s);
        for (j = 0; j < LN(lenders); j++) {
            FitSlot *l = lenders->items[j];
            FitTimingCell ld;
            int steps = abs(l->macrocell - mc);
            if (l->macrocell < 1 || l->macrocell > g_dev->n_macrocells)
                continue;
            tm_cell_delays(c, &c->cells[l->macrocell], &ld);
            for (k = 0; k < FIT_PT_PER_MC; k++)
                if (l->pt_use[k] == 1)
                    tm_merge(c, v, tm_get(c, l->macrocell, Q_PT0 + k),
                             ld.pt_sum + steps * d.cascade, TM_MAP_SAME);
        }
        list_destroy(&lenders);
        break;
    }
    case Q_D18:
        if (s->pt_use[1] == 0x18)
            tm_merge(c, v, tm_get(c, mc, Q_PT0 + 1), d.pt_sum, TM_MAP_SAME);
        break;
    case Q_COMB:
        tm_merge(c, v, tm_get(c, mc, Q_SUM), d.comb, TM_MAP_SAME);
        if (!cell->has_reg)
            tm_merge(c, v, tm_get(c, mc, Q_D18), d.comb, TM_MAP_SAME);
        break;
    case Q_CLK:
        if (s->clk_src >= 8 && s->clk_src <= 10)
            tm_global_pin(c, v, tm_global_pin_slot(0, s->clk_src - 8));
        else if (s->pt_use[3] == 3)
            tm_merge(c, v, tm_get(c, mc, Q_PT0 + 3), d.pt_clock, TM_MAP_SAME);
        break;
    case Q_RST:
        if (s->ar_src == 4)
            tm_global_pin(c, v, tm_global_pin_slot(1, 0));
        if (s->pt_use[2] == 4)
            tm_merge(c, v, tm_get(c, mc, Q_PT0 + 2), d.pt_reset, TM_MAP_SAME);
        break;
    case Q_PRE:
        if (s->pt_use[4] == 5)
            tm_merge(c, v, tm_get(c, mc, Q_PT0 + 4), d.pt_reset, TM_MAP_SAME);
        break;
    case Q_CE:
        if (s->pt_use[3] == 7)
            tm_merge(c, v, tm_get(c, mc, Q_PT0 + 3), d.pt_ce, TM_MAP_SAME);
        break;
    case Q_D:
        if (cell->fastin)
            tm_launch(c, v, cell->launch, tm_in(c, s) + d.fin);
        else if (s->pt_use[1] == 0x18)
            tm_merge(c, v, tm_get(c, mc, Q_D18), 0, TM_MAP_SAME);
        else
            tm_merge(c, v, tm_get(c, mc, Q_SUM), 0, TM_MAP_SAME);
        break;
    case Q_Q:
        if (!cell->has_reg)
            break;
        tm_merge(c, v, tm_get(c, mc, Q_CLK), d.clk_q, TM_MAP_CLOCK);
        tm_merge(c, v, tm_get(c, mc, Q_RST), d.clr_q, TM_MAP_ASYNC);
        tm_merge(c, v, tm_get(c, mc, Q_PRE), d.pre_q, TM_MAP_ASYNC);
        if (cell->latch)        /* transparent while the gate is open */
            tm_merge(c, v, tm_get(c, mc, Q_D), d.clk_q, TM_MAP_SAME);
        break;
    case Q_DRV:
        tm_merge(c, v, tm_get(c, mc, cell->pin_reg ? Q_Q : Q_COMB), 0, TM_MAP_SAME);
        break;
    case Q_FB:
        tm_merge(c, v, tm_get(c, mc, cell->has_reg ? Q_Q : Q_COMB), 0, TM_MAP_SAME);
        break;
    case Q_PAD:
        tm_merge(c, v, tm_get(c, mc, Q_DRV), d.od, TM_MAP_SAME);
        v->sub |= d.od_sub;
        break;
    case Q_OE:
        if (s->pt_use[4] == 6) {
            tm_merge(c, v, tm_get(c, mc, Q_PT0 + 4), d.pt_oe, TM_MAP_SAME);
        } else if (s->oe_src >= 0xb && s->oe_src <= 0x10 && g_jed_global_slots != NULL
                   && s->oe_src - 0xb < LN(g_jed_global_slots)) {
            FitUimSlot *g = g_jed_global_slots->items[s->oe_src - 0xb];
            char *name = NULL;
            FitSlot *src = tm_is_free(g->sel_node) ? NULL : place_slot_of_node(g->sel_node, &name);
            free(name);
            /* a dedicated OE pin reaches tGLOB directly, any other source
             * through the multiplexer of the global OE */
            if (src != NULL && src->block == 0)
                tm_merge_node(c, v, g->sel_node, g->signal, p->t_glob);
            else
                tm_merge_node(c, v, g->sel_node, g->signal, p->t_uim + p->t_glob);
        }
        break;
    default:
        break;
    }
}

static TmVec *tm_get(TmCtx *c, int mc, int q)
{
    TmCell *cell;

    if (mc < 1 || mc > g_dev->n_macrocells || c->cells[mc].slot == NULL)
        return c->empty;
    cell = &c->cells[mc];
    if (cell->state[q] == 2)
        return cell->v[q];
    if (cell->state[q] == 1)
        return c->empty;        /* a combinational loop: cut here */
    cell->state[q] = 1;
    cell->v[q] = tm_vec_new(c);
    tm_compute(c, mc, q, cell->v[q]);
    cell->state[q] = 2;
    return cell->v[q];
}

/* the I/O supply of a BE bank from its voltage_level (0 1.5 V, 1 1.8 V,
 * 2 2.5 V, 3 3.3 V) */
static enum FitTimingVccio tm_bank_vccio(int level)
{
    static const enum FitTimingVccio v[4] = { FIT_VCCIO_15, FIT_VCCIO_18, FIT_VCCIO_25, FIT_VCCIO_33 };

    return level >= 0 && level < 4 ? v[level] : FIT_VCCIO_18;
}

/* `vccio`: the supply of all outputs of an AS or ASV part; a BE part
 * takes those of its banks */
static void tm_init(TmCtx *c, FitEntity *ent, const FitTimingDevice *dev, const FitTimingParams *p,
                    enum FitTimingVccio vccio, FitList *slots, FitList *uim)
{
    int i, j;

    memset(c, 0, sizeof *c);
    c->p = p;
    c->vccio = vccio;
    c->rpa_en = dev->rpa_en;
    c->be = dev->tech == FIT_TECH_BE;
    c->ref = c->be ? dev->vccio : vccio;
    c->bank[0] = c->be ? tm_bank_vccio(g_opt.voltage_a) : vccio;
    c->bank[1] = c->be ? tm_bank_vccio(g_opt.voltage_b) : vccio;
    c->slots = slots;
    c->n_launch = LN(slots) > 0 ? LN(slots) : 1;
    c->empty = tm_vec_new(c);
    for (i = 0; i < LN(uim); i++) {
        FitList *l = uim->items[i];
        for (j = 0; j < LN(l); j++) {
            FitUimSlot *u = l->items[j];
            /* the block numbers are 1-based by now (fit_drv_number_uim_blocks) */
            if (u->block >= 1 && u->block <= FIT_MAX_BLOCKS && u->index >= 0
                && u->index < FIT_UIM_PER_BLOCK && !tm_is_free(u->signal))
                c->uim[u->block - 1][u->index] = u;
        }
    }
    /* the output buffer and power of every macrocell, placed or not */
    for (i = 1; i <= g_dev->n_macrocells; i++) {
        TmCell *cell = &c->cells[i];
        cell->cfg = g_jed_map->mc_cfg[i - 1];
        cell->fast = cell->cfg[22] == '0';
        cell->vccio = c->bank[i - 1 >= g_dev->n_macrocells / 2];
        cell->lowpower = cell->cfg[8] == '1';
    }
    for (i = 0; i < LN(slots); i++) {
        FitSlot *s = slots->items[i];
        TmCell *cell;
        int fastin;
        if (s->macrocell < 1 || s->macrocell > g_dev->n_macrocells || s->block == 0)
            continue;
        cell = &c->cells[s->macrocell];
        cell->slot = s;
        cell->launch = i;
        fastin = !tm_is_free(s->signal) && s->fct_id == 0 && util_str_icmp(s->fn_kind, "reg") == 0
                 && fit_drv_fast_inlatch_node(entity_var_id_by_name(ent, s->signal)) != 0;
        cell->has_reg = util_str_icmp(s->fn_kind, "reg") == 0 && s->inst != NULL
                        && tm_is_reg_kind(s->cell_kind);
        cell->fastin = fastin && cell->has_reg;
        cell->latch = cell->has_reg && cell->cfg[23] == '0';
        cell->pin_reg = cell->has_reg && !cell->fastin && !tm_is_free(s->signal) && s->fct_id != 0
                        && cell->cfg[18] == '0' && s->pt_use[1] != 0x18;
    }
}

static void tm_free(TmCtx *c)
{
    int mc, q;

    for (mc = 0; mc <= FIT_MAX_MACROCELLS; mc++)
        for (q = 0; q < Q_N; q++)
            tm_vec_free(&c->cells[mc].v[q]);
    tm_vec_free(&c->empty);
}

/* ------------------------------------------------------------------ */
/* The report                                                          */
/* ------------------------------------------------------------------ */

/* the latest arrival of class `cls` (TM_CLASSES: any class) and its
 * launch pin; 0 when there is none */
static int tm_worst(const TmCtx *c, const TmVec *v, int cls, double *t, int *launch)
{
    int found = 0;
    int k, l;

    for (k = 0; k < TM_CLASSES; k++) {
        if (cls != TM_CLASSES && k != cls)
            continue;
        for (l = 0; l < c->n_launch; l++) {
            double hi = v->hi[k * c->n_launch + l];
            if (tm_has(hi) && (!found || hi > *t)) {
                *t = hi;
                *launch = l;
                found = 1;
            }
        }
    }
    return found;
}

/* the earliest arrival of class `cls` and its launch pin */
static int tm_earliest(const TmCtx *c, const TmVec *v, int cls, double *t, int *launch)
{
    int found = 0;
    int l;

    for (l = 0; l < c->n_launch; l++) {
        double hi = v->hi[cls * c->n_launch + l];
        double lo = v->lo[cls * c->n_launch + l];
        if (tm_has(hi) && (!found || lo < *t)) {
            *t = lo;
            *launch = l;
            found = 1;
        }
    }
    return found;
}

static const char *tm_launch_name(const TmCtx *c, int launch)
{
    if (launch < 0 || launch >= LN(c->slots))
        return "?";
    return ((FitSlot *)c->slots->items[launch])->signal;
}

/* the marks of TM_SUB_* bits: "+", "~" */
static const char *tm_mark(int sub)
{
    static const char *const marks[] = { "", "+", "~", "+~" };

    return marks[sub & 3];
}

/* "7.5", "7.5+", "7.5~" or "-" */
static const char *tm_fmt(char *buf, size_t size, int have, double t, int mark)
{
    if (!have)
        snprintf(buf, size, "-");
    else
        snprintf(buf, size, "%.1f%s", t > -0.05 && t < 0.05 ? 0.0 : t, tm_mark(mark));
    return buf;
}

/* one line, without trailing blanks */
static void tm_line(FILE *f, const char *fmt, ...)
{
    char line[1024];
    size_t n;
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    n = strlen(line);
    while (n > 0 && line[n - 1] == ' ')
        line[--n] = '\0';
    fprintf(f, "%s\n", line);
}

static int tm_max(int a, int b)
{
    return a > b ? a : b;
}

static const char *tm_type_text(const TmCell *cell)
{
    if (!cell->has_reg)
        return "C";
    switch (cell->slot->cell_kind) {
    case FIT_GATE_TFF:   return "T";
    case FIT_GATE_LATCH: return "L";
    case FIT_GATE_JK:    return "JK";
    case FIT_GATE_RS:    return "SR";
    default:             return "D";
    }
}

/* the clock input of a register (the latest one of a product-term clock),
 * "-" when there is none */
static const char *tm_clock_name(const TmCtx *c, TmCell *cell)
{
    TmVec *clk = cell->v[Q_CLK];
    double t = 0;
    int launch = -1;

    if (clk != NULL && tm_worst(c, clk, TM_CLASSES, &t, &launch))
        return tm_launch_name(c, launch);
    return "-";
}

/* the kind of clock: "global", "PT", or "-" */
static const char *tm_clock_kind(const TmCell *cell)
{
    if (cell->slot->clk_src >= 8 && cell->slot->clk_src <= 10)
        return "global";
    return cell->slot->pt_use[3] == 3 ? "PT" : "-";
}

static void tm_write_outputs(FILE *f, TmCtx *c)
{
    const FitTimingParams *p = c->p;
    int w_name = 6, w_from = 4, w_clk = 5, w_ar = 4;
    int pass, mc;

    /* first pass: column widths; second pass: the lines */
    for (pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            fprintf(f, "\nOutputs\n");
            tm_line(f, "%-4s %-*s %-4s %-4s %6s %-*s %6s %-*s %6s %-*s %6s %6s %s", "Pin", w_name, "Output",
                    "Type", "Slew", "tPD", w_from, "from", "tCO", w_clk, "clock", "tAO", w_ar, "from",
                    "tOE", "tOD", "OE");
        }
        for (mc = 1; mc <= g_dev->n_macrocells; mc++) {
            TmCell *cell = &c->cells[mc];
            FitSlot *s = cell->slot;
            TmVec *pad, *oe;
            double t_pd = 0, t_co = 0, t_ao = 0, t_oe = 0;
            int l_pd = -1, l_co = -1, l_ao = -1, l_oe = -1;
            int h_pd, h_co, h_ao, h_oe;
            int sub, zx_sub;
            const char *oe_text;
            double zx;
            char b1[16], b2[16], b3[16], b4[16], b5[16], pin[16], oe_from[160];

            if (s == NULL || tm_is_free(s->signal) || s->fct_id == 0 || s->oe_src == 0x12 || cell->fastin)
                continue;
            pad = tm_get(c, mc, Q_PAD);
            oe = tm_get(c, mc, Q_OE);
            sub = pad->sub;
            h_pd = tm_worst(c, pad, TM_COMB, &t_pd, &l_pd);
            h_co = tm_worst(c, pad, TM_CLK, &t_co, &l_co);
            h_ao = tm_worst(c, pad, TM_ASYNC, &t_ao, &l_ao);
            h_oe = tm_worst(c, oe, TM_CLASSES, &t_oe, &l_oe);
            if (s->pt_use[4] == 6)
                oe_text = "PT";
            else if (s->oe_src >= 0xb && s->oe_src <= 0x10)
                oe_text = "global";
            else
                oe_text = "on";
            if (pass == 0) {
                w_name = tm_max(w_name, (int)strlen(s->signal));
                if (h_pd)
                    w_from = tm_max(w_from, (int)strlen(tm_launch_name(c, l_pd)));
                if (h_co)
                    w_clk = tm_max(w_clk, (int)strlen(tm_launch_name(c, l_co)));
                if (h_ao)
                    w_ar = tm_max(w_ar, (int)strlen(tm_launch_name(c, l_ao)));
                continue;
            }
            zx = tm_buffer(c, cell, 1, &zx_sub);
            if (h_pd || h_co || h_ao)
                c->slow_na |= sub;
            if (h_oe && timing_given(zx))
                c->slow_na |= oe->sub | zx_sub;
            if (h_oe)
                snprintf(oe_from, sizeof oe_from, "%s %s", oe_text, tm_launch_name(c, l_oe));
            else
                snprintf(oe_from, sizeof oe_from, "%s", oe_text);
            tm_line(f, "%-4s %-*s %-4s %-4s %6s %-*s %6s %-*s %6s %-*s %6s %6s %s",
                    dev_pin_name(s->pin, pin, sizeof pin), w_name, s->signal,
                    tm_type_text(cell), cell->fast ? "fast" : "slow",
                    tm_fmt(b1, sizeof b1, h_pd, t_pd, sub), w_from, h_pd ? tm_launch_name(c, l_pd) : "-",
                    tm_fmt(b2, sizeof b2, h_co, t_co, sub), w_clk, h_co ? tm_launch_name(c, l_co) : "-",
                    tm_fmt(b3, sizeof b3, h_ao, t_ao, sub), w_ar, h_ao ? tm_launch_name(c, l_ao) : "-",
                    tm_fmt(b4, sizeof b4, h_oe && timing_given(zx), t_oe + zx, oe->sub | zx_sub),
                    tm_fmt(b5, sizeof b5, h_oe && timing_given(p->t_xz), t_oe + p->t_xz, oe->sub), oe_from);
        }
    }
}

/* name of the signal a register drives */
static const char *tm_reg_name(const TmCell *cell)
{
    if (cell->pin_reg || tm_is_free(cell->slot->buried))
        return cell->slot->signal;
    return cell->slot->buried;
}

typedef struct TmClockRoot {
    double period;      /* longest register-to-register path, setup included */
    int    global;      /* the registers take it from a global clock */
    int    array;       /* ... or through a product term */
    int    sub;         /* TM_SUB_* of the pads the paths go through */
} TmClockRoot;

static void tm_write_registers(FILE *f, TmCtx *c)
{
    const FitTimingParams *p = c->p;
    TmClockRoot *roots = util_calloc((size_t)c->n_launch, sizeof *roots);
    int w_name = 8, w_clk = 5;
    int pass, mc, l, any = 0;

    for (pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            fprintf(f, "\nRegisters\n");
            tm_line(f, "%-4s %-*s %-4s %-*s %-6s %6s %6s %s", "MC", w_name, "Register", "Type", w_clk, "Clock",
                    "Kind", "tSU", "tH", "data");
        }
        for (mc = 1; mc <= g_dev->n_macrocells; mc++) {
            TmCell *cell = &c->cells[mc];
            TmVec *d, *ce, *clk;
            double su_r, h_r, t_clk_lo = 0, t_clk_hi = 0, t_d = 0, t_ce = 0, e_d = 0, e_ce = 0;
            double t_su = 0, t_h = 0;
            int l_clk = -1, l_d = -1, l_ce = -1, m_d = -1, m_ce = -1, l_data = -1;
            int h_clk, h_su = 0, h_h = 0, sub;
            const char *clock;
            char b1[16], b2[16], mcname[16];

            if (cell->slot == NULL || !cell->has_reg)
                continue;
            d = tm_get(c, mc, Q_D);
            ce = tm_get(c, mc, Q_CE);
            clk = tm_get(c, mc, Q_CLK);
            su_r = cell->fastin ? p->t_fsu : p->t_su;
            h_r = cell->fastin ? p->t_fh : p->t_h;
            h_clk = tm_earliest(c, clk, TM_COMB, &t_clk_lo, &l_clk);
            tm_worst(c, clk, TM_COMB, &t_clk_hi, &l_clk);
            sub = d->sub | ce->sub | clk->sub;
            clock = tm_clock_name(c, cell);
            if (h_clk) {
                int hd = tm_worst(c, d, TM_COMB, &t_d, &l_d);
                int hce = tm_worst(c, ce, TM_COMB, &t_ce, &l_ce);
                if (hd || hce) {
                    h_su = 1;
                    if (hd && (!hce || t_d + su_r >= t_ce + p->t_su)) {
                        t_su = t_d + su_r - t_clk_lo;
                        l_data = l_d;
                    } else {
                        t_su = t_ce + p->t_su - t_clk_lo;
                        l_data = l_ce;
                    }
                }
                hd = tm_earliest(c, d, TM_COMB, &e_d, &m_d);
                hce = tm_earliest(c, ce, TM_COMB, &e_ce, &m_ce);
                if (hd || hce) {
                    double e = hd && (!hce || e_d <= e_ce) ? e_d : e_ce;
                    h_h = 1;
                    t_h = t_clk_hi + h_r - e;
                    if (t_h < 0)
                        t_h = 0;
                }
                /* register-to-register paths of each clock pin */
                for (l = 0; l < c->n_launch && pass == 1; l++) {
                    double clk_lo = clk->lo[TM_COMB * c->n_launch + l];
                    double d_hi = d->hi[TM_CLK * c->n_launch + l];
                    double ce_hi = ce->hi[TM_CLK * c->n_launch + l];
                    double per = TM_NONE_HI;
                    if (!tm_has(clk->hi[TM_COMB * c->n_launch + l]))
                        continue;
                    if (tm_has(d_hi))
                        per = d_hi + su_r - clk_lo;
                    if (tm_has(ce_hi) && ce_hi + p->t_su - clk_lo > per)
                        per = ce_hi + p->t_su - clk_lo;
                    if (!tm_has(per))
                        continue;
                    if ((!roots[l].global && !roots[l].array) || per > roots[l].period)
                        roots[l].period = per;
                    roots[l].sub |= sub;
                    if (cell->slot->clk_src >= 8 && cell->slot->clk_src <= 10)
                        roots[l].global = 1;
                    else
                        roots[l].array = 1;
                    any = 1;
                }
            }
            if (pass == 0) {
                w_name = tm_max(w_name, (int)strlen(tm_reg_name(cell)));
                w_clk = tm_max(w_clk, (int)strlen(clock));
                continue;
            }
            if (h_su)
                c->slow_na |= sub;
            snprintf(mcname, sizeof mcname, "%d", mc);
            tm_line(f, "%-4s %-*s %-4s %-*s %-6s %6s %6s %s", mcname, w_name, tm_reg_name(cell), tm_type_text(cell),
                    w_clk, clock, tm_clock_kind(cell), tm_fmt(b1, sizeof b1, h_su, t_su, sub),
                    tm_fmt(b2, sizeof b2, h_h, t_h, 0), l_data >= 0 ? tm_launch_name(c, l_data) : "-");
        }
    }

    fprintf(f, "\nClock frequency\n");
    if (!any) {
        fprintf(f, "No register-to-register path.\n");
    } else {
        for (l = 0; l < c->n_launch; l++) {
            double limit = 0, period;
            if (roots[l].global == 0 && roots[l].array == 0)
                continue;
            if (roots[l].global && timing_given(p->t_ch) && timing_given(p->t_cl))
                limit = p->t_ch + p->t_cl;
            if (roots[l].array && timing_given(p->t_ach) && timing_given(p->t_acl)
                && p->t_ach + p->t_acl > limit)
                limit = p->t_ach + p->t_acl;
            period = roots[l].period > limit ? roots[l].period : limit;
            fprintf(f, "%s (%s): register to register %.1f%s ns, minimum clock period %.1f%s ns, fMAX %.1f MHz%s\n",
                    tm_launch_name(c, l), roots[l].global ? (roots[l].array ? "global and PT" : "global") : "PT",
                    roots[l].period, tm_mark(roots[l].sub), period, tm_mark(roots[l].sub), 1000.0 / period,
                    roots[l].sub & TM_SUB_SLOW ? " or less" : "");
            c->slow_na |= roots[l].sub;
        }
    }
    free(roots);
}

/* the external limits of the grade, and those that the internal
 * parameters add up to less than */
static const char *tm_vccio_text(enum FitTimingVccio vccio);

static void tm_write_limits(FILE *f, const FitTimingGrade *g, enum FitTimingVccio vccio, int be)
{
    const FitTimingParams *p = &g->p;
    double od = timing_output_delay(p, vccio, 1);
    double data = p->t_in + p->t_uim + p->t_lad;
    struct { const char *name; double model, limit; } sums[5];
    int n = 0, i, below = 0;

    fprintf(f, "Data sheet limits (-%d): tPD1 %.1f, tSU %.1f, tH %.1f, tCOP %.1f, "
            "tASU %.1f, tAH %.1f, tACOP %.1f", g->ns, p->x_pd1, p->x_su, p->x_h,
            p->x_cop, p->x_asu, p->x_ah, p->x_acop);
    if (timing_given(p->x_fmax))
        fprintf(f, ", fMAX %.1f MHz", p->x_fmax);
    fprintf(f, "\n");
    if (!timing_given(od))
        return;
    sums[n].name = "tPD1", sums[n].model = data + p->t_comb + od, sums[n++].limit = p->x_pd1;
    sums[n].name = "tSU", sums[n].model = data + p->t_su - p->t_in - p->t_glob, sums[n++].limit = p->x_su;
    sums[n].name = "tCOP", sums[n].model = p->t_in + p->t_glob + p->t_rd + od, sums[n++].limit = p->x_cop;
    sums[n].name = "tASU", sums[n].model = data + p->t_su - p->t_in - p->t_uim - p->t_ic, sums[n++].limit = p->x_asu;
    sums[n].name = "tACOP", sums[n].model = p->t_in + p->t_uim + p->t_ic + p->t_rd + od, sums[n++].limit = p->x_acop;
    for (i = 0; i < n; i++) {
        if (sums[i].model >= sums[i].limit - 0.05)
            continue;
        if (!below && be)
            fprintf(f, "In this grade the internal parameters at VCCIO %s V add up to less: ",
                    tm_vccio_text(vccio));
        else if (!below)
            fprintf(f, "In this grade the internal parameters add up to less: ");
        fprintf(f, below ? ", %s %.1f" : "%s %.1f", sums[i].name, sums[i].model);
        below = 1;
    }
    if (below)
        fprintf(f, ";\nthe limits above are the guaranteed values.\n");
}

static const char *tm_vccio_text(enum FitTimingVccio vccio)
{
    static const char *const text[FIT_VCCIO_N] = { "?", "5.0", "3.3", "2.5", "1.8", "1.5" };

    return vccio >= FIT_VCCIO_50 && vccio < FIT_VCCIO_N ? text[vccio] : "?";
}

/* "2.0" or "n/a" */
static const char *tm_param_text(char *buf, size_t n, double t)
{
    if (timing_given(t))
        snprintf(buf, n, "%.1f", t);
    else
        snprintf(buf, n, "n/a");
    return buf;
}

/* BE: the input buffer adders and the output buffers of the two banks */
static void tm_write_be_buffers(FILE *f, const FitTimingDevice *dev, const FitTimingParams *p)
{
    enum FitTimingVccio bank[2];
    char b1[16], b2[16], b3[16], b4[16], b5[16];
    int i, missing = 0;

    fprintf(f, "Input buffer : tIN %.1f, tIO %.1f", p->t_in, p->t_io);
    if (timing_given(p->t_sch))
        fprintf(f, "; Schmitt trigger + tSCH %.1f", p->t_sch);
    if (timing_given(p->t_sstl_iad))
        fprintf(f, "; SSTL input + %.1f", p->t_sstl_iad);
    fprintf(f, " ns\n");
    bank[0] = tm_bank_vccio(g_opt.voltage_a);
    bank[1] = tm_bank_vccio(g_opt.voltage_b);
    fprintf(f, "Output buffer: bank A VCCIO %s V, bank B VCCIO %s V (voltage_level_A, voltage_level_B)\n",
            tm_vccio_text(bank[0]), tm_vccio_text(bank[1]));
    for (i = 0; i < 2; i++) {
        double od = timing_output_delay(p, bank[i], 1), zx = timing_enable_delay(p, bank[i], 1);
        double ods = timing_output_delay(p, bank[i], 0), zxs = timing_enable_delay(p, bank[i], 0);
        if (i == 1 && bank[1] == bank[0])
            break;
        missing |= !timing_given(od) || !timing_given(zx) || !timing_given(ods) || !timing_given(zxs);
        fprintf(f, "               %s: fast slew tOD %s, tZX %s; slow slew tOD %s, tZX %s; tXZ %s ns\n",
                bank[1] == bank[0] ? "banks A, B" : i == 0 ? "bank A" : "bank B",
                tm_param_text(b1, sizeof b1, od), tm_param_text(b2, sizeof b2, zx),
                tm_param_text(b3, sizeof b3, ods), tm_param_text(b4, sizeof b4, zxs),
                tm_param_text(b5, sizeof b5, p->t_xz));
    }
    if (missing)
        fprintf(f, "               n/a: not in the data sheet; the VCCIO %s V delay is used (marked ~)\n",
                tm_vccio_text(dev->vccio));
    fprintf(f, "               slow slew is the low drive option");
    if (timing_given(p->t_sso[FIT_VCCIO_18]))
        fprintf(f, "; its tOD includes tSSO");
    fprintf(f, "\n");
    if (g_opt.timing_vccio != 0)
        fprintf(f, "               timing_vccio does not apply: the bank voltages are the I/O supplies\n");
}

/* the technology line: which data sheet, and why */
static void tm_write_tech(FILE *f, enum FitTimingTech tech)
{
    if (tech == FIT_TECH_BE) {
        fprintf(f, "Technology   : BE (1.8 V core), from -tech\n");
    } else if (tech == FIT_TECH_ASV) {
        fprintf(f, "Technology   : ASV (3.3 V), from -tech\n");
    } else if (FIT_EXT) {
        fprintf(f, "Technology   : AS (5 V); -tech ATF%sASV selects the ASV (3.3 V) part\n", g_family);
    } else {
        fprintf(f, "Technology   : AS (5 V) assumed; the legacy mode cannot tell an ASV part.\n"
                   "               The extended mode times one with -tech ATF%sASV.\n", g_family);
    }
}

/* ------------------------------------------------------------------ */
/* The model of the fitted design                                      */
/* ------------------------------------------------------------------ */

struct FitTiming {
    enum FitTimingTech tech;
    const FitTimingDevice *dev;
    const FitTimingGrade *grade;
    int exact;                  /* the grade is the one tPD asked for */
    enum FitTimingVccio vccio;  /* AS, ASV: the I/O supply; BE: the reference */
    enum FitTimingVccio asked;  /* AS, ASV: timing_vccio, else the device's */
    TmCtx *c;
    char text[96];
};

FitTiming *timing_open(FitEntity *ent, FitList *slots, FitList *uim)
{
    enum FitTimingTech tech = timing_current_tech();
    const FitTimingDevice *dev = timing_device(g_dev_desc->id, tech);
    FitTiming *t;
    int n;

    if (dev == NULL)
        return NULL;
    t = util_calloc(1, sizeof *t);
    t->tech = tech;
    t->dev = dev;
    t->grade = timing_grade(dev, g_opt.tpd_ns, &t->exact);
    if (tech == FIT_TECH_BE) {
        t->vccio = t->asked = dev->vccio;
    } else {
        /* the I/O supply: timing_vccio, else the device's; one the data sheet
         * gives no output delays for falls back to the other */
        t->asked = g_opt.timing_vccio != 0 ? (enum FitTimingVccio)g_opt.timing_vccio : dev->vccio;
        t->vccio = t->asked;
        if (!timing_given(timing_output_delay(&t->grade->p, t->vccio, 1)))
            t->vccio = t->vccio == FIT_VCCIO_33 ? FIT_VCCIO_50 : FIT_VCCIO_33;
    }
    t->c = util_calloc(1, sizeof *t->c);
    tm_init(t->c, ent, dev, &t->grade->p, t->vccio, slots, uim);
    n = snprintf(t->text, sizeof t->text, "%s-%d, ", dev->name, t->grade->ns);
    if (tech == FIT_TECH_BE)
        snprintf(t->text + n, sizeof t->text - (size_t)n, "VCCIO %s V (bank A), %s V (bank B)",
                 tm_vccio_text(t->c->bank[0]), tm_vccio_text(t->c->bank[1]));
    else
        snprintf(t->text + n, sizeof t->text - (size_t)n, "VCCIO %s V", tm_vccio_text(t->vccio));
    return t;
}

void timing_close(FitTiming **ref)
{
    if (*ref == NULL)
        return;
    tm_free((*ref)->c);
    free((*ref)->c);
    free(*ref);
    *ref = NULL;
}

const FitTimingParams *timing_params(const FitTiming *t)
{
    return &t->grade->p;
}

const char *timing_model_text(const FitTiming *t)
{
    return t->text;
}

void timing_cell_delays(FitTiming *t, int mc, FitTimingCell *d)
{
    if (mc < 1 || mc > g_dev->n_macrocells) {
        memset(d, 0, sizeof *d);
        return;
    }
    tm_cell_delays(t->c, &t->c->cells[mc], d);
}

double timing_input_delay(FitTiming *t, const FitSlot *s)
{
    return tm_in(t->c, s);
}

double timing_uim_delay(const FitTiming *t)
{
    return t->c->p->t_uim;
}

double timing_global_delay(const FitTiming *t)
{
    return t->c->p->t_glob;
}

void timing_write_report(FILE *f, FitEntity *ent, FitList *slots, FitList *uim)
{
    enum FitTimingTech tech = timing_current_tech();
    FitTiming *t = timing_open(ent, slots, uim);
    const FitTimingDevice *dev;
    const FitTimingGrade *grade;
    enum FitTimingVccio vccio, asked, other;
    char b1[16], b2[16], b3[16], b4[16], b5[16];
    TmCtx *c;
    int i;

    fprintf(f, "\n\n** Path Delays **\n\n");
    if (t == NULL) {
        static const char *const techs[] = { "AS", "ASV", "BE" };
        fprintf(f, "Timing data for ATF%s%s is not available yet.\n", g_family, techs[tech]);
        return;
    }
    dev = t->dev;
    grade = t->grade;
    fprintf(f, "Timing model : %s, speed grade -%d", dev->name, grade->ns);
    if (g_opt.tpd_ns == 0) {
        fprintf(f, " (the fastest; -str tPD N selects grade -N)");
    } else if (!t->exact) {
        fprintf(f, " (the fastest; tPD %d is not a grade of the device, grades:", g_opt.tpd_ns);
        for (i = 0; i < dev->n_grades; i++)
            fprintf(f, " -%d", dev->grades[i].ns);
        fprintf(f, ")");
    }
    fprintf(f, "\n");
    tm_write_tech(f, tech);

    vccio = t->vccio;
    if (tech == FIT_TECH_BE) {
        tm_write_be_buffers(f, dev, &grade->p);
    } else {
        asked = t->asked;
        other = vccio == FIT_VCCIO_33 ? FIT_VCCIO_50 : FIT_VCCIO_33;
        fprintf(f, "Output buffer: VCCIO %s V", tm_vccio_text(vccio));
        if (vccio != asked)
            fprintf(f, " (the data sheet gives no output delays for VCCIO %s V)", tm_vccio_text(asked));
        else if (g_opt.timing_vccio == 0 && timing_given(timing_output_delay(&grade->p, other, 1)))
            fprintf(f, " assumed (-str timing_vccio %s selects %s V)", tm_vccio_text(other),
                    tm_vccio_text(other));
        fprintf(f, "\n               fast slew tOD %s, tZX %s; slow slew tOD %s, tZX %s; tXZ %s ns\n",
                tm_param_text(b1, sizeof b1, timing_output_delay(&grade->p, vccio, 1)),
                tm_param_text(b2, sizeof b2, timing_enable_delay(&grade->p, vccio, 1)),
                tm_param_text(b3, sizeof b3, timing_output_delay(&grade->p, vccio, 0)),
                tm_param_text(b4, sizeof b4, timing_enable_delay(&grade->p, vccio, 0)),
                tm_param_text(b5, sizeof b5, grade->p.t_xz));
    }
    tm_write_limits(f, grade, vccio, tech == FIT_TECH_BE);
    fprintf(f, "The delays follow the internal timing model of the data sheet: worst-case\n"
               "estimates in ns, summed along the paths of the fitted design.\n");

    c = t->c;
    tm_write_outputs(f, c);
    tm_write_registers(f, c);
    if (c->slow_na & TM_SUB_SLOW)
        fprintf(f, "\n+ : the path ends at or passes through a slow-slew pad.  The data sheet gives no\n"
                   "slow-slew output delay for this grade; the value uses the fast-slew delay and\n"
                   "the actual delay is longer.\n");
    if (c->slow_na & TM_SUB_VCCIO)
        fprintf(f, "\n~ : the path ends at or passes through a pad in a bank whose VCCIO the data\n"
                   "sheet gives no delay of that output buffer for; the value uses the delay at\n"
                   "VCCIO %s V.\n", tm_vccio_text(c->ref));
    fprintf(f, "\ntPD: input to output through logic only.  tCO: clock input to output.\n"
               "tAO: asynchronous reset or preset input to output.  tOE, tOD: output enable\n"
               "input to output enabled, disabled.  tSU, tH: data or clock enable inputs\n"
               "against the clock input of the register.  - : no such path.\n");
    timing_close(&t);
}

double timing_worst_delay(FitEntity *ent, FitList *slots, FitList *uim)
{
    FitTiming *t = timing_open(ent, slots, uim);
    const FitTimingParams *p;
    double worst = -1, v;
    TmCtx *c;
    int mc, l;

    if (t == NULL)
        return -1;
    c = t->c;
    p = c->p;
    for (mc = 1; mc <= g_dev->n_macrocells; mc++) {
        TmCell *cell = &c->cells[mc];
        FitSlot *s = cell->slot;

        if (s == NULL)
            continue;
        if (!tm_is_free(s->signal) && s->fct_id != 0 && s->oe_src != 0x12 && !cell->fastin
            && tm_worst(c, tm_get(c, mc, Q_PAD), TM_CLASSES, &v, &l) && v > worst)
            worst = v;
        if (!cell->has_reg)
            continue;
        if (tm_worst(c, tm_get(c, mc, Q_D), TM_CLASSES, &v, &l)
            && v + (cell->fastin ? p->t_fsu : p->t_su) > worst)
            worst = v + (cell->fastin ? p->t_fsu : p->t_su);
        if (tm_worst(c, tm_get(c, mc, Q_CE), TM_CLASSES, &v, &l) && v + p->t_su > worst)
            worst = v + p->t_su;
    }
    timing_close(&t);
    return worst;
}
