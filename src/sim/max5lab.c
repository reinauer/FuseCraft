/* SPDX-License-Identifier: BSD-2-Clause
 * Multi-array MAX 5000 readback. Each bit of a matrix word selects
 * one LAB. The same output column in two LABs drives different pads.
 */
#include "sim.h"
#include "max5lab.h"
#include "equations.h"
#include "pof.h"
#include <stdlib.h>

/* PIA sources, in switch row order: the logic cell feedback (C) or the
 * pad (P) of cell mc in LAB lab. N: the line carries the complement.
 * Each region of rows holds two LABs. Measured by locking cells and pads
 * in place and reading each one through the PIA of another LAB. */
#define C(lab, mc) ((lab) << 5 | (mc))
#define P(lab, mc) ((lab) << 5 | 16 | (mc))
#define CN(lab, mc) (0x8000 | C(lab, mc))
#define PN(lab, mc) (0x8000 | P(lab, mc))
static const unsigned short pia5064[] = {
    C(0, 15), C(0, 14), C(0, 12), C(0, 13), C(0, 11), C(0, 10), C(0, 8), C(0, 9),
    C(0, 7), C(0, 6), C(0, 4), C(0, 5), C(0, 3), C(0, 2), C(0, 0), C(0, 1),
    P(0, 10), P(0, 11), P(0, 15), P(0, 14), P(0, 5), P(0, 4), P(0, 0), P(0, 1),
    P(3, 0), P(3, 1), P(3, 5), P(3, 4), P(3, 15), P(3, 14), C(3, 0), C(3, 1),
    C(3, 3), C(3, 2), C(3, 4), C(3, 5), C(3, 7), C(3, 6), C(3, 8), C(3, 9),
    C(3, 11), C(3, 10), C(3, 12), C(3, 13), C(3, 15), C(3, 14), C(2, 15), C(2, 14),
    C(2, 12), C(2, 13), C(2, 11), C(2, 10), C(2, 8), C(2, 9), C(2, 7), C(2, 6),
    C(2, 4), C(2, 5), C(2, 3), C(2, 2), C(2, 0), C(2, 1), P(2, 10), P(2, 11),
    P(2, 15), P(2, 14), P(2, 5), P(2, 4), P(2, 0), P(2, 1), P(1, 0), P(1, 1),
    P(1, 5), P(1, 4), P(1, 15), P(1, 14), C(1, 0), C(1, 1), C(1, 3), C(1, 2),
    C(1, 4), C(1, 5), C(1, 7), C(1, 6), C(1, 8), C(1, 9), C(1, 11), C(1, 10),
    C(1, 12), C(1, 13), C(1, 15), C(1, 14),
};
static const unsigned short pia5128[] = {
    C(0, 15), C(0, 14), C(0, 12), C(0, 13), C(0, 11), C(0, 10), C(0, 8), C(0, 9),
    C(0, 7), C(0, 6), C(0, 4), C(0, 5), C(0, 3), C(0, 2), C(0, 0), C(0, 1),
    P(0, 15), P(0, 14), P(0, 10), P(0, 11), P(0, 5), P(0, 4), P(0, 0), P(0, 1),
    P(7, 0), P(7, 1), P(7, 5), P(7, 4), P(7, 10), P(7, 11), P(7, 15), P(7, 14),
    C(7, 0), C(7, 1), C(7, 3), C(7, 2), C(7, 4), C(7, 5), C(7, 7), C(7, 6),
    C(7, 8), C(7, 9), C(7, 11), C(7, 10), C(7, 12), C(7, 13), C(7, 15), C(7, 14),
    C(1, 0), C(1, 1), C(1, 3), C(1, 2), C(1, 4), C(1, 5), C(1, 7), C(1, 6),
    C(1, 8), C(1, 9), C(1, 11), C(1, 10), C(1, 12), C(1, 13), C(1, 15), C(1, 14),
    P(1, 15), P(1, 14), P(1, 10), P(1, 11), P(1, 5), P(2, 5), P(2, 11), P(2, 10),
    P(2, 14), P(2, 15), C(2, 14), C(2, 15), C(2, 13), C(2, 12), C(2, 10), C(2, 11),
    C(2, 9), C(2, 8), C(2, 6), C(2, 7), C(2, 5), C(2, 4), C(2, 2), C(2, 3),
    C(2, 1), C(2, 0), C(5, 0), C(5, 1), C(5, 3), C(5, 2), C(5, 4), C(5, 5),
    C(5, 7), C(5, 6), C(5, 8), C(5, 9), C(5, 11), C(5, 10), C(5, 12), C(5, 13),
    C(5, 15), C(5, 14), P(5, 15), P(5, 14), P(5, 10), P(5, 11), P(5, 5), P(6, 5),
    P(6, 11), P(6, 10), P(6, 14), P(6, 15), C(6, 14), C(6, 15), C(6, 13), C(6, 12),
    C(6, 10), C(6, 11), C(6, 9), C(6, 8), C(6, 6), C(6, 7), C(6, 5), C(6, 4),
    C(6, 2), C(6, 3), C(6, 1), C(6, 0), C(4, 15), C(4, 14), C(4, 12), C(4, 13),
    C(4, 11), C(4, 10), C(4, 8), C(4, 9), C(4, 7), C(4, 6), C(4, 4), C(4, 5),
    C(4, 3), C(4, 2), C(4, 0), C(4, 1), P(4, 15), P(4, 14), P(4, 10), P(4, 11),
    P(4, 5), P(4, 4), P(4, 0), P(4, 1), P(3, 0), P(3, 1), P(3, 5), P(3, 4),
    P(3, 10), P(3, 11), P(3, 15), P(3, 14), C(3, 0), C(3, 1), C(3, 3), C(3, 2),
    C(3, 4), C(3, 5), C(3, 7), C(3, 6), C(3, 8), C(3, 9), C(3, 11), C(3, 10),
    C(3, 12), C(3, 13), C(3, 15), C(3, 14),
};
static const unsigned short pia5130[] = {
    CN(0, 14), C(0, 15), CN(0, 13), C(0, 12), CN(0, 10), C(0, 11), CN(0, 9), C(0, 8),
    CN(0, 6), C(0, 7), CN(0, 5), C(0, 4), CN(0, 2), C(0, 3), CN(0, 1), C(0, 0),
    P(0, 14), P(0, 15), PN(0, 11), P(0, 10), PN(0, 4), P(0, 5), PN(0, 0), P(0, 1),
    PN(7, 0), P(7, 1), PN(7, 4), P(7, 5), P(7, 11), P(7, 10), P(7, 14), P(7, 15),
    CN(7, 1), C(7, 0), CN(7, 2), C(7, 3), CN(7, 5), C(7, 4), CN(7, 6), C(7, 7),
    CN(7, 9), C(7, 8), CN(7, 10), C(7, 11), CN(7, 13), C(7, 12), CN(7, 14), C(7, 15),
    CN(1, 1), C(1, 0), CN(1, 2), C(1, 3), CN(1, 5), C(1, 4), CN(1, 6), C(1, 7),
    CN(1, 9), C(1, 8), CN(1, 10), C(1, 11), CN(1, 13), C(1, 12), CN(1, 14), C(1, 15),
    P(1, 14), P(1, 15), PN(1, 11), P(1, 10), PN(1, 4), P(1, 5), PN(1, 0), P(1, 1),
    PN(2, 0), P(2, 1), PN(2, 4), P(2, 5), PN(2, 11), P(2, 10), P(2, 14), P(2, 15),
    CN(2, 14), C(2, 15), CN(2, 13), C(2, 12), CN(2, 10), C(2, 11), CN(2, 9), C(2, 8),
    CN(2, 6), C(2, 7), CN(2, 5), C(2, 4), CN(2, 2), C(2, 3), CN(2, 1), C(2, 0),
    CN(5, 1), C(5, 0), CN(5, 2), C(5, 3), CN(5, 5), C(5, 4), CN(5, 6), C(5, 7),
    CN(5, 9), C(5, 8), CN(5, 10), C(5, 11), CN(5, 13), C(5, 12), CN(5, 14), C(5, 15),
    P(5, 14), P(5, 15), PN(5, 11), P(5, 10), PN(5, 4), P(5, 5), PN(5, 0), P(5, 1),
    PN(6, 0), P(6, 1), PN(6, 4), P(6, 5), PN(6, 11), P(6, 10), P(6, 14), P(6, 15),
    CN(6, 14), C(6, 15), CN(6, 13), C(6, 12), CN(6, 10), C(6, 11), CN(6, 9), C(6, 8),
    CN(6, 6), C(6, 7), CN(6, 5), C(6, 4), CN(6, 2), C(6, 3), CN(6, 1), C(6, 0),
    CN(4, 14), C(4, 15), CN(4, 13), C(4, 12), CN(4, 10), C(4, 11), CN(4, 9), C(4, 8),
    CN(4, 6), C(4, 7), CN(4, 5), C(4, 4), CN(4, 2), C(4, 3), CN(4, 1), C(4, 0),
    P(4, 14), P(4, 15), PN(4, 11), P(4, 10), PN(4, 4), P(4, 5), PN(4, 0), P(4, 1),
    PN(3, 0), P(3, 1), PN(3, 4), P(3, 5), P(3, 11), P(3, 10), P(3, 14), P(3, 15),
    CN(3, 1), C(3, 0), CN(3, 2), C(3, 3), CN(3, 5), C(3, 4), CN(3, 6), C(3, 7),
    CN(3, 9), C(3, 8), CN(3, 10), C(3, 11), CN(3, 13), C(3, 12), CN(3, 14), C(3, 15),
};
static const unsigned short pia5192[] = {
    CN(0, 14), C(0, 15), CN(0, 13), C(0, 12), CN(0, 10), C(0, 11), CN(0, 9), C(0, 8),
    CN(0, 6), C(0, 7), CN(0, 5), C(0, 4), CN(0, 2), C(0, 3), CN(0, 1), C(0, 0),
    P(0, 14), P(0, 15), PN(0, 11), P(0, 10), PN(0, 4), P(0, 5), PN(0, 0), P(0, 1),
    PN(11, 0), P(11, 1), PN(11, 4), P(11, 5), PN(11, 11), P(11, 10), P(11, 14), P(11, 15),
    CN(11, 1), C(11, 0), CN(11, 2), C(11, 3), CN(11, 5), C(11, 4), CN(11, 6), C(11, 7),
    CN(11, 9), C(11, 8), CN(11, 10), C(11, 11), CN(11, 13), C(11, 12), CN(11, 14), C(11, 15),
    CN(1, 1), C(1, 0), CN(1, 2), C(1, 3), CN(1, 5), C(1, 4), CN(1, 6), C(1, 7),
    CN(1, 9), C(1, 8), CN(1, 10), C(1, 11), CN(1, 13), C(1, 12), CN(1, 14), C(1, 15),
    P(1, 14), P(1, 15), PN(1, 11), P(1, 10), PN(2, 11), P(2, 10), P(2, 14), P(2, 15),
    CN(2, 14), C(2, 15), CN(2, 13), C(2, 12), CN(2, 10), C(2, 11), CN(2, 9), C(2, 8),
    CN(2, 6), C(2, 7), CN(2, 5), C(2, 4), CN(2, 2), C(2, 3), CN(2, 1), C(2, 0),
    CN(9, 1), C(9, 0), CN(9, 2), C(9, 3), CN(9, 5), C(9, 4), CN(9, 6), C(9, 7),
    CN(9, 9), C(9, 8), CN(9, 10), C(9, 11), CN(9, 13), C(9, 12), CN(9, 14), C(9, 15),
    P(9, 14), P(9, 15), PN(9, 11), P(9, 10), PN(10, 11), P(10, 10), P(10, 14), P(10, 15),
    CN(10, 14), C(10, 15), CN(10, 13), C(10, 12), CN(10, 10), C(10, 11), CN(10, 9), C(10, 8),
    CN(10, 6), C(10, 7), CN(10, 5), C(10, 4), CN(10, 2), C(10, 3), CN(10, 1), C(10, 0),
    CN(3, 1), C(3, 0), CN(3, 2), C(3, 3), CN(3, 5), C(3, 4), CN(3, 6), C(3, 7),
    CN(3, 9), C(3, 8), CN(3, 10), C(3, 11), CN(3, 13), C(3, 12), CN(3, 14), C(3, 15),
    P(3, 14), P(3, 15), PN(3, 11), P(3, 10), PN(4, 11), P(4, 10), P(4, 14), P(4, 15),
    CN(4, 14), C(4, 15), CN(4, 13), C(4, 12), CN(4, 10), C(4, 11), CN(4, 9), C(4, 8),
    CN(4, 6), C(4, 7), CN(4, 5), C(4, 4), CN(4, 2), C(4, 3), CN(4, 1), C(4, 0),
    CN(7, 1), C(7, 0), CN(7, 2), C(7, 3), CN(7, 5), C(7, 4), CN(7, 6), C(7, 7),
    CN(7, 9), C(7, 8), CN(7, 10), C(7, 11), CN(7, 13), C(7, 12), CN(7, 14), C(7, 15),
    P(7, 14), P(7, 15), PN(7, 11), P(7, 10), PN(8, 11), P(8, 10), P(8, 14), P(8, 15),
    CN(8, 14), C(8, 15), CN(8, 13), C(8, 12), CN(8, 10), C(8, 11), CN(8, 9), C(8, 8),
    CN(8, 6), C(8, 7), CN(8, 5), C(8, 4), CN(8, 2), C(8, 3), CN(8, 1), C(8, 0),
    CN(6, 14), C(6, 15), CN(6, 13), C(6, 12), CN(6, 10), C(6, 11), CN(6, 9), C(6, 8),
    CN(6, 6), C(6, 7), CN(6, 5), C(6, 4), CN(6, 2), C(6, 3), CN(6, 1), C(6, 0),
    P(6, 14), P(6, 15), PN(6, 11), P(6, 10), PN(6, 4), P(6, 5), PN(6, 0), P(6, 1),
    PN(5, 0), P(5, 1), PN(5, 4), P(5, 5), PN(5, 11), P(5, 10), P(5, 14), P(5, 15),
    CN(5, 1), C(5, 0), CN(5, 2), C(5, 3), CN(5, 5), C(5, 4), CN(5, 6), C(5, 7),
    CN(5, 9), C(5, 8), CN(5, 10), C(5, 11), CN(5, 13), C(5, 12), CN(5, 14), C(5, 15),
};
#undef C
#undef P
#undef CN
#undef PN

