/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * main.c - command line of xc95fit, the fitter for the XC9500XL CPLDs.
 *
 *   xc95fit <design.pla>             fit a design (cupl starts it so) and
 *                                    write its JEDEC file and fit report
 *   xc95fit -map <design> [-o <file>] write the mapped netlist of a design
 *                                    (a PLA, or EDIF from Yosys)
 *   xc95fit -config <file> [-o <jed>] write the JEDEC file of a
 *                                    configuration (xc95_cfgtext.c)
 *   xc95fit -dump <jed> [-p <part>] [-o <file>]
 *                                    write the configuration of a JEDEC
 *                                    file in the text form
 *   xc95fit -timing <jed> [-p <part>] [-str tPD <n>] [-o <file>]
 *                                    write the path delays of a JEDEC file
 *
 * The part of -dump and -timing comes from -p, else from the "N DEVICE"
 * note of the map, else from the fuse count (then the package is unknown).
 */
#include "xc95_cfg.h"
#include "xc95_net.h"
#include "xc95_min.h"
#include "xc95_place.h"
#include "xc95_simout.h"
#include "xc95_timing.h"
#include "cli.h"
#include "jedread.h"
#include "locate.h"

#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FUSECRAFT_VERSION
#define FUSECRAFT_VERSION "unknown"
#endif

static void usage(FILE *fp)
{
    fprintf(fp,
            "usage: xc95fit <design.pla|design.edf> [-p <part>] [-o <file.jed>] [options]\n"
            "       xc95fit -config <configuration> [-o <file.jed>]\n"
            "       xc95fit -dump <file.jed> [-p <part>] [-o <configuration>]\n"
            "       xc95fit -timing <file.jed> [-p <part>] [-str tPD <n>] [-o <file>]\n"
            "       xc95fit -map <design.pla|design.edf> [-p <part>] [-o <file>]\n"
            "\n"
            "Fitter for the Xilinx XC9500XL CPLDs (XC9536XL, XC9572XL, XC95144XL,\n"
            "XC95288XL) and XC9500 CPLDs (XC9536, XC9572, XC95108, XC95144, XC95216,\n"
            "XC95288). It fits a design (the PLA cupl writes, or EDIF from Yosys)\n"
            "and writes its JEDEC fuse map and a fit report (.fit) next to it; the\n"
            "part comes from the design or -p (xc95144xltq100). -config writes the\n"
            "fuse map of a device configuration, -dump the configuration of a fuse\n"
            "map, -timing its path delays, -map the design mapped to macrocells.\n"
            "\n"
            "Mapping options:\n"
            "  -optimize speed|density  collapse logic whenever it fits a macrocell\n"
            "                           (speed), or only when it saves macrocells\n"
            "  -pterms <n>              most product terms of one function (36)\n"
            "  -inputs <n>              most inputs of one function (54; XC9500: 36)\n"
            "  -extract                 take logic that functions share out into nodes of\n"
            "                           its own (without it a fit does so where that is\n"
            "                           better)\n"
            "  -nocheck                 do not compare the result with the design\n"
            "  -nouim                   XC9500: no wired ANDs of macrocell outputs and no\n"
            "                           output enables on the interconnect (gated buried\n"
            "                           nodes become logic)\n"
            "\n"
            "Placement options (also PROPERTY xilinx { name = value } in the design):\n"
            "  -spread, -str spread ON  spread the logic over the function blocks, leaving\n"
            "                           room in each for later changes, instead of packing\n"
            "                           it into as few blocks as possible\n"
            "\n"
            "Timing options (also PROPERTY xilinx { name = value } in the design):\n"
            "  -str timing_report ON    add the path delays to the fit report\n"
            "  -str tPD <n>             speed grade -n of the path delays (default:\n"
            "                           the grade of the part name, else the fastest)\n"
            "  -str Verilog_sim sdf|Verilog|OFF\n"
            "                           write a Verilog netlist (.vo) of the fitted\n"
            "                           device, with sdf also its delays (.sdo)\n"
            "  -str timing_netlist ON   the same as -str Verilog_sim sdf\n");
}

static FILE *open_output(const char *name, const char *mode)
{
    if (!name || !strcmp(name, "-")) return stdout;
    FILE *fp = fopen(name, mode);
    if (!fp) fprintf(stderr, "xc95fit: cannot write %s\n", name);
    return fp;
}

static int close_output(FILE *fp, const char *name)
{
    int ok = !ferror(fp);
    if (fp != stdout) ok = fclose(fp) == 0 && ok;
    else ok = fflush(fp) == 0 && ok;
    if (!ok) fprintf(stderr, "xc95fit: error writing %s\n", name ? name : "output");
    return ok;
}

/* A JEDEC file is written as "<name>.new" and replaces <name> only when
 * everything went well, so that a run that fails leaves an existing file
 * as it was; NULL for standard output */
static char *temp_name(const char *name)
{
    if (!name || !strcmp(name, "-")) return NULL;
    size_t n = strlen(name);
    char *temp = malloc(n + sizeof(".new"));
    if (!temp) exit(2);
    memcpy(temp, name, n);
    memcpy(temp + n, ".new", sizeof(".new"));
    return temp;
}

