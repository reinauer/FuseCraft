/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Exhaustive combinational observations from the existing simulator.
 * This is a result table, not a device description. Like sim_run(), the
 * operation uses simulator globals and must not run concurrently with it.
 */
#ifndef FUSECRAFT_SIM_TRUTH_H
#define FUSECRAFT_SIM_TRUTH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SIM_TRUTH_PINS 256
#define SIM_TRUTH_MAX_INPUTS 20

enum { SIM_PIN_NONE, SIM_PIN_INPUT, SIM_PIN_OUTPUT, SIM_PIN_REGISTER };

typedef struct {
    char device[28];
    unsigned npins;
    unsigned char role[SIM_TRUTH_PINS];
    unsigned inputs[SIM_TRUTH_PINS], outputs[SIM_TRUTH_PINS];
    unsigned ninputs, noutputs;
    uint32_t nrows;
    /* Row i drives inputs[j] with bit j of i. Each row contains noutputs
     * pin levels, encoded as the ASCII characters '0', '1' or 'Z', and
     * 'X' only with SIM_TRUTH_ALLOW_UNKNOWN. */
    unsigned char *values;
    /* Set on failure when the map is admitted but its used inputs exceed
     * the limit: only the size of the table prevented it. */
    int input_limit;
    /* Set on failure when this reader cannot decode the map at all (a
     * POF, or a device that only the sequential reader decodes). */
    int unreadable;
} sim_truth_t;

/* Return 1 with a complete table, or 0 with a reason. No adjacent .pld or
 * .si files are read, and no files are written. Device "" selects the
 * decoder's automatic device detection. Library names a .dl file for
 * devices without built-in wiring tables.
 * Registers, output feedback, unknown levels and oversized tables fail.
 * On either outcome the caller releases the result with sim_truth_free(). */
int sim_jed_truth(const char *path, const char *library, const char *device,
                  unsigned max_inputs, sim_truth_t *table, char *error, size_t error_size);
/* Flags of sim_jed_truth_ex(). */
enum {
    /* Record indeterminate or unsettled outputs as 'X' instead of failing.
     * Registers and output feedback are still rejected. */
    SIM_TRUTH_ALLOW_UNKNOWN = 1u << 0
};
int sim_jed_truth_ex(const char *path, const char *library, const char *device,
                     unsigned max_inputs, unsigned flags, sim_truth_t *table,
                     char *error, size_t error_size);
void sim_truth_free(sim_truth_t *table);

#ifdef __cplusplus
}
#endif

#endif
