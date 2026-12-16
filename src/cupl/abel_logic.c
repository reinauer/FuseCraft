/* SPDX-License-Identifier: BSD-2-Clause
 * ABEL-HDL front end: 128-bit numbers, the shared logic network and the
 * operators on numbers, single bits and sets.
 */
#include "platform.h"
#include "abel.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- numbers */

abel_num abel_num_from(uint64_t v) { abel_num r = { v, 0 }; return r; }
int abel_num_is_zero(abel_num a) { return !a.lo && !a.hi; }
int abel_num_bit(abel_num a, int bit)
{
    if (bit < 0 || bit >= 128) return 0;
    return bit < 64 ? (int)((a.lo >> bit) & 1) : (int)((a.hi >> (bit - 64)) & 1);
}
abel_num abel_num_not(abel_num a) { abel_num r = { ~a.lo, ~a.hi }; return r; }
abel_num abel_num_and(abel_num a, abel_num b) { abel_num r = { a.lo & b.lo, a.hi & b.hi }; return r; }
abel_num abel_num_or(abel_num a, abel_num b) { abel_num r = { a.lo | b.lo, a.hi | b.hi }; return r; }
abel_num abel_num_xor(abel_num a, abel_num b) { abel_num r = { a.lo ^ b.lo, a.hi ^ b.hi }; return r; }
abel_num abel_num_add(abel_num a, abel_num b)
{
    abel_num r;
    r.lo = a.lo + b.lo;
    r.hi = a.hi + b.hi + (r.lo < a.lo);
    return r;
}
abel_num abel_num_neg(abel_num a) { return abel_num_add(abel_num_not(a), abel_num_from(1)); }
abel_num abel_num_sub(abel_num a, abel_num b) { return abel_num_add(a, abel_num_neg(b)); }
abel_num abel_num_shl(abel_num a, unsigned n)
{
    abel_num r = { 0, 0 };
    if (n >= 128) return r;
    if (n >= 64) { r.hi = a.lo << (n - 64); return r; }
    if (n == 0) return a;
    r.hi = (a.hi << n) | (a.lo >> (64 - n));
    r.lo = a.lo << n;
    return r;
}
abel_num abel_num_shr(abel_num a, unsigned n)
{
    abel_num r = { 0, 0 };
    if (n >= 128) return r;
    if (n >= 64) { r.lo = a.hi >> (n - 64); return r; }
    if (n == 0) return a;
    r.lo = (a.lo >> n) | (a.hi << (64 - n));
    r.hi = a.hi >> n;
    return r;
}
abel_num abel_num_mul(abel_num a, abel_num b)
{
    abel_num r = { 0, 0 };
    for (int i = 0; i < 128; i++)
        if (abel_num_bit(b, i)) r = abel_num_add(r, abel_num_shl(a, (unsigned)i));
    return r;
}
int abel_num_cmp(abel_num a, abel_num b)
{
    if (a.hi != b.hi) return a.hi < b.hi ? -1 : 1;
    if (a.lo != b.lo) return a.lo < b.lo ? -1 : 1;
    return 0;
}
abel_num abel_num_divmod(abel_num a, abel_num b, abel_num *rem, int *ok)
{
    abel_num q = { 0, 0 }, r = { 0, 0 };
    if (abel_num_is_zero(b)) {
        if (ok) *ok = 0;
        if (rem) *rem = r;
        return q;
    }
    for (int i = 127; i >= 0; i--) {
        r = abel_num_shl(r, 1);
        if (abel_num_bit(a, i)) r.lo |= 1;
        if (abel_num_cmp(r, b) >= 0) {
            r = abel_num_sub(r, b);
            if (i >= 64) q.hi |= (uint64_t)1 << (i - 64);
            else q.lo |= (uint64_t)1 << i;
        }
    }
    if (rem) *rem = r;
    return q;
}
int abel_num_width(abel_num a)
{
    for (int i = 127; i >= 0; i--)
        if (abel_num_bit(a, i)) return i + 1;
    return 0;
}
long abel_num_small(abel_num a)
{
    if (a.hi || a.lo > 0x7fffffffu) return -1;
    return (long)a.lo;
}

