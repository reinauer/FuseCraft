/* SPDX-License-Identifier: BSD-2-Clause
 * Stage an editable project beside its destination: the recovered
 * sources, the original map, project.json and validate.py, which
 * rebuilds the design and compares it with the original. No path from
 * the input or a user-supplied signal is used as an output filename.
 */
#ifdef __linux__
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif
#include "platform.h"
#include "sim_export.h"
#include "graph.h"
#include "jedread.h"
#include "max7.h"
#include "../isplsi.h"
#include "pof.h"
#include "source.h"
#include "../lc4k/lc4k_dev.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#define rmdir _rmdir
#endif

static int publish(const char *stage, const char *dest)
{
#ifdef _WIN32
    return MoveFileA(stage, dest) != 0;
#elif defined(__APPLE__)
    return renamex_np(stage, dest, RENAME_EXCL) == 0;
#elif defined(__linux__) && defined(RENAME_NOREPLACE)
    return renameat2(AT_FDCWD, stage, AT_FDCWD, dest, RENAME_NOREPLACE) == 0;
#else
    (void)stage;
    (void)dest;
    return 0;
#endif
}

/* The staging directory and the files written into it. */
enum { STAGE_FILES = 12 };
typedef struct {
    char dir[PATH_MAX];
    char files[STAGE_FILES][PATH_MAX];
    int nfiles;
} stage_t;

static int stage_open(stage_t *s, const char *dest, char *error, size_t size)
{
    memset(s, 0, sizeof(*s));
    if (!*dest || !access(dest, F_OK)) {
        snprintf(error, size, "project needs a new directory");
        return 0;
    }
    for (unsigned attempt = 0; attempt < 100; attempt++) {
        int n = snprintf(s->dir, sizeof(s->dir), "%s.tmp.%ld.%u", dest, (long)getpid(), attempt);
        if (n < 0 || (size_t)n + 32 >= sizeof(s->dir)) break;
#ifdef _WIN32
        if (!_mkdir(s->dir)) return 1;
#else
        if (!mkdir(s->dir, 0700)) return 1;
#endif
        if (errno != EEXIST) break;
    }
    snprintf(error, size, "cannot stage project beside %s", dest);
    return 0;
}

/* The path of a new file NAME in the stage. */
static const char *stage_file(stage_t *s, const char *name)
{
    if (s->nfiles == STAGE_FILES) return NULL;
    char *path = s->files[s->nfiles++];
    snprintf(path, PATH_MAX, "%s/%s", s->dir, name);
    return path;
}

static int stage_close(stage_t *s, const char *dest, int ok, char *error, size_t size)
{
    if (ok) ok = publish(s->dir, dest);
    if (!ok) {
        if (!*error) snprintf(error, size, "cannot write or exclusively publish project %s", dest);
        for (int i = 0; i < s->nfiles; i++) unlink(s->files[i]);
        rmdir(s->dir);
    }
    return ok;
}

static int write_file(const char *path, const char *text)
{
    FILE *f = path ? fopen(path, "wb") : NULL;
    int ok = f && fputs(text, f) >= 0;
    if (f && fclose(f)) ok = 0;
    return ok;
}

/* The original map, byte for byte: the reference of validate.py. */
static int copy_original(stage_t *s, const char *path, const char **name)
{
    const char *dot = strrchr(path, '.');
    *name = dot && (!strcmp(dot, ".pof") || !strcmp(dot, ".POF")) ? "original.pof" :
            dot && (!strcmp(dot, ".prg") || !strcmp(dot, ".PRG")) ? "original.prg" : "original.jed";
    const char *copy = stage_file(s, *name);
    FILE *in = fopen(path, "rb"), *out = copy ? fopen(copy, "wb") : NULL;
    int ok = in && out;
    char buffer[8192];
    size_t n;
    while (ok && (n = fread(buffer, 1, sizeof(buffer), in)) > 0)
        ok = fwrite(buffer, 1, n, out) == n;
    if (in && ferror(in)) ok = 0;
    if (in) fclose(in);
    if (out && fclose(out)) ok = 0;
    return ok;
}

static int write_script(stage_t *s)
{
    const char *path = stage_file(s, "validate.py");
    int ok = write_file(path, sim_validate_script);
#ifndef _WIN32
    if (ok) chmod(path, 0755);
#endif
    return ok;
}

static void json_string(FILE *out, const char *text)
{
    fputc('"', out);
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (*p == '"' || *p == '\\') fprintf(out, "\\%c", *p);
        else if (*p < 0x20 || *p >= 0x7f) fprintf(out, "\\u%04x", *p);
        else fputc(*p, out);
    }
    fputc('"', out);
}

static void json_list(FILE *out, const char *const *items)
{
    fputc('[', out);
    for (int i = 0; items && items[i]; i++) {
        if (i) fputs(", ", out);
        json_string(out, items[i]);
    }
    fputc(']', out);
}

/* What project.json says. Steps are NULL-terminated argument vectors
 * that validate.py runs in the project directory; "{library}" stands
 * for -u LIBRARY when jedsim had one. */
enum { MAX_STEPS = 12, MAX_NOTES = 6 };
typedef struct {
    const char *device, *part, *target, *tool, *toolchain, *source, *constraints, *original, *output;
    const char *command, *profile;
    const char *decoder;        /* the -d DEVICE that reads the original, or NULL */
    const char *environment;    /* NAME=VALUE for the steps, or NULL */
    const char *const *steps[MAX_STEPS];
    const char *preserved[MAX_NOTES], *warnings[MAX_NOTES];
    const char *unknown;        /* why the device leaves levels unknown, or NULL */
} manifest_t;

static void json_key(FILE *out, const char *key, const char *value)
{
    if (!value) return;
    fprintf(out, "  \"%s\": ", key);
    json_string(out, value);
    fputs(",\n", out);
}

static int write_manifest(stage_t *s, const manifest_t *m, const sim_options_t *o,
                          const sim_project_env_t *env)
{
    FILE *out = fopen(stage_file(s, "project.json"), "wb");
    if (!out) return 0;
    fputs("{\n", out);
    json_key(out, "device", m->device);
    json_key(out, "family", o->family);
    json_key(out, "part", m->part);
    json_key(out, "target", m->target);
    json_key(out, "tool", m->tool);
    json_key(out, "toolchain", m->toolchain);
    json_key(out, "source", m->source);
    json_key(out, "constraints", m->constraints);
    json_key(out, "profile", m->profile);
    json_key(out, "command", m->command);
    json_key(out, "original", m->original);
    json_key(out, "decoder", m->decoder);
    json_key(out, "output", m->output);
    fputs("  \"steps\": [", out);
    for (int i = 0; i < MAX_STEPS && m->steps[i]; i++) {
        fputs(i ? ",\n    " : "\n    ", out);
        json_list(out, m->steps[i]);
    }
    fputs("\n  ],\n", out);
    if (m->environment) {
        const char *eq = strchr(m->environment, '=');
        fprintf(out, "  \"environment\": {\"%.*s\": ", (int)(eq - m->environment), m->environment);
        json_string(out, eq + 1);
        fputs("},\n", out);
    }
    /* validate.py then also tries jedcompare --match-unknown. */
    json_key(out, "unknown levels", m->unknown);
    json_key(out, "tools", env && env->tools ? env->tools : NULL);
    json_key(out, "library", env && env->library ? env->library : NULL);
    fputs("  \"preserved\": ", out);
    json_list(out, m->preserved);
    fputs(",\n  \"options\": {", out);
    for (unsigned i = 0; i < o->count; i++) {
        fputs(i ? ",\n    " : "\n    ", out);
        json_string(out, o->items[i].key);
        fputs(": ", out);
        json_string(out, o->items[i].value);
    }
    fputs(o->count ? "\n  },\n" : "},\n", out);
    fputs("  \"not carried\": [", out);
    for (unsigned i = 0, n = 0; i < o->count; i++) {
        if (o->items[i].carried) continue;
        fputs(n++ ? ", " : "", out);
        json_string(out, o->items[i].key);
    }
    fputs("],\n  \"warnings\": ", out);
    json_list(out, m->warnings);
    fputs(",\n  \"validation\": \"not run: python3 validate.py rebuilds the design and compares it"
          " with the original\"\n}\n", out);
    int ok = !ferror(out);
    if (fclose(out)) ok = 0;
    return ok;
}

/* Add a warning for the options that the target cannot set. */
static void lost_options(manifest_t *m, const sim_options_t *o, char *text, size_t size)
{
    size_t n = 0;
    *text = '\0';
    for (unsigned i = 0; i < o->count && n + 1 < size; i++) {
        if (o->items[i].carried) continue;
        int w = snprintf(text + n, size - n, "%s%s %s", n ? ", " : "Not carried over: ",
                         o->items[i].key, o->items[i].value);
        if (w < 0) break;
        n += (size_t)w < size - n ? (size_t)w : size - n - 1;
    }
    if (!*text) return;
    for (int i = 0; i < MAX_NOTES - 1; i++)
        if (!m->warnings[i]) {
            m->warnings[i] = text;
            break;
        }
}

/* ---- ATF150x: a CUPL project fitted by fit150x ---- */

static const char *pin_signal(const sim_equations_t *e, unsigned pin)
{
    for (unsigned i = 0; i < e->nsignals; i++)
        if (e->signals[i].pin == pin && e->signals[i].role != SIM_EQ_NODE &&
            e->signals[i].role != SIM_EQ_INTERMEDIATE) return e->signals[i].name;
    return NULL;
}

static int option_is(sim_options_t *o, const char *key, const char *value)
{
    sim_option_t *item = sim_option_find(o, key);
    return item && !strcmp(item->value, value);
}

static void carry(sim_options_t *o, const char *key)
{
    sim_option_t *item = sim_option_find(o, key);
    if (item) item->carried = 1;
}

/* One PROPERTY ATMEL statement per option that differs from what
 * cupl -j gives a design without properties. */
static void atmel_properties(FILE *out, const sim_equations_t *e, sim_options_t *o)
{
    fputs("\n/* Device options read from the fuse map */\n", out);
    if (option_is(o, "security", "on")) fputs("PROPERTY ATMEL {security = on};\n", out);
    carry(o, "security");
    carry(o, "jtag");           /* the device mnemonic */
    if (option_is(o, "pin-keep", "off")) fputs("PROPERTY ATMEL {pin_keep = off};\n", out);
    carry(o, "pin-keep");
    if (option_is(o, "power-reset", "on")) fputs("PROPERTY ATMEL {power_reset = on};\n", out);
    carry(o, "power-reset");
    if (option_is(o, "tdi-pullup", "on")) fputs("PROPERTY ATMEL {TDI_pullup = on};\n", out);
    carry(o, "tdi-pullup");
    if (option_is(o, "tms-pullup", "on")) fputs("PROPERTY ATMEL {TMS_pullup = on};\n", out);
    carry(o, "tms-pullup");
    carry(o, "power-down");     /* the project check refuses it */
    sim_option_t *itd = sim_option_find(o, "input-transition-detection");
    if (itd && !strchr(itd->value, ',')) {
        fprintf(out, "PROPERTY ATMEL {GCK_ITD = %s};\n", itd->value);
        itd->carried = 1;
    } else if (itd && !strcmp(itd->value, "gck0,gck1,gck2")) {
        itd->carried = 1;
    }
    if (option_is(o, "user-code", "0xFFFF")) carry(o, "user-code");

    /* Pin lists: slew rate, power mode and open drain. */
    unsigned outputs = 0, fast = 0, low = 0, drain = 0;
    for (unsigned i = 0; i < o->count; i++) {
        unsigned pin;
        char what[24];
        if (sscanf(o->items[i].key, "pin %u %23s", &pin, what) != 2 || !pin_signal(e, pin)) continue;
        if (!strcmp(what, "slew")) {
            outputs++;
            if (!strcmp(o->items[i].value, "fast")) fast++;
        }
        if (!strcmp(what, "power") && !strcmp(o->items[i].value, "low")) low++;
        if (!strcmp(what, "open-drain") && !strcmp(o->items[i].value, "on")) drain++;
    }
    /* fit150x reads every name of an output_fast list as the token
     * after the list, so only all or none can be fast. */
    int slew = fast == outputs || !fast;
    if (fast && fast == outputs) fputs("PROPERTY ATMEL {output_fast = on};\n", out);
    else if (!fast) fputs("PROPERTY ATMEL {output_fast = off};\n", out);
    const char *names[2] = {"mc_power", "open_collector"};
    unsigned counts[2] = {low, drain};
    const char *kinds[2] = {"power", "open-drain"}, *values[2] = {"low", "on"};
    for (int k = 0; k < 2; k++) {
        if (!counts[k]) continue;
        fprintf(out, "PROPERTY ATMEL {%s = ", names[k]);
        for (unsigned i = 0, n = 0; i < o->count; i++) {
            unsigned pin;
            char what[24];
            if (sscanf(o->items[i].key, "pin %u %23s", &pin, what) == 2 && !strcmp(what, kinds[k]) &&
                !strcmp(o->items[i].value, values[k]) && pin_signal(e, pin))
                fprintf(out, "%s%s", n++ ? ", " : "", pin_signal(e, pin));
        }
        fputs("};\n", out);
    }
    for (unsigned i = 0; i < o->count; i++) {
        unsigned pin;
        char what[24];
        if (sscanf(o->items[i].key, "pin %u %23s", &pin, what) != 2 || !pin_signal(e, pin)) continue;
        if (strcmp(what, "slew") || slew) o->items[i].carried = 1;
    }
}

