/* SPDX-License-Identifier: BSD-2-Clause
 * abel_output.c - the compiled design as an ABEL-HDL module (<design>.abl,
 * option -za).
 *
 * The module holds the equations as the compiler minimized them, written
 * so that FuseCraft's ABEL-HDL input (abel_emit.c) reads them back as the
 * same design: compiling the .abl gives the fuse map of the .pld.
 *
 *   - every pin and node keeps its CUPL name, number and polarity:
 *     PIN 19 = !y becomes !y pin 19, and y names the same signal in both;
 *   - y = e stays y = e and y.d = e becomes y := e: both give the value of
 *     the signal, which ABEL-HDL takes at the pin, as CUPL does.  Where the
 *     compiler implemented an output from the complement of its equation
 *     the equation is written with !y on the left;
 *   - a registered output declared active low gets 'invert', one declared
 *     active high 'buffer', so that the ABEL-HDL input chooses the
 *     inverter between register and pin as the CUPL compiler did where
 *     the device lets it choose;
 *   - the inputs of other flip-flops and the register controls keep their
 *     dot extensions (.T, .J, .K, .S, .R, .OE, .CLK, .AR, .AP, .SR, .SP,
 *     .CE, .LH), the pin feedback .io becomes .PIN, and a registered
 *     output with an output enable is read through its register (.FB);
 *   - the device statement names the CUPL device the design was compiled
 *     for, which the ABEL-HDL input takes as it is.
 *
 * Designs the ABEL-HDL input cannot take are refused with a warning, and
 * no .abl file is written for them.  An .abl file that this option did not
 * write is never overwritten.
 */
#include "fusemap.h"
#include "abel_input.h"

#include <ctype.h>
#include <stdarg.h>

/* the first line of every module written here; an existing .abl without
 * it is a design of its own and is left alone */
#define ABL_MARK "\" ABEL-HDL equations written by cupl -za"

/* the extensions of an equation's left side */
enum {
    AK_COM,     /* the variable itself */
    AK_REG,     /* .d, .l: the next value, written with := */
    AK_FF,      /* the other inputs of a flip-flop */
    AK_CTL      /* a register or output control */
};

static const struct {
    const char *cupl;
    const char *abel;
    int kind;
} k_lhs_exts[] = {
    { "", "", AK_COM },       { "d", "", AK_REG },        { "l", "", AK_REG },
    { "t", ".T", AK_FF },     { "j", ".J", AK_FF },       { "k", ".K", AK_FF },
    { "s", ".S", AK_FF },     { "r", ".R", AK_FF },       { "le", ".LH", AK_CTL },
    { "oe", ".OE", AK_CTL },  { "ck", ".CLK", AK_CTL },   { "ar", ".AR", AK_CTL },
    { "ap", ".AP", AK_CTL },  { "sr", ".SR", AK_CTL },    { "sp", ".SP", AK_CTL },
    { "ce", ".CE", AK_CTL },
};

/* ABEL-HDL keywords, which a name must not be (in any case) */
static const char *const k_keywords[] = {
    "async_reset", "case", "cycle", "declarations", "device", "else", "enable", "end",
    "endcase", "endwith", "equations", "external", "flag", "functional_block", "fuses",
    "goto", "if", "in", "interface", "istype", "library", "macro", "module", "node",
    "options", "pin", "property", "state", "state_diagram", "state_register", "sync_reset",
    "test_vectors", "then", "title", "trace", "truth_table", "wait", "when", "with",
    "xor_factors",
};

/* one signal: the symbols of a name */
typedef struct {
    const char *name;           /* CUPL name */
    char abel[SYM_NAME_SIZE + 8];
    int pin;                    /* CUPL pin or node number, 0 none */
    int is_node;
    int active_low;             /* PIN n = !name */
    int has_eq;                 /* left side of an equation */
    int registered;             /* .d, .t, .j ... */
    int latched;                /* .l */
    int has_oe;                 /* .oe */
} abl_signal;