static int finish_output(char *temp, int created, const char *name, int ok)
{
    if (temp) {
        if (ok && fusecraft_replace_file(temp, name) != 0) {
            fprintf(stderr, "xc95fit: cannot write %s\n", name);
            ok = 0;
        }
        if (!ok && created) fusecraft_discard_temp(temp, stderr);
        free(temp);
    }
    return ok;
}

/* "<base>.jed" for "<base>.<ext>" */
static char *jed_name(const char *input)
{
    size_t n = strlen(input);
    const char *dot = strrchr(input, '.');
    const char *slash = strrchr(input, '/');
    if (dot && (!slash || dot > slash)) n = (size_t)(dot - input);
    char *name = malloc(n + 5);
    if (!name) return NULL;
    memcpy(name, input, n);
    strcpy(name + n, ".jed");
    return name;
}

static int write_config_jed(const char *config, const char *output)
{
    char err[300];
    static Xc95Config cfg;
    FILE *fp = fopen(config, "r");
    if (!fp) {
        fprintf(stderr, "xc95fit: cannot read %s\n", config);
        return 2;
    }
    int ok = xc95_cfg_read(fp, config, &cfg, err, sizeof(err));
    fclose(fp);
    if (!ok) {
        fprintf(stderr, "xc95fit: %s\n", err);
        return 2;
    }
    uint8_t *fuses = malloc((size_t)cfg.device->n_fuses);
    if (!fuses) {
        fprintf(stderr, "xc95fit: out of memory\n");
        return 2;
    }
    if (!xc95_cfg_encode(&cfg, fuses, err, sizeof(err))) {
        fprintf(stderr, "xc95fit: %s: %s\n", config, err);
        free(fuses);
        return 2;
    }
    char *name = output ? NULL : jed_name(config);
    const char *target = output ? output : name;
    char *temp = temp_name(target);
    FILE *out = target ? open_output(temp ? temp : target, "wb") : NULL;
    int created = out != NULL;
    ok = out && xc95_jed_write(out, &cfg, fuses, "xc95fit " FUSECRAFT_VERSION);
    ok = out && close_output(out, target) && ok;
    ok = finish_output(temp, created, target, ok);
    free(name);
    free(fuses);
    return ok ? 0 : 2;
}

static XTiming *timing_model(const XNet *net, const XPlace *pl, const Xc95Config *cfg, int grade);
static const char *str_value(const char *name);
static int speed_grade_of(const char *tpd, const char *part, const Xc95Device *d, char *err, size_t size);

/* -dump, and -timing: the path delays of a fuse map */
static int dump_jed(const char *input, const char *part, const char *output, int timing)
{
    char err[300];
    static Xc95Config cfg;
    jed_map_t map;
    FILE *fp = fopen(input, "rb");
    if (!fp) {
        fprintf(stderr, "xc95fit: cannot read %s\n", input);
        return 2;
    }
    int ok = jed_read(fp, &map, err, sizeof(err));
    fclose(fp);
    if (!ok) {
        fprintf(stderr, "xc95fit: %s: %s\n", input, err);
        return 2;
    }
    char named[64] = "";
    for (size_t i = 0; !part && i < map.nfields; i++)
        if (!strncmp(map.fields[i], "N DEVICE ", 9)) {
            snprintf(named, sizeof(named), "%s", map.fields[i] + 9);
            part = named;
        }
    if (!part) {
        const Xc95Device *ds[2];
        int n = xc95_devices_by_fuses(map.nfuses, ds, 2);
        if (n == 1) part = ds[0]->name;
        if (n > 1) {
            fprintf(stderr, "xc95fit: %s: %lu fuses: %s or %s; name the part with -p\n", input,
                    map.nfuses, ds[0]->name, ds[1]->name);
            jed_free(&map);
            return 2;
        }
    }
    if (!part) {
        fprintf(stderr, "xc95fit: %s: %lu fuses: not an XC9500XL or XC9500 fuse map\n", input,
                map.nfuses);
        jed_free(&map);
        return 2;
    }
    ok = xc95_cfg_init(&cfg, part, err, sizeof(err));
    if (ok && (unsigned long)cfg.device->n_fuses != map.nfuses) {
        snprintf(err, sizeof(err), "%lu fuses, but %s has %d", map.nfuses, part,
                 cfg.device->n_fuses);
        ok = 0;
    }
    if (!ok) {
        fprintf(stderr, "xc95fit: %s: %s\n", input, err);
        jed_free(&map);
        return 2;
    }
    xc95_cfg_decode(&cfg, map.fuses);
    jed_free(&map);
    if (timing && !cfg.package) {
        fprintf(stderr, "xc95fit: %s: the package is not known; name the part with -p\n", input);
        return 2;
    }
    XTiming *t = NULL;
    if (timing) {
        int grade = speed_grade_of(str_value("tPD"), part, cfg.device, err, sizeof(err));
        if (grade < 0) {
            fprintf(stderr, "xc95fit: %s: %s\n", input, err);
            return 2;
        }
        if (!(t = timing_model(NULL, NULL, &cfg, grade))) return 2;
    }
    FILE *out = open_output(output, "w");
    if (t) {
        if (out) {
            fprintf(out, "Path delays of %s (%s)\n", input, part);
            xc95_timing_report(out, t);
        }
        xc95_timing_free(t);
        free(t);
    } else if (out) {
        fprintf(out, "# configuration of %s\n", input);
        xc95_cfg_write(out, &cfg);
    }
    return out && close_output(out, output) ? 0 : 2;
}