/* The pins whose option KIND has VALUE: their count, and the names
 * written to out (separated by sep) when out is not NULL. */
static unsigned pin_list(FILE *out, const sim_equations_t *e, const sim_options_t *o, const char *kind,
                         const char *value, const char *sep)
{
    unsigned n = 0;
    for (unsigned i = 0; i < o->count; i++) {
        unsigned pin;
        char what[24];
        if (sscanf(o->items[i].key, "pin %u %23s", &pin, what) != 2 || strcmp(what, kind) ||
            strcmp(o->items[i].value, value) || !pin_signal(e, pin)) continue;
        if (out) fprintf(out, "%s%s", n ? sep : "", pin_signal(e, pin));
        n++;
    }
    return n;
}

/* PROPERTY ALTERA {name = ...} with the pins whose option KIND has
 * VALUE, in statements of up to 160 characters (cupl reads lines of 256;
 * max7fit joins the statements). */
static void altera_list(FILE *out, const sim_equations_t *e, const sim_options_t *o, const char *name,
                        const char *kind, const char *value)
{
    size_t line = 0;
    for (unsigned i = 0; i < o->count; i++) {
        unsigned pin;
        char what[24];
        if (sscanf(o->items[i].key, "pin %u %23s", &pin, what) != 2 || strcmp(what, kind) ||
            strcmp(o->items[i].value, value) || !pin_signal(e, pin)) continue;
        const char *signal = pin_signal(e, pin);
        if (line && line + strlen(signal) > 160) {
            fputs("};\n", out);
            line = 0;
        }
        if (!line) line = (size_t)fprintf(out, "PROPERTY ALTERA {%s =", name);
        line += (size_t)fprintf(out, " %s", signal);
    }
    if (line) fputs("};\n", out);
}

/* MAX 7000: PROPERTY ALTERA statements for max7fit, which has a JTAG
 * switch, a slew rate for all outputs or a list of fast ones
 * (output_fast), a list of low-power cells (mc_power) and one of
 * open-drain pins, and the user code (usercode, hex digits). */
static void altera_properties(FILE *out, const sim_equations_t *e, sim_options_t *o)
{
    fputs("\n/* Device options read from the fuse map */\n", out);
    if (option_is(o, "security", "off")) carry(o, "security");
    if (option_is(o, "jtag", "off")) fputs("PROPERTY ALTERA {jtag = off};\n", out);
    carry(o, "jtag");
    sim_option_t *code = sim_option_find(o, "user-code");
    if (code && !strncmp(code->value, "0x", 2)) {
        if (strcmp(code->value, "0xFFFF") && strcmp(code->value, "0xFFFFFFFF"))
            fprintf(out, "PROPERTY ALTERA {usercode = %s};\n", code->value + 2);
        code->carried = 1;
    }
    unsigned slow = pin_list(NULL, e, o, "slew", "slow", ""), fast = pin_list(NULL, e, o, "slew", "fast", "");
    if (slow && !fast) fputs("PROPERTY ALTERA {slew = slow};\n", out);
    if (slow && fast) altera_list(out, e, o, "output_fast", "slew", "fast");
    /* every output at low power: MAX+PLUS II's TURBO_BIT = OFF for the
     * whole design, so the buried cells too */
    unsigned low = pin_list(NULL, e, o, "power", "low", ""), standard = pin_list(NULL, e, o, "power", "standard", "");
    if (low && !standard) fputs("PROPERTY ALTERA {mc_power = on};\n", out);
    else if (low) altera_list(out, e, o, "mc_power", "power", "low");
    altera_list(out, e, o, "open_drain", "open-drain", "on");
    for (unsigned i = 0; i < o->count; i++) {
        unsigned pin;
        char what[24];
        if (sscanf(o->items[i].key, "pin %u %23s", &pin, what) != 2 || !pin_signal(e, pin)) continue;
        if (!strcmp(what, "open-drain") || !strcmp(what, "slew") || !strcmp(what, "power"))
            o->items[i].carried = 1;
    }
}

/* ispMACH 4000: machfitr takes the pad settings from a constraint file
 * (-lci) and the zero hold time from -sh. Writes the file; returns 1 if
 * the zero hold time is on. */
static int lattice_constraints(FILE *out, const sim_equations_t *e, sim_options_t *o)
{
    static const char *const pulls[][2] = {
        {"pull-up", "UP"}, {"pull-down", "DOWN"}, {"keeper", "HOLD"}, {"float", "OFF"}
    };
    fputs("; Pad settings read from the fuse map, for machfitr -lci\n[PULLUP]\n", out);
    for (unsigned i = 0; i < o->count; i++) {
        unsigned pin;
        char what[24];
        const char *name = "Default";
        if (sscanf(o->items[i].key, "pin %u %23s", &pin, what) == 2) {
            if (strcmp(what, "termination") || !(name = pin_signal(e, pin))) continue;
        } else if (strcmp(o->items[i].key, "termination")) {
            continue;
        }
        for (size_t k = 0; k < sizeof(pulls) / sizeof(pulls[0]); k++)
            if (!strcmp(o->items[i].value, pulls[k][0])) {
                fprintf(out, "%s = %s;\n", name, pulls[k][1]);
                o->items[i].carried = 1;
            }
    }
    fputs("[SLEWRATE]\n", out);
    if (pin_list(NULL, e, o, "slew", "slow", "")) {
        fputs("SLOW = ", out);
        pin_list(out, e, o, "slew", "slow", ", ");
        fputs(";\n", out);
    }
    if (pin_list(NULL, e, o, "slew", "fast", "")) {
        fputs("FAST = ", out);
        pin_list(out, e, o, "slew", "fast", ", ");
        fputs(";\n", out);
    }
    /* The I/O type gives the threshold (LVCMOS33 high, LVCMOS18 low)
     * and open drain (_OD). */
    fputs("[IO TYPES]\n", out);
    for (unsigned i = 0; i < o->count; i++) {
        unsigned pin;
        char what[24], key[40];
        const char *name;
        if (sscanf(o->items[i].key, "pin %u %23s", &pin, what) != 2 || !(name = pin_signal(e, pin))) continue;
        if (!strcmp(what, "slew")) o->items[i].carried = 1;
        if (strcmp(what, "threshold")) continue;
        snprintf(key, sizeof(key), "pin %u open-drain", pin);
        sim_option_t *drain = sim_option_find(o, key);
        fprintf(out, "%s = LVCMOS%s%s;\n", name, strcmp(o->items[i].value, "low") ? "33" : "18",
                drain && !strcmp(drain->value, "on") ? "_OD" : "");
        o->items[i].carried = 1;
        if (drain) drain->carried = 1;
    }
    if (option_is(o, "security", "off")) carry(o, "security");
    carry(o, "zero-hold");
    return option_is(o, "zero-hold", "on");
}

/* MAX 7000: the node of each cell carries the cell as its number (the
 * reader names the node of cell n LCn; node pins + n of a MAX 7000 device
 * is cell n), so that max7fit places the nodes where the original fit had
 * them, and freely where that does not fit. */
static void max7_node_numbers(sim_equations_t *e)
{
    for (unsigned i = 0; i < e->nsignals; i++) {
        sim_eq_signal_t *s = &e->signals[i];
        unsigned n;
        char tail;
        if (s->role != SIM_EQ_NODE || s->pin || s->ext[0] || sscanf(s->name, "LC%u%c", &n, &tail) != 1 ||
            !n || n > 512 || s->name[2] == '0')
            continue;
        s->pin = e->npins + n;
    }
}

int sim_cupl_project(const char *dest, const char *path, const char *library,
                     const char *device, unsigned flags, const char *pins,
                     const sim_project_env_t *env, char *error, size_t size)
{
    static const char *const fit[] = {"cupl", "{library}", "-jxm1", "recovered.pld", NULL};
    static const char *const refit[] = {"machfitr", "recovered.pla", "-lci", "recovered.lci", NULL};
    static const char *const refit_hold[] = {"machfitr", "recovered.pla", "-lci", "recovered.lci", "-sh", NULL};
    static const char *const simulate[] = {"csim", "{library}", "-f", "recovered", NULL};
    stage_t stage;
    sim_options_t options;
    sim_equations_t e;
    eq_metadata_t meta = {0};
    char lost[512];
    const char *original = NULL;
    if (size) *error = '\0';
    if (!*dest || !access(dest, F_OK)) {
        snprintf(error, size, "project needs a new directory");
        return 0;
    }
    if (!sim_load_options(path, library, device, flags, &options, error, size)) return 0;
    int max7 = !strcmp(options.family, "max7000"), lc4k = !strcmp(options.family, "ispmach4000");
    /* Any other family: a GAL, PAL or other PLD whose map the caller has
     * found to export as native CUPL. */
    int pld = strcmp(options.family, "atf150x") && !max7 && !lc4k;
    if (pld) snprintf(options.family, sizeof(options.family), "pld");
    if (max7 && !sim_library_entry(library, options.device)) {
        /* jedsim writes a Quartus II project for these parts. */
        snprintf(error, size, "%s has no CUPL device entry, so max7fit cannot fit a .pld for it; "
                 "use --format=vhdl for a Quartus II project", options.device);
        sim_options_free(&options);
        return 0;
    }
    /* The ATF150x decoder checks what a project cannot preserve. The
     * ispMACH 4000 open drain goes to recovered.lci. */
    jed4k_native_drain(lc4k);
    int loaded = sim_load_export(NULL, path, library, device,
                                 flags | (max7 || lc4k || pld ? 0u : SIM_EXPORT_PROJECT),
                                 &e, pins, &meta, error, size);
    jed4k_native_drain(0);
    if (!loaded) {
        sim_options_free(&options);
        return 0;
    }
    int ok = 0;
    for (unsigned i = 0; i < e.nequations; i++) {
        if (e.equations[i].truncated) {
            snprintf(error, size, "%s: truncated equation for %s", e.device,
                     e.signals[e.equations[i].signal].name);
            goto done;
        }
    }
    cupl_device_name(&e);
    if (lc4k && !sim_library_entry(library, e.device)) {
        snprintf(error, size, "%s has no CUPL device entry, so machfitr cannot fit a .pld for it; "
                 "export HDL with --equations --format=vhdl --profile=portable", e.device);
        goto done;
    }
    if (!stage_open(&stage, dest, error, size)) goto done;
    if (max7 || lc4k) sim_max7_complement(&e);
    if (max7) max7_node_numbers(&e);
    /* The isp mnemonics reserve the JTAG pins (fit150x -str JTAG ON). */
    if (option_is(&options, "jtag", "on") && !strncmp(e.device, "f150", 4) && strlen(e.device) + 3 < sizeof(e.device)) {
        memmove(e.device + 8, e.device + 5, strlen(e.device + 5) + 1);
        memcpy(e.device + 5, "isp", 3);
    }
    strcpy(e.name, "recovered");
    FILE *file = fopen(stage_file(&stage, "recovered.pld"), "wb");
    ok = file && print_labeled_equations(file, &e, SIM_EQ_PLD, &meta);
    if (ok && max7) altera_properties(file, &e, &options);
    else if (ok && !lc4k && !pld) atmel_properties(file, &e, &options);
    if (file && (ferror(file) || fclose(file))) ok = 0;
    /* GAL and PAL: test vectors with the levels of the original, which
     * csim -f checks the rebuilt map against. */
    char why[256] = "", vectors_note[300] = "";
    int vectors = 0;
    if (ok && pld) {
        /* cupl writes no G field: an unsecured map is rebuilt as it was. */
        if (option_is(&options, "security", "off")) carry(&options, "security");
        const char *partno = !meta.signature[0] ? "00" : meta.printable ? meta.partno : "";
        const char *si_path = stage_file(&stage, "recovered.si");
        FILE *si = si_path ? fopen(si_path, "wb") : NULL;
        vectors = si && sim_write_vectors(si, path, library, device, flags, &e, partno, why, sizeof(why));
        if (si && (ferror(si) || fclose(si))) vectors = 0;
        if (!vectors) {
            if (si_path) remove(si_path);
            snprintf(vectors_note, sizeof(vectors_note), "No test vectors: %s", *why ? why : "cannot write recovered.si");
        }
    }
    int hold = 0;
    if (ok && lc4k) {
        FILE *lci = fopen(stage_file(&stage, "recovered.lci"), "wb");
        ok = lci != NULL;
        if (ok) hold = lattice_constraints(lci, &e, &options);
        if (lci && (ferror(lci) || fclose(lci))) ok = 0;
    }
    manifest_t m = {
        .device = e.device, .target = "cupl", .tool = "FuseCraft", .source = "recovered.pld",
        .decoder = device && *device ? device : NULL, .profile = "native",
        .command = !lc4k ? "cupl -jxm1 recovered.pld" : hold ?
                   "cupl -jxm1 recovered.pld && machfitr recovered.pla -lci recovered.lci -sh" :
                   "cupl -jxm1 recovered.pld && machfitr recovered.pla -lci recovered.lci",
        .output = max7 ? "recovered.pof" : "recovered.jed",
        /* The legacy fitter mode can set every option the .pld names:
         * the extended mode cannot turn the pin keeper on. */
        .environment = max7 || lc4k || pld ? NULL : "FUSECRAFT_FIT150X_MODE=legacy",
        .steps = {fit, lc4k ? (hold ? refit_hold : refit) : vectors ? simulate : NULL},
        .constraints = lc4k ? "recovered.lci" : NULL,
        .preserved = {"digital logic", "pin assignments", "device options"},
        .warnings = {"Check timing separately", *vectors_note ? vectors_note : NULL}
    };
    lost_options(&m, &options, lost, sizeof(lost));
    if (ok) ok = copy_original(&stage, path, &original);
    m.original = original;
    if (ok) ok = write_script(&stage) && write_manifest(&stage, &m, &options, env);
    ok = stage_close(&stage, dest, ok, error, size);
done:
    free(meta.labels);
    sim_equations_free(&e);
    sim_options_free(&options);
    return ok;
}

