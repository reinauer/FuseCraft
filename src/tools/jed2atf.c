/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * jed2atf - an ATF1502/1504/1508 fuse map from an EPM7032/7064/7128
 * programming file.
 *
 * The MAX 7000 decoder of jedsim reads the logic of the programming file.
 * jed2atf writes it as a cupl design for the ATF150x of the same size and
 * package: every pin keeps its number, every buried macrocell its number
 * (Pinnode 601 is macrocell 1 in both families), and the fitter builds the
 * products. The register matching of jedcompare --registers then proves
 * the new fuse map equivalent to the programming file; jed2atf writes
 * nothing it could not prove.
 */
#include "platform.h"
#include "cli.h"
#include "jedequiv.h"
#include "locate.h"
#include "runfit.h"
#include "strutil.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#define rmdir _rmdir
#define dup _dup
#define dup2 _dup2
#define close _close
#define open _open
#else
#include <dirent.h>
#endif

/* Package names of the decoder and of the cupl devices, with the pins of
 * the JTAG port (TDI, TMS, TCK, TDO). */
static const struct {
    const char *epm, *atf;
    unsigned jtag[4];
} k_packages[] = {
    {"plcc44", "plcc44", {7, 13, 32, 38}},     {"tqfp44", "tqfp44", {1, 7, 26, 32}},
    {"plcc84", "plcc84", {14, 23, 62, 71}},    {"tqfp100", "tqfp100", {4, 15, 62, 73}},
    {"pqfp100", "qfp100", {6, 17, 64, 75}},    {"pqfp160", "pqfp160", {9, 22, 99, 112}},
};

typedef struct {
    char device[32];           /* cupl device */
    char tech[16];             /* ATF1508AS, ATF1508ASV */
    const unsigned *jtag;
    unsigned cells;
} target_t;

typedef enum { PLACE_AUTO, PLACE_SAME, PLACE_FREE } place_t;

typedef struct {
    const char *input, *output, *keep, *library, *device, *tech;
    int jtag;                  /* -1 automatic, 0 off, 1 on */
    int keeper, power_reset, fast, security, ground, cascade, quiet, unproven;
    place_t place;
} options_t;

static void usage(FILE *out)
{
    fprintf(out,
        "Usage: jed2atf [-o OUTPUT.jed] [options] INPUT.pof|INPUT.jed\n"
        "Convert an EPM7032, EPM7064 or EPM7128 (S or AE) programming file into a\n"
        "fuse map for the ATF1502, ATF1504 or ATF1508 in the same package.\n"
        "The result is proven equivalent to the input before it is written.\n"
        "\n"
        "  -o FILE             output fuse map (default: INPUT with .atf.jed)\n"
        "  -u LIBRARY          cupl device library\n"
        "  -d DEVICE           MAX 7000 part, e.g. epm7128splcc84 or EPM7128SLC84\n"
        "  --keep DIR          keep the generated design and fitter files in DIR\n"
        "  --place auto|same|free\n"
        "                      macrocells: the numbers of the input (same), the\n"
        "                      fitter's choice (free), or same unless that does\n"
        "                      not fit (auto, default)\n"
        "  --jtag auto|on|off  JTAG port (auto: on unless the design uses its pins)\n"
        "  --keeper on|off     bus keepers on the I/O pins (default on)\n"
        "  --power-reset on|off\n"
        "                      power-on reset of the registers (default on)\n"
        "  --slew fast|slow    output slew rate (default fast)\n"
        "  --security on|off   program the security fuse (default off)\n"
        "  --cascade on|off    cascade product terms between macrocells (default: on,\n"
        "                      then off if the design does not fit or is not proven)\n"
        "  --unused float|ground\n"
        "                      pins the input drives low only because they are\n"
        "                      unused: leave them undriven (default) or drive them low\n"
        "  --tech NAME         ATF1508AS, ATF1508ASV, ...: the target version\n"
        "                      (default: AS for S parts, ASV for AE parts)\n"
        "  --allow-unproven    write the fuse map even if the proof fails (exit status 3)\n"
        "  -q                  no summary\n"
        "\n"
        "Exit status: 0 written and proven, 1 not convertible, 2 error,\n"
        "3 written without proof (--allow-unproven).\n");
}

/* ------------------------------------------------------------------ */
/* The target device */

