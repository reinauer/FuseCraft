/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, LinCUPL team
 *
 * target.h - the devices jed2svf programs.
 *
 * Each family (atf150x.c, xc95.c) writes the commands of a programming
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
} j2s_options;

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
} j2s_family;

struct j2s_target {
    const j2s_family *family;
    char name[32];          /* "ATF1502AS", "XC95144XL" */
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
 * "xc95144xl-10-tq100"), by the fuse count of a map, or by the IDCODE a
 * programming file checks.  1 if found. */
int j2s_by_name(const char *name, j2s_target *t);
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

#endif /* JED2SVF_TARGET_H */
