/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * max7_timing.h - the delays of a design fitted into a MAX 7000.
 *
 * The timing model of the MAX 7000 data sheet, with the internal timing
 * parameters it lists for each speed grade of the EPM7032S, EPM7064S
 * and EPM7128S (VCCIO 5.0 V); the EPM7512AE and EPM7512B,
 * which it has not got, take the delays of MAX+PLUS II's timing netlists:
 *
 * - a signal from a pin takes the input delay, tIN on a dedicated input
 *   and tIO on an I/O pin, and every signal reaches a LAB through the
 *   PIA (tPIA; on the EPM7064S-5, EPM7064S-6, EPM7128S-6 and EPM7512AE,
 *   0.1 ns more for every further LAB that reads it, on the EPM7512B
 *   0.12 ns, rounded up to 0.1 ns);
 * - a product term takes tLAD (tEN as a clock enable, tIC as a clock),
 *   tSEXP more where it reads a shared expander, and tPEXP more for each
 *   cell its terms pass on the way from the cell that lends them;
 * - a combinational cell adds tCOMB; a register's output follows its
 *   clock after tRD, and its data and enable must arrive tSU before the
 *   clock does, which is tIN + tGLOB after the edge at a global clock
 *   pin, or the arrival of an array clock;
 * - a cell at low power (turbo bit off) adds tLPA to tLAD, tSEXP, tIC,
 *   tEN and tACL (not known for the EPM7512AE and B, which leave it out);
 * - an output adds tOD1 (tOD3 at slow slew rate); an output enable
 *   turns the pin on tZX1 (tZX3) after it reaches the pad: tIN + tGLOB
 *   after the edge at a dedicated enable pin, tPIA + tIOE after the
 *   signal of an I/O pin or a cell.
 *
 * The external parameters follow: tPD from input to output pins
 * through combinational cells, tSU and tCO against the clock pins,
 * fMAX for the registers of each clock pin (at most 1 / (tCH + tCL),
 * tACH + tACL for an array clock), and tPZX for the output enables.
 * Combinational loops are cut where a path meets a cell it is still
 * evaluating. Clear and preset paths are left out.
 */
#ifndef MAX7_TIMING_H
#define MAX7_TIMING_H

#include <stdio.h>

#include "max7_cfg.h"
#include "max7_fit.h"
#include "xc95_net.h"

/* The worst paths of a fit at one speed grade, in units of 0.1 ns; -1
 * where the design has no such path. The names are signals of the
 * netlist (from, to) and the clock pin's signal. */
typedef struct {
    int value;
    int from, to, clock;
} M7Path;

typedef struct {
    char grade[8];                  /* "-7" */
    M7Path tpd, tsu, tco, tpzx;
    int n_clock;
    M7Path fmax[8];                 /* value: the shortest clock period, per clock pin */
} M7Timing;

/* The speed grades of the part, fastest first: their count, the names
 * ("-6") in grades[0..max). */
int max7_speed_grades(const max7_part_t *part, const char **grades, int max);

/* The worst paths of a fit at a speed grade of its part ("-10"); 0 if
 * the part has no such grade. */
int max7_timing(const XNet *net, const M7Fit *fit, const M7Config *cfg, const char *grade, M7Timing *t);

/* The timing section of the fit report: the paths at the speed grade
 * the device names (cfg->device, "EPM7128SLC84-7"), or at the slowest,
 * and the external parameters at every grade. */
void max7_timing_report(FILE *fp, const XNet *net, const M7Fit *fit, const M7Config *cfg);

#endif