typedef struct {
    unsigned labs, pins;
    unsigned char input[20], output[12][8];
    unsigned clock; /* the dedicated input that is also the global clock */
    const unsigned short *pia;
} layout_t;

/* Measured with one dedicated input and one bonded output at a time.
 * Output slots follow ascending physical column. Zero means unbonded.
 * PGA vector numbers use the corresponding leaded package. */
static const layout_t m5064 = {4,
                               44,
                               {9, 11, 12, 13, 31, 33, 34, 35},
                               {
                                   {37, 38, 39, 40, 1, 44, 42, 41},
                                   {8, 7, 6, 5, 0, 0, 2, 4},
                                   {15, 16, 17, 18, 23, 22, 20, 19},
                                   {30, 29, 28, 27, 0, 0, 24, 26},
                               },
    6,
    pia5064};
static const layout_t m5128 = {8,
                               68,
                               {32, 34, 35, 36, 66, 68, 1, 2},
                               {
                                   {4, 5, 6, 7, 8, 9, 10, 11},
                                   {0, 0, 0, 17, 15, 14, 13, 12},
                                   {0, 0, 0, 18, 19, 21, 22, 23},
                                   {31, 30, 29, 28, 27, 26, 25, 24},
                                   {38, 39, 40, 41, 42, 43, 44, 45},
                                   {0, 0, 0, 51, 49, 48, 47, 46},
                                   {0, 0, 0, 52, 53, 55, 56, 57},
                                   {65, 64, 63, 62, 61, 60, 59, 58},
                               },
    6,
    pia5128};
