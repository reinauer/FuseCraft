/*
 * edif.h - EDIF 2 0 0 netlist reader
 *
 * Reads an EDIF netlist, catalogs the netlist views of its libraries,
 * resolves cell and view references, flattens the hierarchy of the design
 * into wires and lists the bits of the top cell's ports.  What the leaf
 * cells mean is left to the fitter: it lowers r->leaves and r->ports into
 * its own netlist and may hang its own objects on the wires (EdWire.user)
 * and its own state on the reader (EdRead.client).
 *
 * Display names never participate in EDIF symbol lookup; identifiers and
 * keywords are case insensitive.  Errors are written to r->msg as
 * "file:line: EDIF: message" and leave through longjmp(r->failed, 1), so a
 * caller of ed_load (and of every function that may fail) does the setjmp.
 * All memory of a netlist belongs to the reader and is freed by ed_release.
 */
#ifndef FUSECRAFT_EDIF_H
#define FUSECRAFT_EDIF_H

#include <setjmp.h>
#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A list or an atom (identifier, integer or string) of the netlist. */
typedef struct EdNode {
    char *text;
    int line, string;
    struct EdNode *child, *next;
} EdNode;

/* A port of a view; an array port spans width bits from offset on. */
typedef struct EdPort {
    const char *id, *name;
    EdNode *node;
    int direction, offset, width, rank, dims[8];
    struct EdPort *next;
} EdPort;

/* A netlist view of a cell; model is the cell's display name. */
typedef struct EdView {
    const char *library, *cell, *name, *model;
    EdNode *node, *contents;
    EdPort *ports;
    int width, active;
    struct EdView *next;
} EdView;

/* One bit of a port of an instance.  Joined wires share a root
 * (ed_root); number counts from 1 in creation order.  drivers, read,
 * sequential, pad and user are the client's. */
typedef struct EdWire {
    struct EdWire *parent;
    int rank, number, connected, drivers, read, sequential, pad;
    void *user;
} EdWire;

/* An instance of a view after flattening, with one wire per port bit. */
typedef struct EdFrame {
    const char *id, *name;
    EdView *view;
    EdNode *node;
    EdWire **wires;
    unsigned char *used;
    struct EdFrame *next, *leaf_next;
} EdFrame;

/* One bit of a port of the top cell; mapped and pin are the client's. */
typedef struct EdTop {
    const char *name;
    EdNode *node;
    char mapped[256];
    int direction, pin;
    EdWire *wire;
    struct EdTop *next;
} EdTop;

typedef struct EdBlock EdBlock;
typedef struct EdRead {
    FILE *file, *msg;
    const char *filename;
    int ch, line, nodes, nwires, wire_capacity;
    int max_ports;              /* top port bits allowed, 0: no limit */
    const char *ports_error;    /* the message when there are more */
    size_t allocated;
    jmp_buf failed;
    EdBlock *blocks;
    EdView *views;
    EdFrame *leaves;            /* instances without contents */
    EdTop *ports;               /* bits of the top ports in order */
    EdWire **wire_list;         /* all nwires wires in creation order */
    void *client;
} EdRead;

enum { ED_INPUT = 1, ED_OUTPUT = 2, ED_INOUT = 3 };

/* Prepare r to read file; messages name filename and go to msg. */
void ed_init(EdRead *r, FILE *file, const char *filename, FILE *msg);
/* Read, check and flatten the netlist, then list the top ports. */
void ed_load(EdRead *r);
/* Free everything the reader allocated (not r itself). */
void ed_release(EdRead *r);

/* 1 if a and b are equal ignoring case; NULL only equals NULL. */
int ed_ieq(const char *a, const char *b);

void *ed_alloc(EdRead *r, size_t size);
char *ed_string(EdRead *r, const char *text);
void ed_error(EdRead *r, EdNode *node, const char *format, ...);
int ed_is(EdNode *node, const char *tag);
EdNode *ed_arg(EdNode *node, int index);
EdNode *ed_find(EdRead *r, EdNode *node, const char *tag);
const char *ed_atom(EdRead *r, EdNode *node);
const char *ed_name(EdRead *r, EdNode *node, int display);
EdWire *ed_root(EdWire *wire);
EdPort *ed_port(EdRead *r, EdView *view, const char *name, EdNode *where);

#ifdef __cplusplus
}
#endif

#endif
