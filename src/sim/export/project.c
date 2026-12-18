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
#include "pof.h"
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
    *name = dot && (!strcmp(dot, ".pof") || !strcmp(dot, ".POF")) ? "original.pof" : "original.jed";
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
enum { MAX_STEPS = 6, MAX_NOTES = 6 };
typedef struct {
    const char *device, *part, *target, *tool, *toolchain, *source, *constraints, *original, *output;
    const char *command, *profile;
    const char *decoder;        /* the -d DEVICE that reads the original, or NULL */
    const char *environment;    /* NAME=VALUE for the steps, or NULL */
    const char *const *steps[MAX_STEPS];
    const char *preserved[MAX_NOTES], *warnings[MAX_NOTES];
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
        .device = e.device, .target = "cupl", .tool = "LinCUPL", .source = "recovered.pld",
        .decoder = device && *device ? device : NULL, .profile = "native",
        .command = !lc4k ? "cupl -jxm1 recovered.pld" : hold ?
                   "cupl -jxm1 recovered.pld && machfitr recovered.pla -lci recovered.lci -sh" :
                   "cupl -jxm1 recovered.pld && machfitr recovered.pla -lci recovered.lci",
        .output = max7 ? "recovered.pof" : "recovered.jed",
        /* The legacy fitter mode can set every option the .pld names:
         * the extended mode cannot turn the pin keeper on. */
        .environment = max7 || lc4k || pld ? NULL : "LINCUPL_FIT150X_MODE=legacy",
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