static const char grid5128[][4] = {
    "B6",  "A6",  "",    "A5",  "B4",  "A4",  "B3",  "A3", "A2",  "B2",  "B1",  "C2", "C1",  "D2",
    "D1",  "",    "E1",  "F2",  "F1",  "",    "G1",  "H2", "H1",  "J2",  "J1",  "K1", "K2",  "L2",
    "K3",  "L3",  "K4",  "L4",  "",    "L5",  "K6",  "L6", "",    "L7",  "K8",  "L8", "K9",  "L9",
    "L10", "K10", "K11", "J10", "J11", "H10", "H11", "",   "G11", "F10", "F11", "",   "E11", "D10",
    "D11", "C10", "C11", "B11", "B10", "A10", "B9",  "A9", "B8",  "A8",  "",    "A7"};
static const layout_t m5130 = {
    8,
    84,
    {36, 37, 38, 41, 42, 43, 44, 47, 48, 49, 78, 79, 80, 83, 84, 1, 2, 5, 6, 7},
    {
        {8, 0, 0, 9, 10, 11, 12, 13},
        {21, 0, 0, 18, 17, 16, 15, 14},
        {22, 0, 0, 25, 26, 27, 28, 29},
        {35, 0, 0, 34, 33, 32, 31, 30},
        {50, 0, 0, 51, 52, 53, 54, 55},
        {63, 0, 0, 60, 59, 58, 57, 56},
        {64, 0, 0, 67, 68, 69, 70, 71},
        {77, 0, 0, 76, 75, 74, 73, 72},
    },
    15,
    pia5130};
