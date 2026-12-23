/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * main.c - command line of max7fit, the fitter for the MAX 7000S, AE and B
 * CPLDs.
 *
 *   max7fit <design.pla> [-p <part>] [-o <file.pof>]
 *
 * cupl starts it with the PLA it writes for an EPM7032S, EPM7064S or
 * EPM7128S; -p names another part of 32 to 512 cells, of the S, AE or B
 * family. It maps the design with the mapping of xc95fit, fits it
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


static void usage(FILE *fp)
{
    fprintf(fp,
            "usage: max7fit <design.pla> [-p <part>] [-o <file.pof>] [options]\n"
            "\n"
            "Fitter for the MAX 7000S, AE and B CPLDs of 32 to 512 macrocells\n"
            "(EPM7032S, EPM7064AE, EPM7512B, ...). It fits the PLA cupl writes and\n"
            "writes the POF and a fit report (.fit) next to it; the part comes from\n"
            "the design or -p (epm7128splcc84, epm7064aetqfp100 or EPM7128SLC84-15).\n"
            "The POF is read back and compared with the design.\n"
            "\n"
            "Options (also PROPERTY ALTERA { name = value; } in the design):\n"
            "  -jtag on|off      keep the JTAG port (default on); off frees its pins\n"
            "  -slew fast|slow   slew rate of the outputs (default fast)\n"
            "  output_fast = a b (PROPERTY only) these outputs fast, the others slow\n"
            "  mc_power = a b    (PROPERTY only) the cells of these signals at low power\n"
            "                    (turbo bit off); mc_power = on: all cells\n"
            "  open_drain = a b  (PROPERTY only) these outputs drive low only\n"
            "  -usercode <hex>   the JTAG user code: up to 4 hex digits on S parts, 8 on\n"
            "                    AE and B (default erased: FFFF or FFFFFFFF)\n"
            "  -nocheck          do not read the POF back\n"
            "  -bddnodes <n>     the most BDD nodes the mapping holds at once (default\n"
            "                    8388608); logic that needs more fails the try it is in\n");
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

/* The names of every PROPERTY ALTERA statement of a list option, blanks
 * apart; NULL for none. */
static char *list_option(const XNet *net, const char *name)
{
    size_t n = 1;
    for (int i = 0; i < net->n_prop; i++)
        if (same(net->prop[2 * i], name)) n += strlen(net->prop[2 * i + 1]) + 1;
    if (n == 1) return NULL;
    char *list = malloc(n);
    if (!list) exit(2);
    list[0] = 0;
    for (int i = 0; i < net->n_prop; i++)
        if (same(net->prop[2 * i], name)) {
            strcat(list, " ");
            strcat(list, net->prop[2 * i + 1]);
        }
    return list;
}

/* Warn about the names of a list option that are no signal of the design
 * (pins: no output pin). */
static void check_list(const XNet *net, const char *design, const char *option, const char *list, int pins)
{
    for (const char *p = list; p && *p;) {
        p += strspn(p, " \t,");
        size_t k = strcspn(p, " \t,");
        if (!k) break;
        char name[256];
        snprintf(name, sizeof(name), "%.*s", (int)k, p);
        p += k;
        int s = xnet_find_sig(net, name), found = 0;
        for (int i = 0; s >= 0 && i < net->n_node && !found; i++)
            found = net->node[i].sig == s && (!pins || net->node[i].pad);
        if (!found)
            fprintf(stderr, "max7fit: %s: warning: %s names %s, which is no %s of the design\n", design, option,
                    name, pins ? "output pin" : "node or output");
    }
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

enum { ATTEMPTS = 8, VARIANTS = 4 };

typedef struct {
    XNet net;
    M7Config cfg;
    M7Fit fit;
    int r;                  /* as max7_fit */
    int done;               /* net and fit hold something */
    int pad_choices;        /* XMapStats.pad_choices */
    int too_large;          /* the mapping failed on logic too large to work with */
} Run;

/* the macrocell of a pin, for the mapping */
static int pin_cell(const void *part, int pin) { return max7_pin_cell((const max7_part_t *)part, pin); }

/* Read, map and fit the design: variant bit 0 collapses nodes only where
 * that saves cells (else as far as the product terms allow), bit 1 lets
 * the last pad that buffers a node take it (else the first). 0 if the
 * design cannot be read or mapped. */
static int run_variant(const char *design, const char *part_name, const max7_part_t *part, M7Options mo,
                       int variant, Run *run)
{
    FILE *fp = fopen(design, "rb");
    if (!fp) {
        fprintf(stderr, "max7fit: cannot read %s\n", design);
        return 0;
    }
    XNet *net = &run->net;
    xnet_init(net);
    net->prop_class = "altera";
    net->keep_inputs = 1;
    net->number_nodes = mo.node_base > 0;
    int ok = xc95_read_pla(fp, design, net);
    fclose(fp);
    if (!ok) return 0;
    if (part_name) snprintf(net->device, sizeof(net->device), "%s", part_name);
    max7_declared_inputs(net, part, mo.jtag);
    pad_reads(net, mo.drains);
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
    opt.expanders = mo.expanders;
    opt.expander_inputs = mo.expander_inputs;
    opt.t_plain = 1;
    opt.ce_term = 1;
    opt.cell_rows = max7_cell_rows;
    opt.cell_rows_ctx = part;
    opt.pin_cell = pin_cell;
    opt.node_base = mo.node_base;
    opt.pad_takes = variant & 2 ? 2 : 1;
    opt.density = variant & 1;
    /* S registers power up low (AE and B ones as set) */
    opt.init_low = part->order[7] == 'S';
    /* logic too large to work with fails only this variant */
    opt.quiet = 1;
    XMapStats st;
    run->too_large = 0;
    if (!xc95_map(net, &opt, &st)) {
        if (!st.message[0]) return 0;
        xnet_free(net);
        memset(&run->fit, 0, sizeof(run->fit));
        snprintf(run->fit.message, sizeof(run->fit.message), "%s", st.message);
        run->r = 0;
        run->too_large = 1;
        return 1;
    }
    run->pad_choices = st.pad_choices;
    run->done = 1;
    /* counted as inputs of their terms, the shared expanders change no
     * choice of the mapper: no other fit to try */
    if (mo.expander_inputs && !st.expander_choices) {
        run->r = 0;
        snprintf(run->fit.message, sizeof(run->fit.message), "the shared expanders' inputs change no choice");
        return 1;
    }

    int r = 0;
    int splits = 0;
    char *cells = NULL;            /* per node: not a shared expander */
    int n_cells = 0;
    max7_oe_buffers(net);
    for (int attempt = 0; attempt < ATTEMPTS && r == 0; attempt++) {
        if (attempt) max7_fit_free(&run->fit);
        /* each attempt leaves the LABs more room for routing */
        mo.seed = attempt;
        mo.lab_cap = 36 - 2 * attempt;
        if (n_cells < net->n_node) {
            char *more = realloc(cells, (size_t)net->n_node + 1);
            if (!more) {
                free(cells);
                return 0;
            }
            cells = more;
            memset(cells + n_cells, 0, (size_t)(net->n_node + 1 - n_cells));
            n_cells = net->n_node;
        }
        mo.cells = cells;
        r = max7_fit(net, &st, part, &mo, &run->cfg, &run->fit);
        /* a pin whose cell cannot get the terms of its neighbours takes
         * its sum from another cell */
        if (r == 0 && run->fit.split >= 0 && splits < net->n_node && max7_split(net, run->fit.split, run->fit.split_keep)) {
            splits++;
            attempt--;
        }
        /* an enable whose pin reaches no free global enable comes from a
         * cell that repeats it */
        else if (r == 0 && run->fit.oe_buffer >= 0 && max7_oe_buffer(net, run->fit.oe_buffer))
            attempt--;
        /* a register whose preset no cell setting takes holds its
         * complement, with a reset */
        else if (r == 0 && run->fit.unfold >= 0 && max7_unfold(net, run->fit.unfold))
            attempt--;
        /* a shared expander whose term brings too many signals to a LAB
         * becomes a cell */
        else if (r == 0 && run->fit.no_exp >= 0 && !cells[run->fit.no_exp]) {
            cells[run->fit.no_exp] = 1;
            attempt--;
        }
    }
    free(cells);
    run->r = r;
    return 1;
}

int main(int argc, char **argv)
{
    const char *design = NULL, *part_name = NULL, *output = NULL, *jtag = NULL, *slew = NULL, *usercode = NULL;
    int check = 1;
    unsigned long bdd_nodes = 8ul << 20;
    if (cli_version_option(argc, argv, "max7fit")) return 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage(stdout);
            return 0;
        }
        if ((!strcmp(a, "-p") || !strcmp(a, "-o") || !strcmp(a, "-jtag") || !strcmp(a, "-slew") ||
             !strcmp(a, "-usercode")) &&
            i + 1 < argc) {
            const char **to = a[1] == 'p' ? &part_name : a[1] == 'o' ? &output : a[1] == 'j' ? &jtag
                            : a[1] == 'u' ? &usercode : &slew;
            *to = argv[++i];
        } else if (!strcmp(a, "-nocheck")) {
            check = 0;
        } else if (!strcmp(a, "-bddnodes") && i + 1 < argc) {
            char *end;
            bdd_nodes = strtoul(argv[++i], &end, 10);
            if (*end || bdd_nodes < 1000) {
                fprintf(stderr, "max7fit: -bddnodes takes a count of at least 1000\n");
                return 2;
            }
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
    xbdd_init(bdd_nodes);
    static XNet head;
    xnet_init(&head);
    head.prop_class = "altera";
    int ok = xc95_read_pla(fp, design, &head);
    fclose(fp);
    if (!ok) return 2;
    /* the node numbers count on from the pins of the design's device */
    const max7_part_t *own = head.device[0] ? max7_part(head.device) : NULL;
    if (part_name) snprintf(head.device, sizeof(head.device), "%s", part_name);
    const max7_part_t *part = head.device[0] ? max7_part(head.device) : NULL;
    if (!part) {
        fprintf(stderr, "max7fit: %s: '%s' is not a MAX 7000 device\n", design, head.device);
        return 2;
    }
    M7Options mo = {1, 0, 0, 36, NULL, 1, NULL, 0, NULL, NULL, 0, 0, 0, 0};
    const char *v = option(&head, jtag, "jtag");
    if (v && (same(v, "off") || same(v, "on"))) mo.jtag = same(v, "on");
    else if (v) {
        fprintf(stderr, "max7fit: %s: jtag must be on or off\n", design);
        return 2;
    }
    v = option(&head, slew, "slew");
    if (v && (same(v, "slow") || same(v, "fast"))) mo.slow = same(v, "slow");
    else if (v) {
        fprintf(stderr, "max7fit: %s: slew must be fast or slow\n", design);
        return 2;
    }
    /* output_fast and mc_power as fit1500 has them for the ATF150x: on,
     * off, or the signals they apply to; -slew overrides output_fast */
    char *fast = slew ? NULL : list_option(&head, "output_fast");
    if (fast && xnet_prop(&head, "slew")) {
        fprintf(stderr, "max7fit: %s: give slew or output_fast, not both\n", design);
        return 2;
    }
    if (fast && same(fast + 1, "on")) {
        mo.slow = 0;
    } else if (fast && same(fast + 1, "off")) {
        mo.slow = 1;
    } else if (fast) {
        mo.fast = fast;
        check_list(&head, design, "output_fast", fast, 1);
    }
    char *low = list_option(&head, "mc_power");
    if (low && same(low + 1, "on")) {
        mo.low_all = 1;
    } else if (low && !same(low + 1, "off")) {
        mo.low = low;
        check_list(&head, design, "mc_power", low, 0);
    }
    char *drains = list_option(&head, "open_drain");
    mo.drains = drains;
    /* the user code as MAX+PLUS II takes it: hex digits, four on S parts
     * (MAX7000S_USER_CODE), eight on AE and B (MAX7000AE_USER_CODE) */
    uint32_t code = 0xFFFFFFFFu;
    v = option(&head, usercode, "usercode");
    if (v) {
        size_t digits = strspn(v, "0123456789abcdefABCDEF"), most = part->order[7] == 'S' ? 4 : 8;
        if (!digits || v[digits] || digits > most) {
            fprintf(stderr, "max7fit: %s: usercode must be 1 to %u hex digits on the %s\n", design,
                    (unsigned)most, part->order);
            return 2;
        }
        code = (uint32_t)strtoul(v, NULL, 16);
    }
    for (int i = 0; i < head.n_prop; i++)
        if (!same(head.prop[2 * i], "jtag") && !same(head.prop[2 * i], "slew") &&
            !same(head.prop[2 * i], "open_drain") && !same(head.prop[2 * i], "output_fast") &&
            !same(head.prop[2 * i], "mc_power") && !same(head.prop[2 * i], "usercode"))
            fprintf(stderr, "max7fit: %s: warning: PROPERTY ALTERA %s is not known and ignored\n", design,
                    head.prop[2 * i]);

    /* the design mapped up to four times: collapsing nodes as far as the
     * product terms allow, or only where that saves cells; a node that
     * several pads buffer taken by the first of them, or by the last
     * (only where there is such a node). The fit with the fewest cells,
     * then product terms, is kept */
    static Run runs[VARIANTS];
    Run *best = NULL;
    /* Buried nodes the design numbers go to the cells of their numbers
     * first, as in the fit the numbers come from, with the cell settings
     * fits of all three families have shown (max7_fit takes those for
     * a design with numbered nodes), then again with the shared
     * expanders read as that fit reads them (M7Options.expander_inputs).
     * Where no fit keeps them all there, or the design numbers none,
     * the nodes are placed freely, with the settings max7fit was first
     * checked with; where no variant
     * fits but a second try might, with the others too and a deeper
     * search for the PIA lines of partnered LABs (M7Options.late). */
    int numbered = 0, useful = 0;
    char why[sizeof(best->fit.message)] = "", first[sizeof(best->fit.message)] = "";
    for (int pass = 0; pass < 4 && (!best || best->r == 0); pass++) {
        /* the reason of the first numbered pass, for the warning */
        if (pass == 1) snprintf(first, sizeof(first), "%s", best->fit.message);
        if (pass == 2 && best) {
            if (!numbered) continue;
            fprintf(stderr, "max7fit: %s: warning: the nodes cannot all take the cells their numbers name (%s); "
                    "they are placed freely\n", design, first);
        }
        if (pass == 3 && !useful) break;
        for (int variant = 0; best && variant < VARIANTS; variant++)
            if (runs[variant].done) {
                max7_fit_free(&runs[variant].fit);
                xnet_free(&runs[variant].net);
                runs[variant].done = 0;
            }
        best = NULL;
        mo.node_base = pass <= 1 && own ? (int)own->pins : 0;
        mo.expander_inputs = pass == 1;
        mo.late = pass == 3;
        for (int variant = 0; variant < VARIANTS; variant++) {
            Run *run = &runs[variant];
            /* the last pad takes a node only where several could */
            if ((variant & 2) && runs[variant - 2].done && !runs[variant - 2].pad_choices) continue;
            /* once one fits, the others search their placement less */
            mo.quick = best && best->r > 0;
            size_t held = xbdd_nodes();
            if (!run_variant(design, part_name, part, mo, variant, run)) return 2;
            /* The BDD manager keeps the functions of the variants and
             * passes before, which may need the same ones again; logic
             * too large to work with in what they left is tried once
             * more with the manager empty, where no run holds functions
             * (and the covers of its functions go too). */
            if (run->too_large && held > 2) {
                int holds = 0;
                for (int v = 0; v < VARIANTS; v++) holds |= runs[v].done;
                if (!holds) {
                    xc95_min_reset();
                    xbdd_init(xbdd_node_limit());
                    if (!run_variant(design, part_name, part, mo, variant, run)) return 2;
                }
            }
            numbered |= run->fit.numbered > 0;
            useful |= run->fit.late_useful > 0;
            if (!best || (run->r > 0 && (best->r <= 0 || run->fit.cells < best->fit.cells ||
                                         (run->fit.cells == best->fit.cells && run->fit.pterms < best->fit.pterms))))
                best = run;
            if (run->r < 0) break;
        }
        /* a design that fits in no pass reports why with the first
         * settings, placed freely */
        if (pass == 2 && best->r == 0) snprintf(why, sizeof(why), "%s", best->fit.message);
        /* the nodes of a design that numbers none were placed freely */
        if (pass == 0 && !numbered) {
            pass = 2;
            if (best->r == 0) snprintf(why, sizeof(why), "%s", best->fit.message);
        }
    }
    for (int variant = 0; variant < VARIANTS; variant++)
        if (&runs[variant] != best && runs[variant].done) {
            max7_fit_free(&runs[variant].fit);
            xnet_free(&runs[variant].net);
        }
    XNet *net = &best->net;
    M7Config *cfg = &best->cfg;
    M7Fit *fit = &best->fit;
    int r = best->r;
    if (r <= 0) {
        fprintf(stderr, "max7fit: %s: the design does not fit the %s: %s\n", design, part->order,
                r == 0 && why[0] ? why : fit->message);
        max7_fit_free(fit);
        return r < 0 ? 2 : 1;
    }
    /* the order code with the speed grade of -p, as EPM7128SLC84-15 */
    size_t ol = strlen(part->order);
    if (part_name && strlen(part_name) > ol && part_name[ol] == '-' &&
        strlen(part_name) < sizeof(cfg->device)) {
        char head[32];
        snprintf(head, sizeof(head), "%.*s", (int)ol, part_name);
        if (!same(head, part->order)) part_name = NULL;
    } else {
        part_name = NULL;
    }
    if (part_name) {
        for (size_t i = 0; i <= strlen(part_name); i++)
            cfg->device[i] = (char)toupper((unsigned char)part_name[i]);
    }
    cfg->usercode = code;
    if (fit->late_cells)
        fprintf(stderr, "max7fit: %s: warning: %d cell%s a setting max7fit was not first checked with, "
                "one that fits of S, AE and B parts have shown\n", design, fit->late_cells,
                fit->late_cells > 1 ? "s take" : " takes");
    if (fit->init_high)
        fprintf(stderr, "max7fit: %s: warning: %s power%s up at 1, not 0: MAX 7000 registers power up low\n",
                design, fit->init_names, fit->init_high > 1 ? "" : "s");
    unsigned char *bits = malloc(part->bits);
    char err[300];
    char *out = output ? NULL : with_ext(design, ".pof");
    const char *target = output ? output : out;
    char *design_name = with_ext(design, "");
    const char *base = strrchr(design_name, '/');
    base = base ? base + 1 : design_name;
    int status = 0;
    if (!bits || !max7_cfg_encode(cfg, bits, err, sizeof(err))) {
        fprintf(stderr, "max7fit: %s: %s\n", design, bits ? err : "out of memory");
        status = 2;
    } else {
        FILE *of = fopen(target, "wb");
        if (!of || !max7_pof_write(of, cfg, bits, "FuseCraft max7fit", base) || fclose(of)) {
            fprintf(stderr, "max7fit: cannot write %s\n", target);
            status = 2;
        } else if (check && fit->cells && !max7_fit_check(target, net, fit, part, err, sizeof(err))) {
            fprintf(stderr, "max7fit: %s: %s\n", design, err);
            remove(target);
            status = 2;
        }
    }
    if (!status) {
        char *report = with_ext(target, ".fit");
        FILE *rf = fopen(report, "w");
        if (rf) {
            max7_fit_report(rf, net, fit, cfg, design);
            fclose(rf);
        }
        free(report);
        printf("max7fit: %s: %s, %d/%u logic cells, %d product terms\n", target, cfg->device, fit->cells,
               part->cells, fit->pterms);
    }
    free(bits);
    free(out);
    free(design_name);
    free(fast);
    free(low);
    free(drains);
    max7_fit_free(fit);
    return status;
}
