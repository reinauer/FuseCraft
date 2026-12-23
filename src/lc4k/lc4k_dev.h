/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * lc4k_dev.h - device tables of the Lattice ispMACH 4000 CPLDs.
 *
 * The tables (lc4k_tables.c, written by tools/lc4k_tables.py) describe
 * per die the generic logic blocks (GLBs), the position of every fuse,
 * the sources each GLB input multiplexer can select and the pins of
 * every package; per part (LC4064ZE, LA4128V, ...) its die, JTAG ID and
 * packages.
 *
 * The fuse array. A fuse map is an array of rows x columns fuses, JEDEC
 * fuse row * columns + column. An erased fuse reads 1.
 *   - Rows 0-71 of the 83 columns from pt_col[glb] hold the product
 *     terms of a GLB: term k (0-4) of macrocell m is column
 *     pt_col[glb] + 5 * m + k; the shared initialisation, clock and
 *     output enable terms of the GLB are columns pt_col[glb] + 80, 81 and
 *     82. GLB input gi is row 2 * gi (true) and 2 * gi + 1 (complement);
 *     a term reads the inputs whose fuse is 0.
 *   - Rows 0-71 of the other columns hold the GLB input multiplexers:
 *     input gi of a GLB selects the one source whose fuse is 0.
 *   - Rows 72 up hold the configuration. A field of a macrocell or of an
 *     I/O cell is at its rows and at columns relative to mc_col[cell];
 *     the even and the odd macrocells have a layout each. A field of a
 *     GLB, of the device or of a clock or input pin has absolute
 *     positions.
 *
 * A field's raw value is the sum of 1 << i over its fuses i that read 1;
 * the meaning of the values is given with each field below.
 *
 * Macrocells (and the I/O cells that share their number) are numbered
 * glb * 16 + mc from 0; GLBs A to P are 0 to 15, AX to PX 16 to 31. All
 * ispMACH 4000 dies are described: LC4032, LC4064, LC4128, LC4256 (the
 * 128-I/O die, also as ZE, and the 160-I/O die), LC4384 and LC4512 (one
 * die, bonded with 128 or 208 I/O cells).
 */
#ifndef LC4K_DEV_H
#define LC4K_DEV_H

#include <stddef.h>
#include <stdint.h>

enum {
    LC4K_MCS = 16,              /* macrocells per GLB */
    LC4K_GIS = 36,              /* GLB inputs */
    LC4K_PTS = 83,              /* product terms per GLB: 16 * 5 and 3 shared */
    LC4K_PT_INIT = 80, LC4K_PT_CLOCK = 81, LC4K_PT_OE = 82,
    LC4K_PT_ROWS = 72,
    LC4K_MAX_GLBS = 32,
    LC4K_MAX_CELLS = LC4K_MAX_GLBS * LC4K_MCS,
    LC4K_MAX_INPUTS = 16,       /* clock and dedicated input pins */
    LC4K_FIELD_BITS = 3
};

/* Macrocell fields and their raw values. */
enum Lc4kMcField {
    LC4K_MF_PT0_XOR,            /* 0: term 0 is the XOR input */
    LC4K_MF_INVERT,             /* 1: the XOR output is inverted */
    LC4K_MF_CLUSTER,            /* where the cluster goes: 0 n-2, 1 n, 2 n+1, 3 n-1 */
    LC4K_MF_WIDE,               /* allocator output: 0 to allocator n+4, 1 to macrocell n */
    LC4K_MF_FUNC,               /* 0 combinational, 1 latch, 2 T, 3 D flip-flop */
    LC4K_MF_CLOCK,              /* 0-3 block clock 0-3, 4 term 1, 5 term 1 inverted,
                                 * 6 the shared clock term, 7 ground */
    LC4K_MF_CE,                 /* 0 term 2, 1 term 2 inverted, 2 the shared clock term,
                                 * 3 always enabled */
    LC4K_MF_INIT_STATE,         /* 0 set, 1 reset */
    LC4K_MF_INIT_SOURCE,        /* 0 term 3, 1 the shared initialisation term */
    LC4K_MF_ASYNC,              /* 0 term 2 drives the opposite state, 1 none */
    LC4K_MF_PT4_OE,             /* 0: term 4 is the output enable */
    LC4K_MF_INPUT_REG,          /* 0: the register reads the pad of its I/O cell */
    LC4K_MF_COUNT
};

