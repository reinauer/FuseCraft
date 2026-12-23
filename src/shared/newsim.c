/*
 * newsim.c - the New Simulation wizard's reading of a CUPL design, see
 * newdesign.h.
 *
 * The wizard does not compile the design: it looks for the header
 * statements, the FIELD, PIN, PINNODE and NODE declarations and the
 * outputs that equations, SEQUENCE, TABLE, state machine OUT and the
 * parameters functions assign drive. It was written with regular
 * expressions (Qt's QRegularExpression, which is PCRE2 matching UTF-16
 * text); each pattern is matched here as PCRE2 matched it, backtracking
 * included, so the wizard lists the same signals as before. The pattern of
 * each matcher is in the comment above it. \s, \d and \b are ASCII (PCRE2
 * without Unicode properties); case-insensitive patterns match letters as
 * PCRE2 does in UTF mode (so [A-Za-z] also takes U+017F and U+212A); names
 * are compared lowercased as QString::toLower() does and trimmed as
 * QString::trimmed() does.
 */
#include "newdesign.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The most signals a FIELD, PIN list or range is expanded to: the IDE's
 * parser expanded any range, which ran out of memory on a huge one. */
#define MAX_EXPANDED 1000000

/* -------------------------------------------------------------------------
 * Unicode: UTF-8 code points, Qt's lowercase and PCRE2's caseless matching
 * ------------------------------------------------------------------------- */

/* Code points start..end (every stride-th) map to code point + delta. */
struct case_range {
    unsigned start, end;
    int stride, delta;
};

/* QString::toLower() of single code points (Qt 6.12, Unicode 16), other
 * than U+0130, which lowercases to "i̇". */
static const struct case_range lower_ranges[] = {
    {0x41, 0x5A, 1, 32}, {0xC0, 0xD6, 1, 32}, {0xD8, 0xDE, 1, 32}, {0x100, 0x12E, 2, 1},
    {0x132, 0x136, 2, 1}, {0x139, 0x147, 2, 1}, {0x14A, 0x176, 2, 1}, {0x178, 0x178, 1, -121},
    {0x179, 0x17D, 2, 1}, {0x181, 0x181, 1, 210}, {0x182, 0x184, 2, 1}, {0x186, 0x186, 1, 206},
    {0x187, 0x187, 1, 1}, {0x189, 0x18A, 1, 205}, {0x18B, 0x18B, 1, 1}, {0x18E, 0x18E, 1, 79},
    {0x18F, 0x18F, 1, 202}, {0x190, 0x190, 1, 203}, {0x191, 0x191, 1, 1}, {0x193, 0x193, 1, 205},
    {0x194, 0x194, 1, 207}, {0x196, 0x196, 1, 211}, {0x197, 0x197, 1, 209}, {0x198, 0x198, 1, 1},
    {0x19C, 0x19C, 1, 211}, {0x19D, 0x19D, 1, 213}, {0x19F, 0x19F, 1, 214}, {0x1A0, 0x1A4, 2, 1},
    {0x1A6, 0x1A6, 1, 218}, {0x1A7, 0x1A7, 1, 1}, {0x1A9, 0x1A9, 1, 218}, {0x1AC, 0x1AC, 1, 1},
    {0x1AE, 0x1AE, 1, 218}, {0x1AF, 0x1AF, 1, 1}, {0x1B1, 0x1B2, 1, 217}, {0x1B3, 0x1B5, 2, 1},
    {0x1B7, 0x1B7, 1, 219}, {0x1B8, 0x1B8, 1, 1}, {0x1BC, 0x1BC, 1, 1}, {0x1C4, 0x1C4, 1, 2},
    {0x1C5, 0x1C5, 1, 1}, {0x1C7, 0x1C7, 1, 2}, {0x1C8, 0x1C8, 1, 1}, {0x1CA, 0x1CA, 1, 2},
    {0x1CB, 0x1DB, 2, 1}, {0x1DE, 0x1EE, 2, 1}, {0x1F1, 0x1F1, 1, 2}, {0x1F2, 0x1F4, 2, 1},
    {0x1F6, 0x1F6, 1, -97}, {0x1F7, 0x1F7, 1, -56}, {0x1F8, 0x21E, 2, 1}, {0x220, 0x220, 1, -130},
    {0x222, 0x232, 2, 1}, {0x23A, 0x23A, 1, 10795}, {0x23B, 0x23B, 1, 1}, {0x23D, 0x23D, 1, -163},
    {0x23E, 0x23E, 1, 10792}, {0x241, 0x241, 1, 1}, {0x243, 0x243, 1, -195}, {0x244, 0x244, 1, 69},
    {0x245, 0x245, 1, 71}, {0x246, 0x24E, 2, 1}, {0x370, 0x372, 2, 1}, {0x376, 0x376, 1, 1},
    {0x37F, 0x37F, 1, 116}, {0x386, 0x386, 1, 38}, {0x388, 0x38A, 1, 37}, {0x38C, 0x38C, 1, 64},
    {0x38E, 0x38F, 1, 63}, {0x391, 0x3A1, 1, 32}, {0x3A3, 0x3AB, 1, 32}, {0x3CF, 0x3CF, 1, 8},
    {0x3D8, 0x3EE, 2, 1}, {0x3F4, 0x3F4, 1, -60}, {0x3F7, 0x3F7, 1, 1}, {0x3F9, 0x3F9, 1, -7},
    {0x3FA, 0x3FA, 1, 1}, {0x3FD, 0x3FF, 1, -130}, {0x400, 0x40F, 1, 80}, {0x410, 0x42F, 1, 32},
    {0x460, 0x480, 2, 1}, {0x48A, 0x4BE, 2, 1}, {0x4C0, 0x4C0, 1, 15}, {0x4C1, 0x4CD, 2, 1},
    {0x4D0, 0x52E, 2, 1}, {0x531, 0x556, 1, 48}, {0x10A0, 0x10C5, 1, 7264},
    {0x10C7, 0x10C7, 1, 7264}, {0x10CD, 0x10CD, 1, 7264}, {0x13A0, 0x13EF, 1, 38864},
    {0x13F0, 0x13F5, 1, 8}, {0x1C89, 0x1C89, 1, 1}, {0x1C90, 0x1CBA, 1, -3008},
    {0x1CBD, 0x1CBF, 1, -3008}, {0x1E00, 0x1E94, 2, 1}, {0x1E9E, 0x1E9E, 1, -7615},
    {0x1EA0, 0x1EFE, 2, 1}, {0x1F08, 0x1F0F, 1, -8}, {0x1F18, 0x1F1D, 1, -8},
    {0x1F28, 0x1F2F, 1, -8}, {0x1F38, 0x1F3F, 1, -8}, {0x1F48, 0x1F4D, 1, -8},
    {0x1F59, 0x1F5F, 2, -8}, {0x1F68, 0x1F6F, 1, -8}, {0x1F88, 0x1F8F, 1, -8},
    {0x1F98, 0x1F9F, 1, -8}, {0x1FA8, 0x1FAF, 1, -8}, {0x1FB8, 0x1FB9, 1, -8},
    {0x1FBA, 0x1FBB, 1, -74}, {0x1FBC, 0x1FBC, 1, -9}, {0x1FC8, 0x1FCB, 1, -86},
    {0x1FCC, 0x1FCC, 1, -9}, {0x1FD8, 0x1FD9, 1, -8}, {0x1FDA, 0x1FDB, 1, -100},
    {0x1FE8, 0x1FE9, 1, -8}, {0x1FEA, 0x1FEB, 1, -112}, {0x1FEC, 0x1FEC, 1, -7},
    {0x1FF8, 0x1FF9, 1, -128}, {0x1FFA, 0x1FFB, 1, -126}, {0x1FFC, 0x1FFC, 1, -9},
    {0x2126, 0x2126, 1, -7517}, {0x212A, 0x212A, 1, -8383}, {0x212B, 0x212B, 1, -8262},
    {0x2132, 0x2132, 1, 28}, {0x2160, 0x216F, 1, 16}, {0x2183, 0x2183, 1, 1},
    {0x24B6, 0x24CF, 1, 26}, {0x2C00, 0x2C2F, 1, 48}, {0x2C60, 0x2C60, 1, 1},
    {0x2C62, 0x2C62, 1, -10743}, {0x2C63, 0x2C63, 1, -3814}, {0x2C64, 0x2C64, 1, -10727},
    {0x2C67, 0x2C6B, 2, 1}, {0x2C6D, 0x2C6D, 1, -10780}, {0x2C6E, 0x2C6E, 1, -10749},
    {0x2C6F, 0x2C6F, 1, -10783}, {0x2C70, 0x2C70, 1, -10782}, {0x2C72, 0x2C72, 1, 1},
    {0x2C75, 0x2C75, 1, 1}, {0x2C7E, 0x2C7F, 1, -10815}, {0x2C80, 0x2CE2, 2, 1},
    {0x2CEB, 0x2CED, 2, 1}, {0x2CF2, 0x2CF2, 1, 1}, {0xA640, 0xA66C, 2, 1}, {0xA680, 0xA69A, 2, 1},
    {0xA722, 0xA72E, 2, 1}, {0xA732, 0xA76E, 2, 1}, {0xA779, 0xA77B, 2, 1},
    {0xA77D, 0xA77D, 1, -35332}, {0xA77E, 0xA786, 2, 1}, {0xA78B, 0xA78B, 1, 1},
    {0xA78D, 0xA78D, 1, -42280}, {0xA790, 0xA792, 2, 1}, {0xA796, 0xA7A8, 2, 1},
    {0xA7AA, 0xA7AA, 1, -42308}, {0xA7AB, 0xA7AB, 1, -42319}, {0xA7AC, 0xA7AC, 1, -42315},
    {0xA7AD, 0xA7AD, 1, -42305}, {0xA7AE, 0xA7AE, 1, -42308}, {0xA7B0, 0xA7B0, 1, -42258},
    {0xA7B1, 0xA7B1, 1, -42282}, {0xA7B2, 0xA7B2, 1, -42261}, {0xA7B3, 0xA7B3, 1, 928},
    {0xA7B4, 0xA7C2, 2, 1}, {0xA7C4, 0xA7C4, 1, -48}, {0xA7C5, 0xA7C5, 1, -42307},
    {0xA7C6, 0xA7C6, 1, -35384}, {0xA7C7, 0xA7C9, 2, 1}, {0xA7CB, 0xA7CB, 1, -42343},
    {0xA7CC, 0xA7DA, 2, 1}, {0xA7DC, 0xA7DC, 1, -42561}, {0xA7F5, 0xA7F5, 1, 1},
    {0xFF21, 0xFF3A, 1, 32}, {0x10400, 0x10427, 1, 40}, {0x104B0, 0x104D3, 1, 40},
    {0x10570, 0x1057A, 1, 39}, {0x1057C, 0x1058A, 1, 39}, {0x1058C, 0x10592, 1, 39},
    {0x10594, 0x10595, 1, 39}, {0x10C80, 0x10CB2, 1, 64}, {0x10D50, 0x10D65, 1, 32},
    {0x118A0, 0x118BF, 1, 32}, {0x16E40, 0x16E5F, 1, 32}, {0x16EA0, 0x16EB8, 1, 27},
    {0x1E900, 0x1E921, 1, 34},
};