static int is_edif(const char *file, FILE *fp)
{
    const char *dot = strrchr(file, '.');
    int c;
    if (dot && (!strcmp(dot, ".edf") || !strcmp(dot, ".edif") || !strcmp(dot, ".edn") ||
                !strcmp(dot, ".EDF") || !strcmp(dot, ".EDIF") || !strcmp(dot, ".EDN")))
        return 1;
    while ((c = fgetc(fp)) != EOF && isspace(c)) {}
    rewind(fp);
    return c == '(';
}

/* the design's name without its extension, with a new one */
static char *with_extension(const char *design, const char *ext)
{
    const char *slash = strrchr(design, '/'), *dot = strrchr(design, '.');
    size_t n = dot && (!slash || dot > slash) ? (size_t)(dot - design) : strlen(design);
    char *name = malloc(n + strlen(ext) + 1);
    if (!name) exit(2);
    memcpy(name, design, n);
    strcpy(name + n, ext);
    return name;
}

/* Read and map a design; 0 on success, else the exit status. */
static int map_design(const char *design, const char *part, const XMapOptions *base, int for_map,
                      XNet *net, XMapStats *st)
{
    XMapOptions opt = *base;
    FILE *fp = fopen(design, "rb");
    if (!fp) {
        fprintf(stderr, "xc95fit: cannot read %s\n", design);
        return 2;
    }
    xbdd_init(8u << 20);
    xnet_init(net);
    int ok = is_edif(design, fp) ? xc95_read_edif(fp, design, net) : xc95_read_pla(fp, design, net);
    fclose(fp);
    if (!ok) return 2;
    if (part) snprintf(net->device, sizeof(net->device), "%s", part);
    if (net->device[0]) {
        const Xc95Package *package;
        const Xc95Device *d = xc95_device_by_name(net->device, &package);
        if (d) {
            opt.n_gts = d->n_goe;
            opt.xc9500 = d->family->id == XC95_FAMILY_XC9500;
            if (opt.inputs > d->family->n_imux) opt.inputs = d->family->n_imux;
        } else if (!for_map) {
            int k = 0;
            while (k < 7 && tolower((unsigned char)net->device[k]) == "xc95180"[k]) k++;
            if (k == 7)
                fprintf(stderr, "xc95fit: %s: '%s': the XC95180 cannot be fitted; there is no device "
                        "data for it\n", design, net->device);
            else
                fprintf(stderr, "xc95fit: %s: '%s' is not an XC9500XL or XC9500 device\n", design,
                        net->device);
            return 2;
        }
    }
    /* an output enable on a buried node acts on the XC9500 interconnect
     * alone */
    for (int i = 0; i < net->n_node && !opt.xc9500; i++)
        if (net->node[i].gated) {
            fprintf(stderr, "xc95fit: %s: %s: an output enable on a buried node\n", design,
                    net->sig[net->node[i].sig].name);
            return 2;
        }
    return xc95_map(net, &opt, st) ? 0 : 2;
}

static int write_map(const char *design, const char *part, const XMapOptions *opt,
                     const char *output)
{
    XNet net;
    XMapStats st;
    int status = map_design(design, part, opt, 1, &net, &st);
    if (!status) {
        FILE *out = open_output(output, "w");
        if (!out) status = 2;
        else {
            xc95_map_write(out, &net, &st);
            status = close_output(out, output) ? 0 : 2;
        }
    }
    xnet_free(&net);
    xc95_min_reset();
    xbdd_done();
    return status;
}

/* -str name value of the command line */
static const char *str_opt[2 * 32];
static int n_str_opt;

static int same_name(const char *a, const char *b)
{
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) a++, b++;
    return !*a && !*b;
}

static const char *str_value(const char *name)
{
    for (int i = n_str_opt - 1; i >= 0; i--)
        if (same_name(str_opt[2 * i], name)) return str_opt[2 * i + 1];
    return NULL;
}

/* an option: the command line, else the design's PROPERTY */
static const char *option(const XNet *net, const char *name)
{
    const char *v = str_value(name);
    return v ? v : xnet_prop(net, name);
}

static const char *const known_options[] = { "timing_report", "tPD", "Verilog_sim", "timing_netlist", "spread",
                                             NULL };

static int known_option(const char *name)
{
    for (int i = 0; known_options[i]; i++)
        if (same_name(name, known_options[i])) return 1;
    return 0;
}

/* the speed grade of the timing: tPD, else the part name's, else 0 (the
 * fastest); -1 for one the device does not have */
