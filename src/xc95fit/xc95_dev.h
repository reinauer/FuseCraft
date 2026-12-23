/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_dev.h - device tables of the Xilinx XC9500 CPLD families.
 *
 * The tables (xc95_tables.c, written by tools/xc95_tables.py) describe
 * per device the function blocks, the macrocells that have a pad, the
 * global clock, set/reset and output enable pads, the sources each block
 * input multiplexer can select, the pins of every package and the
 * position of every configuration fuse. xc95_dev.c turns those positions
 * into JEDEC fuse numbers.
 *
 * Coordinates. The bitstream of a function block is a set of rows (108 on
 * the XC9500XL, 72 on the XC9500); each row has 15 columns of 8 (columns
 * 0-8) or 6 (columns 9-14) bits. Bits 0-5 of all columns hold the product
 * term inputs, bits 6-7 of columns 0-8 everything else:
 *   - a product term input (block fb, macrocell mc, term pt, block input
 *     im) is at row 2 * im + (1 for the true input, 0 for the complement),
 *     column pt + 5 * (mc % 3), bit mc / 3;
 *   - a macrocell fuse is at the row of its field, column mc % 9, bit
 *     6 + mc / 9;
 *   - a block or global fuse has a tile bit b: column b % 9, bit 6 + b / 9.
 *     Global fuses are in block 0.
 * On the XC9500 each block also has a wired-AND area: per block input im
 * and per macrocell of the device a fuse that, left erased, puts the
 * macrocell's output into the AND that the input reads when it selects
 * the interconnect (xc95_uim_fuse).
 *
 * A programmed fuse reads 1 on the XC9500XL and XC9500XV, 0 on the
 * XC9500. The tables hide the difference: the value 0 of every field and
 * block input selector stands for its erased fuses on both. A product
 * term input fuse is 1 where the term reads the input, on both.
 *
 * Macrocells are numbered fb * 18 + mc from 0 throughout.
 */
#ifndef XC95_DEV_H
#define XC95_DEV_H

#include <stddef.h>
#include <stdint.h>

enum Xc95Family { XC95_FAMILY_XC9500, XC95_FAMILY_XC9500XL, XC95_FAMILY_XC9500XV };

enum {
    XC95_MCS = 18,              /* macrocells per function block */
    XC95_PTS = 5,               /* product terms per macrocell */
    XC95_MAX_FBS = 16,
    XC95_MAX_IMUX = 54,         /* block inputs: 36 on the XC9500, 54 on XL/XV */
    XC95_UIM_INPUTS = 36,       /* block inputs of the XC9500 */
    XC95_FIELD_BITS = 32,
    XC95_FIELD_CHOICES = 8
};

/* Meanings of the values of the multiplexer fields. */
enum Xc95Value {
    XC95_V_NONE, XC95_V_PT, XC95_V_PT2, XC95_V_PT3,
    XC95_V_FCLK0, XC95_V_FCLK1, XC95_V_FCLK2,
    XC95_V_FOE0, XC95_V_FOE1, XC95_V_FOE2, XC95_V_FOE3, XC95_V_FSR,
    XC95_V_SUM, XC95_V_EXPORT, XC95_V_SPECIAL, XC95_V_UP, XC95_V_DOWN,
    XC95_V_COMB, XC95_V_FF, XC95_V_DFF, XC95_V_TFF,
    XC95_V_FAST, XC95_V_SLOW, XC95_V_FLOAT, XC95_V_KEEPER,
    XC95_V_GND, XC95_V_VCC, XC95_V_OE_MUX,
    XC95_V_GCLK0, XC95_V_GCLK1, XC95_V_GCLK2, XC95_V_GOE0, XC95_V_GOE1, XC95_V_GOE2, XC95_V_GOE3,
    XC95_V_COUNT
};

/* One value of a multiplexer field: its fuses, the first fuse of the
 * field as the most significant bit. */
typedef struct Xc95Choice {
    uint16_t bits;
    uint8_t value;              /* enum Xc95Value */
} Xc95Choice;

/* A configuration field. Its value has the first fuse as the most
 * significant bit; a field with no choices is a bit vector, read with
 * the bits of invert flipped (a single fuse: 1 when the feature is on). */