/* The characters a case-insensitive QRegularExpression matches alike:
 * each maps to the lowest code point of its set (Qt 6.12's PCRE2). */
static const struct case_range caseless_ranges[] = {
    {0x61, 0x7A, 1, -32}, {0xE0, 0xF6, 1, -32}, {0xF8, 0xFE, 1, -32}, {0x101, 0x12F, 2, -1},
    {0x133, 0x137, 2, -1}, {0x13A, 0x148, 2, -1}, {0x14B, 0x177, 2, -1}, {0x178, 0x178, 1, -121},
    {0x17A, 0x17E, 2, -1}, {0x17F, 0x17F, 1, -300}, {0x183, 0x185, 2, -1}, {0x188, 0x188, 1, -1},
    {0x18C, 0x18C, 1, -1}, {0x192, 0x192, 1, -1}, {0x199, 0x199, 1, -1}, {0x1A1, 0x1A5, 2, -1},
    {0x1A8, 0x1A8, 1, -1}, {0x1AD, 0x1AD, 1, -1}, {0x1B0, 0x1B0, 1, -1}, {0x1B4, 0x1B6, 2, -1},
    {0x1B9, 0x1B9, 1, -1}, {0x1BD, 0x1BD, 1, -1}, {0x1C5, 0x1C5, 1, -1}, {0x1C6, 0x1C6, 1, -2},
    {0x1C8, 0x1C8, 1, -1}, {0x1C9, 0x1C9, 1, -2}, {0x1CB, 0x1CB, 1, -1}, {0x1CC, 0x1CC, 1, -2},
    {0x1CE, 0x1DC, 2, -1}, {0x1DD, 0x1DD, 1, -79}, {0x1DF, 0x1EF, 2, -1}, {0x1F2, 0x1F2, 1, -1},
    {0x1F3, 0x1F3, 1, -2}, {0x1F5, 0x1F5, 1, -1}, {0x1F6, 0x1F6, 1, -97}, {0x1F7, 0x1F7, 1, -56},
    {0x1F9, 0x21F, 2, -1}, {0x220, 0x220, 1, -130}, {0x223, 0x233, 2, -1}, {0x23C, 0x23C, 1, -1},
    {0x23D, 0x23D, 1, -163}, {0x242, 0x242, 1, -1}, {0x243, 0x243, 1, -195}, {0x247, 0x24F, 2, -1},
    {0x253, 0x253, 1, -210}, {0x254, 0x254, 1, -206}, {0x256, 0x257, 1, -205},
    {0x259, 0x259, 1, -202}, {0x25B, 0x25B, 1, -203}, {0x260, 0x260, 1, -205},
    {0x263, 0x263, 1, -207}, {0x268, 0x268, 1, -209}, {0x269, 0x269, 1, -211},
    {0x26F, 0x26F, 1, -211}, {0x272, 0x272, 1, -213}, {0x275, 0x275, 1, -214},
    {0x280, 0x280, 1, -218}, {0x283, 0x283, 1, -218}, {0x288, 0x288, 1, -218},
    {0x289, 0x289, 1, -69}, {0x28A, 0x28B, 1, -217}, {0x28C, 0x28C, 1, -71},
    {0x292, 0x292, 1, -219}, {0x371, 0x373, 2, -1}, {0x377, 0x377, 1, -1}, {0x399, 0x399, 1, -84},
    {0x39C, 0x39C, 1, -743}, {0x3AC, 0x3AC, 1, -38}, {0x3AD, 0x3AF, 1, -37},
    {0x3B1, 0x3B8, 1, -32}, {0x3B9, 0x3B9, 1, -116}, {0x3BA, 0x3BB, 1, -32},
    {0x3BC, 0x3BC, 1, -775}, {0x3BD, 0x3C1, 1, -32}, {0x3C2, 0x3C2, 1, -31},
    {0x3C3, 0x3CB, 1, -32}, {0x3CC, 0x3CC, 1, -64}, {0x3CD, 0x3CE, 1, -63}, {0x3D0, 0x3D0, 1, -62},
    {0x3D1, 0x3D1, 1, -57}, {0x3D5, 0x3D5, 1, -47}, {0x3D6, 0x3D6, 1, -54}, {0x3D7, 0x3D7, 1, -8},
    {0x3D9, 0x3EF, 2, -1}, {0x3F0, 0x3F0, 1, -86}, {0x3F1, 0x3F1, 1, -80}, {0x3F3, 0x3F3, 1, -116},
    {0x3F4, 0x3F4, 1, -92}, {0x3F5, 0x3F5, 1, -96}, {0x3F8, 0x3F8, 1, -1}, {0x3F9, 0x3F9, 1, -7},
    {0x3FB, 0x3FB, 1, -1}, {0x3FD, 0x3FF, 1, -130}, {0x430, 0x44F, 1, -32}, {0x450, 0x45F, 1, -80},
    {0x461, 0x481, 2, -1}, {0x48B, 0x4BF, 2, -1}, {0x4C2, 0x4CE, 2, -1}, {0x4CF, 0x4CF, 1, -15},
    {0x4D1, 0x52F, 2, -1}, {0x561, 0x586, 1, -48}, {0x13F8, 0x13FD, 1, -8},
    {0x1C80, 0x1C80, 1, -6254}, {0x1C81, 0x1C81, 1, -6253}, {0x1C82, 0x1C82, 1, -6244},
    {0x1C83, 0x1C84, 1, -6242}, {0x1C85, 0x1C85, 1, -6243}, {0x1C86, 0x1C86, 1, -6236},
    {0x1C87, 0x1C87, 1, -6181}, {0x1C8A, 0x1C8A, 1, -1}, {0x1C90, 0x1CBA, 1, -3008},
    {0x1CBD, 0x1CBF, 1, -3008}, {0x1E01, 0x1E95, 2, -1}, {0x1E9B, 0x1E9B, 1, -59},
    {0x1E9E, 0x1E9E, 1, -7615}, {0x1EA1, 0x1EFF, 2, -1}, {0x1F08, 0x1F0F, 1, -8},
    {0x1F18, 0x1F1D, 1, -8}, {0x1F28, 0x1F2F, 1, -8}, {0x1F38, 0x1F3F, 1, -8},
    {0x1F48, 0x1F4D, 1, -8}, {0x1F59, 0x1F5F, 2, -8}, {0x1F68, 0x1F6F, 1, -8},
    {0x1F88, 0x1F8F, 1, -8}, {0x1F98, 0x1F9F, 1, -8}, {0x1FA8, 0x1FAF, 1, -8},
    {0x1FB8, 0x1FB9, 1, -8}, {0x1FBA, 0x1FBB, 1, -74}, {0x1FBC, 0x1FBC, 1, -9},
    {0x1FBE, 0x1FBE, 1, -7289}, {0x1FC8, 0x1FCB, 1, -86}, {0x1FCC, 0x1FCC, 1, -9},
    {0x1FD3, 0x1FD3, 1, -7235}, {0x1FD8, 0x1FD9, 1, -8}, {0x1FDA, 0x1FDB, 1, -100},
    {0x1FE3, 0x1FE3, 1, -7219}, {0x1FE8, 0x1FE9, 1, -8}, {0x1FEA, 0x1FEB, 1, -112},
    {0x1FEC, 0x1FEC, 1, -7}, {0x1FF8, 0x1FF9, 1, -128}, {0x1FFA, 0x1FFB, 1, -126},
    {0x1FFC, 0x1FFC, 1, -9}, {0x2126, 0x2126, 1, -7549}, {0x212A, 0x212A, 1, -8415},
    {0x212B, 0x212B, 1, -8294}, {0x214E, 0x214E, 1, -28}, {0x2170, 0x217F, 1, -16},
    {0x2184, 0x2184, 1, -1}, {0x24D0, 0x24E9, 1, -26}, {0x2C30, 0x2C5F, 1, -48},
    {0x2C61, 0x2C61, 1, -1}, {0x2C62, 0x2C62, 1, -10743}, {0x2C63, 0x2C63, 1, -3814},
    {0x2C64, 0x2C64, 1, -10727}, {0x2C65, 0x2C65, 1, -10795}, {0x2C66, 0x2C66, 1, -10792},
    {0x2C68, 0x2C6C, 2, -1}, {0x2C6D, 0x2C6D, 1, -10780}, {0x2C6E, 0x2C6E, 1, -10749},
    {0x2C6F, 0x2C6F, 1, -10783}, {0x2C70, 0x2C70, 1, -10782}, {0x2C73, 0x2C73, 1, -1},
    {0x2C76, 0x2C76, 1, -1}, {0x2C7E, 0x2C7F, 1, -10815}, {0x2C81, 0x2CE3, 2, -1},
    {0x2CEC, 0x2CEE, 2, -1}, {0x2CF3, 0x2CF3, 1, -1}, {0x2D00, 0x2D25, 1, -7264},
    {0x2D27, 0x2D27, 1, -7264}, {0x2D2D, 0x2D2D, 1, -7264}, {0xA641, 0xA649, 2, -1},
    {0xA64A, 0xA64A, 1, -35266}, {0xA64B, 0xA64B, 1, -35267}, {0xA64D, 0xA66D, 2, -1},
    {0xA681, 0xA69B, 2, -1}, {0xA723, 0xA72F, 2, -1}, {0xA733, 0xA76F, 2, -1},
    {0xA77A, 0xA77C, 2, -1}, {0xA77D, 0xA77D, 1, -35332}, {0xA77F, 0xA787, 2, -1},
    {0xA78C, 0xA78C, 1, -1}, {0xA78D, 0xA78D, 1, -42280}, {0xA791, 0xA793, 2, -1},
    {0xA797, 0xA7A9, 2, -1}, {0xA7AA, 0xA7AA, 1, -42308}, {0xA7AB, 0xA7AB, 1, -42319},
    {0xA7AC, 0xA7AC, 1, -42315}, {0xA7AD, 0xA7AD, 1, -42305}, {0xA7AE, 0xA7AE, 1, -42308},
    {0xA7B0, 0xA7B0, 1, -42258}, {0xA7B1, 0xA7B1, 1, -42282}, {0xA7B2, 0xA7B2, 1, -42261},
    {0xA7B5, 0xA7C3, 2, -1}, {0xA7C4, 0xA7C4, 1, -48}, {0xA7C5, 0xA7C5, 1, -42307},
    {0xA7C6, 0xA7C6, 1, -35384}, {0xA7C8, 0xA7CA, 2, -1}, {0xA7CB, 0xA7CB, 1, -42343},
    {0xA7CD, 0xA7DB, 2, -1}, {0xA7DC, 0xA7DC, 1, -42561}, {0xA7F6, 0xA7F6, 1, -1},
    {0xAB53, 0xAB53, 1, -928}, {0xAB70, 0xABBF, 1, -38864}, {0xFB06, 0xFB06, 1, -1},
    {0xFF41, 0xFF5A, 1, -32}, {0x10428, 0x1044F, 1, -40}, {0x104D8, 0x104FB, 1, -40},
    {0x10597, 0x105A1, 1, -39}, {0x105A3, 0x105B1, 1, -39}, {0x105B3, 0x105B9, 1, -39},
    {0x105BB, 0x105BC, 1, -39}, {0x10CC0, 0x10CF2, 1, -64}, {0x10D70, 0x10D85, 1, -32},
    {0x118C0, 0x118DF, 1, -32}, {0x16E60, 0x16E7F, 1, -32}, {0x16EBB, 0x16ED3, 1, -27},
    {0x1E922, 0x1E943, 1, -34},
};

