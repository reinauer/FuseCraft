/* SPDX-License-Identifier: BSD-2-Clause
 * ABEL-HDL parser: one module, its declarations and its equations.
 * Expressions are evaluated while they are read (abel_logic.c); the
 * equations collected per signal bit are written out by abel_emit.c.
 */
#include "platform.h"
#include "abel.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <dirent.h>
#include <strings.h>
#endif

enum { SYM_SIGNAL, SYM_CONST, SYM_INST, SYM_SREG, SYM_STATE };

typedef struct {
    char *name;
    int kind;
    int sig;                    /* SYM_SIGNAL; SYM_INST: the instance;
                                 * SYM_SREG, SYM_STATE: the state register */
    abel_val val;               /* SYM_CONST */
} sym;

/* a port of an interface statement, with its default value (-1 none) */
typedef struct {
    char *name;
    int dflt;
} port;

/* an interface declaration of a lower-level module */
typedef struct {
    char *module;
    port *ports;
    int nports;
} iface;

/* a symbolic state register and its states */
typedef struct {
    char *name;
    unsigned attrs;
    int *states;                /* symbols of its states */
    long *values;               /* their values, -1 until encoded */
    int nstates, capstates;
    int nbits;                  /* 0 until encoded */
    int *bits;                  /* the register's signals, most significant first */
    const char *file;
    int line;
} sreg;

/* a default value of an input port, used when nothing drives it */
typedef struct {
    int sig;
    int value;
} port_default;

typedef struct parser parser;

struct parser {
    parser *root;               /* the parser of the top module */
    int inst;                   /* instance being read, 0 for the top module */
    int depth;
    abel_lexer *lx;
    abel_tok tok, peek;
    int have_peek;
    abel_design *d;
    abel_ctx *c;
    abel_diag *diag;
    sym *syms;
    int nsyms, capsyms;
    int *hash;
    int hcap;
    int cond;                   /* node: the WHEN conditions in effect */
    /* test vectors: the top-level elements of the next set */
    int collect_items;
    abel_val *items;
    int nitems;
    /* hierarchy */
    iface *ifaces;              /* interface declarations of lower-level modules */
    int nifaces, capifaces;
    port *own_ports;            /* the module's own interface statement */
    int nown_ports;
    port_default *dflts;        /* root: defaults of input ports */
    int ndflts, capdflts;
    /* symbolic states */
    sreg *sregs;
    int nsregs, capsregs;
    /* inside instance.[...]: names are looked up as instance.name first */
    const char *prefix;
    const char *last_port;      /* the last instance.name read */
    /* root: the nodes made for @carry and the functions they hold */
    int *carry_rhs, *carry_ref;
    int ncarries, capcarries;
};

/* ---------------------------------------------------------------- tokens */

static void lex_into(parser *p, abel_tok *t)
{
    abel_lex_next(p->lx, t);
    /* strings outlive the lexer's buffer */
    if (t->type == AT_STRING) t->str = abel_arena_strdup(p->c->arena, t->str ? t->str : "");
}

/* keywords of the test vectors that older sources use as names */
static void soften(abel_tok *t)
{
    if (t->type == AT_KEYWORD && (t->id == AK_WAIT || t->id == AK_CYCLE || t->id == AK_IN))
        t->type = AT_IDENT;
}

static void next(parser *p)
{
    if (p->have_peek) {
        p->tok = p->peek;
        p->have_peek = 0;
    } else {
        lex_into(p, &p->tok);
    }
    soften(&p->tok);
    p->c->file = p->tok.file;
    p->c->line = p->tok.line;
    p->c->carry = abel_lex_carry(p->lx);
}

static const abel_tok *peek(parser *p)
{
    if (!p->have_peek) {
        lex_into(p, &p->peek);
        soften(&p->peek);
        p->have_peek = 1;
    }
    return &p->peek;
}

static int is_op(const abel_tok *t, int id) { return t->type == AT_OP && t->id == id; }
static int is_kw(const abel_tok *t, int id) { return t->type == AT_KEYWORD && t->id == id; }

static void error_at(parser *p, const char *what)
{
    char buf[ABEL_NAME_MAX + 16];
    abel_error(p->diag, p->tok.file, p->tok.line, "%s, found %s", what,
               abel_tok_text(&p->tok, buf, sizeof(buf)));
}

static int accept_op(parser *p, int id)
{
    if (!is_op(&p->tok, id)) return 0;
    next(p);
    return 1;
}

static int expect_op(parser *p, int id, const char *text)
{
    if (accept_op(p, id)) return 1;
    char what[64];
    snprintf(what, sizeof(what), "'%s' expected", text);
    error_at(p, what);
    return 0;
}

static int section_start(const abel_tok *t)
{
    if (t->type == AT_EOF) return 1;
    if (t->type != AT_KEYWORD) return 0;
    switch (t->id) {
    case AK_EQUATIONS: case AK_TRUTH_TABLE: case AK_STATE_DIAGRAM: case AK_TEST_VECTORS:
    case AK_FUSES: case AK_XOR_FACTORS: case AK_DECLARATIONS: case AK_END: case AK_TRACE:
    case AK_ASYNC_RESET: case AK_SYNC_RESET: case AK_MODULE:
        return 1;
    default:
        return 0;
    }
}

/* after an error: skip to the next ';' (consumed) or section */
static void recover(parser *p)
{
    int depth = 0, moved = 0;
    while (!section_start(&p->tok)) {
        if (is_op(&p->tok, AO_LBRACE)) depth++;
        if (is_op(&p->tok, AO_RBRACE)) {
            if (depth == 0) {
                /* a stray '}' where the error was found */
                if (!moved) next(p);
                return;
            }
            depth--;
        }
        moved = 1;
        if (is_op(&p->tok, AO_SEMI) && depth == 0) {
            next(p);
            return;
        }
        next(p);
    }
}

/* --------------------------------------------------------------- symbols */