/* I/O cell fields. */
enum Lc4kIoField {
    LC4K_IF_ORP,                /* the output comes from macrocell (orp_base[n] + value) % 16 */
    LC4K_IF_ORP_MODE,           /* 0 the 5-term path of n, 1 the same inverted, 2 the
                                 * output routing, 3 macrocell n directly (not on the ZE) */
    LC4K_IF_OE,                 /* 0-3 GOE0-3, 4 term 4 of the routed macrocell,
                                 * 5 the same inverted, 6 always on, 7 off */
    LC4K_IF_SLEW,               /* 0 fast, 1 slow */
    LC4K_IF_DRIVE,              /* 0 open drain, 1 push-pull */
    LC4K_IF_THRESHOLD,          /* 0 high, 1 low */
    LC4K_IF_PULL,               /* ZE: termination, see Lc4kDie.pull */
    LC4K_IF_POWER_GUARD,        /* ZE: 0 the input is held while the block input enable is low */
    LC4K_IF_COUNT
};

/* GLB fields. */
enum Lc4kGlbField {
    LC4K_GF_BCLK01,             /* block clocks 0/1: bit 0 set: block clock 0 is CLK0, else
                                 * !CLK1; bit 1 set: block clock 1 is CLK1, else !CLK0 */
    LC4K_GF_BCLK23,             /* the same for 2/3 from CLK2 and CLK3 */
    LC4K_GF_CLK_POL,            /* 1: the shared clock term is not inverted */
    LC4K_GF_INIT_POL,           /* 1: the shared initialisation term is active high */
    LC4K_GF_OE_BUS0,            /* 0: the shared OE term drives OE bus line 0 */
    LC4K_GF_OE_BUS1, LC4K_GF_OE_BUS2, LC4K_GF_OE_BUS3,
    LC4K_GF_COUNT
};

/* Device fields. */
enum Lc4kGlobalField {
    LC4K_XF_GOE_POL0,           /* 1: GOE0 is active high */
    LC4K_XF_GOE_POL1, LC4K_XF_GOE_POL2, LC4K_XF_GOE_POL3,
    LC4K_XF_GOE_SRC0,           /* 0 the GOE0 pin, 1 OE bus line 0 (not on the LC4032) */
    LC4K_XF_GOE_SRC1,
    LC4K_XF_ZERO_HOLD,          /* 0: zero hold time of the input registers */
    LC4K_XF_PULL,               /* termination of all pins (not on the ZE) */
    LC4K_XF_OSC_ENABLE,         /* ZE: 1 always on, 0 enabled by its input */
    LC4K_XF_OSC_RESET,          /* ZE: 1 free running, 0 resettable */
    LC4K_XF_OSC_TIMER_OUT,      /* ZE: 0 the timer output replaces its macrocell feedback */
    LC4K_XF_OSC_OUT,            /* ZE: 0 the oscillator output replaces its feedback */
    LC4K_XF_OSC_DIV,            /* ZE: timer divider 0 128, 1 1048576, 2 1024 */
    LC4K_XF_COUNT
};

/* Fields of a clock or dedicated input pin. */
enum Lc4kInputField { LC4K_INF_THRESHOLD, LC4K_INF_PULL, LC4K_INF_POWER_GUARD, LC4K_INF_COUNT };

enum Lc4kPull { LC4K_PULL_PULLUP, LC4K_PULL_PULLDOWN, LC4K_PULL_KEEPER, LC4K_PULL_FLOAT };

/* A field: up to three fuses, the first one of weight 1. */
typedef struct Lc4kField {
    uint8_t n;                  /* 0: the die has no such field */
    uint8_t row[LC4K_FIELD_BITS];
    int16_t col[LC4K_FIELD_BITS];
} Lc4kField;

/* Sources of the GLB input multiplexers: kind | index */
enum {
    LC4K_SRC_MC = 0x0000,       /* macrocell feedback, cell index */
    LC4K_SRC_IO = 0x1000,       /* the pad of an I/O cell, cell index */
    LC4K_SRC_CLK = 0x2000,      /* clock pin n */
    LC4K_SRC_IN = 0x3000,       /* dedicated input pin n */
    LC4K_SRC_NONE = 0xF000,
    LC4K_SRC_KIND = 0xF000
};

typedef struct Lc4kGiFuse {
    uint8_t row;
    uint16_t col;
    uint16_t src;
} Lc4kGiFuse;

typedef struct Lc4kGlbFields {
    Lc4kField f[LC4K_GF_COUNT];
} Lc4kGlbFields;