typedef struct Xc95Field {
    uint8_t n_bits;             /* 0: the family has no such field */
    uint8_t row[XC95_FIELD_BITS];
    uint8_t bit[XC95_FIELD_BITS]; /* tile bit (block and global fields) */
    uint32_t invert;
    uint8_t n_choices;
    Xc95Choice choices[XC95_FIELD_CHOICES];
} Xc95Field;

/* Fields of one macrocell. A field the family does not have has no bits. */
typedef struct Xc95McLayout {
    Xc95Field pt_alloc[XC95_PTS]; /* NONE, SUM, EXPORT or SPECIAL */
    Xc95Field pt_hp[XC95_PTS];
    Xc95Field sum_hp;
    Xc95Field inv;              /* inverter after the XOR gate */
    Xc95Field import_up_alloc;  /* SUM or EXPORT */
    Xc95Field import_down_alloc;
    Xc95Field export_chain_dir; /* UP or DOWN */
    Xc95Field clk_mux;          /* FCLK0..2 or PT (term 0) */
    Xc95Field clk_inv;          /* XL */
    Xc95Field ce_mux;           /* XL: NONE, PT2 or PT3 */
    Xc95Field rst_mux;          /* PT (term 2) or FSR */
    Xc95Field set_mux;          /* PT (term 3) or FSR */
    Xc95Field reg_mode;         /* DFF or TFF */
    Xc95Field reg_init;
    Xc95Field out_mux;          /* COMB or FF */
    Xc95Field oe_mux;           /* PT (term 1) or FOE0..3 */
    Xc95Field oe_inv;           /* XL */
    Xc95Field iob_gnd;          /* programmed ground */
    Xc95Field iob_slew;         /* FAST or SLOW */
    Xc95Field iob_oe_mux;       /* XC9500: output enable of the pad: GND, VCC or OE_MUX */
    Xc95Field uim_oe_mux;       /* XC9500: the same for the interconnect output */
    Xc95Field uim_out_inv;      /* XC9500: the interconnect output inverted */
} Xc95McLayout;

/* Fields of one function block. */
typedef struct Xc95BlockLayout {
    Xc95Field enable;
    Xc95Field export_enable;
    Xc95Field pullup_disable;
    Xc95Field read_prot;
    Xc95Field write_prot;
    Xc95Field read_prot_b;      /* XC9500: second read protection fuse */
} Xc95BlockLayout;

/* Fields of the device (in block 0). */
typedef struct Xc95GlobalLayout {
    Xc95Field fclk_enable[3];   /* XL */
    Xc95Field foe_enable[4];    /* XL */
    Xc95Field fsr_inv;
    Xc95Field term_mode;        /* XL: KEEPER or FLOAT */
    Xc95Field usercode;
    Xc95Field fclk_mux[3];      /* XC9500: NONE or the GCLK pin of a global clock */
    Xc95Field fclk_inv[3];      /* XC9500: the global clock inverted */
    Xc95Field foe_mux[4];       /* XC9500: NONE or the GOE pin of a global output enable */
    Xc95Field foe_inv[4];       /* XC9500 */
} Xc95GlobalLayout;

typedef struct Xc95FamilyDesc {
    enum Xc95Family id;
    const char *name;           /* "xc9500xl", "xc9500" */
    int n_rows;                 /* rows of a function block: 108 (XL/XV), 72 */
    int n_imux;                 /* block inputs */
    Xc95McLayout mc;
    Xc95BlockLayout block;
    Xc95GlobalLayout global;
} Xc95FamilyDesc;

/* What a block input multiplexer selects: nothing, a pad, a macrocell
 * output (XL), the wired AND of the interconnect (XC9500) or the local
 * feedback of a macrocell of the same block (XC9500). */
enum Xc95SourceKind { XC95_SRC_NONE, XC95_SRC_IOB, XC95_SRC_MC, XC95_SRC_UIM, XC95_SRC_FBK };

typedef struct Xc95ImuxChoice {
    uint16_t bits;
    uint8_t kind;               /* enum Xc95SourceKind */
    uint16_t mc;                /* the pad or output of macrocell mc; XC95_SRC_FBK:
                                 * macrocell mc (0-17) of the block itself */
} Xc95ImuxChoice;

/* The multiplexer of block input j: the same in every block. The choice
 * bits are the fuses with invert applied. */
typedef struct Xc95Imux {
    uint8_t row;
    uint8_t n_bits;
    uint8_t bit[9];             /* tile bits, most significant first */
    uint16_t invert;
    uint8_t n_choices;
    const Xc95ImuxChoice *choices;
} Xc95Imux;

