/* SPDX-License-Identifier: BSD-2-Clause */
/* Extended sequential model API: unknown levels, external drive of
 * bidirectional pins, storage readback and changes, names and the
 * combinational admission rule. */
#include "platform.h"
#include "sim_seq.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static sim_seq_model_t *model;
static unsigned char *state, *next;
static size_t size;
static unsigned char drive[SIM_TRUTH_PINS], out[SIM_TRUTH_PINS], status[SIM_TRUTH_PINS];
static char error[256];
static int failures;

#define CHECK(cond, ...) do { if (!(cond)) { \
    fprintf(stderr, "%s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); failures++; } } while (0)

static int step(unsigned flags)
{
    error[0] = '\0';
    int ok = sim_seq_step_ex(model, state, next, drive, flags, out, status,
                             error, sizeof(error));
    if (ok) memcpy(state, next, size);
    return ok;
}

static void load(const char *library, const char *path, unsigned flags)
{
    sim_seq_free(model);
    free(state);
    if (!sim_jed_seq_load_ex(path, library, "", flags, &model, error, sizeof(error))) {
        fprintf(stderr, "load failed: %s\n", error);
        exit(1);
    }
    size = sim_seq_state_size(model);
    state = malloc(2 * size);
    if (!state) exit(1);
    next = state + size;
    sim_seq_initial(model, state);
    memset(drive, 0, sizeof(drive));
    /* With SIM_SEQ_DRIVE_OUTPUTS every output entry counts. */
    const sim_truth_t *pins = sim_seq_pins(model);
    for (unsigned i = 0; i < pins->noutputs; i++) drive[pins->outputs[i]] = SIM_SEQ_RELEASE;
}

static int storage_index(const char *wanted)
{
    char name[32];
    unsigned char powerup;
    for (unsigned i = 0; i < sim_seq_storage_count(model); i++)
        if (sim_seq_storage(model, i, name, sizeof(name), &powerup) && !strcmp(name, wanted))
            return (int)i;
    fprintf(stderr, "no storage %s\n", wanted);
    exit(1);
}

/* t16c: w (P12) = io # e & !a reads the three-state pin io (P16). */
static void bidirectional(const char *library, const char *path)
{
    char reason[160];
    int low;
    load(library, path, 0);
    CHECK(!sim_seq_pin_name(model, 12, NULL), "names without SIM_LOAD_PLD_NAMES");
    CHECK(!sim_seq_combinational(model, reason, sizeof(reason)) &&
          strstr(reason, "feeds the array"), "combinational: %s", reason);
    load(library, path, SIM_LOAD_PLD_NAMES);
    const char *name = sim_seq_pin_name(model, 12, &low);
    CHECK(name && !strcmp(name, "w") && !low, "P12 name %s", name ? name : "(none)");
    name = sim_seq_pin_name(model, 18, &low);
    CHECK(name && !strcmp(name, "y") && low, "P18 name %s", name ? name : "(none)");
    CHECK(!sim_seq_pin_name(model, 10, &low) && !low, "P10 has no declaration");
    CHECK(!sim_seq_pin_name(model, 0, NULL) && !sim_seq_pin_name(model, 999, NULL), "pin range");
    CHECK(sim_seq_pins(model)->role[16] == SIM_PIN_OUTPUT, "P16 role");

    /* io disabled (c = 0) and e = 0: P12 follows the floating pin. */
    CHECK(!step(0) && strstr(error, "P12 is indeterminate"), "binary step: %s", error);
    CHECK(step(SIM_SEQ_ALLOW_UNKNOWN), "unknown step: %s", error);
    CHECK(out[12] == 'X' && out[16] == 'Z' && !status[12], "P12 %c P16 %c", out[12], out[16]);
    for (int level = 0; level < 2; level++) {
        drive[16] = (unsigned char)level;
        CHECK(step(SIM_SEQ_DRIVE_OUTPUTS), "driven step: %s", error);
        CHECK(out[12] == '0' + level && out[16] == 'Z', "driven %d: P12 %c P16 %c",
              level, out[12], out[16]);
    }
    /* Without the flag the entry of an output pin is ignored. */
    CHECK(step(SIM_SEQ_ALLOW_UNKNOWN) && out[12] == 'X', "ignored drive: %c", out[12]);
    drive[16] = SIM_SEQ_RELEASE;
    CHECK(step(SIM_SEQ_DRIVE_OUTPUTS | SIM_SEQ_ALLOW_UNKNOWN) && out[12] == 'X', "released");
    /* Hold keeps the level last read from the disabled pad; release
     * lets it float again; undriven is as without the flag. */
    drive[16] = 1;
    CHECK(step(SIM_SEQ_DRIVE_OUTPUTS) && out[12] == '1', "driven again: %c", out[12]);
    drive[16] = SIM_SEQ_HOLD;
    CHECK(step(SIM_SEQ_DRIVE_OUTPUTS) && out[12] == '1' && out[16] == 'Z', "held: %c", out[12]);
    drive[16] = SIM_SEQ_RELEASE;
    CHECK(step(SIM_SEQ_DRIVE_OUTPUTS | SIM_SEQ_ALLOW_UNKNOWN) && out[12] == 'X', "floats");
    drive[16] = SIM_SEQ_UNDRIVEN;
    CHECK(step(SIM_SEQ_DRIVE_OUTPUTS | SIM_SEQ_ALLOW_UNKNOWN) && out[12] == 'X', "undriven");
    drive[16] = 7;
    CHECK(!step(SIM_SEQ_DRIVE_OUTPUTS) && strstr(error, "P16"), "invalid drive: %s", error);
    drive[16] = 1;
    CHECK(!step(1u << 7), "invalid flags");
    /* e = 1, a = 0 decides P12 without io. */
    drive[11] = 1;
    CHECK(step(0) && out[12] == '1', "e & !a: %c", out[12]);
    drive[11] = 0;
    /* An unknown input reaches the outputs that depend on it. */
    drive[1] = drive[2] = SIM_SEQ_X;
    CHECK(step(SIM_SEQ_ALLOW_UNKNOWN), "X inputs: %s", error);
    CHECK(out[16] == 'Z' && out[12] == 'X', "X inputs: P16 %c P12 %c", out[16], out[12]);
    drive[1] = drive[2] = 1;
    drive[3] = 1;               /* c = 1, d = 0 enables io = a & b */
    CHECK(step(0) && out[16] == '1' && out[12] == '1', "io enabled: %c %c", out[16], out[12]);
    drive[3] = 'x';
    CHECK(!step(SIM_SEQ_ALLOW_UNKNOWN) && strstr(error, "P3"), "invalid input code");
    drive[3] = 1;
    /* Driving an enabled output is a conflict. */
    drive[16] = 0;
    CHECK(!step(SIM_SEQ_DRIVE_OUTPUTS) && strstr(error, "P16"), "conflict: %s", error);
    CHECK(step(SIM_SEQ_DRIVE_OUTPUTS | SIM_SEQ_ALLOW_UNKNOWN), "conflict: %s", error);
    CHECK(out[16] == 'X' && status[16] == SIM_SEQ_CONFLICT, "conflict: %c %u", out[16], status[16]);
}

/* A D register q at qpin, clocked by clk from data a, observed at qpin
 * with the given output polarity (pins: clk a q invert storage). */
static void registered(const char *library, const char *path, unsigned clk,
                       unsigned a, unsigned q, unsigned invert, const char *storage)
{
    char reason[160];
    load(library, path, SIM_LOAD_PLD_NAMES);
    CHECK(!sim_seq_combinational(model, reason, sizeof(reason)), "registered admitted");
    CHECK(sim_seq_is_clock(model, clk) && !sim_seq_is_clock(model, a) &&
          !sim_seq_is_clock(model, 0) && !sim_seq_is_clock(model, 9999), "clock pins");
    /* Both designs declare the output pin as q, active low when inverted. */
    int low;
    const char *pin_name = sim_seq_pin_name(model, q, &low);
    CHECK(pin_name && !strcmp(pin_name, "q") && low == (int)invert, "P%u name %s", q,
          pin_name ? pin_name : "(none)");
    int index = storage_index(storage);
    unsigned char powerup, name[32];
    sim_seq_storage(model, (unsigned)index, (char *)name, sizeof(name), &powerup);
    CHECK(sim_seq_storage_value(model, state, (unsigned)index) == powerup, "power-up readback");
    CHECK(!sim_seq_storage_value(model, state, 999), "invalid index");
    drive[a] = 1;
    CHECK(step(0), "settle: %s", error);
    drive[clk] = 1;
    CHECK(step(0), "clock: %s", error);
    CHECK(sim_seq_storage_value(model, state, (unsigned)index) == '1', "clocked 1");
    CHECK(out[q] == (invert ? '0' : '1'), "output %c", out[q]);
    /* Preload is for the initial state only; set_storage at any time. */
    CHECK(!sim_seq_preload(model, state, (unsigned)index, 0), "late preload");
    CHECK(sim_seq_set_storage(model, state, (unsigned)index, 0), "set 0");
    CHECK(sim_seq_storage_value(model, state, (unsigned)index) == '0', "readback 0");
    CHECK(step(0), "re-settle: %s", error);       /* same levels: no edge */
    CHECK(out[q] == (invert ? '1' : '0'), "after set: %c", out[q]);
    CHECK(sim_seq_storage_value(model, state, (unsigned)index) == '0', "kept 0");
    CHECK(!sim_seq_set_storage(model, state, (unsigned)index, 2), "invalid value");
    CHECK(!sim_seq_set_storage(model, state, 999, 0), "invalid storage");
    CHECK(sim_seq_set_storage(model, state, (unsigned)index, SIM_SEQ_X), "set X");
    CHECK(sim_seq_storage_value(model, state, (unsigned)index) == 'X', "readback X");
    CHECK(!step(0) && strstr(error, "indeterminate"), "X output: %s", error);
    CHECK(step(SIM_SEQ_ALLOW_UNKNOWN) && out[q] == 'X', "X output %c", out[q]);
    /* A clock edge loads a known level again. */
    drive[clk] = 0;
    CHECK(step(SIM_SEQ_ALLOW_UNKNOWN), "clock low: %s", error);
    drive[clk] = 1;
    CHECK(step(0) && out[q] == (invert ? '0' : '1'), "reloaded: %c", out[q]);
    /* An unknown data level is captured as unknown. */
    drive[clk] = 0;
    drive[a] = SIM_SEQ_X;
    CHECK(step(0), "X data, no edge: %s", error);
    drive[clk] = 1;
    CHECK(step(SIM_SEQ_ALLOW_UNKNOWN) && out[q] == 'X', "X data: %c", out[q]);
    CHECK(sim_seq_storage_value(model, state, (unsigned)index) == 'X', "captured X");
}

/* y = !y # a: a = 1 sets y; once a is 0 again, y does not settle. From
 * power-up y is unknown, which it holds. */
static void oscillator(const char *library, const char *path, unsigned pin, unsigned input)
{
    load(library, path, 0);
    CHECK(step(SIM_SEQ_ALLOW_UNKNOWN) && out[pin] == 'X' && !(status[pin] & SIM_SEQ_UNSTABLE),
          "power-up: %s %c %u", error, out[pin], status[pin]);
    drive[input] = 1;
    CHECK(step(0) && out[pin] == '1', "set: %s %c", error, out[pin]);
    drive[input] = 0;
    CHECK(!step(0), "unstable binary step succeeded");
    CHECK(step(SIM_SEQ_ALLOW_UNKNOWN), "unstable step: %s", error);
    CHECK(out[pin] == 'X' && (status[pin] & SIM_SEQ_UNSTABLE), "P%u %c %u", pin, out[pin], status[pin]);
}

/* The .pld is for another device: its names are not used, and it does
 * not select the device either. */
static void unnamed(const char *library, const char *path)
{
    load(library, path, SIM_LOAD_PLD_NAMES);
    for (unsigned p = 0; p < SIM_TRUTH_PINS; p++)
        CHECK(!sim_seq_pin_name(model, p, NULL), "P%u is named", p);
    printf("%s\n", sim_seq_pins(model)->device);
}

static void combinational(const char *library, const char *path)
{
    char reason[160] = "unchanged";
    load(library, path, 0);
    CHECK(sim_seq_combinational(model, reason, sizeof(reason)) && !reason[0], "%s", reason);
    CHECK(sim_seq_combinational(model, NULL, 0), "without reason");
}

static void counted(const char *library, const char *path, unsigned count)
{
    CHECK(!sim_jed_seq_load(path, library, "", &model, error, sizeof(error)),
          "legacy load accepted %u positions", count);
    if (model || !sim_jed_seq_load_n(path, library, "", 0, &model, error, sizeof(error))) {
        CHECK(0, "counted load: %s", error);
        return;
    }
    sim_seq_view_t view;
    sim_seq_view(model, &view);
    CHECK(!sim_seq_pins(model) && view.npins == count, "package size");
    size = sim_seq_state_size(model);
    state = malloc(2 * size);
    unsigned char *v = calloc(count + 2, 3);
    if (!state || !v) exit(1);
    next = state + size;
    sim_seq_initial(model, state);
    CHECK(!sim_seq_step_ex(model, state, next, drive, 0, out, status, error, sizeof(error)),
          "fixed-width step should fail");
    unsigned char *levels = v + count + 2, *bits = levels + count + 2;
    levels[count+1] = bits[count+1] = 0x55;
    CHECK(!sim_seq_step_n(model, state, next, v, SIM_SEQ_ALLOW_UNKNOWN, levels, bits,
                          count, error, sizeof(error)), "missing last slot");
    CHECK(sim_seq_step_n(model, state, next, v, SIM_SEQ_ALLOW_UNKNOWN, levels, bits,
                         count + 1, error, sizeof(error)), "%s", error);
    CHECK(levels[count+1] == 0x55 && bits[count+1] == 0x55, "vector overrun");
    CHECK(sim_seq_ball(model, count) && !sim_seq_ball(model, count + 1), "ball lookup");
    free(v);
}

int main(int argc, char **argv)
{
    fusecraft_init_file_mode();
    if (argc < 4) return 2;
    const char *library = argv[1], *mode = argv[2], *path = argv[3];
    if (!strcmp(mode, "bidirectional") && argc == 4) bidirectional(library, path);
    else if (!strcmp(mode, "counted") && argc == 5) counted(library, path, (unsigned)atoi(argv[4]));
    else if (!strcmp(mode, "registered") && argc == 9)
        registered(library, path, (unsigned)atoi(argv[4]), (unsigned)atoi(argv[5]),
                   (unsigned)atoi(argv[6]), (unsigned)atoi(argv[7]), argv[8]);
    else if (!strcmp(mode, "oscillator") && argc == 6)
        oscillator(library, path, (unsigned)atoi(argv[4]), (unsigned)atoi(argv[5]));
    else if (!strcmp(mode, "combinational") && argc == 4) combinational(library, path);
    else if (!strcmp(mode, "unnamed") && argc == 4) unnamed(library, path);
    else return 2;
    sim_seq_free(model);
    free(state);
    if (failures) fprintf(stderr, "%d failures\n", failures);
    return failures != 0;
}