static unsigned case_map(const struct case_range *t, size_t n, unsigned c)
{
    size_t lo = 0, hi = n;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (t[mid].start <= c) lo = mid + 1;
        else hi = mid;
    }
    if (lo == 0) return c;
    t += lo - 1;
    if (c > t->end || (c - t->start) % (unsigned)t->stride != 0) return c;
    return (unsigned)((int)c + t->delta);
}

static unsigned lower_cp(unsigned c)
{
    return case_map(lower_ranges, sizeof(lower_ranges) / sizeof(lower_ranges[0]), c);
}

static unsigned caseless_cp(unsigned c)
{
    return case_map(caseless_ranges, sizeof(caseless_ranges) / sizeof(caseless_ranges[0]), c);
}

/* The code point at s[i] (i < n) and its length in bytes. A byte that
 * starts no valid sequence is a code point of its own (U+FFFD). */
static unsigned decode(const char *s, size_t n, size_t i, size_t *len)
{
    const unsigned char *u = (const unsigned char *)s + i;
    const size_t left = n - i;
    unsigned c;
    size_t k, need;
    if (u[0] < 0x80) {
        *len = 1;
        return u[0];
    }
    if (u[0] >= 0xc2 && u[0] <= 0xdf) {
        need = 2;
        c = u[0] & 0x1fu;
    } else if (u[0] >= 0xe0 && u[0] <= 0xef) {
        need = 3;
        c = u[0] & 0x0fu;
    } else if (u[0] >= 0xf0 && u[0] <= 0xf4) {
        need = 4;
        c = u[0] & 0x07u;
    } else {
        *len = 1;
        return 0xfffd;
    }
    if (left < need) {
        *len = 1;
        return 0xfffd;
    }
    for (k = 1; k < need; k++) {
        if ((u[k] & 0xc0) != 0x80) {
            *len = 1;
            return 0xfffd;
        }
        c = (c << 6) | (u[k] & 0x3fu);
    }
    if ((need == 3 && (c < 0x800 || (c >= 0xd800 && c < 0xe000))) ||
        (need == 4 && (c < 0x10000 || c > 0x10ffff))) {
        *len = 1;
        return 0xfffd;
    }
    *len = need;
    return c;
}

