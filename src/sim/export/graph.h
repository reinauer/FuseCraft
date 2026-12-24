/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_GRAPH_H
#define FUSECRAFT_GRAPH_H
#include <stdint.h>
#include "sim_equations.h"
#include "sim_seq.h"
#include "sim_export.h"

/* Node IDs 0 and 1 are constants. The graph owns all storage, including
 * pin names. IDs stay stable when the decoder's scratch pool goes away. */
enum gate { G_UNUSED, G_CONST, G_WIRE, G_NOT, G_AND, G_OR, G_XOR, G_PAD, G_STATE };
typedef struct {
    enum gate op;
    unsigned a, b;
} net_t;

/* cell names the macrocell or node that holds the storage or drives the
 * pad, in the decoder's own terms ("FB2_5", "A_M3", "MC17", "LC9"); empty
 * where the decoder does not know it. */
typedef struct {
    unsigned q, data, clock, enable, clear, preset, sync_set;
    int toggle, latch, init, reset_first, dual;
    char cell[16];
} storage_t;

/* power names the supply a package pin carries ("VCC", "GND", "VCCIO",
 * ...), nc marks a pin the package does not connect; both are package
 * facts from the device data, set only for pins that are no port. */
typedef struct {
    char name[256], ball[16], cell[16];
    unsigned drive, enable;
    int input, output, drain, termination, label_low, named, slow, nc;
    const char *power;
} pad_t;

typedef struct {
    char device[48], signature[19];
    unsigned count, capacity, npins, nregs;
    /* Graphs built from equations: nets 2 to nsignals + 1 are the
     * signals, and regs[] has the cell of each buried one; else 0. */
    unsigned nsignals;
    int package_known;  /* the decoder set the power and NC pins itself */
    /* ispMACH 4000ZE, when the decoder adds the oscillator (pins after the
     * package: OSCOUT, TIMEROUT, DYNOSCDIS, TIMERRES): the divider of a
     * used TIMEROUT, else 0 */
    unsigned long timer_divider;
    net_t *nets;
    pad_t *pins;
    storage_t *regs;
} graph_t;

void graph_init(graph_t *g, const char *device, unsigned nodes, unsigned pins, unsigned regs);
/* Optional one-based storage number per pin, zero for no direct Q. */
void graph_preload_cycle(unsigned char *state);
sim_seq_model_t *graph_sequence(graph_t *g, unsigned *binding, char *error, size_t size);
/* graph_sequence() with GRAPH_LOOP_STATE: each combinational loop holds
 * the levels it last settled at (see graph_find_loops) instead of
 * settling from unknown at every step. The cut nets are storage after
 * the registers, named L<net>, unknown at power-up. A loop settles from
 * its held levels once the logic before it has settled: first towards
 * unknown wherever its levels change, then towards the levels its gates
 * then give, so that a level is known only where every order of the
 * changes ends there. A loop that leaves a known level unknown although
 * its inputs are known oscillates or races; the outputs it reaches are
 * reported as unsettled.
 * GRAPH_LOOP_RACE (with GRAPH_LOOP_STATE) settles each loop with all its
 * cells as state instead (stored after the cut nets): three-valued
 * settling from the levels they held, so that a level is known only where
 * every order in which the cells switch ends there; a loop whose level
 * depends on that order is reported as a race. jedcompare steps a
 * counterexample again with it before it reports a difference. */
enum { GRAPH_LOOP_STATE = 1u << 0, GRAPH_LOOP_RACE = 1u << 1 };
sim_seq_model_t *graph_sequence_ex(graph_t *g, unsigned *binding, unsigned flags,
                                   char *error, size_t size);

/* Combinational loops: the strongly connected components of the nets
 * (a gate reads its operands, the pad of an output pin its drive and
 * enable; storage is a source), each cut at feedback nets until the rest
 * is acyclic. order lists every live net with its operands first, the
 * cut nets counting as sources; the nets of a loop are contiguous. */
typedef struct {
    unsigned first, end;        /* order[first..end) */
    unsigned cut, ncuts;        /* cuts[cut..cut+ncuts) */
} graph_loop_t;
typedef struct {
    unsigned *order, count;
    unsigned *cuts, ncuts;
    graph_loop_t *loops;
    unsigned nloops;
    unsigned char *is_cut;      /* per net */
} graph_loops_t;
/* Returns 0 when out of memory. */
int graph_find_loops(const graph_t *g, graph_loops_t *loops);
/* The same, cutting a net with prefer[net] set before any other of its
 * loop (prefer may be NULL). */
int graph_find_loops_prefer(const graph_t *g, graph_loops_t *loops, const unsigned char *prefer);
void graph_loops_free(graph_loops_t *loops);
/* The pin a net drives or is, the cell of a signal, or "net N". */
void graph_net_name(const graph_t *g, unsigned net, char *name, size_t size);
int graph_boolean(FILE *out, const graph_t *g, const char *format, char *error, size_t size);
void graph_free(graph_t *g);
sim_equations_t *matrix_equations(void);
void graph_pin(graph_t *g, unsigned pin, const char *label, int input, int output);
void graph_from_equations(graph_t *g, const sim_equations_t *e);
/* The power and unconnected pins of the library entry named like the
 * graph's device, unless the decoder gave them (package_known). */
void graph_package_pins(graph_t *g);
void jed95_graph(graph_t *g);
void jed4k_graph(graph_t *g);
/* jed4k_graph() with the ZE oscillator: OSCOUT and TIMEROUT become input
 * pins after the package, DYNOSCDIS and TIMERRES output pins (for
 * jedcompare --registers; the export formats refuse the oscillator). */
void jed4k_graph_oscillator(int on);
/* jed4k_graph() with the combinational hold loops of the map, as loops of
 * the graph (for jedcompare --registers, which cuts them). */
void jed4k_graph_loops(int on);
void jed150x_graph(graph_t *g);
enum { SIM_EXPORT_PROJECT = 1u << 3 };
void jed150x_project_check(void);
/* The device options of the active decoder (sim_load_options). */
void jed150x_options(sim_options_t *o);
void jed95_options(sim_options_t *o);
void jed4k_options(sim_options_t *o);
void jed4k_native_drain(int on);
/* MAX 7000 programming files: from the stream itself (max7opts.c). */
int sim_max7_options(sim_options_t *o, const char *path, const sim_equations_t *e);
void sim_max7_complement(sim_equations_t *e);
/* A CUPL .si file for the fuse map at path, with the pin names and
 * device of e: its expected levels are those of the map. */
int sim_write_vectors(FILE *out, const char *path, const char *library, const char *device,
                      unsigned flags, const sim_equations_t *e, const char *partno,
                      char *error, size_t size);
void cupl_device_name(sim_equations_t *e);
/* Per-signal original labels for names that CUPL cannot use. Keep them
 * outside the public fixed-size equation records. */
typedef char eq_label_t[80];
typedef struct {
    eq_label_t *labels;
    unsigned *virtual_pins; /* optional package position to virtual pin */
    char signature[19], partno[10];
    int printable;
} eq_metadata_t;
void jed_signature(const char *device, eq_metadata_t *meta);
int print_labeled_equations(FILE *out, const sim_equations_t *e, int format,
                            const eq_metadata_t *meta);
int sim_load_export(graph_t *graph, const char *path, const char *library, const char *device,
                    unsigned flags, sim_equations_t *equations, const char *pins, eq_metadata_t *meta,
                    char *error, size_t size);
int export_labels(graph_t *g, sim_equations_t *e, char **notes, const char *pins, eq_label_t **aliases,
                  char *error, size_t size);
#endif