static int choose_target(const char *epm, const options_t *o, target_t *t, char *error, size_t size)
{
    unsigned cells;
    const char *p;
    if (!strncmp(epm, "epm7032", 7)) cells = 32;
    else if (!strncmp(epm, "epm7064", 7)) cells = 64;
    else if (!strncmp(epm, "epm7128", 7)) cells = 128;
    else {
        snprintf(error, size, "%s has no ATF150x counterpart (EPM7032, EPM7064 and EPM7128 only)",
                 epm);
        return 0;
    }
    p = epm + 7;
    char family[4];
    size_t n = strspn(p, "abcdefghijklmnopqrstuvwxyz");
    /* the family letters run into the package name: s, ae or b */
    if (!strncmp(p, "ae", 2)) n = 2;
    else if (*p == 's' || *p == 'b') n = 1;
    else n = 0;
    if (!n || n >= sizeof(family)) {
        snprintf(error, size, "unknown MAX 7000 device %s", epm);
        return 0;
    }
    memcpy(family, p, n);
    family[n] = '\0';
    p += n;
    unsigned k = 0;
    for (; k < sizeof(k_packages) / sizeof(k_packages[0]); k++)
        if (!strcmp(p, k_packages[k].epm)) break;
    const char *atf = cells == 32 ? "1502" : cells == 64 ? "1504" : "1508";
    if (k == sizeof(k_packages) / sizeof(k_packages[0]) ||
        (cells == 32 && strcmp(p, "plcc44") && strcmp(p, "tqfp44")) ||
        (cells == 128 && (!strcmp(p, "plcc44") || !strcmp(p, "tqfp44")))) {
        snprintf(error, size, "the ATF%s has no package matching %s", atf, epm);
        return 0;
    }
    if (o->tech) {
        char want[16];
        snprintf(want, sizeof(want), "ATF%s", atf);
        if (strncasecmp(o->tech, want, strlen(want)) ||
            (strcasecmp(o->tech + 7, "AS") && strcasecmp(o->tech + 7, "ASV") &&
             strcasecmp(o->tech + 7, "ASL") && strcasecmp(o->tech + 7, "ASVL"))) {
            snprintf(error, size, "--tech %s does not name an ATF%s AS or ASV version", o->tech,
                     atf);
            return 0;
        }
        snprintf(t->tech, sizeof(t->tech), "%s", o->tech);
        for (char *c = t->tech; *c; c++) *c = (char)toupper((unsigned char)*c);
    } else if (!strcmp(family, "s")) {
        snprintf(t->tech, sizeof(t->tech), "ATF%sAS", atf);
    } else if (!strcmp(family, "ae")) {
        snprintf(t->tech, sizeof(t->tech), "ATF%sASV", atf);
    } else {
        snprintf(error, size, "%s is a 2.5 V part; no ATF150x version runs from that supply "
                 "(name one with --tech to convert anyway)", epm);
        return 0;
    }
    t->jtag = k_packages[k].jtag;
    t->cells = cells;
    snprintf(t->device, sizeof(t->device), "f%s%s", atf, k_packages[k].atf);
    return 1;
}

/* ------------------------------------------------------------------ */
/* The design */

typedef struct {
    const sim_equations_t *e;
    int *home;                 /* per LC node: its output pin signal, -1 */
    int *merged;               /* per LC node: written as its pin */
    int *tied;                 /* per pin signal: driven low only as unused */
    int *storage;              /* per signal: has a register or latch */
    int *used_pin;             /* per pin number */
    unsigned cells_buried, nodes_free;
} design_t;

static int is_constant(const sim_eq_equation_t *q, int value)
{
    if (q->ngroups != 1 || q->negated) return 0;
    if (!value) return q->group[0].nterms == 0;
    return q->group[0].nterms == 1 && q->group[0].terms[0].nliterals == 0;
}

static int is_pin(const sim_equations_t *e, unsigned s)
{
    return e->signals[s].pin && e->signals[s].pin <= e->npins && e->signals[s].role != SIM_EQ_NODE;
}

static int cell_number(const sim_eq_signal_t *s)
{
    if (strncmp(s->name, "LC", 2) || s->ext[0] || s->role != SIM_EQ_NODE) return 0;
    char *end;
    long n = strtol(s->name + 2, &end, 10);
    return *end || n <= 0 ? 0 : (int)n;
}

