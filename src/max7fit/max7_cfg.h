/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * max7_cfg.h - the configuration of a MAX 7000S, AE or B device and its POF.
 *
 * A configuration says, for every cell, its setting (the 13-bit mode the
 * MAX 7000 reader of jedsim decodes) and its five product terms; for every
 * line of the programmable interconnect array (PIA) of every logic array
 * block (LAB) the source it selects; the six global output enables; and
 * for every pad its output enable, slew rate and drain. max7_cfg_encode
 * turns it into the programming bits in the order of the POF data stream,
 * max7_pof_write writes the POF.
 *
 * The S, AE and B families are written. AE and B cells have one more
 * bit (and B one more still) after the 13-bit setting, AE and B pads have
 * seven and twelve bits, and on B every PIA selector and global output
 * enable has two more bits, which stay erased. The 512-cell die (EPM7512AE
 * and EPM7512B) has ten global output enables and one more bit in every
 * pad, which picks enables 7 to 10.
 *
 * The arrays are sized for the largest die: 512 cells (32 LABs), 208
 * pads and ten enables; a part uses the first part->cells cells,
 * max7_pad_count() pads and max7_enables() enables.
 */
#ifndef MAX7_CFG_H
#define MAX7_CFG_H

#include <stdint.h>
#include <stdio.h>

#include "max7.h"

enum { M7_CELLS = 512, M7_LABS = M7_CELLS / 16, M7_LINES = 36, M7_ROWS = 5, M7_OES = 10, M7_PADS = 208 };

/* A literal of a product term: the true or the complemented value of a
 * PIA line. */
enum { M7_LIT_NONE, M7_LIT_TRUE, M7_LIT_FALSE };

typedef struct {
    unsigned char present;          /* 0: the row is erased-low (no term) */
    unsigned char lit[M7_LINES];    /* M7_LIT_* per PIA line */
    uint16_t expander;              /* shared expanders of the LAB it reads, bit j: cell j */
} M7Row;

#define M7_IDLE 0x182f

typedef struct {
    unsigned mode;                  /* M7_IDLE: an idle cell, all rows erased */
    unsigned char high;             /* the register powers up high (AE and B only) */
    unsigned char low;              /* low power: the turbo bit (bit 11 of the setting) off */
    M7Row row[M7_ROWS];
} M7Cell;

/* A pad: the source of its output enable. */
enum { M7_PAD_INPUT = -1, M7_PAD_ON = -2, M7_PAD_JTAG_IN = -3, M7_PAD_JTAG_OUT = -4 };

typedef struct {
    int oe;                         /* M7_PAD_*, or the global enable 0..max7_enables() - 1 */
    unsigned char slow;             /* slow slew rate */
    unsigned char drain;            /* open drain */
} M7Pad;

typedef struct {
    const max7_part_t *part;
    char device[32];                /* order code of the POF, "EPM7128SLC84-15" */
    M7Cell cell[M7_CELLS];
    int line[M7_LABS][M7_LINES];    /* selected position, -1 none */
    unsigned char take[M7_LABS][M7_LINES];  /* the line carries the selection of its
                                             * partner line (EPM7128S) */
    int oe[M7_OES];                 /* selected position, -1 none */
    unsigned char oe_inv[M7_OES];   /* the enable is the complement of its source */
    M7Pad pad[M7_PADS];             /* by pad slot */
    unsigned char jtag;             /* the JTAG port is on */
    unsigned char second_inverted;  /* the second clock is GCLK1 inverted, not GCLK2 */
    uint32_t usercode;              /* the JTAG user code, in the last device bits: 16 bits
                                     * on S, 32 on AE and B (all ones: erased) */
} M7Config;

/* A configuration of idle cells and input pads, JTAG on, the user code erased. */
void max7_cfg_init(M7Config *cfg, const max7_part_t *part);

/* The bits of the data stream, part->bits of them, one per byte. 0 on
 * a configuration that cannot be written (err says why). */
int max7_cfg_encode(const M7Config *cfg, unsigned char *bits, char *err, size_t size);

/* The POF of the bits. creator names the program, design the design. */
int max7_pof_write(FILE *fp, const M7Config *cfg, const unsigned char *bits, const char *creator,
                   const char *design);

/* Pads: the slot of a cell's pad, or -1 for a cell without one; the pin
 * of a slot (0 when the package does not bond it); the pads of the die. */
int max7_pad_slot(const max7_part_t *part, int cell);
int max7_pad_count(const max7_part_t *part);
int max7_slot_pin(const max7_part_t *part, int slot);
/* The dedicated inputs by role. The 256-cell dies list them in the
 * opposite order from the smaller dies (GCLK1, OE1, GCLRn, OE2/GCLK2). */
enum { M7_OE2_GCLK2, M7_GCLRN, M7_OE1, M7_GCLK1 };

/* The cell of an I/O pin, -1 for none; the role (M7_GCLK1 ...) of a
 * dedicated input pin, -1 for none; the pin of a role. */
int max7_pin_cell(const max7_part_t *part, int pin);
int max7_pin_dedicated(const max7_part_t *part, int pin);
int max7_dedicated_pin(const max7_part_t *part, int role);
/* The pad slots of the JTAG port, TDI, TMS, TCK, TDO. */
void max7_jtag_slots(const max7_part_t *part, int slots[4]);
/* The name of LAB lab: A to Z, then AA to AF on the 512-cell die. */
const char *max7_lab_name(int lab, char name[4]);

#endif