static const layout_t m5130wide = {
    8,
    100,
    {59, 60, 61, 64, 65, 66, 67, 70, 71, 72, 9, 10, 11, 14, 15, 16, 17, 20, 21, 22},
    {
        {23, 24, 25, 26, 27, 28, 29, 30},
        {40, 39, 36, 35, 34, 33, 32, 31},
        {41, 42, 45, 46, 47, 48, 49, 50},
        {58, 57, 56, 55, 54, 53, 52, 51},
        {73, 74, 75, 76, 77, 78, 79, 80},
        {90, 89, 86, 85, 84, 83, 82, 81},
        {91, 92, 95, 96, 97, 98, 99, 100},
        {8, 7, 6, 5, 4, 3, 2, 1},
    },
    15,
    pia5130};
static const char grid5130[][4] = {
    "B13", "C12", "A13", "B12", "A12", "B11", "A11", "B10", "A10", "B9",  "A9",  "",    "",
    "A8",  "B7",  "C7",  "A7",  "",    "",    "C6",  "A5",  "B5",  "A4",  "B4",  "A3",  "A2",
    "B3",  "A1",  "B2",  "B1",  "C2",  "C1",  "D2",  "D1",  "E2",  "E1",  "",    "",    "F1",
    "G2",  "G3",  "G1",  "",    "",    "H3",  "J1",  "J2",  "K1",  "K2",  "L1",  "M1",  "L2",
    "N1",  "M2",  "N2",  "M3",  "N3",  "M4",  "N4",  "M5",  "N5",  "",    "",    "N6",  "M7",
    "L7",  "N7",  "",    "",    "L8",  "N9",  "M9",  "N10", "M10", "N11", "N12", "M11", "N13",
    "M12", "M13", "L12", "L13", "K12", "K13", "J12", "J13", "",    "",    "H13", "G12", "G11",
    "G13", "",    "",    "F11", "E13", "E12", "D13", "D12", "C13"};
