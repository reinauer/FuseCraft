/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, LinCUPL team
 *
 * main.c - command line of xc95fit, the fitter for the XC9500XL CPLDs.
 *
 *   xc95fit <design.pla>             fit a design (cupl starts it so):
 *                                    it is read and mapped, placement is
 *                                    not implemented yet, so it is refused
 *   xc95fit -map <design> [-o <file>] write the mapped netlist of a design
 *                                    (a PLA, or EDIF from Yosys)
 *   xc95fit -config <file> [-o <jed>] write the JEDEC file of a
 *                                    configuration (xc95_cfgtext.c)
 *   xc95fit -dump <jed> [-p <part>] [-o <file>]
 *                                    write the configuration of a JEDEC
 *                                    file in the text form
 *
 * The part of -dump comes from -p, else from the "N DEVICE" note of the
 * map, else from the fuse count (then the package is unknown).
 */
#include "xc95_cfg.h"
#include "xc95_net.h"
#include "xc95_min.h"
#include "xc95_place.h"
#include "cli.h"
#include "jedread.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef LINCUPL_VERSION
#define LINCUPL_VERSION "unknown"
#endif

static void usage(FILE *fp)
{
    fprintf(fp,
            "usage: xc95fit <design.pla|design.edf> [-p <part>] [-o <file.jed>] [options]\n"
            "       xc95fit -config <configuration> [-o <file.jed>]\n"
            "       xc95fit -dump <file.jed> [-p <part>] [-o <configuration>]\n"
            "       xc95fit -map <design.pla|design.edf> [-p <part>] [-o <file>]\n"
            "\n"
            "Fitter for the Xilinx XC9500XL CPLDs (XC9536XL, XC9572XL, XC95144XL,\n"
            "XC95288XL). It fits a design (the PLA cupl writes, or EDIF from Yosys)\n"
            "and writes its JEDEC fuse map and a fit report (.fit) next to it; the\n"
            "part comes from the design or -p (xc95144xltq100). -config writes the\n"
            "fuse map of a device configuration, -dump the configuration of a fuse\n"
            "map, -map the design mapped to macrocells.\n"
            "\n"
            "Mapping options:\n"
            "  -optimize speed|density  collapse logic whenever it fits a macrocell\n"
            "                           (speed), or only when it saves macrocells\n"
            "  -pterms <n>              most product terms of one function (36)\n"
            "  -inputs <n>              most inputs of one function (54)\n"
            "  -nocheck                 do not compare the result with the design\n");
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
    FILE *out = target ? open_output(target, "wb") : NULL;
    ok = out && xc95_jed_write(out, &cfg, fuses, "xc95fit " LINCUPL_VERSION);
    ok = out && close_output(out, target) && ok;
    free(name);
    free(fuses);
    return ok ? 0 : 2;
}

static int dump_jed(const char *input, const char *part, const char *output)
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
        const Xc95Device *d = xc95_device_by_fuses(map.nfuses);
        if (d) part = d->name;
    }
    if (!part) {
        fprintf(stderr, "xc95fit: %s: %lu fuses: not an XC9500XL fuse map\n", input, map.nfuses);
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
    FILE *out = open_output(output, "w");
    if (!out) return 2;
    fprintf(out, "# configuration of %s\n", input);
    xc95_cfg_write(out, &cfg);
    return close_output(out, output) ? 0 : 2;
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
        if (d) opt.n_gts = d->n_goe;
        else if (!for_map) {
            fprintf(stderr, "xc95fit: %s: '%s' is not an XC9500XL device\n", design, net->device);
            return 2;
        }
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
    FILE *out = ok ? open_output(target, "wb") : NULL;
    ok = out && xc95_jed_write(out, &cfg, fuses, "xc95fit " LINCUPL_VERSION);
    ok = out && close_output(out, target) && ok;
    free(fuses);
    char *fit = with_extension(output ? output : design, ".fit");
    out = ok ? open_output(fit, "w") : NULL;
    if (out) {
        xc95_place_report(out, net, st, pl, design);
        ok = close_output(out, fit) && ok;
    } else {
        ok = 0;
    }
    int mcs = 0, pts = 0;
    for (int j = 0; j < pl->n_slots; j++) {
        mcs += pl->slot[j].node >= 0;
        for (int t = 0; t < XC95_PTS; t++) pts += pl->slot[j].use[t] != XT_NONE;
    }
    if (ok) printf("xc95fit: %s: %d macrocells, %d product terms; %s written\n", design, mcs, pts, target);
    free(fit);
    free(jed);
    return ok ? 0 : 2;
}

/* Map and place; when the design does not fit, again with fewer terms
 * per function and collapsing only where it saves macrocells. */
static int fit_design(const char *design, const char *part, const XMapOptions *opt,
                      const char *output)
{
    struct { int density, pterms; } tries[] = {
        { opt->density, opt->pterms }, { 1, opt->pterms }, { 1, 25 }, { 1, 16 }, { 1, 8 },
    };
    char err[300] = "";
    int status = 1, refused = 0;
    for (size_t t = 0; t < sizeof(tries) / sizeof(tries[0]) && status == 1; t++) {
        if (t && tries[t].pterms > opt->pterms) continue;
        if (t && tries[t].density == tries[t - 1].density && tries[t].pterms == tries[t - 1].pterms)
            continue;
        XMapOptions o = *opt;
        o.density = tries[t].density;
        o.pterms = tries[t].pterms;
        XNet net;
        XMapStats st;
        xnet_init(&net);
        int mapped = map_design(design, part, &o, 0, &net, &st);
        if (mapped) {
            status = mapped;
        } else {
            for (int seed = 0; seed < 4 && status == 1; seed++) {
                XPlace pl;
                int r = xc95_place(&net, &st, seed, &pl, err, sizeof(err));
                if (r > 0) status = write_fit(design, output, &net, &st, &pl);
                else if (r < 0) status = 2, refused = 1;
                xc95_place_free(&pl);
            }
        }
        xnet_free(&net);
        xc95_min_reset();
        xbdd_done();
    }
    if (status == 1 || refused) {
        if (err[0]) fprintf(stderr, "xc95fit: %s: %s\n", design, err);
        if (status == 1) fprintf(stderr, "xc95fit: %s: the design does not fit\n", design);
    }
    return status;
}

int main(int argc, char **argv)
{
    const char *config = NULL, *dump = NULL, *part = NULL, *output = NULL, *design = NULL;
    const char *map = NULL, *optimize = NULL, *pterms = NULL, *inputs = NULL;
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
                             !strcmp(a, "-pterms") ? &pterms : !strcmp(a, "-inputs") ? &inputs : NULL;
        if (!strcmp(a, "-nocheck")) {
            opt.check = 0;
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
    int modes = !!config + !!dump + !!map + !!design;
    if (modes == 1 && config) return write_config_jed(config, output);
    if (modes == 1 && dump) return dump_jed(dump, part, output);
    if (modes == 1 && map) return write_map(map, part, &opt, output);
    if (modes == 1 && design) return fit_design(design, part, &opt, output);
    usage(stderr);
    return 2;
}