/* -------------------------------------------------------------- messages */

static void diag_message(abel_diag *d, const char *kind, const char *file, int line,
                         const char *fmt, va_list ap)
{
    if (file && line > 0) fprintf(d->out, "%s:%d: %s: ", file, line, kind);
    else if (file) fprintf(d->out, "%s: %s: ", file, kind);
    else fprintf(d->out, "ABEL-HDL: %s: ", kind);
    vfprintf(d->out, fmt, ap);
    fputc('\n', d->out);
}

void abel_error(abel_diag *d, const char *file, int line, const char *fmt, ...)
{
    va_list ap;
    d->errors++;
    if (d->errors > 50) return;
    va_start(ap, fmt);
    diag_message(d, "error", file, line, fmt, ap);
    va_end(ap);
    if (d->errors == 50) fprintf(d->out, "too many errors; the rest are not shown\n");
}

void abel_warning(abel_diag *d, const char *file, int line, const char *fmt, ...)
{
    va_list ap;
    d->warnings++;
    va_start(ap, fmt);
    diag_message(d, "warning", file, line, fmt, ap);
    va_end(ap);
}

/* ----------------------------------------------------------------- arena */

/* MSVC's C library has no max_align_t. */
typedef union {
    long double ld;
    long long ll;
    void *p;
    void (*fp)(void);
} abel_align;

struct abel_arena {
    struct abel_chunk {
        struct abel_chunk *next;
        size_t used, size;
        abel_align data[];
    } *chunks;
};

abel_arena *abel_arena_new(void)
{
    return calloc(1, sizeof(abel_arena));
}

void abel_arena_free(abel_arena *a)
{
    if (!a) return;
    while (a->chunks) {
        struct abel_chunk *next = a->chunks->next;
        free(a->chunks);
        a->chunks = next;
    }
    free(a);
}

void *abel_arena_alloc(abel_arena *a, size_t size)
{
    size = (size + sizeof(abel_align) - 1) / sizeof(abel_align) * sizeof(abel_align);
    if (!size) size = sizeof(abel_align);
    struct abel_chunk *c = a->chunks;
    if (!c || c->size - c->used < size) {
        size_t cap = size > 65536 ? size : 65536;
        c = malloc(sizeof(*c) + cap);
        if (!c) {
            fprintf(stderr, "ABEL-HDL: out of memory\n");
            exit(1);
        }
        c->size = cap;
        c->used = 0;
        c->next = a->chunks;
        a->chunks = c;
    }
    void *p = (char *)c->data + c->used;
    c->used += size;
    memset(p, 0, size);
    return p;
}

char *abel_arena_strdup(abel_arena *a, const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = abel_arena_alloc(a, n);
    memcpy(p, s, n);
    return p;
}

/* ---------------------------------------------------------- logic network */

struct abel_net {
    abel_node *nodes;
    int count, cap;
    int *hash;                  /* open addressing, -1 free */
    int hcap;
};

static unsigned node_hash(int op, int a, int b)
{
    unsigned h = (unsigned)op * 0x9e3779b1u;
    h ^= (unsigned)a * 0x85ebca6bu + (h << 6) + (h >> 2);
    h ^= (unsigned)b * 0xc2b2ae35u + (h << 6) + (h >> 2);
    return h;
}