static const layout_t m5192 = {12,
                               84,
                               {41, 42, 43, 44, 83, 84, 1, 2},
                               {
                                   {4, 5, 6, 7, 8, 9, 10, 11},
                                   {0, 0, 0, 0, 15, 14, 13, 12},
                                   {0, 0, 0, 0, 16, 17, 20, 21},
                                   {0, 0, 0, 0, 26, 25, 23, 22},
                                   {0, 0, 0, 0, 27, 28, 29, 30},
                                   {38, 37, 36, 35, 34, 33, 32, 31},
                                   {46, 47, 48, 49, 50, 51, 52, 53},
                                   {0, 0, 0, 0, 57, 56, 55, 54},
                                   {0, 0, 0, 0, 58, 59, 62, 63},
                                   {0, 0, 0, 0, 68, 67, 65, 64},
                                   {0, 0, 0, 0, 69, 70, 71, 72},
                                   {80, 79, 78, 77, 76, 75, 74, 73},
                               },
    6,
    pia5192};
static const char grid5192[][4] = {
    "A6",  "A5",  "",    "C5",  "A4", "B4",  "A3", "A2",  "B3",  "A1",  "B2",  "C2",  "B1",  "C1",
    "D2",  "D1",  "E3",  "",    "",   "F2",  "F3", "G3",  "G1",  "",    "F1",  "H1",  "H2",  "J1",
    "K1",  "J2",  "L1",  "K2",  "K3", "L2",  "L3", "K4",  "L4",  "J5",  "",    "",    "K6",  "J6",
    "J7",  "L7",  "",    "L6",  "L8", "K8",  "L9", "L10", "K9",  "L11", "K10", "J10", "K11", "J11",
    "H10", "H11", "F10", "",    "",   "G9",  "F9", "F11", "E11", "",    "E9",  "D11", "D10", "C11",
    "B11", "C10", "A11", "B10", "B9", "A10", "A9", "B8",  "A8",  "B6",  "",    "",    "C7",  "C6"};

typedef struct {
    const char *name;
    const layout_t *layout;
    const char (*grid)[4];
} part_t;
static const part_t parts[] = {{"epm5064j", &m5064, NULL},         {"epm5064l", &m5064, NULL},
                               {"epm5128g", &m5128, grid5128},     {"epm5128j", &m5128, NULL},
                               {"epm5128l", &m5128, NULL},         {"epm5128al", &m5128, NULL},
                               {"epm5130g", &m5130wide, grid5130}, {"epm5130j", &m5130, NULL},
                               {"epm5130l", &m5130, NULL},         {"epm5130q", &m5130wide, NULL},
                               {"epm5130w", &m5130wide, NULL},     {"epm5192g", &m5192, grid5192},
                               {"epm5192j", &m5192, NULL},         {"epm5192l", &m5192, NULL}};

static const part_t *identify(const char *s)
{
    for (size_t i = 0; i < sizeof(parts) / sizeof(*parts); i++) {
        size_t n = strlen(parts[i].name);
        if (strncasecmp(s, parts[i].name, n)) continue;
        const char *p = s + n;
        if (*p && strchr("CcIiMm", *p)) p++;
        if (*p == '-') {
            size_t digits = strspn(++p, "0123456789");
            if (!digits || digits > 2) return NULL;
            p += digits;
        }
        if (!*p) return &parts[i];
    }
    return NULL;
}

static int extended(const layout_t *d) { return d == &m5130 || d == &m5130wide; }
static unsigned width(const layout_t *d) { return extended(d) ? 152 : 128; }
/* Rows of PIA source region i: the cells and pads of two LABs. */
static unsigned pia_rows(const layout_t *d, unsigned i)
{
    if (d == &m5064) return 46;
    if (extended(d) || !i || i + 1 == d->labs / 2) return 48;
    return d == &m5128 ? 42 : 40;
}
static unsigned pia_sources(const layout_t *d)
{
    unsigned n = 0;
    for (unsigned i = 0; i < d->labs / 2; i++)
        n += pia_rows(d, i);
    return n;
}
/* The fuse map holds the LAB arrays, one clock mode column per LAB, then
 * the PIA: for each switch bit and each of 24 lines, one fuse per source. */
static unsigned clock_base(const layout_t *d) { return d->labs * 160 * width(d); }
static unsigned pia_base(const layout_t *d) { return clock_base(d) + d->labs * width(d); }
static unsigned total(const layout_t *d) { return pia_base(d) + d->labs * 24 * pia_sources(d); }
void max5lab_devices(FILE *out)
{
    for (size_t i = 0; i < sizeof(parts) / sizeof(*parts); i++) {
        const layout_t *d = parts[i].layout;
        fprintf(out, "%s\t%u\t%u\tdecode,step,export\n", parts[i].name, d->pins, total(d));
    }
}

void max5lab_ball(const char *name, unsigned pin, char *ball, size_t size)
{
    const part_t *p = identify(name);
    if (p && p->grid && pin && pin <= p->layout->pins) snprintf(ball, size, "%s", p->grid[pin - 1]);
}

