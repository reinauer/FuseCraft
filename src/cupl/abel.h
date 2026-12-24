/* SPDX-License-Identifier: BSD-2-Clause
 * ABEL-HDL front end: shared declarations of the lexer (abel_lex.c), the
 * logic network and expression values (abel_logic.c), the parser
 * (abel_parse.c) and the CUPL writer (abel_emit.c).
 *
 * The parser reads one module and evaluates its expressions at once into
 * a shared logic network: sets become lists of single-bit nodes, numbers
 * stay 128-bit values until they meet a signal. Equations are kept per
 * bit; the writer combines them, resolves feedback and polarity for the
 * selected device and writes CUPL source for the compiler phases.
 */
#ifndef FUSECRAFT_ABEL_H
#define FUSECRAFT_ABEL_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* ---------------------------------------------------------------- numbers */

/* ABEL computes with 128-bit unsigned numbers */
typedef struct {
    uint64_t lo, hi;
} abel_num;

abel_num abel_num_from(uint64_t v);
int abel_num_is_zero(abel_num a);
int abel_num_bit(abel_num a, int bit);
abel_num abel_num_not(abel_num a);
abel_num abel_num_and(abel_num a, abel_num b);
abel_num abel_num_or(abel_num a, abel_num b);
abel_num abel_num_xor(abel_num a, abel_num b);
abel_num abel_num_add(abel_num a, abel_num b);
abel_num abel_num_sub(abel_num a, abel_num b);
abel_num abel_num_neg(abel_num a);
abel_num abel_num_mul(abel_num a, abel_num b);
/* division by zero yields zero; *ok is cleared */
abel_num abel_num_divmod(abel_num a, abel_num b, abel_num *rem, int *ok);
abel_num abel_num_shl(abel_num a, unsigned n);
abel_num abel_num_shr(abel_num a, unsigned n);
int abel_num_cmp(abel_num a, abel_num b);
/* number of significant bits (0 for zero) */
int abel_num_width(abel_num a);
/* the value if it fits in 32 bits, else -1 */
long abel_num_small(abel_num a);

/* ----------------------------------------------------------------- tokens */

enum {
    AT_EOF,
    AT_IDENT,
    AT_NUMBER,
    AT_STRING,
    AT_SPECIAL,     /* .C. .X. ... (id: AS_*) */
    AT_KEYWORD,     /* id: AK_* */
    AT_OP           /* id: AO_* */
};

enum {
    AK_ASYNC_RESET, AK_CASE, AK_CYCLE, AK_DECLARATIONS, AK_DEVICE, AK_ELSE,
    AK_ENABLE, AK_END, AK_ENDCASE, AK_ENDWITH, AK_EQUATIONS, AK_EXTERNAL,
    AK_FLAG, AK_FUNCTIONAL_BLOCK, AK_FUSES, AK_GOTO, AK_IF, AK_IN,
    AK_INTERFACE, AK_ISTYPE, AK_LIBRARY, AK_MACRO, AK_MODULE, AK_NODE,
    AK_OPTIONS, AK_PIN, AK_PROPERTY, AK_STATE, AK_STATE_DIAGRAM,
    AK_STATE_REGISTER, AK_SYNC_RESET, AK_TEST_VECTORS, AK_THEN, AK_TITLE,
    AK_TRACE, AK_TRUTH_TABLE, AK_WAIT, AK_WHEN, AK_WITH, AK_XOR_FACTORS,
    AK_COUNT
};

enum {
    AO_NOT, AO_AND, AO_OR, AO_XOR, AO_XNOR,
    AO_EQ, AO_NE, AO_LT, AO_LE, AO_GT, AO_GE,
    AO_PLUS, AO_MINUS, AO_MUL, AO_DIV, AO_MOD, AO_SHL, AO_SHR,
    AO_ASSIGN, AO_REGASSIGN, AO_DCASSIGN, AO_DCREGASSIGN,
    AO_ARROW, AO_REGARROW,
    AO_LPAREN, AO_RPAREN, AO_LBRACK, AO_RBRACK, AO_LBRACE, AO_RBRACE,
    AO_COMMA, AO_SEMI, AO_COLON, AO_RANGE, AO_DOT, AO_QUESTION,
    AO_COUNT
};

/* special constants */
enum { AS_C, AS_D, AS_F, AS_K, AS_P, AS_U, AS_X, AS_Z, AS_SV };

#define ABEL_NAME_MAX 64

typedef struct {
    int type;
    int id;                     /* AK_*, AO_*, AS_* (AS_SV: +level*16) */
    char text[ABEL_NAME_MAX];   /* identifier or keyword as written */
    abel_num num;               /* AT_NUMBER, also AT_STRING read as a number */
    char *str;                  /* AT_STRING: its characters (lexer owned) */
    const char *file;
    int line;
} abel_tok;

typedef struct abel_lexer abel_lexer;

