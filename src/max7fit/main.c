/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, LinCUPL team
 *
 * main.c - command line of max7fit, the fitter for the MAX 7000S CPLDs.
 *
 *   max7fit <design.pla> [-p <part>] [-o <file.pof>]
 *
 * cupl starts it with the PLA it writes for an EPM7032S, EPM7064S or
 * EPM7128S. It maps the design with the mapping of xc95fit, fits it
 * (max7_fit.c), writes the POF and a fit report (.fit) beside it and reads
 * the POF back to compare it with the design.
 */
#include "max7_fit.h"
#include "xc95_min.h"
#include "cli.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ATTEMPTS = 8 };

static void usage(FILE *fp)
{
    fprintf(fp,
            "usage: max7fit <design.pla> [-p <part>] [-o <file.pof>] [options]\n"
            "\n"
            "Fitter for the MAX 7000S CPLDs (EPM7032S, EPM7064S, EPM7128S). It fits\n"
            "the PLA cupl writes and writes the POF and a fit report (.fit) next to\n"
            "it; the part comes from the design or -p (epm7128splcc84 or\n"
            "EPM7128SLC84-15). The POF is read back and compared with the design.\n"
            "\n"
            "Options (also PROPERTY ALTERA { name = value; } in the design):\n"
            "  -jtag on|off      keep the JTAG port (default on); off frees its pins\n"
            "  -slew fast|slow   slew rate of the outputs (default fast)\n"
            "  open_drain = a b  (PROPERTY only) these outputs drive low only\n"
            "  -nocheck          do not read the POF back\n");
}

static int same(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return !*a && !*b;
}

/* "<base>.<ext>" for "<base>.pla" */
static char *with_ext(const char *input, const char *ext)
{
    size_t n = strlen(input);
    const char *dot = strrchr(input, '.');
    const char *slash = strrchr(input, '/');
    if (dot && (!slash || dot > slash)) n = (size_t)(dot - input);
    char *name = malloc(n + strlen(ext) + 1);
    if (!name) exit(2);
    memcpy(name, input, n);
    strcpy(name + n, ext);
    return name;
}

static const char *option(const XNet *net, const char *cli, const char *name)
{
    return cli ? cli : xnet_prop(net, name);
}

/* The bare name of a combinational output with an output enable, or of an
 * open-drain output, reads its pin, as on the ATF150x: while the output
 * is disabled or released, the level that drives the pin from outside. */
static void pad_reads(XNet *net, const char *drains)
{
    int n_node = net->n_node;
    for (int i = 0; i < n_node; i++) {
        XNode *n = &net->node[i];
        if (!n->pad || n->kind != XN_COMB) continue;
        int drain = max7_listed(drains, net->sig[n->sig].name);
        if (!drain && (n->ctl[XC_OE] == XBDD_NONE || n->ctl[XC_OE] == XBDD_TRUE)) continue;
        int sig = n->sig;
        char name[300];
        snprintf(name, sizeof(name), "%s.pin", net->sig[sig].name);
        int pr = xnet_find_sig(net, name);
        if (pr < 0) {
            pr = xnet_add_sig(net, name, XS_PAD_READ);
            net->sig[pr].pin = net->sig[sig].pin;
        }
        XBdd v = xbdd_var(pr);
        for (int j = 0; j < net->n_node; j++) {
            XNode *m = &net->node[j];
            m->f = xbdd_compose(m->f, sig, v);
            for (int k = 0; k < XC_COUNT; k++)
                if (m->ctl[k] != XBDD_NONE) m->ctl[k] = xbdd_compose(m->ctl[k], sig, v);
        }
    }
}

