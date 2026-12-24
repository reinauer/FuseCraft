/*
 * driver.c - compiler kernel
 *
 * cupl_parse_options reads the cupl command line; cupl_driver_run builds
 * the argument vector shared by all phases from it, runs the enabled phases
 * in order (preprocess, parse, expand, minimize, fusemap, the external
 * fitter, simulate) and removes their temporary files.
 */

#include "platform.h"
#include "env.h"
#include "banner.h"
#include "locate.h"
#include "runfit.h"
#include "strutil.h"
#include "cupl_phases.h"
#include "cfile.h"
#include "devlib.h"
#include "phase.h"
#include "rtl_input.h"
#include "abel_input.h"
#include "palasm_input.h"
#include "galasm_input.h"

#ifndef _WIN32
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Phase table entry: active (0 off, 1 on, 2 end of table), initial value of
 * active, phase name, extra flags passed to the phase, phase id */
typedef struct {
    char active;
    char init;
    const char *name;
    const char *arg;
    char id;
} cuplk_phase_t;

/* Phases in the order they run; the fitter and the simulator are switched
 * on by the options */
static cuplk_phase_t g_phases[9] = {
    { 0, 0, "cupl",   "",   1 }, /* [0] */
    { 1, 1, "preprocess", "",   2 }, /* [1] */
    { 1, 1, "parse",      "",   3 }, /* [2] */
    { 1, 1, "expand",     "",   4 }, /* [3] */
    { 1, 1, "minimize",   "",   6 }, /* [4] */
    { 1, 1, "fusemap",    "",   5 }, /* [5] */
    { 0, 0, "fitter",     "",   9 }, /* [6] */
    { 0, 0, "simulate",   "zl", 8 }, /* [7] */
    { 2, 2, NULL,     "",   0 }  /* [8] */
};

/* Kernel state; cupl_driver_run sets it up before each run */
static char g_flags_buf[64];              /* flags for the phases, "&..." (zero padded) */
static char g_pid_buf[16];                /* "&" + 6-digit id used in temp file names */
static int g_sim_virtual = 0;             /* simulate a virtual device (vsima mode) */
static char g_lib_buf[PATH_MAX];
static char g_dev_buf[128];
static char g_source_buf[PATH_MAX];
static char g_rtl_input[PATH_MAX];
static char g_err_prefix_printed = 0;     /* blank line before the first message printed */

/* na[0..8]: argument vector passed to every phase */
static const char *g_na[9];
static const int g_na_argc = 8;

/* printf to stdout, flushed at once */
static int print_flushed(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int rc = vfprintf(stdout, fmt, ap);
    va_end(ap);
    fflush(stdout);
    return rc;
}

/* -------------------------------------------------------------------------
 * Command line
 * ------------------------------------------------------------------------- */

/* Is the single flag c (not the second letter of a k, m or z pair) in s? */
static int has_single_flag(const char *s, char c)
{
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] == 'k' || s[i] == 'm' || s[i] == 'z') {
            if (s[i + 1] != '\0') i++;
            continue;
        }
        if (s[i] == c) return 1;
    }
    return 0;
}

/* Remove the single flag c; returns 1 if it was there */
static int remove_single_flag(struct cupl_options *opt, char c)
{
    char *s = opt->flags;
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] == 'k' || s[i] == 'm' || s[i] == 'z') {
            if (s[i + 1] != '\0') i++;
            continue;
        }
        if (s[i] == c) {
            memmove(s + i, s + i + 1, strlen(s + i));
            return 1;
        }
    }
    return 0;
}

/* Remove the flag pair c1 c2 (k, m or z and its letter); 1 if it was there */
static int remove_flag_pair(struct cupl_options *opt, char c1, char c2)
{
    char *s = opt->flags;
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] == 'k' || s[i] == 'm' || s[i] == 'z') {
            if (s[i] == c1 && s[i + 1] == c2) {
                memmove(s + i, s + i + 2, strlen(s + i + 1));
                return 1;
            }
            if (s[i + 1] != '\0') i++;
        }
    }
    return 0;
}

/* Is the pair c1 c2 (k, m or z and its letter) in s? */
static int has_flag_pair(const char *s, char c1, char c2)
{
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] == 'k' || s[i] == 'm' || s[i] == 'z') {
            if (s[i] == c1 && s[i + 1] == c2) return 1;
            if (s[i + 1] != '\0') i++;
        }
    }
    return 0;
}

/* Append a flag (c2 == 0) or a flag pair to opt->flags unless it is there
 * already; each flag is passed on once, in the order first given. */
static void add_flag(struct cupl_options *opt, char c1, char c2)
{
    size_t len = strlen(opt->flags);
    if (c2 == 0) {
        if (!has_single_flag(opt->flags + 1, c1) && len + 1 < sizeof(opt->flags)) {
            opt->flags[len] = c1;
            opt->flags[len + 1] = '\0';
        }
    } else if (!has_flag_pair(opt->flags + 1, c1, c2) && len + 2 < sizeof(opt->flags)) {
        opt->flags[len] = c1;
        opt->flags[len + 1] = c2;
        opt->flags[len + 2] = '\0';
    }
}

/* The letters of one '-' argument (any case, '-' is skipped).  Returns 0
 * for an unknown flag. */
static int parse_flag_arg(struct cupl_options *opt, const char *p, int *has_u)
{
    for (; *p != '\0'; p++) {
        int c = tolower((unsigned char)*p);
        int next;
        switch (c) {
        case '-':
            break;
        case 'a': case 'b': case 'c': case 'd': case 'e': case 'f': case 'g':
        case 'h': case 'i': case 'l': case 'o': case 'p': case 'q': case 'r':
        case 't': case 'x':
            add_flag(opt, (char)c, 0);
            break;
        case 'j':
            add_flag(opt, 'j', 0);
            opt->flag_j = 1;
            opt->run_fitter = 1;
            break;
        case 'n':
            add_flag(opt, 'n', 0);
            opt->flag_n = 1;
            break;
        case 's':
            add_flag(opt, 's', 0);
            opt->run_simulator = 1;
            break;
        case 'w':
            /* -w passes 's' on, so that fusemap writes the .abs file the
             * simulator needs */
            add_flag(opt, 's', 0);
            opt->run_simulator = 1;
            opt->flag_w = 1;
            break;
        case 'u':
            *has_u = 1;
            break;
        case 'k':
            /* only -kb, -kd, -ks and -kx exist */
            next = tolower((unsigned char)p[1]);
            if (next != 'b' && next != 'd' && next != 's' && next != 'x') {
                return 0;
            }
            add_flag(opt, 'k', (char)next);
            p++;
            break;
        case 'm':
            /* -m alone is -m1 */
            next = (unsigned char)p[1];
            if (next >= '0' && next <= '4') {
                add_flag(opt, 'm', (char)next);
                p++;
            } else if (isdigit(next)) {
                return 0;
            } else {
                add_flag(opt, 'm', '1');
            }
            break;
        case 'y':
            /* -y1 .. -y8 are accepted and have no effect */
            p++;
            if (*p < '1' || *p > '8') {
                return 0;
            }
            break;
        case 'z':
            next = tolower((unsigned char)p[1]);
            if (next != 'a' && next != 'q' && next != 'x') {
                return 0;
            }
            add_flag(opt, 'z', (char)next);
            if (next != 'a') {
                opt->run_fitter = 1;
            }
            p++;
            break;
        default:
            return 0;
        }
    }
    return 1;
}