static void net_rehash(abel_net *n, int cap)
{
    free(n->hash);
    n->hcap = cap;
    n->hash = malloc(sizeof(int) * (size_t)cap);
    if (!n->hash) {
        fprintf(stderr, "ABEL-HDL: out of memory\n");
        exit(1);
    }
    for (int i = 0; i < cap; i++) n->hash[i] = -1;
    for (int id = 0; id < n->count; id++) {
        abel_node *x = &n->nodes[id];
        unsigned h = node_hash(x->op, x->a, x->b) & (unsigned)(cap - 1);
        while (n->hash[h] >= 0) h = (h + 1) & (unsigned)(cap - 1);
        n->hash[h] = id;
    }
}

static int net_make(abel_net *n, int op, int a, int b)
{
    if ((n->count + 1) * 2 > n->hcap) net_rehash(n, n->hcap ? n->hcap * 2 : 1024);
    unsigned h = node_hash(op, a, b) & (unsigned)(n->hcap - 1);
    while (n->hash[h] >= 0) {
        abel_node *x = &n->nodes[n->hash[h]];
        if (x->op == op && x->a == a && x->b == b) return n->hash[h];
        h = (h + 1) & (unsigned)(n->hcap - 1);
    }
    if (n->count == n->cap) {
        int cap = n->cap ? n->cap * 2 : 1024;
        abel_node *grown = realloc(n->nodes, sizeof(abel_node) * (size_t)cap);
        if (!grown) {
            fprintf(stderr, "ABEL-HDL: out of memory\n");
            exit(1);
        }
        n->nodes = grown;
        n->cap = cap;
    }
    int id = n->count++;
    n->nodes[id].op = (uint8_t)op;
    n->nodes[id].a = a;
    n->nodes[id].b = b;
    n->hash[h] = id;
    return id;
}

abel_net *abel_net_new(void)
{
    abel_net *n = calloc(1, sizeof(*n));
    if (!n) return NULL;
    net_make(n, AN_ZERO, 0, 0);     /* node 0 */
    net_make(n, AN_ONE, 0, 0);      /* node 1 */
    net_make(n, AN_DC, 0, 0);       /* node 2: .X. */
    /* nodes 3 and on: the other special constants, which test vectors
     * tell apart; in logic they are don't cares like .X. */
    for (int i = 0; i < AS_SV; i++)
        if (i != AS_X) net_make(n, AN_DC, i + 1, 0);
    return n;
}

void abel_net_free(abel_net *n)
{
    if (!n) return;
    free(n->nodes);
    free(n->hash);
    free(n);
}

const abel_node *abel_net_node(const abel_net *n, int id) { return &n->nodes[id]; }
int abel_net_count(const abel_net *n) { return n->count; }
int abel_n_const(abel_net *n, int one) { (void)n; return one ? 1 : 0; }
int abel_n_dc(abel_net *n) { (void)n; return 2; }
int abel_n_special(abel_net *n, int as)
{
    if (as == AS_X || as < 0 || as >= AS_SV) return 2;
    return net_make(n, AN_DC, as + 1, 0);
}
int abel_n_is_dc(const abel_net *n, int a) { return n->nodes[a].op == AN_DC; }
int abel_n_ref(abel_net *n, int sig, int ext) { return net_make(n, AN_REF, sig, ext); }

void abel_net_remap(abel_net *n, const int *map, int count)
{
    for (int id = 0; id < n->count; id++) {
        abel_node *x = &n->nodes[id];
        if (x->op == AN_REF && x->a >= 0 && x->a < count) x->a = map[x->a];
    }
    net_rehash(n, n->hcap);
}

/* a don't care is read as 0 inside logic */
#define LAST_SPECIAL (2 + AS_SV - 1)
static int plain(int a) { return a >= 2 && a <= LAST_SPECIAL ? 0 : a; }

int abel_n_not(abel_net *n, int a)
{
    a = plain(a);
    if (a == 0) return 1;
    if (a == 1) return 0;
    if (n->nodes[a].op == AN_NOT) return n->nodes[a].a;
    return net_make(n, AN_NOT, a, 0);
}

