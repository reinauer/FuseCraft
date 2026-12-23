/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * jtag.h - the JTAG commands jed2svf writes, reads and plays.
 *
 * A programming file is a sequence of commands in the sense of SVF: shift
 * an instruction (SIR) or data (SDR) through the TAP, optionally comparing
 * what comes out of TDO, wait in a state (RUNTEST), move to a state
 * (STATE), and the settings that go with them.  The generators of the
 * device files (atf150x.c, xc95.c, lc4k.c) hand their commands to a
 * sink; the SVF and XSVF writers are sinks, and so is the player
 * (play.c), which runs them through a model of the device.  The SVF and XSVF readers turn a
 * file back into commands for a sink.
 *
 * Bit vectors are packed, bit i in byte i / 8 at position i % 8.  Bit 0 is
 * the first bit shifted, the last (rightmost) hex digit of an SVF value.
 */
#ifndef JED2SVF_JTAG_H
#define JED2SVF_JTAG_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* TAP controller states, in the order of the IEEE 1149.1 diagram */
enum jtag_state {
    JS_RESET, JS_IDLE,
    JS_DRSELECT, JS_DRCAPTURE, JS_DRSHIFT, JS_DREXIT1, JS_DRPAUSE, JS_DREXIT2, JS_DRUPDATE,
    JS_IRSELECT, JS_IRCAPTURE, JS_IRSHIFT, JS_IREXIT1, JS_IRPAUSE, JS_IREXIT2, JS_IRUPDATE,
    JS_COUNT
};

enum jtag_kind {
    JC_COMMENT,
    JC_SIR, JC_SDR, JC_HIR, JC_TIR, JC_HDR, JC_TDR,
    JC_RUNTEST, JC_STATE, JC_ENDIR, JC_ENDDR, JC_FREQUENCY, JC_TRST,
    JC_SDR_PART             /* XSVF XSDRB/C/E: part of a data shift */
};

enum jtag_trst { TRST_ON, TRST_OFF, TRST_Z, TRST_ABSENT };

#define JTAG_MAX_PATH 32

typedef struct jtag_cmd {
    enum jtag_kind kind;
    unsigned long where;        /* line (SVF) or byte offset (XSVF) for messages */
    const char *text;           /* JC_COMMENT */
    /* shifts: length in bits and the values; tdo NULL: no comparison;
     * mask NULL: every bit compared; smask NULL: all bits care */
    unsigned long len;
    const uint8_t *tdi, *tdo, *mask, *smask;
    /* JC_RUNTEST: run_count clocks of TCK (run_sck 0) or SCK (1) and at
     * least min_time seconds (< 0: none); run_state and end_state -1 when
     * the command does not name them */
    int run_state, end_state;
    unsigned long run_count;
    int run_sck;
    double min_time, max_time;
    /* JC_STATE: the states to pass through, the last one stable;
     * JC_ENDIR / JC_ENDDR: path[0] */
    int path[JTAG_MAX_PATH];
    int npath;
    double freq;                /* JC_FREQUENCY: Hz, 0 for the default */
    int trst;                   /* JC_TRST: enum jtag_trst */
    int part_begin, part_end;   /* JC_SDR_PART: enter Shift-DR first /
                                 * leave to the ENDDR state after */
} jtag_cmd;

typedef struct jtag_sink jtag_sink;
struct jtag_sink {
    /* Take one command; 0 stops the run (the sink has reported why). */
    int (*put)(jtag_sink *sink, const jtag_cmd *cmd);
};

/* Bits */
static inline int bit_get(const uint8_t *v, size_t i) { return v[i >> 3] >> (i & 7) & 1; }
static inline void bit_put(uint8_t *v, size_t i, int b)
{
    if (b) v[i >> 3] |= (uint8_t)(1u << (i & 7));
    else v[i >> 3] &= (uint8_t)~(1u << (i & 7));
}
static inline size_t bit_bytes(size_t bits) { return (bits + 7) / 8; }

/* Names of states as SVF writes them ("IDLE", "DRPAUSE", ...); -1 for an
 * unknown name */
const char *jtag_state_name(int state);
int jtag_state_by_name(const char *name);
/* 1 for the stable states RESET, IDLE, DRPAUSE and IRPAUSE */
int jtag_state_stable(int state);
/* The state after one TCK with TMS = tms */
int jtag_next_state(int state, int tms);

/* Commands for the generators.  Each returns the sink's answer. */
int jtag_comment(jtag_sink *s, const char *text);
int jtag_sir(jtag_sink *s, unsigned long len, uint32_t tdi);
int jtag_sir_check(jtag_sink *s, unsigned long len, uint32_t tdi, uint32_t tdo, uint32_t mask);
int jtag_sdr(jtag_sink *s, unsigned long len, const uint8_t *tdi, const uint8_t *tdo, const uint8_t *mask);
int jtag_sdr32(jtag_sink *s, unsigned long len, uint32_t tdi, int check, uint32_t tdo, uint32_t mask);
int jtag_runtest_tck(jtag_sink *s, unsigned long count);
int jtag_runtest_sec(jtag_sink *s, double seconds);
/* RUNTEST IDLE: at least count clocks of TCK and seconds */
int jtag_runtest(jtag_sink *s, unsigned long count, double seconds);
int jtag_state(jtag_sink *s, int state);
int jtag_end_states(jtag_sink *s, int endir, int enddr);
int jtag_frequency(jtag_sink *s, double hz);
int jtag_trst_cmd(jtag_sink *s, int mode);
int jtag_chain_none(jtag_sink *s);   /* HIR, TIR, HDR, TDR 0: a single device */

/* A sink that hands every command to two sinks */
typedef struct {
    jtag_sink sink;
    jtag_sink *a, *b;
} jtag_tee;
void jtag_tee_init(jtag_tee *tee, jtag_sink *a, jtag_sink *b);

/* Writers (svf.c, xsvf.c).  jtag_*_finish flushes and reports write
 * errors; 1 on success. */
typedef struct svf_writer svf_writer;
svf_writer *svf_writer_new(FILE *fp);
jtag_sink *svf_writer_sink(svf_writer *w);
int svf_writer_finish(svf_writer *w);   /* also frees */

typedef struct xsvf_writer xsvf_writer;
/* repeat: the XREPEAT count (retries of a failed TDO comparison) */
xsvf_writer *xsvf_writer_new(FILE *fp, int repeat);
jtag_sink *xsvf_writer_sink(xsvf_writer *w);
int xsvf_writer_finish(xsvf_writer *w);  /* also frees */

/* Readers: hand the commands of a file in memory to a sink.  name is
 * used in messages.  Return 1, or 0 after an error message. */
int svf_read(const char *name, const char *text, size_t size, jtag_sink *sink);
int xsvf_read(const char *name, const uint8_t *data, size_t size, jtag_sink *sink);
/* 1 if the data look like an XSVF file rather than SVF text */
int xsvf_detect(const uint8_t *data, size_t size);

/* A sink that prints the commands one per line with every value resolved
 * (for comparing files of different writers) */
typedef struct {
    jtag_sink sink;
    FILE *fp;
    int comments;
} jtag_trace;
void jtag_trace_init(jtag_trace *t, FILE *fp, int comments);

/* Messages: "jed2svf: " and the text on stderr */
void j2s_error(const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;
void *j2s_alloc(size_t size);   /* calloc that exits when out of memory */

#endif /* JED2SVF_JTAG_H */