int cupl_parse_options(int argc, char **argv, struct cupl_options *opt)
{
    int pos_args[4];
    int pos_count = 0;
    int has_u = 0;
    int have_lib;

    memset(opt, 0, sizeof(*opt));
    opt->flags[0] = '&';
    for (int i = 1; i < argc; i++) {
        const char **value = NULL;
        if (!strcmp(argv[i], "--top")) value = &opt->rtl_top;
        else if (!strcmp(argv[i], "--pins")) value = &opt->rtl_pins;
        else if (!strcmp(argv[i], "--yosys")) value = &opt->rtl_yosys;
        else if (!strcmp(argv[i], "--edif")) value = &opt->rtl_edif;
        else if (!strcmp(argv[i], "--ghdl")) value = &opt->vhdl_ghdl;
        else if (!strcmp(argv[i], "--vhdl-standard")) value = &opt->vhdl_standard;
        else if (!strcmp(argv[i], "--work-library")) value = &opt->vhdl_work;
        else if (!strcmp(argv[i], "--architecture")) value = &opt->vhdl_architecture;
        else if (!strcmp(argv[i], "--generic")) {
            if (opt->vhdl_generic_count == 64) return CUPL_OPTIONS_USAGE;
            value = &opt->vhdl_generics[opt->vhdl_generic_count++];
        } else if (!strcmp(argv[i], "--library-source")) {
            if (opt->vhdl_library_count == 64) return CUPL_OPTIONS_USAGE;
            value = &opt->vhdl_libraries[opt->vhdl_library_count++];
        }
        else if (!strcmp(argv[i], "--source")) {
            if (opt->rtl_source_count == 64) return CUPL_OPTIONS_USAGE;
            value = &opt->rtl_sources[opt->rtl_source_count++];
        } else if (!strcmp(argv[i], "--include")) {
            if (opt->rtl_include_count == 64) return CUPL_OPTIONS_USAGE;
            value = &opt->rtl_includes[opt->rtl_include_count++];
        } else if (!strcmp(argv[i], "--define")) {
            if (opt->rtl_define_count == 64) return CUPL_OPTIONS_USAGE;
            value = &opt->rtl_defines[opt->rtl_define_count++];
        }
        if (value) {
            if (++i == argc || !argv[i][0]) return CUPL_OPTIONS_USAGE;
            *value = argv[i];
            continue;
        }
        if (argv[i][0] == '-') {
            if (!parse_flag_arg(opt, argv[i], &has_u)) {
                return CUPL_OPTIONS_USAGE;
            }
        } else if (pos_count < 4) {
            pos_args[pos_count++] = i;
        }
    }
    /* every phase runs in console mode */
    add_flag(opt, 'v', 0);

    /* operands: [library (with -u)] [device] file */
    int first = has_u ? 1 : 0;
    if (pos_count < first + 1) {
        return CUPL_OPTIONS_USAGE;
    }
    if (pos_count < first + 2) {
        snprintf(opt->source, sizeof(opt->source), "%s", argv[pos_args[first]]);
    } else {
        snprintf(opt->device, sizeof(opt->device), "%s", argv[pos_args[first]]);
        fusecraft_strlwr(opt->device);
        snprintf(opt->source, sizeof(opt->source), "%s", argv[pos_args[first + 1]]);
    }
    if (has_u) {
        char raw_lib[PATH_MAX];
        snprintf(raw_lib, sizeof(raw_lib), "%s", argv[pos_args[0]]);
        have_lib = fusecraft_resolve_explicit_dl(raw_lib, opt->library, sizeof(opt->library));
    } else {
        have_lib = fusecraft_find_default_dl(opt->library, sizeof(opt->library));
    }
    return have_lib ? CUPL_OPTIONS_OK : CUPL_OPTIONS_NO_LIBRARY;
}

/* -------------------------------------------------------------------------
 * Simulator selection
 * ------------------------------------------------------------------------- */

/* Inspect .dl library to check whether device uses vsima (dev_info[0x11] == 9) or csima */
static int cuplk_device_uses_vsima(const char *dev_name, const char *lib_path)
{
    FILE *fp;
    uint8_t hdr[DL_HEADER_SIZE];
    uint8_t entry[DL_ENTRY_SIZE];
    uint8_t *sec_data = NULL;
    uint32_t sec_size = 0;

    if (!dev_name || !dev_name[0] || !lib_path || !lib_path[0]) return 0;
    fp = fusecraft_fopen_ci(lib_path, "rb");
    if (!fp) return 0;
    if (dl_read_header(fp, hdr) == DL_OK && dl_find_device(fp, dev_name, DL_IGNORE_CASE, entry)) {
        sec_size = dl_image_size(entry);
        if (sec_size >= 0x48u && sec_size < DL_MAX_IMAGE_SIZE && dl_seek_image(fp, entry)) {
            sec_data = (uint8_t *)malloc(sec_size);
        }
        if (sec_data && dl_read_device_image(fp, entry, sec_data, sec_size) != sec_size) {
            free(sec_data);
            sec_data = NULL;
        }
    }
    fclose(fp);
    if (!sec_data) return 0;
    uint32_t sub_off = rd32(sec_data + DL_INFO_OFFSET);
    int is_vsima = 0;
    /* sec_size >= 0x48, so the subtraction cannot wrap */
    if (sub_off < sec_size - 0x11u && sec_data[sub_off + 0x11u] == '\t') {
        is_vsima = 1;
    }
    free(sec_data);
    return is_vsima;
}

/* select the simulator mode for virtual devices or the normal one before
 * running the simulator phase: from the device
 * on the command line, else from the device recorded in the design's .abs */
static void cuplk_select_simulator(void)
{
    int use_vsima = 0;
    if (strcmp(g_na[4], "&") != 0) {
        use_vsima = cuplk_device_uses_vsima(g_na[4], g_na[2]);
    } else if (g_na[5] && strcmp(g_na[5], "&") != 0) {
        char norm[PATH_MAX];
        fusecraft_normalize_slashes(g_na[5], norm, sizeof(norm));
        const char *slash = strrchr(norm, '/');
        const char *fname = slash ? (slash + 1) : norm;
        const char *dot = strrchr(fname, '.');
        size_t blen = dot ? (size_t)(dot - fname) : strlen(fname);
        char stem[256];
        if (blen >= sizeof(stem)) blen = sizeof(stem) - 1;
        memcpy(stem, fname, blen);
        stem[blen] = '\0';

        char abs_cand[PATH_MAX];
        FILE *fp = NULL;
        if (slash) {
            size_t dlen = (size_t)(slash - norm);
            snprintf(abs_cand, sizeof(abs_cand), "%.*s/%s.abs", (int)dlen, norm, stem);
            fp = fusecraft_fopen_ci(abs_cand, "rb");
        }
        if (!fp) {
            snprintf(abs_cand, sizeof(abs_cand), "%s.abs", stem);
            fp = fusecraft_fopen_ci(abs_cand, "rb");
        }
        if (fp) {
            uint8_t abs_hdr[CF_HEADER_SIZE];
            if (cf_read_header(fp, abs_hdr)) {
                abs_hdr[CF_HEADER_SIZE - 1] = '\0';
                const char *dev_in_abs = (const char *)(abs_hdr + CF_HDR_DEVICE);
                use_vsima = cuplk_device_uses_vsima(dev_in_abs, g_na[2]);
            }
            fclose(fp);
        }
    }
    g_sim_virtual = use_vsima;
}

