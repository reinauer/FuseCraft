/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Step the decoded fuse map of a JEDEC file one transition at a time,
 * with the sequential model csim -f and jedcompare use.
 */
#include "platform.h"
#include "sim_seq.h"
#include "sim_equations.h"
#include "sim_export.h"
#include "sim_pld.h"
#include "locate.h"
#include "cli.h"
#include "runfit.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXIT_MISMATCH 1
#define EXIT_ERROR 2

typedef struct {
    sim_seq_model_t *model;
    sim_seq_view_t pins;
    size_t slots;
    unsigned char *state, *next;
    size_t size;
    /* Inputs: 0, 1 or SIM_SEQ_X. Outputs: SIM_SEQ_RELEASE or a drive. */
    unsigned char *drive, *out, *status, *input, *output;
    unsigned *columns, ncolumns;
    char *values, **words;
    unsigned long transitions, mismatches;
    int stepped, interactive, failed;
    /* the ZE oscillator: the timer count since its reset, the reset as
     * the timer has taken it in at the last oscillator edge */
    sim_seq_oscillator_t osc;
    unsigned long osc_count;
    int osc_reset;
} jedsim_t;

static void usage(FILE *out)
{
    fprintf(out, "Usage: jedsim [-u LIBRARY] [-d DEVICE] [--no-names] [--strict] [-e COMMANDS] FILE.jed\n"
                 "       jedsim [-u LIBRARY] [-d DEVICE] [--no-names] [--strict] --equations [--pld | --json | --format=NAME]\n"
                 "              FILE.jed\n"
                 "       jedsim [-u LIBRARY] [-d DEVICE] [--labels | --pins FILE] [--format=NAME]\n"
                 "              --project DIR [--validate] FILE.jed\n"
                 "       jedsim [-u LIBRARY] [-d DEVICE] --options FILE.jed\n"
                 "Step the fuse map of a JEDEC file with the csim -f device model.\n"
                 "Commands come from -e (separated by ';') or from stdin, one per line:\n"
                 "  set PIN=V ...   drive a pin with 0, 1 or X; leave an input undriven\n"
                 "                  with Z (it reads its pull-up, or X without one); leave\n"
                 "                  an output pin to the device with Z, H or * (csim's\n"
                 "                  test values: a disabled pad floats, keeps the level\n"
                 "                  the array read, or reads as for '*'). PIN is a .pld\n"
                 "                  name, P<n> or a number.\n"
                 "  step | eval     one transition with the current drive levels\n"
                 "  clock [PIN]     a rising and a falling transition of the clock pin\n"
                 "                  (after a settling one if nothing has run yet)\n"
                 "  v CHARS         one character per column (help lists the columns):\n"
                 "                  0 1 X drive, Z leaves an input undriven, C pulse high,\n"
                 "                  K pulse low; H L Z X\n"
                 "                  expect an output level, * expects nothing; output\n"
                 "                  columns leave the pad to the device as csim does\n"
                 "  preload S=V ... set storage S to 0, 1 or X, then settle again\n"
                 "  osc N           a transition, then N cycles of the ispMACH 4000ZE\n"
                 "                  oscillator: it drives OSCOUT and, through the\n"
                 "                  TIMER_DIV divider, TIMEROUT\n"
                 "  state           storage values     show   pins of the last transition\n"
                 "  reset           back to power-up   help   commands and columns\n"
                 "  quit\n"
                 "Inputs start at 0, output pins as '*'. The first transition settles\n"
                 "power-up without a clock edge. Levels are pin levels.\n"
                 "--devices lists decoder models. --formats FILE checks the selected image.\n"
                 "--project DIR writes an editable project for the family of the map:\n"
                 "  ATF150x AS, MAX 7000, ispMACH 4000, GAL and PAL maps become CUPL\n"
                 "  projects (GAL and PAL with test vectors; GAL16V8, GAL20V8, GAL22V10,\n"
                 "  PAL22V10 and the small combinational PALs with --format=verilog or\n"
                 "  vhdl FuseCraft Verilog or VHDL projects), XC9500 maps Xilinx ISE\n"
                 "  projects (VHDL, or Verilog with --format=verilog). MAX 7000 parts\n"
                 "  without a CUPL entry, or with --format=vhdl or verilog, become\n"
                 "  Quartus II 13.0 projects. MAX 5000 and MAX 9000 maps, and MAX 7000\n"
                 "  and classic EPLD maps with --format=ahdl, become MAX+PLUS II AHDL\n"
                 "  projects, ispLSI 1000 maps, and ispMACH 4000 maps with --format=abel,\n"
                 "  ispLEVER Classic ABEL projects, and XC7300 maps XACT 6.0.1 PLUSASM\n"
                 "  projects.\n"
                 "  The directory also receives the original map and validate.py, which\n"
                 "  rebuilds the design and proves it equal to the original. --validate\n"
                 "  runs that check at once.\n"
                 "--options prints the device options of the map (security, user code,\n"
                 "  termination, slew rate, ...), one per line.\n"
                 "--profile=portable enables generic abel, ahdl, plusasm and virtual cupl.\n"
                 "  Without it, abel writes ABEL-HDL for the same device, as palasm PALASM.\n"
                 "--profile=native writes synthesizable XC9500 verilog or vhdl for ISE.\n"
                 "--package CODE qualifies -d PART. HDL uses --profile=portable.\n"
                 "--format selects text, cupl, palasm, abel, json, opal, galette, verilog, vhdl\n"
                 "  or graph-json.\n"
                 "--labels reads NOTE PINS for export. --pins FILE enables labels and overrides names.\n"
                 "-a selects alternate OPAL operators.\n"
                 "--strict requires framed JEDEC, well-formed fields and valid checksums.\n"
                 "--equations prints the logic of the fuse map as CUPL equations, like the\n"
                 "Expanded Product Terms of a .doc file; --pld writes a .pld for the same\n"
                 "device instead, --json a description for programs.\n"
                 "Exit status: 0 success, 1 an expected level differed, 2 error.\n");
}