static int complement_of(abel_net *n, int a, int b)
{
    return (n->nodes[a].op == AN_NOT && n->nodes[a].a == b) ||
           (n->nodes[b].op == AN_NOT && n->nodes[b].a == a);
}

int abel_n_and(abel_net *n, int a, int b)
{
    a = plain(a);
    b = plain(b);
    if (a == 0 || b == 0) return 0;
    if (a == 1) return b;
    if (b == 1) return a;
    if (a == b) return a;
    if (complement_of(n, a, b)) return 0;
    if (a > b) { int t = a; a = b; b = t; }
    return net_make(n, AN_AND, a, b);
}

int abel_n_or(abel_net *n, int a, int b)
{
    a = plain(a);
    b = plain(b);
    if (a == 1 || b == 1) return 1;
    if (a == 0) return b;
    if (b == 0) return a;
    if (a == b) return a;
    if (complement_of(n, a, b)) return 1;
    if (a > b) { int t = a; a = b; b = t; }
    return net_make(n, AN_OR, a, b);
}

int abel_n_xor(abel_net *n, int a, int b)
{
    a = plain(a);
    b = plain(b);
    if (a == 0) return b;
    if (b == 0) return a;
    if (a == 1) return abel_n_not(n, b);
    if (b == 1) return abel_n_not(n, a);
    if (a == b) return 0;
    if (complement_of(n, a, b)) return 1;
    /* keep inversions outside: !x $ y = !(x $ y) */
    int inv = 0;
    if (n->nodes[a].op == AN_NOT) { a = n->nodes[a].a; inv ^= 1; }
    if (n->nodes[b].op == AN_NOT) { b = n->nodes[b].a; inv ^= 1; }
    if (a > b) { int t = a; a = b; b = t; }
    int r = net_make(n, AN_XOR, a, b);
    return inv ? abel_n_not(n, r) : r;
}

/* Node numbers order the operands of AND, OR and XOR, so the nodes of a
 * function are made one statement at a time: C leaves the order in which
 * arguments are evaluated open, and compilers differ. */
int abel_n_mux(abel_net *n, int s, int a, int b)
{
    int when = abel_n_and(n, s, a);
    int otherwise = abel_n_and(n, abel_n_not(n, s), b);
    return abel_n_or(n, when, otherwise);
}

/* ------------------------------------------------------------ extensions */

static const char *const k_ext_names[AX_COUNT] = {
    "", "fb", "q", "pin", "com",
    "d", "t", "j", "k", "s", "r", "clk", "oe", "ar", "ap",
    "sr", "sp", "ce", "le", "lh", "aclr", "aset", "clr", "set",
    "pr", "re", "fc", "ld",
};

const char *abel_ext_name(int ext)
{
    return ext >= 0 && ext < AX_COUNT ? k_ext_names[ext] : "?";
}

int abel_ext_lookup(const char *name)
{
    char lower[16];
    size_t i;
    for (i = 0; name[i] && i + 1 < sizeof(lower); i++)
        lower[i] = (char)(name[i] >= 'A' && name[i] <= 'Z' ? name[i] - 'A' + 'a' : name[i]);
    lower[i] = '\0';
    if (name[i]) return -1;
    for (int e = 1; e < AX_COUNT; e++)
        if (!strcmp(lower, k_ext_names[e])) return e;
    /* .C and .CK are the clock in older sources */
    if (!strcmp(lower, "c") || !strcmp(lower, "ck")) return AX_CLK;
    return -1;
}

/* ---------------------------------------------------------------- values */

abel_val abel_v_error(void)
{
    abel_val v;
    memset(&v, 0, sizeof(v));
    v.kind = -1;
    return v;
}

int abel_v_is_error(abel_val v) { return v.kind < 0; }

abel_val abel_v_num(abel_num x)
{
    abel_val v;
    memset(&v, 0, sizeof(v));
    v.kind = AV_NUM;
    v.num = x;
    return v;
}

