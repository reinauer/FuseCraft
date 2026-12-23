/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * xc95_pla.c - read the Berkeley PLA that cupl writes for xc95fit.
 *
 *   #$ DEVICE <device>
 *   #$ PINS <n> <name><+|->:<pin> ...   pins; '-' marks an active-low pin
 *   #$ NODES <n> <name><+|->:<n> ...    buried nodes
 *   #$ PROPERTY xilinx <name> = <value>  fitter options (PROPERTY statement)
 *   .i/.o/.type f/.p/.e
 *   .ilb <names>     the inputs of the rows: a pin's level, the value of
 *                    a node or output, <name>.pin the level at the pad of
 *                    an output pin
 *   .ob <labels>     the outputs: <name>[.<extension>], a '-' after the
 *                    label complements the function
 *   .phase <0|1...>  0: the rows give the complement of that output
 *
 * An output given in XOR form (doc/pla-xor.md) has one label per operand,
 * <label>.X1 ... <label>.X<k>; the function is the XOR of their sums.
 *
 * Extensions: none (combinational), .d, .t, .l (latch data), .c and .cc
 * (clock; .cc asks for a global clock), .cce (clock enable), .ar, .ap,
 * .oe and .coe (output enable; .coe asks for a global one), .le and .cle
 * (latch enable). .j/.k, .s/.r, .sp and .sr are turned into the data of
 * a D register.
 *
 * A buried node with an output enable reads 1 while the enable is off
 * (the XC9500 interconnect ANDs what its drivers put on it, and a driver
 * that is off puts 1); a buried register or latch with an output enable
 * becomes the register (<name>$reg) and the gated node of the name.
 *
 * An active-low pin: an input reads the complement of the pad; the pad of
 * an output shows the complement of the signal, so the node is made to
 * hold the complement (a register's data, reset and set exchanged, its
 * power-up level 1) and the signal is the complement of the node.
 */
#include "xc95_net.h"

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ROWS 4000000L

enum {
    R_COMB, R_D, R_T, R_L, R_J, R_K, R_S, R_R, R_SP, R_SR,
    R_CLK, R_GCLK, R_CE, R_AR, R_AP, R_OE, R_GOE, R_LE, R_GLE, R_ROLES
};

static const struct {
    const char *ext;
    int role;
} ext_roles[] = {
    { "", R_COMB }, { "d", R_D }, { "t", R_T }, { "l", R_L }, { "j", R_J }, { "k", R_K },
    { "s", R_S }, { "r", R_R }, { "sp", R_SP }, { "sr", R_SR }, { "c", R_CLK },
    { "cc", R_GCLK }, { "cce", R_CE }, { "ar", R_AR }, { "ap", R_AP }, { "oe", R_OE },
    { "coe", R_GOE }, { "le", R_LE }, { "cle", R_GLE },
};

static const struct {
    const char *ext, *what;
} unsupported[] = {
    { "dq", "an input register" }, { "lq", "an input latch" }, { "iod", "an input register" },
    { "iocc", "an input register clock" }, { "iocce", "an input register clock enable" },
    { "ioar", "an input register reset" }, { "ioap", "an input register preset" },
    { "fbk", "a feedback selection" }, { "export", "a product term export" },
    { "d1", "a dual register" }, { "d2", "a dual register" }, { "dx1", "a dual register" },
    { "dx2", "a dual register" }, { "fi", "a fast input" }, { "gnd", "a programmable ground" },
    { "apmux", "a preset selection" }, { "armux", "a reset selection" },
};

typedef struct {
    char *name;
    int out[R_ROLES];       /* output index of each role, -1 */
    int sig, node;
} Macro;

typedef struct {
    char *name;
    int active_low, pin, is_pin;
} Decl;

typedef struct {
    FILE *fp;
    const char *file;
    int line;
    char *buf;
    size_t size;
} Reader;

static int fail(Reader *r, const char *format, const char *arg)
{
    fprintf(stderr, "xc95fit: %s:%d: ", r->file, r->line);
    fprintf(stderr, format, arg);
    fputc('\n', stderr);
    return 0;
}