/* -------------------------------------------------------------------------
 * Fitter phase
 *
 * For devices that need an external fitter (ATF150x and other CPLDs), fusemap
 * leaves a two-line command file "runfit.$$$":
 *
 *     <pla format> <device> <fitter program> <entry point or ~>
 *     <arguments for the fitter>
 *
 * e.g. "14 f1500a fit1500 ~" / " MUX.tt2 -CUPL -dev f1500a".  The kernel runs
 * that program in the design's directory; the fitter reads the .tt2 file and
 * writes the .jed, .fit and .plc files.
 * ------------------------------------------------------------------------- */

/* print a fitter error as "[<code>ck] <msg><detail>" */
static void cuplk_fitter_error(int code, const char *msg, const char *detail)
{
    if (!g_err_prefix_printed) {
        print_flushed("\n");
        g_err_prefix_printed = 1;
    }
    print_flushed("[%04d%c%c] %s%s\n", code, 'c', 'k', msg, detail);
}

/* Read one complete line; -1 at EOF, -2 when it does not fit. */
static int cuplk_read_line(FILE *fp, char *buf, int size)
{
    int c;
    int n = 0;
    int overflow = 0;
    while ((c = fgetc(fp)) != EOF && c != '\n') {
        if (c != '\r') {
            if (n < size - 1) buf[n++] = (char)c;
            else overflow = 1;
        }
    }
    buf[n] = '\0';
    return overflow ? -2 : c == EOF && n == 0 ? -1 : n;
}

#define CUPLK_FITTER_MAX_ARGS 64

/* Decode the command file's double-quoted filename arguments in place.
 * Apostrophes stay literal, and unquoted library option fragments retain
 * their whitespace-separated arguments. This is not a shell command. */
static int cuplk_fitter_args(char *text, char **argv, int capacity)
{
    char *read = text, *write = text;
    int count = 0;
    while (*read) {
        while (isspace((unsigned char)*read)) read++;
        if (!*read) break;
        if (count == capacity) return -1;
        argv[count++] = write;
        int quoted = 0;
        while (*read && (quoted || !isspace((unsigned char)*read))) {
            if (*read == '"') {
                quoted = !quoted;
                read++;
                continue;
            }
            if (quoted && *read == '\\' && (read[1] == '"' || read[1] == '\\')) read++;
            *write++ = *read++;
        }
        if (quoted) return -1;
        while (isspace((unsigned char)*read)) read++;
        *write++ = '\0';
    }
    return count;
}

/* -------------------------------------------------------------------------
 * ispMACH 4000 fits
 *
 * machfitr takes the timing options of an ispMACH 4000 fit on its command
 * line (-str NAME VALUE) and writes the fit report into the directory that
 * --fitter-reports names, as <stem>.rpt.  A design gives the options in a
 * PROPERTY lattice statement, which fusemap copies into the PLA as
 * "#$ PROPERTY lattice NAME = VALUE" lines; the timing options among them
 * become -str options.  The
 * report goes to a temporary directory of the kernel and is then moved
 * beside the PLA as <stem>.fit, where the other fitters write theirs.
 * ------------------------------------------------------------------------- */

#define LC4K_REPORT_LETTER 'R'

static const char *const k_lc4k_options[] = {
    "timing_report", "tPD",        "Verilog_sim", "timing_netlist",
    "tpd_target",    "tco_target", "tsu_target",  "fmax_target",
    "timing_driven"};
#define LC4K_OPTIONS (int)(sizeof(k_lc4k_options) / sizeof(k_lc4k_options[0]))

typedef struct {
    char value[LC4K_OPTIONS][64]; /* "" not given */
    char report_dir[32];          /* temporary directory of the report */
    char report[PATH_MAX];        /* <report_dir>/<stem>.rpt */
    char fit[PATH_MAX];           /* <pla dir>/<stem>.fit */
} lc4k_fit_t;

static int lc4k_device(const char *fitter, const char *device)
{
    return strcasecmp(fitter, "machfitr") == 0 &&
           (strncasecmp(device, "lc4", 3) == 0 || strncasecmp(device, "la4", 3) == 0);
}

/* the options of the PROPERTY lattice lines of the PLA */
static void lc4k_read_options(lc4k_fit_t *fit, const char *pla)
{
    char line[512];
    FILE *fp = fopen(pla, "rt");
    if (fp == NULL) {
        return;
    }
    int size;
    while ((size = cuplk_read_line(fp, line, sizeof(line))) != -1) {
        char klass[32], name[64], value[64];
        int used = 0;
        if (size < 0 || sscanf(line, "#$ PROPERTY %31s %63[^ =] = %n", klass, name, &used) != 2 || used == 0 ||
            strcasecmp(klass, "lattice") != 0) {
            continue;
        }
        fusecraft_strcpy_trunc(value, sizeof(value), line + used);
        size_t n = strlen(value);
        while (n > 0 && (value[n - 1] == ';' || isspace((unsigned char)value[n - 1]))) {
            value[--n] = '\0';
        }
        int i = 0;
        while (i < LC4K_OPTIONS && strcasecmp(name, k_lc4k_options[i]) != 0) {
            i++;
        }
        /* other names, such as TIMER_DIV, are not options of the fit */
        if (i == LC4K_OPTIONS || n == 0) {
            continue;
        }
        fusecraft_strcpy_trunc(fit->value[i], sizeof(fit->value[i]), value);
    }
    fclose(fp);
}

/* Adds the options and the report directory to argv; argv must have room
 * for 3 * LC4K_OPTIONS + 2 more arguments. */
static int lc4k_prepare(lc4k_fit_t *fit, const char *pla, char **argv, int argc)
{
    char dir[PATH_MAX], stem[PATH_MAX];
    memset(fit, 0, sizeof(*fit));
    fusecraft_split_path(pla, dir, sizeof(dir), stem, sizeof(stem), NULL, 0);
    lc4k_read_options(fit, pla);
    for (int i = 0; i < LC4K_OPTIONS; i++) {
        if (fit->value[i][0] != '\0') {
            argv[argc++] = (char *)"-str";
            argv[argc++] = (char *)k_lc4k_options[i];
            argv[argc++] = fit->value[i];
        }
    }
    snprintf(fit->report_dir, sizeof(fit->report_dir), "C%c%s", LC4K_REPORT_LETTER, g_pid_buf + 1);
    snprintf(fit->report, sizeof(fit->report), "%s/%s.rpt", fit->report_dir, stem);
    snprintf(fit->fit, sizeof(fit->fit), "%s%s.fit", dir, stem);
    argv[argc++] = (char *)"--fitter-reports";
    argv[argc++] = fit->report_dir;
    /* a fit that fails leaves no report of an earlier one */
    unlink(fit->report);
    unlink(fit->fit);
    return argc;
}