abel_val abel_v_bit(abel_ctx *c, int node)
{
    abel_val v;
    memset(&v, 0, sizeof(v));
    v.kind = AV_BIT;
    v.n = 1;
    v.bits = abel_arena_alloc(c->arena, sizeof(int));
    v.bits[0] = node;
    return v;
}

abel_val abel_v_set(abel_ctx *c, int n)
{
    abel_val v;
    memset(&v, 0, sizeof(v));
    v.kind = AV_SET;
    v.n = n;
    v.bits = abel_arena_alloc(c->arena, sizeof(int) * (size_t)(n ? n : 1));
    return v;
}

int abel_v_widen(abel_ctx *c, abel_val v, int width, int *out)
{
    switch (v.kind) {
    case AV_NUM:
        for (int i = 0; i < width; i++) out[i] = abel_num_bit(v.num, width - 1 - i);
        return 1;
    case AV_BIT:
        for (int i = 0; i < width; i++) out[i] = v.bits[0];
        return 1;
    case AV_SET:
        if (v.n == width) {
            memcpy(out, v.bits, sizeof(int) * (size_t)width);
            return 1;
        }
        if (v.n == 1) {
            for (int i = 0; i < width; i++) out[i] = v.bits[0];
            return 1;
        }
        abel_error(c->diag, c->file, c->line,
                   "a set of %d elements is used where %d are needed", v.n, width);
        return 0;
    default:
        return 0;
    }
}

int abel_v_to_bit(abel_ctx *c, abel_val v, int *out)
{
    switch (v.kind) {
    case AV_NUM:
        *out = abel_num_bit(v.num, 0);
        return 1;
    case AV_BIT:
        *out = v.bits[0];
        return 1;
    case AV_SET:
        if (v.n == 1) {
            *out = v.bits[0];
            return 1;
        }
        abel_error(c->diag, c->file, c->line,
                   "a set of %d elements is used where a single signal is needed", v.n);
        return 0;
    default:
        return 0;
    }
}

int abel_v_to_cond(abel_ctx *c, abel_val v)
{
    switch (v.kind) {
    case AV_NUM:
        return abel_num_is_zero(v.num) ? 0 : 1;
    case AV_BIT:
        return plain(v.bits[0]);
    case AV_SET: {
        int r = 0;
        for (int i = 0; i < v.n; i++) r = abel_n_or(c->net, r, v.bits[i]);
        return r;
    }
    default:
        return 0;
    }
}

/* a set of the given width filled from another value */
static abel_val widened(abel_ctx *c, abel_val v, int width)
{
    abel_val r = abel_v_set(c, width);
    if (!abel_v_widen(c, v, width, r.bits)) return abel_v_error();
    return r;
}

static int bitwise(abel_ctx *c, int op, int a, int b)
{
    abel_net *n = c->net;
    switch (op) {
    case AO_AND: return abel_n_and(n, a, b);
    case AO_OR: return abel_n_or(n, a, b);
    case AO_XOR: return abel_n_xor(n, a, b);
    default: return abel_n_not(n, abel_n_xor(n, a, b));
    }
}

/* @carry: the carry out of bit i (counted from the least significant
 * end, which is bit 0) of a chain of width bits, as a node of its own
 * after every c->carry bits; constants stay as they are */
static int carry_cut(abel_ctx *c, int carry, int i, int width)
{
    if (c->carry <= 0 || !c->carry_node || i + 1 >= width || (i + 1) % c->carry) return carry;
    if (carry == 0 || carry == 1) return carry;
    return c->carry_node(c->carry_self, carry);
}