/* ---- GAL and PAL: a FuseCraft Verilog or VHDL project ---- */

int sim_hdl_project(const char *dest, const char *path, const char *library,
                    const char *device, unsigned flags, const char *pins, int vhdl,
                    const sim_project_env_t *env, char *error, size_t size)
{
    const char *source = vhdl ? "recovered.vhd" : "recovered.v";
    static const char *const simulate[] = {"csim", "{library}", "-f", "recovered", NULL};
    char target[48] = "", command[160], lost[512], why[256] = "", vectors_note[300] = "";
    char signature_note[96] = "";
    stage_t stage;
    sim_options_t options;
    sim_equations_t e;
    eq_metadata_t meta = {0};
    const char *original = NULL;
    int ok = 0, vectors = 0;
    if (size) *error = '\0';
    if (!*dest || !access(dest, F_OK)) {
        snprintf(error, size, "project needs a new directory");
        return 0;
    }
    if (!sim_load_options(path, library, device, flags, &options, error, size)) return 0;
    snprintf(options.family, sizeof(options.family), "pld");
    if (!stage_open(&stage, dest, error, size)) {
        sim_options_free(&options);
        return 0;
    }
    const char *hdl_path = stage_file(&stage, source), *pins_path = stage_file(&stage, "recovered.pins");
    FILE *hdl = fopen(hdl_path, "wb"), *constraints = fopen(pins_path, "wb");
    if (!hdl || !constraints) snprintf(error, size, "cannot write project %s", dest);
    else ok = sim_fusecraft_hdl_sources(hdl, constraints, path, library, device, flags, pins, vhdl,
                                      target, sizeof(target), error, size);
    if (hdl && fclose(hdl)) ok = 0;
    if (constraints && fclose(constraints)) ok = 0;
    /* cupl writes no G field: an unsecured map is rebuilt as it was. */
    if (option_is(&options, "security", "off")) carry(&options, "security");
    /* Test vectors with the levels of the original. The HDL names its
     * ports after the pins, so the vectors name the package pins (P1,
     * P2, ...), which csim -f takes without the source. */
    int loaded = ok && sim_load_export(NULL, path, library, device, flags, &e, NULL, &meta, error, size);
    if (ok && !loaded) ok = 0;
    if (loaded) {
        for (unsigned i = 0; i < e.nsignals; i++) {
            sim_eq_signal_t *sig = &e.signals[i];
            if (sig->role == SIM_EQ_NODE || sig->role == SIM_EQ_INTERMEDIATE || !sig->pin ||
                sig->pin > e.npins) continue;
            snprintf(sig->name, sizeof(sig->name), "P%u", sig->pin);
            sig->low = 0;
        }
        snprintf(e.device, sizeof(e.device), "%s", target);
        const char *si_path = stage_file(&stage, "recovered.si");
        FILE *si = si_path ? fopen(si_path, "wb") : NULL;
        const char *partno = !meta.signature[0] ? "00" : meta.printable ? meta.partno : "";
        vectors = si && sim_write_vectors(si, path, library, device, flags, &e, partno, why, sizeof(why));
        if (si && (ferror(si) || fclose(si))) vectors = 0;
        if (!vectors) {
            if (si_path) remove(si_path);
            snprintf(vectors_note, sizeof(vectors_note), "No test vectors: %s", *why ? why : "cannot write recovered.si");
        }
        /* cupl --top takes no PartNo: the user signature is not rebuilt. */
        if (meta.signature[0] && strspn(meta.signature, "0") != strlen(meta.signature))
            snprintf(signature_note, sizeof(signature_note), "Not carried over: the signature %s%s%s%s",
                     meta.signature, meta.printable ? " (" : "", meta.printable ? meta.partno : "",
                     meta.printable ? ")" : "");
        free(meta.labels);
        sim_equations_free(&e);
    }
    snprintf(command, sizeof(command), "cupl -j --top recovered --pins recovered.pins %s %s", target, source);
    const char *compile[] = {"cupl", "{library}", "-j", "--top", "recovered", "--pins", "recovered.pins",
                             target, source, NULL};
    manifest_t m = {
        .device = target, .target = vhdl ? "vhdl" : "verilog", .tool = "FuseCraft", .source = source,
        .constraints = "recovered.pins", .decoder = device && *device ? device : NULL, .profile = "native",
        .command = command, .output = "recovered.jed",
        .steps = {compile, vectors ? simulate : NULL},
        .preserved = {"digital logic", "pin assignments", "device options"},
        .warnings = {"Check timing separately", *vectors_note ? vectors_note : NULL}
    };
    if (*signature_note) m.warnings[*vectors_note ? 2 : 1] = signature_note;
    lost_options(&m, &options, lost, sizeof(lost));
    if (ok) ok = copy_original(&stage, path, &original);
    m.original = original;
    if (ok) ok = write_script(&stage) && write_manifest(&stage, &m, &options, env);
    ok = stage_close(&stage, dest, ok, error, size);
    sim_options_free(&options);
    return ok;
}

/* ---- XC9500: a Xilinx ISE project ---- */

/* "XC9536-15-PC44" names TARGET ("xc9536pc44") with a speed grade.
 * Writes the ISE part name, "xc9536-15-PC44", to part. */
static int ise_part(const char *name, const char *target, char *part, size_t size)
{
    char copy[96], joined[96];
    if (!name || strlen(name) >= sizeof(copy)) return 0;
    for (size_t i = 0; i <= strlen(name); i++) copy[i] = (char)tolower((unsigned char)name[i]);
    char *speed = strchr(copy, '-');
    char *package = speed ? strchr(speed + 1, '-') : NULL;
    if (!speed || !package || strchr(package + 1, '-')) return 0;
    *speed++ = *package++ = '\0';
    if (!*speed || strspn(speed, "0123456789") != strlen(speed)) return 0;
    snprintf(joined, sizeof(joined), "%s%s", copy, package);
    if (strcmp(joined, target)) return 0;
    for (char *p = package; *p; p++) *p = (char)toupper((unsigned char)*p);
    return snprintf(part, size, "%s-%s-%s", copy, speed, package) < (int)size;
}

/* The speed grade from -d, else from the N DEVICE note of the map. */
static int ise_speed(const char *device, const char *path, const char *target,
                     char *part, size_t size)
{
    if (ise_part(device, target, part, size)) return 1;
    FILE *fp = fopen(path, "rb");
    jed_map_t map;
    char err[128];
    int ok = 0;
    if (!fp) return 0;
    memset(&map, 0, sizeof(map));
    if (jed_read(fp, &map, err, sizeof(err))) {
        for (size_t i = 0; i < map.nfields && !ok; i++)
            if (!strncmp(map.fields[i], "N DEVICE ", 9))
                ok = ise_part(map.fields[i] + 9, target, part, size);
        jed_free(&map);
    }
    fclose(fp);
    return ok;
}

int sim_ise_project(const char *dest, const char *path, const char *library,
                    const char *device, unsigned flags, const char *pins, int vhdl,
                    const sim_project_env_t *env, char *error, size_t size)
{
    const char *source = vhdl ? "recovered.vhd" : "recovered.v";
    char target[48] = "", part[96], text[2048], terminate[24] = "", usercode[16] = "", lost[512];
    char ngdbuild_part[96], hprep6_code[16];
    int keeper = -1, ok = 0;
    stage_t stage;
    sim_options_t options;
    const char *original = NULL;
    if (size) *error = '\0';
    if (!*dest || !access(dest, F_OK)) {
        snprintf(error, size, "project needs a new directory");
        return 0;
    }
    if (!sim_load_options(path, library, device, flags, &options, error, size)) return 0;
    if (!stage_open(&stage, dest, error, size)) {
        sim_options_free(&options);
        return 0;
    }
    const char *hdl_path = stage_file(&stage, source), *ucf_path = stage_file(&stage, "recovered.ucf");
    FILE *hdl = fopen(hdl_path, "wb"), *ucf = fopen(ucf_path, "wb");
    if (!hdl || !ucf) snprintf(error, size, "cannot write project %s", dest);
    else ok = sim_ise_sources(hdl, ucf, path, library, device, flags, pins,
                              vhdl, target, sizeof(target), &keeper, &options, error, size);
    if (hdl && fclose(hdl)) ok = 0;
    if (ucf && fclose(ucf)) ok = 0;
    if (ok && !ise_speed(device, path, target, part, sizeof(part))) {
        snprintf(error, size, "%s: ISE needs a speed grade; name the part as in -d XC9536-15-PC44",
                 target);
        ok = 0;
    }
    /* ISE writes neither security nor protection: the programmer sets
     * them. Unset, the refit has them as the original. */
    static const char *const unset[] = {"security", "read-protection", "write-protection"};
    for (int i = 0; i < 3; i++)
        if (option_is(&options, unset[i], "off")) carry(&options, unset[i]);
    /* Termination and user code are options of cpldfit and hprep6. */
    sim_option_t *term = sim_option_find(&options, "termination");
    if (term) {
        snprintf(terminate, sizeof(terminate), "%s", term->value);
        term->carried = 1;
    }
    /* hprep6 -n takes the user code as four characters. */
    sim_option_t *code = sim_option_find(&options, "user-code");
    unsigned long value = code ? strtoul(code->value, NULL, 16) : 0;
    int printable = code != NULL;
    for (int i = 0; i < 4; i++) {
        int c = (int)(value >> (24 - 8 * i) & 0xff);
        if (c < 0x20 || c > 0x7e || c == '"' || c == '\\' || c == '$' || c == '`') printable = 0;
        usercode[i] = (char)c;
    }
    usercode[printable ? 4 : 0] = '\0';
    if (printable) code->carried = 1;
    snprintf(ngdbuild_part, sizeof(ngdbuild_part), "%s", ok ? part : "");
    snprintf(hprep6_code, sizeof(hprep6_code), "%s", usercode);
    const char *xst[] = {"xst", "-ifn", "recovered.xst", "-ofn", "recovered.syr", NULL};
    const char *ngdbuild[] = {"ngdbuild", "-p", ngdbuild_part, "-aul", "-uc", "recovered.ucf",
                              "recovered.ngc", "recovered.ngd", NULL};
    const char *cpldfit[8] = {"cpldfit", "-p", ngdbuild_part, "-keepio"};
    int n = 4;
    if (*terminate) {
        cpldfit[n++] = "-terminate";
        cpldfit[n++] = terminate;
    }
    cpldfit[n] = "recovered.ngd";
    const char *hprep6[] = {"hprep6", "-i", "recovered.vm6", *usercode ? "-n" : NULL, hprep6_code, NULL};
    if (ok) {
        snprintf(text, sizeof(text), "%s work \"%s\"\n", vhdl ? "vhdl" : "verilog", source);
        ok = write_file(stage_file(&stage, "recovered.prj"), text);
    }
    if (ok) {
        snprintf(text, sizeof(text), "run\n-ifn recovered.prj\n-ifmt mixed\n-ofn recovered\n"
                 "-ofmt NGC\n-p %s\n-top recovered\n", part);
        ok = write_file(stage_file(&stage, "recovered.xst"), text);
    }
    if (ok) {
        snprintf(text, sizeof(text),
                 "#!/bin/sh\n# Rebuild the recovered %s design with Xilinx ISE.\nset -e\n"
                 "xst -ifn recovered.xst -ofn recovered.syr\n"
                 "ngdbuild -p %s -aul -uc recovered.ucf recovered.ngc recovered.ngd\n"
                 "cpldfit -p %s -keepio%s%s recovered.ngd\n"
                 "hprep6 -i recovered.vm6%s%s%s\n", target, part, part,
                 *terminate ? " -terminate " : "", terminate,
                 *usercode ? " -n \"" : "", usercode, *usercode ? "\"" : "");
        ok = write_file(stage_file(&stage, "build.sh"), text);
    }
    manifest_t m = {
        .device = target, .part = part, .target = vhdl ? "ise-vhdl" : "ise-verilog",
        .decoder = device && *device ? device : NULL, .tool = "Xilinx ISE",
        .source = source, .constraints = "recovered.ucf",
        .profile = "native", .command = "sh build.sh", .output = "recovered.jed",
        .steps = {xst, ngdbuild, cpldfit, hprep6},
        .preserved = {"digital logic", "register power-up states", "pin assignments",
                      "device options"},
        .warnings = {"Macrocell placement is not preserved"}
    };
    lost_options(&m, &options, lost, sizeof(lost));
    if (ok) ok = copy_original(&stage, path, &original);
    m.original = original;
    if (ok) ok = write_script(&stage) && write_manifest(&stage, &m, &options, env);
    ok = stage_close(&stage, dest, ok, error, size);
    sim_options_free(&options);
    return ok;
}