/* moves the report beside the PLA as <stem>.fit */
static void lc4k_finish(const lc4k_fit_t *fit)
{
    FILE *in = fopen(fit->report, "rb");
    if (in != NULL) {
        FILE *out = fopen(fit->fit, "wb");
        if (out != NULL) {
            char buf[8192];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
                fwrite(buf, 1, n, out);
            }
            fclose(out);
        }
        fclose(in);
        unlink(fit->report);
    }
#ifdef _WIN32
    _rmdir(fit->report_dir);
#else
    rmdir(fit->report_dir);
#endif
}

/* run the fitter named in runfit.$$$ (see above) and wait for it; sets
 * *phase_ret to 1 if the program cannot be found or started.  *no_fit is
 * set instead of an error when the design does not fit with the XOR form,
 * and with quiet when the fitter fails in any way. */
static int cuplk_run_fitter(int *phase_ret, int *no_fit, int quiet)
{
    char head[256];
    char args[512];
    char device[64];
    char fitter[128];
    char entry[128];
    int pla_format = 0;

    *phase_ret = 0;
    FILE *fp = fusecraft_fopen_ci("runfit.$$$", "rt");
    if (fp == NULL) {
        return 0;
    }
    int head_size = cuplk_read_line(fp, head, sizeof(head));
    int args_size = cuplk_read_line(fp, args, sizeof(args));
    fclose(fp);
    unlink("runfit.$$$");
    if (head_size == -2 || args_size == -2) {
        cuplk_fitter_error(2, "fitter command line is too long", "");
        *phase_ret = 1;
        return 0;
    }

    device[0] = fitter[0] = entry[0] = '\0';
    sscanf(head, "%d %63s %127s %127s", &pla_format, device, fitter, entry);
    if (pla_format < 2 || pla_format > 15 || fitter[0] == '\0' || strcmp(fitter, ".") == 0) {
        return 0;
    }

    /* The library names "find1502" etc. for the ATF1502/1504/1508: a small
     * launcher (find150x.exe) whose only job is to locate fit150x.exe on PATH
     * and start it with the same arguments.  That lookup is done here. */
    if (strncmp(fitter, "find", 4) == 0) {
        memmove(fitter + 3, fitter + 4, strlen(fitter + 4) + 1);
        fitter[1] = 'i';
        fitter[2] = 't';
    }

    char program[PATH_MAX];
    char wine_cmd[PATH_MAX];
    char *argv[CUPLK_FITTER_MAX_ARGS + 8 + 3 * LC4K_OPTIONS + 2];
    static lc4k_fit_t lc4k;
    int argc = 0;

    int kind = runfit_find_fitter(fitter, g_na[2], program, sizeof(program));
    if (kind == 2) {
        /* a Windows fitter needs Wine: $FUSECRAFT_WINE (may carry options) or wine on PATH */
        const char *env_wine = fusecraft_getenv("FUSECRAFT_WINE");
        if (env_wine != NULL && env_wine[0] != '\0') {
            snprintf(wine_cmd, sizeof(wine_cmd), "%s", env_wine);
            for (char *tok = strtok(wine_cmd, " "); tok != NULL && argc < 6; tok = strtok(NULL, " ")) {
                argv[argc++] = tok;
            }
        } else if (runfit_find_in_path("wine", wine_cmd, sizeof(wine_cmd))) {
            argv[argc++] = wine_cmd;
        } else {
            kind = 0;
        }
    }
    if (kind == 0) {
        cuplk_fitter_error(5, "could not find program:  ", fitter);
        *phase_ret = 1;
        return 0;
    }
    argv[argc++] = program;
    int count = cuplk_fitter_args(args, argv + argc, CUPLK_FITTER_MAX_ARGS - argc);
    if (count < 0) {
        cuplk_fitter_error(2, "invalid fitter command arguments for:  ", fitter);
        *phase_ret = 1;
        return 0;
    }
    int lc4k_fit = count > 0 && lc4k_device(fitter, device);
    argc += count;
    if (lc4k_fit) {
        argc = lc4k_prepare(&lc4k, argv[argc - count], argv, argc);
    }
    argv[argc] = NULL;

    print_flushed("%s\n", fitter);
    fflush(stdout);
    time_t start = time(NULL);
    /* the Atmel fitters read atmel.std from $FITTERDIR */
    char fitter_dir[PATH_MAX];
    const char *fitter_dir_env = NULL;
    if (kind == 2) {
        snprintf(fitter_dir, sizeof(fitter_dir), "%s", program);
        char *sep = strrchr(fitter_dir, '/');
        if (sep != NULL) {
            *sep = '\0';
            fitter_dir_env = fitter_dir;
        }
    }
    const char *progs[] = { argv[0], NULL };
    int rc = runfit_spawn(progs, argv, fitter_dir_env);
    if (lc4k_fit) {
        lc4k_finish(&lc4k);
    }
    /* exit status 127 counts as a failure to start, as from a shell that
     * did not find the program */
    if (rc == RUNFIT_NOT_STARTED || rc == 127) {
        cuplk_fitter_error(2, "could not execute program:  ", fitter);
        *phase_ret = 1;
        return 0;
    }
    print_flushed("time: %ld secs\n", (long)(time(NULL) - start));
    /* a fitter ends with a non-zero status when the design does not fit or
     * it could not read its input; the reason is in its own messages */
    if (quiet && rc != 0) {
        *no_fit = 1;
    } else if (rc == RUNFIT_ABNORMAL) {
        cuplk_fitter_error(11, "Fatal fitter error during processing", "");
        *phase_ret = 1;
    } else if (rc != 0) {
        if (cupl_xor_form_written && !cupl_xor_form_off) {
            /* compiled again with every XOR multiplied out (the driver) */
            *no_fit = 1;
            return 0;
        }
        cuplk_fitter_error(10, "Fitter could not fit design", "");
        *phase_ret = 1;
    }
    return 0;
}

/* -------------------------------------------------------------------------
 * XOR form, auto (doc/pla-xor.md)
 *
 * When expand_run writes the XOR form in auto mode, the design is fitted a
 * second time with every XOR multiplied out, and the better result is kept:
 * the one with fewer macrocells, then fewer product terms, then the shorter
 * worst-case delay.  The files of the first result are kept in memory while
 * the second one is made: those of the design in the source directory (its
 * base name or the Name field, then one extension) and the temporary files
 * of the phases.  The macrocells and terms come from the fit report, the
 * delay from the summary file the native fitters write when
 * $FUSECRAFT_FIT_SUMMARY names one.
 * ------------------------------------------------------------------------- */