static int speed_grade_of(const char *tpd, const char *part, const Xc95Device *d, char *err, size_t size)
{
    int grade = tpd ? atoi(tpd) : part ? xc95_name_grade(part) : 0;
    if (grade < 0) grade = -grade;
    if (xc95_speed(d, grade)) return grade;
    int n = snprintf(err, size, "%s has no speed grade -%d (", d->name, grade);
    for (int i = 0; i < d->n_speeds && n > 0 && (size_t)n < size; i++)
        n += snprintf(err + n, size - (size_t)n, "%s-%d", i ? " " : "", d->speeds[i].grade);
    if (n > 0 && (size_t)n < size) snprintf(err + n, size - (size_t)n, ")");
    return -1;
}

static int speed_grade(const XNet *net, const Xc95Device *d, char *err, size_t size)
{
    return speed_grade_of(option(net, "tPD"), net->device, d, err, size);
}

/* the timing model of a fitted design, with the names of its signals */
static XTiming *timing_model(const XNet *net, const XPlace *pl, const Xc95Config *cfg, int grade)
{
    char err[200];
    XTiming *t = malloc(sizeof(*t));
    if (!t) exit(2);
    if (!xc95_timing_build(t, cfg, grade, err, sizeof(err))) {
        fprintf(stderr, "xc95fit: %s\n", err);
        free(t);
        return NULL;
    }
    for (int m = 0; pl && m < pl->n_slots; m++) {
        const XSlot *s = &pl->slot[m];
        if (s->pad_sig >= 0) t->pad_name[m] = net->sig[s->pad_sig].name;
        if (s->node >= 0) t->mc_name[m] = net->sig[net->node[s->node].sig].name;
    }
    return t;
}

/* the fit without the interconnect, for the report: macrocells, product
 * terms, worst delay (ps, INT_MAX none) */
static int saved_valid, saved_mcs, saved_pts, saved_delay;

static void write_saving(FILE *fp, const XPlace *pl, int delay)
{
    int mcs = 0, pts = 0;
    for (int j = 0; j < pl->n_slots; j++) {
        mcs += pl->slot[j].node >= 0;
        for (int t = 0; t < XC95_PTS; t++) pts += pl->slot[j].use[t] != XT_NONE;
    }
    fprintf(fp, "\nThe interconnect saves %d macrocell%s and %d product term%s against the fit without "
            "it (%d, %d)", saved_mcs - mcs, saved_mcs - mcs == 1 ? "" : "s", saved_pts - pts,
            saved_pts - pts == 1 ? "" : "s", saved_mcs, saved_pts);
    if (delay != INT_MAX && saved_delay != INT_MAX)
        fprintf(fp, "; the worst path takes %.1f ns instead of %.1f ns", delay / 1000.0, saved_delay / 1000.0);
    fprintf(fp, ".\n");
}

static int placed_worst(XNet *net, const XPlace *pl, const char *design);

static int write_fit(const char *design, const char *output, XNet *net, const XMapStats *st,
                     const XPlace *pl)
{
    Xc95Config cfg;
    char err[300];
    if (!xc95_place_config(net, pl, design, &cfg, err, sizeof(err))) {
        fprintf(stderr, "xc95fit: %s: %s\n", design, err);
        return 2;
    }
    uint8_t *fuses = malloc((size_t)cfg.device->n_fuses);
    if (!fuses) exit(2);
    int ok = xc95_cfg_encode(&cfg, fuses, err, sizeof(err));
    if (!ok) fprintf(stderr, "xc95fit: %s: %s\n", design, err);
    char *jed = output ? NULL : with_extension(design, ".jed");
    const char *target = output ? output : jed;
    char *temp = temp_name(target);
    FILE *out = ok ? open_output(temp ? temp : target, "wb") : NULL;
    int created = out != NULL;
    ok = out && xc95_jed_write(out, &cfg, fuses, "xc95fit " FUSECRAFT_VERSION);
    ok = out && close_output(out, target) && ok;
    free(fuses);
    char *fit = with_extension(output ? output : design, ".fit");
    out = ok ? open_output(fit, "w") : NULL;
    const char *v = option(net, "timing_report");
    int report = v && !same_name(v, "OFF"), netlist = 0;
    if ((v = option(net, "Verilog_sim")) != NULL)
        netlist = same_name(v, "OFF") ? 0 : same_name(v, "Verilog") ? 1 : 2;
    else if ((v = option(net, "timing_netlist")) != NULL)
        netlist = same_name(v, "OFF") ? 0 : 2;
    XTiming *timing = NULL;
    if (ok && (report || netlist)) {
        int grade = speed_grade(net, cfg.device, err, sizeof(err));
        if (grade < 0) fprintf(stderr, "xc95fit: %s: %s\n", design, err);
        timing = grade < 0 ? NULL : timing_model(net, pl, &cfg, grade);
        if (!timing) ok = 0;
    }
    if (out) {
        xc95_place_report(out, net, st, pl, design);
        if (saved_valid && (st->wired || st->gated)) write_saving(out, pl, placed_worst(net, pl, design));
        if (timing && report) xc95_timing_report(out, timing);
        ok = close_output(out, fit) && ok;
    } else {
        ok = 0;
    }
    if (ok && timing && netlist) {
        char *base = with_extension(output ? output : design, "");
        const char *slash = strrchr(base, '/');
        ok = xc95_simout_write(timing, base, slash ? slash + 1 : base, netlist == 2, FUSECRAFT_VERSION);
        free(base);
    }
    /* $FUSECRAFT_FIT_SUMMARY: cupl compares two fits of a design by it
     * (doc/pla-xor.md); the worst-case delay */
    const char *summary = getenv("FUSECRAFT_FIT_SUMMARY");
    if (ok && summary && summary[0]) {
        XTiming *t = timing;
        if (!t) {
            int grade = speed_grade(net, cfg.device, err, sizeof(err));
            t = grade < 0 ? NULL : timing_model(net, pl, &cfg, grade);
        }
        FILE *fp = fopen(summary, "w");
        if (fp) {
            int worst = t ? xc95_timing_worst(t) : -1;
            if (worst >= 0) fprintf(fp, "delay %.3f\n", worst / 1000.0);
            fclose(fp);
        }
        if (t && t != timing) {
            xc95_timing_free(t);
            free(t);
        }
    }
    if (timing) {
        xc95_timing_free(timing);
        free(timing);
    }
    ok = finish_output(temp, created, target, ok);
    free(fit);
    free(jed);
    return ok ? 0 : 2;
}

