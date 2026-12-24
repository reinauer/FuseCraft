/* SPDX-License-Identifier: BSD-2-Clause
 * galasm.c - GALasm input.
 *
 * A GALasm source, the format of GALasm and galette, is translated into
 * CUPL source, which the compiler phases then read in place of the .pld
 * file, as they do for PALASM designs.  GALasm sources use the .pld
 * extension as CUPL does; they are told apart by their first line, which
 * names the GAL (GAL16V8, GAL20V8, GAL22V10 or GAL20RA10).
 *
 * The layout: the GAL, the signature line, one name for each pin, the
 * equations and an optional DESCRIPTION.  Equations are sums of products
 * of pin names with / or ! (NOT), * or & (AND) and + or # (OR), and the
 * suffixes .T, .R, .E, .CLK, .ARST and .APRST; the GAL22V10 has the AR
 * and SP equations.  A '/' in the pin list makes the pin active low,
 * as "PIN n = !X" does in CUPL.
 *
 * Pins read as terms keep the meaning GALasm gives them.  On the
 * GAL22V10 the feedback of a registered output is the register itself,
 * in front of the output's polarity: such a term of an active-low output
 * is the complement of the pin, and is written so in the CUPL source.
 */
#include "platform.h"
#include "cupl_phases.h"
#include "locate.h"
#include "strutil.h"
#include "galasm_input.h"

#include <ctype.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#define GA_SOURCE_MAX (4u * 1024u * 1024u)
#define GA_NAME_MAX 32          /* CUPL takes names of up to 31 characters */
#define GA_PINS_MAX 24

enum { FAMILY_V8, FAMILY_V10, FAMILY_RA10 };

typedef struct {
    const char *chip;           /* the first line of the source */
    const char *device;         /* the CUPL device */
    int pins, first_output, last_output, family;
    int simple_no_feedback[2];  /* GAL16V8/20V8: forces the complex mode as a term */
    int complex_no_input[2];    /* GAL16V8/20V8: no term in the complex mode */
    int control[2];             /* registered GAL16V8/20V8 and GAL20RA10: clock or
                                 * preload and output enable, no terms */
} ga_chip_t;

static const ga_chip_t k_chips[] = {
    { "GAL16V8", "g16v8", 20, 12, 19, FAMILY_V8, { 15, 16 }, { 12, 19 }, { 1, 11 } },
    { "GAL20V8", "g20v8", 24, 15, 22, FAMILY_V8, { 18, 19 }, { 15, 22 }, { 1, 13 } },
    { "GAL22V10", "g22v10", 24, 14, 23, FAMILY_V10, { 0, 0 }, { 0, 0 }, { 0, 0 } },
    { "GAL20RA10", "g20ra10", 24, 14, 23, FAMILY_RA10, { 0, 0 }, { 0, 0 }, { 1, 13 } },
};

enum { PIN_SIGNAL, PIN_NC, PIN_GND, PIN_VCC };
enum { OUT_NONE, OUT_PLAIN, OUT_TRISTATE, OUT_REGISTERED };

typedef struct {
    char name[GA_NAME_MAX];     /* as declared, without the negation */
    char cupl[GA_NAME_MAX + 8]; /* the name in the CUPL source */
    int kind;
    int negated;                /* declared active low */
    int line, col;
    int used;                   /* appears as a term */
    int output;                 /* OUT_*: the type of its output equation */
    int output_negated;         /* the negation on the left of that equation */
    int output_eq;              /* the index of that equation, or -1 */
    int control[4];             /* the equation of .E .CLK .ARST .APRST, or -1 */
} ga_pin_t;

/* targets: a pin number, or one of these */
enum { TARGET_AR = 100, TARGET_SP = 101 };
enum { SFX_NONE, SFX_T, SFX_R, SFX_E, SFX_CLK, SFX_ARST, SFX_APRST };
static const char *const k_suffix_names[] = { "", ".T", ".R", ".E", ".CLK", ".ARST", ".APRST" };
static const char *const k_cupl_extensions[] = { "", "", "d", "oe", "ck", "ar", "ap" };

typedef struct {
    int pin;                    /* 0 separates the products of a sum */
    int negated;
    int line, col;
} ga_term_t;

typedef struct {
    int target, suffix, negated, line, col;
    int constant;               /* -1, or 0 for GND and 1 for VCC */
    int first, count;           /* its terms */
} ga_equation_t;

enum { T_END, T_NAME, T_SUFFIX, T_AND, T_OR, T_EQUALS };

typedef struct {
    int type, line, col;
    int negations;              /* the number of / and ! in front of a name */
    char text[GA_NAME_MAX];
} ga_token_t;

typedef struct {
    const char *path;
    FILE *err;
    jmp_buf fail;
    char *text;
    const char *pos, *line_start;
    int line;
    ga_token_t ahead;
    int have_ahead;
    const ga_chip_t *chip;
    int chip_line;
    char signature[9];
    int signature_line;
    ga_pin_t pin[GA_PINS_MAX + 1];
    ga_equation_t *equations;
    int nequations, equations_cap;
    ga_term_t *terms;
    int nterms, terms_cap;
    int description_line;       /* 0 without a DESCRIPTION */
    const char *description;
    int mode;                   /* GAL16V8/20V8: MODE_* */
} ga_t;

enum { MODE_SIMPLE, MODE_COMPLEX, MODE_REGISTERED };
static const char *const k_mode_names[] = { "simple", "complex", "registered" };