/* the work (expand_progress_tick calls) the second compile may take to
 * multiply every XOR out: the wide parity functions, whose sums of products
 * grow exponentially, would otherwise take minutes or more there and in the
 * fitter */
#define XF_EXPAND_BUDGET 8000000L
#define XF_SUMMARY_LETTER 'S'

typedef struct {
    char *name;
    unsigned char *data;
    size_t size;
} xf_file_t;

typedef struct {
    int fits;
    long cells, terms;          /* -1 not known */
    double delay;               /* ns, < 0 not known */
    xf_file_t *files;
    int n_files;
    int failed;                 /* a file could not be read */
    int too_large;              /* multiplied out: over XF_EXPAND_BUDGET */
    int no_compile;             /* multiplied out: a phase failed */
} xf_result_t;

static char g_xf_dir[PATH_MAX];         /* the source directory, "" the current one */
static char g_xf_base[PATH_MAX];        /* base name of the design's files */
static char g_xf_name[PATH_MAX];        /* the base name of the .jed file (Name field) */

/* the summary file of the fitter, a temporary file of the kernel */
static void xf_summary_name(char *buf, size_t size)
{
    snprintf(buf, size, "C%c%s", XF_SUMMARY_LETTER, g_pid_buf + 1);
}

static void xf_setenv(const char *value)
{
#ifdef _WIN32
    _putenv_s("FUSECRAFT_FIT_SUMMARY", value != NULL ? value : "");
#else
    if (value != NULL) {
        setenv("FUSECRAFT_FIT_SUMMARY", value, 1);
    } else {
        unsetenv("FUSECRAFT_FIT_SUMMARY");
    }
#endif
}

/* the source directory and the base names of the design's files */
static void xf_names(void)
{
    const char *src = fusecraft_skip_dot_dir(g_na[5]);
    size_t n = strlen(src);
    while (n > 0 && src[n - 1] != '/' && src[n - 1] != '\\' && src[n - 1] != ':') {
        n--;
    }
    snprintf(g_xf_dir, sizeof(g_xf_dir), "%.*s", (int)n, src);
    fusecraft_design_file_name(g_xf_base, sizeof(g_xf_base), "", src, "");
    fusecraft_design_file_name(g_xf_name, sizeof(g_xf_name), "", cupl_design_name, "");
}

/* name is base "." extension, the extension without a dot */
static int xf_base_file(const char *name, const char *base)
{
    size_t n = strlen(base);
    return n > 0 && strncasecmp(name, base, n) == 0 && name[n] == '.' && name[n + 1] != '\0' &&
           strchr(name + n + 1, '.') == NULL;
}

/* a temporary file of the phases: C, a letter and the six digits of the id */
static int xf_temp_file(const char *name)
{
    return name[0] == 'C' && name[1] >= 'A' && name[1] <= 'Z' && strcmp(name + 2, g_pid_buf + 1) == 0;
}

/* the files of the design: path, call fn(path, arg) */
typedef void (*xf_fn)(const char *path, void *arg);

static void xf_each_in(const char *dir, int design, int temp, xf_fn fn, void *arg)
{
    char path[PATH_MAX * 2];
#ifdef _WIN32
    struct _finddata_t fd;
    snprintf(path, sizeof(path), "%s*", dir[0] != '\0' ? dir : "");
    intptr_t h = _findfirst(path, &fd);
    if (h == -1) {
        return;
    }
    do {
        const char *name = fd.name;
        if ((fd.attrib & _A_SUBDIR) == 0 &&
            ((design && (xf_base_file(name, g_xf_base) || xf_base_file(name, g_xf_name))) ||
             (temp && xf_temp_file(name)))) {
            snprintf(path, sizeof(path), "%s%s", dir, name);
            fn(path, arg);
        }
    } while (_findnext(h, &fd) == 0);
    _findclose(h);
#else
    DIR *d = opendir(dir[0] != '\0' ? dir : ".");
    if (d == NULL) {
        return;
    }
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        const char *name = de->d_name;
        struct stat st;
        if ((design && (xf_base_file(name, g_xf_base) || xf_base_file(name, g_xf_name))) ||
            (temp && xf_temp_file(name))) {
            snprintf(path, sizeof(path), "%s%s", dir, name);
            if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
                fn(path, arg);
            }
        }
    }
    closedir(d);
#endif
}

static void xf_each(xf_fn fn, void *arg)
{
    xf_each_in(g_xf_dir, 1, g_xf_dir[0] == '\0', fn, arg);
    if (g_xf_dir[0] != '\0') {
        xf_each_in("", 0, 1, fn, arg);
    }
}

/* the contents of a file; NULL if it cannot be read */
static unsigned char *xf_read(const char *path, size_t *size)
{
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return NULL;
    }
    size_t cap = 4096, n = 0;
    unsigned char *data = malloc(cap);
    while (data != NULL) {
        n += fread(data + n, 1, cap - n, fp);
        if (n < cap) {
            break;
        }
        unsigned char *more = realloc(data, cap * 2);
        if (more == NULL) {
            free(data);
            data = NULL;
            break;
        }
        data = more;
        cap *= 2;
    }
    if (data != NULL && ferror(fp)) {
        free(data);
        data = NULL;
    }
    fclose(fp);
    *size = n;
    return data;
}

static void xf_save_one(const char *path, void *arg)
{
    xf_result_t *r = arg;
    if (r->failed) {
        return;
    }
    size_t size = 0;
    unsigned char *data = xf_read(path, &size);
    char *name = malloc(strlen(path) + 1);
    xf_file_t *files = data != NULL && name != NULL
                           ? realloc(r->files, (size_t)(r->n_files + 1) * sizeof(*files))
                           : NULL;
    if (files == NULL) {
        free(data);
        free(name);
        r->failed = 1;
        return;
    }
    strcpy(name, path);
    r->files = files;
    r->files[r->n_files].name = name;
    r->files[r->n_files].data = data;
    r->files[r->n_files].size = size;
    r->n_files++;
}

static void xf_free(xf_result_t *r)
{
    for (int i = 0; i < r->n_files; i++) {
        free(r->files[i].name);
        free(r->files[i].data);
    }
    free(r->files);
    r->files = NULL;
    r->n_files = 0;
}

/* keep the files of the design in memory; 0 if one cannot be read */
static int xf_save(xf_result_t *r)
{
    r->failed = 0;
    xf_each(xf_save_one, r);
    if (r->failed) {
        xf_free(r);
        return 0;
    }
    return 1;
}

/* a file the saved result does not have is removed */
static void xf_remove_new(const char *path, void *arg)
{
    const xf_result_t *r = arg;
    for (int i = 0; i < r->n_files; i++) {
        if (strcmp(r->files[i].name, path) == 0) {
            return;
        }
    }
    unlink(path);
}

/* bring the files of the design back to a saved result; files that are the
 * same are not written */