/* ---- MAX 7000: a Quartus II 13.0 project ---- */

/* The commercial speed grades of each part in Quartus II 13.0 SP1
 * (get_part_list), slowest last. Parts that it does not list, such as
 * the EPM7512B in PQFP 208, get no project. */
static const struct {
    const char *order, *speeds;
} quartus_parts[] = {
    {"EPM7032AELC44", "4,7,10"}, {"EPM7032AETC44", "4,7,10"}, {"EPM7064AEFC100", "4,7,10"},
    {"EPM7064AELC44", "4,7,10"}, {"EPM7064AETC44", "4,7,10"}, {"EPM7064AETC100", "4,7,10"},
    {"EPM7128AEFC100", "5,7,10"}, {"EPM7128AETC100", "5,7,10"}, {"EPM7128AETC144", "5,7,10"},
    {"EPM7256AEFC100", "5,7,10"}, {"EPM7256AEFC256", "5,7,10"}, {"EPM7256AEQC208", "5,7,10"},
    {"EPM7256AETC100", "5,7,10"}, {"EPM7256AETC144", "5,7,10"}, {"EPM7512AEBC256", "7,10,12"},
    {"EPM7512AEFC256", "7,10,12"}, {"EPM7512AEQC208", "7,10,12"}, {"EPM7512AETC144", "7,10,12"},
    {"EPM7032BTC44", "3,5,7"}, {"EPM7064BFC100", "3,5,7"}, {"EPM7064BTC44", "3,5,7"},
    {"EPM7064BTC100", "3,5,7"}, {"EPM7128BTC100", "4,7,10"}, {"EPM7128BTC144", "4,7,10"},
    {"EPM7256BFC256", "5,7,10"}, {"EPM7256BTC100", "5,7,10"}, {"EPM7256BTC144", "5,7,10"},
    {"EPM7512BFC256", "5,7,10"}, {"EPM7512BTC144", "5,7,10"}, {"EPM7512BUC169", "5,7,10"},
    {"EPM7032SLC44", "5,6,7,10"}, {"EPM7032STC44", "5,6,7,10"}, {"EPM7064SLC44", "5,6,7,10"},
    {"EPM7064SLC84", "5,6,7,10"}, {"EPM7064STC44", "5,6,7,10"}, {"EPM7064STC100", "5,6,7,10"},
    {"EPM7128SLC84", "6,7,10,15"}, {"EPM7128SQC100", "6,7,10,15"}, {"EPM7128SQC160", "6,7,10,15"},
    {"EPM7128STC100", "6,7,10,15"}, {"EPM7160SLC84", "6,7,10"}, {"EPM7160SQC160", "6,7,10"},
    {"EPM7160STC100", "6,7,10"}, {"EPM7192SQC160", "7,10,15"}, {"EPM7256SQC208", "7,10,15"},
    {"EPM7256SRC208", "7,10,15"},
};

/* The speed grade of NAME ("EPM7512AETC144-10") if it names the part
 * ORDER, as digits, or "" when NAME has none; NULL for another part. */
static const char *named_speed(const char *name, const char *order)
{
    size_t n = strlen(order);
    if (!name || strncasecmp(name, order, n)) return NULL;
    if (!name[n]) return "";
    return name[n] == '-' && name[n + 1] && strspn(name + n + 1, "0123456789") == strlen(name + n + 1) ?
           name + n + 1 : NULL;
}

/* Whether the comma-separated list has the speed grade. */
static int has_speed(const char *list, const char *speed)
{
    size_t n = strlen(speed);
    for (const char *p = list; *p; p += strcspn(p, ",") + (p[strcspn(p, ",")] == ',')) {
        if (strcspn(p, ",") == n && !strncmp(p, speed, n)) return 1;
    }
    return 0;
}

/* The Quartus II device ("EPM7512AETC144-10") of the decoded part: the
 * speed grade from -d, else from the device name in the POF, else the
 * slowest grade (with a note). 0 with a message if Quartus II 13.0 has
 * no such part or grade. */
static int quartus_device(const char *decoded, const char *device, const char *path, char *part,
                          size_t part_size, char *note, size_t note_size, char *error, size_t size)
{
    const max7_part_t *d = max7_part(decoded);
    const char *list = NULL;
    for (size_t i = 0; d && i < sizeof(quartus_parts) / sizeof(quartus_parts[0]); i++)
        if (!strcmp(quartus_parts[i].order, d->order)) list = quartus_parts[i].speeds;
    if (!list) {
        snprintf(error, size, "Quartus II 13.0 has no %s; export HDL with --equations --format=vhdl "
                 "--profile=portable", d ? d->order : decoded);
        return 0;
    }
    char speed[8] = "", named[96] = "";
    const char *s = d ? named_speed(device, d->order) : NULL;
    if (s && *s) snprintf(named, sizeof(named), "%s", device);
    FILE *fp = s && *s ? NULL : fopen(path, "rb");
    if (fp) {
        jed_map_t map;
        pof_info_t info;
        char why[128];
        if (pof_read_stream(fp, &map, &info, why, sizeof(why))) {
            s = named_speed(map.design, d->order);
            if (s && *s) snprintf(named, sizeof(named), "%s", map.design);
            jed_free(&map);
        }
        fclose(fp);
    }
    if (*named) {
        s = named_speed(named, d->order);
        snprintf(speed, sizeof(speed), "%s", s);
        if (strlen(s) >= sizeof(speed) || !has_speed(list, speed)) {
            snprintf(error, size, "Quartus II 13.0 has no %s-%s; its speed grades are %s", d->order, s, list);
            return 0;
        }
    } else {
        snprintf(speed, sizeof(speed), "%s", strrchr(list, ',') + 1);
        snprintf(note, note_size, "The map names no speed grade, so the project uses %s-%s; name the part "
                 "as in -d %s-%s", d->order, speed, d->order, speed);
    }
    snprintf(part, part_size, "%s-%s", d->order, speed);
    return 1;
}

int sim_quartus_project(const char *dest, const char *path, const char *library,
                        const char *device, unsigned flags, const char *pins, int vhdl,
                        const sim_project_env_t *env, char *error, size_t size)
{
    static const char *const compile[] = {"quartus_sh", "--flow", "compile", "recovered", NULL};
    const char *source = vhdl ? "recovered.vhd" : "recovered.v";
    char target[48] = "", part[96] = "", speed_note[200] = "", lost[512];
    int ok = 0;
    stage_t stage;
    sim_options_t options;
    const char *original = NULL;
    if (size) *error = '\0';
    if (!*dest || !access(dest, F_OK)) {
        snprintf(error, size, "project needs a new directory");
        return 0;
    }
    if (!sim_load_options(path, library, device, flags, &options, error, size)) return 0;
    if (strcmp(options.family, "max7000")) {
        snprintf(error, size, "a Quartus II project needs a MAX 7000 programming file");
        sim_options_free(&options);
        return 0;
    }
    if (!quartus_device(options.device, device, path, part, sizeof(part), speed_note, sizeof(speed_note),
                        error, size) || !stage_open(&stage, dest, error, size)) {
        sim_options_free(&options);
        return 0;
    }
    /* MAX7000S, MAX7000AE or MAX7000B by the letters after the size. */
    const char *kind = part + 3 + strspn(part + 3, "0123456789");
    const char *family = *kind == 'S' ? "MAX7000S" : *kind == 'B' ? "MAX7000B" : "MAX7000AE";
    const char *hdl_path = stage_file(&stage, source), *qsf_path = stage_file(&stage, "recovered.qsf");
    FILE *hdl = fopen(hdl_path, "wb"), *qsf = fopen(qsf_path, "wb");
    if (!hdl || !qsf) {
        snprintf(error, size, "cannot write project %s", dest);
    } else {
        fprintf(qsf, "# Quartus II 13.0 SP1 settings for the %s design recovered by jedsim\n"
                "set_global_assignment -name FAMILY \"%s\"\n"
                "set_global_assignment -name DEVICE %s\n"
                "set_global_assignment -name TOP_LEVEL_ENTITY recovered\n"
                "set_global_assignment -name %s %s\n"
                "\n# Keep the recovered logic and pins: no other pin is driven, a register\n"
                "# without a power-up level starts low, and no output becomes open drain\n"
                "# or loses the turbo bit unless the programming file says so.\n"
                "set_global_assignment -name RESERVE_ALL_UNUSED_PINS \"AS INPUT TRI-STATED\"\n"
                "set_global_assignment -name ALLOW_POWER_UP_DONT_CARE OFF\n"
                "set_global_assignment -name REMOVE_DUPLICATE_REGISTERS OFF\n"
                "set_global_assignment -name AUTO_OPEN_DRAIN_PINS OFF\n"
                "set_global_assignment -name SLOW_SLEW_RATE OFF\n"
                "\n# The recovered logic filled the part once; optimized for speed it may\n"
                "# not fit again (\"Can't pack LABs\").\n"
                "set_global_assignment -name MAX7000_OPTIMIZATION_TECHNIQUE AREA\n",
                part, family, part, vhdl ? "VHDL_FILE" : "VERILOG_FILE", source);
        ok = sim_quartus_sources(hdl, qsf, path, library, device, flags, pins, vhdl, target, sizeof(target),
                                 &options, error, size);
    }
    /* Device options: security, JTAG and the user code, 16 bits on S. */
    if (ok) {
        sim_option_t *security = sim_option_find(&options, "security");
        sim_option_t *jtag = sim_option_find(&options, "jtag");
        sim_option_t *code = sim_option_find(&options, "user-code");
        fputs("\n# Device options read from the programming file\n", qsf);
        if (security) {
            fprintf(qsf, "set_global_assignment -name SECURITY_BIT %s\n",
                    strcmp(security->value, "on") ? "OFF" : "ON");
            security->carried = 1;
        }
        if (jtag) {
            fprintf(qsf, "set_global_assignment -name MAX7000_ENABLE_JTAG_BST_SUPPORT %s\n",
                    strcmp(jtag->value, "on") ? "OFF" : "ON");
            jtag->carried = 1;
        }
        if (code && !strncmp(code->value, "0x", 2)) {
            fprintf(qsf, "set_global_assignment -name %s %s\n",
                    *kind == 'S' ? "MAX7000S_JTAG_USER_CODE" : "MAX7000_JTAG_USER_CODE", code->value + 2);
            code->carried = 1;
        }
    }
    if (hdl && fclose(hdl)) ok = 0;
    if (qsf && (ferror(qsf) || fclose(qsf))) ok = 0;
    if (ok) {
        char text[256];
        snprintf(text, sizeof(text), "QUARTUS_VERSION = \"13.0\"\nPROJECT_REVISION = \"recovered\"\n");
        ok = write_file(stage_file(&stage, "recovered.qpf"), text);
    }
    manifest_t m = {
        .device = target, .part = part, .target = vhdl ? "quartus-vhdl" : "quartus-verilog",
        .decoder = device && *device ? device : NULL, .tool = "Quartus II 13.0 SP1",
        .toolchain = "quartus", .source = source, .constraints = "recovered.qsf",
        .profile = "native", .command = "quartus_sh --flow compile recovered",
        .output = "recovered.pof", .steps = {compile},
        .preserved = {"digital logic", "register power-up states", "pin assignments",
                      "device options"},
        .warnings = {"Macrocell placement is not preserved", "Check timing separately",
                     "Power-up levels are not preserved: XEMAKE6 chooses the polarity of each register",
                     *speed_note ? speed_note : NULL}
    };
    lost_options(&m, &options, lost, sizeof(lost));
    if (ok) ok = copy_original(&stage, path, &original);
    m.original = original;
    if (ok) ok = write_script(&stage) && write_manifest(&stage, &m, &options, env);
    ok = stage_close(&stage, dest, ok, error, size);
    sim_options_free(&options);
    return ok;
}

/* ---- MAX 5000, MAX 9000, classic EPLDs and MAX 7000: MAX+PLUS II ---- */

/* MAX+PLUS II 10.2 order codes of the decoded parts that are not MAX
 * 7000, their family and their commercial speed grades, slowest last.
 * A classic layout is shared by several parts: the map names the part,
 * else the first row of the layout is used. */