static const sim_eq_equation_t *find_equation(const sim_equations_t *e, unsigned s, const char *ext)
{
    for (unsigned i = 0; i < e->nequations; i++)
        if (e->equations[i].signal == s && !strcmp(e->equations[i].ext, ext))
            return &e->equations[i];
    return NULL;
}

/* The signal without extension of the same name. */
static unsigned base_signal(const sim_equations_t *e, unsigned s)
{
    if (!e->signals[s].ext[0]) return s;
    for (unsigned j = 0; j < e->nsignals; j++)
        if (!e->signals[j].ext[0] && !strcmp(e->signals[j].name, e->signals[s].name)) return j;
    return s;
}

static int analyse(design_t *d, char *error, size_t size)
{
    const sim_equations_t *e = d->e;
    unsigned n = e->nsignals ? e->nsignals : 1;
    d->home = malloc(n * sizeof(int));
    d->merged = calloc(n, sizeof(int));
    d->tied = calloc(n, sizeof(int));
    d->storage = calloc(n, sizeof(int));
    d->used_pin = calloc(e->npins + 1, sizeof(int));
    if (!d->home || !d->merged || !d->tied || !d->storage || !d->used_pin) {
        snprintf(error, size, "out of memory");
        return 0;
    }
    for (unsigned s = 0; s < e->nsignals; s++) {
        d->home[s] = -1;
        if (e->signals[s].low) {
            snprintf(error, size, "unexpected active-low signal %s", e->signals[s].name);
            return 0;
        }
    }
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *q = &e->equations[i];
        if (q->truncated) {
            snprintf(error, size, "the equation of %s is too large", e->signals[q->signal].name);
            return 0;
        }
        const char *x = q->ext;
        if (!strcmp(x, "d") || !strcmp(x, "t") || !strcmp(x, "l") || !strcmp(x, "dq"))
            d->storage[q->signal] = 1;
    }
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *q = &e->equations[i];
        unsigned s = q->signal;
        if (e->signals[s].unused || q->ext[0] || !is_pin(e, s)) continue;
        if (is_constant(q, 0) && !find_equation(e, s, "oe")) {
            d->tied[s] = 1;
            continue;
        }
        const sim_eq_sum_t *g = &q->group[0];
        if (q->ngroups != 1 || q->negated || g->nterms != 1 || g->terms[0].nliterals != 1 ||
            g->terms[0].literals[0].negated)
            continue;
        unsigned lc = g->terms[0].literals[0].signal;
        if (!cell_number(&e->signals[lc]) || d->home[lc] >= 0) continue;
        d->home[lc] = (int)s;
        const sim_eq_equation_t *oe = find_equation(e, s, "oe");
        d->merged[lc] = d->storage[lc] || !oe || is_constant(oe, 1);
    }
    for (unsigned s = 0; s < e->nsignals; s++) {
        const sim_eq_signal_t *sig = &e->signals[s];
        if (sig->unused || sig->ext[0]) continue;
        if (is_pin(e, s) && !d->tied[s]) d->used_pin[sig->pin] = 1;
    }
    return 1;
}

/* How a signal is written. */
static void signal_name(const design_t *d, unsigned s, char *out, size_t size)
{
    const sim_equations_t *e = d->e;
    const sim_eq_signal_t *sig = &e->signals[s];
    if (sig->ext[0]) {
        /* A pin read back through its pad: the name of a combinational
         * output already reads the pad, that of a register its Q. */
        unsigned b = base_signal(e, s);
        for (unsigned lc = 0; lc < e->nsignals; lc++)
            if (d->home[lc] == (int)b && d->merged[lc] && d->storage[lc]) {
                snprintf(out, size, "%s.io", e->signals[b].name);
                return;
            }
        snprintf(out, size, "%s", e->signals[b].name);
        return;
    }
    if (d->home[s] >= 0 && d->merged[s]) {
        snprintf(out, size, "%s", e->signals[d->home[s]].name);
        return;
    }
    snprintf(out, size, "%s", sig->name);
}

static void write_sum(FILE *f, const design_t *d, const sim_eq_sum_t *g, const char *indent)
{
    char name[64];
    if (!g->nterms) {
        fputs("'b'0", f);
        return;
    }
    for (unsigned t = 0; t < g->nterms; t++) {
        const sim_eq_term_t *term = &g->terms[t];
        if (t) fprintf(f, "\n%s# ", indent);
        if (!term->nliterals) fputs("'b'1", f);
        for (unsigned i = 0; i < term->nliterals; i++) {
            signal_name(d, term->literals[i].signal, name, sizeof(name));
            fprintf(f, "%s%s%s", i ? " & " : "", term->literals[i].negated ? "!" : "", name);
        }
    }
}