enum Lc4kPadKind {
    LC4K_PAD_IO, LC4K_PAD_CLK, LC4K_PAD_IN, LC4K_PAD_NC, LC4K_PAD_GND, LC4K_PAD_GNDIO,
    LC4K_PAD_VCC, LC4K_PAD_VCCIO, LC4K_PAD_TCK, LC4K_PAD_TDI, LC4K_PAD_TDO, LC4K_PAD_TMS
};

/* A clock or dedicated input pin of a die: CLK n or IN n. */
typedef struct Lc4kInput {
    uint8_t kind;               /* LC4K_PAD_CLK or LC4K_PAD_IN */
    uint8_t index;
    uint8_t glb;                /* ZE: the GLB whose input enable holds it */
    Lc4kField f[LC4K_INF_COUNT];
} Lc4kInput;

typedef struct Lc4kPin {
    const char *name;           /* "12", "B4" */
    uint8_t kind;               /* enum Lc4kPadKind */
    uint8_t bank;
    uint8_t input_only;         /* an I/O cell whose output this package does not bond */
    uint16_t index;             /* the I/O cell, or n of CLK n / IN n */
} Lc4kPin;

typedef struct Lc4kPackage {
    const char *name;           /* "tq100", "cs56", "uc132" */
    const char *code;           /* part number letters: "T", "M", "UM" */
    const char *suffix;         /* after the pin count: "A", "B" (the LC4256 dies) or "" */
    int n_pins;
    int balls;
    const Lc4kPin *pins;        /* in JEDEC pin order: by number, or balls by row and column */
} Lc4kPackage;

typedef struct Lc4kDie {
    const char *name;
    int n_glbs, rows, cols;
    int gi_mux;                 /* sources per GLB input */
    int ze;
    int n_oe_bus;               /* OE bus lines */
    uint16_t io_mask[LC4K_MAX_GLBS];  /* per GLB: the macrocells that have an I/O cell */
    uint8_t orp_base[LC4K_MCS]; /* the output routing of the I/O cell of macrocell n:
                                 * macrocell (orp_base[n] + value) % 16 */
    const uint16_t *pt_col;     /* per GLB */
    const uint16_t *mc_col;     /* per macrocell */
    const Lc4kGiFuse *gi;       /* per GLB and input, gi_mux options each */
    Lc4kField mc[LC4K_MF_COUNT][2];   /* even, odd macrocells */
    Lc4kField io[LC4K_IF_COUNT][2];
    const Lc4kGlbFields *glb;
    Lc4kField global[LC4K_XF_COUNT];
    const Lc4kInput *inputs;    /* CLK0-3, then IN0... */
    int n_inputs;
    int goe_cell[2];            /* the I/O cells of the GOE0 and GOE1 pins */
    uint8_t pull[4];            /* enum Lc4kPull of each raw termination value */
    int osc_cell, timer_cell;   /* ZE: the feedback the oscillator and timer replace; else -1 */
} Lc4kDie;

enum Lc4kSeries { LC4K_SERIES_V, LC4K_SERIES_B, LC4K_SERIES_C, LC4K_SERIES_ZC, LC4K_SERIES_ZE };

typedef struct Lc4kDevice {
    const char *name;           /* "LC4064ZE", "LA4128V" */
    const Lc4kDie *die;
    int series;                 /* enum Lc4kSeries */
    uint32_t idcode, idmask;
    const Lc4kPackage *packages;
    int n_packages;
} Lc4kDevice;

extern const Lc4kDevice lc4k_devices[];
extern const int lc4k_n_devices;

static inline long lc4k_n_fuses(const Lc4kDie *die) { return (long)die->rows * die->cols; }

/* A device by name: "LC4064ZE-7TN100C", "LC4064ZE-TN100", "lc4064ze-tq100",
 * "lc4064zetq100", "LC4064ZE_TQFP100" or "LC4064ZE". *package is the
 * package when the name gives one, else NULL. Parts with two dies (the
 * LC4064V, B and C, the LC4256V, B and C, the LC4512V, B and C) need the
 * package or n_fuses (0: any) to tell them apart. Returns NULL for an
 * unknown name or an unknown package. */
const Lc4kDevice *lc4k_device_by_name(const char *name, unsigned long n_fuses,
                                      const Lc4kPackage **package);
/* The same; a name without a package selects among the dies of a part
 * (LC4512V: 128 or 208 I/O cells) the one with a package of pins pins
 * (0: any). */
const Lc4kDevice *lc4k_device_by_part(const char *name, unsigned long n_fuses, unsigned pins,
                                      const Lc4kPackage **package);