/* the worst path delay of a placement, INT_MAX if it has none */
static int placed_worst(XNet *net, const XPlace *pl, const char *design)
{
    Xc95Config cfg;
    char err[300];
    if (!xc95_place_config(net, pl, design, &cfg, err, sizeof(err))) return INT_MAX;
    int grade = speed_grade(net, cfg.device, err, sizeof(err));
    XTiming *t = grade < 0 ? NULL : timing_model(net, pl, &cfg, grade);
    if (!t) return INT_MAX;
    int worst = xc95_timing_worst(t);
    xc95_timing_free(t);
    free(t);
    return worst < 0 ? INT_MAX : worst;
}

#define MAX_SPLITS 8

/* What a fit gave: macrocells, product terms, the worst path delay, and
 * whether it uses the XC9500 interconnect for wired ANDs or gated nodes;
 * also when the design does not fit: whether the device is an XC9500
 * and whether a mapping had no more macrocells and product terms than
 * the device. */
typedef struct {
    int mcs, pts, delay, interconnect, xc9500, room;
} FitResult;

/* A run writes its fit always, never, or only if it does not use the
 * interconnect; quiet leaves out the warnings (Q_WARN) or the reason a
 * design does not fit (Q_FAIL). */
enum { W_NEVER, W_ALWAYS, W_PLAIN };
enum { Q_WARN = 1, Q_FAIL = 2 };

typedef struct {
    int status;             /* 0 fitted, 1 does not fit or not taken, 2 error */
    int written;            /* the fit was written */
    int too_large;          /* the mapping failed on logic too large to work with */
    int placed;             /* the placement was tried */
    int refused;            /* the placement refused the design */
    int map_mcs, map_pts;   /* of the mapping */
    int mcs, pts, worst;    /* of the fit */
    int interconnect;       /* wired ANDs and gated nodes */
    int xc9500;             /* the device is an XC9500 */
    int room;               /* the mapping fits the device's macrocells and terms */
} Fit;

/* Is a fit with mcs, pts and worst better than fit a: for speed with no
 * more macrocells and no slower path, for density with fewer macrocells
 * or with fewer product terms, at least five (what a macrocell brings)
 * per macrocell more. */
static int better(int mcs, int pts, int worst, const Fit *a, int density)
{
    if (density) return mcs < a->mcs || (pts < a->pts && a->pts - pts >= 5 * (mcs - a->mcs));
    return mcs <= a->mcs && worst <= a->worst && (mcs < a->mcs || pts < a->pts);
}

/* Map and place with one set of options and take the first placement
 * that fits, written as write says (see fit_run()). With against, only a
 * mapping that extracted logic, and only if it is better than that fit
 * (see better(), for density or speed); else the result is 1. With
 * need_extracted, only a mapping that extracted logic. Logic too large to
 * work with is no error with o->quiet: the message goes to large (the
 * first only). */