static const struct {
    const char *decoded, *order, *family, *speeds;
} maxplus_parts[] = {
    {"ep600", "EP610PC", "CLASSIC", "15,20,25,30,35"},
    {"ep600", "EP610DC", "CLASSIC", "25,30,35"},
    {"ep600", "EP610IPC", "CLASSIC", "10,15,25"},
    {"ep600", "EP610IDC", "CLASSIC", "10,15,25"},
    {"ep600", "EP600IPC", "CLASSIC", "45,55"},
    {"ep600", "EP600IDC", "CLASSIC", "45,55"},
    {"ep600lcc", "EP610LC", "CLASSIC", "15,20,25,30,35"},
    {"ep600lcc", "EP610ILC", "CLASSIC", "10,15,25"},
    {"ep600lcc", "EP600ILC", "CLASSIC", "45,55"},
    {"ep900", "EP910PC", "CLASSIC", "30,35,40"},
    {"ep900", "EP910DC", "CLASSIC", "30,35,40"},
    {"ep900", "EP910IPC", "CLASSIC", "12,15,25"},
    {"ep900", "EP910IDC", "CLASSIC", "12,15,25"},
    {"ep900", "EP900IPC", "CLASSIC", "50,60"},
    {"ep900", "EP900IDC", "CLASSIC", "50,60"},
    {"ep900lcc", "EP910LC", "CLASSIC", "30,35,40"},
    {"ep900lcc", "EP910ILC", "CLASSIC", "12,15,25"},
    {"ep900lcc", "EP900ILC", "CLASSIC", "50,60"},
    {"ep1800", "EP1810LC", "CLASSIC", "20,25,35,45"},
    {"ep1800", "EP1810JC", "CLASSIC", "35,45"},
    {"ep1800", "EP1800ILC", "CLASSIC", "70,75,90"},
    {"ep1810pga", "EP1810GC", "CLASSIC", "35,45"},
    {"epm5016d", "EPM5016DC", "MAX5000", "1,2,15,17,20"},
    {"epm5016l", "EPM5016LC", "MAX5000", "1,2,15,17,20"},
    {"epm5016p", "EPM5016PC", "MAX5000", "1,2,15,17,20"},
    {"epm5016s", "EPM5016SC", "MAX5000", "1,2,15,17,20"},
    {"epm5032d", "EPM5032DC", "MAX5000", "1,2,15,17,20,25"},
    {"epm5032j", "EPM5032JC", "MAX5000", "1,2,15,17,20,25"},
    {"epm5032l", "EPM5032LC", "MAX5000", "1,2,15,17,20,25"},
    {"epm5032p", "EPM5032PC", "MAX5000", "1,2,15,17,20,25"},
    {"epm5032s", "EPM5032SC", "MAX5000", "1,2,15,17,20,25"},
    {"epm5064j", "EPM5064JC", "MAX5000", "1,2"},
    {"epm5064l", "EPM5064LC", "MAX5000", "1,2"},
    {"epm5128g", "EPM5128GC", "MAX5000", "1,2"},
    {"epm5128j", "EPM5128JC", "MAX5000", "1,2"},
    {"epm5128l", "EPM5128LC", "MAX5000", "1,2"},
    {"epm5128al", "EPM5128ALC", "MAX5000", "12,15,20"},
    {"epm5130g", "EPM5130GC", "MAX5000", "1,2"},
    {"epm5130j", "EPM5130JC", "MAX5000", "1,2"},
    {"epm5130l", "EPM5130LC", "MAX5000", "1,2"},
    {"epm5130q", "EPM5130QC", "MAX5000", "1,2"},
    {"epm5130w", "EPM5130WC", "MAX5000", "1,2"},
    {"epm5192g", "EPM5192GC", "MAX5000", "1,2"},
    {"epm5192j", "EPM5192JC", "MAX5000", "1,2"},
    {"epm5192l", "EPM5192LC", "MAX5000", "1,2"},
    {"epm9320lc84", "EPM9320LC84", "MAX9000", "12,15,20"},
    {"epm9320rc208", "EPM9320RC208", "MAX9000", "12,15,20"},
    {"epm9320gc280", "EPM9320GC280", "MAX9000", "12,15,20"},
    {"epm9320bc356", "EPM9320BC356", "MAX9000", "12,15,20"},
    {"epm9320alc84", "EPM9320ALC84", "MAX9000", "10,15"},
    {"epm9320arc208", "EPM9320ARC208", "MAX9000", "10,15"},
    {"epm9320abc356", "EPM9320ABC356", "MAX9000", "10,15"},
};

/* The speed grade that follows ORDER in text ("EP610LC-25"), copied to
 * speed; 0 if text names no such part. */
static int text_speed(const char *text, const char *order, char *speed, size_t size)
{
    size_t n = strlen(order);
    for (const char *p = text; p && *p; p++) {
        if (strncasecmp(p, order, n) || p[n] != '-' || (p > text && isalnum((unsigned char)p[-1])))
            continue;
        size_t digits = strspn(p + n + 1, "0123456789");
        if (!digits || digits >= size || isalnum((unsigned char)p[n + 1 + digits])) continue;
        snprintf(speed, size, "%.*s", (int)digits, p + n + 1);
        return 1;
    }
    return 0;
}

/* The device text of a POF (packet 2, "EPM5128JC-2") into name; 0 if fp
 * holds no POF. */
static int pof_device(FILE *fp, char *name, size_t size)
{
    unsigned char head[12], packet[6];
    if (fread(head, 1, sizeof(head), fp) != sizeof(head) || memcmp(head, "POF", 4)) return 0;
    unsigned count = head[8] | head[9] << 8 | (unsigned)head[10] << 16 | (unsigned)head[11] << 24;
    for (unsigned i = 0; i < count && i < 64; i++) {
        if (fread(packet, 1, sizeof(packet), fp) != sizeof(packet)) return 0;
        unsigned tag = packet[0] | packet[1] << 8;
        unsigned long length = packet[2] | packet[3] << 8 | (unsigned long)packet[4] << 16 |
                               (unsigned long)packet[5] << 24;
        if (tag == 2 && length > 0 && length < size) {
            if (fread(name, 1, length, fp) != length) return 0;
            name[length] = '\0';
            return 1;
        }
        if (fseek(fp, (long)length, SEEK_CUR)) return 0;
    }
    return 0;
}

/* The MAX+PLUS II device ("EPM5128JC-2") of the decoded part: the speed
 * grade from -d, else from the part named in the map, else the slowest
 * grade (with a note). 0 with a message if MAX+PLUS II has no such part
 * or grade. */
static int maxplus_device(const char *decoded, const char *device, const char *path,
                          char *part, size_t part_size, const char **family,
                          char *note, size_t note_size, char *error, size_t size)
{
    const char *order = NULL, *list = NULL;
    const max7_part_t *d = !strncmp(decoded, "epm7", 4) ? max7_part(decoded) : NULL;
    if (d) {
        order = d->order;
        const char *kind = order + 3 + strspn(order + 3, "0123456789");
        *family = *kind == 'S' ? "MAX7000S" : *kind == 'B' ? "MAX7000B" : "MAX7000AE";
        for (size_t i = 0; i < sizeof(quartus_parts) / sizeof(quartus_parts[0]); i++)
            if (!strcmp(quartus_parts[i].order, order)) list = quartus_parts[i].speeds;
    }
    char named[96] = "", speed[8] = "";
    /* The part the map names: the device of a POF, the design text or a
     * note of a JEDEC file. */
    FILE *fp = fopen(path, "rb");
    jed_map_t map;
    char why[128];
    memset(&map, 0, sizeof(map));
    if (fp && pof_device(fp, named, sizeof(named))) {
        /* named */
    } else if (fp && (rewind(fp), jed_read(fp, &map, why, sizeof(why)))) {
        size_t n = snprintf(named, sizeof(named), "%.40s", map.design ? map.design : "");
        for (size_t i = 0; i < map.nfields && n + 1 < sizeof(named); i++)
            if (map.fields[i][0] == 'N')
                n += (size_t)snprintf(named + n, sizeof(named) - n, " %.40s", map.fields[i]);
        jed_free(&map);
    }
    if (fp) fclose(fp);
    for (size_t i = 0; !d && i < sizeof(maxplus_parts) / sizeof(maxplus_parts[0]); i++) {
        if (strcmp(maxplus_parts[i].decoded, decoded)) continue;
        int found = (device && text_speed(device, maxplus_parts[i].order, speed, sizeof(speed))) ||
                    text_speed(named, maxplus_parts[i].order, speed, sizeof(speed));
        if (!order || found) {
            order = maxplus_parts[i].order;
            *family = maxplus_parts[i].family;
            list = maxplus_parts[i].speeds;
        }
        if (found) break;
    }
    if (!order) {
        snprintf(error, size, "MAX+PLUS II has no part for %s; export HDL with --equations --format=vhdl "
                 "--profile=portable", decoded);
        return 0;
    }
    *speed = '\0';
    if (device && text_speed(device, order, speed, sizeof(speed))) {
        if (list && !has_speed(list, speed)) {
            snprintf(error, size, "MAX+PLUS II has no %s-%s; its speed grades are %s", order, speed, list);
            return 0;
        }
    } else if (text_speed(named, order, speed, sizeof(speed)) && list && !has_speed(list, speed)) {
        /* Not a commercial grade of MAX+PLUS II: the slowest is used. */
        *speed = '\0';
    }
    if (!*speed && !list) {
        snprintf(error, size, "MAX+PLUS II needs a speed grade for %s; name the part as in -d %s-10",
                 order, order);
        return 0;
    }
    if (!*speed) {
        snprintf(speed, sizeof(speed), "%s", strrchr(list, ',') ? strrchr(list, ',') + 1 : list);
        snprintf(note, note_size, "The map names no speed grade, so the project uses %s-%s; name the part "
                 "as in -d %s-%s", order, speed, order, speed);
    }
    snprintf(part, part_size, "%s-%s", order, speed);
    return 1;
}

int sim_maxplus_project(const char *dest, const char *path, const char *library,
                        const char *device, unsigned flags, const char *pins,
                        const sim_project_env_t *env, char *error, size_t size)
{
    static const char *const compile[] = {"maxplus2", "-c", "-i", "recovered", NULL};
    char target[48] = "", part[96] = "", speed_note[200] = "", lost[512];
    const char *family = NULL, *original = NULL;
    char *logic = NULL;
    int ok = 0, unknown = 0;
    stage_t stage;
    sim_options_t options;
    if (size) *error = '\0';
    if (!*dest || !access(dest, F_OK)) {
        snprintf(error, size, "project needs a new directory");
        return 0;
    }
    if (!sim_load_options(path, library, device, flags, &options, error, size)) return 0;
    if (!maxplus_device(options.device, device, path, part, sizeof(part), &family, speed_note,
                        sizeof(speed_note), error, size) || !stage_open(&stage, dest, error, size)) {
        sim_options_free(&options);
        return 0;
    }
    const char *tdf_path = stage_file(&stage, "recovered.tdf"), *acf_path = stage_file(&stage, "recovered.acf");
    FILE *tdf = fopen(tdf_path, "wb"), *acf = fopen(acf_path, "wb");
    if (!tdf || !acf) {
        snprintf(error, size, "cannot write project %s", dest);
    } else {
        fprintf(acf, "-- MAX+PLUS II 10.2 settings for the %s design recovered by jedsim\n"
                "CHIP recovered\nBEGIN\n", part);
        ok = sim_boolean_sources(tdf, acf, path, library, device, flags, pins, "ahdl", target, sizeof(target),
                                 &options, &logic, &unknown, error, size);
    }
    if (ok) {
        sim_option_t *security = sim_option_find(&options, "security");
        sim_option_t *jtag = sim_option_find(&options, "jtag");
        sim_option_t *code = sim_option_find(&options, "user-code");
        int s = !strcmp(family, "MAX7000S");
        fprintf(acf, "  DEVICE = %s;\nEND;\n", part);
        if (logic) fprintf(acf, "\nLOGIC_OPTIONS\nBEGIN\n%sEND;\n", logic);
        fputs("\nGLOBAL_PROJECT_DEVICE_OPTIONS\nBEGIN\n", acf);
        fprintf(acf, "  SECURITY_BIT = %s;\n", security && !strcmp(security->value, "on") ? "ON" : "OFF");
        if (security) security->carried = 1;
        if (jtag) {
            fprintf(acf, "  %s = %s;\n", s ? "MAX7000S_ENABLE_JTAG" : "MAX7000AE_ENABLE_JTAG",
                    strcmp(jtag->value, "on") ? "OFF" : "ON");
            jtag->carried = 1;
        }
        /* 16 bits on S, 32 on AE and B. */
        if (code && !strncmp(code->value, "0x", 2) && strlen(code->value) == (s ? 6u : 10u)) {
            fprintf(acf, "  %s = %s;\n", s ? "MAX7000S_USER_CODE" : "MAX7000AE_USER_CODE", code->value + 2);
            code->carried = 1;
        }
        fprintf(acf, "END;\n\nGLOBAL_PROJECT_SYNTHESIS_ASSIGNMENT_OPTIONS\nBEGIN\n  DEVICE_FAMILY = %s;\n"
                "END;\n\nOTHER_CONFIGURATION\nBEGIN\n  EXPLICIT_FAMILY = 1;\nEND;\n", family);
    }
    free(logic);
    if (tdf && (ferror(tdf) || fclose(tdf))) ok = 0;
    if (acf && (ferror(acf) || fclose(acf))) ok = 0;
    manifest_t m = {
        .device = target, .part = part, .target = "maxplus-ahdl",
        .decoder = device && *device ? device : NULL, .tool = "MAX+PLUS II 10.2",
        .toolchain = "maxplus", .source = "recovered.tdf", .constraints = "recovered.acf",
        .profile = "native", .command = "maxplus2 -c -i recovered",
        .output = "recovered.pof", .steps = {compile},
        .preserved = {"digital logic", "pin assignments", "device options"},
        .warnings = {"Logic cell placement is not preserved", "Check timing separately",
                     *speed_note ? speed_note : NULL},
        .unknown = unknown ? "a register's clear and preset can be active together, which leaves its "
                             "level unknown (as in the MAX+PLUS II simulator)" : NULL
    };
    lost_options(&m, &options, lost, sizeof(lost));
    if (ok) ok = copy_original(&stage, path, &original);
    m.original = original;
    if (ok) ok = write_script(&stage) && write_manifest(&stage, &m, &options, env);
    ok = stage_close(&stage, dest, ok, error, size);
    sim_options_free(&options);
    return ok;
}