/* sum of two equally wide element lists (most significant first) */
static void add_bits(abel_ctx *c, const int *a, const int *b, int carry, int width, int *out)
{
    abel_net *n = c->net;
    for (int i = width - 1; i >= 0; i--) {
        int x = plain(a[i]), y = plain(b[i]);
        int s = abel_n_xor(n, abel_n_xor(n, x, y), carry);
        int generate = abel_n_and(n, x, y);
        int propagate = abel_n_and(n, carry, abel_n_xor(n, x, y));
        carry = abel_n_or(n, generate, propagate);
        carry = carry_cut(c, carry, width - 1 - i, width);
        out[i] = s;
    }
}

/* a < b for equally wide element lists */
static int less_bits(abel_ctx *c, const int *a, const int *b, int width)
{
    abel_net *n = c->net;
    int lt = 0;
    for (int i = width - 1; i >= 0; i--) {
        int x = plain(a[i]), y = plain(b[i]);
        /* from the least significant end: lt = !x & y # (x == y) & lt */
        int below = abel_n_and(n, abel_n_not(n, x), y);
        int equal = abel_n_and(n, abel_n_not(n, abel_n_xor(n, x, y)), lt);
        lt = abel_n_or(n, below, equal);
        lt = carry_cut(c, lt, width - 1 - i, width);
    }
    return lt;
}

static int equal_bits(abel_ctx *c, const int *a, const int *b, int width)
{
    abel_net *n = c->net;
    int eq = 1;
    for (int i = 0; i < width; i++) {
        /* a don't care element matches anything */
        if ((a[i] >= 2 && a[i] <= LAST_SPECIAL) || (b[i] >= 2 && b[i] <= LAST_SPECIAL)) continue;
        eq = abel_n_and(n, eq, abel_n_not(n, abel_n_xor(n, a[i], b[i])));
    }
    return eq;
}

abel_val abel_v_unary(abel_ctx *c, int op, abel_val a)
{
    if (abel_v_is_error(a)) return a;
    if (a.kind == AV_NUM) {
        if (op == AO_NOT) return abel_v_num(abel_num_not(a.num));
        return abel_v_num(abel_num_neg(a.num));
    }
    abel_val r = a.kind == AV_BIT ? abel_v_bit(c, 0) : abel_v_set(c, a.n);
    r.n = a.n;
    if (op == AO_NOT) {
        for (int i = 0; i < a.n; i++) r.bits[i] = abel_n_not(c->net, a.bits[i]);
        return r;
    }
    /* negation: !a + 1 */
    int *inv = abel_arena_alloc(c->arena, sizeof(int) * (size_t)a.n);
    int *zero = abel_arena_alloc(c->arena, sizeof(int) * (size_t)a.n);
    for (int i = 0; i < a.n; i++) inv[i] = abel_n_not(c->net, a.bits[i]);
    add_bits(c, inv, zero, 1, a.n, r.bits);
    return r;
}

static abel_val num_binary(abel_ctx *c, int op, abel_num a, abel_num b)
{
    abel_num r = { 0, 0 }, t = abel_num_from(0), f = abel_num_from(0);
    t = abel_num_not(t);
    int ok = 1;
    switch (op) {
    case AO_AND: r = abel_num_and(a, b); break;
    case AO_OR: r = abel_num_or(a, b); break;
    case AO_XOR: r = abel_num_xor(a, b); break;
    case AO_XNOR: r = abel_num_not(abel_num_xor(a, b)); break;
    case AO_PLUS: r = abel_num_add(a, b); break;
    case AO_MINUS: r = abel_num_sub(a, b); break;
    case AO_MUL: r = abel_num_mul(a, b); break;
    case AO_DIV: r = abel_num_divmod(a, b, NULL, &ok); break;
    case AO_MOD: abel_num_divmod(a, b, &r, &ok); break;
    case AO_SHL: r = abel_num_shl(a, b.hi || b.lo > 128 ? 128u : (unsigned)b.lo); break;
    case AO_SHR: r = abel_num_shr(a, b.hi || b.lo > 128 ? 128u : (unsigned)b.lo); break;
    case AO_EQ: r = abel_num_cmp(a, b) == 0 ? t : f; break;
    case AO_NE: r = abel_num_cmp(a, b) != 0 ? t : f; break;
    case AO_LT: r = abel_num_cmp(a, b) < 0 ? t : f; break;
    case AO_LE: r = abel_num_cmp(a, b) <= 0 ? t : f; break;
    case AO_GT: r = abel_num_cmp(a, b) > 0 ? t : f; break;
    case AO_GE: r = abel_num_cmp(a, b) >= 0 ? t : f; break;
    default: break;
    }
    if (!ok) abel_error(c->diag, c->file, c->line, "division by zero");
    return abel_v_num(r);
}