/* CUPL keywords that cannot name a signal; such signals are renamed */
static const char *const k_cupl_reserved[] = {
    "APPEND", "ASSEMBLY", "ASSY", "COMPANY", "CONDITION", "DATE", "DECLARE",
    "DEFAULT", "DEMORGAN", "DESIGNER", "DEVICE", "EXIT", "EXTERN", "FIELD",
    "FLD", "FORMAT", "FUNCTION", "GLOBAL", "GROUP", "GRP", "IF", "INIT_TO",
    "LOC", "LOCATION", "MIN", "MSG", "NAME", "NEXT", "NODE", "OUT", "PARTNO",
    "PIN", "PINNODE", "PRESENT", "PROPERTY", "REGISTER_SELECT", "REV",
    "REVISION", "SEQUENCE", "SEQUENCED", "SEQUENCEJK", "SEQUENCERS",
    "SEQUENCET", "TABLE", "TROFF", "TRON"
};

/* ---------------------------------------------------------------------- */

static void diag(ga_t *p, const char *severity, int line, int col, const char *fmt, va_list ap)
{
    if (line > 0 && col > 0) fprintf(p->err, "%s:%d:%d: %s: ", p->path, line, col, severity);
    else if (line > 0) fprintf(p->err, "%s:%d: %s: ", p->path, line, severity);
    else fprintf(p->err, "%s: %s: ", p->path, severity);
    vfprintf(p->err, fmt, ap);
    fputc('\n', p->err);
}

#if defined(__GNUC__)
__attribute__((format(printf, 4, 5), noreturn))
#endif
static void fail_at(ga_t *p, int line, int col, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    diag(p, "error", line, col, fmt, ap);
    va_end(ap);
    longjmp(p->fail, 1);
}

#if defined(__GNUC__)
__attribute__((format(printf, 4, 5)))
#endif
static void warn_at(ga_t *p, int line, int col, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    diag(p, "warning", line, col, fmt, ap);
    va_end(ap);
}

static void *grow(ga_t *p, void *array, int count, int *cap, size_t size)
{
    if (count < *cap) return array;
    int newcap = *cap ? *cap * 2 : 32;
    void *grown = realloc(array, (size_t)newcap * size);
    if (!grown) fail_at(p, 0, 0, "out of memory");
    *cap = newcap;
    return grown;
}

static int name_char(int c)
{
    return c < 128 && (isalnum(c) || c == '_');
}

/* ---------------------------------------------------------------------- */
/* Recognition                                                            */

/* the GAL a line names (its text up to a ';' comment), or NULL */
static const ga_chip_t *chip_of_line(const char *line, size_t length)
{
    const char *end = memchr(line, ';', length);
    if (end) length = (size_t)(end - line);
    while (length && isspace((unsigned char)*line)) { line++; length--; }
    while (length && isspace((unsigned char)line[length - 1])) length--;
    for (size_t i = 0; i < sizeof(k_chips) / sizeof(k_chips[0]); i++)
        if (strlen(k_chips[i].chip) == length && strncasecmp(line, k_chips[i].chip, length) == 0)
            return &k_chips[i];
    return NULL;
}

/* the first line that is not blank or a comment: its start and length */
static const char *first_line(const char *text, size_t size, size_t *length, int *number)
{
    const char *s = text, *end = text + size;
    int line = 1;
    if (size >= 3 && memcmp(s, "\xEF\xBB\xBF", 3) == 0) s += 3;
    while (s < end) {
        const char *eol = s;
        while (eol < end && *eol != '\n' && *eol != '\r') eol++;
        const char *c = s;
        while (c < eol && (*c == ' ' || *c == '\t')) c++;
        if (c < eol && *c != ';') {
            *length = (size_t)(eol - s);
            if (number) *number = line;
            return s;
        }
        if (eol < end && *eol == '\r' && eol + 1 < end && eol[1] == '\n') eol++;
        s = eol + 1;
        line++;
    }
    return NULL;
}

int cupl_is_galasm_text(const char *text, size_t size)
{
    size_t length;
    const char *line = first_line(text, size, &length, NULL);
    return line && chip_of_line(line, length) != NULL;
}

int cupl_is_galasm_source(const char *path)
{
    const char *dot = strrchr(path, '.');
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    if (!dot || (slash && dot < slash) || (backslash && dot < backslash) ||
        strcasecmp(dot, ".pld") != 0)
        return 0;
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    /* comments in front of the GAL are short; 64 KiB is plenty */
    char *buffer = malloc(65536);
    if (!buffer) {
        fclose(fp);
        return 0;
    }
    size_t n = fread(buffer, 1, 65536, fp);
    fclose(fp);
    int result = cupl_is_galasm_text(buffer, n);
    free(buffer);
    return result;
}

/* ---------------------------------------------------------------------- */
/* Scanner                                                                */

static int column(const ga_t *p, const char *at)
{
    return (int)(at - p->line_start) + 1;
}

static void skip_space(ga_t *p)
{
    for (;;) {
        char c = *p->pos;
        if (c == '\n') {
            p->pos++;
            p->line++;
            p->line_start = p->pos;
        } else if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
            p->pos++;
        } else if (c == ';') {
            while (*p->pos && *p->pos != '\n') p->pos++;
        } else {
            return;
        }
    }
}