static void error(jedsim_t *s, const char *format, ...)
{
    va_list args;
    fflush(stdout);
    fputs("jedsim: ", stderr);
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
    s->failed = 1;
}

static const char *pin_name(const jedsim_t *s, unsigned pin, char *buffer, size_t size)
{
    const char *name = sim_seq_pin_name(s->model, pin, NULL);
    if (name) return name;
    snprintf(buffer, size, "P%u", pin);
    return buffer;
}

/* A .pld name, P<n> or a pin number of a pin with a role. */
static unsigned find_pin(const jedsim_t *s, const char *text)
{
    unsigned npins = s->pins.npins;
    for (unsigned p = 1; p <= npins; p++) {
        const char *name = sim_seq_pin_name(s->model, p, NULL);
        if (name && !strcmp(name, text)) return p;
    }
    for (unsigned p = 1; p <= npins; p++) {
        const char *name = sim_seq_pin_name(s->model, p, NULL);
        if (name && !strcasecmp(name, text)) return p;
    }
    if (!strncasecmp(text, "BALL_", 5)) {
        for (unsigned p = 1; p <= npins; p++) {
            const char *ball = sim_seq_ball(s->model, p);
            if (ball && !strcasecmp(ball, text + 5) && s->pins.role[p] != SIM_PIN_NONE)
                return p;
        }
        return 0;
    }
    const char *digits = text;
    if (*digits == 'P' || *digits == 'p') digits++;
    if (*digits >= '1' && *digits <= '9') {
        char *end;
        errno = 0;
        unsigned long pin = strtoul(digits, &end, 10);
        if (!*end && errno != ERANGE && pin <= npins && s->pins.role[pin] != SIM_PIN_NONE)
            return (unsigned)pin;
    }
    return 0;
}

static int level_char(int c)
{
    switch (c) {
    case '0': return 'L';
    case '1': return 'H';
    case 'Z': return 'Z';
    default: return 'X';
    }
}

static char drive_char(int code)
{
    return code == SIM_SEQ_X ? 'X' : code == SIM_SEQ_RELEASE ? 'Z' : (char)('0' + code);
}

static int released(int code)
{
    return code == SIM_SEQ_RELEASE || code == SIM_SEQ_HOLD || code == SIM_SEQ_UNDRIVEN;
}

static void print_line(const jedsim_t *s)
{
    char buffer[16];
    printf("#%lu  in:", s->transitions);
    for (unsigned i = 0; i < s->ncolumns; i++) {
        unsigned p = s->columns[i];
        if (s->input[p] || (s->output[p] && !released(s->drive[p])))
            printf(" %s=%c", pin_name(s, p, buffer, sizeof(buffer)), drive_char(s->drive[p]));
    }
    printf(" | out:");
    for (unsigned i = 0; i < s->ncolumns; i++) {
        unsigned p = s->columns[i];
        if (!s->output[p]) continue;
        printf(" %s=", pin_name(s, p, buffer, sizeof(buffer)));
        if (!s->stepped) {
            putchar('-');
            continue;
        }
        if (s->status[p] & SIM_SEQ_UNSTABLE) putchar('~');
        putchar(level_char(s->out[p]));
        if (s->status[p] & SIM_SEQ_CONFLICT) printf("(conflict)");
    }
    putchar('\n');
}

static int transition(jedsim_t *s)
{
    char message[256];
    unsigned flags = SIM_SEQ_ALLOW_UNKNOWN | SIM_SEQ_DRIVE_OUTPUTS;
    message[0] = '\0';
    if (!sim_seq_step_n(s->model, s->state, s->next, s->drive, flags, s->out,
                         s->status, s->slots, message, sizeof(message))) {
        error(s, "transition %lu: %s", s->transitions + 1, message);
        return 0;
    }
    memcpy(s->state, s->next, s->size);
    s->transitions++;
    s->stepped = 1;
    return 1;
}

static void power_up(jedsim_t *s)
{
    sim_seq_initial(s->model, s->state);
    memset(s->drive, 0, s->slots);
    memset(s->out, 0, s->slots);
    memset(s->status, 0, s->slots);
    for (unsigned i = 0; i < s->pins.noutputs; i++)
        s->drive[s->pins.outputs[i]] = SIM_SEQ_UNDRIVEN;
    s->transitions = 0;
    s->stepped = 0;
    s->osc_count = 0;
    s->osc_reset = 0;
}

static int drive_code(int c, int output)
{
    switch (toupper(c)) {
    case '0': return 0;
    case '1': return 1;
    case 'X': return SIM_SEQ_X;
    case 'Z': return output ? SIM_SEQ_RELEASE : -1;
    case 'H': return output ? SIM_SEQ_HOLD : -1;
    case '*': return output ? SIM_SEQ_UNDRIVEN : -1;
    default: return -1;
    }
}

static int cmd_set(jedsim_t *s, char **argv, int argc)
{
    if (argc < 2) {
        error(s, "set: expected PIN=VALUE");
        return 0;
    }
    for (int i = 1; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        if (!eq || eq == argv[i] || !eq[1] || eq[2]) {
            error(s, "set: expected PIN=VALUE, not '%s'", argv[i]);
            return 0;
        }
        *eq = '\0';
        unsigned p = find_pin(s, argv[i]);
        if (!p) {
            error(s, "set: unknown pin '%s'", argv[i]);
            return 0;
        }
        int output = s->pins.role[p] != SIM_PIN_INPUT;
        /* An input left undriven reads its pull level. */
        int code = output || toupper((unsigned char)eq[1]) != 'Z' ? drive_code(eq[1], output) :
                   SIM_SEQ_RELEASE;
        if (code < 0) {
            error(s, "set: %s takes %s, not '%c'", argv[i], output ? "0, 1, X, Z, H or *" : "0, 1, X or Z", eq[1]);
            return 0;
        }
        s->drive[p] = (unsigned char)code;
    }
    return 1;
}