static int hidden_control(const sim_eq_equation_t *q)
{
    const char *x = q->ext;
    if (!strcmp(x, "oe") || !strcmp(x, "ce")) return is_constant(q, 1);
    if (!strcmp(x, "ar") || !strcmp(x, "ap") || !strcmp(x, "sp") || !strcmp(x, "sr"))
        return is_constant(q, 0);
    return 0;
}

static void write_equation(FILE *f, const design_t *d, const sim_eq_equation_t *q)
{
    const sim_equations_t *e = d->e;
    char lhs[96], name[64];
    signal_name(d, q->signal, name, sizeof(name));
    snprintf(lhs, sizeof(lhs), "%s%s%s%s", q->negated ? "!" : "", name, q->ext[0] ? "." : "",
             q->ext);
    char indent[100];
    size_t w = strlen(lhs) + 1;
    snprintf(indent, sizeof(indent), "%*s", (int)(w < 90 ? w : 90), "");
    fprintf(f, "%s = ", lhs);
    if (q->ngroups == 2) {
        fputs("(", f);
        write_sum(f, d, &q->group[0], indent);
        fprintf(f, ")\n%s$ (", indent);
        write_sum(f, d, &q->group[1], indent);
        fputs(")", f);
    } else {
        write_sum(f, d, &q->group[0], indent);
    }
    fputs(";\n", f);
    /* A clock that the decoder gives as the fixed pin of the storage. */
    if (q->clock >= 0 && !find_equation(e, q->signal, "ck")) {
        char clock[64];
        signal_name(d, (unsigned)q->clock, clock, sizeof(clock));
        fprintf(f, "%s.ck = %s%s;\n", name, q->clock_falling ? "!" : "", clock);
    }
}

static int write_design(const char *path, const char *title, design_t *d, const target_t *t,
                        const options_t *o, int jtag, int same)
{
    const sim_equations_t *e = d->e;
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    fprintf(f, "Name     %s;\nPartNo   00;\nDate     00/00/00;\nRevision 01;\n"
               "Designer jed2atf;\nCompany  FuseCraft;\nAssembly None;\nLocation None;\n"
               "Device   %s%s%s;\n\n",
            title, t->device, "", "");
    fprintf(f, "/* The logic of %s, read back from the %s programming file. */\n\n",
            title, e->device);
    if (e->note[0]) fprintf(f, "/* Note: %s */\n\n", e->note);
    /* Open-drain outputs by name. */
    char drains[2048] = "";
    for (unsigned s = 0; s < e->nsignals; s++) {
        const sim_eq_signal_t *sig = &e->signals[s];
        if (!sig->drain || sig->unused || sig->ext[0] || d->tied[s]) continue;
        size_t len = strlen(drains);
        snprintf(drains + len, sizeof(drains) - len, "%s%s", len ? " " : "", sig->name);
    }
    /* The AS and ASV versions share the fuse map; only the supply and the
     * IDCODE differ. */
    fprintf(f, "PROPERTY ATMEL { preassign = keep; pin_keep = %s; output_fast = %s;\n"
               "                 power_reset = %s; security = %s; cascade_logic = %s",
            o->keeper ? "on" : "off", o->fast ? "on" : "off",
            o->power_reset ? "on" : "off", o->security ? "on" : "off", o->cascade ? "on" : "off");
    if (drains[0]) fprintf(f, ";\n                 open_collector = %s", drains);
    if (!jtag) fputs(";\n                 jtag = off", f);
    else fputs(";\n                 tdi_pullup = on; tms_pullup = on", f);
    fputs(" };\n\n", f);
    for (unsigned p = 1; p <= e->npins; p++) {
        for (unsigned s = 0; s < e->nsignals; s++) {
            const sim_eq_signal_t *sig = &e->signals[s];
            if (sig->unused || sig->ext[0] || sig->pin != p || !is_pin(e, s)) continue;
            if (d->tied[s] && !o->ground) continue;
            fprintf(f, "Pin %u = %s;\n", p, sig->name);
            break;
        }
    }
    d->cells_buried = d->nodes_free = 0;
    for (unsigned s = 0; s < e->nsignals; s++) {
        const sim_eq_signal_t *sig = &e->signals[s];
        if (sig->unused || sig->ext[0] || sig->role != SIM_EQ_NODE) continue;
        int cell = cell_number(sig);
        if (cell && d->merged[s]) continue;
        if (cell && same && d->home[s] < 0) {
            fprintf(f, "Pinnode %d = %s;\n", 600 + cell, sig->name);
            d->cells_buried++;
        } else {
            fprintf(f, "Pinnode = %s;\n", sig->name);
            d->nodes_free++;
        }
    }
    fputc('\n', f);
    for (unsigned i = 0; i < e->nequations; i++) {
        const sim_eq_equation_t *q = &e->equations[i];
        unsigned s = q->signal;
        if (e->signals[s].unused || hidden_control(q)) continue;
        if (d->tied[s] && !o->ground) continue;
        /* The output of a cell written as its pin. */
        if (is_pin(e, s) && !q->ext[0]) {
            int skip = 0;
            for (unsigned lc = 0; lc < e->nsignals; lc++)
                if (d->home[lc] == (int)s && d->merged[lc]) skip = 1;
            if (skip) continue;
        }
        write_equation(f, d, q);
    }
    int ok = !ferror(f);
    if (fclose(f)) ok = 0;
    return ok;
}