abel_lexer *abel_lex_open(const char *path, FILE *msg);
void abel_lex_close(abel_lexer *lx);
/* next token; the lexer keeps the last string until the next call */
void abel_lex_next(abel_lexer *lx, abel_tok *tok);
/* text of a token for messages */
const char *abel_tok_text(const abel_tok *tok, char *buf, size_t size);
/* @radix etc. state the parser may query */
int abel_lex_alternate(const abel_lexer *lx);
int abel_lex_dcset(const abel_lexer *lx);   /* @dcset (1), @onset (0) */
/* @carry n: carry chains are cut every n bits (0: not cut) */
int abel_lex_carry(const abel_lexer *lx);
int abel_lex_errors(const abel_lexer *lx);
const char *abel_lex_main_file(const abel_lexer *lx);
/* constants the module declares, for the expressions of directives:
 * returns 1 and the value if name is a numeric constant */
void abel_lex_set_constants(abel_lexer *lx, int (*fn)(void *ctx, const char *name, long *value),
                            void *ctx);
/* for @setsize: returns 1 and the number of elements if name is a set
 * constant or a signal (called with the context of the constants) */
void abel_lex_set_widths(abel_lexer *lx, int (*fn)(void *ctx, const char *name, long *value));

/* -------------------------------------------------------------- messages */

typedef struct {
    FILE *out;
    int errors, warnings;
} abel_diag;

void abel_error(abel_diag *d, const char *file, int line, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 4, 5)))
#endif
    ;
void abel_warning(abel_diag *d, const char *file, int line, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 4, 5)))
#endif
    ;

/* ---------------------------------------------------------- logic network */

enum { AN_ZERO, AN_ONE, AN_DC, AN_REF, AN_NOT, AN_AND, AN_OR, AN_XOR };

typedef struct {
    uint8_t op;
    int a, b;                   /* operands; AN_REF: signal and extension */
} abel_node;

/* dot extensions; on the right side of an equation only the feedback
 * kinds are allowed */
enum {
    AX_NONE,
    /* feedback */
    AX_FB, AX_Q, AX_PIN, AX_COM,
    /* targets (AX_D is also combinational feedback on the right side) */
    AX_D, AX_T, AX_J, AX_K, AX_S, AX_R, AX_CLK, AX_OE, AX_AR, AX_AP,
    AX_SR, AX_SP, AX_CE, AX_LE, AX_LH, AX_ACLR, AX_ASET, AX_CLR, AX_SET,
    AX_PR, AX_RE, AX_FC, AX_LD,
    AX_COUNT
};
const char *abel_ext_name(int ext);
int abel_ext_lookup(const char *name);

typedef struct abel_net abel_net;

abel_net *abel_net_new(void);
void abel_net_free(abel_net *n);
const abel_node *abel_net_node(const abel_net *n, int id);
int abel_net_count(const abel_net *n);
int abel_n_const(abel_net *n, int one);
int abel_n_dc(abel_net *n);
/* a special constant (AS_*): .X. is the don't care, the others are
 * don't cares in logic that test vectors tell apart */
int abel_n_special(abel_net *n, int as);
/* whether a node is .X. or another special constant */
int abel_n_is_dc(const abel_net *n, int a);
int abel_n_ref(abel_net *n, int sig, int ext);
/* make every reference to a signal s < count one to map[s] */
void abel_net_remap(abel_net *n, const int *map, int count);
int abel_n_not(abel_net *n, int a);
int abel_n_and(abel_net *n, int a, int b);
int abel_n_or(abel_net *n, int a, int b);
int abel_n_xor(abel_net *n, int a, int b);
/* a ? b : c */
int abel_n_mux(abel_net *n, int a, int b, int c);

/* --------------------------------------------------------------- values */

enum { AV_NUM, AV_BIT, AV_SET };

typedef struct {
    int kind;
    abel_num num;               /* AV_NUM */
    int n;                      /* AV_BIT: 1, AV_SET: number of elements */
    int *bits;                  /* AV_BIT/AV_SET: nodes, most significant first */
    int special;                /* AV_BIT from a special constant: AS_* + 1 */
} abel_val;

/* values are allocated from an arena that lives as long as the module */
typedef struct abel_arena abel_arena;
abel_arena *abel_arena_new(void);
void abel_arena_free(abel_arena *a);
void *abel_arena_alloc(abel_arena *a, size_t size);
char *abel_arena_strdup(abel_arena *a, const char *s);

typedef struct {
    abel_net *net;
    abel_arena *arena;
    abel_diag *diag;
    const char *file;           /* position for messages */
    int line;
    /* @carry: adders, subtracters and comparators make the carry out of
     * every carry bits a node of its own, through carry_node (which
     * returns a reference to that node); 0 or no carry_node: they don't */
    int carry;
    int (*carry_node)(void *self, int node);
    void *carry_self;
} abel_ctx;

