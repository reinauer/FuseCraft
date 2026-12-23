/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_cfg.h - the configuration of an XC9500XL or XC9500 device, between
 * the placement and the fuse map.
 *
 * A configuration holds every setting of the device by meaning: per
 * function block the source of each of its inputs and per macrocell the
 * inputs of its five product terms and its multiplexer fields; then the
 * block and global fields. Fields are kept as the raw value of their fuses
 * (xc95_dev.h, the first fuse as the most significant bit, inversion
 * applied), so that every fuse map the tables describe has exactly one
 * configuration and the conversion both ways is lossless. The value 0 of
 * a field or block input selector is its erased fuses.
 *
 * The XC9500 adds per block input the macrocells of its wired AND (the
 * fuse values: a set bit puts the macrocell in, which is the erased
 * state) and, on the XC95288, the input buffer fuses of the pads.
 *
 * xc95_cfg_encode writes the fuse image of a configuration,
 * xc95_cfg_decode reads it back from one. xc95_cfgtext.c reads and writes
 * the text form, xc95_jed.c the JEDEC file.
 */
#ifndef XC95_CFG_H
#define XC95_CFG_H

#include <stdint.h>
#include <stdio.h>

#include "xc95_dev.h"

/* A product term: the block inputs it uses, true and complemented (bit im).
 * Both bits of one input set make the term constant 0; no bit set makes it
 * constant 1 when the term is used. */
typedef struct Xc95Term {
    uint64_t pos, neg;
} Xc95Term;

/* The fields of a macrocell, in the order of xc95_mc_fields[]. */
enum Xc95McFieldId {
    XC95_MF_PT_ALLOC0, XC95_MF_PT_ALLOC1, XC95_MF_PT_ALLOC2, XC95_MF_PT_ALLOC3,
    XC95_MF_PT_ALLOC4,
    XC95_MF_PT_HP0, XC95_MF_PT_HP1, XC95_MF_PT_HP2, XC95_MF_PT_HP3, XC95_MF_PT_HP4,
    XC95_MF_SUM_HP, XC95_MF_INV, XC95_MF_IMPORT_UP, XC95_MF_IMPORT_DOWN,
    XC95_MF_EXPORT_DIR, XC95_MF_CLK, XC95_MF_CLK_INV, XC95_MF_CE, XC95_MF_RST,
    XC95_MF_SET, XC95_MF_REG, XC95_MF_INIT, XC95_MF_OUT, XC95_MF_OE, XC95_MF_OE_INV,
    XC95_MF_GND, XC95_MF_SLEW, XC95_MF_IOB_OE, XC95_MF_UIM_OE, XC95_MF_UIM_INV,
    XC95_MF_COUNT
};

enum Xc95BlockFieldId {
    XC95_BF_ENABLE, XC95_BF_EXPORT_ENABLE, XC95_BF_PULLUP_DISABLE, XC95_BF_READ_PROT,
    XC95_BF_WRITE_PROT, XC95_BF_READ_PROT_B,
    XC95_BF_COUNT
};

enum Xc95GlobalFieldId {
    XC95_GF_FCLK0, XC95_GF_FCLK1, XC95_GF_FCLK2,
    XC95_GF_FOE0, XC95_GF_FOE1, XC95_GF_FOE2, XC95_GF_FOE3,
    XC95_GF_FSR_INV, XC95_GF_TERM, XC95_GF_USERCODE,
    /* XC9500 */
    XC95_GF_FCLK0_MUX, XC95_GF_FCLK1_MUX, XC95_GF_FCLK2_MUX,
    XC95_GF_FCLK0_INV, XC95_GF_FCLK1_INV, XC95_GF_FCLK2_INV,
    XC95_GF_FOE0_MUX, XC95_GF_FOE1_MUX, XC95_GF_FOE2_MUX, XC95_GF_FOE3_MUX,
    XC95_GF_FOE0_INV, XC95_GF_FOE1_INV, XC95_GF_FOE2_INV, XC95_GF_FOE3_INV,
    XC95_GF_COUNT
};

/* Name of a field in the text form and where the tables keep it. Two
 * fields of different families may share a name (the XL's clock enable
 * "fclk0" and the XC9500's clock multiplexer "fclk0"). */