/* ------------------------------------------------------------------ */
/* Running cupl */

static int make_directory(const char *path)
{
#ifdef _WIN32
    return _mkdir(path) == 0;
#else
    return mkdir(path, 0700) == 0;
#endif
}

static void remove_directory(const char *dir)
{
#ifdef _WIN32
    char pattern[PATH_MAX];
    struct _finddata_t found;
    snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    intptr_t h = _findfirst(pattern, &found);
    if (h != -1) {
        do {
            char file[PATH_MAX];
            if (!strcmp(found.name, ".") || !strcmp(found.name, "..")) continue;
            snprintf(file, sizeof(file), "%s\\%s", dir, found.name);
            unlink(file);
        } while (_findnext(h, &found) == 0);
        _findclose(h);
    }
#else
    DIR *dp = opendir(dir);
    if (dp) {
        struct dirent *ent;
        while ((ent = readdir(dp)) != NULL) {
            char file[PATH_MAX];
            if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
            snprintf(file, sizeof(file), "%s/%s", dir, ent->d_name);
            unlink(file);
        }
        closedir(dp);
    }
#endif
    rmdir(dir);
}

/* Run cupl on the design with its output in the log. */
static int run_cupl(const char *pld, const char *log, const char *library)
{
    char exe_dir[PATH_MAX], local[PATH_MAX];
    const char *progs[3] = {NULL, NULL, NULL};
    int n = 0;
    if (fusecraft_get_exe_dir(exe_dir, sizeof(exe_dir))) {
        snprintf(local, sizeof(local), "%s/cupl%s", exe_dir, FUSECRAFT_EXE_SUFFIX);
        if (!access(local, F_OK)) progs[n++] = local;
    }
    progs[n++] = "cupl";
    char *argv[6];
    int a = 0;
    argv[a++] = (char *)"cupl";
    argv[a++] = (char *)"-jxm1";
    if (library) {
        argv[a++] = (char *)"-u";
        argv[a++] = (char *)library;
    }
    argv[a++] = (char *)pld;
    argv[a] = NULL;
    fflush(stdout);
    fflush(stderr);
    int out = dup(1), err = dup(2);
    int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (out < 0 || err < 0 || fd < 0) {
        if (out >= 0) close(out);
        if (err >= 0) close(err);
        if (fd >= 0) close(fd);
        return RUNFIT_NOT_STARTED;
    }
    dup2(fd, 1);
    dup2(fd, 2);
    close(fd);
    int status = runfit_spawn(progs, argv, NULL);
    dup2(out, 1);
    dup2(err, 2);
    close(out);
    close(err);
    return status;
}

static void show_log(const char *log)
{
    FILE *f = fopen(log, "rb");
    char line[512];
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "rror") || strstr(line, "arning") || strstr(line, "not fit") ||
            strstr(line, "[00"))
            fprintf(stderr, "  %s", line);
    }
    fclose(f);
}

