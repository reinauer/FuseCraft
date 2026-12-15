/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, LinCUPL team
 *
 * target.h - the devices jed2svf programs.
 *
 * Each family (atf150x.c, xc95.c, lc4k.c, max7.c) writes the commands of a programming
 * file from a fuse map (generate) and models the device's TAP and
 * in-system programming logic so that a file can be played back into a
 * fuse map (model_new, model_fuses).
 */
#ifndef JED2SVF_TARGET_H
#define JED2SVF_TARGET_H

#include "jtag.h"
#include "play.h"

enum j2s_mode {
    J2S_PROGRAM,        /* erase, program, verify (each part optional) */
    J2S_VERIFY,         /* compare the device with the fuse map */
    J2S_ERASE,
    J2S_BLANK           /* check that the device is erased */
};

typedef struct j2s_options {
    enum j2s_mode mode;
    int erase;          /* J2S_PROGRAM: erase first */
    int verify;         /* J2S_PROGRAM: verify after programming */
    int protect;        /* set the read protection at the end */
    const char *source; /* the input file, for the comments */
    unsigned checksum;  /* its fuse checksum */
    int has_usercode;   /* the fuse map has a U field: */
    uint32_t usercode;  /* its value, for the families that program it */
} j2s_options;

/* What a model holds besides the fuses */
typedef struct j2s_model_info {
    int usercode_known;
    uint32_t usercode;
    int protect;        /* the read protection is set */
} j2s_model_info;

typedef struct j2s_target j2s_target;

typedef struct j2s_family {
    const char *name;
    int (*generate)(const j2s_target *t, const uint8_t *fuses, const j2s_options *o, jtag_sink *s);
    jtag_model *(*model_new)(const j2s_target *t);
    /* the fuse map the model holds; *unknown: fuses it cannot tell (left
     * at their erased state) */
    void (*model_fuses)(jtag_model *m, uint8_t *fuses, unsigned long *unknown);
    void (*model_free)(jtag_model *m);
    /* set the read protection in a fuse map (as --protect programs it) */
    void (*protect)(const j2s_target *t, uint8_t *fuses);
    /* NULL, or the USERCODE and read protection the model holds (when
     * they are not fuses of the map) */
    void (*model_info)(jtag_model *m, j2s_model_info *info);
    int name_field;     /* a fuse map names the part in an N DEVICE field */
    int usercode;       /* the files program the USERCODE of the U field */
} j2s_family;

struct j2s_target {
    const j2s_family *family;
    char name[32];          /* "ATF1502AS", "XC95144XL", "LC4064ZE" */
    char part[48];          /* the name the fuse map or -d gave, for the JEDEC header */
    unsigned long nfuses;
    uint32_t idcode, idmask;
    unsigned ir_len;
    uint32_t ir_idcode;     /* the IDCODE instruction */
    int xsvf_repeat;        /* XREPEAT of the XSVF files */
    const void *dev;        /* the family's device description */
    const void *package;
    unsigned pins;          /* of the package, 0 if not known */
};

/* Look a device up by a name ("ATF1504AS", "f1504plcc84",
 * "xc95144xl-10-tq100", "LC4064ZE-TN100"; nfuses, if not 0, tells the
 * dies of an LC4000 part apart), by the fuse count of a map, or by the
 * IDCODE a programming file checks.  1 if found. */
int j2s_by_name(const char *name, unsigned long nfuses, j2s_target *t);
int j2s_by_fuses(unsigned long nfuses, j2s_target *t);
int j2s_by_idcode(unsigned ir_len, uint32_t ir_idcode, uint32_t idcode, uint32_t mask, j2s_target *t);
/* The names of the devices, for --help */
void j2s_list_devices(FILE *fp);

/* atf150x.c */
extern const j2s_family atf150x_family;
int atf150x_by_name(const char *name, j2s_target *t);
int atf150x_by_fuses(unsigned long nfuses, j2s_target *t);
int atf150x_by_idcode(uint32_t idcode, uint32_t mask, j2s_target *t);
void atf150x_list(FILE *fp);
/* JEDEC fuse <-> flash word address and bit; -1 / 0 where there is none */
int atf150x_jed_to_flash(const j2s_target *t, unsigned long fuse, unsigned *address, unsigned *bit);
long atf150x_flash_to_jed(const j2s_target *t, unsigned address, unsigned bit);
unsigned atf150x_word_width(const j2s_target *t, unsigned address);

/* xc95.c */
extern const j2s_family xc95_family;
int xc95_by_name(const char *name, j2s_target *t);
int xc95_by_fuses(unsigned long nfuses, j2s_target *t);
int xc95_by_idcode(uint32_t idcode, uint32_t mask, j2s_target *t);
void xc95_list(FILE *fp, int xl);
/* the fuse of bit b of block fb's byte of the word at a JTAG address, -1
 * if there is none */
long xc95_address_fuse(const j2s_target *t, uint32_t address, unsigned fb, int b);

/* lc4k.c */
extern const j2s_family lc4k_family;
int lc4k_by_name(const char *name, unsigned long nfuses, j2s_target *t);
/* the part a fuse map names in an N DEVICE or NOTE DEVICE NAME field or
 * a DEVICE NAME line (the fuse count alone does not tell the part) */
int lc4k_by_map(unsigned long nfuses, unsigned pins, const char *design, char *const *fields,
                size_t nfields, j2s_target *t);
int lc4k_by_idcode(uint32_t idcode, uint32_t mask, j2s_target *t);
void lc4k_list(FILE *fp);

/* max7.c: the EPM7032S, EPM7064S and EPM7128S, programmed from their POF */
extern const j2s_family max7_family;
int max7_by_name(const char *name, j2s_target *t);
int max7_by_fuses(unsigned long nfuses, j2s_target *t);
/* by the length of the address register a programming file shifts */
int max7_by_address_length(unsigned long len, j2s_target *t);
void max7_list(FILE *fp);
/* 1 if every bit of the POF has a known place in the device (or holds
 * the value it holds in every published file), the security bit is off
 * and no global output enable of an unconfirmed place is used; else 0
 * after a message */
int max7_check(const j2s_target *t, const uint8_t *fuses, int security);

#endif /* JED2SVF_TARGET_H */
