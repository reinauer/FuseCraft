/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Compare physical pin behavior using exhaustive csim models.
 */
#include "platform.h"
#include "sim_truth.h"
#include "locate.h"
#include "cli.h"
#include "jedcompare_seq.h"
#include "jedequiv.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static void usage(FILE *out)
{
    fprintf(out, "Usage: jedcompare [-u LIBRARY] [-d DEVICE] [--max-inputs N] [--wide] [-i PINS]\n"
                 "                  [--sequential [--max-states N] [--max-transitions N]\n"
                 "                   [--preload-left MAP] [--preload-right MAP] [--match-unknown]]\n"
                 "                  [--sample N [--sample-length L] [--seed S] [--sample-start K]]\n"
                 "                  LEFT RIGHT\n"
                 "       jedcompare [-u LIBRARY] [-d DEVICE] [-i PINS] --registers LEFT RIGHT\n"
                 "       jedcompare [-u LIBRARY] [-d DEVICE] --list-state FILE\n"
                 "Prove physical pin equivalence of two JEDEC files.\n"
                 "Uses the same JEDEC device decoders and simulation model as csim -f.\n"
                 "The default checks every combinational binary input and output enable (0/1/Z).\n"
                 "Maps that only the sequential reader decodes (POF files, and devices such as\n"
                 "MAX 7000, ispLSI or XC7300) are read as --sequential reads them and proven by\n"
                 "input cubes, as --wide does, whatever the number of inputs.\n"
                 "--sequential explores all reachable paired states from configured power-up.\n"
                 "Sequential mode includes physical output feedback and prints shortest input traces.\n"
                 "--registers proves equivalence from power-up for any number of inputs by\n"
                 "matching the registers of the two maps; inconclusive if they do not match.\n"
                 "--list-state lists raw storage names and configured power-up values.\n"
                 "--preload-left/right MAP sets initial storage, e.g. 'MC1=s,MC2=!s,MC3=1'.\n"
                 "Named seed bits are shared across both designs and exhaustively enumerated.\n"
                 "Unassigned storage retains power-up; unknown levels are inconclusive.\n"
                 "--match-unknown lets an output that is unknown in both maps at the same step\n"
                 "agree, as where a register's clear and preset are active together (both maps\n"
                 "then have the same three-valued behaviour); unknown in one map only, or\n"
                 "unsettled, stays inconclusive.\n"
                 "-i/--ignore-pins PINS does not compare these outputs, e.g. '14,P15'; they may\n"
                 "be unknown. An ignored pin that either map reads is still driven as an input.\n"
                 "--max-inputs limits the combined used inputs (default 16; maximum 20).\n"
                 "--wide proves maps beyond that limit too, stepping cubes of inputs at X\n"
                 "and splitting a cube only where its result has an unknown level; not with\n"
                 "--registers, --list-state or --match-unknown.\n"
                 "--max-states bounds reachable state pairs (default 10000; maximum 1000000).\n"
                 "--max-transitions bounds paired steps (default 1000000; maximum 1000000000).\n"
                 "State exploration buffers are limited to 512 MiB. Reaching a limit is inconclusive.\n"
                 "--sample N instead runs N random input sequences when a limit stops the proof,\n"
                 "--sample-length steps each (default 64), from --seed (default 1). Sequence K\n"
                 "replays alone with --sample 1 --sample-start K. Sampling is not a proof.\n"
                 "Exit status: 0 equivalent, 1 different, 2 inconclusive or error,\n"
                 "3 no difference found by sampling (not a proof).\n");
}

/* Pin numbers, optionally written P<n>, separated by commas. */
static int parse_pins(const char *text, jed_ignore_t *ignore)
{
    if (!*text) return 0;
    while (*text) {
        char *end;
        if (*text == 'P' || *text == 'p') text++;
        if (*text < '0' || *text > '9') return 0;
        errno = 0;
        unsigned long pin = strtoul(text, &end, 10);
        if (errno == ERANGE || !pin || pin > UINT16_MAX || (*end && *end != ',')) return 0;
        if (!jed_ignored(ignore, (unsigned)pin)) ignore->count++;
        if (pin > ignore->highest) ignore->highest = (unsigned)pin;
        ignore->bitmap[pin / 8] |= (unsigned char)(1u << (pin % 8));
        text = end;
        if (*text == ',' && !*++text) return 0;
    }
    return 1;
}