static int copy_file(const char *from, const char *to)
{
    FILE *in = fopen(from, "rb");
    if (!in) return 0;
    char temp[PATH_MAX];
    snprintf(temp, sizeof(temp), "%s.tmp%ld", to, (long)getpid());
    FILE *out = fopen(temp, "wb");
    int ok = out != NULL;
    char buf[8192];
    size_t got;
    while (ok && (got = fread(buf, 1, sizeof(buf), in)) > 0)
        ok = fwrite(buf, 1, got, out) == got;
    if (ferror(in)) ok = 0;
    fclose(in);
    if (out && fclose(out)) ok = 0;
    if (ok) {
#ifdef _WIN32
        unlink(to);
#endif
        ok = rename(temp, to) == 0;
    }
    if (!ok) unlink(temp);
    return ok;
}

/* "Total Logic cells used  9/128" and friends from the fit report. */
static void summary_line(const char *fit, const char *key, char *out, size_t size)
{
    FILE *f = fopen(fit, "rb");
    char line[256];
    *out = '\0';
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, key, strlen(key))) continue;
        char *v = line + strlen(key);
        v += strspn(v, " \t");
        size_t n = strcspn(v, " \t\r\n");
        snprintf(out, size, "%.*s", (int)n, v);
        break;
    }
    fclose(f);
}

/* ------------------------------------------------------------------ */

static int on_off(const char *v, int *out)
{
    if (!strcmp(v, "on")) *out = 1;
    else if (!strcmp(v, "off")) *out = 0;
    else return 0;
    return 1;
}

