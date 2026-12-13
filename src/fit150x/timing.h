/*
 * timing.h - delay model of the ATF1502 / ATF1504 / ATF1508 fitter.
 *
 * The parameters are those of the internal timing model of the data
 * sheets (input, switch matrix, logic array, register and output delays),
 * one table per device and technology with one column per speed grade.
 * timing.c sums them along the paths of the fitted design; the .fit report
 * prints the worst pin-to-pin delays (timing_write_report).  The same
 * tables and path rules are meant for netlist and SDF writers.
 *
 * A parameter the data sheet does not give is FIT_T_NA.
 */
#ifndef FIT150X_TIMING_H
#define FIT150X_TIMING_H

#include <stdio.h>

#include "fit_types.h"

#define FIT_T_NA (-1.0)

/* The I/O supply of an output buffer: 5.0 V and 3.3 V for the AS and ASV
 * parts, the bank voltages 3.3, 2.5, 1.8 and 1.5 V for the BE parts. */
enum FitTimingVccio {
    FIT_VCCIO_50 = 1, FIT_VCCIO_33 = 2, FIT_VCCIO_25 = 3, FIT_VCCIO_18 = 4, FIT_VCCIO_15 = 5,
    FIT_VCCIO_N = 6
};

/* Internal parameters of one speed grade, in ns (maximum values; t_h and
 * t_fh are minimum values). */
typedef struct FitTimingParams {
    double t_in;        /* input pad and buffer delay (dedicated inputs) */
    double t_io;        /* I/O input pad and buffer delay */
    double t_fin;       /* fast input delay (I/O pin to register) */
    double t_sexp;      /* foldback term delay */
    double t_pexp;      /* cascade logic delay, per macrocell step */
    double t_lad;       /* logic array delay */
    double t_lac;       /* logic control delay (product-term reset, preset) */
    double t_ioe;       /* internal output enable delay (product-term OE) */
    /* output buffer and pad delay (tOD) and output buffer enable delay
     * (tZX) by VCCIO (FIT_VCCIO_*), fast slew (high drive) and slow slew
     * (low drive); t_sso is added to the slow-slew tOD where it is given */
    double t_od[FIT_VCCIO_N];
    double t_od_slow[FIT_VCCIO_N];
    double t_sso[FIT_VCCIO_N];
    double t_zx[FIT_VCCIO_N];
    double t_zx_slow[FIT_VCCIO_N];
    double t_xz;        /* output buffer disable delay */
    double t_su;        /* register setup time */
    double t_h;         /* register hold time */
    double t_fsu;       /* register setup time of the fast input */
    double t_fh;        /* register hold time of the fast input */
    double t_rd;        /* register delay (clock to register output) */
    double t_comb;      /* combinational delay (macrocell output, no register) */
    double t_ic;        /* array clock delay (product-term clock) */
    double t_en;        /* register enable time (product-term clock enable) */
    double t_glob;      /* global control delay (global clock, clear, OE) */
    double t_pre;       /* register preset time */
    double t_clr;       /* register clear time */
    double t_uim;       /* switch matrix delay */
    double t_rpa;       /* reduced-power adder (t_lad, t_lac, t_ic, t_sexp;
                           t_en where the device says so) */
    double t_sch;       /* Schmitt trigger added delay (input buffers, BE) */
    double t_sstl_iad;  /* SSTL input delay adder (BE) */
    double t_ch, t_cl;  /* global clock high and low time (minimum) */
    double t_ach, t_acl; /* array clock high and low time (minimum) */
    /* external parameters, for the report and the checks of the tables */
    double x_pd1;       /* input or feedback to non-registered output */
    double x_su;        /* global clock setup time */
    double x_h;         /* global clock hold time */
    double x_cop;       /* global clock to output delay */
    double x_asu;       /* array clock setup time */
    double x_ah;        /* array clock hold time */
    double x_acop;      /* array clock output delay */
    double x_fmax;      /* maximum clock frequency, MHz */
} FitTimingParams;

typedef struct FitTimingGrade {
    int ns;             /* speed grade: the -N of the part number */
    FitTimingParams p;
} FitTimingGrade;

enum FitTimingTech { FIT_TECH_AS = 0, FIT_TECH_ASV = 1, FIT_TECH_BE = 2 };

typedef struct FitTimingDevice {
    enum FitDevice device;
    enum FitTimingTech tech;
    const char *name;               /* "ATF1502AS(L)" */
    enum FitTimingVccio vccio;      /* AS, ASV: the I/O supply the delays are
                                       taken for unless timing_vccio names one.
                                       BE: the supply the external limits are
                                       compared at, and whose delays stand in
                                       for those a bank voltage lacks */
    int rpa_en;                     /* tRPA also adds to tEN */
    const FitTimingGrade *grades;   /* fastest first */
    int n_grades;
} FitTimingDevice;