static int parse_limit(const char *text, uint64_t minimum, uint64_t maximum, uint64_t *result)
{
    char *end;
    if (*text < '0' || *text > '9') return 0;
    errno = 0;
    unsigned long long value = strtoull(text, &end, 10);
    if (errno == ERANGE || *end || value < minimum || value > maximum) return 0;
    *result = (uint64_t)value;
    return 1;
}

static uint32_t project(uint32_t row, const unsigned *pins, unsigned count, const sim_truth_t *table)
{
    uint32_t index = 0;
    for (unsigned i = 0; i < table->ninputs; i++) {
        for (unsigned j = 0; j < count; j++) {
            if (pins[j] == table->inputs[i] && (row & (UINT32_C(1) << j)))
                index |= UINT32_C(1) << i;
        }
    }
    return index;
}

/* Return the exit status, or -1 if sampling should replace the
 * exhaustive check. */
static int compare(const sim_truth_t *a, const sim_truth_t *b, unsigned max_inputs,
                   const jed_ignore_t *ignore, int sampling, int wide)
{
    unsigned pins[SIM_TRUTH_PINS], count = 0;
    unsigned outputs[SIM_TRUTH_PINS][2], noutputs = 0;
    unsigned char used[SIM_TRUTH_PINS] = {0};
    int result = jedcompare_interface(a, b, ignore, 0);
    if (result) return result;
    /* Matching roles give both tables the remaining outputs. */
    for (unsigned o = 0; o < a->noutputs; o++) {
        if (jed_ignored(ignore, a->outputs[o])) continue;
        for (unsigned j = 0; j < b->noutputs; j++) {
            if (b->outputs[j] != a->outputs[o]) continue;
            outputs[noutputs][0] = o;
            outputs[noutputs++][1] = j;
        }
    }
    jedcompare_print_ignored(noutputs, ignore);
    for (unsigned i = 0; i < a->ninputs; i++) used[a->inputs[i]] = 1;
    for (unsigned i = 0; i < b->ninputs; i++) used[b->inputs[i]] = 1;
    for (unsigned p = 1; p <= a->npins; p++) {
        if (used[p]) pins[count++] = p;
    }
    if (count > max_inputs) {
        if (wide) return -1;
        fprintf(stderr, "jedcompare: %s: %u combined inputs exceed the limit of %u\n",
                sampling ? "exhaustive check incomplete" : "inconclusive", count, max_inputs);
        return sampling ? -1 : 2;
    }
    for (uint32_t row = 0; row < (UINT32_C(1) << count); row++) {
        uint32_t ai = project(row, pins, count, a), bi = project(row, pins, count, b);
        for (unsigned o = 0; o < noutputs; o++) {
            int av = a->values[(size_t)ai * a->noutputs + outputs[o][0]];
            int bv = b->values[(size_t)bi * b->noutputs + outputs[o][1]];
            if (av != bv) {
                printf("Not equivalent: P%u is %c versus %c\nInputs:", a->outputs[outputs[o][0]], av, bv);
                for (unsigned j = 0; j < count; j++)
                    printf(" P%u=%u", pins[j], (unsigned)((row >> j) & 1));
                if (!count) printf(" (none)");
                putchar('\n');
                return 1;
            }
        }
    }
    printf("Equivalent: %u combinations, %u outputs (including high impedance)\n",
           UINT32_C(1) << count, noutputs);
    return 0;
}