static char *read_line(Reader *r)
{
    size_t n = 0;
    for (;;) {
        int c = fgetc(r->fp);
        if (c == EOF && n == 0) return NULL;
        if (n + 2 > r->size) {
            r->size = r->size ? r->size * 2 : 256;
            r->buf = realloc(r->buf, r->size);
            if (!r->buf) {
                fprintf(stderr, "xc95fit: out of memory\n");
                exit(2);
            }
        }
        if (c == '\n' || c == EOF) break;
        if (c != '\r') r->buf[n++] = (char)c;
    }
    r->buf[n] = '\0';
    r->line++;
    return r->buf;
}

static char *dup(const char *s, size_t n)
{
    char *d = malloc(n + 1);
    if (!d) {
        fprintf(stderr, "xc95fit: out of memory\n");
        exit(2);
    }
    memcpy(d, s, n);
    d[n] = '\0';
    return d;
}

typedef struct {
    char **v;
    int n, cap;
} Words;

static void add_word(Words *w, const char *s, size_t n)
{
    if (w->n == w->cap) {
        w->cap = w->cap ? w->cap * 2 : 32;
        w->v = realloc(w->v, (size_t)w->cap * sizeof(char *));
        if (!w->v) {
            fprintf(stderr, "xc95fit: out of memory\n");
            exit(2);
        }
    }
    w->v[w->n++] = dup(s, n);
}

/* "#$ PROPERTY xilinx name = value;" and "{ a = b; c = d }": the options
 * of class xilinx (or net->prop_class); the other classes are for other
 * fitters */
static void property(XNet *net, const Words *w)
{
    const char *cls = w->v[1], *want = net->prop_class ? net->prop_class : "xilinx";
    if (strlen(cls) != strlen(want)) return;
    for (size_t i = 0; want[i]; i++)
        if (tolower((unsigned char)cls[i]) != want[i]) return;
    size_t n = 1;
    for (int i = 2; i < w->n; i++) n += strlen(w->v[i]) + 1;
    char *text = malloc(n), *s = text;
    if (!text) exit(2);
    *s = 0;
    for (int i = 2; i < w->n; i++) {
        strcat(s, w->v[i]);
        strcat(s, " ");
    }
    for (char *p = text; *p; p++)
        if (*p == '{' || *p == '}' || *p == '=') *p = ' ';
    /* a value may be a long list of names */
    char *value = malloc(n);
    if (!value) exit(2);
    for (char *item = strtok(text, ";"); item; item = strtok(NULL, ";")) {
        char name[64];
        int got = sscanf(item, " %63s %[^\n]", name, value);
        if (got < 1) continue;
        if (got < 2) value[0] = 0;
        size_t len = strlen(value);
        while (len && isspace((unsigned char)value[len - 1])) value[--len] = 0;
        xnet_add_prop(net, name, value);
    }
    free(value);
    free(text);
}

static void split(Words *w, const char *s)
{
    while (*s) {
        while (isspace((unsigned char)*s)) s++;
        const char *e = s;
        while (*e && !isspace((unsigned char)*e)) e++;
        if (e > s) add_word(w, s, (size_t)(e - s));
        s = e;
    }
}

static void free_words(Words *w)
{
    for (int i = 0; i < w->n; i++) free(w->v[i]);
    free(w->v);
    memset(w, 0, sizeof(*w));
}

/* "name+:12" */
static int parse_decl(const char *word, Decl *d)
{
    const char *colon = strchr(word, ':');
    size_t n = colon ? (size_t)(colon - word) : strlen(word);
    d->active_low = 0;
    if (n && (word[n - 1] == '+' || word[n - 1] == '-')) {
        d->active_low = word[n - 1] == '-';
        n--;
    }
    if (!n) return 0;
    d->name = dup(word, n);
    d->pin = colon ? atoi(colon + 1) : 0;
    return 1;
}

static Decl *find_decl(Decl *d, int n, const char *name)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(d[i].name, name)) return &d[i];
    return NULL;
}

static Macro *find_macro(Macro *m, int n, const char *name)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(m[i].name, name)) return &m[i];
    return NULL;
}