static unsigned default_clock(jedsim_t *s)
{
    unsigned found = 0, count = 0;
    for (unsigned i = 0; i < s->pins.ninputs; i++) {
        unsigned p = s->pins.inputs[i];
        if (sim_seq_is_clock(s->model, p)) {
            found = p;
            count++;
        }
    }
    if (count == 1) return found;
    error(s, count ? "clock: the device has %u clock pins; name one" :
          "clock: the design has no clock pin; name one", count);
    return 0;
}

static int cmd_clock(jedsim_t *s, char **argv, int argc)
{
    unsigned p;
    if (argc > 2) {
        error(s, "clock: expected at most one pin");
        return 0;
    }
    if (argc == 2) {
        p = find_pin(s, argv[1]);
        if (!p || !s->input[p]) {
            error(s, "clock: '%s' is no used input pin", argv[1]);
            return 0;
        }
    } else if (!(p = default_clock(s))) {
        return 0;
    }
    /* The first transition settles power-up without an edge. */
    s->drive[p] = 0;
    if (!s->stepped && !transition(s)) return 0;
    s->drive[p] = 1;
    if (!transition(s)) return 0;
    s->drive[p] = 0;
    if (!transition(s)) return 0;
    print_line(s);
    return 1;
}

static int osc_high(const jedsim_t *s, unsigned position)
{
    return position && s->out[position] == '1';
}

/* N oscillator cycles with the drive levels kept. The timer counts the
 * rising edges of the oscillator: TIMEROUT goes high after TIMER_DIV/2,
 * low again after TIMER_DIV. TIMERRES holds the count at 0, taken in at
 * an edge, so that the count starts one cycle after it goes low; while
 * DYNOSCDIS is high the oscillator stops and the timer is reset. Without
 * OSCOUT in use, only the edges of TIMEROUT are transitions. */
static int cmd_osc(jedsim_t *s, char **argv, int argc)
{
    const sim_seq_oscillator_t *o = &s->osc;
    char *end;
    if (argc != 2) {
        error(s, "osc: expected the number of oscillator cycles");
        return 0;
    }
    errno = 0;
    unsigned long n = strtoul(argv[1], &end, 10);
    if (errno || end == argv[1] || *end || argv[1][0] == '-') {
        error(s, "osc: '%s' is no number of cycles", argv[1]);
        return 0;
    }
    if (!o->oscout && !o->timerout) {
        error(s, "osc: the design does not use the oscillator");
        return 0;
    }
    /* the outputs that drive the oscillator follow the drive levels first */
    if (!transition(s)) return 0;
    unsigned long half = o->divider / 2;
    while (n) {
        int changed = 0;
        if (osc_high(s, o->disable)) {
            /* stopped: no edges until DYNOSCDIS goes low */
            s->osc_count = 0;
            s->osc_reset = 0;
            if (o->oscout && s->drive[o->oscout]) { s->drive[o->oscout] = 0; changed = 1; }
            if (o->timerout && s->drive[o->timerout]) { s->drive[o->timerout] = 0; changed = 1; }
            if (changed && !transition(s)) return 0;
            break;
        }
        int reset = osc_high(s, o->reset);
        unsigned long cycles = 1;
        if (!o->oscout && !s->osc_reset && !reset) {
            /* to the next edge of TIMEROUT */
            unsigned long next = s->osc_count < half ? half : o->divider;
            cycles = next - s->osc_count;
            if (cycles > n) {
                s->osc_count += n;
                break;
            }
        }
        if (o->oscout) {
            s->drive[o->oscout] = 1;
            changed = 1;
        }
        if (o->divider)
            s->osc_count = s->osc_reset ? 0 : (s->osc_count + cycles) % o->divider;
        /* held in reset, nothing changes any more once TIMEROUT is low */
        int held = !o->oscout && s->osc_reset && reset;
        s->osc_reset = reset;
        if (o->timerout) {
            unsigned char level = s->osc_count >= half;
            changed |= s->drive[o->timerout] != level;
            s->drive[o->timerout] = level;
        }
        if (changed && !transition(s)) return 0;
        if (o->oscout) {
            s->drive[o->oscout] = 0;
            if (!transition(s)) return 0;
        }
        n -= cycles;
        if (held && !changed) break;
    }
    print_line(s);
    return 1;
}

static void print_columns(const jedsim_t *s)
{
    char buffer[16];
    printf("columns:");
    for (unsigned i = 0; i < s->ncolumns; i++) {
        unsigned p = s->columns[i];
        printf(" %s%s", pin_name(s, p, buffer, sizeof(buffer)), s->output[p] ? "(out)" : "");
    }
    if (!s->ncolumns) printf(" (none)");
    putchar('\n');
}

/* One character per column, blanks ignored; expectations are checked
 * after the last transition, like the vectors of csim. */
static int cmd_vector(jedsim_t *s, char **argv, int argc)
{
    char *values = s->values;
    unsigned n = 0;
    for (int i = 1; i < argc; i++) {
        for (const char *c = argv[i]; *c; c++) {
            if (n == s->ncolumns) {
                error(s, "v: more than %u values", s->ncolumns);
                return 0;
            }
            values[n++] = (char)toupper((unsigned char)*c);
        }
    }
    if (n != s->ncolumns) {
        error(s, "v: %u values for %u columns", n, s->ncolumns);
        return 0;
    }
    int pulse = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned p = s->columns[i];
        int c = values[i];
        if (s->input[p]) {
            if (c == 'C') { s->drive[p] = 0; pulse = 1; }
            else if (c == 'K') { s->drive[p] = 1; pulse = 1; }
            else if (c == 'Z') s->drive[p] = SIM_SEQ_RELEASE;
            else if (drive_code(c, 0) >= 0) s->drive[p] = (unsigned char)drive_code(c, 0);
            else goto bad;
        } else if (c == '0' || c == '1') {
            s->drive[p] = (unsigned char)(c - '0');
        } else if (c == 'Z' || c == 'X') {
            s->drive[p] = SIM_SEQ_RELEASE;      /* the pad floats */
        } else if (c == 'H' || c == 'L') {
            s->drive[p] = SIM_SEQ_HOLD;         /* the array keeps its level */
        } else if (c == '*') {
            s->drive[p] = SIM_SEQ_UNDRIVEN;
        } else {
            goto bad;
        }
        continue;
bad:
        error(s, "v: '%c' is no value for column %u (%s)", c, i + 1, s->input[p] ? "input" : "output");
        return 0;
    }
    if (!transition(s)) return 0;
    if (pulse) {
        for (int phase = 0; phase < 2; phase++) {
            for (unsigned i = 0; i < n; i++) {
                unsigned p = s->columns[i];
                if (s->input[p] && (values[i] == 'C' || values[i] == 'K'))
                    s->drive[p] = (unsigned char)((values[i] == 'C') != phase);
            }
            if (!transition(s)) return 0;
        }
    }
    print_line(s);
    for (unsigned i = 0; i < n; i++) {
        unsigned p = s->columns[i];
        char buffer[16];
        if (!s->output[p] || !strchr("HLZX", values[i])) continue;
        if (level_char(s->out[p]) == values[i]) continue;
        printf("    user expected (%c) for %s\n", values[i], pin_name(s, p, buffer, sizeof(buffer)));
        s->mismatches++;
    }
    return 1;
}