static unsigned name_hash(const char *s)
{
    unsigned h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

static int sym_find(const parser *p, const char *name)
{
    if (!p->hcap) return -1;
    unsigned h = name_hash(name) & (unsigned)(p->hcap - 1);
    while (p->hash[h] >= 0) {
        if (!strcmp(p->syms[p->hash[h]].name, name)) return p->hash[h];
        h = (h + 1) & (unsigned)(p->hcap - 1);
    }
    return -1;
}

static void sym_rehash(parser *p)
{
    int cap = p->hcap ? p->hcap * 2 : 256;
    int *hash = malloc(sizeof(int) * (size_t)cap);
    if (!hash) {
        fprintf(stderr, "ABEL-HDL: out of memory\n");
        exit(1);
    }
    for (int i = 0; i < cap; i++) hash[i] = -1;
    for (int i = 0; i < p->nsyms; i++) {
        unsigned h = name_hash(p->syms[i].name) & (unsigned)(cap - 1);
        while (hash[h] >= 0) h = (h + 1) & (unsigned)(cap - 1);
        hash[h] = i;
    }
    free(p->hash);
    p->hash = hash;
    p->hcap = cap;
}

static sym *sym_add(parser *p, const char *name)
{
    if ((p->nsyms + 1) * 2 > p->hcap) sym_rehash(p);
    if (p->nsyms == p->capsyms) {
        int cap = p->capsyms ? p->capsyms * 2 : 64;
        sym *grown = realloc(p->syms, sizeof(sym) * (size_t)cap);
        if (!grown) {
            fprintf(stderr, "ABEL-HDL: out of memory\n");
            exit(1);
        }
        p->syms = grown;
        p->capsyms = cap;
    }
    sym *s = &p->syms[p->nsyms];
    memset(s, 0, sizeof(*s));
    s->name = abel_arena_strdup(p->c->arena, name);
    unsigned h = name_hash(name) & (unsigned)(p->hcap - 1);
    while (p->hash[h] >= 0) h = (h + 1) & (unsigned)(p->hcap - 1);
    p->hash[h] = p->nsyms++;
    return s;
}

/* a signal of the design; with sym, also a name of the module */
static int new_signal(parser *p, const char *name, int with_sym, const char *file, int line)
{
    abel_design *d = p->d;
    if (d->nsigs == d->capsigs) {
        int cap = d->capsigs ? d->capsigs * 2 : 64;
        abel_signal *grown = realloc(d->sigs, sizeof(abel_signal) * (size_t)cap);
        if (!grown) {
            fprintf(stderr, "ABEL-HDL: out of memory\n");
            exit(1);
        }
        d->sigs = grown;
        d->capsigs = cap;
    }
    abel_signal *s = &d->sigs[d->nsigs];
    memset(s, 0, sizeof(*s));
    if (p->inst) {
        /* signals of a functional block are named instance/name */
        const char *path = d->insts[p->inst].path;
        size_t len = strlen(path) + strlen(name) + 2;
        char *full = abel_arena_alloc(p->c->arena, len);
        snprintf(full, len, "%s/%s", path, name);
        s->name = full;
    } else {
        s->name = abel_arena_strdup(p->c->arena, name);
    }
    s->inst = p->inst;
    s->file = file;
    s->line = line;
    if (with_sym) {
        sym *y = sym_add(p, name);
        y->kind = SYM_SIGNAL;
        y->sig = d->nsigs;
    }
    return d->nsigs++;
}

static int add_signal(parser *p, const char *name, const char *file, int line)
{
    return new_signal(p, name, 1, file, line);
}

int abel_find_signal(const abel_design *d, const char *name)
{
    for (int i = 0; i < d->nsigs; i++)
        if (!strcmp(d->sigs[i].name, name)) return i;
    return -1;
}

static void add_eqn(parser *p, int sig, int target, int negate, int dc, int rhs,
                    const char *file, int line)
{
    abel_design *d = p->d;
    if (d->neqns == d->capeqns) {
        int cap = d->capeqns ? d->capeqns * 2 : 256;
        abel_eqn *grown = realloc(d->eqns, sizeof(abel_eqn) * (size_t)cap);
        if (!grown) {
            fprintf(stderr, "ABEL-HDL: out of memory\n");
            exit(1);
        }
        d->eqns = grown;
        d->capeqns = cap;
    }
    abel_eqn *e = &d->eqns[d->neqns++];
    e->sig = sig;
    e->target = target;
    e->negate = negate;
    e->dc = dc;
    e->cond = p->cond;
    e->rhs = rhs;
    e->file = file;
    e->line = line;
}

/* @carry: the carry function node as a combinational node of its own,
 * made once per function; returns a reference to it */
static int carry_node(void *self, int node)
{
    parser *p = ((parser *)self)->root;
    for (int i = 0; i < p->ncarries; i++)
        if (p->carry_rhs[i] == node) return p->carry_ref[i];
    if (p->ncarries == p->capcarries) {
        int cap = p->capcarries ? p->capcarries * 2 : 16;
        int *rhs = realloc(p->carry_rhs, sizeof(int) * (size_t)cap);
        if (rhs) p->carry_rhs = rhs;
        int *ref = rhs ? realloc(p->carry_ref, sizeof(int) * (size_t)cap) : NULL;
        if (!rhs || !ref) {
            fprintf(stderr, "ABEL-HDL: out of memory\n");
            exit(1);
        }
        p->carry_ref = ref;
        p->capcarries = cap;
    }
    char name[32];
    snprintf(name, sizeof(name), "_carry%d", p->ncarries + 1);
    int s = new_signal(p, name, 0, p->c->file, p->c->line);
    p->d->sigs[s].is_node = 1;
    p->d->sigs[s].attrs = AA_COM;
    p->d->sigs[s].carry = 1;
    int cond = p->cond;
    p->cond = 1;
    add_eqn(p, s, ATG_PIN_COM, 0, 0, node, p->c->file, p->c->line);
    p->cond = cond;
    int ref = abel_n_ref(p->c->net, s, AX_NONE);
    p->carry_rhs[p->ncarries] = node;
    p->carry_ref[p->ncarries++] = ref;
    return ref;
}

/* ------------------------------------------------------------ name lists */

/* split a name into a prefix and a numeric suffix; returns the suffix
 * length (0 if none) */
static size_t numeric_suffix(const char *name, long *value)
{
    size_t n = strlen(name), i = n;
    while (i > 0 && isdigit((unsigned char)name[i - 1])) i--;
    if (i == n || i == 0 || n - i > 6) return 0;
    *value = strtol(name + i, NULL, 10);
    return n - i;
}

/* the names from first to last ("a0..a7"); returns their number, 0 after
 * an error. names are allocated in the arena. */
static int name_range(parser *p, const char *first, const char *last, char ***out)
{
    long a, b;
    size_t la = numeric_suffix(first, &a), lb = numeric_suffix(last, &b);
    size_t pa = strlen(first) - la, pb = strlen(last) - lb;
    if (!la || !lb || pa != pb || strncmp(first, last, pa)) {
        abel_error(p->diag, p->c->file, p->c->line,
                   "the range %s..%s needs two names that differ only in their number",
                   first, last);
        return 0;
    }
    long count = (a > b ? a - b : b - a) + 1;
    if (count > 4096) {
        abel_error(p->diag, p->c->file, p->c->line, "the range %s..%s is too long", first, last);
        return 0;
    }
    char **names = abel_arena_alloc(p->c->arena, sizeof(char *) * (size_t)count);
    for (long i = 0; i < count; i++) {
        long v = a > b ? a - i : a + i;
        char buf[ABEL_NAME_MAX + 16];
        snprintf(buf, sizeof(buf), "%.*s%ld", (int)pa, first, v);
        names[i] = abel_arena_strdup(p->c->arena, buf);
    }
    *out = names;
    return (int)count;
}

/* --------------------------------------------------------- expressions */

static abel_val parse_expr(parser *p);

static abel_val apply_ext(parser *p, abel_val v, const char *ext_name)
{
    int ext = abel_ext_lookup(ext_name);
    if (ext < 0) {
        abel_error(p->diag, p->c->file, p->c->line, "unknown dot extension .%s", ext_name);
        return abel_v_error();
    }
    if (abel_v_is_error(v)) return v;
    if (v.kind == AV_NUM || v.special) {
        abel_error(p->diag, p->c->file, p->c->line,
                   "the dot extension .%s needs a signal, not a number", ext_name);
        return abel_v_error();
    }
    abel_val r = v.kind == AV_BIT ? abel_v_bit(p->c, 0) : abel_v_set(p->c, v.n);
    for (int i = 0; i < v.n; i++) {
        int node = v.bits[i], neg = 0;
        const abel_node *x = abel_net_node(p->c->net, node);
        if (x->op == AN_NOT) {
            neg = 1;
            node = x->a;
            x = abel_net_node(p->c->net, node);
        }
        if (x->op != AN_REF || x->b != AX_NONE) {
            abel_error(p->diag, p->c->file, p->c->line,
                       "the dot extension .%s needs signals without an extension", ext_name);
            return abel_v_error();
        }
        int ref = abel_n_ref(p->c->net, x->a, ext);
        r.bits[i] = neg ? abel_n_not(p->c->net, ref) : ref;
    }
    return r;
}

static long small_number(parser *p, abel_val v, const char *what)
{
    long n = v.kind == AV_NUM ? abel_num_small(v.num) : -1;
    if (n < 0 && !abel_v_is_error(v))
        abel_error(p->diag, p->c->file, p->c->line, "%s must be a small number", what);
    return n;
}

static abel_val postfix(parser *p, abel_val v)
{
    for (;;) {
        if (is_op(&p->tok, AO_DOT)) {
            next(p);
            if (p->tok.type != AT_IDENT && p->tok.type != AT_KEYWORD) {
                error_at(p, "a dot extension expected");
                return abel_v_error();
            }
            char name[ABEL_NAME_MAX];
            snprintf(name, sizeof(name), "%s", p->tok.text);
            next(p);
            v = apply_ext(p, v, name);
            continue;
        }
        if (is_op(&p->tok, AO_LBRACK) && !abel_v_is_error(v) && v.kind == AV_SET) {
            next(p);
            long hi = small_number(p, parse_expr(p), "a set index"), lo = hi;
            if (accept_op(p, AO_RANGE)) lo = small_number(p, parse_expr(p), "a set index");
            expect_op(p, AO_RBRACK, "]");
            if (hi < 0 || lo < 0) return abel_v_error();
            if (hi >= v.n || lo >= v.n) {
                abel_error(p->diag, p->c->file, p->c->line,
                           "the index is outside the set of %d elements", v.n);
                return abel_v_error();
            }
            int count = (int)(hi > lo ? hi - lo : lo - hi) + 1;
            abel_val r = abel_v_set(p->c, count);
            for (int i = 0; i < count; i++) {
                long idx = hi > lo ? hi - i : hi + i;
                r.bits[i] = v.bits[v.n - 1 - idx];
            }
            v = r;
            continue;
        }
        return v;
    }
}

/* the values of the states of a symbolic state register and the
 * registers that hold them, made when the register is first used */
static void encode_states(parser *p, int r)
{
    sreg *g = &p->sregs[r];
    if (g->nbits) return;
    /* states without a value take the lowest free values in order */
    long next = 0, max = 0;
    for (int i = 0; i < g->nstates; i++) {
        if (g->values[i] >= 0) continue;
        for (;;) {
            int used = 0;
            for (int j = 0; j < g->nstates && !used; j++)
                if (g->values[j] == next) used = 1;
            if (!used) break;
            next++;
        }
        g->values[i] = next++;
    }
    for (int i = 0; i < g->nstates; i++)
        if (g->values[i] > max) max = g->values[i];
    int nbits = 1;
    while (nbits < 31 && (max >> nbits)) nbits++;
    if (!g->nstates)
        abel_error(p->diag, g->file, g->line, "the state register %s has no states", g->name);
    g->nbits = nbits;
    g->bits = abel_arena_alloc(p->c->arena, sizeof(int) * (size_t)nbits);
    for (int b = 0; b < nbits; b++) {
        char name[ABEL_NAME_MAX + 16];
        snprintf(name, sizeof(name), "%s_%d", g->name, nbits - 1 - b);
        int s = new_signal(p, name, 0, g->file, g->line);
        abel_signal *sg = &p->d->sigs[s];
        sg->is_node = 1;
        sg->attrs = (g->attrs & ~(unsigned)AA_COM) | AA_REG;
        g->bits[b] = s;
    }
    for (int i = 0; i < g->nstates; i++)
        p->syms[g->states[i]].val = abel_v_num(abel_num_from((uint64_t)g->values[i]));
}

static abel_val sreg_value(parser *p, int r)
{
    encode_states(p, r);
    sreg *g = &p->sregs[r];
    abel_val v = abel_v_set(p->c, g->nbits);
    for (int b = 0; b < g->nbits; b++) v.bits[b] = abel_n_ref(p->c->net, g->bits[b], AX_NONE);
    return v;
}

static abel_val signal_value(parser *p, const char *name)
{
    int s = -1;
    if (p->prefix) {
        char full[2 * ABEL_NAME_MAX + 2];
        snprintf(full, sizeof(full), "%s%s", p->prefix, name);
        s = sym_find(p, full);
    }
    if (s < 0) s = sym_find(p, name);
    if (s < 0) {
        abel_error(p->diag, p->c->file, p->c->line, "%s is not declared", name);
        return abel_v_error();
    }
    switch (p->syms[s].kind) {
    case SYM_CONST:
        return p->syms[s].val;
    case SYM_INST:
        abel_error(p->diag, p->c->file, p->c->line,
                   "%s is a functional block: name its signals as %s.signal", name, name);
        return abel_v_error();
    case SYM_SREG:
        return sreg_value(p, p->syms[s].sig);
    case SYM_STATE:
        encode_states(p, p->syms[s].sig);
        return p->syms[s].val;
    default:
        return abel_v_bit(p->c, abel_n_ref(p->c->net, p->syms[s].sig, AX_NONE));
    }
}

static abel_val parse_set(parser *p);

/* instance.signal or instance.[signals]; the names of an instance are
 * declared in the module that uses it as instance.name */
static abel_val instance_port(parser *p, const char *inst)
{
    char full[2 * ABEL_NAME_MAX + 2];
    if (!accept_op(p, AO_DOT)) {
        abel_error(p->diag, p->c->file, p->c->line,
                   "%s is a functional block: name its signals as %s.signal", inst, inst);
        return abel_v_error();
    }
    if (is_op(&p->tok, AO_LBRACK)) {
        /* a name inside is the instance's, or else this module's */
        const char *outer = p->prefix;
        snprintf(full, sizeof(full), "%s.", inst);
        p->prefix = abel_arena_strdup(p->c->arena, full);
        abel_val v = parse_set(p);
        p->prefix = outer;
        return v;
    }
    if (p->tok.type != AT_IDENT) {
        error_at(p, "a signal of the functional block expected");
        return abel_v_error();
    }
    snprintf(full, sizeof(full), "%s.%s", inst, p->tok.text);
    next(p);
    if (sym_find(p, full) < 0) {
        abel_error(p->diag, p->c->file, p->c->line, "the functional block %s has no signal %s",
                   inst, full + strlen(inst) + 1);
        return abel_v_error();
    }
    p->last_port = abel_arena_strdup(p->c->arena, full);
    return signal_value(p, full);
}

/* append the elements of v to a growing list */
static void append_elems(parser *p, int **list, int *n, int *cap, abel_val v)
{
    int count = v.kind == AV_NUM ? 1 : v.n;
    if (*n + count > *cap) {
        int ncap = (*cap ? *cap * 2 : 16);
        while (ncap < *n + count) ncap *= 2;
        int *grown = abel_arena_alloc(p->c->arena, sizeof(int) * (size_t)ncap);
        if (*n) memcpy(grown, *list, sizeof(int) * (size_t)*n);
        *list = grown;
        *cap = ncap;
    }
    if (v.kind == AV_NUM) (*list)[(*n)++] = abel_num_bit(v.num, 0);
    else for (int i = 0; i < v.n; i++) (*list)[(*n)++] = v.bits[i];
}

/* keep a top-level element of a set for test vectors */
static void keep_item(parser *p, abel_val *items, int *count, int *cap, abel_val v,
                      abel_val **out)
{
    if (*count == *cap) {
        int ncap = *cap ? *cap * 2 : 16;
        abel_val *grown = abel_arena_alloc(p->c->arena, sizeof(abel_val) * (size_t)ncap);
        if (*count) memcpy(grown, items, sizeof(abel_val) * (size_t)*count);
        items = grown;
        *cap = ncap;
    }
    items[(*count)++] = v;
    *out = items;
}

static abel_val parse_set(parser *p)
{
    int *elems = NULL, n = 0, cap = 0, failed = 0;
    int collect = p->collect_items, nitems = 0, capitems = 0;
    int elements = 0, lone_number = 0;
    abel_val *items = NULL, lone = abel_v_error();
    p->collect_items = 0;
    next(p);    /* [ */
    if (!is_op(&p->tok, AO_RBRACK)) {
        for (;;) {
            if (p->tok.type == AT_IDENT && is_op(peek(p), AO_RANGE)) {
                char first[ABEL_NAME_MAX];
                snprintf(first, sizeof(first), "%s", p->tok.text);
                next(p);
                next(p);
                if (p->tok.type != AT_IDENT) {
                    error_at(p, "a name expected after '..'");
                    failed = 1;
                } else {
                    char **names;
                    int count = name_range(p, first, p->tok.text, &names);
                    next(p);
                    if (!count) failed = 1;
                    for (int i = 0; i < count; i++) {
                        abel_val v = signal_value(p, names[i]);
                        if (abel_v_is_error(v)) failed = 1;
                        else append_elems(p, &elems, &n, &cap, v);
                        if (collect && !failed) keep_item(p, items, &nitems, &capitems, v, &items);
                    }
                }
            } else {
                p->last_port = NULL;
                abel_val v = parse_expr(p);
                if (is_op(&p->tok, AO_RANGE) && p->last_port) {
                    /* instance.a7..instance.a0 or instance.a7..a0 */
                    char first[2 * ABEL_NAME_MAX + 2], last[2 * ABEL_NAME_MAX + 2];
                    snprintf(first, sizeof(first), "%s", p->last_port);
                    next(p);
                    if (p->tok.type == AT_IDENT && is_op(peek(p), AO_DOT)) {
                        snprintf(last, sizeof(last), "%s.", p->tok.text);
                        next(p);
                        next(p);
                    } else {
                        snprintf(last, sizeof(last), "%.*s", (int)(strchr(first, '.') - first + 1),
                                 first);
                    }
                    if (p->tok.type != AT_IDENT) {
                        error_at(p, "a name expected after '..'");
                        failed = 1;
                    } else {
                        size_t len = strlen(last);
                        snprintf(last + len, sizeof(last) - len, "%s", p->tok.text);
                        next(p);
                        char **names;
                        int count = name_range(p, first, last, &names);
                        if (!count) failed = 1;
                        for (int i = 0; i < count; i++) {
                            abel_val e = signal_value(p, names[i]);
                            if (abel_v_is_error(e)) failed = 1;
                            else append_elems(p, &elems, &n, &cap, e);
                            if (collect && !failed) keep_item(p, items, &nitems, &capitems, e, &items);
                        }
                    }
                } else if (is_op(&p->tok, AO_RANGE)) {
                    error_at(p, "a range of numbers cannot be a set element");
                    failed = 1;
                    next(p);
                    parse_expr(p);
                } else if (abel_v_is_error(v)) {
                    failed = 1;
                } else {
                    if (!elements && v.kind == AV_NUM) {
                        lone = v;
                        lone_number = 1;
                    }
                    append_elems(p, &elems, &n, &cap, v);
                    if (collect) keep_item(p, items, &nitems, &capitems, v, &items);
                }
            }
            elements++;
            if (!accept_op(p, AO_COMMA)) break;
        }
    }
    if (!expect_op(p, AO_RBRACK, "]")) failed = 1;
    if (failed) return abel_v_error();
    if (collect) {
        p->items = items;
        p->nitems = nitems;
    }
    /* [5] is the number 5, as in the truth table row [5] -> [...]; a
     * number among other elements is one bit */
    if (elements == 1 && lone_number) return lone;
    abel_val r = abel_v_set(p->c, n);
    if (n) memcpy(r.bits, elems, sizeof(int) * (size_t)n);
    return r;
}

static abel_val parse_primary(parser *p)
{
    abel_val v;
    switch (p->tok.type) {
    case AT_NUMBER:
    case AT_STRING:
        v = abel_v_num(p->tok.num);
        next(p);
        return v;
    case AT_SPECIAL:
        v = abel_v_bit(p->c, abel_n_special(p->c->net, p->tok.id & 15));
        v.special = p->tok.id + 1;
        next(p);
        return v;
    case AT_IDENT: {
        char name[ABEL_NAME_MAX];
        snprintf(name, sizeof(name), "%s", p->tok.text);
        next(p);
        if (is_op(&p->tok, AO_LPAREN)) {
            abel_error(p->diag, p->c->file, p->c->line, "%s(...) is not a macro", name);
            return abel_v_error();
        }
        int k = sym_find(p, name);
        if (k >= 0 && p->syms[k].kind == SYM_INST && is_op(&p->tok, AO_DOT))
            return postfix(p, instance_port(p, name));
        return postfix(p, signal_value(p, name));
    }
    case AT_OP:
        if (is_op(&p->tok, AO_LBRACK)) return postfix(p, parse_set(p));
        if (is_op(&p->tok, AO_LPAREN)) {
            next(p);
            v = parse_expr(p);
            expect_op(p, AO_RPAREN, ")");
            return postfix(p, v);
        }
        break;
    default:
        break;
    }
    error_at(p, "an expression expected");
    return abel_v_error();
}

static abel_val parse_unary(parser *p)
{
    if (is_op(&p->tok, AO_NOT) || is_op(&p->tok, AO_MINUS)) {
        int op = p->tok.id;
        next(p);
        abel_val a = parse_unary(p);
        return abel_v_unary(p->c, op, a);
    }
    return parse_primary(p);
}

static int level_of(const abel_tok *t)
{
    if (t->type != AT_OP) return 0;
    switch (t->id) {
    case AO_AND: case AO_SHL: case AO_SHR: case AO_MUL: case AO_DIV: case AO_MOD: return 2;
    case AO_PLUS: case AO_MINUS: case AO_OR: case AO_XOR: case AO_XNOR: return 3;
    case AO_EQ: case AO_NE: case AO_LT: case AO_LE: case AO_GT: case AO_GE: return 4;
    default: return 0;
    }
}

static abel_val parse_level(parser *p, int level)
{
    if (level == 1) return parse_unary(p);
    abel_val a = parse_level(p, level - 1);
    while (level_of(&p->tok) == level) {
        int op = p->tok.id;
        const char *file = p->tok.file;
        int line = p->tok.line;
        next(p);
        abel_val b = parse_level(p, level - 1);
        p->c->file = file;
        p->c->line = line;
        a = abel_v_binary(p->c, op, a, b);
    }
    return a;
}

static abel_val parse_expr(parser *p) { return parse_level(p, 4); }

/* ---------------------------------------------------------- declarations */

typedef struct {
    char *name;
    int negated;
    const char *file;
    int line;
} decl_name;

static unsigned parse_attrs(parser *p, const char *text)
{
    static const struct { const char *name; unsigned bit; } k_attrs[] = {
        {"buffer", AA_BUFFER}, {"collapse", AA_COLLAPSE}, {"com", AA_COM}, {"dc", AA_DC},
        {"invert", AA_INVERT}, {"keep", AA_KEEP}, {"latch", AA_REG_L}, {"neg", AA_NEG},
        {"pos", AA_POS},
        {"retain", AA_RETAIN}, {"reg", AA_REG}, {"reg_d", AA_REG | AA_REG_D},
        {"reg_g", AA_REG | AA_REG_G}, {"reg_jk", AA_REG | AA_REG_JK},
        {"reg_sr", AA_REG | AA_REG_SR}, {"reg_t", AA_REG | AA_REG_T}, {"xor", AA_XOR},
    };
    unsigned attrs = 0;
    const char *s = text;
    while (*s) {
        while (*s == ',' || isspace((unsigned char)*s)) s++;
        if (!*s) break;
        char word[32];
        size_t n = 0;
        while (*s && *s != ',' && !isspace((unsigned char)*s)) {
            if (n + 1 < sizeof(word)) word[n++] = (char)tolower((unsigned char)*s);
            s++;
        }
        word[n] = '\0';
        size_t i;
        for (i = 0; i < sizeof(k_attrs) / sizeof(k_attrs[0]); i++)
            if (!strcmp(word, k_attrs[i].name)) break;
        if (i == sizeof(k_attrs) / sizeof(k_attrs[0]))
            abel_warning(p->diag, p->c->file, p->c->line, "unknown attribute '%s' is ignored", word);
        else
            attrs |= k_attrs[i].bit;
    }
    if ((attrs & AA_BUFFER) && (attrs & AA_INVERT))
        abel_error(p->diag, p->c->file, p->c->line, "'buffer' and 'invert' exclude each other");
    if ((attrs & AA_COM) && (attrs & AA_REG))
        abel_error(p->diag, p->c->file, p->c->line, "'com' and 'reg' exclude each other");
    return attrs;
}

/* ISTYPE 'attributes' */
static int parse_istype(parser *p, unsigned *attrs)
{
    next(p);
    if (p->tok.type != AT_STRING) {
        error_at(p, "a string of attributes expected after istype");
        return 0;
    }
    *attrs |= parse_attrs(p, p->tok.str);
    next(p);
    return 1;
}

/* numbers after PIN or NODE: "2, 3..5" */
static int parse_numbers(parser *p, int *nums, int max)
{
    int n = 0;
    if (p->tok.type != AT_NUMBER) return 0;
    for (;;) {
        if (p->tok.type != AT_NUMBER) {
            error_at(p, "a pin or node number expected");
            return -1;
        }
        long a = abel_num_small(p->tok.num), b;
        next(p);
        b = a;
        if (accept_op(p, AO_RANGE)) {
            if (p->tok.type != AT_NUMBER) {
                error_at(p, "a pin or node number expected after '..'");
                return -1;
            }
            b = abel_num_small(p->tok.num);
            next(p);
        }
        if (a < 0 || b < 0 || a > 100000 || b > 100000) {
            abel_error(p->diag, p->c->file, p->c->line, "the pin or node number is too large");
            return -1;
        }
        for (long v = a;; v += a > b ? -1 : 1) {
            if (n < max) nums[n] = (int)v;
            n++;
            if (v == b) break;
        }
        if (!is_op(&p->tok, AO_COMMA)) break;
        next(p);
        /* a list may end with a comma */
        if (p->tok.type != AT_NUMBER) break;
    }
    return n;
}

static void declare_signals(parser *p, decl_name *names, int count, int is_node)
{
    int nums[4096];
    int n = 0;
    unsigned attrs = 0;
    next(p);    /* PIN or NODE */
    n = parse_numbers(p, nums, (int)(sizeof(nums) / sizeof(nums[0])));
    if (n < 0) {
        recover(p);
        return;
    }
    if (n > 0 && n != count) {
        abel_error(p->diag, names[0].file, names[0].line,
                   "%d names but %d %s numbers", count, n, is_node ? "node" : "pin");
    }
    if (is_kw(&p->tok, AK_ISTYPE) && !parse_istype(p, &attrs)) {
        recover(p);
        return;
    }
    /* ABEL 3: "x pin 12 = 'com';" gives the attributes after '=' */
    if (accept_op(p, AO_ASSIGN)) {
        if (p->tok.type != AT_STRING) {
            error_at(p, "a string of attributes expected after '='");
            recover(p);
            return;
        }
        attrs |= parse_attrs(p, p->tok.str);
        next(p);
    }
    if (!expect_op(p, AO_SEMI, ";")) {
        recover(p);
        return;
    }
    for (int i = 0; i < count; i++) {
        if (sym_find(p, names[i].name) >= 0) {
            abel_error(p->diag, names[i].file, names[i].line, "%s is already declared", names[i].name);
            continue;
        }
        int s = add_signal(p, names[i].name, names[i].file, names[i].line);
        abel_signal *sg = &p->d->sigs[s];
        sg->is_node = is_node;
        sg->active_low = names[i].negated;
        sg->pin = i < n && n == count ? nums[i] : 0;
        sg->attrs = attrs;
        if (p->inst) {
            /* the pins of a functional block are its ports; the pins
             * and nodes of the design are those of the top module */
            sg->port = !is_node;
            sg->is_node = 1;
            sg->pin = 0;
        }
    }
}

static void declare_istype(parser *p, decl_name *names, int count)
{
    unsigned attrs = 0;
    if (!parse_istype(p, &attrs) || !expect_op(p, AO_SEMI, ";")) {
        recover(p);
        return;
    }
    for (int i = 0; i < count; i++) {
        int s = sym_find(p, names[i].name);
        if (s < 0 || p->syms[s].kind != SYM_SIGNAL) {
            abel_error(p->diag, names[i].file, names[i].line,
                       "%s is not a declared pin or node", names[i].name);
            continue;
        }
        p->d->sigs[p->syms[s].sig].attrs |= attrs;
    }
}

static void declare_constants(parser *p, decl_name *names, int count)
{
    abel_val vals[256];
    int n = 0;
    next(p);    /* = */
    for (;;) {
        abel_val v = parse_expr(p);
        if (n < 256) vals[n] = v;
        n++;
        if (!accept_op(p, AO_COMMA)) break;
    }
    if (!expect_op(p, AO_SEMI, ";")) {
        recover(p);
        return;
    }
    if (n != count) {
        abel_error(p->diag, names[0].file, names[0].line, "%d names but %d values", count, n);
        return;
    }
    for (int i = 0; i < count; i++) {
        if (names[i].negated)
            abel_error(p->diag, names[i].file, names[i].line, "a constant cannot be negated");
        if (sym_find(p, names[i].name) >= 0) {
            abel_error(p->diag, names[i].file, names[i].line, "%s is already declared", names[i].name);
            continue;
        }
        if (abel_v_is_error(vals[i])) continue;
        sym *y = sym_add(p, names[i].name);
        y->kind = SYM_CONST;
        y->val = vals[i];
    }
}

/* a numeric constant for the expressions of directives */
static int directive_constant(void *ctx, const char *name, long *value)
{
    parser *p = ctx;
    int s = sym_find(p, name);
    if (s < 0 || p->syms[s].kind != SYM_CONST || p->syms[s].val.kind != AV_NUM) return 0;
    *value = (long)abel_num_small(p->syms[s].val.num);
    return 1;
}

/* the number of elements of a set constant or signal, for @setsize */
static int directive_width(void *ctx, const char *name, long *value)
{
    parser *p = ctx;
    int s = sym_find(p, name);
    if (s < 0) return 0;
    switch (p->syms[s].kind) {
    case SYM_SIGNAL:
        *value = 1;
        return 1;
    case SYM_CONST:
        *value = p->syms[s].val.kind == AV_SET ? p->syms[s].val.n : 1;
        return 1;
    case SYM_SREG:
        encode_states(p, p->syms[s].sig);
        *value = p->sregs[p->syms[s].sig].nbits;
        return 1;
    default:
        return 0;
    }
}

static void skip_braces(parser *p)
{
    int depth = 0;
    while (p->tok.type != AT_EOF) {
        if (is_op(&p->tok, AO_LBRACE)) depth++;
        if (is_op(&p->tok, AO_RBRACE) && --depth <= 0) {
            next(p);
            break;
        }
        next(p);
    }
    accept_op(p, AO_SEMI);
}

static void device_statement(parser *p)
{
    next(p);    /* DEVICE */
    if (p->inst) {
        /* the device of a functional block is that of the top module */
        recover(p);
        return;
    }
    if (is_op(&p->tok, AO_SEMI)) {
        /* a device statement without a device */
        next(p);
        return;
    }
    if (p->tok.type != AT_STRING) {
        error_at(p, "a device name in quotes expected");
        recover(p);
        return;
    }
    if (p->d->device)
        abel_error(p->diag, p->tok.file, p->tok.line, "a second device statement");
    else {
        p->d->device = abel_arena_strdup(p->c->arena, p->tok.str);
        p->d->device_file = p->tok.file;
        p->d->device_line = p->tok.line;
    }
    next(p);
    /* older sources leave out the semicolon */
    accept_op(p, AO_SEMI);
}

/* ------------------------------------------------------ symbolic states */

/* name STATE_REGISTER [ISTYPE 'attributes'] ; */
static void declare_state_registers(parser *p, decl_name *names, int count)
{
    unsigned attrs = 0;
    next(p);    /* STATE_REGISTER */
    if (is_kw(&p->tok, AK_ISTYPE) && !parse_istype(p, &attrs)) {
        recover(p);
        return;
    }
    if (!expect_op(p, AO_SEMI, ";")) {
        recover(p);
        return;
    }
    for (int i = 0; i < count; i++) {
        if (sym_find(p, names[i].name) >= 0) {
            abel_error(p->diag, names[i].file, names[i].line, "%s is already declared", names[i].name);
            continue;
        }
        if (p->nsregs == p->capsregs) {
            int cap = p->capsregs ? p->capsregs * 2 : 4;
            sreg *grown = abel_arena_alloc(p->c->arena, sizeof(sreg) * (size_t)cap);
            if (p->nsregs) memcpy(grown, p->sregs, sizeof(sreg) * (size_t)p->nsregs);
            p->sregs = grown;
            p->capsregs = cap;
        }
        sreg *g = &p->sregs[p->nsregs];
        memset(g, 0, sizeof(*g));
        g->name = names[i].name;
        g->attrs = attrs;
        g->file = names[i].file;
        g->line = names[i].line;
        sym *y = sym_add(p, names[i].name);
        y->kind = SYM_SREG;
        y->sig = p->nsregs++;
    }
}

/* names STATE [values] ; the states of the last state register */
static void declare_states(parser *p, decl_name *names, int count)
{
    long values[4096];
    int n = 0;
    next(p);    /* STATE */
    while (!is_op(&p->tok, AO_SEMI) && !section_start(&p->tok)) {
        abel_val v = parse_expr(p);
        long value = -1;
        if (v.kind == AV_NUM) {
            value = abel_num_small(v.num);
        } else if (v.kind == AV_SET) {
            /* a set of constants such as [1, 0, 1] */
            value = 0;
            for (int i = 0; i < v.n && value >= 0; i++) {
                if (v.bits[i] > 1 || v.n > 30) value = -1;
                else value = value << 1 | v.bits[i];
            }
        }
        if (value < 0 && !abel_v_is_error(v))
            abel_error(p->diag, p->c->file, p->c->line, "a state value must be a number");
        if (n < 4096) values[n] = value;
        n++;
        if (!accept_op(p, AO_COMMA)) break;
    }
    if (!expect_op(p, AO_SEMI, ";")) {
        recover(p);
        return;
    }
    if (!p->nsregs) {
        abel_error(p->diag, names[0].file, names[0].line,
                   "symbolic states need a state_register declaration before them");
        return;
    }
    if (n && n != count) {
        abel_error(p->diag, names[0].file, names[0].line, "%d states but %d values", count, n);
        return;
    }
    int r = p->nsregs - 1;
    sreg *g = &p->sregs[r];
    if (g->nbits) {
        abel_error(p->diag, names[0].file, names[0].line,
                   "the states of %s must be declared before it is used", g->name);
        return;
    }
    for (int i = 0; i < count; i++) {
        if (sym_find(p, names[i].name) >= 0) {
            abel_error(p->diag, names[i].file, names[i].line, "%s is already declared", names[i].name);
            continue;
        }
        if (g->nstates == g->capstates) {
            int cap = g->capstates ? g->capstates * 2 : 16;
            int *states = abel_arena_alloc(p->c->arena, sizeof(int) * (size_t)cap);
            long *vals = abel_arena_alloc(p->c->arena, sizeof(long) * (size_t)cap);
            if (g->nstates) {
                memcpy(states, g->states, sizeof(int) * (size_t)g->nstates);
                memcpy(vals, g->values, sizeof(long) * (size_t)g->nstates);
            }
            g->states = states;
            g->values = vals;
            g->capstates = cap;
        }
        sym *y = sym_add(p, names[i].name);
        y->kind = SYM_STATE;
        y->sig = r;
        g->states[g->nstates] = (int)(y - p->syms);
        g->values[g->nstates] = i < n ? values[i] : -1;
        g->nstates++;
    }
}

/* ASYNC_RESET state : condition ;  SYNC_RESET state : condition ; */
static void reset_statement(parser *p)
{
    int async = is_kw(&p->tok, AK_ASYNC_RESET);
    const char *file = p->tok.file;
    int line = p->tok.line;
    next(p);
    int k = p->tok.type == AT_IDENT ? sym_find(p, p->tok.text) : -1;
    if (k < 0 || p->syms[k].kind != SYM_STATE) {
        error_at(p, "a symbolic state expected");
        recover(p);
        return;
    }
    int r = p->syms[k].sig;
    next(p);
    if (!expect_op(p, AO_COLON, ":")) {
        recover(p);
        return;
    }
    abel_val v = parse_expr(p);
    if (!expect_op(p, AO_SEMI, ";")) recover(p);
    if (abel_v_is_error(v)) return;
    encode_states(p, r);
    p->c->file = file;
    p->c->line = line;
    int cond = abel_v_to_cond(p->c, v);
    sreg *g = &p->sregs[r];
    long value = abel_num_small(p->syms[k].val.num);
    for (int b = 0; b < g->nbits; b++) {
        int one = (int)((value >> (g->nbits - 1 - b)) & 1);
        int target = async ? (one ? AX_ASET : AX_ACLR) : (one ? AX_SET : AX_CLR);
        add_eqn(p, g->bits[b], target, 0, 0, cond, file, line);
    }
}

/* the states of a functional block are numbers to the modules that use it */
static void settle_states(parser *p)
{
    for (int r = 0; r < p->nsregs; r++) {
        encode_states(p, r);
        int k = sym_find(p, p->sregs[r].name);
        if (k >= 0) {
            p->syms[k].val = sreg_value(p, r);
            p->syms[k].kind = SYM_CONST;
        }
        for (int i = 0; i < p->sregs[r].nstates; i++) p->syms[p->sregs[r].states[i]].kind = SYM_CONST;
    }
}

/* ------------------------------------------------------------- hierarchy */

static void push_port(parser *p, port **ports, int *n, int *cap, const char *name)
{
    if (*n == *cap) {
        int ncap = *cap ? *cap * 2 : 16;
        port *grown = abel_arena_alloc(p->c->arena, sizeof(port) * (size_t)ncap);
        if (*n) memcpy(grown, *ports, sizeof(port) * (size_t)*n);
        *ports = grown;
        *cap = ncap;
    }
    (*ports)[*n].name = abel_arena_strdup(p->c->arena, name);
    (*ports)[*n].dflt = -1;
    (*n)++;
}

/* (inputs[=value] -> outputs :> bidirectionals); returns the number of
 * ports, -1 after an error */
static int port_list(parser *p, port **out)
{
    port *ports = NULL;
    int n = 0, cap = 0, inputs = 1;
    if (!expect_op(p, AO_LPAREN, "(")) return -1;
    while (!is_op(&p->tok, AO_RPAREN)) {
        if (section_start(&p->tok) || is_op(&p->tok, AO_SEMI)) {
            error_at(p, "')' expected");
            return -1;
        }
        if (accept_op(p, AO_ARROW) || accept_op(p, AO_REGARROW)) {
            inputs = 0;
            continue;
        }
        if (accept_op(p, AO_COMMA)) continue;
        /* a name, a range of names or a set of them */
        int first = n, bracket = accept_op(p, AO_LBRACK);
        do {
            accept_op(p, AO_NOT);
            if (p->tok.type != AT_IDENT) {
                error_at(p, "a port name expected");
                return -1;
            }
            char name[ABEL_NAME_MAX];
            snprintf(name, sizeof(name), "%s", p->tok.text);
            next(p);
            if (accept_op(p, AO_RANGE)) {
                accept_op(p, AO_NOT);
                if (p->tok.type != AT_IDENT) {
                    error_at(p, "a port name expected after '..'");
                    return -1;
                }
                char **range;
                int count = name_range(p, name, p->tok.text, &range);
                next(p);
                for (int i = 0; i < count; i++) push_port(p, &ports, &n, &cap, range[i]);
            } else {
                push_port(p, &ports, &n, &cap, name);
            }
        } while (bracket && accept_op(p, AO_COMMA));
        if (bracket && !expect_op(p, AO_RBRACK, "]")) return -1;
        if (accept_op(p, AO_ASSIGN)) {
            abel_val v = parse_expr(p);
            if (v.kind == AV_NUM && inputs) {
                for (int i = first; i < n; i++) ports[i].dflt = abel_num_bit(v.num, n - 1 - i);
            } else if (!abel_v_is_error(v)) {
                abel_error(p->diag, p->c->file, p->c->line,
                           "a default value must be a number given to an input");
            }
        }
    }
    next(p);    /* ) */
    *out = ports;
    return n;
}

/* module INTERFACE (ports); */
static void declare_interface(parser *p, decl_name *names, int count)
{
    port *ports = NULL;
    next(p);    /* INTERFACE */
    int n = port_list(p, &ports);
    if (n < 0) {
        recover(p);
        return;
    }
    accept_op(p, AO_SEMI);
    if (count != 1) {
        abel_error(p->diag, names[0].file, names[0].line, "an interface declares one module");
        return;
    }
    if (p->nifaces == p->capifaces) {
        int cap = p->capifaces ? p->capifaces * 2 : 8;
        iface *grown = abel_arena_alloc(p->c->arena, sizeof(iface) * (size_t)cap);
        if (p->nifaces) memcpy(grown, p->ifaces, sizeof(iface) * (size_t)p->nifaces);
        p->ifaces = grown;
        p->capifaces = cap;
    }
    iface *f = &p->ifaces[p->nifaces++];
    f->module = names[0].name;
    f->ports = ports;
    f->nports = n;
}

static void set_default(parser *p, int sig, int value)
{
    parser *r = p->root;
    for (int i = 0; i < r->ndflts; i++) {
        if (r->dflts[i].sig == sig) {
            r->dflts[i].value = value;
            return;
        }
    }
    if (r->ndflts == r->capdflts) {
        int cap = r->capdflts ? r->capdflts * 2 : 64;
        port_default *grown = realloc(r->dflts, sizeof(port_default) * (size_t)cap);
        if (!grown) {
            fprintf(stderr, "ABEL-HDL: out of memory\n");
            exit(1);
        }
        r->dflts = grown;
        r->capdflts = cap;
    }
    r->dflts[r->ndflts].sig = sig;
    r->dflts[r->ndflts].value = value;
    r->ndflts++;
}

/* the defaults of a list of ports, looked up among the names of a module */
static void port_defaults(parser *p, parser *names, const port *ports, int n)
{
    for (int i = 0; i < n; i++) {
        if (ports[i].dflt < 0) continue;
        int k = sym_find(names, ports[i].name);
        if (k < 0 || names->syms[k].kind != SYM_SIGNAL) continue;
        set_default(p, names->syms[k].sig, ports[i].dflt);
    }
}

static int name_char(int c) { return isalnum(c) || c == '_' || c == '~'; }

/* does the text of a file declare the module? */
static int file_declares(const char *path, const char *module)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    size_t cap = 1 << 16, len = 0;
    char *text = malloc(cap + 1);
    size_t got;
    while (text && (got = fread(text + len, 1, cap - len, fp)) > 0) {
        len += got;
        if (len == cap) {
            char *grown = realloc(text, cap * 2 + 1);
            if (!grown) break;
            text = grown;
            cap *= 2;
        }
    }
    fclose(fp);
    if (!text) return 0;
    text[len] = '\0';
    size_t ml = strlen(module);
    int found = 0;
    for (size_t i = 0; i + 6 < len && !found; i++) {
        if (strncasecmp(text + i, "module", 6) || (i && name_char((unsigned char)text[i - 1])))
            continue;
        size_t j = i + 6;
        if (!isspace((unsigned char)text[j])) continue;
        while (j < len && isspace((unsigned char)text[j])) j++;
        if (j + ml <= len && !strncasecmp(text + j, module, ml) &&
            !name_char((unsigned char)text[j + ml]))
            found = 1;
    }
    free(text);
    return found;
}