/* ---- ispLSI 1000: an ispLEVER Classic ABEL project ---- */

/* The ispLEVER Classic 2.1 parts of each decoded ispLSI 1000 part
 * ("ispLSI1016-60LJ44"): die, package and speed grades, slowest last. */
static const struct {
    const char *decoded, *die, *package, *speeds;
} isplever_parts[] = {
    {"isplsi1016lj44", "1016", "LJ44", "110,90,80,60"},
    {"isplsi1016lh44/883", "1016", "LH44/883", "60"},
    {"isplsi1016lt44", "1016", "LT44", "90,80,60"},
    {"isplsi1024lj68", "1024", "LJ68", "90,80,60"},
    {"isplsi1024lh68/883", "1024", "LH68/883", "60"},
    {"isplsi1024lt100", "1024", "LT100", "90,80,60"},
    {"isplsi1032lj84", "1032", "LJ84", "90,80,60"},
    {"isplsi1032lg84/883", "1032", "LG84/883", "60"},
    {"isplsi1032lt100", "1032", "LT100", "90,80,60"},
    {"isplsi1048lq120", "1048", "LQ120", "80,70,50"},
    {"isplsi1048clq128", "1048C", "LQ128", "70,50"},
    {"isplsi1048clg133/883", "1048C", "LG133/883", "50"},
    {"isplsi1016elj44", "1016E", "LJ44", "125,100,80"},
    {"isplsi1016elt44", "1016E", "LT44", "125,100,80"},
    {"isplsi1032elj84", "1032E", "LJ84", "125,100,90,80,70"},
    {"isplsi1032elt100", "1032E", "LT100", "150,125,100,90,80,70"},
    {"isplsi1048elq128", "1048E", "LQ128", "125,100,90,70,50"},
    {"isplsi1048elt128", "1048E", "LT128", "125,100,90,70,50"},
};

/* The speed grade of "ispLSI<die>-<speed><package>" in text, in any
 * case; 0 if none. */
static int isplever_speed(const char *text, const char *die, const char *package, char *speed, size_t size)
{
    size_t n = strlen(die), m = strlen(package);
    for (const char *p = text; p && *p; p++) {
        const char *s = p + 6;
        if (strncasecmp(p, "isplsi", 6) || (p > text && isalnum((unsigned char)p[-1])) ||
            strncasecmp(s, die, n) || s[n] != '-')
            continue;
        size_t digits = strspn(s + n + 1, "0123456789");
        const char *rest = s + n + 1 + digits;
        if (!digits || digits >= size || strncasecmp(rest, package, m) || isalnum((unsigned char)rest[m]) ||
            rest[m] == '/')
            continue;
        snprintf(speed, size, "%.*s", (int)digits, s + n + 1);
        return 1;
    }
    return 0;
}

int sim_isplever_project(const char *dest, const char *path, const char *library,
                         const char *device, unsigned flags, const char *pins,
                         const sim_project_env_t *env, char *error, size_t size)
{
    static const char *const compile[] = {"ahdl2blf", "recovered.abl", "-mod", "recovered", "-ojhd",
                                          "compile", "-prj", "recovered", "-def", "_PLSI_", "_LATTICE_",
                                          "-err", "automake.err", NULL};
    static const char *const reduce[] = {"iblifopt", "recovered.bl0", "-red", "bypin", "choose", "-collapse",
                                         "-pterms", "8", "-family", "-err", "automake.err", NULL};
    static const char *const link[] = {"iblflink", "recovered.bl1", "-o", "recovered.bl2", "-omod", "recovered",
                                       "-propadd", "-family", "PLSI", "-ues", "recovered.ues",
                                       "-err", "automake.err", NULL};
    static const char *const sweep[] = {"iblifopt", "recovered.bl2", "-red", "bypin", "choose", "-sweep",
                                        "-collapse", "all", "-pterms", "8", "-err", "automake.err", NULL};
    static const char *const pla[] = {"idiofft", "-i", "recovered.bl3", "-o", "recovered.tt2", "-propadd",
                                      "-idev", "PLSI", "-dev", "pla_basic", "-pla", "-err", "automake.err", NULL};
    char part[64];
    const char *prepare[] = {"dpm", "-i", "recovered.tt2", "-if", "pla", "-p", part, "-pre", NULL};
    const char *fit[] = {"dpm", "-i", "recovered.laf", "-if", "laf", "-p", part, "-s", "d", "-e", "2", "-z",
                         "-m", "16", "-n", "4", "-ta", "on", "-y", "recovered.xpn", "-r", "options.par", NULL};
    char target[48] = "", speed[8] = "", speed_note[200] = "", lost[512], text[1024];
    const char *original = NULL, *speeds = NULL, *die = NULL, *package = NULL;
    int ok = 0;
    stage_t stage;
    sim_options_t options;
    if (size) *error = '\0';
    if (!*dest || !access(dest, F_OK)) {
        snprintf(error, size, "project needs a new directory");
        return 0;
    }
    if (!sim_load_options(path, library, device, flags, &options, error, size)) return 0;
    for (size_t i = 0; i < sizeof(isplever_parts) / sizeof(isplever_parts[0]); i++)
        if (!strcmp(isplever_parts[i].decoded, options.device)) {
            die = isplever_parts[i].die;
            package = isplever_parts[i].package;
            speeds = isplever_parts[i].speeds;
        }
    if (!die) lsi2_part(options.device, &die, &package, &speeds);
    if (!die) {
        snprintf(error, size, "ispLEVER Classic has no part for %s", options.device);
        sim_options_free(&options);
        return 0;
    }
    /* The speed grade from -d, else from the PART NAME of the map, else
     * the slowest. */
    FILE *fp = device && isplever_speed(device, die, package, speed, sizeof(speed)) ? NULL : fopen(path, "rb");
    if (fp) {
        jed_map_t map;
        char why[128];
        memset(&map, 0, sizeof(map));
        if (jed_read(fp, &map, why, sizeof(why))) {
            isplever_speed(map.design, die, package, speed, sizeof(speed));
            jed_free(&map);
        }
        fclose(fp);
    }
    if (*speed && !has_speed(speeds, speed)) *speed = '\0';
    if (!*speed) {
        snprintf(speed, sizeof(speed), "%s", strrchr(speeds, ',') ? strrchr(speeds, ',') + 1 : speeds);
        snprintf(speed_note, sizeof(speed_note), "The map names no speed grade, so the project uses "
                 "ispLSI%s-%s%s", die, speed, package);
    }
    snprintf(part, sizeof(part), "ispLSI%s-%s%s", die, speed, package);
    if (!stage_open(&stage, dest, error, size)) {
        sim_options_free(&options);
        return 0;
    }
    const char *abl_path = stage_file(&stage, "recovered.abl"), *xpn_path = stage_file(&stage, "recovered.xpn");
    FILE *abl = fopen(abl_path, "wb"), *xpn = fopen(xpn_path, "wb");
    if (!abl || !xpn) {
        snprintf(error, size, "cannot write project %s", dest);
    } else {
        fprintf(xpn, "// PART: \t%s\n// FORMAT: \tPINNAME\t\tPINTYPE\tLOCK\tPULLUP\tSLOWSLEW\tOPENDRAIN"
                "\tOUTDELAY\tVOLTAGE\tCRIT\n", part);
        /* The fitter sets open drain for the whole ispLSI 2000 device
         * (OPENDRAIN in options.par): a map whose pads are all open drain
         * keeps native open-drain outputs, any other writes an open-drain
         * pad as an enable that drives low only. */
        const sim_option_t *all = sim_option_find(&options, "open-drain");
        lsi2_native_drain(all && !strcmp(all->value, "on") ? 1 : 2);
        ok = sim_boolean_sources(abl, xpn, path, library, device, flags, pins, "abel-isplever", target,
                                 sizeof(target), NULL, NULL, NULL, error, size);
        lsi2_native_drain(0);
    }
    if (abl && (ferror(abl) || fclose(abl))) ok = 0;
    if (xpn && (ferror(xpn) || fclose(xpn))) ok = 0;
    /* The fitter sets pull-up and slew rate for the whole device: they
     * carry over when all pads agree. */
    unsigned pulls = 0, pulled = 0, outputs = 0, slow = 0, drains = 0;
    sim_option_t *drain = sim_option_find(&options, "open-drain");
    if (drain) drain->carried = 1;
    for (unsigned i = 0; i < options.count; i++) {
        unsigned pin;
        char what[24];
        if (sscanf(options.items[i].key, "pin %u %23s", &pin, what) != 2) continue;
        if (!strcmp(what, "pull-up")) {
            pulls++;
            pulled += !strcmp(options.items[i].value, "on");
        } else if (!strcmp(what, "slew")) {
            outputs++;
            slow += !strcmp(options.items[i].value, "slow");
        } else if (!strcmp(what, "open-drain")) {
            drains += !strcmp(options.items[i].value, "on");
        }
    }
    for (unsigned i = 0; i < options.count; i++) {
        unsigned pin;
        char what[24];
        if (sscanf(options.items[i].key, "pin %u %23s", &pin, what) != 2) continue;
        if (!strcmp(what, "pull-up") && (!pulled || pulled == pulls)) options.items[i].carried = 1;
        if (!strcmp(what, "slew") && (!slow || slow == outputs)) options.items[i].carried = 1;
        if (!strcmp(what, "open-drain") && (!drains || (drain && !strcmp(drain->value, "on"))))
            options.items[i].carried = 1;
    }
    sim_option_t *y1 = sim_option_find(&options, "y1-reset"), *y2 = sim_option_find(&options, "y2-input");
    if (y1) y1->carried = 1;
    /* The 1016 Y2 pin is also the ISP clock: an input there needs
     * ISP_EXCEPT_Y2. */
    if (y2) y2->carried = 1;
    sim_option_t *security = sim_option_find(&options, "security");
    if (security) security->carried = 1;
    if (ok) {
        snprintf(text, sizeof(text),
                 "PART\t\t\t%s\nISP\t\t\tON\nISP_EXCEPT_Y2\t%s\nY1_AS_RESET\t\t%s\nPULL\t\t\t%s\n"
                 "SLOWSLEW\t\t%s\nSECURITY\t\t%s\nUSE_GLOBAL_RESET\tON\n%s", part,
                 y2 && !strcmp(y2->value, "on") ? "ON" : "OFF",
                 y1 && !strcmp(y1->value, "off") ? "OFF" : "ON", !pulls || pulled * 2 >= pulls ? "UP" : "OFF",
                 outputs && slow * 2 > outputs ? "ON" : "OFF",
                 security && !strcmp(security->value, "on") ? "ON" : "OFF",
                 !drain ? "" : !strcmp(drain->value, "on") ? "OPENDRAIN\t\tON\n" : "OPENDRAIN\t\tOFF\n");
        ok = write_file(stage_file(&stage, "options.par"), text);
    }
    manifest_t m = {
        .device = target, .part = part, .target = "isplever-abel",
        .decoder = device && *device ? device : NULL, .tool = "ispLEVER Classic 2.1",
        .toolchain = "isplever", .source = "recovered.abl", .constraints = "recovered.xpn",
        .profile = "native", .command = "ispLEVER Classic ispEXPERT flow (steps of project.json)",
        .output = "recovered.jed", .steps = {compile, reduce, link, sweep, pla, prepare, fit},
        .preserved = {"digital logic", "pin assignments", "device options"},
        .warnings = {"Logic placement is not preserved", "Check timing separately",
                     *speed_note ? speed_note : NULL}
    };
    lost_options(&m, &options, lost, sizeof(lost));
    if (ok) ok = copy_original(&stage, path, &original);
    m.original = original;
    if (ok) ok = write_script(&stage) && write_manifest(&stage, &m, &options, env);
    ok = stage_close(&stage, dest, ok, error, size);
    sim_options_free(&options);
    return ok;
}

/* ---- XC7300: an XACT 6.0.1 PLUSASM project ---- */

/* The XACT parts of the decoded XEPLD packages, their speed grades and
 * the grade used when the map names none or another (one XACT 6.0.1
 * fitted in the readback tests). XACT 6.0.1 has no XC7354 PC84 and no
 * XC7236A. */
static const struct {
    const char *decoded, *die, *package, *speeds, *speed;
} xepld_parts[] = {
    {"xc7318pc44", "7318", "PC44", "5,7", "5"},
    {"xc7336pc44", "7336", "PC44", "5,7,10,12,15", "5"},
    {"xc7354pc44", "7354", "PC44", "7,10,12,15", "12"},
    {"xc7354pc68", "7354", "PC68", "7,10,12,15", "12"},
    {"xc7372pc68", "7372", "PC68", "7,10,12,15", "12"},
    {"xc7372pc84", "7372", "PC84", "7,10,12,15", "12"},
    {"xc73108pc84", "73108", "PC84", "7,10,12,15,20", "12"},
    {"xc73108pq160", "73108", "PQ160", "7,10,12,15,20", "12"},
    {"xc73108pg144", "73108", "PG144", "7,10,12,15,20", "12"},
    {"xc73108bg225", "73108", "BG225", "7,10,12,15,20", "12"},
};