static int storage_index(const jedsim_t *s, const char *name)
{
    char storage[32];
    unsigned char powerup;
    for (unsigned i = 0; i < sim_seq_storage_count(s->model); i++)
        if (sim_seq_storage(s->model, i, storage, sizeof(storage), &powerup) &&
            !strcasecmp(storage, name)) return (int)i;
    return -1;
}

static int cmd_preload(jedsim_t *s, char **argv, int argc)
{
    if (argc < 2) {
        error(s, "preload: expected STORAGE=VALUE");
        return 0;
    }
    /* Check everything before changing anything. */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 1; i < argc; i++) {
            char name[64];
            const char *eq = strchr(argv[i], '=');
            size_t len = eq ? (size_t)(eq - argv[i]) : 0;
            if (!eq || !len || len >= sizeof(name) || !eq[1] || eq[2] || drive_code(eq[1], 0) < 0) {
                error(s, "preload: expected STORAGE=0, 1 or X, not '%s'", argv[i]);
                return 0;
            }
            memcpy(name, argv[i], len);
            name[len] = '\0';
            int index = storage_index(s, name);
            if (index < 0) {
                error(s, "preload: unknown storage '%s'; 'state' lists them", name);
                return 0;
            }
            if (pass && !sim_seq_set_storage(s->model, s->state, (unsigned)index, drive_code(eq[1], 0))) {
                error(s, "preload: cannot set %s", name);
                return 0;
            }
        }
    }
    if (!transition(s)) return 0;
    print_line(s);
    return 1;
}

static void cmd_state(const jedsim_t *s)
{
    unsigned count = sim_seq_storage_count(s->model);
    printf("state:");
    for (unsigned i = 0; i < count; i++) {
        char name[32];
        unsigned char powerup;
        if (!sim_seq_storage(s->model, i, name, sizeof(name), &powerup)) continue;
        printf(" %s=%c", name, sim_seq_storage_value(s->model, s->state, i));
    }
    if (!count) printf(" (no storage)");
    putchar('\n');
}

static void cmd_help(const jedsim_t *s)
{
    printf("commands: set PIN=V ..., step (eval), clock [PIN], v CHARS, preload S=V ...,\n"
           "          %sstate, show, reset, help, quit\n", s->osc.oscout || s->osc.timerout ? "osc N, " : "");
    if (s->osc.oscout || s->osc.timerout)
        printf("oscillator: TIMER_DIV %lu\n", s->osc.divider);
    print_columns(s);
}

/* Run one command; return 0 to stop reading. */
static int command(jedsim_t *s, char *line)
{
    char **argv = s->words;
    int argc = 0;
    char *hash = strchr(line, '#');
    if (hash) *hash = '\0';
    for (char *word = strtok(line, " \t\r\n"); word; word = strtok(NULL, " \t\r\n")) {
        if ((size_t)argc == s->slots + 2) {
            error(s, "too many words");
            return s->interactive;
        }
        argv[argc++] = word;
    }
    if (!argc) return 1;
    int ok = 1;
    const char *name = argv[0];
    if (!strcmp(name, "set")) ok = cmd_set(s, argv, argc);
    else if (!strcmp(name, "step") || !strcmp(name, "eval")) {
        if (argc != 1) { error(s, "%s takes no arguments", name); ok = 0; }
        else if ((ok = transition(s))) print_line(s);
    } else if (!strcmp(name, "clock")) ok = cmd_clock(s, argv, argc);
    else if (!strcmp(name, "v")) ok = cmd_vector(s, argv, argc);
    else if (!strcmp(name, "preload")) ok = cmd_preload(s, argv, argc);
    else if (!strcmp(name, "osc")) ok = cmd_osc(s, argv, argc);
    else if (!strcmp(name, "state")) cmd_state(s);
    else if (!strcmp(name, "show")) print_line(s);
    else if (!strcmp(name, "reset")) power_up(s);
    else if (!strcmp(name, "help")) cmd_help(s);
    else if (!strcmp(name, "quit") || !strcmp(name, "exit")) return 0;
    else {
        error(s, "unknown command '%s'; try help", name);
        ok = 0;
    }
    return ok || s->interactive;
}

/* Commands separated by ';' within a line. */
static int commands(jedsim_t *s, char *text)
{
    for (;;) {
        char *semicolon = strchr(text, ';');
        if (semicolon) *semicolon = '\0';
        if (!command(s, text)) return 0;
        if (!semicolon) return 1;
        text = semicolon + 1;
    }
}

static int stdin_is_terminal(void)
{
#ifdef _WIN32
    return _isatty(_fileno(stdin));
#else
    return isatty(fileno(stdin));
#endif
}

static int compare_pins(const void *a, const void *b)
{
    unsigned x = *(const unsigned *)a, y = *(const unsigned *)b;
    return (x > y) - (x < y);
}