static int is_relational(int op)
{
    return op == AO_EQ || op == AO_NE || op == AO_LT || op == AO_LE || op == AO_GT || op == AO_GE;
}

abel_val abel_v_binary(abel_ctx *c, int op, abel_val a, abel_val b)
{
    if (abel_v_is_error(a)) return a;
    if (abel_v_is_error(b)) return b;
    if (a.kind == AV_NUM && b.kind == AV_NUM) return num_binary(c, op, a.num, b.num);
    if (op == AO_MUL || op == AO_DIV || op == AO_MOD || op == AO_SHL || op == AO_SHR) {
        abel_error(c->diag, c->file, c->line,
                   "*, /, %%, << and >> apply only to numbers, not to signals or sets");
        return abel_v_error();
    }
    /* the width of the operation: a set gives it; a number next to a
     * single bit is one bit wide (its least significant bit) */
    int width;
    if (a.kind == AV_SET && b.kind == AV_SET) {
        if (a.n != b.n && a.n != 1 && b.n != 1) {
            abel_error(c->diag, c->file, c->line,
                       "the sets have %d and %d elements; they must be equally wide", a.n, b.n);
            return abel_v_error();
        }
        width = a.n > b.n ? a.n : b.n;
    } else if (a.kind == AV_SET) {
        width = a.n;
    } else if (b.kind == AV_SET) {
        width = b.n;
    } else {
        width = 1;
    }
    abel_val x = widened(c, a, width), y = widened(c, b, width);
    if (abel_v_is_error(x) || abel_v_is_error(y)) return abel_v_error();
    if (is_relational(op)) {
        int lt, r;
        switch (op) {
        case AO_EQ: r = equal_bits(c, x.bits, y.bits, width); break;
        case AO_NE: r = abel_n_not(c->net, equal_bits(c, x.bits, y.bits, width)); break;
        case AO_LT: r = less_bits(c, x.bits, y.bits, width); break;
        case AO_GE: r = abel_n_not(c->net, less_bits(c, x.bits, y.bits, width)); break;
        case AO_GT: r = less_bits(c, y.bits, x.bits, width); break;
        default:
            lt = less_bits(c, y.bits, x.bits, width);
            r = abel_n_not(c->net, lt);
            break;
        }
        return abel_v_bit(c, r);
    }
    abel_val r = abel_v_set(c, width);
    if (a.kind != AV_SET && b.kind != AV_SET) {
        r.kind = AV_BIT;
        r.n = 1;
    }
    switch (op) {
    case AO_AND: case AO_OR: case AO_XOR: case AO_XNOR:
        for (int i = 0; i < width; i++) r.bits[i] = bitwise(c, op, x.bits[i], y.bits[i]);
        return r;
    case AO_PLUS:
        add_bits(c, x.bits, y.bits, 0, width, r.bits);
        return r;
    case AO_MINUS: {
        int *inv = abel_arena_alloc(c->arena, sizeof(int) * (size_t)width);
        for (int i = 0; i < width; i++) inv[i] = abel_n_not(c->net, y.bits[i]);
        add_bits(c, x.bits, inv, 1, width, r.bits);
        return r;
    }
    default:
        abel_error(c->diag, c->file, c->line, "this operator does not apply here");
        return abel_v_error();
    }
}