/* A fuse that connects the input buffer of a pad to the interconnect
 * (XC95288): two per pad, in block 0 or 14 (copy 0) and block 1 or 15
 * (copy 1); programmed (value 1) to connect. */
typedef struct Xc95IbufFuse {
    uint16_t mc;
    uint8_t copy, fb, row, bit; /* bit: tile bit */
} Xc95IbufFuse;

enum Xc95PadKind {
    XC95_PAD_NC, XC95_PAD_GND, XC95_PAD_VCCINT, XC95_PAD_VCCIO, XC95_PAD_IOB,
    XC95_PAD_TDI, XC95_PAD_TMS, XC95_PAD_TCK, XC95_PAD_TDO
};

typedef struct Xc95Pin {
    const char *name;           /* "P12" or a ball name "A1" */
    uint8_t kind;               /* enum Xc95PadKind */
    uint8_t bank;               /* I/O bank of XC95_PAD_IOB and XC95_PAD_VCCIO */
    int16_t mc;                 /* macrocell of XC95_PAD_IOB, else -1 */
} Xc95Pin;

/* Pins are numbered from 1 in JEDEC vector order: the pin numbers of a
 * numbered package, else the balls in row and column order. Pin numbers
 * of global pads are 0 when the package does not bond them. */
typedef struct Xc95Package {
    const char *name;           /* "tq100" */
    int n_pins;
    int balls;                  /* pins are ball names */
    const Xc95Pin *pins;        /* pins[p - 1] */
    int gclk[3];
    int goe[4];
    int gsr;
    int jtag[4];                /* TDI, TMS, TCK, TDO */
} Xc95Package;

/* Delays and timing limits of a speed grade, in ps. */
enum Xc95Delay {
    XC95_T_CLK_Q,               /* clock at the register to its output */
    XC95_T_D_Q_COMB,            /* sum to the combinational output */
    XC95_T_EXP_D,               /* an imported chain into the sum */
    XC95_T_EXP_EXP,             /* each further macrocell of a chain */
    XC95_T_IBUF_FCLK,           /* pad to a global clock */
    XC95_T_IBUF_FOE,            /* pad to a global output enable at the pins */
    XC95_T_IBUF_FSR,            /* pad to the global set/reset */
    XC95_T_IBUF_IMUX,           /* pad to a block input */
    XC95_T_IMUX_D_HP,           /* block input through a term to the sum */
    XC95_T_IMUX_D_LP,           /* the same in a low-power macrocell */
    XC95_T_IMUX_PT_CE,          /* block input to a term clock enable */
    XC95_T_IMUX_PT_CLK,         /* block input to a term clock */
    XC95_T_IMUX_PT_OE,          /* block input to a term output enable at the pin */
    XC95_T_IMUX_PT_SR,          /* block input to a term set or reset */
    XC95_T_OBUF_FAST,           /* macrocell output to the pin, fast slew */
    XC95_T_OBUF_SLOW,           /* the same, slow slew */
    XC95_T_SR_Q,                /* set or reset to the register output */
    XC95_T_UIM_IMUX,            /* macrocell output to a block input */
    XC95_T_RECOVERY_SR_CLK,     /* set/reset released before the clock */
    XC95_T_REMOVAL_SR_CLK,
    XC95_T_SETUP_CE_CLK,        /* clock enable before / after the clock */
    XC95_T_HOLD_CE_CLK,
    XC95_T_SETUP_D_CLK,         /* data before / after the clock */
    XC95_T_HOLD_D_CLK,
    XC95_T_WIDTH_CLK,           /* clock high or low, global clock */
    XC95_T_WIDTH_CLK_PT,        /* the same, term clock */
    XC95_T_WIDTH_SR,            /* set or reset pulse */
    XC95_T_FBK_IMUX,            /* local feedback to a block input (XC9500) */
    XC95_T_COUNT
};

/* -1 for a delay the family does not have. */
typedef struct Xc95Speed {
    int grade;                  /* 5 for -5 */
    int ps[XC95_T_COUNT];
} Xc95Speed;