static void scan(ga_t *p, ga_token_t *t)
{
    skip_space(p);
    memset(t, 0, sizeof(*t));
    t->line = p->line;
    t->col = column(p, p->pos);
    const char *s = p->pos;
    if (!*s) {
        t->type = T_END;
        return;
    }
    if (*s == '/' || *s == '!' || name_char((unsigned char)*s)) {
        while (*s == '/' || *s == '!') {
            t->negations++;
            s++;
        }
        if (!name_char((unsigned char)*s))
            fail_at(p, t->line, t->col, "a negation sign must be followed by a name, "
                    "without a space between them");
        const char *start = s;
        while (name_char((unsigned char)*s)) s++;
        size_t n = (size_t)(s - start);
        if (n >= GA_NAME_MAX)
            fail_at(p, t->line, column(p, start), "the name '%.*s' is longer than %d characters",
                    (int)n, start, GA_NAME_MAX - 1);
        memcpy(t->text, start, n);
        t->type = T_NAME;
        p->pos = s;
        return;
    }
    if (*s == '.') {
        const char *start = ++s;
        while (isalpha((unsigned char)*s)) s++;
        size_t n = (size_t)(s - start);
        if (!n)
            fail_at(p, t->line, t->col, "a suffix (.T, .R, .E, .CLK, .ARST or .APRST) must "
                    "follow '.' without a space");
        if (n >= GA_NAME_MAX) n = GA_NAME_MAX - 1;
        memcpy(t->text, start, n);
        t->type = T_SUFFIX;
        p->pos = s;
        return;
    }
    p->pos = s + 1;
    switch (*s) {
    case '*': case '&': t->type = T_AND; t->text[0] = *s; return;
    case '+': case '#': t->type = T_OR; t->text[0] = *s; return;
    case '=': t->type = T_EQUALS; t->text[0] = '='; return;
    case '(': case ')':
        fail_at(p, t->line, t->col, "GALasm equations have no parentheses; write the "
                "equation as a sum of products");
    default:
        if ((unsigned char)*s < 32 || (unsigned char)*s > 126)
            fail_at(p, t->line, t->col, "unexpected character (code %u)", (unsigned char)*s);
        fail_at(p, t->line, t->col, "unexpected character '%c'", *s);
    }
}

static const ga_token_t *peek(ga_t *p)
{
    if (!p->have_ahead) {
        scan(p, &p->ahead);
        p->have_ahead = 1;
    }
    return &p->ahead;
}

static ga_token_t take(ga_t *p)
{
    peek(p);
    p->have_ahead = 0;
    return p->ahead;
}

static const char *describe(const ga_token_t *t, char *buffer, size_t size)
{
    switch (t->type) {
    case T_END: return "the end of the file";
    case T_NAME:
        snprintf(buffer, size, "'%s%s'", t->negations ? "/" : "", t->text);
        return buffer;
    case T_SUFFIX:
        snprintf(buffer, size, "'.%s'", t->text);
        return buffer;
    default:
        snprintf(buffer, size, "'%s'", t->text);
        return buffer;
    }
}

/* ---------------------------------------------------------------------- */
/* Header and pins                                                        */

static void read_source(ga_t *p)
{
    FILE *fp = fopen(p->path, "rb");
    if (!fp) fail_at(p, 0, 0, "cannot open the design");
    p->text = malloc(GA_SOURCE_MAX + 1);
    if (!p->text) {
        fclose(fp);
        fail_at(p, 0, 0, "out of memory");
    }
    size_t length = fread(p->text, 1, GA_SOURCE_MAX + 1, fp);
    int error = ferror(fp);
    fclose(fp);
    if (error) fail_at(p, 0, 0, "cannot read the design");
    if (length > GA_SOURCE_MAX) fail_at(p, 0, 0, "the design is larger than 4 MiB");
    p->text[length] = '\0';
    int line = 1;
    for (size_t i = 0; i < length; i++) {
        if (p->text[i] == '\0') fail_at(p, line, 0, "the design contains a NUL character");
        if (p->text[i] == '\r' && p->text[i + 1] != '\n') p->text[i] = '\n';  /* CR line ends */
        if (p->text[i] == '\n') line++;
    }
}

static void parse_header(ga_t *p)
{
    size_t length, size = strlen(p->text);
    const char *line = first_line(p->text, size, &length, &p->chip_line);
    p->chip = line ? chip_of_line(line, length) : NULL;
    if (!p->chip)
        fail_at(p, line ? p->chip_line : 1, 0, "the first line of a GALasm design names the "
                "GAL: GAL16V8, GAL20V8, GAL22V10 or GAL20RA10");
    /* the signature: the first 8 bytes of the next line, up to a TAB */
    const char *s = line + length;
    if (*s == '\r') s++;
    p->signature_line = p->chip_line + 1;
    if (*s == '\n') {
        s++;
        size_t n = 0;
        while (n < 8 && s[n] && s[n] != '\n' && s[n] != '\r' && s[n] != '\t') n++;
        memcpy(p->signature, s, n);
        p->signature[n] = '\0';
        while (*s && *s != '\n') s++;
    } else {
        fail_at(p, p->signature_line, 0, "the signature line is missing");
    }
    p->pos = s;
    p->line = p->signature_line;
    p->line_start = s;
}

static int find_pin(const ga_t *p, const char *name)
{
    for (int i = 1; i <= p->chip->pins; i++)
        if (p->pin[i].kind == PIN_SIGNAL && strcmp(p->pin[i].name, name) == 0) return i;
    return 0;
}