typedef struct Xc95FieldDesc {
    const char *name;           /* "clk", "ce", "pt0" ... */
    size_t offset;              /* of the Xc95Field in its layout struct */
} Xc95FieldDesc;

extern const Xc95FieldDesc xc95_mc_fields[XC95_MF_COUNT];
extern const Xc95FieldDesc xc95_block_fields[XC95_BF_COUNT];
extern const Xc95FieldDesc xc95_global_fields[XC95_GF_COUNT];

typedef struct Xc95McCfg {
    Xc95Term pt[XC95_PTS];
    uint32_t field[XC95_MF_COUNT];
} Xc95McCfg;

typedef struct Xc95FbCfg {
    uint16_t imux[XC95_MAX_IMUX];   /* raw selector bits of each block input */
    uint32_t field[XC95_BF_COUNT];
    Xc95McCfg mc[XC95_MCS];
    /* XC9500: per block input and source block the macrocells (bit mc)
     * in the wired AND */
    uint32_t uim[XC95_UIM_INPUTS][XC95_MAX_FBS];
} Xc95FbCfg;

typedef struct Xc95Config {
    const Xc95Device *device;
    const Xc95Package *package;     /* NULL: none named */
    char part[48];                  /* as named: "xc95144xl-10-tq100" */
    uint32_t global[XC95_GF_COUNT];
    Xc95FbCfg fb[XC95_MAX_FBS];
    uint8_t ibuf[XC95_MAX_FBS * XC95_MCS]; /* XC95288: input buffer fuses programmed,
                                            * bit 0 copy 0, bit 1 copy 1 */
} Xc95Config;

/* The Xc95Field of a macrocell, block or global field of the device. */
const Xc95Field *xc95_mc_field(const Xc95Device *device, int id);
const Xc95Field *xc95_block_field(const Xc95Device *device, int id);
const Xc95Field *xc95_global_field(const Xc95Device *device, int id);

/* An erased configuration of the part ("xc95144xl-10-tq100",
 * "xc9572-15-pc84"). Returns 0 and a message in err for an unknown part. */
int xc95_cfg_init(Xc95Config *cfg, const char *part, char *err, size_t err_size);

/* Raw bits of a field for one of its values (enum Xc95Value), -1 if the
 * field has no such value. */
long xc95_field_choice(const Xc95Field *field, int value);

/* The selector bits of block input im for a source, -1 if it cannot
 * select it. kind XC95_SRC_NONE selects nothing, XC95_SRC_UIM the wired
 * AND (mc does not matter); for XC95_SRC_FBK mc is the macrocell number
 * in the device or its number in the block. */
long xc95_imux_choice(const Xc95Device *device, int im, int kind, int mc);

/* The wired-AND mask of an erased block input: every macrocell of the
 * source block in. */
#define XC95_UIM_ALL ((1u << XC95_MCS) - 1)

/* Fuse image (device->n_fuses states 0/1) of a configuration. Returns 0
 * and a message in err if a field holds bits the device has no fuse for
 * or a block input selector a combination its multiplexer lacks. */
int xc95_cfg_encode(const Xc95Config *cfg, uint8_t *fuses, char *err, size_t err_size);

/* Configuration of a fuse image of cfg->device (cfg set up by
 * xc95_cfg_init). */
void xc95_cfg_decode(Xc95Config *cfg, const uint8_t *fuses);

/* Text form (xc95_cfgtext.c). */
int xc95_cfg_read(FILE *fp, const char *file_name, Xc95Config *cfg, char *err, size_t err_size);
void xc95_cfg_write(FILE *fp, const Xc95Config *cfg);

/* JEDEC file (xc95_jed.c): the fuse map of a configuration. */
int xc95_jed_write(FILE *fp, const Xc95Config *cfg, const uint8_t *fuses, const char *note);

/* Macrocell name "FB3_12" (block and macrocell from 1) of macrocell
 * number fb * 18 + mc, and back; -1 for a bad name. */
void xc95_mc_name(char *out, size_t size, int number);
int xc95_parse_mc_name(const Xc95Device *device, const char *name);

#endif