typedef struct {
    const unsigned char *p;
    size_t left;
    unsigned remaining;
    const layout_t *d;
    unsigned char *bits;
} reader_t;

static const unsigned char *packet(reader_t *r, unsigned tag, size_t *size)
{
    if (!r->remaining || r->left < 6 || rd16(r->p) != tag) return NULL;
    *size = rd32(r->p + 2);
    if (*size > r->left - 6) return NULL;
    const unsigned char *v = r->p + 6;
    r->p = v + *size;
    r->left -= 6 + *size;
    r->remaining--;
    return v;
}

/* The feedback, expander and input regions are split at 64-row
 * boundaries. Reassemble in physical product order, excluding the
 * unused tail of each region, and check every reserved bit. Column 322
 * is the clock mode of each LAB; columns from 448 are the PIA. */
static int region(reader_t *r, unsigned x, unsigned y, unsigned cols, unsigned rows, unsigned mask,
                  unsigned slot, unsigned offset)
{
    size_t size;
    const unsigned char *v = packet(r, 7, &size);
    unsigned bytes = r->d->labs > 8 ? 2 : 1;
    if (!v || size != 12 + cols * rows * bytes || rd16(v) != x || rd16(v + 2) != y ||
        rd16(v + 4) != cols || rd16(v + 6) != rows || rd16(v + 8) != mask ||
        rd16(v + 10) != bytes - 1)
        return 0;
    v += 12;
    unsigned idle = (1u << r->d->labs) - 1;
    for (unsigned i = 0; i < cols; i++)
        for (unsigned j = 0; j < rows; j++, v += bytes) {
            unsigned word = bytes == 1 ? *v : rd16(v);
            if ((word ^ idle) & ~mask) return 0;
            for (unsigned k = 0; k < r->d->labs; k++) {
                unsigned char bit = (word >> k) & 1;
                if (x >= 448)
                    r->bits[pia_base(r->d) + (k * 24 + 8 * ((x - 448) / 16) + i) * pia_sources(r->d) +
                            offset + j] = bit;
                else if (x == 322)
                    r->bits[clock_base(r->d) + k * width(r->d) + offset + j] = bit;
                else
                    r->bits[(k * 160 + slot + i) * width(r->d) + offset + j] = bit;
            }
        }
    return 1;
}

static int column(reader_t *r, unsigned x, unsigned n, unsigned mask, unsigned slot)
{
    static const unsigned regular[] = {48, 32, 48}, wide[] = {32, 40, 32, 48};
    int ext = extended(r->d);
    const unsigned *sizes = ext ? wide : regular;
    unsigned offset = 0;
    for (unsigned i = 0; i < (ext ? 4u : 3u); i++) {
        if (!region(r, x, 64 * i, n, sizes[i], mask, slot, offset)) return 0;
        offset += sizes[i];
    }
    return 1;
}

static unsigned pad(const layout_t *d, unsigned lab, unsigned col)
{
    static const int index[] = {0, 1, -1, -1, 2, 3, -1, -1, -1, -1, 4, 5, -1, -1, 6, 7};
    return index[col] < 0 ? 0 : d->output[lab][index[col]];
}

static int matrices(reader_t *r)
{
    const layout_t *d = r->d;
    unsigned all = (1u << d->labs) - 1;
    for (unsigned i = 0; i < 16; i++) {
        unsigned mask = 0;
        for (unsigned lab = 0; lab < d->labs; lab++)
            if (pad(d, lab, i)) mask |= 1u << lab;
        unsigned count = 9 + (extended(d) && mask);
        if (!column(r, i * 16, count, all, i * 10)) return 0;
        if (count == 9 && mask && !column(r, i * 16 + 9, 1, mask, i * 10 + 9)) return 0;
    }
    if (!column(r, 322, 1, all, 0)) return 0;
    for (unsigned x = 448; x <= 480; x += 16) {
        for (unsigned i = 0, offset = 0; i < d->labs / 2; offset += pia_rows(d, i++)) {
            unsigned y = d == &m5064 ? 256 + i * 192 : 256 + i * 64;
            if (!region(r, x, y, 8, pia_rows(d, i), all, 0, offset)) return 0;
        }
    }
    return 1;
}