/* the module text, kept until the design is known to be writable */
typedef struct {
    char *text;
    size_t len, cap;
    int col;                    /* column of the current line */
    int failed;                 /* out of memory */
} abl_text;

static abl_text s_out;
static abl_signal *s_sigs;
static int s_pin_level_registers; /* the device has no register inverter for ABEL-HDL */
static int s_nsigs;
static int *s_sig_of;           /* symbol -> signal, -1 none */
static char s_refusal[256];     /* why the design cannot be written, "" none */

static void put(const char *fmt, ...) PRINTF_LIKE(1, 2);

static void put(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0 || s_out.failed) {
        return;
    }
    if ((size_t)n >= sizeof(buf)) {
        n = (int)sizeof(buf) - 1;
    }
    if (s_out.len + (size_t)n + 1 > s_out.cap) {
        size_t cap = s_out.cap ? s_out.cap * 2 : 4096;
        while (cap < s_out.len + (size_t)n + 1) {
            cap *= 2;
        }
        char *text = realloc(s_out.text, cap);
        if (text == NULL) {
            s_out.failed = 1;
            return;
        }
        s_out.text = text;
        s_out.cap = cap;
    }
    memcpy(s_out.text + s_out.len, buf, (size_t)n + 1);
    s_out.len += (size_t)n;
    for (int i = 0; i < n; i++) {
        s_out.col = buf[i] == '\n' ? 0 : s_out.col + 1;
    }
}

/* a word of an expression, on a new line if the line would be too long */
static void put_word(const char *word, int indent)
{
    if (s_out.col > indent && s_out.col + (int)strlen(word) > 76) {
        put("\n%*s", indent, "");
    }
    put("%s", word);
}

static void refuse(const char *fmt, ...) PRINTF_LIKE(1, 2);

static void refuse(const char *fmt, ...)
{
    if (s_refusal[0] != '\0') {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_refusal, sizeof(s_refusal), fmt, ap);
    va_end(ap);
}

static int is_keyword(const char *name)
{
    for (size_t i = 0; i < sizeof(k_keywords) / sizeof(k_keywords[0]); i++) {
        const char *k = k_keywords[i];
        size_t j = 0;
        while (k[j] != '\0' && tolower((unsigned char)name[j]) == k[j]) {
            j++;
        }
        if (k[j] == '\0' && name[j] == '\0') {
            return 1;
        }
    }
    return 0;
}