static int xf_restore(xf_result_t *r)
{
    int ok = 1;
    xf_each(xf_remove_new, r);
    for (int i = 0; i < r->n_files; i++) {
        const xf_file_t *f = &r->files[i];
        size_t size = 0;
        unsigned char *now = xf_read(f->name, &size);
        int same = now != NULL && size == f->size && memcmp(now, f->data, size) == 0;
        free(now);
        if (same) {
            continue;
        }
        FILE *fp = fopen(f->name, "wb");
        if (fp == NULL || fwrite(f->data, 1, f->size, fp) != f->size) {
            ok = 0;
        }
        if (fp != NULL && fclose(fp) != 0) {
            ok = 0;
        }
    }
    return ok;
}

/* the macrocells and product terms of the fit report, the delay of the
 * fitter's summary */
static void xf_measure(xf_result_t *r)
{
    char path[PATH_MAX * 2];
    char line[512];
    r->cells = r->terms = -1;
    r->delay = -1;
    snprintf(path, sizeof(path), "%s%s.fit", g_xf_dir, g_xf_base);
    FILE *fp = fusecraft_fopen_ci(path, "rt");
    if (fp != NULL) {
        while (fgets(line, sizeof(line), fp) != NULL) {
            long a, b, c;
            /* ATF150x: "Total Nodes+FB/MCells  13/64  (20%)", "Total Pts  78";
             * XC9500XL: "Logic: 3 macrocells, 0 registers, 23 product terms" */
            if (sscanf(line, "Total Nodes+FB/MCells %ld", &a) == 1) {
                r->cells = a;
            } else if (sscanf(line, "Total Pts %ld", &a) == 1) {
                r->terms = a;
            } else if (sscanf(line, "Logic: %ld macrocells, %ld registers, %ld product terms", &a, &b, &c) == 3) {
                r->cells = a;
                r->terms = c;
            }
        }
        fclose(fp);
    }
    xf_summary_name(path, sizeof(path));
    fp = fopen(path, "rt");
    if (fp != NULL) {
        while (fgets(line, sizeof(line), fp) != NULL) {
            double d;
            if (sscanf(line, "delay %lf", &d) == 1) {
                r->delay = d;
            }
        }
        fclose(fp);
        unlink(path);
    }
}

/* > 0 when the XOR form is the better result, < 0 when the multiplied-out
 * one is, 0 when neither is; *why says by what */
static int xf_compare(const xf_result_t *x, const xf_result_t *f, const char **why)
{
    *why = "";
    if (f->too_large) {
        *why = "the sum of products is too large";
        return 1;
    }
    if (f->no_compile) {
        *why = "the design does not compile multiplied out";
        return 1;
    }
    if (!f->fits) {
        *why = "the design does not fit multiplied out";
        return 1;
    }
    if (x->cells < 0 || x->terms < 0 || f->cells < 0 || f->terms < 0) {
        *why = "the fit reports give no sizes";
        return 1;
    }
    if (x->cells != f->cells) {
        *why = "fewer macrocells";
        return x->cells < f->cells ? 1 : -1;
    }
    if (x->terms != f->terms) {
        *why = "fewer product terms";
        return x->terms < f->terms ? 1 : -1;
    }
    /* the delays as the reports give them, in tenths of a ns */
    long xd = x->delay >= 0 ? (long)(x->delay * 10 + 0.5) : -1;
    long fd = f->delay >= 0 ? (long)(f->delay * 10 + 0.5) : -1;
    if (xd >= 0 && fd >= 0 && xd != fd) {
        *why = "shorter delay";
        return xd < fd ? 1 : -1;
    }
    *why = "the same size and delay";
    return 0;
}

static void xf_size_text(char *buf, size_t size, const xf_result_t *r, int delay)
{
    if (r->too_large) {
        snprintf(buf, size, "too large, not fitted");
    } else if (r->no_compile) {
        snprintf(buf, size, "does not compile");
    } else if (!r->fits) {
        snprintf(buf, size, "does not fit");
    } else if (r->cells < 0 || r->terms < 0) {
        snprintf(buf, size, "fits");
    } else if (delay && r->delay >= 0) {
        snprintf(buf, size, "%ld macrocells / %ld terms / %.1f ns", r->cells, r->terms, r->delay);
    } else {
        snprintf(buf, size, "%ld macrocells / %ld terms", r->cells, r->terms);
    }
}

/* the line that says which form was kept: on the screen and at the end of
 * the kept fit report */
static void xf_report(const xf_result_t *x, const xf_result_t *f, int keep_xor, const char *why)
{
    char a[96], b[96], path[PATH_MAX * 2];
    int delay = x->fits && f->fits && x->cells == f->cells && x->terms == f->terms;
    xf_size_text(a, sizeof(a), x, delay);
    xf_size_text(b, sizeof(b), f, delay);
    char text[400];
    snprintf(text, sizeof(text), "XOR form: %s; multiplied out: %s; keeping the %s (%s).", a, b,
             keep_xor ? "XOR form" : "multiplied-out form", why);
    print_flushed("%s\n", text);
    snprintf(path, sizeof(path), "%s%s.fit", g_xf_dir, g_xf_base);
    /* Append only if the fitter produced a report. */
#ifdef _WIN32
    int fd = _open(path, _O_WRONLY | _O_APPEND | _O_BINARY);
    if (fd < 0) return;
    FILE *fp = _fdopen(fd, "ab");
    if (!fp) { _close(fd); return; }
#else
    int fd = open(path, O_WRONLY | O_APPEND);
    if (fd < 0) return;
    FILE *fp = fdopen(fd, "a");
    if (!fp) { close(fd); return; }
#endif
    fprintf(fp, "\n%s\n", text);
    fclose(fp);
}

/* run one compiler/simulator phase; returns 1 for an unknown phase id */
static int cuplk_dispatch_phase(
    cuplk_phase_t *phase,
    const char *override_name,
    const char *override_proc,
    const char *arg_str,
    int argc,
    char **argv,
    int retry_minimize,
    int *phase_ret,
    int unused2)
{
    (void)override_proc;
    (void)arg_str;
    (void)unused2;

    switch (phase->id) {
    case 2:
        *phase_ret = preprocess_run_source(argc, argv,
                                           g_rtl_input[0] ? g_rtl_input : NULL);
        return 0;
    case 3:
        *phase_ret = parse_run(argc, argv);
        return 0;
    case 4:
        *phase_ret = expand_run(argc, argv);
        return 0;
    case 5:
        *phase_ret = fusemap_run(argc, argv, retry_minimize);
        return 0;
    case 6:
        *phase_ret = minimize_run(argc, argv);
        return 0;
    case 8:
        if (g_sim_virtual) {
            *phase_ret = sim_run(1, argc, argv);
        } else {
            *phase_ret = sim_run(0, argc, argv);
        }
        return 0;
    case 9: /* fitter */
        if (override_name && override_name[0] != '&') {
            *phase_ret = system(override_name);
        } else {
            *phase_ret = 0;
        }
        return 0;
    default:
        return 1;
    }
}

/* cupl_driver_run - compiler kernel entry point.  Returns the sum of the
 * phase results. */