int max5lab_unpack(const unsigned char *data, size_t size, jed_map_t *map)
{
    if (size < 12) return 0;
    reader_t r = {data + 12, size - 12, rd32(data + 8), NULL, NULL};
    size_t len;
    const unsigned char *name = NULL;
    for (unsigned tag = 1; tag <= 3; tag++) {
        if (tag == 3 && r.left >= 2 && rd16(r.p) == 5) break;
        const unsigned char *v = packet(&r, tag, &len);
        if (!v || !len || v[len - 1] || memchr(v, 0, len - 1)) return 0;
        if (tag == 2) name = v;
    }
    const part_t *part = identify((const char *)name);
    const unsigned char *s = packet(&r, 5, &len);
    if (!part || !s || len != 2 || rd16(s)) return 0;
    r.d = part->layout;
    unsigned count = total(r.d);
    r.bits = malloc(count);
    if (!r.bits) return 0;
    memset(r.bits, 1, count);
    const unsigned char *end = matrices(&r) ? packet(&r, 8, &len) : NULL;
    if (!end || len != 2 || r.left || r.remaining || rd16(end) != pof_crc16(data, size - 2)) {
        free(r.bits);
        return 0;
    }
    map->design = malloc(strlen((const char *)name) + 1);
    if (!map->design) {
        free(r.bits);
        return 0;
    }
    strcpy(map->design, (const char *)name);
    map->pins = r.d->pins;
    map->nfuses = count;
    map->fuses = r.bits;
    return 1;
}

static void bad(const char *reason) { fatal_error(ERR_JEDEC_DEVICE, reason); }

enum { ZERO, ONE, PRODUCT };

/* One logic cell has ten product rows: 0 is XORed with the sum of 1-3,
 * 4 clocks or opens a latch, 5 presets and 6 clears (both active low),
 * 7 and 8 are the cell's two shareable expanders, 9 enables its pad.
 * Each LAB array reads 16 cell feedbacks (columns 31 - 2 * cell true,
 * one below complement), the dedicated inputs, the 32 expanders and 24
 * PIA lines (true and complement each). */
typedef struct {
    sim_equations_t *e;
    const layout_t *d;
    const unsigned char *bits;
    unsigned w, inputs, expanders, lines;
    unsigned cell[12][16], expand[12][16][2], out[12][16];
    unsigned char kind[12][16][10], active[12][16], global[12];
} array_t;

static const unsigned char *row(const array_t *a, unsigned lab, unsigned i, unsigned t)
{
    return a->bits + ((lab * 16 + i) * 10 + t) * a->w;
}

static unsigned port(sim_equations_t *e, unsigned pin, int role, int driven)
{
    char name[16];
    snprintf(name, sizeof(name), "P%u", pin);
    return eq_signal(e, name, driven ? "io" : "", pin, role, 0, 0);
}

static unsigned cell_signal(const array_t *a, unsigned lab, unsigned i)
{
    if (!a->active[lab][i]) bad("MAX 5000 feedback from an unused cell");
    return a->cell[lab][i];
}

/* The source the PIA connects to line l of a LAB. */
static sim_eq_literal_t line(const array_t *a, unsigned lab, unsigned l)
{
    const layout_t *d = a->d;
    unsigned n = pia_sources(d), found = 0, s = 0;
    const unsigned char *b = a->bits + pia_base(d) + ((d->labs - 1 - lab) * 24 + l) * n;
    for (unsigned i = 0; i < n; i++)
        if (!b[i]) found++, s = i;
    if (found != 1) bad(found ? "MAX 5000 PIA line with several sources" : "unconnected MAX 5000 PIA line");
    unsigned src = d->pia[s], from = src >> 5 & 15, i = src & 15;
    if (src & 16) {
        unsigned pin = pad(d, from, i);
        if (!pin) bad("MAX 5000 PIA reads an unbonded pad");
        return (sim_eq_literal_t){port(a->e, pin, SIM_EQ_INPUT, a->active[from][i]), (src >> 15) & 1};
    }
    return (sim_eq_literal_t){cell_signal(a, from, i), (src >> 15) & 1};
}

static sim_eq_literal_t source(const array_t *a, unsigned lab, unsigned col)
{
    unsigned neg = !(col & 1);
    if (col < 32) return (sim_eq_literal_t){cell_signal(a, lab, 15 - col / 2), (unsigned char)neg};
    col -= 32;
    if (col < a->inputs)
        return (sim_eq_literal_t){port(a->e, a->d->input[col / 2], SIM_EQ_INPUT, 0), (unsigned char)neg};
    col -= a->inputs;
    if (col < a->expanders) return (sim_eq_literal_t){a->expand[lab][15 - col / 2][col % 2], 0};
    sim_eq_literal_t lit = line(a, lab, (col - a->expanders) / 2);
    lit.negated ^= (unsigned char)neg;
    return lit;
}

static void product(array_t *a, unsigned lab, unsigned i, unsigned t, sim_eq_equation_t *q,
                    int group)
{
    if (a->kind[lab][i][t] == ZERO) return;
    const unsigned char *b = row(a, lab, i, t);
    sim_eq_literal_t lit[152];
    unsigned n = 0;
    for (unsigned k = 0; k < a->w; k++)
        if (!b[k]) lit[n++] = source(a, lab, k);
    eq_add_term(a->e, q, group, lit, n, 0);
}