static int source(FILE *out, const char *path, const char *library, const char *device,
                  unsigned flags, const char *target, const char *pins, int alternate,
                  int custom, int probe, char *message, size_t size)
{
    if (strcmp(target, "opal") && strcmp(target, "galette") && strcmp(target, "galasm"))
        return sim_export(out, path, library, device, flags, target, pins, message, size);
    if (custom && !strcmp(target, "opal"))
        return sim_export(out, path, library, device, flags, alternate ? "opal-alt" : "opal",
                          pins, message, size);
    if (custom) {
        snprintf(message, size, "%s requires the built-in PAL/GAL models", target);
        return 0;
    }
    FILE *diagnostic = probe ? tmpfile() : stderr;
    if (!diagnostic) {
        snprintf(message, size, "cannot create diagnostic spool");
        return 0;
    }
    int ok = sim_pld_write(out, diagnostic, path, device, target, pins,
                           !!(flags & SIM_LOAD_STRICT), alternate, !!(flags & SIM_LOAD_PLD_NAMES));
    if (ok < 0) {
        if (probe) fclose(diagnostic);
        return sim_export(out, path, library, device, flags, alternate ? "opal-alt" : "opal",
                          pins, message, size);
    }
    snprintf(message, size, "%s conversion failed", target);
    if (probe) {
        /* The first diagnostic that is not a warning gives the reason. */
        char line[256];
        rewind(diagnostic);
        while (fgets(line, (int)sizeof(line), diagnostic)) {
            line[strcspn(line, "\r\n")] = 0;
            if (*line && strncmp(line, "Warning", 7)) {
                snprintf(message, size, "%s", line);
                break;
            }
        }
        fclose(diagnostic);
    }
    return ok;
}

static int export_design(const char *path, const char *library, const char *device,
                         unsigned flags, const char *target, const char *pins,
                         int alternate, int custom, int list)
{
    static const char *const formats[] = {
        "text", "json", "cupl", "palasm", "abel-native", "graph-json", "verilog", "vhdl", "opal", "galette",
        "abel", "ahdl", "plusasm", "virtual",
        "verilog-native", "vhdl-native"
    };
    int any = 0;
    for (size_t i = 0; i < (list ? sizeof(formats)/sizeof(*formats) : 1); i++) {
        if (list) target = formats[i];
        char message[256];
        FILE *spool = tmpfile();
        if (!spool) {
            fprintf(stderr, "jedsim: cannot create output spool\n");
            return EXIT_ERROR;
        }
        int ok = source(spool, path, library, device, flags, target, pins, alternate,
                        custom, list, message, sizeof(message));
        if (ok && (fflush(spool) || ferror(spool) || fseek(spool, 0, SEEK_SET))) {
            snprintf(message, sizeof(message), "cannot read back source");
            ok = 0;
        }
        if (list) {
            const char *label = !strcmp(target, "virtual") ? "cupl --profile=portable" :
                                !strcmp(target, "abel-native") ? "abel" :
                                !strcmp(target, "abel") ? "abel --profile=portable" :
                                !strcmp(target, "plusasm") ? "plusasm --profile=portable" :
                                !strcmp(target, "ahdl") ? "ahdl --profile=portable" :
                                !strcmp(target, "verilog-native") ? "verilog --profile=native" :
                                !strcmp(target, "vhdl-native") ? "vhdl --profile=native" : target;
            printf("%s\t%s%s\n", label, ok ? "yes" : "no\t", ok ? "" : message);
        } else if (ok) {
            char buf[8192];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), spool))) {
                if (fwrite(buf, 1, n, stdout) != n) { ok = 0; break; }
            }
            if (ferror(spool)) ok = 0;
        } else {
            fprintf(stderr, "jedsim: %s: %s\n", path, message);
        }
        fclose(spool);
        any |= ok;
    }
    return any && !fflush(stdout) && !ferror(stdout) ? 0 : EXIT_ERROR;
}

/* Run validate.py of a new project; the exit status of jedsim. */
static int run_validation(const char *project, const char *tools)
{
    char script[PATH_MAX];
    if (snprintf(script, sizeof(script), "%s/validate.py", project) >= (int)sizeof(script)) {
        fprintf(stderr, "jedsim: project path too long\n");
        return EXIT_ERROR;
    }
    char *args[] = {(char *)"python3", script, (char *)"--tools", (char *)tools, NULL};
    if (!*tools) args[2] = NULL;
    static const char *const python[] = {"python3", "python", "py", NULL};
    fflush(stdout);
    int status = runfit_spawn(python, args, NULL);
    if (status == 0 || status == 1) return status;
    if (status < 0 || status > 3) {
        fprintf(stderr, "jedsim: validation not run: no Python 3 found; run python3 %s\n", script);
    }
    return EXIT_ERROR;
}

/* The absolute path of an existing file, with forward slashes: validate.py
 * runs its steps in the project directory, so a library named relative to
 * the directory jedsim ran in would not be found there. */