static void parse_pins(ga_t *p)
{
    const ga_chip_t *c = p->chip;
    char what[GA_NAME_MAX + 8];
    for (int i = 1; i <= c->pins; i++) {
        ga_token_t t = take(p);
        if (t.type == T_END)
            fail_at(p, t.line, 0, "the pin list ends after %d names; the %s has %d pins",
                    i - 1, c->chip, c->pins);
        if (t.type != T_NAME)
            fail_at(p, t.line, t.col, "expected the name of pin %d but found %s", i,
                    describe(&t, what, sizeof(what)));
        if (peek(p)->type == T_SUFFIX)
            fail_at(p, p->ahead.line, p->ahead.col, "a pin name has no suffix");
        ga_pin_t *pin = &p->pin[i];
        pin->line = t.line;
        pin->col = t.col;
        pin->output_eq = -1;
        for (int k = 0; k < 4; k++) pin->control[k] = -1;
        pin->negated = t.negations & 1;
        int other = find_pin(p, t.text);
        strcpy(pin->name, t.text);
        int ground = i == c->pins / 2, supply = i == c->pins;
        if (strcmp(t.text, "NC") == 0) {
            pin->kind = PIN_NC;
        } else if (strcmp(t.text, "GND") == 0 || strcmp(t.text, "VCC") == 0) {
            int is_ground = t.text[0] == 'G';
            if (is_ground ? !ground : !supply)
                fail_at(p, t.line, t.col, "%s is the name of pin %d of the %s, not of pin %d",
                        t.text, is_ground ? c->pins / 2 : c->pins, c->chip, i);
            if (t.negations)
                fail_at(p, t.line, t.col, "the supply pin %s cannot be negated", t.text);
            pin->kind = is_ground ? PIN_GND : PIN_VCC;
        } else {
            if (ground || supply)
                fail_at(p, t.line, t.col, "pin %d of the %s is %s; name it so", i, c->chip,
                        ground ? "GND" : "VCC");
            if (other)
                fail_at(p, t.line, t.col, "'%s' is already the name of pin %d", t.text, other);
            pin->kind = PIN_SIGNAL;
        }
    }
}

/* ---------------------------------------------------------------------- */
/* Equations                                                              */

static int suffix_of(ga_t *p, const ga_token_t *t)
{
    const char *s = t->text;
    if (strcmp(s, "CLK") == 0) return SFX_CLK;
    if (strcmp(s, "ARST") == 0) return SFX_ARST;
    if (strcmp(s, "APRST") == 0) return SFX_APRST;
    /* GALasm checks only the first letter of these */
    if (s[0] == 'T') return SFX_T;
    if (s[0] == 'R') return SFX_R;
    if (s[0] == 'E') return SFX_E;
    if (strcasecmp(s, "T") == 0 || strcasecmp(s, "R") == 0 || strcasecmp(s, "E") == 0 ||
        strcasecmp(s, "CLK") == 0 || strcasecmp(s, "ARST") == 0 || strcasecmp(s, "APRST") == 0)
        fail_at(p, t->line, t->col, "suffixes are written in capitals: '.%s'", s);
    fail_at(p, t->line, t->col, "unknown suffix '.%s'; GALasm has .T, .R, .E, .CLK, .ARST "
            "and .APRST", s);
}

static int add_term(ga_t *p, int pin, int negated, int line, int col)
{
    p->terms = grow(p, p->terms, p->nterms, &p->terms_cap, sizeof(*p->terms));
    ga_term_t *t = &p->terms[p->nterms++];
    t->pin = pin;
    t->negated = negated;
    t->line = line;
    t->col = col;
    return p->nterms - 1;
}

static int is_special(const ga_t *p, const char *name)
{
    return p->chip->family == FAMILY_V10 && (strcmp(name, "AR") == 0 || strcmp(name, "SP") == 0) &&
           !find_pin(p, name);
}

/* the pin a term names */
static int term_pin(ga_t *p, const ga_token_t *t)
{
    int pin = find_pin(p, t->text);
    if (pin) return pin;
    if (strcmp(t->text, "NC") == 0)
        fail_at(p, t->line, t->col, "NC marks a pin that is not connected; it cannot be used "
                "in an equation");
    if (is_special(p, t->text))
        fail_at(p, t->line, t->col, "%s is the %s term of the GAL22V10; it cannot be used in "
                "an equation", t->text, t->text[0] == 'A' ? "asynchronous reset" :
                "synchronous preset");
    fail_at(p, t->line, t->col, "'%s' is not the name of a pin", t->text);
}