int main(int argc, char **argv)
{
    const char *design = NULL, *part_name = NULL, *output = NULL, *jtag = NULL, *slew = NULL;
    int check = 1;
    if (cli_version_option(argc, argv, "max7fit")) return 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage(stdout);
            return 0;
        }
        if ((!strcmp(a, "-p") || !strcmp(a, "-o") || !strcmp(a, "-jtag") || !strcmp(a, "-slew")) &&
            i + 1 < argc) {
            const char **to = a[1] == 'p' ? &part_name : a[1] == 'o' ? &output : a[1] == 'j' ? &jtag : &slew;
            *to = argv[++i];
        } else if (!strcmp(a, "-nocheck")) {
            check = 0;
        } else if (a[0] == '-' && a[1]) {
            fprintf(stderr, "max7fit: unknown option %s\n", a);
            usage(stderr);
            return 2;
        } else if (!design) {
            design = a;
        } else {
            usage(stderr);
            return 2;
        }
    }
    if (!design) {
        usage(stderr);
        return 2;
    }
    FILE *fp = fopen(design, "rb");
    if (!fp) {
        fprintf(stderr, "max7fit: cannot read %s\n", design);
        return 2;
    }
    xbdd_init(8u << 20);
    static XNet net;
    xnet_init(&net);
    net.prop_class = "altera";
    int ok = xc95_read_pla(fp, design, &net);
    fclose(fp);
    if (!ok) return 2;
    if (part_name) snprintf(net.device, sizeof(net.device), "%s", part_name);
    const max7_part_t *part = net.device[0] ? max7_part(net.device) : NULL;
    if (!part) {
        fprintf(stderr, "max7fit: %s: '%s' is not a MAX 7000 device\n", design, net.device);
        return 2;
    }
    if (part->order[7] != 'S' || part->cells > 128) {
        fprintf(stderr, "max7fit: %s: %s cannot be fitted; max7fit fits the EPM7032S, EPM7064S and "
                        "EPM7128S\n", design, part->order);
        return 2;
    }
    M7Options mo = {1, 0, 0, 36, NULL};
    const char *v = option(&net, jtag, "jtag");
    if (v && (same(v, "off") || same(v, "on"))) mo.jtag = same(v, "on");
    else if (v) {
        fprintf(stderr, "max7fit: %s: jtag must be on or off\n", design);
        return 2;
    }
    v = option(&net, slew, "slew");
    if (v && (same(v, "slow") || same(v, "fast"))) mo.slow = same(v, "slow");
    else if (v) {
        fprintf(stderr, "max7fit: %s: slew must be fast or slow\n", design);
        return 2;
    }
    mo.drains = xnet_prop(&net, "open_drain");
    for (int i = 0; i < net.n_prop; i++)
        if (!same(net.prop[2 * i], "jtag") && !same(net.prop[2 * i], "slew") &&
            !same(net.prop[2 * i], "open_drain"))
            fprintf(stderr, "max7fit: %s: warning: PROPERTY ALTERA %s is not known and ignored\n", design,
                    net.prop[2 * i]);

    pad_reads(&net, mo.drains);
    XMapOptions opt;
    xc95_map_defaults(&opt);
    opt.inputs = 36;
    opt.pterms = 17;
    opt.n_gck = 2;
    opt.n_gts = 6;
    opt.xc9500 = 1;
    opt.interconnect = 0;
    opt.xor_plain = 1;
    opt.oe_literal = 1;
    XMapStats st;
    if (!xc95_map(&net, &opt, &st)) return 2;

    static M7Config cfg;
    M7Fit fit;
    int r = 0;
    int splits = 0;
    max7_oe_buffers(&net);
    for (int attempt = 0; attempt < ATTEMPTS && r == 0; attempt++) {
        if (attempt) max7_fit_free(&fit);
        /* each attempt leaves the LABs more room for routing */
        mo.seed = attempt;
        mo.lab_cap = 36 - 2 * attempt;
        r = max7_fit(&net, &st, part, &mo, &cfg, &fit);
        /* a pin whose cell cannot get the terms of its neighbours takes
         * its sum from another cell */
        if (r == 0 && fit.split >= 0 && splits < net.n_node && max7_split(&net, fit.split)) {
            splits++;
            attempt--;
        }
        /* an enable whose pin reaches no free global enable comes from a
         * cell that repeats it */
        else if (r == 0 && fit.oe_buffer >= 0 && max7_oe_buffer(&net, fit.oe_buffer))
            attempt--;
        /* a register whose preset no cell setting takes holds its
         * complement, with a reset */
        else if (r == 0 && fit.unfold >= 0 && max7_unfold(&net, fit.unfold))
            attempt--;
    }
    if (r <= 0) {
        fprintf(stderr, "max7fit: %s: the design does not fit the %s: %s\n", design, part->order,
                fit.message);
        max7_fit_free(&fit);
        return r < 0 ? 2 : 1;
    }
    /* the order code with the speed grade of -p, as EPM7128SLC84-15 */
    size_t ol = strlen(part->order);
    if (part_name && strlen(part_name) > ol && part_name[ol] == '-' &&
        strlen(part_name) < sizeof(cfg.device)) {
        char head[32];
        snprintf(head, sizeof(head), "%.*s", (int)ol, part_name);
        if (!same(head, part->order)) part_name = NULL;
    } else {
        part_name = NULL;
    }
    if (part_name) {
        for (size_t i = 0; i <= strlen(part_name); i++)
            cfg.device[i] = (char)toupper((unsigned char)part_name[i]);
    }
    if (fit.init_high)
        fprintf(stderr, "max7fit: %s: warning: %s power%s up at 1, not 0: MAX 7000 registers power up low\n",
                design, fit.init_names, fit.init_high > 1 ? "" : "s");
    unsigned char *bits = malloc(part->bits);
    char err[300];
    char *out = output ? NULL : with_ext(design, ".pof");
    const char *target = output ? output : out;
    char *design_name = with_ext(design, "");
    const char *base = strrchr(design_name, '/');
    base = base ? base + 1 : design_name;
    int status = 0;
    if (!bits || !max7_cfg_encode(&cfg, bits, err, sizeof(err))) {
        fprintf(stderr, "max7fit: %s: %s\n", design, bits ? err : "out of memory");
        status = 2;
    } else {
        FILE *of = fopen(target, "wb");
        if (!of || !max7_pof_write(of, &cfg, bits, "LinCUPL max7fit", base) || fclose(of)) {
            fprintf(stderr, "max7fit: cannot write %s\n", target);
            status = 2;
        } else if (check && fit.cells && !max7_fit_check(target, &net, &fit, part, err, sizeof(err))) {
            fprintf(stderr, "max7fit: %s: %s\n", design, err);
            remove(target);
            status = 2;
        }
    }
    if (!status) {
        char *report = with_ext(target, ".fit");
        FILE *rf = fopen(report, "w");
        if (rf) {
            max7_fit_report(rf, &net, &fit, &cfg, design);
            fclose(rf);
        }
        free(report);
        printf("max7fit: %s: %s, %d/%u logic cells, %d product terms\n", target, cfg.device, fit.cells,
               part->cells, fit.pterms);
    }
    free(bits);
    free(out);
    free(design_name);
    max7_fit_free(&fit);
    return status;
}