int main(int argc, char **argv)
{
    fusecraft_init_file_mode();
    options_t o;
    memset(&o, 0, sizeof(o));
    o.jtag = -1;
    o.keeper = o.power_reset = o.fast = o.cascade = 1;
    o.place = PLACE_AUTO;
    const char *lib_arg = NULL;
    int options = 1, cascade_given = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (options && !strcmp(a, "--")) options = 0;
        else if (options && !strcmp(a, "--help")) {
            usage(stdout);
            return 0;
        } else if (options && (!strcmp(a, "--version") || !strcmp(a, "-V"))) {
            cli_print_version("jed2atf");
            return 0;
        } else if (options && !strcmp(a, "-o") && v && !o.output) o.output = argv[++i];
        else if (options && !strcmp(a, "-u") && v && !lib_arg) lib_arg = argv[++i];
        else if (options && !strcmp(a, "-d") && v && !o.device) o.device = argv[++i];
        else if (options && !strcmp(a, "--keep") && v && !o.keep) o.keep = argv[++i];
        else if (options && !strcmp(a, "--tech") && v && !o.tech) o.tech = argv[++i];
        else if (options && !strcmp(a, "--place") && v) {
            ++i;
            if (!strcmp(v, "auto")) o.place = PLACE_AUTO;
            else if (!strcmp(v, "same")) o.place = PLACE_SAME;
            else if (!strcmp(v, "free")) o.place = PLACE_FREE;
            else goto bad;
        } else if (options && !strcmp(a, "--jtag") && v) {
            ++i;
            if (!strcmp(v, "auto")) o.jtag = -1;
            else if (!on_off(v, &o.jtag)) goto bad;
        } else if (options && !strcmp(a, "--keeper") && v) {
            if (!on_off(argv[++i], &o.keeper)) goto bad;
        } else if (options && !strcmp(a, "--power-reset") && v) {
            if (!on_off(argv[++i], &o.power_reset)) goto bad;
        } else if (options && !strcmp(a, "--security") && v) {
            if (!on_off(argv[++i], &o.security)) goto bad;
        } else if (options && !strcmp(a, "--cascade") && v) {
            if (!on_off(argv[++i], &o.cascade)) goto bad;
            cascade_given = 1;
        } else if (options && !strcmp(a, "--slew") && v) {
            ++i;
            if (!strcmp(v, "fast")) o.fast = 1;
            else if (!strcmp(v, "slow")) o.fast = 0;
            else goto bad;
        } else if (options && !strcmp(a, "--unused") && v) {
            ++i;
            if (!strcmp(v, "float")) o.ground = 0;
            else if (!strcmp(v, "ground")) o.ground = 1;
            else goto bad;
        } else if (options && !strcmp(a, "--allow-unproven")) o.unproven = 1;
        else if (options && !strcmp(a, "-q")) o.quiet = 1;
        else if ((options && a[0] == '-' && a[1]) || o.input) goto bad;
        else o.input = a;
    }
    if (!o.input) goto bad;

    char library[PATH_MAX], error[512], device[32] = "";
    if (lib_arg) {
        if (strlen(lib_arg) >= sizeof(library)) goto bad;
        fusecraft_resolve_explicit_dl(lib_arg, library, sizeof(library));
    } else if (!fusecraft_find_default_dl(library, sizeof(library))) {
        snprintf(library, sizeof(library), "fusecraft.dl");
    }
    if (o.device) {
        if (strlen(o.device) >= sizeof(device)) goto bad;
        for (size_t i = 0; i <= strlen(o.device); i++)
            device[i] = (char)tolower((unsigned char)o.device[i]);
    }

    /* The output name: INPUT without its extension, then .atf.jed. */
    char output[PATH_MAX];
    if (o.output) snprintf(output, sizeof(output), "%s", o.output);
    else {
        char dir[PATH_MAX], base[PATH_MAX];
        fusecraft_split_path(o.input, dir, sizeof(dir), base, sizeof(base), NULL, 0);
        snprintf(output, sizeof(output), "%s%s.atf.jed", dir, base);
    }

    sim_equations_t e;
    if (!sim_jed_equations(o.input, library, device, 0, &e, error, sizeof(error))) {
        fprintf(stderr, "jed2atf: %s: %s\n", o.input, error);
        return 1;
    }
    int result = 1;
    design_t d;
    memset(&d, 0, sizeof(d));
    d.e = &e;
    target_t t;
    memset(&t, 0, sizeof(t));
    char stage[PATH_MAX] = "", pld[PATH_MAX], log[PATH_MAX], jed[PATH_MAX], fit[PATH_MAX];
    if (strncmp(e.device, "epm7", 4)) {
        fprintf(stderr, "jed2atf: %s: %s is not a MAX 7000 device\n", o.input, e.device);
        goto done;
    }
    if (!choose_target(e.device, &o, &t, error, sizeof(error)) ||
        !analyse(&d, error, sizeof(error))) {
        fprintf(stderr, "jed2atf: %s: %s\n", o.input, error);
        goto done;
    }
    /* The JTAG port stays on unless the design uses one of its pins. */
    int uses_jtag = 0;
    for (int k = 0; k < 4; k++)
        if (t.jtag[k] <= e.npins && d.used_pin[t.jtag[k]]) uses_jtag = 1;
    int jtag = o.jtag < 0 ? !uses_jtag : o.jtag;
    if (jtag && uses_jtag) {
        fprintf(stderr, "jed2atf: %s: the design uses pins of the JTAG port (%u, %u, %u, %u); "
                "use --jtag off\n", o.input, t.jtag[0], t.jtag[1], t.jtag[2], t.jtag[3]);
        goto done;
    }
    if (jtag) {
        /* the isp device of the package keeps the port */
        char name[32];
        snprintf(name, sizeof(name), "f%.4sisp%s", t.device + 1, t.device + 5);
        snprintf(t.device, sizeof(t.device), "%s", name);
    }

    /* The working directory: --keep, else beside the output. */
    if (o.keep) {
        snprintf(stage, sizeof(stage), "%s", o.keep);
        if (!make_directory(stage) && errno != EEXIST) {
            fprintf(stderr, "jed2atf: cannot create %s\n", stage);
            result = 2;
            goto done;
        }
    } else {
        int made = 0;
        for (unsigned attempt = 0; attempt < 100 && !made; attempt++) {
            snprintf(stage, sizeof(stage), "%s.tmp.%ld.%u", output, (long)getpid(), attempt);
            made = make_directory(stage);
            if (!made && errno != EEXIST) break;
        }
        if (!made) {
            fprintf(stderr, "jed2atf: cannot create a working directory beside %s\n", output);
            stage[0] = '\0';
            result = 2;
            goto done;
        }
    }
    snprintf(pld, sizeof(pld), "%s/design.pld", stage);
    snprintf(log, sizeof(log), "%s/cupl.log", stage);
    snprintf(jed, sizeof(jed), "%s/design.jed", stage);
    snprintf(fit, sizeof(fit), "%s/design.fit", stage);
    char title[32];
    {
        char base[PATH_MAX];
        size_t n = 0;
        fusecraft_split_path(o.input, NULL, 0, base, sizeof(base), NULL, 0);
        for (const char *c = base; *c && n + 1 < sizeof(title); c++)
            title[n++] = isalnum((unsigned char)*c) ? *c : '_';
        title[n] = '\0';
        if (!n || !isalpha((unsigned char)title[0])) snprintf(title, sizeof(title), "converted");
    }

    /* The ATF150x fitter first cascades product terms between macrocells,
     * as the input does; if that does not fit or cannot be proven, it fits
     * again without (unless --cascade is given). */
    int same, fitted, proof;
    jed_ignore_t ignore;
    jedequiv_stats_t stats;