static size_t encode(unsigned c, char *out)
{
    if (c < 0x80) {
        out[0] = (char)c;
        return 1;
    }
    if (c < 0x800) {
        out[0] = (char)(0xc0 | (c >> 6));
        out[1] = (char)(0x80 | (c & 0x3f));
        return 2;
    }
    if (c < 0x10000) {
        out[0] = (char)(0xe0 | (c >> 12));
        out[1] = (char)(0x80 | ((c >> 6) & 0x3f));
        out[2] = (char)(0x80 | (c & 0x3f));
        return 3;
    }
    out[0] = (char)(0xf0 | (c >> 18));
    out[1] = (char)(0x80 | ((c >> 12) & 0x3f));
    out[2] = (char)(0x80 | ((c >> 6) & 0x3f));
    out[3] = (char)(0x80 | (c & 0x3f));
    return 4;
}

/* QChar::isSpace() */
static int qt_space(unsigned c)
{
    return (c >= 9 && c <= 13) || c == ' ' || c == 0x85 || c == 0xa0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029 || c == 0x202f ||
           c == 0x205f || c == 0x3000;
}

/* \s */
static int re_space(char c)
{
    return c == ' ' || (c >= 9 && c <= 13);
}

static int is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static int ascii_letter(unsigned c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/* \w, for \b */
static int is_word(char c)
{
    return ascii_letter((unsigned char)c) || is_digit(c) || c == '_';
}

/* [A-Za-z] in a case-insensitive pattern */
static int letter_ci(unsigned c)
{
    return ascii_letter(c) || c == 0x17f || c == 0x212a;
}

/* [A-Za-z_$] and [A-Za-z0-9_$], case-insensitive or not */
static int ident_start(unsigned c, int ci)
{
    return (ci ? letter_ci(c) : ascii_letter(c)) || c == '_' || c == '$';
}

static int ident_char(unsigned c, int ci)
{
    return ident_start(c, ci) || (c >= '0' && c <= '9');
}

/* -------------------------------------------------------------------------
 * Strings
 * ------------------------------------------------------------------------- */

struct text {
    const char *s;
    size_t n;
};

struct strlist {
    char **items;
    int count, cap;
    int failed;
};

static char *dup_n(const char *s, size_t n)
{
    char *p = (char *)malloc(n + 1);
    if (!p) return NULL;
    if (n) memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

static void list_add_owned(struct strlist *l, char *s)
{
    if (l->failed || !s) {
        free(s);
        l->failed = 1;
        return;
    }
    if (l->count >= MAX_EXPANDED) {
        free(s);
        l->failed = 1;
        return;
    }
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 8;
        char **p = (char **)realloc(l->items, (size_t)cap * sizeof(char *));
        if (!p) {
            free(s);
            l->failed = 1;
            return;
        }
        l->items = p;
        l->cap = cap;
    }
    l->items[l->count++] = s;
}

static void list_add(struct strlist *l, const char *s, size_t n)
{
    list_add_owned(l, dup_n(s, n));
}

static void list_free(struct strlist *l)
{
    for (int i = 0; i < l->count; i++) free(l->items[i]);
    free(l->items);
    memset(l, 0, sizeof(*l));
}

/* QString::trimmed(): the range [*b, *e) without white space at its ends */
static void trim_range(const char *s, size_t *b, size_t *e)
{
    while (*b < *e) {
        size_t len;
        const unsigned c = decode(s, *e, *b, &len);
        if (!qt_space(c)) break;
        *b += len;
    }
    while (*e > *b) {
        size_t start = *e - 1, len;
        unsigned c;
        while (start > *b && ((unsigned char)s[start] & 0xc0) == 0x80 && *e - start < 4) start--;
        c = decode(s, *e, start, &len);
        if (start + len != *e) {
            start = *e - 1;
            c = 0xfffd;
        }
        if (!qt_space(c)) break;
        *e = start;
    }
}

static struct text trimmed(const char *s, size_t n)
{
    size_t b = 0, e = n;
    struct text t;
    trim_range(s, &b, &e);
    t.s = s + b;
    t.n = e - b;
    return t;
}

/* QString::toLower() */
static char *lower_dup(const char *s, size_t n)
{
    char *out = (char *)malloc(n * 2 + 1), *p = out;
    size_t i = 0;
    if (!out) return NULL;
    while (i < n) {
        size_t len;
        unsigned c = decode(s, n, i, &len);
        if (c == 0xfffd && len == 1 && (unsigned char)s[i] >= 0x80) {
            *p++ = s[i];
        } else if (c == 0x130) {
            memcpy(p, "i\xcc\x87", 3);
            p += 3;
        } else {
            p += encode(lower_cp(c), p);
        }
        i += len;
    }
    *p = '\0';
    return out;
}

/* A set of strings (lowercase names). */
struct strset {
    char **slots;
    size_t cap, count;
    int failed;
};

static size_t hash_text(const char *s)
{
    size_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

static int set_contains(const struct strset *set, const char *s)
{
    size_t i;
    if (!set->cap) return 0;
    for (i = hash_text(s) & (set->cap - 1); set->slots[i]; i = (i + 1) & (set->cap - 1)) {
        if (strcmp(set->slots[i], s) == 0) return 1;
    }
    return 0;
}

/* Adds s, which the set takes over (or frees). */
static void set_add_owned(struct strset *set, char *s)
{
    size_t i;
    if (!s) {
        set->failed = 1;
        return;
    }
    if (set_contains(set, s)) {
        free(s);
        return;
    }
    if ((set->count + 1) * 2 > set->cap) {
        size_t cap = set->cap ? set->cap * 2 : 64;
        char **slots = (char **)calloc(cap, sizeof(char *));
        if (!slots) {
            free(s);
            set->failed = 1;
            return;
        }
        for (size_t k = 0; k < set->cap; k++) {
            if (!set->slots[k]) continue;
            for (i = hash_text(set->slots[k]) & (cap - 1); slots[i]; i = (i + 1) & (cap - 1)) {}
            slots[i] = set->slots[k];
        }
        free(set->slots);
        set->slots = slots;
        set->cap = cap;
    }
    for (i = hash_text(s) & (set->cap - 1); set->slots[i]; i = (i + 1) & (set->cap - 1)) {}
    set->slots[i] = s;
    set->count++;
}

static void set_add_lower(struct strset *set, const char *s, size_t n)
{
    set_add_owned(set, lower_dup(s, n));
}

static void set_free(struct strset *set)
{
    for (size_t i = 0; i < set->cap; i++) free(set->slots[i]);
    free(set->slots);
    memset(set, 0, sizeof(*set));
}

/* A number as QString::toInt() reads one: an optional sign and decimal
 * digits that fit an int (the text has no blanks at its ends); else 0. */
static int to_int(const char *s, size_t n)
{
    long long v = 0;
    int negative = 0;
    size_t i = 0;
    if (i < n && (s[i] == '+' || s[i] == '-')) negative = s[i++] == '-';
    if (i == n) return 0;
    for (; i < n; i++) {
        if (!is_digit(s[i])) return 0;
        v = v * 10 + (s[i] - '0');
        if (v > (long long)INT_MAX + 1) return 0;
    }
    if (negative) v = -v;
    if (v > INT_MAX || v < INT_MIN) return 0;
    return (int)v;
}

/* -------------------------------------------------------------------------
 * Matching
 * ------------------------------------------------------------------------- */

/* \b at i */
static int boundary(const struct text *t, size_t i)
{
    const int before = i > 0 && is_word(t->s[i - 1]);
    const int after = i < t->n && is_word(t->s[i]);
    return before != after;
}

/* \s* from i */
static size_t skip_space(const struct text *t, size_t i)
{
    while (i < t->n && re_space(t->s[i])) i++;
    return i;
}

/* The literal lit (UTF-8) at i, case-insensitively; *end is set. */
static int literal_ci(const struct text *t, size_t i, const char *lit, size_t litlen, size_t *end)
{
    size_t k = 0;
    while (k < litlen) {
        size_t a, b;
        unsigned x, y;
        if (i >= t->n) return 0;
        x = decode(lit, litlen, k, &a);
        y = decode(t->s, t->n, i, &b);
        if (x == 0xfffd && a == 1) {
            /* a byte of no valid sequence matches only itself */
            if (b != 1 || lit[k] != t->s[i]) return 0;
        } else if (caseless_cp(x) != caseless_cp(y) || (y == 0xfffd && b == 1 && x != 0xfffd)) {
            return 0;
        }
        k += a;
        i += b;
    }
    *end = i;
    return 1;
}

static int keyword(const struct text *t, size_t i, const char *kw, size_t *end)
{
    return literal_ci(t, i, kw, strlen(kw), end);
}

/* [A-Za-z_$][A-Za-z0-9_$]* at i */
static int identifier(const struct text *t, size_t i, int ci, size_t *end)
{
    size_t len;
    if (i >= t->n || !ident_start(decode(t->s, t->n, i, &len), ci)) return 0;
    i += len;
    while (i < t->n && ident_char(decode(t->s, t->n, i, &len), ci)) i += len;
    *end = i;
    return 1;
}

/* \[[^\]]+\] at i */
static int bracket(const struct text *t, size_t i, size_t *end)
{
    size_t j;
    if (i >= t->n || t->s[i] != '[') return 0;
    for (j = i + 1; j < t->n && t->s[j] != ']'; j++) {}
    if (j == i + 1 || j >= t->n) return 0;
    *end = j + 1;
    return 1;
}

/* (\[[^\]]+\]|[A-Za-z_$][A-Za-z0-9_$]*) at i */
static int list_or_name(const struct text *t, size_t i, size_t *end)
{
    return bracket(t, i, end) || identifier(t, i, 1, end);
}

/* (?:\.[A-Za-z]+)? at i: the end of the extension, or i */
static size_t extension(const struct text *t, size_t i)
{
    size_t len, j;
    if (i >= t->n || t->s[i] != '.' || i + 1 >= t->n) return i;
    j = i + 1;
    if (!letter_ci(decode(t->s, t->n, j, &len))) return i;
    while (j < t->n && letter_ci(decode(t->s, t->n, j, &len))) j += len;
    return j;
}

/* \b<kw>\s+([^;\n]+)\s*; at i */
static int header_at(const struct text *t, size_t i, const char *kw, size_t *cb, size_t *ce)
{
    size_t q, k, c;
    if (!boundary(t, i) || !keyword(t, i, kw, &q)) return 0;
    k = skip_space(t, q);
    /* \s+ gives back white space when [^;\n]+ needs it */
    for (c = k; c > q; c--) {
        size_t e = c, f;
        while (e < t->n && t->s[e] != ';' && t->s[e] != '\n') e++;
        if (e == c) continue;
        f = skip_space(t, e);
        if (f < t->n && t->s[f] == ';') {
            *cb = c;
            *ce = e;
            return 1;
        }
    }
    return 0;
}

/* \bfield\s+([A-Za-z_$][A-Za-z0-9_$]*)\s*=\s*(\[[^\]]+\])\s*; at i */
static int field_at(const struct text *t, size_t i, size_t cap[4], size_t *end)
{
    size_t q, w, e, x;
    if (!boundary(t, i) || !keyword(t, i, "field", &q)) return 0;
    w = skip_space(t, q);
    if (w == q || !identifier(t, w, 1, &e)) return 0;
    x = skip_space(t, e);
    if (x >= t->n || t->s[x] != '=') return 0;
    x = skip_space(t, x + 1);
    cap[0] = w;
    cap[1] = e;
    cap[2] = x;
    if (!bracket(t, x, &e)) return 0;
    cap[3] = e;
    x = skip_space(t, e);
    if (x >= t->n || t->s[x] != ';') return 0;
    *end = x + 1;
    return 1;
}

/* !?(\[[^\]]+\]|[A-Za-z_$][A-Za-z0-9_$]*)(?:\.[A-Za-z]+)?\s*= at r */
static int assigned_at(const struct text *t, size_t r, size_t *cb, size_t *ce, size_t *end)
{
    size_t p = r, e, x;
    if (p < t->n && t->s[p] == '!') p++;
    if (!list_or_name(t, p, &e)) return 0;
    x = skip_space(t, extension(t, e));
    if (x >= t->n || t->s[x] != '=') return 0;
    *cb = p;
    *ce = e;
    *end = x + 1;
    return 1;
}

/* (?:^|[;\{\}])\s*(?:append\s+)?!?(\[[^\]]+\]|[A-Za-z_$][A-Za-z0-9_$]*)(?:\.[A-Za-z]+)?\s*=
 * at i, case-insensitive and multiline */
static int lhs_at(const struct text *t, size_t i, size_t *cb, size_t *ce, size_t *end)
{
    for (int alt = 0; alt < 2; alt++) {
        size_t q, r, a;
        if (alt == 0) {
            if (i > 0 && t->s[i - 1] != '\n') continue;
            q = i;
        } else {
            if (i >= t->n || (t->s[i] != ';' && t->s[i] != '{' && t->s[i] != '}')) continue;
            q = i + 1;
        }
        r = skip_space(t, q);
        if (keyword(t, r, "append", &a)) {
            const size_t w = skip_space(t, a);
            if (w > a && assigned_at(t, w, cb, ce, end)) return 1;
        }
        if (assigned_at(t, r, cb, ce, end)) return 1;
    }
    return 0;
}

/* \bsequence(?:d|jk|rs|t)?\s+(\[[^\]]+\]|[A-Za-z_$][A-Za-z0-9_$]*) at i */
static int sequence_at(const struct text *t, size_t i, size_t *cb, size_t *ce)
{
    static const char *const kinds[] = {"d", "jk", "rs", "t"};
    size_t q, w;
    if (!boundary(t, i) || !keyword(t, i, "sequence", &q)) return 0;
    for (int k = 0; k < 4; k++) {
        size_t s;
        if (keyword(t, q, kinds[k], &s)) {
            q = s;
            break;
        }
    }
    w = skip_space(t, q);
    if (w == q || !list_or_name(t, w, ce)) return 0;
    *cb = w;
    return 1;
}

/* \bout\s+!?([A-Za-z_$][A-Za-z0-9_$]*) at i */
static int out_at(const struct text *t, size_t i, size_t *cb, size_t *ce)
{
    size_t q, w;
    if (!boundary(t, i) || !keyword(t, i, "out", &q)) return 0;
    w = skip_space(t, q);
    if (w == q) return 0;
    if (w < t->n && t->s[w] == '!') w++;
    if (!identifier(t, w, 1, ce)) return 0;
    *cb = w;
    return 1;
}

/* \bfunction\s+([A-Za-z_$][A-Za-z0-9_$]*)\s*\(([^)]*)\)\s*\{([^}]*)\} at i */
static int function_at(const struct text *t, size_t i, size_t cap[6], size_t *end)
{
    size_t q, w, e, x;
    if (!boundary(t, i) || !keyword(t, i, "function", &q)) return 0;
    w = skip_space(t, q);
    if (w == q || !identifier(t, w, 1, &e)) return 0;
    cap[0] = w;
    cap[1] = e;
    x = skip_space(t, e);
    if (x >= t->n || t->s[x] != '(') return 0;
    cap[2] = ++x;
    while (x < t->n && t->s[x] != ')') x++;
    if (x >= t->n) return 0;
    cap[3] = x;
    x = skip_space(t, x + 1);
    if (x >= t->n || t->s[x] != '{') return 0;
    cap[4] = ++x;
    while (x < t->n && t->s[x] != '}') x++;
    if (x >= t->n) return 0;
    cap[5] = x;
    *end = x + 1;
    return 1;
}

/* !?<name>(?:\.[A-Za-z]+)?\s*=(?![=>]) at r */
static int assignment_from(const struct text *body, size_t r, const struct text *name)
{
    for (int bang = 1; bang >= 0; bang--) {
        size_t p = r, e, x;
        if (bang) {
            if (p >= body->n || body->s[p] != '!') continue;
            p++;
        }
        if (!literal_ci(body, p, name->s, name->n, &e)) continue;
        x = skip_space(body, extension(body, e));
        if (x >= body->n || body->s[x] != '=') continue;
        if (x + 1 < body->n && (body->s[x + 1] == '=' || body->s[x + 1] == '>')) continue;
        return 1;
    }
    return 0;
}

/* Whether a function body assigns its parameter:
 * (?:^|[;{\s])!?<name>(?:\.[A-Za-z]+)?\s*=(?![=>]), case-insensitive */
static int assigns(const struct text *body, const struct text *name)
{
    if (assignment_from(body, 0, name)) return 1;
    for (size_t p = 0; p < body->n; p++) {
        const char c = body->s[p];
        if ((c == ';' || c == '{' || re_space(c)) && assignment_from(body, p + 1, name)) return 1;
    }
    return 0;
}

/* \b<name>\s*\(([^)]*)\) at i */
static int call_at(const struct text *t, size_t i, const struct text *name, size_t *cb,
                   size_t *ce, size_t *end)
{
    size_t q, x;
    if (!boundary(t, i) || !literal_ci(t, i, name->s, name->n, &q)) return 0;
    x = skip_space(t, q);
    if (x >= t->n || t->s[x] != '(') return 0;
    *cb = ++x;
    while (x < t->n && t->s[x] != ')') x++;
    if (x >= t->n) return 0;
    *ce = x;
    *end = x + 1;
    return 1;
}

/* \btable\s+(\[[^\]]+\]|ident)\s*=>\s*(\[[^\]]+\]|ident) at i: the second */
static int table_at(const struct text *t, size_t i, size_t *cb, size_t *ce)
{
    size_t q, w, e, x;
    if (!boundary(t, i) || !keyword(t, i, "table", &q)) return 0;
    w = skip_space(t, q);
    if (w == q || !list_or_name(t, w, &e)) return 0;
    x = skip_space(t, e);
    if (x + 1 >= t->n || t->s[x] != '=' || t->s[x + 1] != '>') return 0;
    x = skip_space(t, x + 2);
    if (!list_or_name(t, x, ce)) return 0;
    *cb = x;
    return 1;
}

/* \b(?:pin|pinnode|node)\b\s*(\[[^\]]+\]|\d+)?\s*=\s*(\[[^\]]+\]|!?ident)\s*; at i */
static int pin_at(const struct text *t, size_t i, size_t cap[4], size_t *end)
{
    static const char *const kinds[] = {"pin", "pinnode", "node"};
    size_t q = 0, x, e;
    int found = 0;
    if (!boundary(t, i)) return 0;
    for (int k = 0; k < 3 && !found; k++) {
        if (keyword(t, i, kinds[k], &q) && boundary(t, q)) found = 1;
    }
    if (!found) return 0;
    x = skip_space(t, q);
    cap[0] = cap[1] = x;
    if (bracket(t, x, &e)) {
        cap[1] = x = e;
    } else if (x < t->n && is_digit(t->s[x])) {
        while (x < t->n && is_digit(t->s[x])) x++;
        cap[1] = x;
    }
    x = skip_space(t, x);
    if (x >= t->n || t->s[x] != '=') return 0;
    x = skip_space(t, x + 1);
    cap[2] = x;
    if (bracket(t, x, &e)) {
        x = e;
    } else {
        size_t p = x;
        if (p < t->n && t->s[p] == '!') p++;
        if (!identifier(t, p, 1, &e)) return 0;
        x = e;
    }
    cap[3] = x;
    x = skip_space(t, x);
    if (x >= t->n || t->s[x] != ';') return 0;
    *end = x + 1;
    return 1;
}

/* ^(!?)([A-Za-z_$][A-Za-z0-9_$]*?)(\d+)\s*\.\.\s*(?:[A-Za-z_$][A-Za-z0-9_$]*?)?(\d+)$
 * on a token (no blanks at its ends); cap: prefix, first and last number */
static int range_token(const struct text *t, int *bang, size_t cap[6])
{
    size_t i = 0;
    *bang = 0;
    if (t->n > 0 && t->s[0] == '!') {
        *bang = 1;
        i = 1;
    }
    if (i >= t->n || !ident_start((unsigned char)t->s[i], 0)) return 0;
    for (size_t p = i + 1; p < t->n; p++) {
        size_t d, x, y, last;
        if (p > i + 1 && !ident_char((unsigned char)t->s[p - 1], 0)) break;
        if (!is_digit(t->s[p])) continue;
        for (d = p; d < t->n && is_digit(t->s[d]); d++) {}
        x = skip_space(t, d);
        if (x + 1 >= t->n || t->s[x] != '.' || t->s[x + 1] != '.') continue;
        y = skip_space(t, x + 2);
        if (y >= t->n) continue;
        if (is_digit(t->s[y])) {
            size_t k = y;
            while (k < t->n && is_digit(t->s[k])) k++;
            if (k != t->n) continue;
            last = y;
        } else if (ident_start((unsigned char)t->s[y], 0)) {
            size_t k;
            last = t->n;
            while (last > y + 1 && is_digit(t->s[last - 1])) last--;
            if (last == t->n) continue;
            for (k = y + 1; k < last && ident_char((unsigned char)t->s[k], 0); k++) {}
            if (k != last) continue;
        } else {
            continue;
        }
        cap[0] = i;
        cap[1] = p;
        cap[2] = p;
        cap[3] = d;
        cap[4] = last;
        cap[5] = t->n;
        return 1;
    }
    return 0;
}

/* Appends the numbers first..last (either direction) after prefix. */
static void expand_range(struct strlist *out, const char *prefix, size_t plen, int first, int last)
{
    const int step = first <= last ? 1 : -1;
    for (int v = first;; v += step) {
        char *s = (char *)malloc(plen + 13);
        if (s) {
            memcpy(s, prefix, plen);
            snprintf(s + plen, 13, "%d", v);
        }
        list_add_owned(out, s);
        if (out->failed || v == last) break;
    }
}

/* NewSimDialog::expandSignalListExpr(): the names of [a, b, q3..0] */
static void expand_list(struct strlist *out, const char *s, size_t n)
{
    struct text inner = trimmed(s, n);
    size_t start = 0;
    if (inner.n > 0 && inner.s[0] == '[' && inner.s[inner.n - 1] == ']') {
        inner = trimmed(inner.s + 1, inner.n - 2);
    }
    while (start <= inner.n && !out->failed) {
        size_t stop = start;
        struct text tok;
        size_t cap[6];
        int bang;
        while (stop < inner.n && inner.s[stop] != ',') stop++;
        if (stop > start) {
            tok = trimmed(inner.s + start, stop - start);
            if (range_token(&tok, &bang, cap)) {
                char *prefix = (char *)malloc(cap[1] - cap[0] + 2);
                if (!prefix) {
                    out->failed = 1;
                    break;
                }
                prefix[0] = '!';
                memcpy(prefix + bang, tok.s + cap[0], cap[1] - cap[0]);
                expand_range(out, prefix, (size_t)bang + cap[1] - cap[0],
                             to_int(tok.s + cap[2], cap[3] - cap[2]),
                             to_int(tok.s + cap[4], cap[5] - cap[4]));
                free(prefix);
            } else if (tok.n > 0) {
                list_add(out, tok.s, tok.n);
            }
        }
        start = stop + 1;
    }
}

/* -------------------------------------------------------------------------
 * The design
 * ------------------------------------------------------------------------- */

struct field_map {
    char **names;           /* lowercase */
    struct strlist *members;
    int count;
};

/* The members of the FIELD of that (lowercase) name; the last
 * declaration counts. */
static const struct strlist *field_members(const struct field_map *m, const char *lower)
{
    for (int i = m->count - 1; i >= 0; i--) {
        if (strcmp(m->names[i], lower) == 0) return &m->members[i];
    }
    return NULL;
}

/* Outputs: the members of a field of the name, else the names of the
 * list, without "!". */
static void add_outputs(struct strset *outputs, const struct field_map *fields, const char *s,
                        size_t n)
{
    char *lower = lower_dup(s, n);
    const struct strlist *members;
    if (!lower) {
        outputs->failed = 1;
        return;
    }
    members = field_members(fields, lower);
    free(lower);
    if (members) {
        for (int k = 0; k < members->count; k++) {
            set_add_lower(outputs, members->items[k], strlen(members->items[k]));
        }
        return;
    }
    {
        struct strlist names = {0};
        expand_list(&names, s, n);
        if (names.failed) outputs->failed = 1;
        for (int k = 0; k < names.count; k++) {
            const char *name = names.items[k];
            if (name[0] == '!') name++;
            set_add_lower(outputs, name, strlen(name));
        }
        list_free(&names);
    }
}

/* The text without its comments (their newlines kept; an unclosed comment
 * ends the text) and with \n line ends. */
static char *clean_text(const char *src, size_t n, size_t *len)
{
    char *out = (char *)malloc(n + 1), *p = out;
    size_t i = 0;
    if (!out) return NULL;
    /* line ends \r\n, \n\r and \r as \n (ErrorCatalog::normalizeConsoleText) */
    {
        char *q = out;
        while (i < n) {
            const char c = src[i];
            if (c == '\r') {
                if (i + 1 < n && src[i + 1] == '\n') i++;
                *q++ = '\n';
            } else if (c == '\n') {
                if (i + 1 < n && src[i + 1] == '\r') i++;
                *q++ = '\n';
            } else {
                *q++ = c;
            }
            i++;
        }
        n = (size_t)(q - out);
    }
    i = 0;
    while (i < n) {
        if (i + 1 < n && out[i] == '/' && out[i + 1] == '*') {
            size_t end = i + 2;
            while (end + 1 < n && !(out[end] == '*' && out[end + 1] == '/')) end++;
            if (end + 1 >= n) break;
            for (size_t k = i; k < end + 2; k++) {
                if (out[k] == '\n') *p++ = '\n';
            }
            i = end + 2;
        } else {
            *p++ = out[i++];
        }
    }
    *p = '\0';
    *len = (size_t)(p - out);
    return out;
}

static int looks_like_clock(const char *lower, const char *pin)
{
    return strcmp(lower, "clk") == 0 || strcmp(lower, "clock") == 0 ||
           (strcmp(pin, "1") == 0 && strstr(lower, "ck") != NULL);
}

int nd_looks_like_clock(const char *name, const char *pin)
{
    char *lower = lower_dup(name ? name : "", name ? strlen(name) : 0);
    int r;
    if (!lower) return 0;
    r = looks_like_clock(lower, pin ? pin : "");
    free(lower);
    return r;
}

char **nd_expand_signal_list(const char *expr, int *count)
{
    struct strlist out = {0};
    expand_list(&out, expr ? expr : "", expr ? strlen(expr) : 0);
    if (out.failed) {
        list_free(&out);
        *count = 0;
        return NULL;
    }
    if (!out.items) {
        out.items = (char **)malloc(sizeof(char *));
        if (!out.items) {
            *count = 0;
            return NULL;
        }
    }
    *count = out.count;
    return out.items;
}

void nd_free_pld_summary(struct nd_pld_summary *s)
{
    if (!s) return;
    for (int k = 0; k < ND_HEADER_FIELDS; k++) free(s->header[k]);
    for (int i = 0; i < s->nsignals; i++) {
        free(s->list[i].name);
        free(s->list[i].pin);
    }
    free(s->list);
    for (int i = 0; i < s->nfields; i++) {
        free(s->fields[i].name);
        free(s->fields[i].expr);
        nd_free_strings(s->fields[i].members, s->fields[i].nmembers);
    }
    free(s->fields);
    memset(s, 0, sizeof(*s));
}

static const char *const header_keywords[ND_HEADER_FIELDS] = {
    "Name", "Partno", "Date", "Revision", "Designer", "Company", "Assembly", "Location", "Device"};
static const char *const header_defaults[ND_HEADER_FIELDS] = {
    "Design1", "00", "", "01", "Engineer", "FuseCraft", "None", "None", "g16v8a"};

static int add_signal(struct nd_pld_summary *s, int *cap, char *name, char *pin, int active_low,
                      int output, int clock)
{
    struct nd_pld_signal *sig;
    if (!name || !pin || s->nsignals >= MAX_EXPANDED) {
        free(name);
        free(pin);
        return 0;
    }
    if (s->nsignals == *cap) {
        int c = *cap ? *cap * 2 : 16;
        struct nd_pld_signal *p =
            (struct nd_pld_signal *)realloc(s->list, (size_t)c * sizeof(*p));
        if (!p) {
            free(name);
            free(pin);
            return 0;
        }
        s->list = p;
        *cap = c;
    }
    sig = &s->list[s->nsignals++];
    sig->name = name;
    sig->pin = pin;
    sig->active_low = active_low;
    sig->output = output;
    sig->clock = clock;
    return 1;
}

/* The outputs the functions of the design assign: a parameter assigned in
 * the body is an output at every call. */
static void function_outputs(const struct text *t, struct strset *outputs,
                             const struct field_map *fields)
{
    size_t i = 0;
    while (i <= t->n && !outputs->failed) {
        size_t cap[6], end;
        struct text name, body;
        int *out_params = NULL, nout = 0, nparams = 0;
        if (!function_at(t, i, cap, &end)) {
            i++;
            continue;
        }
        name.s = t->s + cap[0];
        name.n = cap[1] - cap[0];
        body.s = t->s + cap[4];
        body.n = cap[5] - cap[4];
        /* the parameters, empty ones left out */
        for (size_t p = cap[2]; p <= cap[3]; p++) {
            size_t q = p;
            while (q < cap[3] && t->s[q] != ',') q++;
            if (q > p) {
                const struct text param = trimmed(t->s + p, q - p);
                if (param.n > 0 && assigns(&body, &param)) {
                    int *o = (int *)realloc(out_params, (size_t)(nout + 1) * sizeof(int));
                    if (!o) {
                        outputs->failed = 1;
                        break;
                    }
                    out_params = o;
                    out_params[nout++] = nparams;
                }
                nparams++;
            }
            p = q;
        }
        if (nout > 0 && !outputs->failed) {
            size_t c = 0;
            while (c <= t->n) {
                size_t ab, ae, cend;
                if (!call_at(t, c, &name, &ab, &ae, &cend)) {
                    c++;
                    continue;
                }
                if (!(c >= i && c < end)) {
                    /* the arguments, empty ones kept */
                    for (int k = 0; k < nout; k++) {
                        int index = 0;
                        size_t p = ab, q;
                        struct text arg;
                        char *lower;
                        const struct strlist *members;
                        for (;;) {
                            q = p;
                            while (q < ae && t->s[q] != ',') q++;
                            if (index == out_params[k] || q >= ae) break;
                            index++;
                            p = q + 1;
                        }
                        if (index != out_params[k]) continue;
                        arg = trimmed(t->s + p, q - p);
                        if (arg.n > 0 && arg.s[0] == '!') arg = trimmed(arg.s + 1, arg.n - 1);
                        {
                            size_t e;
                            if (arg.n == 0 || !identifier(&arg, 0, 0, &e) || e != arg.n) continue;
                        }
                        lower = lower_dup(arg.s, arg.n);
                        if (!lower) {
                            outputs->failed = 1;
                            break;
                        }
                        members = field_members(fields, lower);
                        if (members) {
                            for (int m = 0; m < members->count; m++) {
                                set_add_lower(outputs, members->items[m], strlen(members->items[m]));
                            }
                            free(lower);
                        } else {
                            set_add_owned(outputs, lower);
                        }
                    }
                }
                c = cend;
            }
        }
        free(out_params);
        i = end;
    }
}

int nd_parse_pld(const char *pld, size_t length, struct nd_pld_summary *s)
{
    struct text t;
    char *clean;
    struct field_map fields = {0};
    struct strset outputs = {0}, seen = {0};
    int fields_cap = 0, signals_cap = 0, ok = 1;
    size_t i;

    memset(s, 0, sizeof(*s));
    clean = clean_text(pld ? pld : "", pld ? length : 0, &t.n);
    if (!clean) return -1;
    t.s = clean;

    /* the header statements: the first of each */
    for (int k = 0; k < ND_HEADER_FIELDS && ok; k++) {
        for (i = 0; i <= t.n; i++) {
            size_t cb, ce;
            if (header_at(&t, i, header_keywords[k], &cb, &ce)) {
                const struct text v = trimmed(t.s + cb, ce - cb);
                s->header[k] = dup_n(v.s, v.n);
                break;
            }
        }
        if (!s->header[k]) {
            char today[16];
            const char *d = header_defaults[k];
            if (k == 2) {
                nd_today(today, sizeof(today));
                d = today;
            }
            s->header[k] = dup_n(d, strlen(d));
        }
        if (!s->header[k]) ok = 0;
    }

    /* FIELD declarations */
    for (i = 0; i <= t.n && ok;) {
        size_t cap[4], end;
        struct nd_pld_field *f;
        struct strlist members = {0};
        if (!field_at(&t, i, cap, &end)) {
            i++;
            continue;
        }
        if (s->nfields == fields_cap) {
            int c = fields_cap ? fields_cap * 2 : 8;
            struct nd_pld_field *p =
                (struct nd_pld_field *)realloc(s->fields, (size_t)c * sizeof(*p));
            char **names = (char **)realloc(fields.names, (size_t)c * sizeof(char *));
            struct strlist *lists;
            if (p) s->fields = p;
            if (names) fields.names = names;
            lists = (struct strlist *)realloc(fields.members, (size_t)c * sizeof(*lists));
            if (lists) fields.members = lists;
            if (!p || !names || !lists) {
                ok = 0;
                break;
            }
            fields_cap = c;
        }
        expand_list(&members, t.s + cap[2], cap[3] - cap[2]);
        for (int k = 0; k < members.count; k++) {
            if (members.items[k][0] == '!') memmove(members.items[k], members.items[k] + 1, strlen(members.items[k]));
        }
        f = &s->fields[s->nfields];
        memset(f, 0, sizeof(*f));
        f->name = dup_n(t.s + cap[0], cap[1] - cap[0]);
        f->expr = dup_n(t.s + cap[2], cap[3] - cap[2]);
        fields.names[fields.count] = lower_dup(t.s + cap[0], cap[1] - cap[0]);
        fields.members[fields.count] = members;
        fields.count++;
        s->nfields++;
        if (!f->name || !f->expr || !fields.names[fields.count - 1] || members.failed) {
            ok = 0;
            break;
        }
        /* the summary's copy of the members */
        f->members = (char **)malloc((size_t)(members.count + 1) * sizeof(char *));
        if (!f->members) {
            ok = 0;
            break;
        }
        for (int k = 0; k < members.count; k++) {
            f->members[k] = dup_n(members.items[k], strlen(members.items[k]));
            if (!f->members[k]) ok = 0;
            f->nmembers = k + 1;
        }
        i = end;
    }

    /* outputs driven by equations */
    for (i = 0; i <= t.n && ok;) {
        size_t cb, ce, end;
        struct strlist names = {0};
        if (!lhs_at(&t, i, &cb, &ce, &end)) {
            i++;
            continue;
        }
        {
            const struct text lhs = trimmed(t.s + cb, ce - cb);
            expand_list(&names, lhs.s, lhs.n);
        }
        if (names.failed) ok = 0;
        for (int k = 0; k < names.count; k++) {
            const char *name = names.items[k];
            char *lower;
            const struct strlist *members;
            if (name[0] == '!') name++;
            lower = lower_dup(name, strlen(name));
            if (!lower) {
                ok = 0;
                break;
            }
            members = field_members(&fields, lower);
            if (!members) {
                set_add_owned(&outputs, lower);
            } else {
                free(lower);
                for (int m = 0; m < members->count; m++) {
                    set_add_lower(&outputs, members->items[m], strlen(members->items[m]));
                }
            }
        }
        list_free(&names);
        i = end;
    }

    /* SEQUENCE targets */
    for (i = 0; i <= t.n && ok;) {
        size_t cb, ce;
        if (!sequence_at(&t, i, &cb, &ce)) {
            i++;
            continue;
        }
        {
            const struct text target = trimmed(t.s + cb, ce - cb);
            add_outputs(&outputs, &fields, target.s, target.n);
        }
        i = ce;
    }

    /* state machine OUT */
    for (i = 0; i <= t.n && ok;) {
        size_t cb, ce;
        if (!out_at(&t, i, &cb, &ce)) {
            i++;
            continue;
        }
        {
            const struct text name = trimmed(t.s + cb, ce - cb);
            set_add_lower(&outputs, name.s, name.n);
        }
        i = ce;
    }

    if (ok) function_outputs(&t, &outputs, &fields);

    /* TABLE results */
    for (i = 0; i <= t.n && ok;) {
        size_t cb, ce;
        if (!table_at(&t, i, &cb, &ce)) {
            i++;
            continue;
        }
        {
            const struct text target = trimmed(t.s + cb, ce - cb);
            add_outputs(&outputs, &fields, target.s, target.n);
        }
        i = ce;
    }
    if (outputs.failed) ok = 0;

    /* PIN, PINNODE and NODE declarations */
    for (i = 0; i <= t.n && ok;) {
        size_t cap[4], end;
        struct text pin_expr, rhs;
        struct strlist pins = {0}, sigs = {0};
        if (!pin_at(&t, i, cap, &end)) {
            i++;
            continue;
        }
        pin_expr = trimmed(t.s + cap[0], cap[1] - cap[0]);
        rhs = trimmed(t.s + cap[2], cap[3] - cap[2]);
        if (pin_expr.n > 0 && pin_expr.s[0] == '[' && pin_expr.s[pin_expr.n - 1] == ']') {
            const char *inner = pin_expr.s + 1;
            const size_t inner_n = pin_expr.n >= 2 ? pin_expr.n - 2 : 0;
            size_t p = 0;
            while (p <= inner_n && !pins.failed) {
                size_t q = p;
                while (q < inner_n && inner[q] != ',') q++;
                if (q > p) {
                    const struct text part = trimmed(inner + p, q - p);
                    const char *dots = NULL;
                    for (size_t k = 0; k + 1 < part.n; k++) {
                        if (part.s[k] == '.' && part.s[k + 1] == '.') {
                            dots = part.s + k;
                            break;
                        }
                    }
                    if (dots && dots > part.s) {
                        const struct text a = trimmed(part.s, (size_t)(dots - part.s));
                        const struct text b =
                            trimmed(dots + 2, part.n - (size_t)(dots - part.s) - 2);
                        expand_range(&pins, "", 0, to_int(a.s, a.n), to_int(b.s, b.n));
                    } else {
                        list_add(&pins, part.s, part.n);
                    }
                }
                p = q + 1;
            }
        } else if (pin_expr.n > 0) {
            list_add(&pins, pin_expr.s, pin_expr.n);
        }
        expand_list(&sigs, rhs.s, rhs.n);
        if (pins.failed || sigs.failed) ok = 0;
        for (int k = 0; k < sigs.count && ok; k++) {
            struct text raw = trimmed(sigs.items[k], strlen(sigs.items[k]));
            int active_low = 0, output;
            char *lower, *name, *pin;
            const char *number;
            if (raw.n > 0 && raw.s[0] == '!') {
                active_low = 1;
                raw = trimmed(raw.s + 1, raw.n - 1);
            }
            if (raw.n == 0) continue;
            lower = lower_dup(raw.s, raw.n);
            if (!lower) {
                ok = 0;
                break;
            }
            if (set_contains(&seen, lower)) {
                free(lower);
                continue;
            }
            number = k < pins.count ? pins.items[k] : NULL;
            pin = number ? dup_n(number, strlen(number)) : dup_n(pin_expr.s, pin_expr.n);
            name = dup_n(raw.s, raw.n);
            output = set_contains(&outputs, lower);
            if (!add_signal(s, &signals_cap, name, pin, active_low, output,
                            !output && pin && looks_like_clock(lower, pin))) {
                free(lower);
                ok = 0;
                break;
            }
            set_add_owned(&seen, lower);
            if (seen.failed) ok = 0;
        }
        list_free(&pins);
        list_free(&sigs);
        i = end;
    }

    for (int k = 0; k < fields.count; k++) {
        free(fields.names[k]);
        list_free(&fields.members[k]);
    }
    free(fields.names);
    free(fields.members);
    set_free(&outputs);
    set_free(&seen);
    free(clean);
    if (!ok) {
        nd_free_pld_summary(s);
        return -1;
    }
    return 0;
}