static void cell(array_t *a, unsigned lab, unsigned i)
{
    sim_equations_t *e = a->e;
    unsigned id = a->cell[lab][i];
    const unsigned char *kind = a->kind[lab][i];
    for (unsigned j = 0; j < 2; j++) {
        sim_eq_equation_t *x = eq_equation(e, a->expand[lab][i][j], "");
        x->negated = 1;
        product(a, lab, i, 7 + j, x, 0);
    }
    if (!a->active[lab][i]) return;
    int reg = kind[5] != ZERO;
    int latch = !reg && kind[4] != ONE;
    if (reg != (kind[6] != ZERO)) bad("inconsistent MAX 5000 storage controls");
    sim_eq_equation_t *q = eq_equation(e, id, reg ? "d" : latch ? "l" : "");
    if (latch) {
        e->signals[id].initial = SIM_SEQ_X;
        snprintf(q->comment, sizeof(q->comment), "initial Q unknown");
    }
    q->ngroups = 2;
    for (unsigned t = 1; t <= 3; t++)
        product(a, lab, i, t, q, 0);
    product(a, lab, i, 0, q, 1);
    if (reg || latch) {
        q = eq_equation(e, id, reg ? "ck" : "le");
        if (kind[4] == ZERO) {
            if (!a->global[lab]) bad("MAX 5000 storage has no clock");
            sim_eq_literal_t clock = {port(e, a->d->input[a->d->clock], SIM_EQ_INPUT, 0), 0};
            eq_add_term(e, q, 0, &clock, 1, 0);
        } else {
            if (a->global[lab]) bad("MAX 5000 has both local and global clocks");
            product(a, lab, i, 4, q, 0);
        }
        for (unsigned t = 5; reg && t <= 6; t++) {
            if (kind[t] == ONE) continue;
            q = eq_equation(e, id, t == 5 ? "ap" : "ar");
            q->negated = 1;
            product(a, lab, i, t, q, 0);
        }
    }
    if (!a->out[lab][i]) return;
    sim_eq_literal_t data = {id, 0};
    eq_add_term(e, eq_equation(e, a->out[lab][i], ""), 0, &data, 1, 0);
    if (kind[9] != ONE) product(a, lab, i, 9, eq_equation(e, a->out[lab][i], "oe"), 0);
}

int max5lab_decode(sim_equations_t *e, const char *forced, const char *header,
                   const unsigned char *bits, unsigned count)
{
    const part_t *p = identify(header);
    if (!p) return 0;
    const layout_t *d = p->layout;
    if ((*forced && identify(forced) != p) || count != total(d))
        bad("MAX 5000 LAB package mismatch");
    e->npins = d->pins;
    snprintf(e->device, sizeof(e->device), "%s", p->name);
    array_t a = {0};
    a.e = e;
    a.d = d;
    a.bits = bits;
    a.w = width(d);
    a.inputs = extended(d) ? 40 : 16;
    a.expanders = 32;
    unsigned outputs = 0;
    for (unsigned lab = 0; lab < d->labs; lab++) {
        const unsigned char *mode = bits + clock_base(d) + lab * a.w;
        a.global[lab] = !mode[0];
        if (memchr(mode, !mode[0], a.w)) bad("MAX 5000 clock mode fuses disagree");
        for (unsigned i = 0; i < 16; i++) {
            char name[24];
            snprintf(name, sizeof(name), "Plane%u_%u", 1 + lab, 1 + i);
            a.cell[lab][i] = eq_signal(e, name, "", 0, SIM_EQ_NODE, 0, 0);
            for (unsigned t = 0; t < 2; t++) {
                snprintf(name, sizeof(name), "Exp%u_%u_%u", 1 + lab, 1 + i, t);
                a.expand[lab][i][t] = eq_signal(e, name, "", 0, SIM_EQ_NODE, 0, 0);
            }
            for (unsigned t = 0; t < 10; t++) {
                const unsigned char *b = row(&a, lab, i, t);
                int zeros = memchr(b, 0, a.w) != NULL, ones = memchr(b, 1, a.w) != NULL;
                a.kind[lab][i][t] = !ones ? ZERO : !zeros ? ONE : PRODUCT;
                if (t < 7 && zeros) a.active[lab][i] = 1;
            }
            unsigned pin = pad(d, lab, i);
            if (!pin && a.kind[lab][i][9] != ONE) bad("MAX 5000 enable without a pad");
            if (pin && a.active[lab][i]) {
                a.out[lab][i] = port(e, pin, SIM_EQ_OUTPUT, 0);
                outputs++;
            }
        }
    }
    /* Every programmed PIA line must select one bonded pad or used cell. */
    for (unsigned lab = 0; lab < d->labs; lab++)
        for (unsigned l = 0; l < 24; l++)
            if (memchr(bits + pia_base(d) + ((d->labs - 1 - lab) * 24 + l) * pia_sources(d), 0,
                       pia_sources(d)))
                line(&a, lab, l);
    for (unsigned lab = 0; lab < d->labs; lab++)
        for (unsigned i = 0; i < 16; i++)
            cell(&a, lab, i);
    if (!outputs) bad("no active MAX 5000 LAB outputs");
    return 1;
}