/* The speed grade of a MAKEJED heading ("XC73108-12PC84" after STX)
 * for die and package; 0 if the file names none. */
static int xepld_speed(const char *path, const char *die, const char *package, char *speed, size_t size)
{
    char head[512];
    FILE *fp = fopen(path, "rb");
    size_t n = fp ? fread(head, 1, sizeof(head) - 1, fp) : 0;
    if (fp) fclose(fp);
    head[n] = '\0';
    const char *p = memchr(head, 2, n);
    if (!p) return 0;
    p += 1 + strspn(p + 1, "\r\n");
    size_t d = strlen(die), digits;
    if (strncmp(p, "XC", 2) || strncmp(p + 2, die, d) || p[2 + d] != '-') return 0;
    p += 3 + d;
    digits = strspn(p, "0123456789");
    if (!digits || digits >= size || strncmp(p + digits, package, strlen(package))) return 0;
    snprintf(speed, size, "%.*s", (int)digits, p);
    return 1;
}

/* Whether the VMF at path locks a signal to pin 1 ("NAME PIN1"). */
static int xepld_uses_pin1(const char *path)
{
    char line[256];
    int found = 0;
    FILE *fp = fopen(path, "rb");
    while (fp && !found && fgets(line, sizeof(line), fp)) {
        size_t n = strcspn(line, "\r\n");
        found = n > 5 && !strncmp(line + n - 5, " PIN1", 5);
    }
    if (fp) fclose(fp);
    return found;
}

int sim_xepld_project(const char *dest, const char *path, const char *library,
                      const char *device, unsigned flags, const char *pins,
                      const sim_project_env_t *env, char *error, size_t size)
{
    char part[32], target[48] = "", speed[8] = "", speed_note[200] = "", lost[512], text[1024];
    const char *make[] = {"xemake6", "-r", "-p", text, "RECOVER.PLD", "RECOVER.PRG", NULL};
    const char *original = NULL, *die = NULL, *package = NULL, *fallback = NULL, *speeds = NULL;
    int ok = 0;
    stage_t stage;
    sim_options_t options;
    if (size) *error = '\0';
    if (!*dest || !access(dest, F_OK)) {
        snprintf(error, size, "project needs a new directory");
        return 0;
    }
    if (!sim_load_options(path, library, device, flags, &options, error, size)) return 0;
    for (size_t i = 0; i < sizeof(xepld_parts) / sizeof(xepld_parts[0]); i++)
        if (!strcmp(xepld_parts[i].decoded, options.device)) {
            die = xepld_parts[i].die;
            package = xepld_parts[i].package;
            speeds = xepld_parts[i].speeds;
            fallback = xepld_parts[i].speed;
        }
    if (!die) {
        snprintf(error, size, "XACT 6.0.1 has no part for %s; export PLUSASM for XACT 5.0 with "
                 "--equations --format=plusasm --profile=portable", options.device);
        sim_options_free(&options);
        return 0;
    }
    if (!xepld_speed(path, die, package, speed, sizeof(speed)) || !has_speed(speeds, speed)) {
        snprintf(speed_note, sizeof(speed_note), "The map names %s, so the project uses XC%s-%s%s",
                 *speed ? "a speed grade XACT does not list" : "no speed grade", die, fallback, package);
        snprintf(speed, sizeof(speed), "%s", fallback);
    }
    snprintf(part, sizeof(part), "%s-%s%s", die, speed, package);
    snprintf(text, sizeof(text), "XC%s", part);
    if (!stage_open(&stage, dest, error, size)) {
        sim_options_free(&options);
        return 0;
    }
    /* XEMAKE6 runs under DOS: 8.3 names. The source locks the pins for
     * XEMAKE6, the VMF for XACT 5.0 FITEQN -f. */
    const char *pld_path = stage_file(&stage, "RECOVER.PLD"), *vmf_path = stage_file(&stage, "RECOVER.VMF");
    FILE *pld = fopen(pld_path, "wb"), *vmf = fopen(vmf_path, "wb");
    if (!pld || !vmf) {
        snprintf(error, size, "cannot write project %s", dest);
    } else {
        fprintf(vmf, "1 XC%s\r\n", part);
        ok = sim_boolean_sources(pld, vmf, path, library, options.device, flags, pins, "plusasm-xact",
                                 target, sizeof(target), NULL, NULL, NULL, error, size);
    }
    if (pld && (ferror(pld) || fclose(pld))) ok = 0;
    if (vmf && (ferror(vmf) || fclose(vmf))) ok = 0;
    if (ok) {
        /* A single device; FastCLK use as in the fits of the readback
         * tests; unused pads undriven. Pin 1 of the PLCC packages is
         * also the master reset; XEMAKE6 takes an input there only with
         * MRINPUT: ON. */
        char ctl[600];
        int mr_input = !strncmp(package, "PC", 2) && xepld_uses_pin1(vmf_path);
        snprintf(ctl, sizeof(ctl),
                 "DEVICE: SINGLE\r\nDEVICE_OPTIONS: XC%s\r\nFASTCLOCK_OPT: ON\r\nREGISTER_OPT: INDESIGN\r\n"
                 "UIM_OPT: INDESIGN\r\nFOE_OPT: INDESIGN\r\nLOWPWR: INDESIGN\r\nPRELOAD_OPT: INDESIGN\r\n"
                 "MRINPUT: %s\r\nDRIVE_UNUSED_IO: OFF\r\nIGNORE_PIN_ASSIGNMENT: OFF\r\n"
                 "IGNORE_TSPEC: OFF\r\n", part, mr_input ? "ON" : "INDESIGN");
        ok = write_file(stage_file(&stage, "RECOVER.CTL"), ctl);
    }
    manifest_t m = {
        .device = target, .part = text, .target = "xact-plusasm",
        .decoder = options.device, .tool = "XACT 6.0.1 (XEMAKE6)",
        .toolchain = "xepld", .source = "RECOVER.PLD", .constraints = "RECOVER.VMF",
        .profile = "native", .command = "xemake6 -r -p <part> RECOVER.PLD RECOVER.PRG",
        .output = "RECOVER.PRG", .steps = {make},
        .preserved = {"digital logic", "pin assignments"},
        .warnings = {"Macrocell placement is not preserved", "Check timing separately",
                     "Power-up levels are not preserved: XEMAKE6 chooses the polarity of each register",
                     *speed_note ? speed_note : NULL}
    };
    lost_options(&m, &options, lost, sizeof(lost));
    if (ok) ok = copy_original(&stage, path, &original);
    m.original = original;
    if (ok) ok = write_script(&stage) && write_manifest(&stage, &m, &options, env);
    ok = stage_close(&stage, dest, ok, error, size);
    sim_options_free(&options);
    return ok;
}

/* ---- ispMACH 4000: an ispLEVER Classic ABEL project ---- */

/* The ispLEVER Classic part of an ispMACH 4000 device and package, the
 * fitter's device template and the parent constraint file. The part
 * number takes its speed grade and temperature range from the first of
 * names (-d, then the part the map names) that is this device and
 * package, else the slowest commercial grade (the LA automotive parts:
 * 75, extended range, lead-free), which *named reports. */
typedef struct {
    char part[40], type[16], package[16], speed[8], condition[8], template_[24], parent[24];
} lc4k_isplever_t;

static int lc4k_isplever(const Lc4kDevice *d, const Lc4kPackage *p, const char *const names[2],
                         lc4k_isplever_t *out, int *named)
{
    static const char *const series[][3] = {
        [LC4K_SERIES_V] = {"m4s", "v", "75"}, [LC4K_SERIES_B] = {"m4s", "b", "75"},
        [LC4K_SERIES_C] = {"m4s", "c", "75"}, [LC4K_SERIES_ZC] = {"m4z", "c", "75"},
        [LC4K_SERIES_ZE] = {"m4e", "e", "7"}
    };
    static const char *const kinds[][3] = {
        {"tq", "TQFP", ""}, {"cs", "csBGA", "s"}, {"uc", "ucBGA", "u"}, {"fp", "fpBGA", "f"},
        {"ft", "ftBGA", "f"}, {"ca", "caBGA", "c"}
    };
    const char *kind = NULL, *letter = NULL;
    int automotive = !strncmp(d->name, "LA", 2);
    if ((strncmp(d->name, "LC", 2) && !automotive) || d->series < 0 || d->series > LC4K_SERIES_ZE) return 0;
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
        if (!strncmp(p->name, kinds[i][0], 2)) {
            kind = kinds[i][1];
            letter = kinds[i][2];
        }
    if (!kind) return 0;
    /* The template counts the I/O cells whose output the package bonds
     * (ispLEVER names the 56-ball LC4064ZC template by 32 of them). */
    int cells = d->die->n_glbs * 16, io = 0;
    for (int i = 0; i < p->n_pins; i++) io += p->pins[i].kind == LC4K_PAD_IO && !p->pins[i].input_only;
    if (d->series == LC4K_SERIES_ZC && cells == 64 && !strcmp(p->name, "cs56")) io = 32;
    snprintf(out->template_, sizeof(out->template_), "%s_%d_%d%s", series[d->series][0], cells, io, letter);
    snprintf(out->parent, sizeof(out->parent), "lc4k%d%s.lci", cells, series[d->series][1]);
    snprintf(out->type, sizeof(out->type), "%s", d->name);
    snprintf(out->package, sizeof(out->package), "%d%s", p->n_pins, kind);
    /* the rest of a part number after the speed grade: "T44", "TN100",
     * "F256A", then C, I or E */
    char tail[24];
    snprintf(tail, sizeof(tail), "%s%s%d%s", p->code, d->series == LC4K_SERIES_ZE || automotive ? "N" : "",
             p->n_pins, p->suffix);
    snprintf(out->speed, sizeof(out->speed), "%s", series[d->series][2]);
    snprintf(out->condition, sizeof(out->condition), "%s", automotive ? "E" : "C");
    *named = 0;
    size_t n = strlen(d->name);
    for (int k = 0; k < 2 && !*named; k++) {
        const char *s = names[k];
        if (!s || strncasecmp(s, d->name, n) || s[n] != '-') continue;
        s += n + 1;
        size_t digits = strspn(s, "0123456789");
        if (!digits || digits > 2 || strncasecmp(s + digits, tail, strlen(tail))) continue;
        const char *c = s + digits + strlen(tail);
        if (strlen(c) != 1 || !strchr("CIEcie", *c)) continue;
        snprintf(out->speed, sizeof(out->speed), "%.*s", (int)digits, s);
        out->condition[0] = (char)toupper((unsigned char)*c);
        *named = 1;
    }
    snprintf(out->part, sizeof(out->part), "%s-%s%s%s", d->name, out->speed, tail, out->condition);
    return 1;
}

/* The ABEL-HDL name of the signal on pin, "" for none. */
static void lc4k_abel_pin(const sim_equations_t *e, unsigned pin, char *out, size_t size)
{
    const char *name = pin_signal(e, pin);
    if (name) eq_abel_name(name, out, size);
    else *out = '\0';
}

/* Pins of e whose option KIND has VALUE, as "VALUE = a, b;" (NULL out:
 * only count them). */
static unsigned lc4k_list(FILE *out, const sim_equations_t *e, sim_options_t *o, const char *kind,
                          const char *value, const char *label)
{
    unsigned n = 0;
    for (unsigned i = 0; i < o->count; i++) {
        unsigned pin;
        char what[24], name[48];
        if (sscanf(o->items[i].key, "pin %u %23s", &pin, what) != 2 || strcmp(what, kind) ||
            strcmp(o->items[i].value, value)) continue;
        lc4k_abel_pin(e, pin, name, sizeof(name));
        if (!*name) continue;
        if (out) fprintf(out, "%s%s", n ? ", " : label, name);
        o->items[i].carried = 1;
        n++;
    }
    if (out && n) fputs(";\n", out);
    return n;
}

/* recovered.lct: the part, the parent constraint file of its die, the
 * pin locations and the pad settings and global options of the map. */
