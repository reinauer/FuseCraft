/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_JEDCOMPARE_SEQ_H
#define FUSECRAFT_JEDCOMPARE_SEQ_H

#include <stddef.h>
#include <stdint.h>

#include "sim_truth.h"

#define JED_SEQ_DEFAULT_STATES 10000U
#define JED_SEQ_MAX_STATES 1000000U
#define JED_SEQ_DEFAULT_TRANSITIONS UINT64_C(1000000)
#define JED_SEQ_MAX_TRANSITIONS UINT64_C(1000000000)

#define JED_SAMPLE_MAX_COUNT UINT64_C(1000000000)
#define JED_SAMPLE_MAX_LENGTH UINT64_C(100000)
#define JED_SAMPLE_DEFAULT_LENGTH 64U

/* Three-valued model steps (two per cube probe) that --wide may take. */
#define JED_WIDE_EVALUATIONS UINT64_C(400000000)

/* Exit status of a sampled comparison without a difference. */
#define JED_SAMPLED 3

typedef struct {
    unsigned char bitmap[UINT16_MAX / 8 + 1];
    unsigned count, highest;
} jed_ignore_t;

static inline int jed_ignored(const jed_ignore_t *ignore, unsigned p)
{
    return ignore && p <= ignore->highest && (ignore->bitmap[p / 8] & (1u << (p % 8)));
}

typedef struct {
    uint64_t count;            /* sequences; 0 disables sampling */
    uint64_t length;           /* steps per sequence */
    uint64_t seed;
    uint64_t start;            /* index of the first sequence */
} jed_sample_t;

int jedcompare_sequential(const char *const paths[2], const char *library,
                          const char *device, unsigned max_inputs,
                          size_t max_states, uint64_t max_transitions,
                          const char *const preload[2], const jed_ignore_t *ignore,
                          const jed_sample_t *sample, int match_unknown, int wide);
/* Combinational maps beyond the input limit, by input cubes (--wide);
 * also maps that only the sequential reader decodes. headers prints the
 * device and pin counts of each map. */
int jedcompare_wide_combinational(const char *const paths[2], const char *library,
                                  const char *device, const jed_ignore_t *ignore,
                                  const jed_sample_t *sample, int print_ignored, int headers);
/* Random sequences for combinational maps whose truth tables exceed
 * the input limit. */
int jedcompare_sample_combinational(const char *const paths[2], const char *library,
                                    const char *device, const jed_ignore_t *ignore,
                                    const jed_sample_t *sample, int print_ignored);
int jedcompare_list_state(const char *path, const char *library, const char *device);
/* Compare pin roles, skipping ignored pins. map_registers treats a
 * registered pin as an output. Returns 0 if the interfaces match, or the
 * exit status after printing the difference (1) or a conflict (2). */
int jedcompare_interface(const sim_truth_t *a, const sim_truth_t *b,
                         const jed_ignore_t *ignore, int map_registers);
/* "Outputs compared: n (ignored: P14, P15)" if any pin is ignored. */
void jedcompare_print_ignored(unsigned compared, const jed_ignore_t *ignore);

#endif