static void absolute_path(const char *path, char *out, size_t size)
{
    char full[PATH_MAX];
#ifdef _WIN32
    if (_fullpath(full, path, sizeof(full))) {
#else
    if (realpath(path, full)) {
#endif
        fusecraft_normalize_slashes(full, out, size);
    } else {
        snprintf(out, size, "%s", path);
    }
}

/* --project: the target follows from the family of the map. target is
 * the --format or --pld choice, NULL for none. */
static int write_project(const char *project, const char *path, const char *library,
                         const char *explicit_library, const char *device, unsigned flags,
                         const char *pins, const char *target, const char *profile, int validate)
{
    char message[512], tools[PATH_MAX] = "", absolute[PATH_MAX];
    sim_options_t found;
    if (profile && !strcmp(profile, "portable")) {
        fprintf(stderr, "jedsim: a project uses the native profile\n");
        return EXIT_ERROR;
    }
    if (!sim_load_options(path, library, device, flags, &found, message, sizeof(message))) {
        fprintf(stderr, "jedsim: %s: %s\n", path, message);
        return EXIT_ERROR;
    }
    char family[sizeof(found.family)], decoded[sizeof(found.device)];
    snprintf(family, sizeof(family), "%s", found.family);
    snprintf(decoded, sizeof(decoded), "%s", found.device);
    sim_options_free(&found);
    if (!fusecraft_get_exe_dir(tools, sizeof(tools))) tools[0] = '\0';
    if (explicit_library) {
        absolute_path(explicit_library, absolute, sizeof(absolute));
        explicit_library = absolute;
    }
    sim_project_env_t env = {*tools ? tools : NULL, explicit_library};
    int vhdl = !target || !strcmp(target, "vhdl") || !strcmp(target, "vhdl-native");
    int verilog = target && (!strcmp(target, "verilog") || !strcmp(target, "verilog-native"));
    int ok;
    /* MAX 7000: a Quartus II project for --format=vhdl or verilog, and
     * for the parts without a CUPL entry, which max7fit cannot fit. */
    int quartus = !strcmp(family, "max7000") &&
                  (target ? vhdl || verilog : !sim_library_entry(library, decoded));
    /* MAX 5000 and MAX 9000: MAX+PLUS II, which fits MAX 7000 and the
     * classic EPLDs too when asked for AHDL. */
    int ahdl = target && !strcmp(target, "ahdl");
    int classic = !strcmp(decoded, "ep600") || !strcmp(decoded, "ep600lcc") || !strcmp(decoded, "ep900") ||
                  !strcmp(decoded, "ep900lcc") || !strcmp(decoded, "ep1800") || !strcmp(decoded, "ep1810pga");
    int maxplus = !strncmp(decoded, "epm5", 4) || !strncmp(decoded, "epm9", 4) ||
                  (ahdl && (classic || !strcmp(family, "max7000")));
    if (ahdl && !maxplus) {
        fprintf(stderr, "jedsim: %s: an AHDL project is a MAX+PLUS II project for MAX 5000, MAX 7000, "
                        "MAX 9000 and classic EPLD maps\n", path);
        return EXIT_ERROR;
    }
    if (maxplus) {
        if (target && strcmp(target, "ahdl")) {
            fprintf(stderr, "jedsim: %s: a %s project is a MAX+PLUS II project; omit --format or use "
                            "--format=ahdl\n", path, decoded);
            return EXIT_ERROR;
        }
        ok = sim_maxplus_project(project, path, library, device, flags, pins, &env, message, sizeof(message));
    } else if (quartus) {
        ok = sim_quartus_project(project, path, library, device, flags, pins, !verilog, &env,
                                 message, sizeof(message));
    } else if (!strcmp(family, "ispmach4000") && target && !strcmp(target, "abel-native")) {
        ok = sim_isplever4k_project(project, path, library, device, flags, pins, &env, message, sizeof(message));
    } else if (!strcmp(family, "atf150x") || !strcmp(family, "max7000") || !strcmp(family, "ispmach4000")) {
        if (target && strcmp(target, "cupl") && family[0] == 'm') {
            fprintf(stderr, "jedsim: %s: a MAX 7000 project is a CUPL project, or a Quartus II project "
                            "with --format=vhdl or --format=verilog\n", path);
            return EXIT_ERROR;
        }
        if (target && strcmp(target, "cupl")) {
            if (family[0] == 'a')
                fprintf(stderr, "jedsim: %s: an ATF150x project is a CUPL project; omit --format\n", path);
            else
                fprintf(stderr, "jedsim: %s: an ispMACH 4000 project is a CUPL project, or an ispLEVER "
                                "Classic ABEL project with --format=abel\n", path);
            return EXIT_ERROR;
        }
        ok = sim_cupl_project(project, path, library, device, flags, pins, &env, message, sizeof(message));
    } else if (!strcmp(family, "xc9500") || !strcmp(family, "xc9500xl")) {
        if (!vhdl && !verilog) {
            fprintf(stderr, "jedsim: %s: an XC9500 project is a Xilinx ISE project; "
                            "use --format=vhdl or --format=verilog\n", path);
            return EXIT_ERROR;
        }
        ok = sim_ise_project(project, path, library, device, flags, pins, vhdl, &env,
                             message, sizeof(message));
    } else if (!strcmp(family, "isplsi")) {
        if (target && strcmp(target, "abel-native")) {
            fprintf(stderr, "jedsim: %s: an ispLSI project is an ispLEVER Classic ABEL project; omit --format "
                            "or use --format=abel\n", path);
            return EXIT_ERROR;
        }
        ok = sim_isplever_project(project, path, library, device, flags, pins, &env, message, sizeof(message));
    } else if (!strncmp(decoded, "xc73", 4) || !strncmp(decoded, "xc7236a", 7)) {
        if (target) {
            fprintf(stderr, "jedsim: %s: an XC7300 project is an XACT 6.0.1 PLUSASM project; omit --format\n",
                    path);
            return EXIT_ERROR;
        }
        ok = sim_xepld_project(project, path, library, device, flags, pins, &env, message, sizeof(message));
    } else if (!strcmp(family, "atf150x-be")) {
        fprintf(stderr, "jedsim: %s: ATF150x BE projects need a BE fitter profile\n", path);
        return EXIT_ERROR;
    } else if (target && (vhdl || verilog) && sim_hdl_model(decoded)) {
        /* A GAL or PAL that cupl --top maps: a FuseCraft Verilog or VHDL
         * project. */
        ok = sim_hdl_project(project, path, library, device, flags, pins, vhdl, &env, message, sizeof(message));
    } else {
        /* A GAL, PAL or other PLD: a CUPL project if its map exports as
         * native CUPL. */
        FILE *spool = tmpfile();
        char why[256] = "";
        int native = spool && sim_export(spool, path, library, device, flags, "cupl", pins, why, sizeof(why));
        if (spool) fclose(spool);
        /* A classic EPLD that cupl cannot fit: MAX+PLUS II. */
        if (classic && !native && !target) {
            ok = sim_maxplus_project(project, path, library, device, flags, pins, &env, message, sizeof(message));
            if (!ok) {
                fprintf(stderr, "jedsim: %s: %s\n", path, message);
                return EXIT_ERROR;
            }
            return validate ? run_validation(project, tools) : 0;
        }
        if (!native || (target && strcmp(target, "cupl"))) {
            if (native && (vhdl || verilog))
                fprintf(stderr, "jedsim: %s: %s has no FuseCraft Verilog or VHDL mapping (cupl --top maps "
                                "GAL16V8, GAL20V8, GAL22V10, PAL22V10 and the small combinational PALs, "
                                "PAL10L8 to PAL20P2); omit --format for a CUPL project\n", path, decoded);
            else if (native)
                fprintf(stderr, "jedsim: %s: a %s project is a CUPL project, or for a GAL or PAL that "
                                "cupl --top maps a Verilog or VHDL project; omit --format or use "
                                "--format=verilog or --format=vhdl\n", path, decoded);
            else
                fprintf(stderr, "jedsim: %s: no project target for %s%s%s; export HDL with "
                                "--equations --format=vhdl --profile=portable\n", path,
                        *decoded ? decoded : "this map", *why ? ": " : "", why);
            return EXIT_ERROR;
        }
        ok = sim_cupl_project(project, path, library, device, flags, pins, &env, message, sizeof(message));
    }
    if (!ok) {
        fprintf(stderr, "jedsim: %s: %s\n", path, message);
        return EXIT_ERROR;
    }
    return validate ? run_validation(project, tools) : 0;
}

int main(int argc, char **argv)
{
    fusecraft_init_file_mode();
    sim_set_builtin_reader(sim_builtin_device);
    sim_set_builtin_package(sim_builtin_package);
    const char *path = NULL, *device = "", *lib_arg = NULL;
    char library[PATH_MAX], device_name[28], message[256];
    char *script = NULL;
    size_t script_len = 0;
    const char *target = NULL, *pins = NULL;
    int alternate = 0, list = 0, validate = 0, show_options = 0;
    const char *package = NULL, *profile = NULL, *project = NULL;
    if (argc == 2 && !strcmp(argv[1], "--devices")) {
        sim_export_devices(stdout);
        return fflush(stdout) || ferror(stdout) ? EXIT_ERROR : 0;
    }
    unsigned flags = SIM_LOAD_PLD_NAMES;
    int options = 1, result = EXIT_ERROR, equations = 0;
    jedsim_t sim;

    memset(&sim, 0, sizeof(sim));
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (options && !strcmp(arg, "--")) {
            options = 0;
        } else if (options && !strcmp(arg, "--help")) {
            usage(stdout);
            return 0;
        } else if (options && (!strcmp(arg, "--version") || !strcmp(arg, "-V"))) {
            cli_print_version("jedsim");
            return 0;
        } else if (options && !strcmp(arg, "-u") && i + 1 < argc && !lib_arg) {
            lib_arg = argv[++i];
        } else if (options && !strcmp(arg, "-d") && i + 1 < argc && !*device) {
            device = argv[++i];
        } else if (options && !strcmp(arg, "--no-names")) {
            flags &= ~(unsigned)SIM_LOAD_PLD_NAMES;
        } else if (options && !strcmp(arg, "--strict")) {
            flags |= SIM_LOAD_STRICT;
        } else if (options && !strcmp(arg, "--formats")) {
            list = 1;
        } else if (options && !strcmp(arg, "--project") && !project && i+1 < argc) {
            project = argv[++i];
        } else if (options && !strcmp(arg, "--validate")) {
            validate = 1;
        } else if (options && !strcmp(arg, "--options")) {
            show_options = 1;
        } else if (options && !strcmp(arg, "--package") && !package && i+1 < argc) {
            package = argv[++i];
        } else if (options && !strncmp(arg, "--profile=", 10) && !profile) {
            profile = arg + 10;
        } else if (options && !strcmp(arg, "--equations")) {
            equations = 1;
        } else if (options && !strcmp(arg, "--pins") && !pins && i+1 < argc) {
            pins = argv[++i];
            flags |= SIM_EXPORT_LABELS;
        } else if (options && !strcmp(arg, "--labels")) {
            flags |= SIM_EXPORT_LABELS;
        } else if (options && !strcmp(arg, "-a")) {
            alternate = 1;
        } else if (options && !target && !strcmp(arg, "--pld")) {
            target = "cupl";
        } else if (options && !target && !strcmp(arg, "--json")) {
            target = "json";
        } else if (options && !target && !strncmp(arg, "--format=", 9)) {
            target = arg + 9;
        } else if (options && !target && !strcmp(arg, "--format") && i+1 < argc) {
            target = argv[++i];
        } else if (options && !strcmp(arg, "-e") && i + 1 < argc) {
            size_t len = strlen(argv[++i]);
            char *grown = realloc(script, script_len + len + 2);
            if (!grown) {
                fprintf(stderr, "jedsim: out of memory\n");
                free(script);
                return EXIT_ERROR;
            }
            script = grown;
            memcpy(script + script_len, argv[i], len);
            script_len += len;
            script[script_len++] = ';';
            script[script_len] = '\0';
        } else if ((options && arg[0] == '-') || path) {
            goto bad_usage;
        } else {
            path = arg;
        }
    }
    /* A project is an export: --equations is implied. */
    if (project) equations = 1;
    int chosen = target != NULL;
    if (!path || strlen(device) >= sizeof(device_name) || (equations && script) ||
        (validate && !project) ||
        (show_options && (equations || list || script || target || profile || alternate)) ||
        (list && (equations || target || script || alternate || profile)) ||
        (!equations && (target || profile || (pins && !list) || alternate)) ||
        ((flags & SIM_EXPORT_LABELS) && (!(flags & SIM_LOAD_PLD_NAMES) || (!equations && !list))) ||
        (alternate && (!target || strcmp(target, "opal")))) goto bad_usage;
    if (!target) target = "text";
    for (size_t i = 0; i <= strlen(device); i++)
        device_name[i] = (char)tolower((unsigned char)device[i]);
    if (package) {
        size_t n = strlen(device_name);
        if (!n || !*package || n + strlen(package) >= sizeof(device_name)) goto bad_usage;
        for (size_t i = 0; i <= strlen(package); i++)
            device_name[n+i] = (char)tolower((unsigned char)package[i]);
    }
    /* abel without a profile is the same-device source of abel.c */
    if (!strcmp(target, "abel-native")) goto bad_usage;
    if (!strcmp(target, "abel") && !profile) target = "abel-native";
    int portable_only = !strcmp(target, "plusasm") || !strcmp(target, "abel") || !strcmp(target, "ahdl");
    /* A project writes the source its vendor tool compiles. */
    if (portable_only && !profile && !(project && !strcmp(target, "ahdl"))) {
        fprintf(stderr, "jedsim: no native %s profile, use --profile=portable\n", target);
        return EXIT_ERROR;
    }
    if (!strcmp(target, "virtual") || !strcmp(target, "opal-alt")) goto bad_usage;
    if (profile) {
        int hdl = !strcmp(target, "verilog") || !strcmp(target, "vhdl");
        if (!strcmp(target, "cupl") && !strcmp(profile, "portable")) target = "virtual";
        else if (hdl && !strcmp(profile, "native"))
            target = !strcmp(target, "vhdl") ? "vhdl-native" : "verilog-native";
        else if (!((hdl || portable_only) && !strcmp(profile, "portable")) &&
            !( !strcmp(target, "cupl") && !strcmp(profile, "native"))) {
            fprintf(stderr, "jedsim: unsupported %s profile for %s\n", profile, target);
            free(script);
            return EXIT_ERROR;
        }
    }
    if (lib_arg) {
        if (strlen(lib_arg) >= sizeof(library)) goto bad_usage;
        if (!fusecraft_resolve_explicit_dl(lib_arg, library, sizeof(library)) || !fusecraft_is_reg_file(library)) {
            fprintf(stderr, "jedsim: cannot locate library %s\n", lib_arg);
            free(script);
            return EXIT_ERROR;
        }
    } else if (!fusecraft_find_default_dl(library, sizeof(library)) || !fusecraft_is_reg_file(library)) {
        library[0] = 0;
    }
    if (show_options) {
        sim_options_t found;
        if (!sim_load_options(path, library, device_name, flags, &found, message, sizeof(message))) {
            fprintf(stderr, "jedsim: %s: %s\n", path, message);
            return EXIT_ERROR;
        }
        int ok = sim_print_options(stdout, &found);
        sim_options_free(&found);
        return ok && !fflush(stdout) ? 0 : EXIT_ERROR;
    }
    if (project) {
        free(script);
        return write_project(project, path, library, lib_arg ? library : NULL, device_name, flags,
                             pins, chosen ? target : NULL, profile, validate);
    }
    if (equations || list)
        return export_design(path, library, device_name, flags, target, pins,
                             alternate, lib_arg != NULL, list);
    if (!sim_jed_seq_load_n(path, library, device_name, flags,
                             &sim.model, message, sizeof(message))) {
        fprintf(stderr, "jedsim: %s: %s\n", path, message);
        free(script);
        return EXIT_ERROR;
    }
    sim_seq_view(sim.model, &sim.pins);
    sim_seq_oscillator(sim.model, &sim.osc);
    sim.slots = (size_t)sim.pins.npins + 1;
    sim.columns = calloc(sim.slots, sizeof(*sim.columns));
    sim.words = calloc(sim.slots + 2, sizeof(*sim.words));
    sim.drive = calloc(sim.slots, 6);
    sim.size = sim_seq_state_size(sim.model);
    sim.state = malloc(2 * sim.size);
    if (!sim.state || !sim.columns || !sim.words || !sim.drive) {
        fprintf(stderr, "jedsim: out of memory\n");
        goto done;
    }
    sim.next = sim.state + sim.size;
    sim.out = sim.drive + sim.slots;
    sim.status = sim.out + sim.slots;
    sim.input = sim.status + sim.slots;
    sim.output = sim.input + sim.slots;
    sim.values = (char *)(sim.output + sim.slots);
    for (unsigned i = 0; i < sim.pins.ninputs; i++) {
        sim.input[sim.pins.inputs[i]] = 1;
        sim.columns[sim.ncolumns++] = sim.pins.inputs[i];
    }
    for (unsigned i = 0; i < sim.pins.noutputs; i++) {
        sim.output[sim.pins.outputs[i]] = 1;
        sim.columns[sim.ncolumns++] = sim.pins.outputs[i];
    }
    qsort(sim.columns, sim.ncolumns, sizeof(sim.columns[0]), compare_pins);
    power_up(&sim);
    sim.interactive = !script && stdin_is_terminal();
    if (sim.interactive) {
        printf("%s: %s, %u inputs, %u outputs, %u storage elements\n", path, sim.pins.device,
               sim.pins.ninputs, sim.pins.noutputs, sim_seq_storage_count(sim.model));
        cmd_help(&sim);
    }
    if (script) {
        commands(&sim, script);
    } else {
        char line[4096];
        for (;;) {
            if (sim.interactive) {
                printf("> ");
                fflush(stdout);
            }
            if (!fgets(line, sizeof(line), stdin)) break;
            if (!strchr(line, '\n') && !feof(stdin)) {
                int c;
                error(&sim, "line too long");
                while ((c = getchar()) != EOF && c != '\n') {}
                if (!sim.interactive) break;
                continue;
            }
            if (!commands(&sim, line)) break;
        }
        if (sim.interactive) putchar('\n');
    }
    if (sim.mismatches)
        printf("%lu expected level%s differed\n", sim.mismatches, sim.mismatches == 1 ? "" : "s");
    result = sim.failed ? EXIT_ERROR : sim.mismatches ? EXIT_MISMATCH : 0;
done:
    free(sim.columns);
    free(sim.words);
    free(sim.drive);
    free(sim.state);
    free(script);
    sim_seq_free(sim.model);
    if (fflush(stdout) == EOF) result = EXIT_ERROR;
    return result;
bad_usage:
    usage(stderr);
    free(script);
    return EXIT_ERROR;
}