static Fit fit_once(const char *design, const char *part, const XMapOptions *o, const char *output, int write,
                    int quiet, const Fit *against, int density, int need_extracted, char *err, size_t err_size,
                    char *large, size_t large_size, int *warned)
{
    Fit res = { 1, 0, 0, 0, 0, 0, 0, 0, 0, INT_MAX, 0, 0, 0 };
    XNet net;
    XMapStats st;
    xnet_init(&net);
    int mapped = map_design(design, part, o, 0, &net, &st);
    for (int i = 0; !mapped && !*warned && !(quiet & Q_WARN) && i < net.n_prop; i++)
        if (!known_option(net.prop[2 * i]))
            fprintf(stderr, "xc95fit: %s: warning: PROPERTY xilinx %s is not known and ignored\n", design,
                    net.prop[2 * i]);
    *warned |= !mapped;
    if (!mapped) {
        const Xc95Package *pkg;
        const Xc95Device *d = xc95_device_by_name(net.device, &pkg);
        res.map_mcs = st.macrocells;
        res.map_pts = st.pterms;
        res.xc9500 = d && d->family->id == XC95_FAMILY_XC9500;
        res.room = d && st.macrocells <= d->n_fbs * XC95_MCS && st.pterms <= d->n_fbs * XC95_MCS * XC95_PTS;
    }
    Fit map_only = { 1, 0, 0, 0, 0, 0, 0, res.map_mcs, res.map_pts, 0, 0, 0, 0 };
    if (against) map_only.mcs = against->map_mcs, map_only.pts = against->map_pts;
    if (mapped) {
        res.status = mapped;
        res.too_large = o->quiet && st.message[0];
        if (res.too_large && !large[0]) snprintf(large, large_size, "%s", st.message);
    } else if ((need_extracted || against) && !st.extracted) {
        /* the same mapping as without extraction */
    } else if (o->wired_reads && !st.wired_reads) {
        /* the same mapping as without the wired ANDs read */
    } else if (!against || better(st.macrocells, st.pterms, 0, &map_only, density)) {
        res.placed = 1;
        /* spread, then packed if spreading does not fit; every order
         * balanced first, then as partitioned if the balanced
         * placement cannot be routed. Balancing that gave blocks new
         * inputs is kept only if the worst path gets faster. */
        const char *v = option(&net, "spread");
        int spread = v && !same_name(v, "OFF"), done = 0;
        /* then with the sum of the node that found no block split
         * over two macrocells, up to MAX_SPLITS times */
        int fail_node = -1, fail_room = 0;
        for (int split = 0; split <= MAX_SPLITS && !done; split++) {
            if (split && !xc95_place_split(&net, fail_node, fail_room)) break;
            fail_node = -1;
            for (int pass = spread ? 0 : 1; pass < 2 && !done; pass++) {
                for (int attempt = 0; attempt < 8 && !done; attempt++) {
                    XPlace pl;
                    int flags = (pass == 0 ? XC95_PLACE_SPREAD : 0) |
                                (attempt % 2 ? 0 : XC95_PLACE_BALANCE | XC95_PLACE_WIDEN);
                    int r = xc95_place(&net, &st, attempt / 2, flags, &pl, err, err_size);
                    if (r > 0 && pl.widened) {
                        XPlace narrow;
                        char err2[300];
                        int r2 = xc95_place(&net, &st, attempt / 2, flags & ~XC95_PLACE_WIDEN, &narrow, err2,
                                            sizeof(err2));
                        if (r2 > 0 && placed_worst(&net, &narrow, design) <= placed_worst(&net, &pl, design)) {
                            xc95_place_free(&pl);
                            pl = narrow;
                        } else {
                            xc95_place_free(&narrow);
                        }
                    }
                    if (r == 0 && fail_node < 0 && pl.fail_node >= 0) {
                        fail_node = pl.fail_node;
                        fail_room = pl.fail_room;
                    }
                    if (r > 0) {
                        done = 1;
                        res.interconnect = st.wired + st.gated + st.wired_reads;
                        res.mcs = res.pts = 0;
                        for (int j = 0; j < pl.n_slots; j++) {
                            res.mcs += pl.slot[j].node >= 0;
                            for (int k = 0; k < XC95_PTS; k++) res.pts += pl.slot[j].use[k] != XT_NONE;
                        }
                        res.worst = placed_worst(&net, &pl, design);
                        if (!against || better(res.mcs, res.pts, res.worst, against, density)) {
                            if (spread && pass == 1) {
                                if (!(quiet & Q_WARN))
                                    fprintf(stderr, "xc95fit: %s: warning: the design does not fit spread "
                                                    "over the function blocks; it is packed\n", design);
                                pl.spread = -1;
                            }
                            res.status = 0;
                            if (write == W_ALWAYS || (write == W_PLAIN && !res.interconnect)) {
                                res.status = write_fit(design, output, &net, &st, &pl);
                                res.written = res.status == 0;
                            }
                        }
                    } else if (r < 0) {
                        done = 1;
                        res.status = 2;
                        res.refused = 1;
                    }
                    xc95_place_free(&pl);
                }
            }
        }
    }
    xnet_free(&net);
    xc95_min_reset();
    xbdd_done();
    return res;
}

/* Map and place; when the design does not fit, again collapsing only
 * where it saves macrocells, then also with fewer terms per function.
 * The first fit is mapped again with shared logic extracted into nodes
 * of their own (with the options asked for, then with those of the
 * retry), kept where that is better for the optimization asked for (see
 * better()). Only when none of these fit, extracted, and last extracted
 * without regard to the length of the paths. The run writes its fit
 * always, never, or only if it does not use the interconnect; quiet
 * leaves out the warnings (Q_WARN) or the reason a design does not fit
 * (Q_FAIL). */