int xc95_read_pla(FILE *fp, const char *file, XNet *net)
{
    Reader r = { fp, file, 0, NULL, 0 };
    Words ilb = { 0 }, ob = { 0 };
    Words *current = NULL;
    Decl *decl = NULL;
    int n_decl = 0, cap_decl = 0;
    char *phase = NULL;
    int ni = -1, no = -1, ok = 0;
    long rows = 0;
    char **row_in = NULL, **row_out = NULL;
    int *col_order = NULL;
    long cap_rows = 0;
    Macro *macro = NULL;
    int n_macro = 0;
    int *in_sig = NULL, *in_inv = NULL, *out_neg = NULL;
    int *xor_lead = NULL, *xor_num = NULL;
    XBdd *out_f = NULL;
    char *line;

    net->source = dup(file, strlen(file));
    while ((line = read_line(&r)) != NULL) {
        char *s = line;
        while (isspace((unsigned char)*s)) s++;
        if (s[0] == '#' && s[1] == '$') {
            Words w = { 0 };
            current = NULL;
            split(&w, s + 2);
            if (w.n >= 3 && !strcmp(w.v[0], "PROPERTY")) {
                property(net, &w);
            } else if (w.n >= 2 && !strcmp(w.v[0], "DEVICE")) {
                snprintf(net->device, sizeof(net->device), "%s", w.v[1]);
            } else if (w.n >= 1 && (!strcmp(w.v[0], "PINS") || !strcmp(w.v[0], "NODES"))) {
                for (int i = 2; i < w.n; i++) {
                    if (n_decl == cap_decl) {
                        cap_decl = cap_decl ? cap_decl * 2 : 64;
                        decl = realloc(decl, (size_t)cap_decl * sizeof(Decl));
                        if (!decl) exit(2);
                    }
                    if (!parse_decl(w.v[i], &decl[n_decl])) {
                        fail(&r, "bad declaration '%s'", w.v[i]);
                        free_words(&w);
                        goto done;
                    }
                    decl[n_decl].is_pin = !strcmp(w.v[0], "PINS");
                    n_decl++;
                }
            }
            free_words(&w);
            continue;
        }
        if (*s == '#' || !*s) {
            if (*s == '#') current = NULL;
            continue;
        }
        if (*s == '.') {
            Words w = { 0 };
            split(&w, s);
            current = NULL;
            if (!strcmp(w.v[0], ".i") && w.n == 2) ni = atoi(w.v[1]);
            else if (!strcmp(w.v[0], ".o") && w.n == 2) no = atoi(w.v[1]);
            else if (!strcmp(w.v[0], ".type")) {
                if (w.n != 2 || strcmp(w.v[1], "f")) {
                    free_words(&w);
                    fail(&r, "PLA type '%s' is not supported (only f)", s + 5);
                    goto done;
                }
            } else if (!strcmp(w.v[0], ".ilb")) {
                current = &ilb;
                for (int i = 1; i < w.n; i++) add_word(&ilb, w.v[i], strlen(w.v[i]));
            } else if (!strcmp(w.v[0], ".ob")) {
                current = &ob;
                for (int i = 1; i < w.n; i++) add_word(&ob, w.v[i], strlen(w.v[i]));
            } else if (!strcmp(w.v[0], ".phase")) {
                free(phase);
                phase = dup(w.n > 1 ? w.v[1] : "", w.n > 1 ? strlen(w.v[1]) : 0);
            } else if (!strcmp(w.v[0], ".e") || !strcmp(w.v[0], ".end")) {
                free_words(&w);
                break;
            }
            free_words(&w);
            continue;
        }
        if (current) {
            split(current, s);
            continue;
        }
        /* a row */
        if (ni < 0 || no < 0) {
            fail(&r, "a row before .i and .o%s", "");
            goto done;
        }
        {
            const char *p = s;
            size_t a = 0, b = 0;
            char *ins = malloc((size_t)ni + 1), *outs = malloc((size_t)no + 1);
            if (!ins || !outs) exit(2);
            for (; *p && a < (size_t)ni; p++)
                if (!isspace((unsigned char)*p)) ins[a++] = *p;
            for (; *p && b < (size_t)no; p++)
                if (!isspace((unsigned char)*p)) outs[b++] = *p;
            while (*p && isspace((unsigned char)*p)) p++;
            if (a != (size_t)ni || b != (size_t)no || *p) {
                free(ins);
                free(outs);
                fail(&r, "a row does not match .i and .o%s", "");
                goto done;
            }
            ins[a] = outs[b] = '\0';
            if (rows == MAX_ROWS) {
                free(ins);
                free(outs);
                fail(&r, "more than %s rows", "4000000");
                goto done;
            }
            if (rows == cap_rows) {
                cap_rows = cap_rows ? cap_rows * 2 : 256;
                row_in = realloc(row_in, (size_t)cap_rows * sizeof(char *));
                row_out = realloc(row_out, (size_t)cap_rows * sizeof(char *));
                if (!row_in || !row_out) exit(2);
            }
            row_in[rows] = ins;
            row_out[rows] = outs;
            rows++;
        }
    }
    if (ni < 0 || no < 0 || ilb.n != ni || ob.n != no) {
        fail(&r, "the .i, .o, .ilb and .ob lines do not agree%s", "");
        goto done;
    }
    if (phase && (int)strlen(phase) != no) {
        fail(&r, ".phase does not have one entry per output%s", "");
        goto done;
    }

    /* outputs by name and role */
    macro = calloc((size_t)no + 1, sizeof(Macro));
    out_neg = calloc((size_t)no + 1, sizeof(int));
    xor_lead = malloc(((size_t)no + 1) * sizeof(int));
    xor_num = calloc((size_t)no + 1, sizeof(int));
    if (!macro || !out_neg || !xor_lead || !xor_num) exit(2);
    for (int k = 0; k < no; k++) {
        char *label = ob.v[k];
        size_t len = strlen(label);
        xor_lead[k] = k;
        if (len && label[len - 1] == '-') {
            label[--len] = '\0';
            out_neg[k] = 1;
        }
        /* an operand of an XOR form: .X<n> */
        char *xd = strrchr(label, '.');
        if (xd && xd[1] == 'X' && xd[2] >= '1' && xd[2] <= '9' &&
            strspn(xd + 2, "0123456789") == strlen(xd + 2) && strlen(xd + 2) < 7) {
            xor_num[k] = atoi(xd + 2);
            *xd = '\0';
            len = strlen(label);
            int lead = -1;
            for (int j = 0; j < k; j++)
                if (xor_num[j] && xor_lead[j] == j && !strcmp(ob.v[j], label)) lead = j;
            if (lead >= 0) {
                for (int j = 0; j < k; j++)
                    if (xor_lead[j] == lead && xor_num[j] == xor_num[k]) {
                        fprintf(stderr, "xc95fit: %s: %s.X%d is given twice\n", file, label, xor_num[k]);
                        goto done;
                    }
                xor_lead[k] = lead;
                continue;
            }
        }
        char *dot = strrchr(label, '.');
        char base[256], ext[32];
        size_t bl = dot ? (size_t)(dot - label) : len;
        if (bl >= sizeof(base) || (dot && strlen(dot + 1) >= sizeof(ext))) {
            fail(&r, "output name '%s' is too long", label);
            goto done;
        }
        memcpy(base, label, bl);
        base[bl] = '\0';
        snprintf(ext, sizeof(ext), "%s", dot ? dot + 1 : "");
        for (char *e = ext; *e; e++) *e = (char)tolower((unsigned char)*e);
        int role = -1;
        for (size_t i = 0; i < sizeof(ext_roles) / sizeof(ext_roles[0]); i++)
            if (!strcmp(ext, ext_roles[i].ext)) role = ext_roles[i].role;
        if (role < 0) {
            for (size_t i = 0; i < sizeof(unsupported) / sizeof(unsupported[0]); i++)
                if (!strcmp(ext, unsupported[i].ext)) {
                    fprintf(stderr, "xc95fit: %s: %s: %s is not supported by the XC9500XL\n", file,
                            ob.v[k], unsupported[i].what);
                    goto done;
                }
            fprintf(stderr, "xc95fit: %s: %s: unknown extension .%s\n", file, ob.v[k], ext);
            goto done;
        }
        Macro *m = find_macro(macro, n_macro, base);
        if (!m) {
            m = &macro[n_macro++];
            m->name = dup(base, strlen(base));
            for (int i = 0; i < R_ROLES; i++) m->out[i] = -1;
            m->sig = m->node = -1;
        }
        if (m->out[role] >= 0) {
            fprintf(stderr, "xc95fit: %s: %s is given twice\n", file, ob.v[k]);
            goto done;
        }
        m->out[role] = k;
    }

    /* signals: the inputs of the rows first. The variables of the
     * functions follow the order in which the inputs first appear in the
     * rows, narrow rows first, which keeps the inputs of a term next to each other (a sum of
     * a0&b0, a1&b1, ... stays small that way, with all a before all b it
     * grows exponentially); inputs no row uses come last. */
    in_sig = calloc((size_t)ni + 1, sizeof(int));
    in_inv = calloc((size_t)ni + 1, sizeof(int));
    col_order = malloc((size_t)ni * sizeof(int) + 1);
    char *placed = calloc((size_t)ni + 1, 1);
    if (!in_sig || !in_inv || !col_order || !placed) exit(2);
    int n_order = 0;
    /* the rows with few inputs first: a wide row (an AND of all inputs)
     * says nothing about which inputs belong together */
    for (int width = 1; width <= ni && n_order < ni; width++) {
        long next = LONG_MAX;   /* the next width with rows */
        for (long row = 0; row < rows && n_order < ni; row++) {
            int care = 0;
            for (int i = 0; i < ni; i++) care += row_in[row][i] == '0' || row_in[row][i] == '1';
            if (care > width && care < next) next = care;
            if (care != width) continue;
            for (int i = 0; i < ni; i++)
                if (!placed[i] && (row_in[row][i] == '0' || row_in[row][i] == '1')) {
                    placed[i] = 1;
                    col_order[n_order++] = i;
                }
        }
        if (next == LONG_MAX) break;
        width = (int)next - 1;
    }
    for (int i = 0; i < ni; i++)
        if (!placed[i]) col_order[n_order++] = i;
    free(placed);
    for (int o = 0; o < ni; o++) {
        int i = col_order[o];
        char *name = ilb.v[i];
        size_t len = strlen(name);
        int pad_read = len > 4 && !strcmp(name + len - 4, ".pin");
        char base[256];
        snprintf(base, sizeof(base), "%.*s", (int)(pad_read ? len - 4 : len), name);
        Macro *m = find_macro(macro, n_macro, base);
        Decl *d = find_decl(decl, n_decl, base);
        if (pad_read) {
            if (!m || !d || !d->is_pin) {
                fprintf(stderr, "xc95fit: %s: %s: the pad of a pin without logic\n", file, name);
                goto done;
            }
            in_sig[i] = xnet_add_sig(net, name, XS_PAD_READ);
            net->sig[in_sig[i]].pin = d->pin;
            in_inv[i] = 0;
        } else if (m) {
            if (m->sig < 0) m->sig = xnet_add_sig(net, base, XS_NODE);
            in_sig[i] = m->sig;
            in_inv[i] = d && d->is_pin && d->active_low;
        } else {
            int s = xnet_find_sig(net, base);
            if (s < 0) {
                s = xnet_add_sig(net, base, XS_PAD_IN);
                if (d) net->sig[s].pin = d->pin;
            }
            in_sig[i] = s;
            in_inv[i] = d && d->active_low;
        }
    }
    free(col_order);
    col_order = NULL;
    for (int i = 0; i < n_macro; i++)
        if (macro[i].sig < 0) macro[i].sig = xnet_add_sig(net, macro[i].name, XS_NODE);
    /* the pins whose logic cancels out or that nothing reads */
    for (int i = 0; net->keep_inputs && i < n_decl; i++) {
        const Decl *d = &decl[i];
        if (!d->is_pin || d->pin <= 0 || find_macro(macro, n_macro, d->name) || xnet_find_sig(net, d->name) >= 0)
            continue;
        int s = xnet_add_sig(net, d->name, XS_PAD_IN);
        net->sig[s].pin = d->pin;
    }

    /* the functions of the outputs */
    out_f = malloc((size_t)(no + 1) * sizeof(XBdd));
    if (!out_f) exit(2);
    for (int k = 0; k < no; k++) out_f[k] = XBDD_FALSE;
    int too_large = 0;
    for (long row = 0; row < rows && !too_large; row++) {
        XBdd cube = XBDD_TRUE;
        for (int i = ni - 1; i >= 0 && cube >= 0; i--) {
            char c = row_in[row][i];
            if (c == '0' || c == '1')
                cube = xbdd_and(xbdd_lit(in_sig[i], (c == '0') ^ in_inv[i]), cube);
            else if (c != '-' && c != '2' && c != '~') {
                r.line = 0;
                fprintf(stderr, "xc95fit: %s: bad input value '%c' in a row\n", file, c);
                goto done;
            }
        }
        for (int k = 0; k < no; k++)
            if (row_out[row][k] == '1' || row_out[row][k] == '4') {
                out_f[k] = xbdd_or(out_f[k], cube);
                too_large |= out_f[k] < 0;
            }
    }
    /* complemented outputs */
    for (int k = 0; k < no && !too_large; k++) {
        if (out_neg[k] ^ (phase && phase[k] == '0')) out_f[k] = xbdd_not(out_f[k]);
        too_large |= out_f[k] < 0;
    }
    /* the operands of an XOR form: numbered 1 to k, XORed into the first */
    for (int k = 0; k < no && !too_large; k++) {
        if (!xor_num[k] || xor_lead[k] != k) continue;
        int count = 0;
        for (int j = k; j < no; j++) count += xor_lead[j] == k;
        for (int n = 1; n <= count; n++) {
            int found = 0;
            for (int j = k; j < no; j++) found += xor_lead[j] == k && xor_num[j] == n;
            if (found != 1) {
                fprintf(stderr, "xc95fit: %s: %s: the XOR operands are not numbered 1 to %d\n", file,
                        ob.v[k], count);
                goto done;
            }
        }
        for (int j = k + 1; j < no && !too_large; j++)
            if (xor_lead[j] == k) {
                out_f[k] = xbdd_xor(out_f[k], out_f[j]);
                too_large |= out_f[k] < 0;
            }
    }
    if (too_large) {
        fprintf(stderr, "xc95fit: %s: the functions are too large\n", file);
        goto done;
    }

    /* nodes */
    for (int i = 0; i < n_macro; i++) {
        Macro *m = &macro[i];
        int *o = m->out;
        Decl *d = find_decl(decl, n_decl, m->name);
        int kind = o[R_D] >= 0 || o[R_J] >= 0 || o[R_K] >= 0 || o[R_S] >= 0 || o[R_R] >= 0 ? XN_DFF
                 : o[R_T] >= 0 ? XN_TFF : o[R_L] >= 0 ? XN_LATCH : XN_COMB;
        int storages = (o[R_COMB] >= 0) + (o[R_D] >= 0) + (o[R_T] >= 0) + (o[R_L] >= 0) +
                       (o[R_J] >= 0 || o[R_K] >= 0) + (o[R_S] >= 0 || o[R_R] >= 0);
        if (storages != 1) {
            fprintf(stderr, "xc95fit: %s: %s: %s\n", file, m->name,
                    storages ? "more than one kind of logic" : "controls without logic");
            goto done;
        }
        int clocked = kind == XN_DFF || kind == XN_TFF;
        if (clocked && o[R_CLK] < 0 && o[R_GCLK] < 0) {
            fprintf(stderr, "xc95fit: %s: %s: a register without a clock\n", file, m->name);
            goto done;
        }
        if ((o[R_CLK] >= 0 && o[R_GCLK] >= 0) || (o[R_OE] >= 0 && o[R_GOE] >= 0) ||
            (o[R_LE] >= 0 && o[R_GLE] >= 0)) {
            fprintf(stderr, "xc95fit: %s: %s: a control is given twice\n", file, m->name);
            goto done;
        }
        if ((!clocked && (o[R_CLK] >= 0 || o[R_GCLK] >= 0 || o[R_CE] >= 0 || o[R_SP] >= 0 ||
                          o[R_SR] >= 0)) ||
            (kind != XN_LATCH && (o[R_LE] >= 0 || o[R_GLE] >= 0)) ||
            (kind == XN_COMB && (o[R_AR] >= 0 || o[R_AP] >= 0)) ||
            (kind == XN_LATCH && o[R_LE] < 0 && o[R_GLE] < 0)) {
            fprintf(stderr, "xc95fit: %s: %s: controls that do not fit its kind of logic\n", file,
                    m->name);
            goto done;
        }
        /* a buried register or latch with an output enable: the node of
         * the name gates a register of its own */
        int is_pin = d && d->is_pin;
        int gated_reg = !is_pin && kind != XN_COMB && (o[R_OE] >= 0 || o[R_GOE] >= 0);
        int reg_sig = m->sig;
        if (gated_reg) {
            char name[300];
            snprintf(name, sizeof(name), "%s$reg", m->name);
            reg_sig = xnet_add_sig(net, name, XS_NODE);
        }
        int node = xnet_add_node(net, reg_sig, kind);
        XNode *n = &net->node[node];
        int active_low = d && d->is_pin && d->active_low;
        XBdd q = xbdd_lit(reg_sig, active_low);  /* the design's signal */
#define F(role) (o[role] >= 0 ? out_f[o[role]] : XBDD_NONE)
        XBdd f = kind == XN_COMB ? F(R_COMB) : kind == XN_TFF ? F(R_T) : kind == XN_LATCH ? F(R_L)
                                                                     : F(R_D);
        if (o[R_J] >= 0 || o[R_K] >= 0) {
            XBdd j = o[R_J] >= 0 ? out_f[o[R_J]] : XBDD_FALSE;
            XBdd k = o[R_K] >= 0 ? out_f[o[R_K]] : XBDD_FALSE;
            f = xbdd_ite(q, xbdd_not(k), j);
        } else if (o[R_S] >= 0 || o[R_R] >= 0) {
            XBdd s = o[R_S] >= 0 ? out_f[o[R_S]] : XBDD_FALSE;
            XBdd rr = o[R_R] >= 0 ? out_f[o[R_R]] : XBDD_FALSE;
            f = xbdd_or(s, xbdd_and(q, xbdd_not(rr)));
        }
        if (o[R_SP] >= 0 || o[R_SR] >= 0) {
            if (kind == XN_TFF) f = xbdd_xor(f, q), n->kind = kind = XN_DFF;
            if (o[R_SP] >= 0) f = xbdd_or(f, out_f[o[R_SP]]);
            if (o[R_SR] >= 0) f = xbdd_and(f, xbdd_not(out_f[o[R_SR]]));
        }
        n->f = f;
        n->ctl[XC_CLK] = o[R_CLK] >= 0 ? F(R_CLK) : F(R_GCLK);
        n->global_req[XC_CLK] = o[R_GCLK] >= 0;
        n->ctl[XC_CE] = F(R_CE);
        n->ctl[XC_AR] = F(R_AR);
        n->ctl[XC_AP] = F(R_AP);
        n->ctl[XC_OE] = o[R_OE] >= 0 ? F(R_OE) : F(R_GOE);
        n->global_req[XC_OE] = o[R_GOE] >= 0;
        n->ctl[XC_LE] = o[R_LE] >= 0 ? F(R_LE) : F(R_GLE);
        n->global_req[XC_LE] = o[R_GLE] >= 0;
#undef F
        n->pad = is_pin;
        net->sig[m->sig].pin = n->pad ? d->pin : 0;
        if (net->number_nodes && !is_pin && d && d->pin > 0) {
            net->sig[m->sig].number = d->pin;
            n->keep = 1;
        }
        if (n->ctl[XC_OE] != XBDD_NONE && !n->pad) {
            /* a buried node with an output enable: while it is off, the
             * node's value is 1 (the interconnect without it) */
            XBdd oe = n->ctl[XC_OE];
            n->ctl[XC_OE] = XBDD_NONE;
            n->global_req[XC_OE] = 0;
            if (gated_reg) {
                int g = xnet_add_node(net, m->sig, XN_COMB);
                n = &net->node[node];
                net->node[g].f = xbdd_var(reg_sig);
                n = &net->node[g];
            }
            if (oe != XBDD_TRUE) {
                n->ctl[XC_OE] = oe;
                n->gated = 1;
            }
            n = &net->node[node];
        }
        if (active_low) {
            /* the node holds the level of the pad */
            n->out_inv = 1;
            if (kind != XN_TFF) n->f = xbdd_not(n->f);
            if (kind != XN_COMB) {
                XBdd t = n->ctl[XC_AR];
                n->ctl[XC_AR] = n->ctl[XC_AP];
                n->ctl[XC_AP] = t;
                n->init = 1;
            }
        }
    }
    for (int i = 0; i < net->n_node; i++)
        if (net->node[i].f < 0) {
            fprintf(stderr, "xc95fit: %s: the functions are too large\n", file);
            goto done;
        }
    ok = 1;
done:
    free(col_order);
    for (long i = 0; i < rows; i++) {
        free(row_in[i]);
        free(row_out[i]);
    }
    free(row_in);
    free(row_out);
    for (int i = 0; i < n_decl; i++) free(decl[i].name);
    free(decl);
    for (int i = 0; i < n_macro; i++) free(macro[i].name);
    free(macro);
    free(in_sig);
    free(in_inv);
    free(out_neg);
    free(xor_lead);
    free(xor_num);
    free(out_f);
    free(phase);
    free_words(&ilb);
    free_words(&ob);
    free(r.buf);
    return ok;
}