abel_val abel_v_num(abel_num v);
abel_val abel_v_bit(abel_ctx *c, int node);
abel_val abel_v_set(abel_ctx *c, int n);       /* elements left zero */
/* the elements of a value at a given width: a number is truncated or
 * padded with zeros, a bit is repeated; a set must have that width
 * (or one element, which is repeated). Returns 0 after an error. */
int abel_v_widen(abel_ctx *c, abel_val v, int width, int *out);
/* one bit: a number's least significant bit, a one-element set */
int abel_v_to_bit(abel_ctx *c, abel_val v, int *out);
/* a condition: a number is true when nonzero, a set when any element is */
int abel_v_to_cond(abel_ctx *c, abel_val v);
/* operators (AO_*) */
abel_val abel_v_unary(abel_ctx *c, int op, abel_val a);
abel_val abel_v_binary(abel_ctx *c, int op, abel_val a, abel_val b);
int abel_v_is_error(abel_val v);
abel_val abel_v_error(void);

/* ---------------------------------------------------------------- design */

enum {
    AA_BUFFER = 1 << 0, AA_COLLAPSE = 1 << 1, AA_COM = 1 << 2, AA_DC = 1 << 3,
    AA_INVERT = 1 << 4, AA_KEEP = 1 << 5, AA_NEG = 1 << 6, AA_POS = 1 << 7,
    AA_RETAIN = 1 << 8, AA_REG = 1 << 9, AA_REG_D = 1 << 10, AA_REG_G = 1 << 11,
    AA_REG_JK = 1 << 12, AA_REG_SR = 1 << 13, AA_REG_T = 1 << 14, AA_XOR = 1 << 15,
    AA_REG_L = 1 << 16
};

typedef struct {
    char *name;                 /* as written */
    char *cname;                /* CUPL name */
    int is_node;
    int pin;                    /* pin or node number, 0 if none */
    int active_low;
    unsigned attrs;             /* AA_* */
    int inst;                   /* instance of a functional block (1-based), 0 top */
    int port;                   /* declared as a pin of its functional block */
    int carry;                  /* a node made for @carry */
    const char *file;
    int line;
} abel_signal;

enum {
    AQ_COM,     /* x = e   (no extension) */
    AQ_REG      /* x := e  (no extension) */
};

/* one equation for one bit; target is AX_* for an extension, or the
 * pin-to-pin kinds AT_PIN_COM / AT_PIN_REG */
enum { ATG_PIN_COM = AX_COUNT, ATG_PIN_REG, ATG_COUNT };

typedef struct {
    int sig;
    int target;
    int negate;                 /* ! on the left side */
    int dc;                     /* ?= or ?:= */
    int cond;                   /* node: WHEN conditions in effect */
    int rhs;                    /* node */
    const char *file;
    int line;
} abel_eqn;

/* a test_vectors section: the signals of its columns and its rows, one
 * character per column: 0 1 X C K U D Z F P (the special constants) */
typedef struct {
    int nin, nout;
    int *sig;                   /* nin inputs, then nout outputs */
    int *neg;                   /* written !x in the header */
    int nrows;
    char *vals;                 /* nrows * (nin + nout) */
    const char *file;
    int line;
} abel_vectors;

/* an instance of a functional block: its signals are named path/name */
typedef struct {
    char *path;                 /* instance names from the top, joined by '/' */
    char *module;
    int parent;                 /* enclosing instance, 0 for the top module */
} abel_inst;

typedef struct {
    abel_ctx ctx;
    char *module;
    char *title;
    char *device;               /* the device statement, as written */
    const char *device_file;
    int device_line;
    abel_signal *sigs;
    int nsigs, capsigs;
    abel_eqn *eqns;
    int neqns, capeqns;
    int dcset;                  /* @dcset was in effect somewhere */
    abel_vectors *vecs;
    int nvecs, capvecs;
    long *fuse_num;             /* the fuses section: fuse numbers and values */
    unsigned char *fuse_val;
    int nfuses, capfuses;
    const char *fuses_file;
    int fuses_line;
    abel_inst *insts;           /* insts[0] is unused */
    int ninsts, capinsts;
    abel_lexer *lexer;          /* owns the file names of messages */
    abel_lexer **sublexers;     /* lexers of the functional blocks */
    int nsublexers, capsublexers;
} abel_design;

/* parse one module (the first, or the one named) */
int abel_parse(const char *path, const char *module, abel_design *d, abel_diag *diag);
void abel_design_free(abel_design *d);
int abel_find_signal(const abel_design *d, const char *name);

/* write CUPL source; device is the command line device or "". The device
 * the source is written for is left in chosen. When si is not NULL and
 * the module has test vectors, they are written to si as simulation
 * input. */
int abel_emit(abel_design *d, const char *library, const char *device,
              const char *design_name, FILE *out, FILE *si, abel_diag *diag,
              char *chosen, size_t chosen_size);

#endif