again:
    same = o.place != PLACE_FREE;
    fitted = 0;
    for (;;) {
        unlink(jed);
        if (!write_design(pld, title, &d, &t, &o, jtag, same)) {
            fprintf(stderr, "jed2atf: cannot write %s\n", pld);
            result = 2;
            goto done;
        }
        int status = run_cupl(pld, log, lib_arg ? library : NULL);
        if (status == RUNFIT_NOT_STARTED) {
            fprintf(stderr, "jed2atf: cannot start cupl\n");
            result = 2;
            goto done;
        }
        fitted = status == 0 && !access(jed, F_OK);
        if (fitted || !same || o.place == PLACE_SAME) break;
        same = 0;   /* auto: let the fitter choose the buried macrocells */
    }
    if (!fitted && o.cascade && !cascade_given) {
        o.cascade = 0;
        goto again;
    }
    if (!fitted) {
        fprintf(stderr, "jed2atf: %s: the design does not fit the %s:\n", o.input, t.device);
        show_log(log);
        goto done;
    }

    /* The proof. Pins the input drives low only as unused pins are left
     * out unless they are driven low here as well. */
    memset(&ignore, 0, sizeof(ignore));
    if (!o.ground)
        for (unsigned s = 0; s < e.nsignals; s++) {
            unsigned p = e.signals[s].pin;
            if (!d.tied[s] || jed_ignored(&ignore, p)) continue;
            ignore.bitmap[p / 8] |= (unsigned char)(1u << (p % 8));
            if (p > ignore.highest) ignore.highest = p;
            ignore.count++;
        }
    proof = jedequiv_files(o.input, jed, library, device, &ignore, &stats, stderr, error,
                               sizeof(error));
    if (proof == 1) {
        fprintf(stderr, "jed2atf: %s: the fitted map differs from the input; not written\n",
                o.input);
        goto done;
    }
    if (proof == 2 && o.cascade && !cascade_given) {
        o.cascade = 0;
        goto again;
    }
    if (proof == 2 && !o.unproven) {
        fprintf(stderr, "jed2atf: %s: equivalence not proven (%s); not written\n", o.input, error);
        goto done;
    }
    if (!copy_file(jed, output)) {
        fprintf(stderr, "jed2atf: cannot write %s\n", output);
        result = 2;
        goto done;
    }
    result = proof == 2 ? 3 : 0;
    if (proof == 2)
        fprintf(stderr, "jed2atf: warning: %s written WITHOUT a proof of equivalence (%s)\n",
                output, error);
    if (!o.quiet) {
        char cells[32], terms[32], folds[32];
        summary_line(fit, "Total Logic cells used", cells, sizeof(cells));
        summary_line(fit, "Total Pts", terms, sizeof(terms));
        summary_line(fit, "Total Foldback logic used", folds, sizeof(folds));
        printf("%s: %s -> %s (%s), JTAG %s, macrocells %s\n", output, e.device, t.device, t.tech,
               jtag ? "on" : "off", same ? "as in the input" : "chosen by the fitter");
        printf("  logic cells %s, product terms %s, foldbacks %s%s\n", cells, terms, folds,
               o.cascade ? "" : ", no cascades");
        if (!proof)
            printf("  equivalent from power-up: %u outputs, %u inputs, registers %u and %u "
                   "(%u matched)\n", stats.outputs, stats.inputs, stats.registers[0],
                   stats.registers[1], stats.matched);
        if (ignore.count) {
            printf("  left undriven (driven low by the input only as unused pins):");
            for (unsigned p = 1; p <= ignore.highest; p++)
                if (jed_ignored(&ignore, p)) printf(" %u", p);
            putchar('\n');
        }
    }
done:
    if (stage[0] && !o.keep) remove_directory(stage);
    free(d.home);
    free(d.merged);
    free(d.tied);
    free(d.storage);
    free(d.used_pin);
    sim_equations_free(&e);
    if (fflush(stdout) == EOF) result = 2;
    return result;
bad:
    usage(stderr);
    return 2;
}