/* The part a fuse map of n_fuses names: name (given by the user) if not
 * NULL, else the first of a field "N DEVICE <part>" or "NOTE DEVICE NAME
 * :<part>" and a design text line "DEVICE NAME: <part>". NULL if there
 * is none or it is not a part of this fuse count. A part named without
 * its package takes the package of pins pins (the QP field), if any. */
const Lc4kDevice *lc4k_device_for_map(unsigned long n_fuses, unsigned pins, const char *name,
                                      const char *design,
                                      char *const *fields, size_t n_fields,
                                      const Lc4kPackage **package);
/* The part in a "DEVICE NAME: <part>" line of text, or in a field. */
int lc4k_named_part(const char *text, char *out, size_t size);
/* The package of a device by short name ("tq100"). */
const Lc4kPackage *lc4k_package(const Lc4kDevice *device, const char *name);
/* The dies of a fuse count: up to max of them, the number found. */
int lc4k_dies_by_fuses(unsigned long n_fuses, const Lc4kDie **out, int max);
/* "LC4064ZE-TN100" (Lattice part number without speed and temperature) */
void lc4k_part_name(const Lc4kDevice *device, const Lc4kPackage *package, char *out, size_t size);
/* "lc4064ze-tq100" */
void lc4k_short_name(const Lc4kDevice *device, const Lc4kPackage *package, char *out, size_t size);

/* Fuse positions. */
static inline long lc4k_fuse(const Lc4kDie *die, int row, int col)
{
    return (long)row * die->cols + col;
}
long lc4k_pt_fuse(const Lc4kDie *die, int glb, int pt, int gi, int complement);
const Lc4kGiFuse *lc4k_gi_options(const Lc4kDie *die, int glb, int gi);

/* The fuse of bit i of a field; -1 when the die has no such field or
 * cell. */
long lc4k_mc_bit(const Lc4kDie *die, int field, int cell, int i);
long lc4k_io_bit(const Lc4kDie *die, int field, int cell, int i);
long lc4k_glb_bit(const Lc4kDie *die, int field, int glb, int i);
long lc4k_global_bit(const Lc4kDie *die, int field, int i);
long lc4k_input_bit(const Lc4kDie *die, int field, int input, int i);
int lc4k_mc_bits(const Lc4kDie *die, int field, int cell);
int lc4k_io_bits(const Lc4kDie *die, int field, int cell);

/* Whether a macrocell has an I/O cell. */
static inline int lc4k_has_io(const Lc4kDie *die, int cell)
{
    return (die->io_mask[cell / LC4K_MCS] >> (cell % LC4K_MCS)) & 1;
}

/* Raw values; -1 when the die has no such field. */
int lc4k_mc_value(const uint8_t *fuses, const Lc4kDie *die, int field, int cell);
int lc4k_io_value(const uint8_t *fuses, const Lc4kDie *die, int field, int cell);
int lc4k_glb_value(const uint8_t *fuses, const Lc4kDie *die, int field, int glb);
int lc4k_global_value(const uint8_t *fuses, const Lc4kDie *die, int field);
int lc4k_input_value(const uint8_t *fuses, const Lc4kDie *die, int field, int input);

/* Write a raw value. */
void lc4k_set_mc(uint8_t *fuses, const Lc4kDie *die, int field, int cell, int value);
void lc4k_set_io(uint8_t *fuses, const Lc4kDie *die, int field, int cell, int value);
void lc4k_set_glb(uint8_t *fuses, const Lc4kDie *die, int field, int glb, int value);
void lc4k_set_global(uint8_t *fuses, const Lc4kDie *die, int field, int value);
void lc4k_set_input(uint8_t *fuses, const Lc4kDie *die, int field, int input, int value);

/* The source a GLB input selects: LC4K_SRC_NONE when no fuse is 0, -1
 * when more than one is. */
int lc4k_gi_source(const uint8_t *fuses, const Lc4kDie *die, int glb, int gi);
/* Select a source (LC4K_SRC_NONE: none); 0 when the input cannot. */
int lc4k_set_gi(uint8_t *fuses, const Lc4kDie *die, int glb, int gi, int src);

/* Mark in map (lc4k_n_fuses bytes) every fuse the tables describe. */
void lc4k_known_fuses(const Lc4kDie *die, uint8_t *map);

/* Names: "A12" for cell 12 (GLBs 16 up: "AX12"), "CLK2", "IN4". */
void lc4k_cell_name(int cell, char *out, size_t size);
void lc4k_source_name(int src, char *out, size_t size);

#endif