/* Parse one equation; zero at DESCRIPTION or the end of the file. */
static int parse_equation(ga_t *p)
{
    char what[GA_NAME_MAX + 8];
    const ga_token_t *next = peek(p);
    if (next->type == T_END) return 0;
    if (next->type == T_NAME && !next->negations && strncmp(next->text, "DESCRIPTION", 11) == 0) {
        p->description_line = next->line;
        /* the free text after the keyword */
        p->description = p->pos;
        return 0;
    }
    ga_token_t target = take(p);
    if (target.type != T_NAME)
        fail_at(p, target.line, target.col, "expected an equation but found %s",
                describe(&target, what, sizeof(what)));
    p->equations = grow(p, p->equations, p->nequations, &p->equations_cap, sizeof(*p->equations));
    ga_equation_t *eq = &p->equations[p->nequations];
    memset(eq, 0, sizeof(*eq));
    eq->line = target.line;
    eq->col = target.col;
    eq->negated = target.negations & 1;
    eq->constant = -1;
    if (peek(p)->type == T_SUFFIX) {
        ga_token_t suffix = take(p);
        eq->suffix = suffix_of(p, &suffix);
    }
    if (is_special(p, target.text)) {
        eq->target = target.text[0] == 'A' ? TARGET_AR : TARGET_SP;
        if (target.negations)
            fail_at(p, target.line, target.col, "%s cannot be negated", target.text);
        if (eq->suffix)
            fail_at(p, target.line, target.col, "%s takes no suffix", target.text);
    } else {
        int pin = find_pin(p, target.text);
        if (!pin) {
            if (strcmp(target.text, "NC") == 0 || strcmp(target.text, "GND") == 0 ||
                strcmp(target.text, "VCC") == 0)
                fail_at(p, target.line, target.col, "%s cannot be the target of an equation",
                        target.text);
            if ((strcmp(target.text, "AR") == 0 || strcmp(target.text, "SP") == 0) &&
                p->chip->family != FAMILY_V10)
                fail_at(p, target.line, target.col, "the %s has no %s equation; that is the "
                        "GAL22V10's", p->chip->chip, target.text);
            fail_at(p, target.line, target.col, "'%s' is not the name of a pin", target.text);
        }
        eq->target = pin;
    }
    ga_token_t equals = take(p);
    if (equals.type != T_EQUALS) {
        if (equals.type == T_SUFFIX)
            fail_at(p, equals.line, equals.col, "a target has one suffix");
        fail_at(p, equals.line, equals.col, "expected '=' after '%s%s' but found %s",
                target.text, k_suffix_names[eq->suffix], describe(&equals, what, sizeof(what)));
    }
    eq->first = p->nterms;
    int products = 1, operators = 0;
    for (;;) {
        ga_token_t t = take(p);
        if (t.type != T_NAME)
            fail_at(p, t.line, t.col, "expected a pin name but found %s",
                    describe(&t, what, sizeof(what)));
        if (peek(p)->type == T_SUFFIX)
            fail_at(p, p->ahead.line, p->ahead.col, "a suffix is written only on the left "
                    "side of an equation");
        if (strcmp(t.text, "VCC") == 0 || strcmp(t.text, "GND") == 0) {
            int alone = operators == 0 && peek(p)->type != T_AND && peek(p)->type != T_OR;
            if (!alone)
                fail_at(p, t.line, t.col, "%s stands only alone on the right side of an "
                        "equation", t.text);
            if (t.negations)
                fail_at(p, t.line, t.col, "%s cannot be negated; write %s", t.text,
                        t.text[0] == 'V' ? "GND" : "VCC");
            eq->constant = t.text[0] == 'V';
            break;
        }
        int pin = term_pin(p, &t);
        add_term(p, pin, t.negations & 1, t.line, t.col);
        p->pin[pin].used = 1;
        const ga_token_t *op = peek(p);
        if (op->type == T_AND) {
            take(p);
            operators++;
        } else if (op->type == T_OR) {
            take(p);
            operators++;
            products++;
            add_term(p, 0, 0, op->line, op->col);
        } else {
            break;
        }
    }
    eq->count = p->nterms - eq->first;
    if ((eq->target == TARGET_AR || eq->target == TARGET_SP) && products > 1)
        fail_at(p, eq->line, eq->col, "%s is a single product term; it cannot have '+'",
                eq->target == TARGET_AR ? "AR" : "SP");
    p->nequations++;
    return 1;
}

static const char *pin_label(const ga_t *p, int pin)
{
    return p->pin[pin].name;
}