static int parse_module(parser *p);

/* read the module from a file as the instance inst; 0 if the file has
 * no such module */
static int read_block(parser *p, const char *path, const char *module, int inst,
                      parser *q)
{
    abel_design *d = p->d;
    memset(q, 0, sizeof(*q));
    q->root = p->root;
    q->inst = inst;
    q->depth = p->depth + 1;
    q->d = d;
    q->c = p->c;
    q->diag = p->diag;
    q->cond = 1;
    q->lx = abel_lex_open(path, p->diag->out);
    if (!q->lx) return 0;
    abel_lex_set_constants(q->lx, directive_constant, q);
    abel_lex_set_widths(q->lx, directive_width);
    next(q);
    int found = 0;
    while (q->tok.type != AT_EOF && !found) {
        if (is_kw(&q->tok, AK_MODULE) && peek(q)->type == AT_IDENT &&
            !strcasecmp(peek(q)->text, module)) {
            found = 1;
            parse_module(q);
        } else {
            next(q);
        }
    }
    if (!found) {
        abel_lex_close(q->lx);
        return 0;
    }
    p->diag->errors += abel_lex_errors(q->lx);
    /* the lexer keeps the file names of the messages */
    if (d->nsublexers == d->capsublexers) {
        int cap = d->capsublexers ? d->capsublexers * 2 : 8;
        abel_lexer **grown = realloc(d->sublexers, sizeof(*grown) * (size_t)cap);
        if (!grown) {
            fprintf(stderr, "ABEL-HDL: out of memory\n");
            exit(1);
        }
        d->sublexers = grown;
        d->capsublexers = cap;
    }
    d->sublexers[d->nsublexers++] = q->lx;
    return 1;
}