int cupl_driver_run(const struct cupl_options *opt)
{
    g_rtl_input[0] = '\0';
    if (cupl_prepare_rtl(opt, g_rtl_input, sizeof(g_rtl_input))) return 1;
    char abel_device[sizeof(opt->device)] = "";
    int abel = !g_rtl_input[0] && cupl_is_abel_source(opt->source);
    if (abel &&
        cupl_prepare_abel(opt, g_rtl_input, sizeof(g_rtl_input), abel_device, sizeof(abel_device)))
        return 1;
    int palasm = cupl_is_palasm_source(opt->source);
    if (palasm && cupl_prepare_palasm(opt, g_rtl_input, sizeof(g_rtl_input))) return 1;
    /* a GALasm source is a .pld file that starts with the GAL */
    if (!g_rtl_input[0] && !palasm && cupl_is_galasm_source(opt->source) &&
        cupl_prepare_galasm(opt, g_rtl_input, sizeof(g_rtl_input)))
        return 1;
    const struct cupl_options *palasm_options = opt;  /* names the .pds source */
    struct cupl_options rtl_options;
    if (g_rtl_input[0]) {
        /* Legacy phases strip .pld when deriving artifact paths. Give them
         * that naming convention while preprocess reads the .synth file.
         * A generated Name must never change the user's output basename. */
        rtl_options = *opt;
        char *dot = strrchr(rtl_options.source, '.');
        if (!dot || (size_t)(dot - rtl_options.source) + 5 > sizeof(rtl_options.source)) {
            fprintf(stderr, "%s: the design path is too long.\n", palasm ? "PALASM" : "Verilog");
            return 1;
        }
        strcpy(dot, ".pld");
        add_flag(&rtl_options, 'n', 0);
        rtl_options.flag_n = 1;
        if (abel_device[0])
            snprintf(rtl_options.device, sizeof(rtl_options.device), "%s", abel_device);
        /* -c writes <design>.pds, which is the source itself here */
        if (palasm && remove_single_flag(&rtl_options, 'c'))
            fprintf(stderr, "PALASM: the design is already PALASM source; -c is ignored.\n");
        /* -za writes <design>.abl, the source itself for ABEL-HDL designs */
        if (abel && remove_flag_pair(&rtl_options, 'z', 'a'))
            fprintf(stderr, "ABEL-HDL: the design is already ABEL-HDL source; -za is ignored.\n");
        opt = &rtl_options;
    }
    char local_arg_buf[1024];
    int phase_ret = 0;
    int dispatch_err = 0;
    int total_status = 0;
    int failed_phase = 0;
    int rerun = 0;                      /* phases run again after a retry */
    int xf_stage = 0;                   /* auto: 1 while the design is fitted multiplied out */
    xf_result_t xf_xor;                 /* auto: the result of the XOR form */
    memset(&xf_xor, 0, sizeof(xf_xor));
    int retry_m4 = strlen(opt->flags) + 2 < sizeof(g_flags_buf);
    for (char level = '0'; level <= '4'; level++)
        if (has_flag_pair(opt->flags, 'm', level)) retry_m4 = 0;
    /* PALASM: an output that overflows is tried once as its complement */
    int retry_polarity = palasm;
    int retry_minimize = retry_m4 || retry_polarity;

    time_t start_time = time(NULL);

    for (int i = 0; g_phases[i].init != 2; i++) {
        g_phases[i].active = g_phases[i].init;
    }
    if (opt->run_fitter) {
        g_phases[6].active = 1;
    }
    if (opt->run_simulator) {
        g_phases[7].active = 1;
    }
    g_sim_virtual = 0;
    g_err_prefix_printed = 0;
    cupl_xor_form_off = 0;
    cupl_xor_form_budget = 0;
    cupl_xor_form_written = 0;

    memset(g_flags_buf, 0, sizeof(g_flags_buf));
    snprintf(g_flags_buf, sizeof(g_flags_buf), "%s", opt->flags);
    snprintf(g_pid_buf, sizeof(g_pid_buf), "&%06d", 0);
    snprintf(g_lib_buf, sizeof(g_lib_buf), "%s", opt->library);
    snprintf(g_dev_buf, sizeof(g_dev_buf), "%s", opt->device);
    snprintf(g_source_buf, sizeof(g_source_buf), "%s", opt->source);
    g_na[0] = "cupl";
    g_na[1] = "&";
    g_na[2] = g_lib_buf;
    g_na[3] = g_pid_buf;
    g_na[4] = g_dev_buf[0] != '\0' ? g_dev_buf : "&";
    g_na[5] = g_source_buf;
    g_na[6] = g_flags_buf;
    g_na[7] = "~";
    g_na[8] = NULL;

    print_flushed("\n%s %s cupl: Universal Compiler for Programmable Logic\n", PROGRAM_NAME, PROGRAM_VERSION);
    print_flushed("%s\n\n", PROGRAM_COPYRIGHT);

    char saved_cwd[PATH_MAX];
    char abs_lib_buf[PATH_MAX];
    char abs_work_buf[PATH_MAX];
    char short_src_buf[512];
    int did_chdir = fusecraft_enter_long_source_dir(
        &g_na[5],
        &g_na[2],
        NULL,
        saved_cwd, sizeof(saved_cwd),
        abs_lib_buf, sizeof(abs_lib_buf),
        abs_work_buf, sizeof(abs_work_buf),
        short_src_buf, sizeof(short_src_buf));

    cuplk_phase_t *phase = &g_phases[0];
    while (phase->active != 2 && dispatch_err == 0 && phase_ret == 0) {
        if (phase->active == 1) {
            if (phase->id == 8) {
                cuplk_select_simulator();
            }
            g_na[0] = phase->name;
            local_arg_buf[0] = '\0';

            if (phase->arg != NULL && phase->arg[0] != '\0') {
                /* the simulator gets j, n and w and its own flags */
                memset(g_flags_buf, 0, sizeof(g_flags_buf));
                snprintf(g_flags_buf, sizeof(g_flags_buf), "&%s%s%s%sv", opt->flag_j ? "j" : "",
                         opt->flag_n ? "n" : "", opt->flag_w ? "w" : "", phase->arg);
                g_na[6] = g_flags_buf;
            }

            for (int i = 1; i < g_na_argc; i++) {
                size_t cur_len = strlen(local_arg_buf);
                snprintf(local_arg_buf + cur_len, sizeof(local_arg_buf) - cur_len, "%s ", g_na[i]);
            }

            /* The rerun of the phases before minimize after a retry reads
             * the same input; they already printed their messages. */
            phase_stdout_muted = rerun && phase->id >= 2 && phase->id <= 4;
            if (phase->id != 9 && !phase_stdout_muted) {
                print_flushed("%s\n", phase->name);
            }
            time_t phase_start = time(NULL);
            if (phase->id == 9) {
                int no_fit = 0;
                char summary[32];
                /* auto: fitted with the XOR form, then multiplied out */
                int first = xf_stage == 0 && cupl_xor_form_auto && cupl_xor_form_written && !cupl_xor_form_off;
                int second = xf_stage == 1;
                if (first || second) {
                    xf_summary_name(summary, sizeof(summary));
                    unlink(summary);
                    xf_setenv(summary);
                }
                dispatch_err = cuplk_run_fitter(&phase_ret, &no_fit, second);
                if (first || second) {
                    xf_setenv(NULL);
                }
                if (first && !no_fit && !dispatch_err && phase_ret == 0) {
                    /* a fitter whose report gives no sizes cannot be
                     * compared: the XOR form stays */
                    xf_names();
                    xf_measure(&xf_xor);
                    if (xf_xor.cells >= 0 && xf_xor.terms >= 0 && xf_save(&xf_xor)) {
                        xf_xor.fits = 1;
                        print_flushed("Fitting the design again with every XOR multiplied out, to compare.\n");
                        xf_stage = 1;
                        cupl_xor_form_off = 1;
                        cupl_xor_form_budget = XF_EXPAND_BUDGET;
                        rerun = 1;
                        phase = &g_phases[1];
                        continue;
                    }
                } else if (second) {
                    xf_result_t flat;
                    memset(&flat, 0, sizeof(flat));
                    flat.fits = !no_fit && !dispatch_err && phase_ret == 0;
                    if (flat.fits) {
                        xf_measure(&flat);
                    }
                    const char *why;
                    int keep_xor = xf_compare(&xf_xor, &flat, &why) > 0;
                    if (keep_xor && !xf_restore(&xf_xor)) {
                        cuplk_fitter_error(13, "could not restore the files of the XOR form", "");
                        phase_ret = 1;
                    } else if (keep_xor) {
                        dispatch_err = 0;
                        phase_ret = 0;
                    }
                    xf_report(&xf_xor, &flat, keep_xor, why);
                    xf_free(&xf_xor);
                    xf_stage = 2;
                    no_fit = 0;
                }
                if (no_fit) {
                    /* The fitter's input kept some XORs (doc/pla-xor.md).
                     * The design is compiled again with every XOR
                     * multiplied out, the input of any fitter. */
                    print_flushed("The design does not fit with XOR kept; retrying with every XOR multiplied out.\n");
                    cupl_xor_form_off = 1;
                    rerun = 1;
                    phase = &g_phases[1];
                    continue;
                }
            } else {
                dispatch_err = cuplk_dispatch_phase(
                    phase, phase->name, phase->name,
                    local_arg_buf, g_na_argc, (char **)g_na, retry_minimize, &phase_ret, 0);
            }
            time_t phase_end = time(NULL);
            if (phase->id != 9 && !phase_stdout_muted) {
                print_flushed("time: %ld secs\n", (long)(phase_end - phase_start));
            }
            phase_stdout_muted = 0;
            if (phase->id == 4) {
                cupl_xor_form_budget = 0;
            }
            if (xf_stage == 1 && phase->id != 9 && (phase_ret != 0 || dispatch_err != 0) &&
                !(phase->id == 5 && phase_ret == CUPL_RETRY_MINIMIZATION && !dispatch_err)) {
                /* auto: the design cannot be compiled multiplied out, or
                 * not within XF_EXPAND_BUDGET */
                xf_result_t flat;
                const char *why;
                memset(&flat, 0, sizeof(flat));
                flat.too_large = cupl_xor_form_over_budget;
                flat.no_compile = !flat.too_large;
                xf_stage = 2;
                if (xf_restore(&xf_xor)) {
                    xf_compare(&xf_xor, &flat, &why);
                    xf_report(&xf_xor, &flat, 1, why);
                    xf_free(&xf_xor);
                    phase_ret = 0;
                    dispatch_err = 0;
                    phase = &g_phases[7];
                    continue;
                }
                xf_free(&xf_xor);
            }
            if (phase->id == 5 && phase_ret == CUPL_RETRY_MINIMIZATION && !dispatch_err &&
                !retry_m4) {
                /* PALASM: write the outputs that overflow as complements
                 * (doc/palasm.md); without any, compile once more to
                 * report the outputs */
                char names[1024], done[1024] = "";
                fusecraft_strcpy_trunc(names, sizeof(names), fusemap_capacity_names());
                retry_polarity = 0;
                retry_minimize = 0;
                int complemented = names[0] ? cupl_palasm_complement(palasm_options, names, done,
                                                                     sizeof(done)) : 0;
                if (complemented < 0) {
                    total_status += 1;
                    failed_phase = phase->id;
                    break;
                }
                if (complemented > 0)
                    print_flushed("Product terms exceed device capacity; retrying with the "
                                  "complement of %s.\n", done);
                rerun = 1;
                phase_ret = 0;
                phase = &g_phases[1];
                continue;
            }
            if (phase->id == 5 && phase_ret == CUPL_RETRY_MINIMIZATION && !dispatch_err) {
                print_flushed("Product terms exceed device capacity; retrying with Espresso (-m4).\n");
                strcat(g_flags_buf, "m4");
                retry_m4 = 0;
                retry_minimize = retry_polarity;
                rerun = 1;
                phase_ret = 0;
                /* Every phase consumes its predecessor's temporary file.
                 * Rebuild them so all outputs describe the final cover. */
                phase = &g_phases[1];
                continue;
            }
            total_status += phase_ret + dispatch_err;
            if (phase_ret != 0 || dispatch_err != 0) {
                failed_phase = phase->id;
            }
#ifdef FUSECRAFT_PHASE_TEST
            /* tests/phasediff: stop after the named phase and keep its files */
            {
                const char *stop_after = fusecraft_getenv("FUSECRAFT_STOP_AFTER");
                if (stop_after != NULL && strcmp(stop_after, phase->name) == 0) {
                    if (did_chdir && chdir(saved_cwd) != 0) {
                        /* best-effort restore */
                    }
                    return total_status;
                }
            }
#endif
        }
        phase++;
    }

    xf_free(&xf_xor);
    /* Clean up temporary intermediate files CA..CZ<pid> (incl. CM<pid>) and runfit.$$$ */
    unlink("runfit.$$$");
    for (int i = 0; i < 26; i++) {
        char tmp_path[PATH_MAX];
        snprintf(tmp_path, sizeof(tmp_path), "C%c%s", i + 'A', g_pid_buf + 1);
        unlink(tmp_path);
    }

    if (did_chdir) {
        if (chdir(saved_cwd) != 0) {
            /* best-effort restore */
        }
    }

    time_t end_time = time(NULL);
    if (failed_phase == 0) {
        print_flushed("\nTotal elapsed time: %ld sec\n", (long)(end_time - start_time));
    } else {
        /* a failed compile ends with a message that names its kind: errors
         * in the fuse map, in the simulation, or anything else, which stops
         * the compile earlier */
        const char *msg = failed_phase == 5   ? "CUPL errors encountered!"
                          : failed_phase == 8 ? "CSIM errors encountered!"
                                              : "Fatal CUPL errors encountered ... program aborted!";
        print_flushed("Total time: %ld secs\n", (long)(end_time - start_time));
        print_flushed("\n%s", msg);
    }
    return total_status;
}