/* the types of the outputs and the controls of each */
static void classify(ga_t *p)
{
    const ga_chip_t *c = p->chip;
    int ar = -1, sp = -1;
    for (int i = 0; i < p->nequations; i++) {
        ga_equation_t *eq = &p->equations[i];
        if (eq->target == TARGET_AR || eq->target == TARGET_SP) {
            int *seen = eq->target == TARGET_AR ? &ar : &sp;
            if (*seen >= 0)
                fail_at(p, eq->line, eq->col, "%s already has an equation (line %d)",
                        eq->target == TARGET_AR ? "AR" : "SP", p->equations[*seen].line);
            *seen = i;
            continue;
        }
        ga_pin_t *pin = &p->pin[eq->target];
        if (eq->target < c->first_output || eq->target > c->last_output)
            fail_at(p, eq->line, eq->col, "pin %d ('%s') of the %s is an input; outputs are "
                    "pins %d to %d", eq->target, pin->name, c->chip, c->first_output,
                    c->last_output);
        if (eq->suffix == SFX_NONE || eq->suffix == SFX_T || eq->suffix == SFX_R) {
            if (pin->output_eq >= 0)
                fail_at(p, eq->line, eq->col, "'%s' already has an equation (line %d)",
                        pin->name, p->equations[pin->output_eq].line);
            pin->output_eq = i;
            pin->output = eq->suffix == SFX_NONE ? OUT_PLAIN :
                          eq->suffix == SFX_T ? OUT_TRISTATE : OUT_REGISTERED;
            pin->output_negated = eq->negated;
            continue;
        }
        if ((eq->suffix == SFX_CLK || eq->suffix == SFX_ARST || eq->suffix == SFX_APRST) &&
            c->family != FAMILY_RA10)
            fail_at(p, eq->line, eq->col, "%s is a suffix of the GAL20RA10, not of the %s",
                    k_suffix_names[eq->suffix], c->chip);
        int slot = eq->suffix - SFX_E;
        if (pin->control[slot] >= 0)
            fail_at(p, eq->line, eq->col, "'%s%s' already has an equation (line %d)", pin->name,
                    k_suffix_names[eq->suffix], p->equations[pin->control[slot]].line);
        pin->control[slot] = i;
    }
    /* the controls need an output of the right type */
    for (int n = c->first_output; n <= c->last_output; n++) {
        ga_pin_t *pin = &p->pin[n];
        for (int slot = 0; slot < 4; slot++) {
            if (pin->control[slot] < 0) continue;
            const ga_equation_t *eq = &p->equations[pin->control[slot]];
            if (pin->output == OUT_NONE)
                fail_at(p, eq->line, eq->col, "'%s%s' needs an equation for '%s' itself", pin->name,
                        k_suffix_names[eq->suffix], pin->name);
            if (slot == 0) {
                if (pin->output == OUT_PLAIN)
                    fail_at(p, eq->line, eq->col, "'%s.E' needs a tristate (.T) or registered "
                            "(.R) output; write '%s.T = ...'", pin->name, pin->name);
                if (pin->output == OUT_REGISTERED && c->family == FAMILY_V8)
                    fail_at(p, eq->line, eq->col, "the registered outputs of the %s are enabled "
                            "by pin %d; '%s.E' is for tristate (.T) outputs", c->chip,
                            c->control[1], pin->name);
            } else if (pin->output != OUT_REGISTERED) {
                fail_at(p, eq->line, eq->col, "'%s%s' is for a registered (.R) output",
                        pin->name, k_suffix_names[eq->suffix]);
            }
        }
        if (c->family == FAMILY_RA10 && pin->output == OUT_REGISTERED && pin->control[1] < 0) {
            const ga_equation_t *eq = &p->equations[pin->output_eq];
            fail_at(p, eq->line, eq->col, "the registered output '%s' needs a clock: '%s.CLK = ...'",
                    pin->name, pin->name);
        }
    }
    /* the mode of a GAL16V8 or GAL20V8, which decides the pins that are terms */
    int tristate = 0;
    if (c->family == FAMILY_V8) {
        int registered = 0, restricted = 0;
        for (int n = 1; n <= c->pins; n++) {
            registered |= p->pin[n].output == OUT_REGISTERED;
            tristate |= p->pin[n].output == OUT_TRISTATE;
        }
        for (int i = 0; i < p->nterms; i++)
            if (p->terms[i].pin == c->simple_no_feedback[0] || p->terms[i].pin == c->simple_no_feedback[1])
                restricted = 1;
        p->mode = registered ? MODE_REGISTERED : tristate || restricted ? MODE_COMPLEX : MODE_SIMPLE;
    }
    for (int i = 0; i < p->nterms; i++) {
        const ga_term_t *t = &p->terms[i];
        if (!t->pin) continue;
        if (c->family == FAMILY_V8 && p->mode == MODE_COMPLEX &&
            (t->pin == c->complex_no_input[0] || t->pin == c->complex_no_input[1]))
            fail_at(p, t->line, t->col, "pin %d ('%s') cannot be read in the complex mode of the "
                    "%s, which the design needs for %s", t->pin, pin_label(p, t->pin), c->chip,
                    tristate ? "its tristate (.T) outputs" : "the input on its middle pins");
        if ((c->family == FAMILY_V8 && p->mode == MODE_REGISTERED) || c->family == FAMILY_RA10) {
            if (t->pin == c->control[0] || t->pin == c->control[1])
                fail_at(p, t->line, t->col, "pin %d ('%s') of the %s%s is the %s; it cannot be "
                        "used in an equation", t->pin, pin_label(p, t->pin), c->chip,
                        c->family == FAMILY_V8 ? " in its registered mode" : "",
                        t->pin == c->control[0] ? (c->family == FAMILY_RA10 ? "preload input /PL"
                        : "clock") : "output enable /OE");
        }
    }
}

/* ---------------------------------------------------------------------- */
/* Output                                                                 */

static int has_letter(const char *s)
{
    for (; *s; s++)
        if (isalpha((unsigned char)*s)) return 1;
    return 0;
}

static int cupl_name_taken(const ga_t *p, int self, const char *name)
{
    for (int i = 1; i <= p->chip->pins; i++) {
        if (i == self || p->pin[i].kind != PIN_SIGNAL) continue;
        if (strcmp(p->pin[i].name, name) == 0) return 1;
        if (i < self && strcmp(p->pin[i].cupl, name) == 0) return 1;
    }
    return 0;
}