typedef struct Xc95Device {
    const char *name;           /* "xc95144xl", "xc95144" */
    const Xc95FamilyDesc *family;
    uint32_t idcode;
    int n_fbs;
    int n_fuses;                /* JEDEC QF */
    int n_goe;
    int gclk_mc[3];             /* macrocells of the global pads */
    int goe_mc[4];
    int gsr_mc;
    const int8_t *iob_bank;     /* per macrocell: I/O bank, -1 without a pad */
    const Xc95Imux *imux;       /* family n_imux entries */
    const Xc95Package *packages;
    int n_packages;
    const Xc95Speed *speeds;    /* fastest grade first */
    int n_speeds;
    const Xc95IbufFuse *ibuf;   /* XC95288: by macrocell and copy */
    int n_ibuf;
} Xc95Device;

/* xc95_tables.c. The XC9500 has two tables that differ in the output
 * enable multiplexers: for the devices with four GOE pins and for those
 * with two. */
extern const Xc95FamilyDesc xc95_family_xl;
extern const Xc95FamilyDesc xc95_family_xc9500;
extern const Xc95FamilyDesc xc95_family_xc9500_goe2;
extern const Xc95Device xc95_devices[];
extern const int xc95_n_devices;

/* xc95_dev.c */

/* A device by name: "xc95144xl", with or without speed grade and package
 * ("xc95144xl-10-tq100", "xc95144xltq100"; "xc95144-15-pq100"). *package
 * is set to the package the name gives, else NULL. NULL for an unknown
 * name. */
const Xc95Device *xc95_device_by_name(const char *name, const Xc95Package **package);

/* The speed grade a part name gives ("xc95144xl-10-tq100": 10), else 0. */
int xc95_name_grade(const char *name);

/* A speed grade of the device; grade 0 the fastest. NULL if it has none. */
const Xc95Speed *xc95_speed(const Xc95Device *device, int grade);

/* Data names of the delays: "DEL_CLK_Q", ... */
extern const char *const xc95_delay_names[XC95_T_COUNT];

/* The device with this JEDEC fuse count, NULL if none or if several have
 * it (the XC95216 and the XC95288XL: 186624). */
const Xc95Device *xc95_device_by_fuses(unsigned long n_fuses);

/* The devices with this fuse count, at most max of them into out; returns
 * how many there are. */
int xc95_devices_by_fuses(unsigned long n_fuses, const Xc95Device **out, int max);

/* A package of the device by name ("tq100"), NULL if none. */
const Xc95Package *xc95_package(const Xc95Device *device, const char *name);

/* JEDEC fuse number of (block, row, column, bit), -1 outside the map. */
long xc95_fuse(const Xc95Device *device, int fb, int row, int column, int bit);

/* JTAG word address of (row, column) of block fb: on the XL the word holds
 * that row and column of every block (8 bits of each), on the XC9500 one
 * column of one block. -1 outside the map. */
long xc95_jtag_address(const Xc95Device *device, int fb, int row, int column);

/* XC9500: JEDEC fuse number of the wired-AND fuse of block input im of
 * block fb for macrocell mc of block src_fb; -1 outside the map. */
long xc95_uim_fuse(const Xc95Device *device, int fb, int im, int src_fb, int mc);

/* XC95288: fuse number of copy 0 or 1 of the input buffer fuse of the pad
 * of macrocell mc; -1 for a device or macrocell without one. */
long xc95_ibuf_fuse(const Xc95Device *device, int mc, int copy);

/* Fuse numbers of a product term input, a macrocell field bit, and a
 * block or global field bit. */
long xc95_pt_fuse(const Xc95Device *device, int fb, int mc, int pt, int im, int positive);
long xc95_mc_fuse(const Xc95Device *device, int fb, int mc, int row);
long xc95_tile_fuse(const Xc95Device *device, int fb, int row, int tile_bit);

/* Raw value of a field, the first fuse as the most significant bit, with
 * the invert mask applied. mc < 0 reads a block or global field. */
uint32_t xc95_field_bits(const uint8_t *fuses, const Xc95Device *device,
                         const Xc95Field *field, int fb, int mc);

/* enum Xc95Value of a multiplexer field, -1 for an undefined combination. */
int xc95_field_value(const uint8_t *fuses, const Xc95Device *device,
                     const Xc95Field *field, int fb, int mc);

/* The source block input im of block fb selects; *mc receives the
 * macrocell (for XC95_SRC_FBK the macrocell number in the device). -1 for
 * an undefined combination. */
int xc95_imux_source(const uint8_t *fuses, const Xc95Device *device, int fb, int im, int *mc);

#endif