/* the .abl files beside a file, in the order they are searched for a
 * module: the file named after it first */
static int candidate_files(const char *file, const char *module, char ***out)
{
    char dir[4096];
    const char *slash = strrchr(file, '/');
#ifdef _WIN32
    const char *bslash = strrchr(file, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
#endif
    if (slash) snprintf(dir, sizeof(dir), "%.*s", (int)(slash - file + 1), file);
    else dir[0] = '\0';
    char **names = NULL;
    int n = 0, cap = 0;
#ifdef _WIN32
    char pattern[4200];
    snprintf(pattern, sizeof(pattern), "%s*", dir);
    struct _finddata_t fd;
    intptr_t h = _findfirst(pattern, &fd);
    if (h != -1) {
        do {
            const char *name = fd.name;
            if (fd.attrib & _A_SUBDIR) continue;
#else
    DIR *dp = opendir(dir[0] ? dir : ".");
    if (dp) {
        struct dirent *de;
        while ((de = readdir(dp)) != NULL) {
            const char *name = de->d_name;
#endif
            size_t len = strlen(name);
            if (len < 5 || strcasecmp(name + len - 4, ".abl")) continue;
            if (n == cap) {
                cap = cap ? cap * 2 : 16;
                char **grown = realloc(names, sizeof(char *) * (size_t)cap);
                if (!grown) break;
                names = grown;
            }
            size_t plen = strlen(dir) + len + 1;
            names[n] = malloc(plen);
            if (!names[n]) break;
            snprintf(names[n], plen, "%s%s", dir, name);
            /* the file named after the module goes first */
            if (len - 4 == strlen(module) && !strncasecmp(name, module, len - 4)) {
                char *t = names[n];
                memmove(names + 1, names, sizeof(char *) * (size_t)n);
                names[0] = t;
            }
            n++;
#ifdef _WIN32
        } while (_findnext(h, &fd) == 0);
        _findclose(h);
    }
#else
        }
        closedir(dp);
    }
#endif
    *out = names;
    return n;
}

/* instance FUNCTIONAL_BLOCK module: read the module as signals named
 * instance/name */
static void instantiate(parser *p, const char *name, const char *module, const char *file,
                        int line)
{
    abel_design *d = p->d;
    if (sym_find(p, name) >= 0) {
        abel_error(p->diag, file, line, "%s is already declared", name);
        return;
    }
    if (p->depth >= 16) {
        abel_error(p->diag, file, line, "functional blocks are nested too deeply");
        return;
    }
    for (int i = p->inst;; i = d->insts[i].parent) {
        const char *m = i ? d->insts[i].module : d->module;
        if (m && !strcasecmp(m, module)) {
            abel_error(p->diag, file, line, "the module %s contains itself", module);
            return;
        }
        if (!i) break;
    }
    if (d->ninsts + 1 >= d->capinsts) {
        int cap = d->capinsts ? d->capinsts * 2 : 16;
        abel_inst *grown = realloc(d->insts, sizeof(abel_inst) * (size_t)cap);
        if (!grown) {
            fprintf(stderr, "ABEL-HDL: out of memory\n");
            exit(1);
        }
        d->insts = grown;
        d->capinsts = cap;
    }
    if (!d->ninsts) {
        memset(&d->insts[0], 0, sizeof(d->insts[0]));
        d->ninsts = 1;
    }
    int idx = d->ninsts++;
    abel_inst *in = &d->insts[idx];
    const char *parent = p->inst ? d->insts[p->inst].path : NULL;
    size_t len = (parent ? strlen(parent) + 1 : 0) + strlen(name) + 1;
    in->path = abel_arena_alloc(p->c->arena, len);
    snprintf(in->path, len, "%s%s%s", parent ? parent : "", parent ? "/" : "", name);
    in->module = abel_arena_strdup(p->c->arena, module);
    in->parent = p->inst;

    /* the module comes from the file that names it, from the file named
     * after it, or from another .abl file beside them */
    parser q;
    const char *here = abel_lex_main_file(p->lx);
    int found = read_block(p, here, module, idx, &q);
    if (!found) {
        char **files = NULL;
        int n = candidate_files(here, module, &files);
        for (int i = 0; i < n; i++) {
            if (!found && strcmp(files[i], here) && file_declares(files[i], module))
                found = read_block(p, files[i], module, idx, &q);
            free(files[i]);
        }
        free(files);
    }
    if (!found) {
        abel_error(p->diag, file, line,
                   "the module %s of the functional block %s is not found beside %s",
                   module, name, here);
        return;
    }
    settle_states(&q);
    /* default values of inputs: the module's own interface, then the
     * interface declaration of the module that uses it */
    port_defaults(p, &q, q.own_ports, q.nown_ports);
    for (int i = 0; i < p->nifaces; i++)
        if (!strcasecmp(p->ifaces[i].module, module))
            port_defaults(p, &q, p->ifaces[i].ports, p->ifaces[i].nports);
    /* the names of the block, as instance.name */
    for (int i = 0; i < q.nsyms; i++) {
        char full[2 * ABEL_NAME_MAX + 2];
        snprintf(full, sizeof(full), "%s.%s", name, q.syms[i].name);
        if (sym_find(p, full) >= 0) continue;
        sym t = q.syms[i];
        sym *y = sym_add(p, full);
        char *kept = y->name;
        *y = t;
        y->name = kept;
    }
    free(q.syms);
    free(q.hash);
    sym *y = sym_add(p, name);
    y->kind = SYM_INST;
    y->sig = idx;
}

/* names FUNCTIONAL_BLOCK module ; */
static void declare_functional_blocks(parser *p, decl_name *names, int count)
{
    next(p);    /* FUNCTIONAL_BLOCK */
    if (p->tok.type != AT_IDENT) {
        error_at(p, "a module name expected after functional_block");
        recover(p);
        return;
    }
    char module[ABEL_NAME_MAX];
    snprintf(module, sizeof(module), "%s", p->tok.text);
    next(p);
    if (!expect_op(p, AO_SEMI, ";")) recover(p);
    for (int i = 0; i < count; i++)
        instantiate(p, names[i].name, module, names[i].file, names[i].line);
}

#define MAX_DECL_NAMES 4096

static void declaration_with(parser *p, decl_name *names);

/* the names of a declaration live on the heap: functional blocks read
 * their modules from inside a declaration */
static void declaration(parser *p)
{
    decl_name *names = malloc(sizeof(decl_name) * MAX_DECL_NAMES);
    if (!names) {
        fprintf(stderr, "ABEL-HDL: out of memory\n");
        exit(1);
    }
    declaration_with(p, names);
    free(names);
}

static void declaration_with(parser *p, decl_name *names)
{
    int count = 0;

    /* an empty declaration */
    if (accept_op(p, AO_SEMI)) return;

    if (is_kw(&p->tok, AK_DEVICE)) {
        device_statement(p);
        return;
    }
    if (is_kw(&p->tok, AK_LIBRARY) || is_kw(&p->tok, AK_PROPERTY) || is_kw(&p->tok, AK_OPTIONS)) {
        abel_warning(p->diag, p->tok.file, p->tok.line, "the %s statement is ignored", p->tok.text);
        recover(p);
        return;
    }
    if (is_kw(&p->tok, AK_TITLE)) {
        next(p);
        if (p->tok.type == AT_STRING) {
            if (!p->inst) p->d->title = p->tok.str;
            next(p);
        } else {
            error_at(p, "a string expected after title");
        }
        accept_op(p, AO_SEMI);
        return;
    }
    if (is_kw(&p->tok, AK_FLAG)) {
        /* flag 'option', ...: compiler options that do not apply here */
        next(p);
        while (p->tok.type == AT_STRING) {
            next(p);
            if (!accept_op(p, AO_COMMA)) break;
        }
        accept_op(p, AO_SEMI);
        return;
    }
    if (is_kw(&p->tok, AK_INTERFACE)) {
        /* the module's own ports and the defaults of its inputs, for the
         * modules that use it: nothing to do when it is compiled by itself */
        if (!p->inst) {
            recover(p);
            return;
        }
        next(p);
        int n = port_list(p, &p->own_ports);
        if (n < 0) {
            recover(p);
            return;
        }
        p->nown_ports = n;
        accept_op(p, AO_SEMI);
        return;
    }
    int bracket = 0, bracket_negated = 0;
    for (;;) {
        int negated = bracket_negated;
        if (accept_op(p, AO_NOT)) negated = 1;
        if (!bracket && is_op(&p->tok, AO_LBRACK)) {
            /* [a3..a0] pin ...: the names of a set */
            next(p);
            bracket = 1;
            bracket_negated = negated;
            if (accept_op(p, AO_NOT)) negated = 1;
        }
        if (p->tok.type != AT_IDENT) {
            error_at(p, "a name expected");
            recover(p);
            return;
        }
        const char *file = p->tok.file;
        int line = p->tok.line;
        char first[ABEL_NAME_MAX];
        snprintf(first, sizeof(first), "%s", p->tok.text);
        next(p);
        if (accept_op(p, AO_RANGE)) {
            accept_op(p, AO_NOT);
            if (p->tok.type != AT_IDENT) {
                error_at(p, "a name expected after '..'");
                recover(p);
                return;
            }
            char **range;
            int n = name_range(p, first, p->tok.text, &range);
            next(p);
            for (int i = 0; i < n && count < MAX_DECL_NAMES; i++) {
                names[count].name = range[i];
                names[count].negated = negated;
                names[count].file = file;
                names[count].line = line;
                count++;
            }
        } else if (count < MAX_DECL_NAMES) {
            names[count].name = abel_arena_strdup(p->c->arena, first);
            names[count].negated = negated;
            names[count].file = file;
            names[count].line = line;
            count++;
        }
        if (bracket && accept_op(p, AO_RBRACK)) {
            bracket = 0;
            bracket_negated = 0;
        }
        if (!accept_op(p, AO_COMMA)) break;
    }
    if (bracket) {
        error_at(p, "']' expected");
        recover(p);
        return;
    }
    if (is_kw(&p->tok, AK_PIN)) {
        declare_signals(p, names, count, 0);
    } else if (is_kw(&p->tok, AK_NODE)) {
        declare_signals(p, names, count, 1);
    } else if (is_kw(&p->tok, AK_ISTYPE)) {
        declare_istype(p, names, count);
    } else if (is_op(&p->tok, AO_ASSIGN)) {
        declare_constants(p, names, count);
    } else if (is_kw(&p->tok, AK_DEVICE)) {
        device_statement(p);
    } else if (is_kw(&p->tok, AK_PROPERTY)) {
        abel_warning(p->diag, p->tok.file, p->tok.line, "the property statement is ignored");
        recover(p);
    } else if (is_kw(&p->tok, AK_MACRO)) {
        abel_error(p->diag, p->tok.file, p->tok.line, "macros are not supported");
        while (!is_op(&p->tok, AO_LBRACE) && !section_start(&p->tok)) next(p);
        skip_braces(p);
    } else if (is_kw(&p->tok, AK_STATE_REGISTER)) {
        declare_state_registers(p, names, count);
    } else if (is_kw(&p->tok, AK_STATE)) {
        declare_states(p, names, count);
    } else if (is_kw(&p->tok, AK_INTERFACE)) {
        declare_interface(p, names, count);
    } else if (is_kw(&p->tok, AK_FUNCTIONAL_BLOCK)) {
        declare_functional_blocks(p, names, count);
    } else if (is_kw(&p->tok, AK_EXTERNAL)) {
        abel_error(p->diag, p->tok.file, p->tok.line, "external declarations are not supported");
        recover(p);
    } else {
        error_at(p, "pin, node, istype or '=' expected");
        recover(p);
    }
}

/* ------------------------------------------------------------- equations */

static void statement(parser *p);

static int lhs_target(parser *p, int ext, int assign, int *target)
{
    int reg = assign == AO_REGASSIGN || assign == AO_DCREGASSIGN;
    if (ext == AX_NONE) {
        *target = reg ? ATG_PIN_REG : ATG_PIN_COM;
        return 1;
    }
    if (reg && (ext == AX_D || ext == AX_T || ext == AX_J || ext == AX_K || ext == AX_S ||
                ext == AX_R)) {
        /* older sources write the inputs of a flip-flop with := */
        abel_warning(p->diag, p->c->file, p->c->line,
                     ":= with the dot extension .%s is taken as =", abel_ext_name(ext));
    } else if (reg) {
        abel_error(p->diag, p->c->file, p->c->line,
                   "use = (not :=) with the dot extension .%s", abel_ext_name(ext));
        return 0;
    }
    if (ext == AX_FB || ext == AX_Q || ext == AX_PIN || ext == AX_COM) {
        abel_error(p->diag, p->c->file, p->c->line,
                   "the dot extension .%s is feedback; it cannot be assigned", abel_ext_name(ext));
        return 0;
    }
    if (ext == AX_FC || ext == AX_LD) {
        abel_error(p->diag, p->c->file, p->c->line,
                   "the dot extension .%s is not supported", abel_ext_name(ext));
        return 0;
    }
    *target = ext;
    return 1;
}

/* add the equations of lhs <assign> rhs */
static void assign_value(parser *p, abel_val lhs, int assign, abel_val rhs, int force_ext,
                         const char *file, int line)
{
    if (abel_v_is_error(lhs) || abel_v_is_error(rhs)) return;
    if (lhs.kind == AV_NUM || lhs.special) {
        abel_error(p->diag, file, line, "the left side of an equation must be signals");
        return;
    }
    int *bits = abel_arena_alloc(p->c->arena, sizeof(int) * (size_t)lhs.n);
    p->c->file = file;
    p->c->line = line;
    if (rhs.kind == AV_SET && lhs.kind == AV_BIT) {
        abel_error(p->diag, file, line,
                   "a set cannot be assigned to a single signal (compare it, as in s[1] == 1)");
        return;
    }
    if (rhs.kind == AV_SET && lhs.n != rhs.n && rhs.n != 1) {
        abel_error(p->diag, file, line, "%d signals on the left, %d elements on the right",
                   lhs.n, rhs.n);
        return;
    }
    if (!abel_v_widen(p->c, rhs, lhs.n, bits)) return;
    int dc = assign == AO_DCASSIGN || assign == AO_DCREGASSIGN;
    for (int i = 0; i < lhs.n; i++) {
        int node = lhs.bits[i], neg = 0;
        const abel_node *x = abel_net_node(p->c->net, node);
        if (x->op == AN_NOT) {
            neg = 1;
            x = abel_net_node(p->c->net, x->a);
        }
        if (x->op != AN_REF) {
            abel_error(p->diag, file, line, "the left side of an equation must be signals");
            return;
        }
        int sig = x->a, ext = x->b, target;
        if (force_ext != AX_NONE) {
            if (ext != AX_NONE) {
                abel_error(p->diag, file, line, "enable takes a signal without a dot extension");
                return;
            }
            ext = force_ext;
        }
        if (!lhs_target(p, ext, assign, &target)) return;
        add_eqn(p, sig, target, neg, dc, bits[i], file, line);
    }
}

static void assignment(parser *p, abel_val lhs, int force_ext)
{
    const char *file = p->c->file;
    int line = p->c->line;
    if (!is_op(&p->tok, AO_ASSIGN) && !is_op(&p->tok, AO_REGASSIGN) &&
        !is_op(&p->tok, AO_DCASSIGN) && !is_op(&p->tok, AO_DCREGASSIGN)) {
        error_at(p, "an assignment (=, :=, ?= or ?:=) expected");
        recover(p);
        return;
    }
    int assign = p->tok.id;
    next(p);
    abel_val rhs = parse_expr(p);
    /* in when-then, else may follow an equation without its ';' */
    if (!(p->cond != 1 && is_kw(&p->tok, AK_ELSE)) && !expect_op(p, AO_SEMI, ";")) {
        recover(p);
        return;
    }
    assign_value(p, lhs, assign, rhs, force_ext, file, line);
}

static void block(parser *p)
{
    if (accept_op(p, AO_LBRACE)) {
        while (!is_op(&p->tok, AO_RBRACE) && !section_start(&p->tok)) statement(p);
        expect_op(p, AO_RBRACE, "}");
        return;
    }
    statement(p);
}

static void when_statement(parser *p)
{
    next(p);    /* WHEN */
    abel_val cv = parse_expr(p);
    int cond = abel_v_is_error(cv) ? 0 : abel_v_to_cond(p->c, cv);
    if (!is_kw(&p->tok, AK_THEN)) {
        error_at(p, "then expected");
        recover(p);
        return;
    }
    next(p);
    int outer = p->cond;
    p->cond = abel_n_and(p->c->net, outer, cond);
    block(p);
    if (is_kw(&p->tok, AK_ELSE)) {
        next(p);
        p->cond = abel_n_and(p->c->net, outer, abel_n_not(p->c->net, cond));
        if (is_kw(&p->tok, AK_WHEN)) when_statement(p);
        else block(p);
    }
    p->cond = outer;
}

static void statement(parser *p)
{
    if (accept_op(p, AO_SEMI)) return;
    if (is_kw(&p->tok, AK_WHEN)) {
        when_statement(p);
        return;
    }
    if (is_op(&p->tok, AO_LBRACE)) {
        block(p);
        return;
    }
    if (is_kw(&p->tok, AK_ENABLE)) {
        next(p);
        abel_val lhs = parse_unary(p);
        assignment(p, lhs, AX_OE);
        return;
    }
    if (p->tok.type == AT_IDENT || is_op(&p->tok, AO_NOT) || is_op(&p->tok, AO_LBRACK) ||
        is_op(&p->tok, AO_LPAREN)) {
        abel_val lhs = parse_unary(p);
        assignment(p, lhs, AX_NONE);
        return;
    }
    error_at(p, "an equation expected");
    recover(p);
}

/* ------------------------------------------------- tables and diagrams */

static void skip_section(parser *p)
{
    next(p);
    while (!section_start(&p->tok)) next(p);
}


/* The outputs of a truth table or state diagram, one per bit. Their
 * on-sets are collected at the pin: a value of 1 for an active-low
 * signal is a 0 at its pin, and rows or transitions that leave a bit
 * unspecified give 0 at the pin. */
typedef struct {
    int n;
    int *sig, *target;
    int *flip;                  /* the pin is the complement of the value */
    int *low;                   /* the pin is the complement of the signal */
    int *acc;                   /* on-set at the pin */
    int *cur;                   /* the value at the pin now */
    int *hold;                  /* keep the value when nothing applies */
} outputs;

static int outputs_of(parser *p, abel_val v, int assign, outputs *o, const char *file, int line)
{
    memset(o, 0, sizeof(*o));
    if (abel_v_is_error(v)) return 0;
    if (v.kind == AV_NUM || v.special) {
        abel_error(p->diag, file, line, "the outputs must be signals");
        return 0;
    }
    o->n = v.n;
    size_t size = sizeof(int) * (size_t)v.n;
    o->sig = abel_arena_alloc(p->c->arena, size);
    o->target = abel_arena_alloc(p->c->arena, size);
    o->flip = abel_arena_alloc(p->c->arena, size);
    o->low = abel_arena_alloc(p->c->arena, size);
    o->acc = abel_arena_alloc(p->c->arena, size);
    o->cur = abel_arena_alloc(p->c->arena, size);
    o->hold = abel_arena_alloc(p->c->arena, size);
    for (int i = 0; i < v.n; i++) {
        const abel_node *x = abel_net_node(p->c->net, v.bits[i]);
        int neg = 0;
        if (x->op == AN_NOT) {
            neg = 1;
            x = abel_net_node(p->c->net, x->a);
        }
        if (x->op != AN_REF) {
            abel_error(p->diag, file, line, "the outputs must be signals");
            return 0;
        }
        p->c->file = file;
        p->c->line = line;
        if (!lhs_target(p, x->b, assign, &o->target[i])) return 0;
        o->sig[i] = x->a;
        const abel_signal *sg = &p->d->sigs[x->a];
        int pin_level = o->target[i] == ATG_PIN_COM || o->target[i] == ATG_PIN_REG;
        /* the header may name !s: its values are those of !s */
        o->low[i] = pin_level && sg->active_low;
        o->flip[i] = neg ^ o->low[i];
        /* the present state is the register's, also where the pin
         * could be read instead */
        int now = abel_n_ref(p->c->net, x->a, AX_FB);
        o->cur[i] = o->low[i] ? abel_n_not(p->c->net, now) : now;
        o->hold[i] = (sg->attrs & (AA_REG_T | AA_REG_JK | AA_REG_SR)) != 0;
    }
    return 1;
}

/* rows or transitions selected by cond give the outputs value v */
static void outputs_add(parser *p, outputs *o, int cond, abel_val v, const char *file, int line)
{
    if (!o->n || abel_v_is_error(v)) return;
    int *bits = abel_arena_alloc(p->c->arena, sizeof(int) * (size_t)o->n);
    p->c->file = file;
    p->c->line = line;
    if (v.kind == AV_SET && v.n != o->n) {
        abel_error(p->diag, file, line, "%d outputs, but a value of %d elements", o->n, v.n);
        return;
    }
    if (!abel_v_widen(p->c, v, o->n, bits)) return;
    for (int i = 0; i < o->n; i++) {
        if (abel_n_is_dc(p->c->net, bits[i])) continue;
        int pin = o->flip[i] ? abel_n_not(p->c->net, bits[i]) : bits[i];
        o->acc[i] = abel_n_or(p->c->net, o->acc[i], abel_n_and(p->c->net, cond, pin));
    }
}

static void outputs_finish(parser *p, outputs *o, const char *file, int line)
{
    for (int i = 0; i < o->n; i++)
        add_eqn(p, o->sig[i], o->target[i], o->low[i], 0, o->acc[i], file, line);
}

/* TRUTH_TABLE (inputs [:> registered outputs] [-> outputs]) rows */
static void truth_table(parser *p)
{
    const char *file = p->tok.file;
    int line = p->tok.line;
    outputs reg = {0}, com = {0};
    int ok = 1;
    next(p);
    if (!expect_op(p, AO_LPAREN, "(")) {
        skip_section(p);
        return;
    }
    abel_val in = parse_expr(p);
    if (accept_op(p, AO_REGARROW))
        ok &= outputs_of(p, parse_expr(p), AO_REGASSIGN, &reg, file, line);
    if (accept_op(p, AO_ARROW))
        ok &= outputs_of(p, parse_expr(p), AO_ASSIGN, &com, file, line);
    if (!reg.n && !com.n && ok) error_at(p, "'->' or ':>' expected");
    if (!expect_op(p, AO_RPAREN, ")") || abel_v_is_error(in) || !ok) {
        while (!section_start(&p->tok)) next(p);
        return;
    }
    accept_op(p, AO_SEMI);
    while (!section_start(&p->tok)) {
        const char *rfile = p->tok.file;
        int rline = p->tok.line;
        abel_val row = parse_expr(p), rv = abel_v_error(), cv = abel_v_error();
        if (reg.n && expect_op(p, AO_REGARROW, ":>")) rv = parse_expr(p);
        if (com.n && expect_op(p, AO_ARROW, "->")) cv = parse_expr(p);
        if (!expect_op(p, AO_SEMI, ";")) {
            recover(p);
            continue;
        }
        if (abel_v_is_error(row)) continue;
        p->c->file = rfile;
        p->c->line = rline;
        abel_val match = abel_v_binary(p->c, AO_EQ, in, row);
        if (abel_v_is_error(match)) continue;
        int m = abel_v_to_cond(p->c, match);
        if (reg.n) outputs_add(p, &reg, m, rv, rfile, rline);
        if (com.n) outputs_add(p, &com, m, cv, rfile, rline);
    }
    outputs_finish(p, &reg, file, line);
    outputs_finish(p, &com, file, line);
}

typedef struct {
    abel_val state;             /* the state register, read */
    outputs next;               /* its next state */
    int moved;                  /* some transition applies */
} diagram;

static void state_statement(parser *p, diagram *g, int cond);

/* another equation of a WITH clause: a name followed by an assignment
 * or a dot extension (a case item has a ':' instead) */
static int with_equation_follows(parser *p)
{
    if (is_kw(&p->tok, AK_ENDWITH)) return 0;
    if (p->tok.type != AT_IDENT) return 0;
    const abel_tok *t = peek(p);
    return t->type == AT_OP && (t->id == AO_ASSIGN || t->id == AO_REGASSIGN ||
                                t->id == AO_DCASSIGN || t->id == AO_DCREGASSIGN ||
                                t->id == AO_DOT);
}

/* a next state, optionally followed by WITH equations */
static void next_state(parser *p, diagram *g, int cond)
{
    const char *file = p->tok.file;
    int line = p->tok.line;
    abel_val v = parse_expr(p);
    outputs_add(p, &g->next, cond, v, file, line);
    g->moved = abel_n_or(p->c->net, g->moved, cond);
    if (is_kw(&p->tok, AK_WITH)) {
        next(p);
        int outer = p->cond;
        p->cond = cond;
        if (accept_op(p, AO_LBRACE)) {
            while (!is_op(&p->tok, AO_RBRACE) && !section_start(&p->tok)) statement(p);
            expect_op(p, AO_RBRACE, "}");
        } else {
            /* equations up to ENDWITH, which older sources leave out */
            statement(p);
            while (with_equation_follows(p)) statement(p);
        }
        p->cond = outer;
        if (is_kw(&p->tok, AK_ENDWITH)) {
            next(p);
            accept_op(p, AO_SEMI);
        }
    }
}

static int transition_start(const abel_tok *t)
{
    return is_kw(t, AK_IF) || is_kw(t, AK_CASE) || is_kw(t, AK_GOTO) || is_op(t, AO_LBRACE);
}

static void transition_body(parser *p, diagram *g, int cond)
{
    if (transition_start(&p->tok)) state_statement(p, g, cond);
    else next_state(p, g, cond);
}

static int condition(parser *p)
{
    abel_val v = parse_expr(p);
    return abel_v_is_error(v) ? 0 : abel_v_to_cond(p->c, v);
}

static void state_statement(parser *p, diagram *g, int cond)
{
    abel_net *n = p->c->net;
    if (is_kw(&p->tok, AK_GOTO)) {
        next(p);
        next_state(p, g, cond);
        accept_op(p, AO_SEMI);
    } else if (is_kw(&p->tok, AK_IF)) {
        next(p);
        int c = condition(p);
        if (!is_kw(&p->tok, AK_THEN)) {
            error_at(p, "then expected");
            recover(p);
            return;
        }
        next(p);
        transition_body(p, g, abel_n_and(n, cond, c));
        /* older sources end the THEN part with ';' before ELSE */
        if (is_op(&p->tok, AO_SEMI) && is_kw(peek(p), AK_ELSE)) next(p);
        if (is_kw(&p->tok, AK_ELSE)) {
            next(p);
            transition_body(p, g, abel_n_and(n, cond, abel_n_not(n, c)));
        }
        accept_op(p, AO_SEMI);
    } else if (is_kw(&p->tok, AK_CASE)) {
        next(p);
        /* the items should exclude each other; where they do not, the
         * first that applies is taken */
        int rest = cond;
        while (!is_kw(&p->tok, AK_ENDCASE) && !section_start(&p->tok) &&
               !is_kw(&p->tok, AK_STATE)) {
            int c = condition(p);
            if (!expect_op(p, AO_COLON, ":")) {
                recover(p);
                continue;
            }
            transition_body(p, g, abel_n_and(n, rest, c));
            rest = abel_n_and(n, rest, abel_n_not(n, c));
            accept_op(p, AO_SEMI);
        }
        if (is_kw(&p->tok, AK_ENDCASE)) next(p);
        else error_at(p, "endcase expected");
        accept_op(p, AO_SEMI);
    } else if (accept_op(p, AO_LBRACE)) {
        while (!is_op(&p->tok, AO_RBRACE) && !section_start(&p->tok) && !is_kw(&p->tok, AK_STATE))
            state_statement(p, g, cond);
        expect_op(p, AO_RBRACE, "}");
    } else {
        /* an output equation of the state */
        int outer = p->cond;
        p->cond = cond;
        statement(p);
        p->cond = outer;
    }
}

/* the state register read from its registers (.FB), also where the
 * pins could be read instead */
static abel_val register_feedback(parser *p, abel_val v)
{
    if (v.kind != AV_BIT && v.kind != AV_SET) return v;
    abel_net *n = p->c->net;
    abel_val r = v.kind == AV_BIT ? abel_v_bit(p->c, 0) : abel_v_set(p->c, v.n);
    for (int i = 0; i < v.n; i++) {
        int x = v.bits[i], neg = 0;
        const abel_node *q = abel_net_node(n, x);
        if (q->op == AN_NOT) {
            neg = 1;
            q = abel_net_node(n, q->a);
        }
        if (q->op == AN_REF && q->b == AX_NONE) {
            x = abel_n_ref(n, q->a, AX_FB);
            if (neg) x = abel_n_not(n, x);
        }
        r.bits[i] = x;
    }
    r.special = v.special;
    return r;
}

/* STATE_DIAGRAM state_register [-> state_outputs] states */
static void state_diagram(parser *p)
{
    const char *file = p->tok.file;
    int line = p->tok.line;
    diagram g;
    memset(&g, 0, sizeof(g));
    next(p);
    g.state = parse_expr(p);
    abel_val out = g.state;
    int assign = AO_REGASSIGN;
    if (accept_op(p, AO_ARROW)) {
        out = parse_expr(p);
        assign = AO_ASSIGN;
    }
    accept_op(p, AO_SEMI);
    if (abel_v_is_error(g.state) || !outputs_of(p, out, assign, &g.next, file, line)) {
        while (!section_start(&p->tok)) next(p);
        return;
    }
    if (assign == AO_ASSIGN)
        for (int i = 0; i < g.next.n; i++) g.next.hold[i] = 0;
    /* with -> state_outputs, the state register may be inputs */
    abel_val present = assign == AO_REGASSIGN ? register_feedback(p, g.state) : g.state;
    for (;;) {
        if (is_kw(&p->tok, AK_ASYNC_RESET) || is_kw(&p->tok, AK_SYNC_RESET)) {
            reset_statement(p);
            continue;
        }
        if (section_start(&p->tok)) break;
        if (!is_kw(&p->tok, AK_STATE)) {
            error_at(p, "state expected");
            recover(p);
            continue;
        }
        next(p);
        const char *sfile = p->tok.file;
        int sline = p->tok.line;
        abel_val sv = parse_expr(p);
        if (!expect_op(p, AO_COLON, ":")) {
            recover(p);
            continue;
        }
        p->c->file = sfile;
        p->c->line = sline;
        abel_val in = abel_v_binary(p->c, AO_EQ, present, sv);
        int here = abel_v_is_error(in) ? 0 : abel_v_to_cond(p->c, in);
        while (!is_kw(&p->tok, AK_STATE) && !section_start(&p->tok))
            state_statement(p, &g, here);
    }
    /* T, JK and SR registers keep their state when no transition applies;
     * D registers are cleared */
    abel_net *n = p->c->net;
    for (int i = 0; i < g.next.n; i++)
        if (g.next.hold[i])
            g.next.acc[i] = abel_n_or(n, g.next.acc[i],
                                      abel_n_and(n, abel_n_not(n, g.moved), g.next.cur[i]));
    outputs_finish(p, &g.next, file, line);
}

/* ---------------------------------------------------------- test vectors */

/* A value of the test vectors, with its top-level elements when it is
 * written as a set: [a, Q] -> ... with a set Q takes [0, 2] as 0 for a
 * and 2 for Q. */
typedef struct {
    abel_val v;
    abel_val *items;
    int nitems;
} vector_value;

static vector_value vector_expr(parser *p)
{
    vector_value r;
    p->collect_items = 1;
    p->items = NULL;
    p->nitems = 0;
    int set = is_op(&p->tok, AO_LBRACK);
    r.v = parse_expr(p);
    p->collect_items = 0;
    r.items = set ? p->items : NULL;
    r.nitems = set ? p->nitems : 0;
    p->items = NULL;
    p->nitems = 0;
    return r;
}

static int value_width(abel_val v) { return v.kind == AV_NUM ? 1 : v.n; }

/* the signals of a test vector header */
static int vector_signals(parser *p, abel_val v, int **sig, int **neg, const char *file, int line)
{
    if (abel_v_is_error(v)) return -1;
    if (v.kind == AV_NUM || v.special) {
        abel_error(p->diag, file, line, "test vectors need signals in their header");
        return -1;
    }
    *sig = abel_arena_alloc(p->c->arena, sizeof(int) * (size_t)v.n);
    *neg = abel_arena_alloc(p->c->arena, sizeof(int) * (size_t)v.n);
    int warned = 0;
    for (int i = 0; i < v.n; i++) {
        const abel_node *x = abel_net_node(p->c->net, v.bits[i]);
        int inv = 0;
        if (x->op == AN_DC || x->op == AN_ZERO || x->op == AN_ONE) {
            /* a .X. in the header: a column that is not used; so is a
             * constant, such as a symbolic state named in the header */
            if (x->op != AN_DC && !warned) {
                abel_warning(p->diag, file, line,
                             "a constant in the header of the test vectors is not checked");
                warned = 1;
            }
            (*sig)[i] = -1;
            (*neg)[i] = 0;
            continue;
        }
        if (x->op == AN_NOT) {
            inv = 1;
            x = abel_net_node(p->c->net, x->a);
        }
        if (x->op != AN_REF || (x->b != AX_NONE && x->b != AX_PIN)) {
            abel_error(p->diag, file, line, "test vectors need signals in their header");
            return -1;
        }
        (*sig)[i] = x->a;
        (*neg)[i] = inv;
    }
    return v.n;
}

static int vector_bits(parser *p, abel_val v, int n, char *out, const char *file, int line);

/* the characters of a test vector value for a header */
static int vector_values(parser *p, const vector_value *head, const vector_value *val, int n,
                         char *out, const char *file, int line)
{
    /* element by element, when both are sets of as many elements */
    if (head->items && val->items && head->nitems == val->nitems && head->nitems > 1) {
        int at = 0;
        for (int i = 0; i < head->nitems; i++) {
            int w = value_width(head->items[i]);
            if (!vector_bits(p, val->items[i], w, out + at, file, line)) return 0;
            at += w;
        }
        return at == n;
    }
    return vector_bits(p, val->v, n, out, file, line);
}

static int vector_bits(parser *p, abel_val v, int n, char *out, const char *file, int line)
{
    static const char k_special[] = "CDFKPUXZ";     /* AS_C ... AS_Z */
    if (abel_v_is_error(v)) return 0;
    int *bits = abel_arena_alloc(p->c->arena, sizeof(int) * (size_t)n);
    p->c->file = file;
    p->c->line = line;
    if (v.kind == AV_SET && v.n != n) {
        abel_error(p->diag, file, line, "%d columns, but a value of %d elements", n, v.n);
        return 0;
    }
    if (!abel_v_widen(p->c, v, n, bits)) return 0;
    for (int i = 0; i < n; i++) {
        const abel_node *x = abel_net_node(p->c->net, bits[i]);
        if (x->op == AN_ZERO) out[i] = '0';
        else if (x->op == AN_ONE) out[i] = '1';
        else if (x->op == AN_DC) out[i] = x->a ? k_special[x->a - 1] : 'X';
        else {
            abel_error(p->diag, file, line, "test vector values must be constants");
            return 0;
        }
    }
    return 1;
}

/* TEST_VECTORS ['name'] (inputs -> outputs) rows */
static void test_vectors(parser *p)
{
    const char *file = p->tok.file;
    int line = p->tok.line;
    abel_vectors t;
    memset(&t, 0, sizeof(t));
    t.file = file;
    t.line = line;
    next(p);
    if (p->tok.type == AT_STRING) next(p);
    if (!expect_op(p, AO_LPAREN, "(")) {
        while (!section_start(&p->tok)) next(p);
        return;
    }
    int *isig = NULL, *ineg = NULL, *osig = NULL, *oneg = NULL;
    vector_value ihead = vector_expr(p), ohead = {abel_v_error(), NULL, 0};
    t.nin = vector_signals(p, ihead.v, &isig, &ineg, file, line);
    int ok = t.nin >= 0;
    if (!expect_op(p, AO_ARROW, "->")) ok = 0;
    if (ok) {
        ohead = vector_expr(p);
        t.nout = vector_signals(p, ohead.v, &osig, &oneg, file, line);
        ok = t.nout >= 0;
    }
    if (!expect_op(p, AO_RPAREN, ")")) ok = 0;
    if (!ok) {
        while (!section_start(&p->tok)) next(p);
        return;
    }
    accept_op(p, AO_SEMI);
    int width = t.nin + t.nout;
    t.sig = abel_arena_alloc(p->c->arena, sizeof(int) * (size_t)(width ? width : 1));
    t.neg = abel_arena_alloc(p->c->arena, sizeof(int) * (size_t)(width ? width : 1));
    for (int i = 0; i < t.nin; i++) {
        t.sig[i] = isig[i];
        t.neg[i] = ineg[i];
    }
    for (int i = 0; i < t.nout; i++) {
        t.sig[t.nin + i] = osig[i];
        t.neg[t.nin + i] = oneg[i];
    }
    int cap = 0;
    while (!section_start(&p->tok)) {
        const char *rfile = p->tok.file;
        int rline = p->tok.line;
        vector_value in = vector_expr(p), out = {abel_v_error(), NULL, 0};
        if (expect_op(p, AO_ARROW, "->")) out = vector_expr(p);
        if (!expect_op(p, AO_SEMI, ";")) {
            recover(p);
            continue;
        }
        if (!ok) continue;
        if (t.nrows == cap) {
            cap = cap ? cap * 2 : 64;
            char *grown = realloc(t.vals, (size_t)cap * (size_t)(width ? width : 1));
            if (!grown) {
                abel_error(p->diag, rfile, rline, "out of memory");
                ok = 0;
                continue;
            }
            t.vals = grown;
        }
        char *row = t.vals + (size_t)t.nrows * (size_t)width;
        if (vector_values(p, &ihead, &in, t.nin, row, rfile, rline) &&
            vector_values(p, &ohead, &out, t.nout, row + t.nin, rfile, rline))
            t.nrows++;
    }
    if (!ok || !t.nrows) {
        free(t.vals);
        return;
    }
    if (p->d->nvecs == p->d->capvecs) {
        int ncap = p->d->capvecs ? p->d->capvecs * 2 : 4;
        abel_vectors *grown = realloc(p->d->vecs, sizeof(*grown) * (size_t)ncap);
        if (!grown) {
            free(t.vals);
            return;
        }
        p->d->vecs = grown;
        p->d->capvecs = ncap;
    }
    p->d->vecs[p->d->nvecs++] = t;
}

/* XOR_FACTORS: signal = factor; ... The factors guide the reduction for
 * devices with XOR gates; they do not change the function, and the CUPL
 * minimizer chooses the implementation, so they are read and not used. */
static void xor_factors(parser *p)
{
    abel_warning(p->diag, p->tok.file, p->tok.line,
                 "xor_factors do not change the logic and are not used");
    next(p);
    accept_op(p, AO_SEMI);
    while (!section_start(&p->tok)) {
        abel_val lhs = parse_unary(p);
        if (!is_op(&p->tok, AO_ASSIGN) && !is_op(&p->tok, AO_REGASSIGN)) {
            error_at(p, "'=' or ':=' expected");
            recover(p);
            continue;
        }
        next(p);
        abel_val rhs = parse_expr(p);
        if (!expect_op(p, AO_SEMI, ";")) recover(p);
        (void)lhs;
        (void)rhs;
    }
}

static void add_fuse(parser *p, long fuse, int value)
{
    abel_design *d = p->d;
    for (int i = 0; i < d->nfuses; i++) {
        if (d->fuse_num[i] == fuse) {
            d->fuse_val[i] = (unsigned char)value;
            return;
        }
    }
    if (d->nfuses == d->capfuses) {
        int cap = d->capfuses ? d->capfuses * 2 : 64;
        long *num = realloc(d->fuse_num, sizeof(long) * (size_t)cap);
        if (num) d->fuse_num = num;
        unsigned char *val = realloc(d->fuse_val, (size_t)cap);
        if (val) d->fuse_val = val;
        if (!num || !val) {
            fprintf(stderr, "ABEL-HDL: out of memory\n");
            exit(1);
        }
        d->capfuses = cap;
    }
    d->fuse_num[d->nfuses] = fuse;
    d->fuse_val[d->nfuses] = (unsigned char)value;
    d->nfuses++;
}

/* FUSES: number = value; [numbers] = value; with the fuse numbers of the
 * device's JEDEC map. A value for several fuses gives the last one its
 * least significant bit; 1 is a blown fuse. */
static void fuses(parser *p)
{
    if (p->inst) {
        abel_warning(p->diag, p->tok.file, p->tok.line,
                     "the fuses of a functional block are not used");
        skip_section(p);
        return;
    }
    if (!p->d->fuses_file) {
        p->d->fuses_file = p->tok.file;
        p->d->fuses_line = p->tok.line;
    }
    next(p);
    accept_op(p, AO_SEMI);
    while (!section_start(&p->tok)) {
        long nums[256];
        int n = 0, failed = 0;
        int bracket = accept_op(p, AO_LBRACK);
        do {
            long a = small_number(p, parse_expr(p), "a fuse number"), b = a;
            if (accept_op(p, AO_RANGE)) {
                accept_op(p, AO_DOT);   /* [3478...3491] */
                b = small_number(p, parse_expr(p), "a fuse number");
            }
            if (a < 0 || b < 0) {
                failed = 1;
                break;
            }
            for (long f = a;; f += a > b ? -1 : 1) {
                if (n == 256) {
                    abel_error(p->diag, p->c->file, p->c->line,
                               "a fuses statement sets at most 256 fuses");
                    failed = 1;
                    break;
                }
                nums[n++] = f;
                if (f == b) break;
            }
        } while (!failed && bracket && accept_op(p, AO_COMMA));
        if (!failed && bracket && !expect_op(p, AO_RBRACK, "]")) failed = 1;
        if (!failed && !expect_op(p, AO_ASSIGN, "=")) failed = 1;
        if (failed) {
            recover(p);
            continue;
        }
        abel_val v = parse_expr(p);
        if (!expect_op(p, AO_SEMI, ";")) recover(p);
        int bits[256];
        if (abel_v_is_error(v) || !abel_v_widen(p->c, v, n, bits)) continue;
        for (int i = 0; i < n; i++) {
            if (bits[i] > 1) {
                abel_error(p->diag, p->c->file, p->c->line, "a fuse value must be a number");
                break;
            }
            add_fuse(p, nums[i], bits[i]);
        }
    }
}

/* ---------------------------------------------------------------- module */

static void module_body(parser *p)
{
    int in_equations = 0;
    while (p->tok.type != AT_EOF && !is_kw(&p->tok, AK_END) && !is_kw(&p->tok, AK_MODULE)) {
        if (p->tok.type == AT_KEYWORD) {
            switch (p->tok.id) {
            case AK_DECLARATIONS:
                next(p);
                accept_op(p, AO_SEMI);
                in_equations = 0;
                continue;
            case AK_EQUATIONS:
                next(p);
                accept_op(p, AO_SEMI);
                in_equations = 1;
                continue;
            case AK_TEST_VECTORS:
                /* those of a functional block test it by itself */
                if (p->inst) skip_section(p);
                else test_vectors(p);
                in_equations = 0;
                continue;
            case AK_TRACE:
                /* trace (inputs -> outputs); selects what a simulator
                 * prints, which the listing of csim does not need */
                next(p);
                while (!is_op(&p->tok, AO_SEMI) && !section_start(&p->tok)) next(p);
                accept_op(p, AO_SEMI);
                continue;
            case AK_TRUTH_TABLE:
                truth_table(p);
                in_equations = 0;
                continue;
            case AK_STATE_DIAGRAM:
                state_diagram(p);
                in_equations = 0;
                continue;
            case AK_ASYNC_RESET:
            case AK_SYNC_RESET:
                reset_statement(p);
                continue;
            case AK_XOR_FACTORS:
                xor_factors(p);
                in_equations = 0;
                continue;
            case AK_FUSES:
                fuses(p);
                in_equations = 0;
                continue;
            default:
                break;
            }
        }
        if (in_equations) statement(p);
        else declaration(p);
    }
}

static int parse_module(parser *p)
{
    /* MODULE name [(arguments)] [;] */
    next(p);
    if (p->tok.type != AT_IDENT) {
        error_at(p, "a module name expected");
        return 0;
    }
    char *name = abel_arena_strdup(p->c->arena, p->tok.text);
    if (!p->inst) p->d->module = name;
    next(p);
    if (accept_op(p, AO_LPAREN)) {
        abel_error(p->diag, p->c->file, p->c->line, "module arguments are not supported");
        while (!is_op(&p->tok, AO_RPAREN) && p->tok.type != AT_EOF) next(p);
        accept_op(p, AO_RPAREN);
    }
    accept_op(p, AO_SEMI);
    module_body(p);
    if (is_kw(&p->tok, AK_END)) {
        next(p);
        if (p->tok.type == AT_IDENT) {
            if (strcmp(p->tok.text, name))
                abel_warning(p->diag, p->tok.file, p->tok.line,
                             "end %s closes the module %s", p->tok.text, name);
            next(p);
        }
        accept_op(p, AO_SEMI);
    } else {
        abel_error(p->diag, p->tok.file, p->tok.line, "end of module %s missing", name);
    }
    return 1;
}

/* Join the functional blocks to the modules that use them. An input
 * port wired to a signal (instance.in = signal) becomes that signal; an
 * output port wired to a signal of the module above (out = instance.q)
 * becomes that signal, which takes its equations and attributes, so a
 * register of a block is the register of the pin it drives. */
static int find_alias(int *map, int s)
{
    while (map[s] != s) {
        map[s] = map[map[s]];
        s = map[s];
    }
    return s;
}

/* the signal an equation copies: x = y, unconditional, -1 if none */
static int plain_copy(abel_design *d, const abel_eqn *q, int *map)
{
    if (q->target != ATG_PIN_COM || q->negate || q->dc || q->cond != 1) return -1;
    const abel_node *x = abel_net_node(d->ctx.net, q->rhs);
    if (x->op != AN_REF || x->b != AX_NONE) return -1;
    return find_alias(map, x->a);
}

static void link_blocks(parser *p)
{
    abel_design *d = p->d;
    if (d->ninsts < 2) return;
    int ns = d->nsigs;
    int *map = malloc(sizeof(int) * (size_t)ns);
    int *count = calloc((size_t)ns, sizeof(int));
    int *last = malloc(sizeof(int) * (size_t)ns);
    if (!map || !count || !last) {
        fprintf(stderr, "ABEL-HDL: out of memory\n");
        exit(1);
    }
    for (int s = 0; s < ns; s++) map[s] = s;
    for (int i = 0; i < d->neqns; i++) {
        count[d->eqns[i].sig]++;
        last[d->eqns[i].sig] = i;
    }
    /* inputs nothing drives take their default values */
    for (int i = 0; i < p->ndflts; i++) {
        int s = p->dflts[i].sig;
        if (count[s]) continue;
        add_eqn(p, s, ATG_PIN_COM, 0, 0, p->dflts[i].value ? 1 : 0, d->sigs[s].file,
                d->sigs[s].line);
        count[s]++;
        last[s] = d->neqns - 1;
    }
    /* signals of the blocks that only copy another signal */
    for (int s = 0; s < ns; s++) {
        abel_signal *sg = &d->sigs[s];
        if (!sg->inst || count[s] != 1 || (sg->attrs & AA_REG)) continue;
        int y = plain_copy(d, &d->eqns[last[s]], map);
        if (y < 0 || y == s || find_alias(map, y) == s) continue;
        map[s] = y;
        d->eqns[last[s]].sig = -1;
        count[s] = 0;
    }
    /* outputs of the blocks that drive a signal of the top module */
    for (int x = 0; x < ns; x++) {
        abel_signal *top = &d->sigs[x];
        if (top->inst || count[x] != 1) continue;
        int s = plain_copy(d, &d->eqns[last[x]], map);
        if (s < 0 || s == x || !d->sigs[s].inst || !count[s] ||
            d->sigs[s].active_low != top->active_low)
            continue;
        abel_signal *sub = &d->sigs[s];
        /* the attributes of the block's signal decide; the top module's
         * fill in what it leaves open */
        unsigned kind = AA_COM | AA_REG | AA_REG_D | AA_REG_G | AA_REG_JK | AA_REG_SR |
                        AA_REG_T | AA_REG_L;
        unsigned pol = AA_BUFFER | AA_INVERT;
        unsigned attrs = sub->attrs | (top->attrs & ~(kind | pol));
        if (!(sub->attrs & kind)) attrs |= top->attrs & kind;
        if (!(sub->attrs & pol)) attrs |= top->attrs & pol;
        top->attrs = attrs;
        d->eqns[last[x]].sig = -1;
        map[s] = x;
        count[x] = count[s];
        count[s] = 0;
    }
    /* move the equations and references */
    int n = 0;
    for (int i = 0; i < d->neqns; i++) {
        if (d->eqns[i].sig < 0) continue;
        d->eqns[i].sig = find_alias(map, d->eqns[i].sig);
        d->eqns[n++] = d->eqns[i];
    }
    d->neqns = n;
    for (int s = 0; s < ns; s++) find_alias(map, s);
    abel_net_remap(d->ctx.net, map, ns);
    for (int v = 0; v < d->nvecs; v++)
        for (int i = 0; i < d->vecs[v].nin + d->vecs[v].nout; i++)
            if (d->vecs[v].sig[i] >= 0 && d->vecs[v].sig[i] < ns)
                d->vecs[v].sig[i] = map[d->vecs[v].sig[i]];
    free(map);
    free(count);
    free(last);
}

int abel_parse(const char *path, const char *module, abel_design *d, abel_diag *diag)
{
    parser p;
    memset(&p, 0, sizeof(p));
    p.root = &p;
    memset(d, 0, sizeof(*d));
    d->ctx.net = abel_net_new();
    d->ctx.arena = abel_arena_new();
    d->ctx.diag = diag;
    p.d = d;
    p.c = &d->ctx;
    p.diag = diag;
    p.cond = 1;
    if (!d->ctx.net || !d->ctx.arena) return 1;
    d->ctx.carry_node = carry_node;
    d->ctx.carry_self = &p;
    p.lx = abel_lex_open(path, diag->out);
    if (!p.lx) {
        diag->errors++;
        return 1;
    }
    abel_lex_set_constants(p.lx, directive_constant, &p);
    abel_lex_set_widths(p.lx, directive_width);
    next(&p);
    int found = 0;
    while (p.tok.type != AT_EOF) {
        if (!found && is_kw(&p.tok, AK_TITLE)) {
            /* a title before the module */
            declaration(&p);
            continue;
        }
        if (!is_kw(&p.tok, AK_MODULE)) {
            if (!found) error_at(&p, "module expected");
            break;
        }
        if (found || (module && *module && strcmp(peek(&p)->text, module))) {
            /* skip another module */
            next(&p);
            while (p.tok.type != AT_EOF && !is_kw(&p.tok, AK_MODULE)) next(&p);
            continue;
        }
        found = parse_module(&p);
    }
    if (!found && !diag->errors) {
        if (module && *module)
            abel_error(diag, path, 0, "there is no module %s", module);
        else
            abel_error(diag, path, 0, "there is no module");
    }
    d->dcset = abel_lex_dcset(p.lx);
    diag->errors += abel_lex_errors(p.lx);
    d->lexer = p.lx;
    if (!diag->errors) link_blocks(&p);
    d->ctx.carry = 0;
    d->ctx.carry_node = NULL;
    d->ctx.carry_self = NULL;
    free(p.carry_rhs);
    free(p.carry_ref);
    free(p.dflts);
    free(p.syms);
    free(p.hash);
    return diag->errors ? 1 : 0;
}

void abel_design_free(abel_design *d)
{
    free(d->sigs);
    free(d->eqns);
    free(d->fuse_num);
    free(d->fuse_val);
    for (int i = 0; i < d->nvecs; i++) free(d->vecs[i].vals);
    free(d->vecs);
    abel_lex_close(d->lexer);
    for (int i = 0; i < d->nsublexers; i++) abel_lex_close(d->sublexers[i]);
    free(d->sublexers);
    free(d->insts);
    abel_net_free(d->ctx.net);
    abel_arena_free(d->ctx.arena);
    memset(d, 0, sizeof(*d));
}
