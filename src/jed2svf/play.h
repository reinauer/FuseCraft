/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * play.h - running JTAG commands through a model of a device.
 *
 * The player is a sink (jtag.h).  It walks the TAP controller through the
 * states each command passes (the paths SVF prescribes) and tells the
 * model of the device what happens on the way: Test-Logic-Reset, the
 * capture and update of the instruction and data registers, and the time
 * spent in Run-Test/Idle.  It compares what the model shifts out with the
 * TDO values of the file and counts the differences.
 *
 * Header and trailer bits (HIR, TIR, HDR, TDR) belong to the other
 * devices of a chain; the model sees only the bits of SIR and SDR, as the
 * device itself would.
 *
 * Values have a known mask: the model leaves bits unknown where it cannot
 * tell what the device holds (flash that was neither erased nor
 * programmed, registers it does not model).  Unknown bits are not
 * compared; a data shift that reads back a whole register hands what the
 * file expects for them to the model (learn), so that a file that only
 * verifies still shows the fuses it expects.
 */
#ifndef JED2SVF_PLAY_H
#define JED2SVF_PLAY_H

#include "jtag.h"

typedef struct jtag_model jtag_model;
struct jtag_model {
    unsigned ir_len;
    void (*reset)(jtag_model *m);
    void (*capture_ir)(jtag_model *m, uint8_t *bits, uint8_t *known);
    void (*update_ir)(jtag_model *m, const uint8_t *bits);
    unsigned long (*dr_length)(jtag_model *m);
    void (*capture_dr)(jtag_model *m, uint8_t *bits, uint8_t *known);
    void (*update_dr)(jtag_model *m, const uint8_t *bits);
    /* seconds in Run-Test/Idle; < 0 when the file gives no way to tell */
    void (*idle)(jtag_model *m, double seconds);
    /* optional: the values the file expects for the unknown bits
     * (known 0) of the register captured last; mask: the bits compared */
    void (*learn)(jtag_model *m, const uint8_t *expected, const uint8_t *mask,
                  const uint8_t *known);
    /* where the command being played comes from, for the model's messages */
    unsigned long where;
};

typedef struct jtag_player jtag_player;
jtag_player *jtag_player_new(jtag_model *m, const char *name);
jtag_sink *jtag_player_sink(jtag_player *p);
/* differences between the file's TDO values and the model */
unsigned long jtag_player_mismatches(const jtag_player *p);
/* 1 if waits could not be checked (clock counts without FREQUENCY) */
int jtag_player_untimed(const jtag_player *p);
void jtag_player_free(jtag_player *p);

/* For models: report a problem at the command being played. */
void jtag_model_note(jtag_model *m, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
/* The name the notes use */
void jtag_model_set_name(const char *name);

#endif /* JED2SVF_PLAY_H */