/* With ignored pins the tables may hold unknown levels: only there. */
static int unknown_output(const char *path, const sim_truth_t *table, const jed_ignore_t *ignore)
{
    for (uint32_t row = 0; row < table->nrows; row++) {
        for (unsigned o = 0; o < table->noutputs; o++) {
            if (table->values[(size_t)row * table->noutputs + o] != 'X' ||
                jed_ignored(ignore, table->outputs[o])) continue;
            fprintf(stderr, "jedcompare: inconclusive: %s: P%u is indeterminate at input assignment %u\n",
                    path, table->outputs[o], row);
            return 1;
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    fusecraft_init_file_mode();
    const char *paths[2] = {NULL, NULL}, *device = "", *lib_arg = NULL;
    char library[PATH_MAX], device_name[28], error[256];
    sim_truth_t tables[2] = {0};
    unsigned max_inputs = 16;
    size_t max_states = JED_SEQ_DEFAULT_STATES;
    uint64_t max_transitions = JED_SEQ_DEFAULT_TRANSITIONS;
    const char *preload[2] = {NULL, NULL};
    jed_ignore_t ignore;
    jed_sample_t sample = {0, JED_SAMPLE_DEFAULT_LENGTH, 1, 0};
    int sequential = 0, sequential_limits = 0, list_state = 0, sample_options = 0, registers = 0;
    int wide = 0;
    int limited = 0, match_unknown = 0, built[2] = {0, 0};
    int npaths = 0, options = 1, result = 2;

    memset(&ignore, 0, sizeof(ignore));
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (options && strcmp(arg, "--") == 0) {
            options = 0;
        } else if (options && strcmp(arg, "--help") == 0) {
            usage(stdout);
            return 0;
        } else if (options && (strcmp(arg, "--version") == 0 || strcmp(arg, "-V") == 0)) {
            cli_print_version("jedcompare");
            return 0;
        } else if (options && strcmp(arg, "-u") == 0 && i + 1 < argc && !lib_arg) {
            lib_arg = argv[++i];
        } else if (options && strcmp(arg, "-d") == 0 && i + 1 < argc && !*device) {
            device = argv[++i];
        } else if (options && strcmp(arg, "--max-inputs") == 0 && i + 1 < argc) {
            uint64_t value;
            if (!parse_limit(argv[++i], 0, SIM_TRUTH_MAX_INPUTS, &value)) goto bad_usage;
            max_inputs = (unsigned)value;
        } else if (options && strcmp(arg, "--sequential") == 0 && !sequential) {
            sequential = 1;
        } else if (options && strcmp(arg, "--match-unknown") == 0 && !match_unknown) {
            match_unknown = 1;
            sequential_limits = 1;
        } else if (options && strcmp(arg, "--wide") == 0 && !wide) {
            wide = 1;
        } else if (options && strcmp(arg, "--registers") == 0 && !registers) {
            registers = 1;
        } else if (options && strcmp(arg, "--list-state") == 0 && !list_state) {
            list_state = 1;
        } else if (options && strcmp(arg, "--preload-left") == 0 && i + 1 < argc && !preload[0]) {
            preload[0] = argv[++i];
            sequential_limits = 1;
        } else if (options && strcmp(arg, "--preload-right") == 0 && i + 1 < argc && !preload[1]) {
            preload[1] = argv[++i];
            sequential_limits = 1;
        } else if (options && strcmp(arg, "--max-states") == 0 && i + 1 < argc) {
            uint64_t value;
            if (!parse_limit(argv[++i], 1, JED_SEQ_MAX_STATES, &value)) goto bad_usage;
            max_states = (size_t)value;
            sequential_limits = 1;
        } else if (options && strcmp(arg, "--max-transitions") == 0 && i + 1 < argc) {
            if (!parse_limit(argv[++i], 1, JED_SEQ_MAX_TRANSITIONS, &max_transitions)) goto bad_usage;
            sequential_limits = 1;
        } else if (options && (strcmp(arg, "-i") == 0 || strcmp(arg, "--ignore-pins") == 0) &&
                   i + 1 < argc) {
            if (!parse_pins(argv[++i], &ignore)) goto bad_usage;
        } else if (options && strcmp(arg, "--sample") == 0 && i + 1 < argc) {
            if (!parse_limit(argv[++i], 1, JED_SAMPLE_MAX_COUNT, &sample.count)) goto bad_usage;
        } else if (options && strcmp(arg, "--sample-length") == 0 && i + 1 < argc) {
            if (!parse_limit(argv[++i], 1, JED_SAMPLE_MAX_LENGTH, &sample.length)) goto bad_usage;
            sample_options = 1;
        } else if (options && strcmp(arg, "--seed") == 0 && i + 1 < argc) {
            if (!parse_limit(argv[++i], 0, UINT64_MAX, &sample.seed)) goto bad_usage;
            sample_options = 1;
        } else if (options && strcmp(arg, "--sample-start") == 0 && i + 1 < argc) {
            if (!parse_limit(argv[++i], 0, UINT64_MAX, &sample.start)) goto bad_usage;
            sample_options = 1;
        } else if ((options && arg[0] == '-') || npaths == 2) {
            goto bad_usage;
        } else {
            paths[npaths++] = arg;
        }
    }
    if (npaths != (list_state ? 1 : 2) || (list_state && sequential_limits) ||
        strlen(device) >= sizeof(device_name) || (sequential_limits && !sequential) ||
        (!sequential && ignore.highest >= SIM_TRUTH_PINS) ||
        (sample_options && !sample.count) || (list_state && (sample.count || ignore.count)) ||
        sample.start > UINT64_MAX - sample.count ||
        (registers && (sequential || list_state || sample.count || wide)) ||
        (list_state && wide) || (match_unknown && wide))
        goto bad_usage;
    for (size_t i = 0; i <= strlen(device); i++)
        device_name[i] = device[i] >= 'A' && device[i] <= 'Z' ? device[i] - 'A' + 'a' : device[i];
    if (lib_arg) {
        if (strlen(lib_arg) >= sizeof(library)) goto bad_usage;
        fusecraft_resolve_explicit_dl(lib_arg, library, sizeof(library));
    } else if (!fusecraft_find_default_dl(library, sizeof(library))) {
        /* Built-in decoders need no library. Other devices report the
         * missing file when their decoder tries to open it. */
        snprintf(library, sizeof(library), "fusecraft.dl");
    }
    if (list_state) {
        result = jedcompare_list_state(paths[0], library, device_name);
        goto done;
    }
    if (registers) {
        jedequiv_stats_t stats;
        result = jedequiv_files(paths[0], paths[1], library, device_name, &ignore, &stats,
                                stdout, error, sizeof(error));
        if (result == 2) {
            fprintf(stderr, "jedcompare: inconclusive: %s\n", error);
        } else if (result == 0) {
            jedcompare_print_ignored(stats.outputs, &ignore);
            printf("Equivalent from power-up: %u outputs, %u inputs, registers %u and %u "
                   "(%u matched)", stats.outputs, stats.inputs, stats.registers[0],
                   stats.registers[1], stats.matched);
            if (stats.loops[0] || stats.loops[1])
                printf(", held loop levels %u and %u", stats.loops[0], stats.loops[1]);
            putchar('\n');
        }
        goto done;
    }
    if (sequential) {
        result = jedcompare_sequential(paths, library, device_name, max_inputs,
                                       max_states, max_transitions, preload, &ignore, &sample,
                                       match_unknown, wide);
        goto done;
    }
    for (int i = 0; i < 2; i++) {
        unsigned flags = ignore.count ? SIM_TRUTH_ALLOW_UNKNOWN : 0;
        if (!sim_jed_truth_ex(paths[i], library, device_name, max_inputs, flags,
                              &tables[i], error, sizeof(error))) {
            /* A map the truth tables cannot read at all (a POF, or a
             * device only the sequential reader decodes) is read as
             * --sequential and --registers read it: both maps are then
             * proven by input cubes. */
            if (tables[i].unreadable) {
                result = jedcompare_wide_combinational(paths, library, device_name, &ignore,
                                                       &sample, 1, 1);
                goto done;
            }
            /* Only a table too large to build may be sampled or split
             * into input cubes instead. */
            if ((sample.count || wide) && tables[i].input_limit) {
                if (!wide)
                    fprintf(stderr, "jedcompare: exhaustive check incomplete: %s: %s\n",
                            paths[i], error);
                limited = 1;
                continue;
            }
            fprintf(stderr, "jedcompare: inconclusive: %s: %s\n", paths[i], error);
            goto done;
        }
        built[i] = 1;
    }
    for (int i = 0; i < 2; i++) {
        if (!built[i]) continue;
        if (ignore.count && unknown_output(paths[i], &tables[i], &ignore)) goto done;
        printf("%s: %s, %u used inputs, %u outputs\n", paths[i], tables[i].device,
               tables[i].ninputs, tables[i].noutputs);
    }
    if (!limited) {
        result = compare(&tables[0], &tables[1], max_inputs, &ignore, sample.count != 0, wide);
        if (result >= 0) goto done;
    }
    if (wide) {
        result = jedcompare_wide_combinational(paths, library, device_name, &ignore, &sample,
                                               limited, 0);
        goto done;
    }
    /* compare() has checked and reported the interface unless a table
     * was too large. */
    result = jedcompare_sample_combinational(paths, library, device_name, &ignore, &sample,
                                             limited);
done:
    sim_truth_free(&tables[0]);
    sim_truth_free(&tables[1]);
    if (fflush(stdout) == EOF) result = 2;
    return result;
bad_usage:
    usage(stderr);
    return 2;
}