static int find_signal(const char *name)
{
    for (int i = 0; i < s_nsigs; i++) {
        if (strcmp(s_sigs[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int abel_name_taken(const char *name, int except)
{
    for (int i = 0; i < s_nsigs; i++) {
        if (i != except && strcmp(s_sigs[i].abel, name) == 0) {
            return 1;
        }
    }
    return 0;
}

/* The ABEL-HDL name of each signal: the CUPL name, with a trailing '_'
 * where it is a keyword of ABEL-HDL */
static void choose_names(void)
{
    for (int i = 0; i < s_nsigs; i++) {
        abl_signal *sg = &s_sigs[i];
        const char *p = sg->name;
        int ok = isalpha((unsigned char)p[0]) || p[0] == '_';
        for (size_t j = 1; ok && p[j] != '\0'; j++) {
            ok = isalnum((unsigned char)p[j]) || p[j] == '_';
        }
        if (!ok || strlen(p) > 31) {
            refuse("the name %s is not an ABEL-HDL identifier", sg->name);
            return;
        }
        snprintf(sg->abel, sizeof(sg->abel), "%s", sg->name);
    }
    for (int i = 0; i < s_nsigs; i++) {
        abl_signal *sg = &s_sigs[i];
        if (!is_keyword(sg->abel)) {
            continue;
        }
        size_t len = strlen(sg->abel);
        do {
            if (len >= 31) {
                refuse("%s is an ABEL-HDL keyword", sg->name);
                return;
            }
            sg->abel[len++] = '_';
            sg->abel[len] = '\0';
        } while (abel_name_taken(sg->abel, i) || find_signal(sg->abel) >= 0);
    }
}

static int lhs_ext(const char *ext)
{
    for (size_t i = 0; i < sizeof(k_lhs_exts) / sizeof(k_lhs_exts[0]); i++) {
        if (strcmp(ext, k_lhs_exts[i].cupl) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/* The symbol is a pin, node or one of their extensions */
static int is_signal_symbol(int i)
{
    unsigned type = g.syms[i].type & 0x0f;
    return g.syms[i].name[0] != '\0' &&
           (type == 2 || type == 5 || type == 8 || type == 9 || type == 10);
}

/* The equation of symbol i is written; generated ones (the defaults of
 * unused macrocell functions) are not. */
static int writes_equation(int i)
{
    unsigned type = g.syms[i].type & 0x0f;
    return g.syms[i].eq != NULL && type != 8 && is_signal_symbol(i);
}

/* Is the equation of symbol i the complement of the signal's function?
 * The node record of an output says whether the macrocell inverts its sum
 * term on the way to the pin (kinds 6 and 1) or not (7 and 2); where the
 * device has no such records (the fitted devices) the minimizer marks the
 * polarity it chose in the list's flags, active low for a sum term that
 * gives the pin directly.  Controls are complemented where so marked. */
static int complemented(int i)
{
    const symbol_t *s = &g.syms[i];
    int x = lhs_ext(SYM_EXT(s));
    int al = (s->eq->flags & EQ_ACTIVE_LOW) != 0;
    int inv = (s->flags & SYMF_INVERTED) != 0;
    if (x >= 0 && k_lhs_exts[x].kind == AK_CTL) {
        return al;
    }
    unsigned kind = s->node_index >= 0 ? node8(s->node_index, NODE_KIND) : 0;
    if (kind == 6 || kind == 1) {
        return !inv;
    }
    if (kind == 7 || kind == 2) {
        return inv;
    }
    return inv ^ !al;
}

/* the CUPL node number as ABEL-HDL numbers it (ATV750, ATV2500) */
static int abel_number(const abl_signal *sg)
{
    if (!sg->is_node || sg->pin == 0) {
        return sg->pin;
    }
    return abel_node_number(g.device_name, sg->pin);
}

/* Collect the signals: the pins and nodes, and what is assigned to them */
static void collect_signals(void)
{
    unsigned npins = attr8(ATTR_NPINS);
    s_nsigs = 0;
    s_sigs = alloc_zeroed((size_t)g.nsyms + 1, sizeof(abl_signal), "ABEL-HDL output");
    s_sig_of = alloc_zeroed((size_t)g.nsyms + 1, sizeof(int), "ABEL-HDL output");
    for (int i = 0; i < g.nsyms; i++) {
        s_sig_of[i] = -1;
    }
    for (int i = 0; i < g.nsyms; i++) {
        symbol_t *s = &g.syms[i];
        unsigned type = s->type & 0x0f;
        if (!is_signal_symbol(i) || (type == 8 && find_signal(s->name) < 0)) {
            /* a generated default that belongs to no signal of the design */
            continue;
        }
        int k = find_signal(s->name);
        if (k < 0) {
            k = s_nsigs++;
            s_sigs[k].name = s->name;
            s_sigs[k].active_low = (s->flags & SYMF_INVERTED) != 0;
        }
        s_sig_of[i] = k;
        abl_signal *sg = &s_sigs[k];
        if (type == 2 || type == 9) {
            sg->active_low = (s->flags & SYMF_INVERTED) != 0;
        }
        if (type == 9 || type == 10) {
            sg->is_node = 1;
        }
        /* unnumbered pins and nodes (placed by a fitter) have the high
         * bits set */
        unsigned pin = s->pin;
        if (pin != 0 && (pin & 0xf000) == 0 && sg->pin == 0) {
            sg->pin = (int)pin;
        }
        if (!writes_equation(i)) {
            continue;
        }
        const char *ext = SYM_EXT(s);
        int x = lhs_ext(ext);
        if (x < 0) {
            refuse("%s.%s: ABEL-HDL has no equivalent of the extension .%s", s->name, ext, ext);
            continue;
        }
        sg->has_eq = 1;
        if (k_lhs_exts[x].kind == AK_REG || k_lhs_exts[x].kind == AK_FF) {
            sg->registered = 1;
            if (strcmp(ext, "l") == 0) {
                sg->latched = 1;
            }
            if (k_lhs_exts[x].kind == AK_FF && complemented(i)) {
                refuse("%s.%s is built from its complement", s->name, ext);
            }
        }
        if (strcmp(ext, "oe") == 0) {
            sg->has_oe = 1;
        }
    }
    for (int k = 0; k < s_nsigs; k++) {
        abl_signal *sg = &s_sigs[k];
        if (sg->pin > (int)npins && npins != 0) {
            sg->is_node = 1;
        }
        /* there a register cannot drive its pin inverted, so an active-low
         * one would power up at the other level */
        if (s_pin_level_registers && sg->registered && sg->active_low && !sg->is_node) {
            refuse("%s: ABEL-HDL input puts no inverter after a register of the %s, so the "
                   "active-low output would power up low, not high", sg->name, g.device_name);
        }
        if (sg->is_node && sg->has_oe) {
            refuse("%s: ABEL-HDL input has no output enable for a buried node", sg->name);
        }
        if (sg->is_node && sg->pin != 0 && abel_number(sg) == 0) {
            refuse("node %d of %s has no ABEL-HDL number", sg->pin, sg->name);
        }
    }
    /* the variables the equations read */
    for (int i = 0; i < g.nsyms; i++) {
        if (!writes_equation(i)) {
            continue;
        }
        const equation_t *eq = g.syms[i].eq;
        for (int t = 0; t < eq->nterms; t++) {
            const uint16_t *care = TERM_CARE(eq, t);
            if (care[0] & TERM_DELETED) {
                continue;
            }
            for (int v = 0; v < eq->nvars && v < g.nsyms; v++) {
                if (!term_bit(care, v)) {
                    continue;
                }
                const symbol_t *r = &g.syms[v];
                unsigned type = r->type & 0x0f;
                const char *ext = SYM_EXT(r);
                if (type == 6 || type == 7) {
                    continue;
                }
                if (s_sig_of[v] < 0 || (ext[0] != '\0' && strcmp(ext, "io") != 0)) {
                    refuse("%s%s%s is read, which ABEL-HDL input does not offer", r->name,
                           ext[0] ? "." : "", ext);
                }
            }
        }
    }
}

/* text of a header string for a comment: no quotes, no line ends */
static void put_comment_text(const char *label, const char *text)
{
    char buf[256];
    size_t n = 0;
    for (const char *p = text; *p != '\0' && n + 1 < sizeof(buf); p++) {
        unsigned char c = (unsigned char)*p;
        buf[n++] = c == '"' ? '\'' : (c < ' ' ? ' ' : (char)c);
    }
    buf[n] = '\0';
    put("\" %-9s %s\n", label, buf);
}

/* The module name: the design file's name as an identifier */
static void module_name(char *out, size_t size)
{
    const char *base = g.args[5] != NULL ? g.args[5] : "design";
    for (const char *p = base; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\' || *p == ':') {
            base = p + 1;
        }
    }
    size_t n = 0;
    if (!isalpha((unsigned char)base[0]) && base[0] != '_') {
        out[n++] = 'm';
        out[n++] = '_';
    }
    for (const char *p = base; *p != '\0' && *p != '.' && n + 1 < size && n < 31; p++) {
        out[n++] = isalnum((unsigned char)*p) ? *p : '_';
    }
    out[n] = '\0';
    if (n == 0) {
        snprintf(out, size, "design");
    } else if (is_keyword(out) && n + 1 < size) {
        out[n++] = '_';
        out[n] = '\0';
    }
}

static void put_header(const char *module)
{
    static const char *const labels[8] = {
        "Name", "Partno", "Revision", "Date", "Designer", "Company", "Assembly", "Location"
    };
    put("module %s\n", module);
    put("%s from the compiled design.\n", ABL_MARK);
    for (int i = 0; i < 8; i++) {
        put_comment_text(labels[i], header_string(i));
    }
    put("\ndeclarations\n");
    put("  device '%s';\n", g.device_name);
}

/* Pins, then nodes, in the order of the symbol table, which is the order
 * the CUPL design declared them */
/* Pins, then nodes, each by number; those without a number last */
static int declared_before(const abl_signal *a, const abl_signal *b)
{
    if (a->is_node != b->is_node) {
        return a->is_node < b->is_node;
    }
    if ((a->pin == 0) != (b->pin == 0)) {
        return a->pin != 0;
    }
    return a->pin < b->pin;
}

static void put_declarations(void)
{
    int last = -1;
    for (int n = 0; n < s_nsigs; n++) {
        /* the next signal in declaration order (stable for equal keys) */
        int k = -1;
        for (int j = 0; j < s_nsigs; j++) {
            if (last >= 0 && !declared_before(&s_sigs[last], &s_sigs[j]) &&
                (declared_before(&s_sigs[j], &s_sigs[last]) || j <= last)) {
                continue;
            }
            if (k < 0 || declared_before(&s_sigs[j], &s_sigs[k])) {
                k = j;
            }
        }
        if (k < 0) {
            break;
        }
        {
            const abl_signal *sg = &s_sigs[k];
            if (last >= 0 && sg->is_node && !s_sigs[last].is_node) {
                put("\n");
            }
            last = k;
            put("  %s%s %s", sg->active_low ? "!" : "", sg->abel, sg->is_node ? "node" : "pin");
            if (sg->pin != 0) {
                put(" %d", abel_number(sg));
            }
            if (sg->registered) {
                put(" istype 'reg,%s'", sg->active_low ? "invert" : "buffer");
            } else if (sg->has_eq && sg->is_node && sg->pin == 0) {
                /* without 'keep', the ABEL-HDL input collapses a node
                 * without a number into its users */
                put(" istype 'com,keep'");
            } else if (sg->has_eq) {
                put(" istype 'com'");
            }
            put(";\n");
        }
    }
}

/* One variable of a product term */
static void put_variable(int v, int positive, int indent)
{
    const symbol_t *s = &g.syms[v];
    unsigned type = s->type & 0x0f;
    char word[SYM_NAME_SIZE + 16];
    if (type == 6) {
        snprintf(word, sizeof(word), "%d", positive ? 0 : 1);
    } else if (type == 7) {
        snprintf(word, sizeof(word), "%d", positive ? 1 : 0);
    } else {
        const abl_signal *sg = &s_sigs[s_sig_of[v]];
        const char *ext = "";
        if (strcmp(SYM_EXT(s), "io") == 0) {
            ext = ".PIN";
        } else if (sg->registered && sg->has_oe) {
            /* without an extension, the ABEL-HDL input reads such an
             * output at its pin where the device can */
            ext = ".FB";
        }
        snprintf(word, sizeof(word), "%s%s%s", positive ? "" : "!", sg->abel, ext);
    }
    put_word(word, indent);
}

/* A sum of products; the two halves of a split array are XORed */
static void put_sum(const equation_t *eq, int indent)
{
    int split = 0;
    for (int t = 0; t < eq->nterms; t++) {
        const uint16_t *care = TERM_CARE(eq, t);
        if (!(care[0] & TERM_DELETED) && (care[0] & TERM_SPLIT)) {
            split = 1;
        }
    }
    if (split) {
        put_word("(", indent);
    }
    int first_term = 1;
    for (int t = 0; t < eq->nterms; t++) {
        const uint16_t *care = TERM_CARE(eq, t);
        if (care[0] & TERM_DELETED) {
            continue;
        }
        if (!first_term) {
            put(" ");
            put_word("# ", indent);
        }
        first_term = 0;
        int first_var = 1;
        for (int v = 0; v < eq->nvars && v < g.nsyms; v++) {
            if (!term_bit(care, v)) {
                continue;
            }
            if (!first_var) {
                put(" ");
                put_word("& ", indent);
            }
            first_var = 0;
            put_variable(v, term_bit(TERM_VAL(eq, t), v), indent);
        }
        if (first_var) {
            put_word("1", indent);
        }
        if (care[0] & TERM_SPLIT) {
            put(") ");
            put_word("$ (", indent);
            first_term = 1;
        }
    }
    if (first_term) {
        put_word("0", indent);
    }
    if (split) {
        put(")");
    }
}

static void put_equation(int i)
{
    const symbol_t *s = &g.syms[i];
    const abl_signal *sg = &s_sigs[s_sig_of[i]];
    int x = lhs_ext(SYM_EXT(s));
    char lhs[SYM_NAME_SIZE + 24];
    snprintf(lhs, sizeof(lhs), "  %s%s%s %s ", complemented(i) ? "!" : "", sg->abel,
             k_lhs_exts[x].abel, k_lhs_exts[x].kind == AK_REG ? ":=" : "=");
    put("%s", lhs);
    put_sum(s->eq, (int)strlen(lhs));
    put(";\n");
}

/* The equations of each signal: its value first, then its controls */
static void put_equations(void)
{
    put("\nequations\n");
    for (int k = 0; k < s_nsigs; k++) {
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < g.nsyms; i++) {
                if (s_sig_of[i] != k || !writes_equation(i)) {
                    continue;
                }
                int x = lhs_ext(SYM_EXT(&g.syms[i]));
                if ((k_lhs_exts[x].kind == AK_CTL) == pass) {
                    put_equation(i);
                }
            }
        }
    }
}

/* One if the file is missing or was written by this option */
static int may_overwrite(const char *path)
{
    FILE *fp = open_file(path, "rb");
    if (fp == NULL) {
        return 1;
    }
    char head[256];
    size_t n = fread(head, 1, sizeof(head) - 1, fp);
    close_file(fp);
    head[n] = '\0';
    return strstr(head, ABL_MARK) != NULL;
}

/* ABEL-HDL module <design>.abl */
void write_abel(void)
{
    memset(&s_out, 0, sizeof(s_out));
    s_refusal[0] = '\0';
    s_sigs = NULL;
    s_sig_of = NULL;
    s_nsigs = 0;
    char *name = make_path(source_dir(g.args[5]), g.args[5], ".abl");
    if (strcmp(g.device_name, "virtual") == 0) {
        refuse("the virtual device has no ABEL-HDL equivalent");
    } else if (!abel_device_supported(g.args[2] != NULL ? g.args[2] : "", g.device_name,
                                      &s_pin_level_registers)) {
        refuse("ABEL-HDL input does not support the device %s", g.device_name);
    } else if (!may_overwrite(name)) {
        refuse("%s was not written by -za and is left alone", name);
    }
    if (s_refusal[0] == '\0') {
        collect_signals();
        choose_names();
    }
    if (s_refusal[0] == '\0') {
        char module[40];
        module_name(module, sizeof(module));
        put_header(module);
        put_declarations();
        put_equations();
        put("\nend %s\n", module);
    }
    if (s_refusal[0] == '\0' && s_out.failed) {
        refuse("out of memory");
    }
    if (s_refusal[0] != '\0') {
        trace_printf("WARNING: no ABEL-HDL output (%s): %s\n", name, s_refusal);
    } else {
        FILE *fp = open_file(name, "wt");
        if (fp == NULL) {
            fatal_error(ERR_OPEN, name);
        }
        out_puts(s_out.text, fp);
        check_write(fp, name);
        close_file(fp);
    }
    free(s_out.text);
    memset(&s_out, 0, sizeof(s_out));
}