/* The table of a device and technology, NULL when there is none yet. */
const FitTimingDevice *timing_device(enum FitDevice device, enum FitTimingTech tech);

/* The speed grade `ns` of the table, or its fastest grade when ns is 0 or
 * names no grade of the table (*exact is then 0). */
const FitTimingGrade *timing_grade(const FitTimingDevice *dev, int ns, int *exact);

/* Output buffer delays of one output: `fast` is the slew rate.  The
 * returned value is FIT_T_NA when the data sheet gives none.  The slow-slew
 * output delay includes tSSO where the data sheet gives one. */
double timing_output_delay(const FitTimingParams *p, enum FitTimingVccio vccio, int fast);
double timing_enable_delay(const FitTimingParams *p, enum FitTimingVccio vccio, int fast);

/* The technology of the current run: ASV or BE when -tech (or PROPERTY
 * ATMEL tech) of the extended mode names it, AS otherwise.  The legacy
 * mode has no technology option and is always AS. */
enum FitTimingTech timing_current_tech(void);

/* The timing model of the fitted design: the table, speed grade and I/O
 * supplies of the current run, and the delays of the elements of each
 * macrocell.  The path delay report adds these up along the paths of the
 * design; the SDF writer (simout.c) gives them to the elements of the
 * netlist, so that the two agree. */
typedef struct FitTiming FitTiming;

/* The delays of the elements of one macrocell, in ns.  A product term
 * takes the delay of what it drives. */
typedef struct FitTimingCell {
    double pt_sum;      /* into the sum, the XOR gate or the register: tLAD (+ tRPA) */
    double pt_clock;    /* clock term: tIC (+ tRPA) */
    double pt_reset;    /* reset or preset term: tLAC (+ tRPA) */
    double pt_ce;       /* clock enable term: tEN (+ tRPA where the device says so) */
    double pt_oe;       /* output enable term: tIOE */
    double foldback;    /* foldback term on the foldback bus: tSEXP (+ tRPA) */
    double cascade;     /* each step of a cascade: tPEXP */
    double comb;        /* combinational output: tCOMB */
    double fin;         /* fast input path to the register: tFIN */
    double clk_q;       /* clock to register output, latch data to output: tRD */
    double clr_q;       /* reset to register output: tCLR */
    double pre_q;       /* preset to register output: tPRE */
    double setup, hold; /* register data against the clock: tSU, tH (fast input tFSU, tFH) */
    double ce_setup, ce_hold;   /* clock enable against the clock: tSU, tH */
    double od;          /* output buffer: tOD of the pad's slew and supply */
    double zx, xz;      /* output enable, disable: tZX, tXZ */
    int od_sub, zx_sub; /* the stand-ins od and zx use (the marks of the report) */
} FitTimingCell;

/* The timing model of the fitted design (see timing_write_report for the
 * arguments); NULL when there is no table for the device and technology. */
FitTiming *timing_open(FitEntity *ent, FitList *slots, FitList *uim);
void timing_close(FitTiming **ref);

/* The parameters of the speed grade in use. */
const FitTimingParams *timing_params(const FitTiming *t);

/* "ATF1502AS(L)-7, VCCIO 3.3 V": the table, grade and supplies in use. */
const char *timing_model_text(const FitTiming *t);

/* The delays of the elements of macrocell `mc` (1-based). */
void timing_cell_delays(FitTiming *t, int mc, FitTimingCell *d);

/* The input buffer of the pin of slot `s`: tIN or tIO, and the Schmitt
 * trigger and SSTL adders of a BE part. */
double timing_input_delay(FitTiming *t, const FitSlot *s);

/* The switch matrix (tUIM) and global clock, clear and OE drivers (tGLOB). */
double timing_uim_delay(const FitTiming *t);
double timing_global_delay(const FitTiming *t);

/* "Path Delays" section of the .fit report for the fitted design: the
 * fuse image g_jed_map, the placement `slots` (g_fit_slots) and the
 * routing `uim` (g_fit_uim_slots).  Starts with two line ends and ends
 * with one. */
void timing_write_report(FILE *f, FitEntity *ent, FitList *slots, FitList *uim);

/* The longest path of the fitted design in ns: the latest arrival at an
 * output pin (tPD, tCO, tAO) or, with the setup time, at the data or clock
 * enable of a register.  -1 without a timing model of the device. */
double timing_worst_delay(FitEntity *ent, FitList *slots, FitList *uim);

#endif /* FIT150X_TIMING_H */