static int fit_run(const char *design, const char *part, const XMapOptions *opt, const char *output,
                   int write, int quiet, FitResult *res)
{
    /* extract: -1 after a fit, 1 or 2 as a try of its own */
    struct { int density, pterms, extract; } tries[] = {
        { opt->density, opt->pterms, opt->extract ? 1 : -1 }, { 1, opt->pterms, -1 }, { 1, 25, -1 },
        { 1, 16, -1 }, { 1, 8, -1 },
        { opt->density, opt->pterms, 1 }, { 1, opt->pterms, 1 }, { 1, opt->pterms, 2 }, { 1, 16, 2 },
    };
    char err[300] = "", large[300] = "";
    int status = 1, refused = 0, warned = 0, placed = 0;
    Fit last = { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    for (size_t t = 0; t < sizeof(tries) / sizeof(tries[0]) && status == 1 && !refused; t++) {
        if (t && tries[t].pterms > opt->pterms) continue;
        int again = 0;
        for (size_t u = 0; u < t && !again; u++)
            again = tries[u].density == tries[t].density && tries[u].pterms == tries[t].pterms &&
                    (tries[u].extract < 0 ? 0 : tries[u].extract) == (tries[t].extract < 0 ? 0 : tries[t].extract);
        if (again) continue;
        XMapOptions o = *opt;
        o.density = tries[t].density;
        o.pterms = tries[t].pterms;
        o.extract = tries[t].extract < 0 ? 0 : tries[t].extract;
        /* logic too large to work with ends only this try */
        o.quiet = 1;
        Fit f = fit_once(design, part, &o, output, write, quiet, NULL, opt->density, t && tries[t].extract > 0,
                         err, sizeof(err), large, sizeof(large), &warned);
        if (f.too_large) f.status = 1;
        /* extracted with the options asked for, then with those of the
         * try */
        for (int k = 0; k < 2 && tries[t].extract < 0 && f.status == 0; k++) {
            if (k && o.density == opt->density && o.pterms == opt->pterms) break;
            XMapOptions x = k ? o : *opt;
            x.extract = x.quiet = 1;
            Fit e = fit_once(design, part, &x, output, write, quiet | Q_WARN, &f, opt->density, 0, err,
                             sizeof(err), large, sizeof(large), &warned);
            if (e.status == 0 || (e.status == 2 && !e.too_large)) f = e;
        }
        status = f.status;
        refused = f.refused;
        placed |= f.placed;
        res->xc9500 |= f.xc9500;
        res->room |= f.room;
        last = f;
    }
    if (status == 1 && !placed && large[0]) {
        fprintf(stderr, "xc95fit: %s: %s\n", design, large);
        return 2;
    }
    if (status == 0) {
        res->mcs = last.mcs;
        res->pts = last.pts;
        res->delay = last.worst;
        res->interconnect = last.interconnect;
        if (last.written) {
            char *jed = output ? NULL : with_extension(design, ".jed");
            printf("xc95fit: %s: %d macrocells, %d product terms; %s written\n", design, last.mcs, last.pts,
                   output ? output : jed);
            free(jed);
        }
    }
    if ((status == 1 && !(quiet & Q_FAIL)) || refused) {
        if (err[0]) fprintf(stderr, "xc95fit: %s: %s\n", design, err);
        if (status == 1) fprintf(stderr, "xc95fit: %s: the design does not fit\n", design);
    }
    return status;
}

/* Fit with the XC9500 interconnect (wired ANDs, gated nodes) and, where
 * the fit uses it, without: the interconnect is kept only if it does not
 * take more macrocells or product terms, nor (but with -optimize
 * density) make the worst path slower, and saves something. An XC9500
 * design that fits neither way is fitted once more with terms reading
 * wired ANDs in place of several macrocell outputs. */
static int fit_design(const char *design, const char *part, const XMapOptions *opt,
                      const char *output)
{
    FitResult with = { 0, 0, 0, 0, 0, 0 }, without = { 0, 0, 0, 0, 0, 0 };
    XMapOptions plain = *opt;
    plain.interconnect = 0;
    if (!opt->interconnect) return fit_run(design, part, opt, output, W_ALWAYS, 0, &with);
    int status = fit_run(design, part, opt, output, W_PLAIN, Q_FAIL, &with);
    if (status == 1 && with.xc9500 && with.room) {
        /* last, terms that read several macrocell outputs read their
         * wired AND, where the blocks run out of inputs (which changes
         * no macrocells nor terms: only if a mapping has room) */
        status = fit_run(design, part, &plain, output, W_ALWAYS, Q_WARN | Q_FAIL, &without);
        if (status != 1) return status;
        XMapOptions reads = *opt;
        reads.wired_reads = 1;
        return fit_run(design, part, &reads, output, W_ALWAYS, Q_WARN, &with);
    }
    if (status == 1) return fit_run(design, part, &plain, output, W_ALWAYS, Q_WARN, &without);
    if (status != 0 || !with.interconnect) return status;
    int alone = fit_run(design, part, &plain, output, W_NEVER, Q_WARN | Q_FAIL, &without);
    int keep = alone != 0 ||
               (with.mcs <= without.mcs && with.pts <= without.pts &&
                (opt->density || with.delay <= without.delay) &&
                (with.mcs < without.mcs || with.pts < without.pts || with.delay < without.delay));
    if (keep && alone == 0) {
        saved_valid = 1;
        saved_mcs = without.mcs;
        saved_pts = without.pts;
        saved_delay = without.delay;
    }
    return fit_run(design, part, keep ? opt : &plain, output, W_ALWAYS, Q_WARN, keep ? &with : &without);
}

int main(int argc, char **argv)
{
    const char *config = NULL, *dump = NULL, *part = NULL, *output = NULL, *design = NULL;
    const char *map = NULL, *optimize = NULL, *pterms = NULL, *inputs = NULL, *timing = NULL;
    XMapOptions opt;
    xc95_map_defaults(&opt);
    if (cli_version_option(argc, argv, "xc95fit")) return 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-h") || !strcmp(a, "-help") || !strcmp(a, "--help")) {
            usage(stdout);
            return 0;
        }
        const char **value = !strcmp(a, "-config") ? &config : !strcmp(a, "-dump") ? &dump :
                             !strcmp(a, "-p") ? &part : !strcmp(a, "-o") ? &output :
                             !strcmp(a, "-map") ? &map : !strcmp(a, "-optimize") ? &optimize :
                             !strcmp(a, "-timing") ? &timing :
                             !strcmp(a, "-pterms") ? &pterms : !strcmp(a, "-inputs") ? &inputs : NULL;
        if (!strcmp(a, "-nocheck")) {
            opt.check = 0;
        } else if (!strcmp(a, "-nouim")) {
            opt.interconnect = 0;
        } else if (!strcmp(a, "-extract")) {
            opt.extract = 1;
        } else if (!strcmp(a, "-spread")) {
            if (n_str_opt == 32) {
                fprintf(stderr, "xc95fit: too many %s options\n", a);
                return 2;
            }
            str_opt[2 * n_str_opt] = "spread";
            str_opt[2 * n_str_opt + 1] = "ON";
            n_str_opt++;
        } else if (!strcmp(a, "-str") || !strcmp(a, "-strategy")) {
            if (i + 2 >= argc) {
                fprintf(stderr, "xc95fit: %s needs a name and a value\n", a);
                return 2;
            }
            if (!known_option(argv[i + 1])) {
                fprintf(stderr, "xc95fit: unknown option %s %s\n", a, argv[i + 1]);
                return 2;
            }
            if (n_str_opt == 32) {
                fprintf(stderr, "xc95fit: too many %s options\n", a);
                return 2;
            }
            str_opt[2 * n_str_opt] = argv[i + 1];
            str_opt[2 * n_str_opt + 1] = argv[i + 2];
            n_str_opt++;
            i += 2;
        } else if (value) {
            if (i + 1 == argc) {
                fprintf(stderr, "xc95fit: %s needs a value\n", a);
                return 2;
            }
            *value = argv[++i];
        } else if (a[0] == '-' && a[1]) {
            fprintf(stderr, "xc95fit: unknown option %s\n", a);
            usage(stderr);
            return 2;
        } else if (!design) {
            design = a;
        } else {
            fprintf(stderr, "xc95fit: more than one input file\n");
            return 2;
        }
    }
    if (optimize) {
        if (strcmp(optimize, "speed") && strcmp(optimize, "density")) {
            fprintf(stderr, "xc95fit: -optimize takes speed or density\n");
            return 2;
        }
        opt.density = !strcmp(optimize, "density");
    }
    if (pterms && ((opt.pterms = atoi(pterms)) < 1 || opt.pterms > 90)) {
        fprintf(stderr, "xc95fit: -pterms takes 1 to 90\n");
        return 2;
    }
    if (inputs && ((opt.inputs = atoi(inputs)) < 2 || opt.inputs > 54)) {
        fprintf(stderr, "xc95fit: -inputs takes 2 to 54\n");
        return 2;
    }
    char *pla = NULL;
    if (design) {
        /* cupl names the PLA file of some devices without its extension */
        const char *slash = strrchr(design, '/'), *dot = strrchr(design, '.');
        FILE *fp = fopen(design, "rb");
        if (fp) fclose(fp);
        else if (!dot || (slash && slash > dot)) {
            pla = with_extension(design, ".pla");
            if ((fp = fopen(pla, "rb")) != NULL) {
                fclose(fp);
                design = pla;
            }
        }
    }
    int modes = !!config + !!dump + !!map + !!design + !!timing;
    if (modes == 1 && config) return write_config_jed(config, output);
    if (modes == 1 && dump) return dump_jed(dump, part, output, 0);
    if (modes == 1 && timing) return dump_jed(timing, part, output, 1);
    if (modes == 1 && map) return write_map(map, part, &opt, output);
    if (modes == 1 && design) {
        int status = fit_design(design, part, &opt, output);
        free(pla);
        return status;
    }
    free(pla);
    usage(stderr);
    return 2;
}