static int lc4k_lct(FILE *out, const sim_equations_t *e, sim_options_t *o, const Lc4kPackage *p,
                    const lc4k_isplever_t *part)
{
    static const char *const pulls[][2] = {
        {"pull-up", "UP"}, {"pull-down", "DOWN"}, {"keeper", "HOLD"}, {"float", "OFF"}
    };
    char speed[8], name[48];
    /* Grade 75 is 7.5 ns, 10 is 10 ns. */
    const char *g = part->speed;
    if (strlen(g) == 2 && g[0] != '1') snprintf(speed, sizeof(speed), "-%c.%c", g[0], g[1]);
    else snprintf(speed, sizeof(speed), "-%s", g);
    fprintf(out, "[Device]\nFamily = lc4k;\nPartNumber = %s;\nPackage = %s;\nPartType = %s;\nSpeed = %s;\n",
            part->part, part->package, part->type, speed);
    if (part->condition[0] != 'E')
        fprintf(out, "Operating_condition = %s;\n", part->condition[0] == 'I' ? "IND" : "COM");
    fprintf(out, "Status = Production;\n\n[Revision]\nParent = %s;\n\n", part->parent);
    /* The macrocells of the map stay nodes: collapsed into their fanout,
     * they need more GLB inputs and product terms per block than the
     * original placement had, and under its pin locks lpf4k may then fail
     * to place the design. */
    fputs("[Global Constraints]\nNode_collapse = No;\n", out);
    /* A sum of more than 16 product terms takes clusters from its
     * neighbours. lpf4k does not always find the steering of the original
     * fit when a block has no cluster to spare, and it does not split a
     * function until it has more than Max_PTerm_Split terms (80 by
     * default); split at 16, it can move part of a wide sum to a block
     * with room. */
    unsigned widest = 0;
    for (unsigned i = 0; i < e->nequations; i++)
        for (unsigned g = 0; g < e->equations[i].ngroups; g++)
            if (e->equations[i].group[g].nterms > widest) widest = e->equations[i].group[g].nterms;
    if (widest > 16) fputs("Max_PTerm_Split = 16;\n", out);
    /* A map that uses the XOR of a cell: the ABEL declares those signals
     * 'xor', and D/T synthesis is turned off, so that every register
     * keeps the type and the XOR of the map. With D/T synthesis on,
     * ispLEVER still made T flip-flops of 11 of the 32 XOR registers of
     * a reference counter, and the 224 product terms instead of 160 did
     * not fit under the pin locks. */
    int xor_cell = 0;
    for (unsigned i = 0; i < e->nequations; i++) {
        const char *x = e->equations[i].ext;
        if (e->equations[i].ngroups == 2 && (!*x || !strcmp(x, "d") || !strcmp(x, "l") || !strcmp(x, "t")))
            xor_cell = 1;
    }
    if (xor_cell) fputs("DT_Synthesis = No;\n", out);
    fprintf(out, "Zero_hold_time = %s;\n", option_is(o, "zero-hold", "on") ? "Yes" : "No");
    carry(o, "zero-hold");
    if (sim_option_find(o, "security")) {
        fprintf(out, "Security = %s;\n", option_is(o, "security", "on") ? "On" : "Off");
        carry(o, "security");
    }
    fputs("\n[Location Assignments]\nlayer = OFF;\n", out);
    for (unsigned pin = 1; pin <= e->npins && pin <= (unsigned)p->n_pins; pin++) {
        lc4k_abel_pin(e, pin, name, sizeof(name));
        if (*name) fprintf(out, "%s = pin, %s, -, -, -;\n", name, p->pins[pin - 1].name);
    }
    /* Power-up: the fitter picks a level for a register left to it. */
    fputs("\n[Register Powerup]\n", out);
    for (int level = 0; level < 2; level++) {
        unsigned count = 0;
        for (unsigned i = 0; i < e->nsignals; i++) {
            const sim_eq_signal_t *s = &e->signals[i];
            if (s->unused || s->ext[0] || !eq_source_storage(e, i) || s->initial != level) continue;
            eq_abel_name(s->name, name, sizeof(name));
            fprintf(out, "%s%s", count++ ? ", " : level ? "SET = " : "RESET = ", name);
        }
        if (count) fputs(";\n", out);
    }
    fputs("\n[Pullup]\n", out);
    for (unsigned i = 0; i < o->count; i++)
        for (size_t k = 0; k < sizeof(pulls) / sizeof(pulls[0]); k++)
            if (!strcmp(o->items[i].key, "termination") && !strcmp(o->items[i].value, pulls[k][0])) {
                fprintf(out, "Default = %s;\n", pulls[k][1]);
                o->items[i].carried = 1;
            }
    /* The ZE terminates each pin. */
    for (size_t k = 0; k < sizeof(pulls) / sizeof(pulls[0]); k++) {
        char label[16];
        snprintf(label, sizeof(label), "%s = ", pulls[k][1]);
        lc4k_list(out, e, o, "termination", pulls[k][0], label);
    }
    fputs("\n[SLEWRATE]\nDefault = FAST;\n", out);
    lc4k_list(out, e, o, "slew", "slow", "SLOW = ");
    lc4k_list(out, e, o, "slew", "fast", "FAST = ");
    /* The I/O type gives the input threshold (LVCMOS33 high, LVCMOS18
     * low) and open drain (_OD). */
    fputs("\n[IO TYPES]\nlayer = OFF;\n", out);
    for (unsigned i = 0; i < o->count; i++) {
        unsigned pin;
        char what[24], key[40];
        if (sscanf(o->items[i].key, "pin %u %23s", &pin, what) != 2 || strcmp(what, "threshold")) continue;
        lc4k_abel_pin(e, pin, name, sizeof(name));
        if (!*name) continue;
        snprintf(key, sizeof(key), "pin %u open-drain", pin);
        sim_option_t *drain = sim_option_find(o, key);
        fprintf(out, "%s = LVCMOS%s%s, PIN, -, -;\n", name, strcmp(o->items[i].value, "low") ? "33" : "18",
                drain && !strcmp(drain->value, "on") ? "_OD" : "");
        o->items[i].carried = 1;
        if (drain) drain->carried = 1;
    }
    return !ferror(out);
}

/* A register declared active low reads, in ABEL-HDL, the complement of
 * its pin. An ispMACH 4000 cell drives the pin from the register, so
 * name the register by its pin level instead: the data and every read
 * inverted, the reset and preset swapped (the reset of the active-low
 * name sets the pin) and the power-up level inverted: the reverse of
 * the decoder, which names an unnamed pin register that powers up high
 * this way. The clock and clock enable stay as they are. */
static void lc4k_register_levels(sim_equations_t *e)
{
    for (unsigned s = 0; s < e->nsignals; s++) {
        sim_eq_signal_t *sig = &e->signals[s];
        if (!sig->low || sig->ext[0] || !eq_source_storage(e, s)) continue;
        sig->low = 0;
        sig->initial ^= 1;
        for (unsigned i = 0; i < e->nequations; i++) {
            sim_eq_equation_t *eq = &e->equations[i];
            if (eq->signal == s) {
                if (!strcmp(eq->ext, "d") || !strcmp(eq->ext, "t") || !strcmp(eq->ext, "l") || !eq->ext[0])
                    eq->negated ^= 1;
                else if (!strcmp(eq->ext, "ar"))
                    memcpy(eq->ext, "ap", 3);
                else if (!strcmp(eq->ext, "ap"))
                    memcpy(eq->ext, "ar", 3);
            }
            for (unsigned g = 0; g < eq->ngroups; g++)
                for (unsigned t = 0; t < eq->group[g].nterms; t++)
                    for (unsigned k = 0; k < eq->group[g].terms[t].nliterals; k++)
                        if (eq->group[g].terms[t].literals[k].signal == s)
                            eq->group[g].terms[t].literals[k].negated ^= 1;
        }
    }
}

int sim_isplever4k_project(const char *dest, const char *path, const char *library,
                           const char *device, unsigned flags, const char *pins,
                           const sim_project_env_t *env, char *error, size_t size)
{
    static const char *const compile[] = {"ahdl2blf", "recovered.abl", "-mod", "recovered", "-ojhd", "compile",
                                          "-def", "_AMDMACH_", "_MACH_", "_LSI5K_", "_LATTICE_", "_PLSI_",
                                          "_MACH4ZE_", "-err", "automake.err", NULL};
    static const char *const reduce[] = {"mblifopt", "recovered.bl0", "-collapse", "none", "-reduce", "none",
                                         "-err", "automake.err", NULL};
    static const char *const link[] = {"mblflink", "recovered.bl1", "-o", "recovered.bl2", "-omod", "recovered",
                                       "-family", "-err", "automake.err", NULL};
    static const char *const import[] = {"impsrc", "-prj", "recovered", "-lci", "recovered.lct", "-log",
                                         "recovered.imp", "-err", "automake.err", "-tti", "recovered.bl2",
                                         "-dir", ".", NULL};
    static const char *const optimize_options[] = {"abelvci", "-vci", "recovered.lct", "-blifopt",
                                                   "recovered.b2_", NULL};
    static const char *const optimize[] = {"mblifopt", "recovered.bl2", "-sweep", "-mergefb", "-err",
                                           "automake.err", "-o", "recovered.bl3", "@recovered.b2_", NULL};
    static const char *const synthesis_options[] = {"abelvci", "-vci", "recovered.lct", "-dev", "lc4k",
                                                    "-diofft", "recovered.d0", NULL};
    static const char *const synthesis[] = {"mdiofft", "recovered.bl3", "-family", "AMDMACH", "-idev", "van",
                                            "-o", "recovered.bl4", "-oxrf", "recovered.xrf", "-err",
                                            "automake.err", "@recovered.d0", NULL};
    static const char *const prefit_options[] = {"abelvci", "-vci", "recovered.lct", "-dev", "lc4k", "-prefit",
                                                 "recovered.l0", NULL};
    static const char *const prefit[] = {"prefit", "-blif", "-inp", "recovered.bl4", "-out", "recovered.bl5",
                                         "-err", "automake.err", "-log", "recovered.log", "-mod", "recovered",
                                         "@recovered.l0", "-sc", NULL};
    lc4k_isplever_t part;
    const char *fit[] = {"lpf4k", "-i", "recovered.bl5", "-lci", "recovered.lct", "-d", part.template_,
                         "-lco", "recovered.lco", "-html_rpt", "-fti", "recovered.fti", "-fmt", "PLA",
                         "-tto", "recovered.tt4", "-eqn", "recovered.eq3", "-tmv", "recovered.tmv", NULL};
    stage_t stage;
    sim_options_t options;
    sim_equations_t e;
    eq_metadata_t meta = {0};
    char lost[512], speed_note[200] = "", named_part[64] = "";
    const char *original = NULL;
    int ok = 0, named = 0;
    if (size) *error = '\0';
    if (!*dest || !access(dest, F_OK)) {
        snprintf(error, size, "project needs a new directory");
        return 0;
    }
    if (!sim_load_options(path, library, device, flags, &options, error, size)) return 0;
    const Lc4kPackage *package = NULL;
    const Lc4kDevice *lc4k = lc4k_device_by_name(options.device, 0, &package);
    FILE *fp = fopen(path, "rb");
    if (fp) {
        jed_map_t map;
        char why[128];
        memset(&map, 0, sizeof(map));
        if (jed_read(fp, &map, why, sizeof(why))) {
            for (size_t i = 0; i < map.nfields && !named_part[0]; i++)
                lc4k_named_part(map.fields[i], named_part, sizeof(named_part));
            if (!named_part[0] && map.design) lc4k_named_part(map.design, named_part, sizeof(named_part));
            jed_free(&map);
        }
        fclose(fp);
    }
    const char *names[2] = {device && *device ? device : NULL, named_part[0] ? named_part : NULL};
    if (!lc4k || !package || !lc4k_isplever(lc4k, package, names, &part, &named)) {
        snprintf(error, size, "ispLEVER Classic has no part for %s", options.device);
        sim_options_free(&options);
        return 0;
    }
    if (!named)
        snprintf(speed_note, sizeof(speed_note), "The map names no speed grade, so the project uses %s",
                 part.part);
    /* Open drain goes to the I/O types of recovered.lct. */
    jed4k_native_drain(1);
    int loaded = sim_load_export(NULL, path, library, device, flags, &e, pins, &meta, error, size);
    jed4k_native_drain(0);
    if (!loaded) {
        sim_options_free(&options);
        return 0;
    }
    for (unsigned i = 0; i < e.nequations; i++) {
        if (e.equations[i].truncated) {
            snprintf(error, size, "%s: truncated equation for %s", e.device,
                     e.signals[e.equations[i].signal].name);
            goto done;
        }
    }
    for (unsigned i = 0; i < e.nsignals; i++) {
        if (!e.signals[i].unused && e.signals[i].initial > 1) {
            snprintf(error, size, "%s: ispLEVER cannot preserve an unknown power-up level", e.signals[i].name);
            goto done;
        }
    }
    lc4k_register_levels(&e);
    if (!stage_open(&stage, dest, error, size)) goto done;
    FILE *abl = fopen(stage_file(&stage, "recovered.abl"), "wb");
    ok = abl && eq_write_abel_isplever(abl, &e, error, size);
    if (abl && (ferror(abl) || fclose(abl))) ok = 0;
    if (ok) {
        FILE *lct = fopen(stage_file(&stage, "recovered.lct"), "wb");
        ok = lct && lc4k_lct(lct, &e, &options, package, &part);
        if (lct && (ferror(lct) || fclose(lct))) ok = 0;
        if (!ok && !*error) snprintf(error, size, "cannot write project %s", dest);
    }
    manifest_t m = {
        .device = options.device, .part = part.part, .target = "isplever-abel",
        .decoder = device && *device ? device : NULL, .tool = "ispLEVER Classic 2.1",
        .toolchain = "isplever", .source = "recovered.abl", .constraints = "recovered.lct",
        .profile = "native", .command = "ispLEVER Classic ispMACH 4000 flow (steps of project.json)",
        .output = "recovered.jed",
        .steps = {compile, reduce, link, import, optimize_options, optimize, synthesis_options, synthesis,
                  prefit_options, prefit, fit},
        .preserved = {"digital logic", "pin assignments", "device options"},
        .warnings = {"Logic placement is not preserved", "Check timing separately",
                     *speed_note ? speed_note : NULL}
    };
    lost_options(&m, &options, lost, sizeof(lost));
    if (ok) ok = copy_original(&stage, path, &original);
    m.original = original;
    if (ok) ok = write_script(&stage) && write_manifest(&stage, &m, &options, env);
    ok = stage_close(&stage, dest, ok, error, size);
done:
    free(meta.labels);
    sim_equations_free(&e);
    sim_options_free(&options);
    return ok;
}