static void assign_cupl_names(ga_t *p)
{
    for (int i = 1; i <= p->chip->pins; i++) {
        ga_pin_t *pin = &p->pin[i];
        if (pin->kind != PIN_SIGNAL) continue;
        strcpy(pin->cupl, pin->name);
        int reserved = 0;
        for (size_t k = 0; k < sizeof(k_cupl_reserved) / sizeof(k_cupl_reserved[0]); k++)
            if (strcasecmp(pin->name, k_cupl_reserved[k]) == 0) reserved = 1;
        int numeric = !has_letter(pin->name);
        if (!reserved && !numeric) continue;
        if (numeric) snprintf(pin->cupl, sizeof(pin->cupl), "P%s", pin->name);
        while (cupl_name_taken(p, i, pin->cupl) || reserved) {
            size_t n = strlen(pin->cupl);
            if (n + 2 > GA_NAME_MAX) fail_at(p, pin->line, pin->col, "cannot rename '%s'", pin->name);
            pin->cupl[n] = '_';
            pin->cupl[n + 1] = '\0';
            reserved = 0;
        }
        if (numeric)
            warn_at(p, pin->line, pin->col, "a CUPL name needs a letter; pin %d ('%s') is "
                    "called '%s' in the CUPL source", i, pin->name, pin->cupl);
        else
            warn_at(p, pin->line, pin->col, "'%s' is a CUPL keyword; pin %d is called '%s' in "
                    "the CUPL source", pin->name, i, pin->cupl);
    }
}

typedef struct {
    FILE *out;
    int column;
} ga_writer_t;

static void put_word(ga_writer_t *w, const char *word, int break_before)
{
    size_t n = strlen(word);
    /* CUPL reads lines of up to 255 characters: break before operators */
    if (break_before && w->column + (int)n > 78) {
        fputs("\n   ", w->out);
        w->column = 3;
    }
    fputs(word, w->out);
    w->column += (int)n;
}

/* GALasm's meaning of a term in CUPL: on the GAL22V10 the feedback of a
 * registered output is the register, in front of the polarity */
static int term_inverted(const ga_t *p, const ga_term_t *t)
{
    const ga_pin_t *pin = &p->pin[t->pin];
    int inverted = t->negated;
    if (p->chip->family == FAMILY_V10 && pin->output == OUT_REGISTERED &&
        (pin->output_negated ^ pin->negated))
        inverted = !inverted;
    return inverted;
}

static void write_equation(ga_t *p, FILE *out, const char *lhs, const ga_equation_t *eq)
{
    ga_writer_t w = { out, 0 };
    char word[GA_NAME_MAX + 16];
    snprintf(word, sizeof(word), "%s = ", lhs);
    put_word(&w, word, 0);
    if (eq->constant >= 0) {
        put_word(&w, eq->constant ? "'b'1" : "'b'0", 0);
    } else {
        int start = 1;
        for (int i = 0; i < eq->count; i++) {
            const ga_term_t *t = &p->terms[eq->first + i];
            if (!t->pin) {
                put_word(&w, " #", 0);
                start = 1;
                continue;
            }
            if (!start) put_word(&w, " &", 0);
            snprintf(word, sizeof(word), " %s%s", term_inverted(p, t) ? "!" : "",
                     p->pin[t->pin].cupl);
            put_word(&w, word + (i == 0 ? 1 : 0), 1);
            start = 0;
        }
    }
    fputs(";\n", out);
}

/* a header field: a field ends at ';' and holds printable ASCII */
static int write_field(FILE *out, const char *key, const char *value)
{
    int changed = 0;
    fprintf(out, "%-9s", key);
    for (const char *c = value; c && *c; c++) {
        if (*c == ';' || (unsigned char)*c < 32 || (unsigned char)*c > 126 ||
            (*c == '/' && c[1] == '*') || (*c == '*' && c[1] == '/')) {
            fputc(' ', out);
            changed = 1;
        } else {
            fputc(*c, out);
        }
    }
    fputs(";\n", out);
    return changed;
}

static void write_comment_text(FILE *out, const char *text, const char *end)
{
    for (const char *c = text; c < end; c++) {
        if (*c == '*' && c + 1 < end && c[1] == '/') fputs("*|", out), c++;
        else if (*c == '/' && c + 1 < end && c[1] == '*') fputs("|*", out), c++;
        else if (*c == '\r') continue;
        else if (*c == '\n' || *c == '\t' || ((unsigned char)*c >= 32 && (unsigned char)*c < 127))
            fputc(*c, out);
        else fputc(' ', out);
    }
}

static int is_term_pin(const ga_t *p, int n)
{
    return p->pin[n].used;
}

static void write_cupl(ga_t *p, const char *device, const char *name, const char *output)
{
    const ga_chip_t *c = p->chip;
    FILE *out = fopen(output, "w");
    if (!out) fail_at(p, 0, 0, "cannot write '%s'", output);
    const char *base = p->path + strlen(p->path);
    while (base > p->path && base[-1] != '/' && base[-1] != '\\') base--;
    fprintf(out, "/* %s, translated from GALasm (%s", base, c->chip);
    if (c->family == FAMILY_V8) fprintf(out, ", %s mode", k_mode_names[p->mode]);
    fputs(") */\n", out);
    write_field(out, "Name", name);
    if (write_field(out, "PartNo", p->signature))
        warn_at(p, p->signature_line, 0, "the signature has characters that a CUPL header "
                "cannot hold; they are written as spaces");
    write_field(out, "Revision", NULL);
    write_field(out, "Date", NULL);
    write_field(out, "Designer", NULL);
    write_field(out, "Company", NULL);
    write_field(out, "Assembly", NULL);
    write_field(out, "Location", NULL);
    write_field(out, "Device", device);
    fputc('\n', out);

    for (int n = 1; n <= c->pins; n++) {
        const ga_pin_t *pin = &p->pin[n];
        if (pin->kind != PIN_SIGNAL) continue;
        /* an output that no equation names stays out of the design, so that
         * it does not keep the compiler from a mode; inputs stay, for test
         * vectors */
        int output_pin = n >= c->first_output && n <= c->last_output;
        int control = (c->family == FAMILY_RA10 ||
                       (c->family == FAMILY_V8 && p->mode == MODE_REGISTERED)) &&
                      (n == c->control[0] || n == c->control[1]);
        int unused = control || (output_pin && pin->output == OUT_NONE && !is_term_pin(p, n));
        fprintf(out, "%sPIN %d = %s%s;%s\n", unused ? "/* " : "", n, pin->negated ? "!" : "",
                pin->cupl, control ? " the register control */" : unused ? " not used */" : "");
    }
    fputc('\n', out);

    for (int i = 0; i < p->nequations; i++) {
        const ga_equation_t *eq = &p->equations[i];
        char lhs[GA_NAME_MAX + 16];
        if (eq->target == TARGET_AR || eq->target == TARGET_SP) {
            /* the reset and the preset of every register */
            int written = 0;
            for (int n = c->first_output; n <= c->last_output; n++) {
                if (p->pin[n].output != OUT_REGISTERED) continue;
                snprintf(lhs, sizeof(lhs), "%s.%s", p->pin[n].cupl,
                         eq->target == TARGET_AR ? "ar" : "sp");
                write_equation(p, out, lhs, eq);
                written = 1;
            }
            if (!written)
                warn_at(p, eq->line, eq->col, "the design has no registered outputs; the %s "
                        "equation has no effect", eq->target == TARGET_AR ? "AR" : "SP");
            continue;
        }
        const ga_pin_t *pin = &p->pin[eq->target];
        if (eq->suffix == SFX_NONE || eq->suffix == SFX_T)
            snprintf(lhs, sizeof(lhs), "%s%s", eq->negated ? "!" : "", pin->cupl);
        else if (eq->suffix == SFX_R)
            snprintf(lhs, sizeof(lhs), "%s%s.d", eq->negated ? "!" : "", pin->cupl);
        else
            /* GALasm ignores a negation on the target of a control */
            snprintf(lhs, sizeof(lhs), "%s.%s", pin->cupl, k_cupl_extensions[eq->suffix]);
        write_equation(p, out, lhs, eq);
    }
    if (p->description_line) {
        fprintf(out, "\n/* DESCRIPTION");
        write_comment_text(out, p->description, p->description + strlen(p->description));
        fputs("\n*/\n", out);
    }
    int failed = ferror(out) != 0;
    if (fclose(out)) failed = 1;
    if (failed) {
        unlink(output);
        fail_at(p, 0, 0, "cannot write '%s'", output);
    }
}

/* ---------------------------------------------------------------------- */

int galasm_to_cupl(const char *source, const char *device, const char *name,
                   const char *output, FILE *err)
{
    ga_t *volatile p = calloc(1, sizeof(ga_t));
    if (!p) {
        fprintf(err, "%s: error: out of memory\n", source);
        return 1;
    }
    p->path = source;
    p->err = err;
    int result = 1;
    if (setjmp(p->fail) == 0) {
        read_source(p);
        parse_header(p);
        parse_pins(p);
        while (parse_equation(p))
            ;
        classify(p);
        assign_cupl_names(p);
        write_cupl(p, device && *device ? device : p->chip->device, name, output);
        result = 0;
    }
    free(p->text);
    free(p->equations);
    free(p->terms);
    free(p);
    return result;
}

/* <directory>/<stem><suffix> of the absolute path of source */
static int derived_path(const char *source, const char *suffix, char *out, size_t size)
{
    char norm[PATH_MAX], cwd[PATH_MAX];
    if (strlen(source) >= sizeof(norm)) return 0;
    fusecraft_normalize_slashes(source, norm, sizeof(norm));
    int absolute = norm[0] == '/' || (isalpha((unsigned char)norm[0]) && norm[1] == ':');
    if (absolute) {
        if (snprintf(out, size, "%s", norm) >= (int)size) return 0;
    } else {
        if (!getcwd(cwd, sizeof(cwd))) return 0;
        fusecraft_normalize_slashes(cwd, cwd, sizeof(cwd));
        if (snprintf(out, size, "%s/%s", cwd, norm) >= (int)size) return 0;
    }
    char *slash = strrchr(out, '/'), *dot = strrchr(out, '.');
    if (dot && (!slash || dot > slash)) *dot = '\0';
    size_t length = strlen(out);
    if (length + strlen(suffix) >= size) return 0;
    memcpy(out + length, suffix, strlen(suffix) + 1);
    return 1;
}

int cupl_prepare_galasm(const struct cupl_options *opt, char *input, size_t size)
{
    char stem[PATH_MAX];
    input[0] = '\0';
    if (!derived_path(opt->source, ".cupl", input, size) ||
        !derived_path(opt->source, "", stem, sizeof(stem))) {
        fprintf(stderr, "GALasm: the design path is too long.\n");
        input[0] = '\0';
        return 1;
    }
    const char *base = strrchr(stem, '/');
    base = base ? base + 1 : stem;
    if (!base[0] || strlen(base) >= 64) {
        fprintf(stderr, "GALasm: the design basename must contain 1 to 63 characters.\n");
        input[0] = '\0';
        return 1;
    }
    printf("Translating GALasm design %s\n", opt->source);
    fflush(stdout);
    if (galasm_to_cupl(opt->source, opt->device[0] ? opt->device : NULL, base, input, stderr)) {
        input[0] = '\0';
        return 1;
    }
    return 0;
}
