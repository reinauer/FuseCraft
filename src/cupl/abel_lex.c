/* SPDX-License-Identifier: BSD-2-Clause
 * ABEL-HDL lexer: comments, numbers in any radix, strings, special
 * constants, keywords and operators, and the directives that change how
 * the following text is read (@alternate, @radix, @dcset, ...). Macros and
 * the text directives (@const, @if..., @include, @repeat, @irp, @irpc)
 * are expanded here, as text.
 */
#include "platform.h"
#include "abel.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

typedef struct abel_input {
    char *text;
    size_t len, pos;
    char *file;
    int line;
    struct abel_input *next;
} abel_input;

typedef struct {
    char *name;
    int nargs;
    char **args;                /* dummy arguments, without the '?' */
    char *body;
    char *file;                 /* where the body starts */
    int line;
} abel_macro;

typedef struct {
    char *name;
    long value;
} abel_pconst;

struct abel_lexer {
    abel_input *in;
    abel_macro *macros;
    int nmacros, capmacros;
    abel_pconst *consts;        /* @const */
    int nconsts, capconsts;
    int expansions;             /* macro and block expansions, against loops */
    abel_tok pending;           /* one token pushed back by a directive */
    int have_pending;
    abel_input *retired;        /* finished inputs: their names stay valid */
    FILE *msg;
    char *main_file;
    char *str;                  /* the last string token */
    int radix;
    int (*constant)(void *ctx, const char *name, long *value);
    int (*width)(void *ctx, const char *name, long *value);
    void *constant_ctx;
    int alternate;
    int dcset;
    int carry;                  /* @carry: bits of a carry chain piece, 0 none */
    int errors;
};

static const char *const k_keywords[AK_COUNT] = {
    "async_reset", "case", "cycle", "declarations", "device", "else",
    "enable", "end", "endcase", "endwith", "equations", "external",
    "flag", "functional_block", "fuses", "goto", "if", "in",
    "interface", "istype", "library", "macro", "module", "node",
    "options", "pin", "property", "state", "state_diagram",
    "state_register", "sync_reset", "test_vectors", "then", "title",
    "trace", "truth_table", "wait", "when", "with", "xor_factors",
};

static void lex_message(abel_lexer *lx, const char *kind, const char *fmt, ...)
{
    va_list ap;
    abel_input *in = lx->in;
    fprintf(lx->msg, "%s:%d: %s: ", in ? in->file : lx->main_file, in ? in->line : 0, kind);
    va_start(ap, fmt);
    vfprintf(lx->msg, fmt, ap);
    va_end(ap);
    fputc('\n', lx->msg);
}

#define lex_error(lx, ...) ((lx)->errors++, lex_message((lx), "error", __VA_ARGS__))

static char *read_file(const char *path, size_t *len)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap + 1);
    while (buf) {
        size_t got = fread(buf + n, 1, cap - n, fp);
        n += got;
        if (n < cap) break;
        cap *= 2;
        char *grown = realloc(buf, cap + 1);
        if (!grown) { free(buf); buf = NULL; break; }
        buf = grown;
    }
    int failed = ferror(fp);
    fclose(fp);
    if (!buf || failed) { free(buf); return NULL; }
    buf[n] = '\0';
    *len = n;
    return buf;
}

static int push_text(abel_lexer *lx, char *text, size_t len, const char *file, int line)
{
    abel_input *in = calloc(1, sizeof(*in));
    if (!in) { free(text); return 0; }
    in->text = text;
    in->len = len;
    in->file = strdup(file);
    in->line = line;
    in->next = lx->in;
    lx->in = in;
    return in->file != NULL;
}

static void pop_input(abel_lexer *lx)
{
    abel_input *in = lx->in;
    lx->in = in->next;
    free(in->text);
    in->text = NULL;
    /* tokens and equations keep pointing at the file name */
    in->next = lx->retired;
    lx->retired = in;
}

abel_lexer *abel_lex_open(const char *path, FILE *msg)
{
    abel_lexer *lx = calloc(1, sizeof(*lx));
    if (!lx) return NULL;
    lx->msg = msg;
    lx->radix = 10;
    lx->main_file = strdup(path);
    size_t len = 0;
    char *text = read_file(path, &len);
    if (!text || !lx->main_file) {
        fprintf(msg, "%s: error: cannot read the file\n", path);
        free(text);
        free(lx->main_file);
        free(lx);
        return NULL;
    }
    if (!push_text(lx, text, len, path, 1)) {
        abel_lex_close(lx);
        return NULL;
    }
    return lx;
}

void abel_lex_close(abel_lexer *lx)
{
    if (!lx) return;
    for (int i = 0; i < lx->nmacros; i++) {
        abel_macro *m = &lx->macros[i];
        for (int j = 0; j < m->nargs; j++) free(m->args[j]);
        free(m->args);
        free(m->name);
        free(m->body);
        free(m->file);
    }
    free(lx->macros);
    for (int i = 0; i < lx->nconsts; i++) free(lx->consts[i].name);
    free(lx->consts);
    while (lx->in) pop_input(lx);
    while (lx->retired) {
        abel_input *in = lx->retired;
        lx->retired = in->next;
        free(in->file);
        free(in);
    }
    free(lx->str);
    free(lx->main_file);
    free(lx);
}

int abel_lex_alternate(const abel_lexer *lx) { return lx->alternate; }
int abel_lex_dcset(const abel_lexer *lx) { return lx->dcset; }
int abel_lex_carry(const abel_lexer *lx) { return lx->carry; }
int abel_lex_errors(const abel_lexer *lx) { return lx->errors; }
void abel_lex_set_constants(abel_lexer *lx, int (*fn)(void *ctx, const char *name, long *value),
                            void *ctx)
{
    lx->constant = fn;
    lx->constant_ctx = ctx;
}

void abel_lex_set_widths(abel_lexer *lx, int (*fn)(void *ctx, const char *name, long *value))
{
    lx->width = fn;
}

const char *abel_lex_main_file(const abel_lexer *lx) { return lx->main_file; }

static int peekc(abel_lexer *lx, size_t ahead)
{
    abel_input *in = lx->in;
    if (!in || in->pos + ahead >= in->len) return EOF;
    return (unsigned char)in->text[in->pos + ahead];
}

static int getc_in(abel_lexer *lx)
{
    abel_input *in = lx->in;
    if (!in || in->pos >= in->len) return EOF;
    int c = (unsigned char)in->text[in->pos++];
    if (c == '\n' || c == '\v' || c == '\f') in->line++;
    return c;
}

/* skip blanks and comments; returns 0 at the end of the current input */
static void skip_space(abel_lexer *lx)
{
    for (;;) {
        int c = peekc(lx, 0);
        if (c == EOF) return;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f' || c == 0x1a) {
            getc_in(lx);
            continue;
        }
        if (c == '"') {
            /* a comment ends at the next quote or the end of the line */
            getc_in(lx);
            for (;;) {
                c = peekc(lx, 0);
                if (c == EOF || c == '\n' || c == '\v' || c == '\f') break;
                getc_in(lx);
                if (c == '"') break;
            }
            continue;
        }
        if (c == '/' && peekc(lx, 1) == '/') {
            while ((c = peekc(lx, 0)) != EOF && c != '\n' && c != '\v' && c != '\f') getc_in(lx);
            continue;
        }
        return;
    }
}

static int digit_value(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return 99;
}

/* a number in the given radix at the input; returns 0 if none */
static int read_digits(abel_lexer *lx, int radix, abel_num *out)
{
    abel_num v = abel_num_from(0), r = abel_num_from((uint64_t)radix);
    int n = 0;
    for (;;) {
        int c = peekc(lx, 0);
        if (c == EOF || !(isalnum(c) || c == '_')) break;
        int d = digit_value(c);
        if (d >= radix) {
            /* letters after the digits belong to the number in error */
            lex_error(lx, "'%c' is not a digit in base %d", c, radix);
            while ((c = peekc(lx, 0)) != EOF && isalnum(c)) getc_in(lx);
            break;
        }
        getc_in(lx);
        v = abel_num_add(abel_num_mul(v, r), abel_num_from((uint64_t)d));
        n++;
    }
    *out = v;
    return n > 0;
}

static int ident_char(int c, int first)
{
    if (c == EOF) return 0;
    if (isalpha(c) || c == '_') return 1;
    return !first && (isdigit(c) || c == '~');
}

static int keyword_id(const char *text)
{
    char lower[ABEL_NAME_MAX];
    size_t i;
    for (i = 0; text[i] && i + 1 < sizeof(lower); i++) lower[i] = (char)tolower((unsigned char)text[i]);
    lower[i] = '\0';
    for (int k = 0; k < AK_COUNT; k++)
        if (!strcmp(lower, k_keywords[k])) return k;
    return -1;
}

/* special constant after a '.': returns AS_* or -1, consuming it */
static int special_constant(abel_lexer *lx)
{
    char word[8];
    int n = 0;
    while (n < 4 && isalnum(peekc(lx, (size_t)(n + 1)))) {
        word[n] = (char)toupper(peekc(lx, (size_t)(n + 1)));
        n++;
    }
    word[n] = '\0';
    if (n == 0 || peekc(lx, (size_t)(n + 1)) != '.') return -1;
    int id = -1;
    if (n == 1) {
        const char *names = "CDFKPUXZ";
        const char *p = strchr(names, word[0]);
        if (p) id = (int)(p - names);
    } else if (n == 3 && word[0] == 'S' && word[1] == 'V' && word[2] >= '2' && word[2] <= '9') {
        id = AS_SV + 16 * (word[2] - '0');
    }
    if (id < 0) return -1;
    for (int i = 0; i < n + 2; i++) getc_in(lx);
    return id;
}

static void directive(abel_lexer *lx, abel_tok *tok);
static int text_directive(abel_lexer *lx, const char *word);

static void set_op(abel_tok *tok, int id, const char *text)
{
    tok->type = AT_OP;
    tok->id = id;
    snprintf(tok->text, sizeof(tok->text), "%s", text);
}

static int macro_call(abel_lexer *lx, const char *name);
static int macro_definition(abel_lexer *lx, const char *name);
static abel_pconst *find_const(abel_lexer *lx, const char *name);

void abel_lex_next(abel_lexer *lx, abel_tok *tok)
{
    if (lx->have_pending) {
        *tok = lx->pending;
        lx->have_pending = 0;
        return;
    }
    memset(tok, 0, sizeof(*tok));
    for (;;) {
        skip_space(lx);
        if (!lx->in) {
            tok->type = AT_EOF;
            tok->file = lx->main_file;
            return;
        }
        if (peekc(lx, 0) == EOF) {
            if (!lx->in->next) {
                tok->type = AT_EOF;
                tok->file = lx->in->file;
                tok->line = lx->in->line;
                return;
            }
            pop_input(lx);
            continue;
        }
        tok->file = lx->in->file;
        tok->line = lx->in->line;
        int c = peekc(lx, 0);
        if (c == '@') {
            getc_in(lx);
            directive(lx, tok);
            continue;
        }
        if (ident_char(c, 1)) {
            size_t n = 0;
            while (ident_char(peekc(lx, 0), n == 0)) {
                int ch = getc_in(lx);
                if (n + 1 < sizeof(tok->text)) tok->text[n++] = (char)ch;
            }
            tok->text[n] = '\0';
            if (macro_call(lx, tok->text) || macro_definition(lx, tok->text)) continue;
            abel_pconst *pc = find_const(lx, tok->text);
            if (pc) {
                /* a constant of @const */
                tok->type = AT_NUMBER;
                tok->num = abel_num_from((uint64_t)pc->value);
                snprintf(tok->text, sizeof(tok->text), "number");
                return;
            }
            if (n > 31) lex_error(lx, "the name '%s' is longer than 31 characters", tok->text);
            int k = keyword_id(tok->text);
            if (k >= 0) {
                tok->type = AT_KEYWORD;
                tok->id = k;
            } else {
                tok->type = AT_IDENT;
            }
            return;
        }
        if (isdigit(c)) {
            tok->type = AT_NUMBER;
            read_digits(lx, lx->radix, &tok->num);
            snprintf(tok->text, sizeof(tok->text), "number");
            return;
        }
        if (c == '^') {
            int base = tolower(peekc(lx, 1));
            int radix = base == 'b' ? 2 : base == 'o' ? 8 : base == 'd' ? 10 : base == 'h' ? 16 : 0;
            getc_in(lx);
            if (!radix) {
                lex_error(lx, "a base (^b, ^o, ^d or ^h) must follow '^'");
                continue;
            }
            getc_in(lx);
            tok->type = AT_NUMBER;
            if (!read_digits(lx, radix, &tok->num)) lex_error(lx, "digits must follow ^%c", base);
            snprintf(tok->text, sizeof(tok->text), "number");
            return;
        }
        if (c == '\'' || c == '`') {
            int quote = getc_in(lx);
            size_t cap = 64, n = 0;
            char *s = malloc(cap);
            abel_num v = abel_num_from(0);
            for (;;) {
                int ch = getc_in(lx);
                if (ch == EOF) {
                    lex_error(lx, "the string does not end");
                    break;
                }
                if (ch == quote || (quote == '`' && ch == '\'')) break;
                if (ch == '\\' && (peekc(lx, 0) == quote || peekc(lx, 0) == '\\' ||
                                   peekc(lx, 0) == '\'' || peekc(lx, 0) == '`'))
                    ch = getc_in(lx);
                if (s && n + 2 >= cap) {
                    char *grown = realloc(s, cap * 2);
                    if (!grown) { free(s); s = NULL; }
                    else { s = grown; cap *= 2; }
                }
                if (s) s[n++] = (char)ch;
                v = abel_num_add(abel_num_shl(v, 8), abel_num_from((unsigned char)ch));
            }
            if (s) s[n] = '\0';
            free(lx->str);
            lx->str = s ? s : strdup("");
            tok->type = AT_STRING;
            tok->str = lx->str;
            tok->num = v;
            snprintf(tok->text, sizeof(tok->text), "string");
            return;
        }
        getc_in(lx);
        int d = peekc(lx, 0);
        switch (c) {
        case '.':
            if (d == '.') { getc_in(lx); set_op(tok, AO_RANGE, ".."); return; }
            {
                /* put the dot back for special_constant, which looks
                 * behind it */
                lx->in->pos--;
                int sp = special_constant(lx);
                if (sp >= 0) {
                    tok->type = AT_SPECIAL;
                    tok->id = sp;
                    snprintf(tok->text, sizeof(tok->text), "special constant");
                    return;
                }
                getc_in(lx);
            }
            set_op(tok, AO_DOT, ".");
            return;
        case '!':
            if (d == '$') { getc_in(lx); set_op(tok, AO_XNOR, "!$"); return; }
            if (d == '=') { getc_in(lx); set_op(tok, AO_NE, "!="); return; }
            set_op(tok, AO_NOT, "!");
            return;
        case '&': set_op(tok, AO_AND, "&"); return;
        case '#': set_op(tok, AO_OR, "#"); return;
        case '$': set_op(tok, AO_XOR, "$"); return;
        case '=':
            if (d == '=') { getc_in(lx); set_op(tok, AO_EQ, "=="); return; }
            set_op(tok, AO_ASSIGN, "=");
            return;
        case '<':
            if (d == '=') { getc_in(lx); set_op(tok, AO_LE, "<="); return; }
            if (d == '<') { getc_in(lx); set_op(tok, AO_SHL, "<<"); return; }
            set_op(tok, AO_LT, "<");
            return;
        case '>':
            if (d == '=') { getc_in(lx); set_op(tok, AO_GE, ">="); return; }
            if (d == '>') { getc_in(lx); set_op(tok, AO_SHR, ">>"); return; }
            set_op(tok, AO_GT, ">");
            return;
        case ':':
            if (d == '=') { getc_in(lx); set_op(tok, AO_REGASSIGN, ":="); return; }
            if (d == '>') { getc_in(lx); set_op(tok, AO_REGARROW, ":>"); return; }
            if (lx->alternate && d == '+' && peekc(lx, 1) == ':') { getc_in(lx); getc_in(lx); set_op(tok, AO_XOR, ":+:"); return; }
            if (lx->alternate && d == '*' && peekc(lx, 1) == ':') { getc_in(lx); getc_in(lx); set_op(tok, AO_XNOR, ":*:"); return; }
            set_op(tok, AO_COLON, ":");
            return;
        case '?':
            if (d == '=') { getc_in(lx); set_op(tok, AO_DCASSIGN, "?="); return; }
            if (d == ':' && peekc(lx, 1) == '=') { getc_in(lx); getc_in(lx); set_op(tok, AO_DCREGASSIGN, "?:="); return; }
            set_op(tok, AO_QUESTION, "?");
            return;
        case '-':
            if (d == '>') { getc_in(lx); set_op(tok, AO_ARROW, "->"); return; }
            set_op(tok, AO_MINUS, "-");
            return;
        case '+':
            if (lx->alternate) set_op(tok, AO_OR, "+");
            else set_op(tok, AO_PLUS, "+");
            return;
        case '*':
            if (lx->alternate) set_op(tok, AO_AND, "*");
            else set_op(tok, AO_MUL, "*");
            return;
        case '/':
            if (lx->alternate) set_op(tok, AO_NOT, "/");
            else set_op(tok, AO_DIV, "/");
            return;
        case '%': set_op(tok, AO_MOD, "%"); return;
        case '(': set_op(tok, AO_LPAREN, "("); return;
        case ')': set_op(tok, AO_RPAREN, ")"); return;
        case '[': set_op(tok, AO_LBRACK, "["); return;
        case ']': set_op(tok, AO_RBRACK, "]"); return;
        case '{': set_op(tok, AO_LBRACE, "{"); return;
        case '}': set_op(tok, AO_RBRACE, "}"); return;
        case ',': set_op(tok, AO_COMMA, ","); return;
        case ';': set_op(tok, AO_SEMI, ";"); return;
        default:
            if (isprint(c)) lex_error(lx, "unexpected character '%c'", c);
            else lex_error(lx, "unexpected character 0x%02x", c);
            continue;
        }
    }
}

const char *abel_tok_text(const abel_tok *tok, char *buf, size_t size)
{
    switch (tok->type) {
    case AT_EOF: snprintf(buf, size, "end of file"); break;
    case AT_IDENT: snprintf(buf, size, "'%s'", tok->text); break;
    case AT_KEYWORD: snprintf(buf, size, "'%s'", tok->text); break;
    case AT_OP: snprintf(buf, size, "'%s'", tok->text); break;
    case AT_NUMBER: snprintf(buf, size, "a number"); break;
    case AT_STRING: snprintf(buf, size, "a string"); break;
    default: snprintf(buf, size, "a special constant"); break;
    }
    return buf;
}

/* ------------------------------------------------------- text expansion */

#define MAX_EXPANSIONS 100000

static char *dup_range(const char *a, size_t n)
{
    char *s = malloc(n + 1);
    if (!s) return NULL;
    memcpy(s, a, n);
    s[n] = '\0';
    return s;
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    return s;
}

/* push a copy of text as input that starts at file:line */
static int push_copy(abel_lexer *lx, const char *text, const char *file, int line)
{
    if (++lx->expansions > MAX_EXPANSIONS) {
        lex_error(lx, "too many macro or block expansions (a loop?)");
        return 0;
    }
    char *copy = strdup(text);
    if (!copy) return 0;
    return push_text(lx, copy, strlen(copy), file, line);
}

/* skip a comment or string inside a block or argument list while copying */
static void copy_quoted(abel_lexer *lx, int quote)
{
    getc_in(lx);
    for (;;) {
        int c = peekc(lx, 0);
        if (c == EOF) return;
        if (quote == '"' && (c == '\n' || c == '\v' || c == '\f')) return;
        getc_in(lx);
        if (c == quote || (quote == '`' && c == '\'')) return;
    }
}

/* the text of a {block}, after its '{'; returns NULL at an error */
static char *block_body(abel_lexer *lx, int *line)
{
    abel_input *in = lx->in;
    if (!in) return NULL;
    *line = in->line;
    size_t start = in->pos;
    int depth = 1;
    for (;;) {
        int c = peekc(lx, 0);
        if (c == EOF) {
            lex_error(lx, "the block has no '}'");
            return NULL;
        }
        /* comments may hold braces; quotes are not looked at, since
         * the text of a block may be prose (@if (0) { ... }) */
        if (c == '"') {
            copy_quoted(lx, c);
            continue;
        }
        if (c == '/' && peekc(lx, 1) == '/') {
            while ((c = peekc(lx, 0)) != EOF && c != '\n') getc_in(lx);
            continue;
        }
        if (c == '{') depth++;
        if (c == '}' && --depth == 0) {
            char *text = dup_range(in->text + start, in->pos - start);
            getc_in(lx);
            return text;
        }
        getc_in(lx);
    }
}

/* a {block} at the input */
static char *block(abel_lexer *lx, int *line)
{
    skip_space(lx);
    if (peekc(lx, 0) != '{') {
        lex_error(lx, "'{' expected");
        return NULL;
    }
    getc_in(lx);
    return block_body(lx, line);
}

/* (arg, arg, ...) at the input: the texts of the arguments, split at commas
 * outside parentheses and brackets; *n is -1 without a '(' */
static char **arguments(abel_lexer *lx, int *n)
{
    *n = -1;
    skip_space(lx);
    if (peekc(lx, 0) != '(') return NULL;
    getc_in(lx);
    abel_input *in = lx->in;
    char **args = NULL;
    int count = 0, depth = 0;
    size_t start = in->pos;
    for (;;) {
        int c = peekc(lx, 0);
        if (c == EOF) {
            lex_error(lx, "the argument list has no ')'");
            break;
        }
        if (c == '\'' || c == '`') {
            copy_quoted(lx, c);
            continue;
        }
        if ((c == ',' || c == ')') && depth == 0) {
            char *arg = dup_range(in->text + start, in->pos - start);
            char **grown = realloc(args, sizeof(char *) * (size_t)(count + 1));
            if (grown) args = grown;
            if (!arg || !grown) {
                free(arg);
                lex_error(lx, "out of memory reading the argument list");
                break;
            }
            char *t = trim(arg);
            memmove(arg, t, strlen(t) + 1);
            args[count++] = arg;
            getc_in(lx);
            if (c == ')') break;
            start = in->pos;
            continue;
        }
        if (c == '(' || c == '[') depth++;
        if (c == ')' || c == ']') depth--;
        getc_in(lx);
    }
    /* () is no argument */
    if (count == 1 && !args[0][0]) {
        free(args[0]);
        count = 0;
    }
    *n = count;
    return args;
}

static void free_args(char **args, int n)
{
    for (int i = 0; i < n; i++) free(args[i]);
    free(args);
}

/* body with ?dummy replaced by the actual arguments */
static char *substitute(const char *body, char **dummies, int ndummies, char **actuals, int nactuals)
{
    size_t cap = strlen(body) + 64, n = 0;
    char *out = malloc(cap);
    if (!out) return NULL;
    for (const char *c = body; *c;) {
        const char *rep = NULL;
        size_t skip = 1;
        if (*c == '?' && ident_char((unsigned char)c[1], 1)) {
            size_t len = 1;
            while (ident_char((unsigned char)c[len + 1], 0)) len++;
            for (int i = 0; i < ndummies; i++)
                if (strlen(dummies[i]) == len && !strncmp(dummies[i], c + 1, len)) {
                    rep = i < nactuals ? actuals[i] : "";
                    skip = len + 1;
                }
        }
        size_t add = rep ? strlen(rep) : 1;
        if (n + add + 1 > cap) {
            cap = (n + add + 1) * 2;
            char *grown = realloc(out, cap);
            if (!grown) {
                free(out);
                return NULL;
            }
            out = grown;
        }
        if (rep) memcpy(out + n, rep, add);
        else out[n] = *c;
        n += add;
        c += skip;
    }
    out[n] = '\0';
    return out;
}

static abel_macro *find_macro(abel_lexer *lx, const char *name)
{
    for (int i = 0; i < lx->nmacros; i++)
        if (!strcmp(lx->macros[i].name, name)) return &lx->macros[i];
    return NULL;
}

static abel_pconst *find_const(abel_lexer *lx, const char *name)
{
    for (int i = 0; i < lx->nconsts; i++)
        if (!strcmp(lx->consts[i].name, name)) return &lx->consts[i];
    return NULL;
}

/* name(args): expand a macro */
static int macro_call(abel_lexer *lx, const char *name)
{
    abel_macro *m = find_macro(lx, name);
    if (!m) return 0;
    const char *file = lx->in->file;
    int line = lx->in->line, n = 0;
    char **args = m->nargs ? arguments(lx, &n) : NULL;
    if (m->nargs && n < 0) n = 0;
    char *text = substitute(m->body, m->args, m->nargs, args, n);
    free_args(args, n);
    if (text) {
        push_copy(lx, text, file, line);
        free(text);
    }
    return 1;
}

/* name MACRO [(dummies)] {body} [;] */
static int macro_definition(abel_lexer *lx, const char *name)
{
    abel_input *in = lx->in;
    size_t pos = in->pos;
    int line = in->line;
    skip_space(lx);
    char word[8];
    size_t n = 0;
    while (n < 6 && ident_char(peekc(lx, n), n == 0)) {
        word[n] = (char)tolower(peekc(lx, n));
        n++;
    }
    word[n] = '\0';
    if (lx->in != in || n != 5 || strcmp(word, "macro") || ident_char(peekc(lx, n), 0)) {
        in->pos = pos;
        in->line = line;
        return 1 == 0;
    }
    for (size_t i = 0; i < n; i++) getc_in(lx);
    int nargs = 0, bline = 0;
    char **args = arguments(lx, &nargs);
    if (nargs < 0) nargs = 0;
    for (int i = 0; i < nargs; i++)
        if (args[i][0] == '?') memmove(args[i], args[i] + 1, strlen(args[i]));
    char *body = block(lx, &bline);
    skip_space(lx);
    if (peekc(lx, 0) == ';') getc_in(lx);
    if (!body) {
        free_args(args, nargs);
        return 1;
    }
    if (find_macro(lx, name)) lex_error(lx, "the macro %s is already defined", name);
    if (lx->nmacros == lx->capmacros) {
        int cap = lx->capmacros ? lx->capmacros * 2 : 8;
        abel_macro *grown = realloc(lx->macros, sizeof(*grown) * (size_t)cap);
        if (!grown) {
            free(body);
            free_args(args, nargs);
            return 1;
        }
        lx->macros = grown;
        lx->capmacros = cap;
    }
    abel_macro *m = &lx->macros[lx->nmacros++];
    m->name = strdup(name);
    m->nargs = nargs;
    m->args = args;
    m->body = body;
    m->file = strdup(in->file);
    m->line = bline;
    return 1;
}

/* ------------------------------------------------- constant expressions */

static void ctok(abel_lexer *lx, abel_tok *t) { abel_lex_next(lx, t); }

static long cexpr(abel_lexer *lx, abel_tok *t, int level);

static long cprimary(abel_lexer *lx, abel_tok *t)
{
    long v = 0;
    if (t->type == AT_NUMBER || t->type == AT_STRING) {
        v = (long)t->num.lo;
        ctok(lx, t);
    } else if (t->type == AT_IDENT) {
        abel_pconst *k = find_const(lx, t->text);
        if (k) v = k->value;
        else if (!lx->constant || !lx->constant(lx->constant_ctx, t->text, &v))
            lex_error(lx, "%s is not a numeric constant", t->text);
        ctok(lx, t);
    } else if (t->type == AT_OP && t->id == AO_LPAREN) {
        ctok(lx, t);
        v = cexpr(lx, t, 0);
        if (t->type == AT_OP && t->id == AO_RPAREN) ctok(lx, t);
        else lex_error(lx, "')' expected");
    } else if (t->type == AT_OP && (t->id == AO_MINUS || t->id == AO_NOT)) {
        int id = t->id;
        ctok(lx, t);
        v = cprimary(lx, t);
        v = id == AO_MINUS ? -v : ~v;
    } else {
        lex_error(lx, "a constant expression expected");
        ctok(lx, t);
    }
    return v;
}

/* levels as in the language: relational, then # $ !$ + -, then & * / % << >> */
static long cexpr(abel_lexer *lx, abel_tok *t, int level)
{
    if (level == 3) return cprimary(lx, t);
    long v = cexpr(lx, t, level + 1);
    for (;;) {
        if (t->type != AT_OP) return v;
        int id = t->id, ok = 0;
        if (level == 0) ok = id == AO_EQ || id == AO_NE || id == AO_LT || id == AO_LE ||
                             id == AO_GT || id == AO_GE;
        if (level == 1) ok = id == AO_OR || id == AO_XOR || id == AO_XNOR || id == AO_PLUS ||
                             id == AO_MINUS;
        if (level == 2) ok = id == AO_AND || id == AO_MUL || id == AO_DIV || id == AO_MOD ||
                             id == AO_SHL || id == AO_SHR;
        if (!ok) return v;
        ctok(lx, t);
        long r = cexpr(lx, t, level + 1);
        switch (id) {
        case AO_EQ: v = v == r; break;
        case AO_NE: v = v != r; break;
        case AO_LT: v = v < r; break;
        case AO_LE: v = v <= r; break;
        case AO_GT: v = v > r; break;
        case AO_GE: v = v >= r; break;
        case AO_OR: v |= r; break;
        case AO_XOR: v ^= r; break;
        case AO_XNOR: v = ~(v ^ r); break;
        case AO_PLUS: v += r; break;
        case AO_MINUS: v -= r; break;
        case AO_AND: v &= r; break;
        case AO_MUL: v *= r; break;
        case AO_DIV: v = r ? v / r : 0; break;
        case AO_MOD: v = r ? v % r : 0; break;
        case AO_SHL: v <<= r; break;
        case AO_SHR: v >>= r; break;
        }
    }
}

/* an expression up to the token that ends it, which is left in *t */
static long constant_expression(abel_lexer *lx, abel_tok *t)
{
    ctok(lx, t);
    return cexpr(lx, t, 0);
}

/* the number in the name of a range a0..a7 */
static int range_number(const char *name, size_t *prefix, long *value)
{
    size_t n = strlen(name), i = n;
    while (i > 0 && isdigit((unsigned char)name[i - 1])) i--;
    if (i == n || i == 0) return 0;
    *prefix = i;
    *value = strtol(name + i, NULL, 10);
    return 1;
}

static int is_op_tok(const abel_tok *t, int id) { return t->type == AT_OP && t->id == id; }

/* the number of elements of a set, for @setsize: *t is its first token
 * and is left on the token after it */
static long set_size(abel_lexer *lx, abel_tok *t, int depth)
{
    if (depth > 32) {
        lex_error(lx, "@setsize: the set is nested too deeply");
        return 0;
    }
    if (is_op_tok(t, AO_LPAREN)) {
        ctok(lx, t);
        long v = set_size(lx, t, depth + 1);
        if (is_op_tok(t, AO_RPAREN)) ctok(lx, t);
        else lex_error(lx, "')' expected");
        return v;
    }
    if (t->type == AT_IDENT) {
        char first[ABEL_NAME_MAX];
        snprintf(first, sizeof(first), "%s", t->text);
        ctok(lx, t);
        if (is_op_tok(t, AO_RANGE)) {
            /* a0..a7 */
            ctok(lx, t);
            size_t pa = 0, pb = 0;
            long a = 0, b = 0;
            if (t->type != AT_IDENT || !range_number(first, &pa, &a) ||
                !range_number(t->text, &pb, &b) || pa != pb || strncmp(first, t->text, pa)) {
                lex_error(lx, "@setsize: a range of names expected");
                return 0;
            }
            ctok(lx, t);
            return (a > b ? a - b : b - a) + 1;
        }
        if (is_op_tok(t, AO_LBRACK)) {
            /* s[7..4] */
            ctok(lx, t);
            long a = cexpr(lx, t, 0), b = a;
            if (is_op_tok(t, AO_RANGE)) {
                ctok(lx, t);
                b = cexpr(lx, t, 0);
            }
            if (is_op_tok(t, AO_RBRACK)) ctok(lx, t);
            else lex_error(lx, "']' expected");
            return (a > b ? a - b : b - a) + 1;
        }
        long v = 1;
        if (lx->width && lx->width(lx->constant_ctx, first, &v)) return v;
        lex_error(lx, "@setsize: %s is not a declared set or signal", first);
        return 0;
    }
    if (is_op_tok(t, AO_LBRACK)) {
        long count = 0;
        ctok(lx, t);
        while (!is_op_tok(t, AO_RBRACK) && t->type != AT_EOF) {
            if (t->type == AT_IDENT || is_op_tok(t, AO_LBRACK) || is_op_tok(t, AO_LPAREN)) {
                count += set_size(lx, t, depth + 1);
            } else {
                /* a number or another single element */
                count++;
                ctok(lx, t);
            }
            /* the rest of an element, up to the next ',' */
            while (!is_op_tok(t, AO_COMMA) && !is_op_tok(t, AO_RBRACK) && t->type != AT_EOF)
                ctok(lx, t);
            if (is_op_tok(t, AO_COMMA)) ctok(lx, t);
        }
        if (is_op_tok(t, AO_RBRACK)) ctok(lx, t);
        else lex_error(lx, "']' expected");
        return count;
    }
    /* a number or a special constant is one element */
    ctok(lx, t);
    return 1;
}

/* the {block} after an expression: *t is its '{' */
static char *block_after(abel_lexer *lx, abel_tok *t, int *line)
{
    if (!(t->type == AT_OP && t->id == AO_LBRACE)) {
        lex_error(lx, "'{' expected");
        return NULL;
    }
    return block_body(lx, line);
}

static void push_block(abel_lexer *lx, char *text, const char *file, int line, int keep)
{
    if (text && keep) push_copy(lx, text, file, line);
    free(text);
}

static int text_directive(abel_lexer *lx, const char *word)
{
    const char *file = lx->in ? lx->in->file : lx->main_file;
    abel_tok t;
    int line = 0;
    if (!strcmp(word, "const")) {
        /* the name as text: a constant already defined reads as its value */
        char name[ABEL_NAME_MAX];
        size_t n = 0;
        skip_space(lx);
        while (ident_char(peekc(lx, 0), n == 0)) {
            int ch = getc_in(lx);
            if (n + 1 < sizeof(name)) name[n++] = (char)ch;
        }
        name[n] = '\0';
        if (!n) {
            lex_error(lx, "@const needs a name");
            return 1;
        }
        ctok(lx, &t);
        if (!(t.type == AT_OP && t.id == AO_ASSIGN)) {
            lex_error(lx, "'=' expected after @const %s", name);
            return 1;
        }
        long v = constant_expression(lx, &t);
        if (!(t.type == AT_OP && t.id == AO_SEMI)) {
            lex_error(lx, "';' expected after @const");
            lx->pending = t;
            lx->have_pending = 1;
        }
        abel_pconst *k = find_const(lx, name);
        if (!k) {
            if (lx->nconsts == lx->capconsts) {
                int cap = lx->capconsts ? lx->capconsts * 2 : 8;
                abel_pconst *grown = realloc(lx->consts, sizeof(*grown) * (size_t)cap);
                if (!grown) return 1;
                lx->consts = grown;
                lx->capconsts = cap;
            }
            k = &lx->consts[lx->nconsts++];
            k->name = strdup(name);
        }
        k->value = v;
        return 1;
    }
    if (!strcmp(word, "if")) {
        long v = constant_expression(lx, &t);
        push_block(lx, block_after(lx, &t, &line), file, line, v != 0);
        return 1;
    }
    if (!strcmp(word, "ifdef") || !strcmp(word, "ifndef")) {
        /* the name as text, so that a macro is not expanded */
        char name[ABEL_NAME_MAX];
        size_t n = 0;
        skip_space(lx);
        while (ident_char(peekc(lx, 0), n == 0)) {
            int ch = getc_in(lx);
            if (n + 1 < sizeof(name)) name[n++] = (char)ch;
        }
        name[n] = '\0';
        int defined = n && (find_macro(lx, name) || find_const(lx, name));
        if (!n) lex_error(lx, "@%s needs a name", word);
        push_block(lx, block(lx, &line), file, line, defined == !strcmp(word, "ifdef"));
        return 1;
    }
    if (!strcmp(word, "ifb") || !strcmp(word, "ifnb") || !strcmp(word, "ifiden") ||
        !strcmp(word, "ifniden")) {
        int n = 0;
        char **args = arguments(lx, &n);
        int test = 0;
        if (!strcmp(word, "ifb") || !strcmp(word, "ifnb"))
            test = n <= 0 || (n == 1 && !args[0][0]);
        else if (n == 2)
            test = !strcmp(args[0], args[1]);
        else
            lex_error(lx, "@%s needs two arguments", word);
        free_args(args, n);
        if (word[2] == 'n') test = !test;
        push_block(lx, block(lx, &line), file, line, test);
        return 1;
    }
    if (!strcmp(word, "include")) {
        ctok(lx, &t);
        if (t.type != AT_STRING) {
            lex_error(lx, "@include needs a file name in quotes");
            return 1;
        }
        char path[4096];
        const char *slash = strrchr(file, '/');
        if (t.str[0] != '/' && slash)
            snprintf(path, sizeof(path), "%.*s/%s", (int)(slash - file), file, t.str);
        else
            snprintf(path, sizeof(path), "%s", t.str);
        size_t len = 0;
        char *text = read_file(path, &len);
        if (!text) text = read_file(t.str, &len);
        if (!text) {
            lex_error(lx, "cannot read the file %s", t.str);
            return 1;
        }
        if (++lx->expansions > MAX_EXPANSIONS) {
            free(text);
            lex_error(lx, "too many expansions (an @include loop?)");
            return 1;
        }
        push_text(lx, text, len, path, 1);
        return 1;
    }
    if (!strcmp(word, "expr")) {
        /* the block, then the value in digits of the current radix */
        char *prefix = NULL;
        skip_space(lx);
        if (peekc(lx, 0) == '{') prefix = block(lx, &line);
        long v = constant_expression(lx, &t);
        if (!(t.type == AT_OP && t.id == AO_SEMI)) {
            lex_error(lx, "';' expected after @expr");
            lx->pending = t;
            lx->have_pending = 1;
        }
        char digits[80], *d = digits + sizeof(digits);
        unsigned long u = v < 0 ? 0UL - (unsigned long)v : (unsigned long)v;
        *--d = '\0';
        do {
            *--d = "0123456789ABCDEF"[u % (unsigned long)lx->radix];
            u /= (unsigned long)lx->radix;
        } while (u);
        if (!prefix && isalpha((unsigned char)*d)) *--d = '0';
        if (v < 0) *--d = '-';
        size_t len = (prefix ? strlen(prefix) : 0) + strlen(d) + 3;
        char *text = malloc(len);
        if (text) {
            snprintf(text, len, " %s%s ", prefix ? prefix : "", d);
            push_copy(lx, text, file, line ? line : (lx->in ? lx->in->line : 0));
        }
        free(text);
        free(prefix);
        return 1;
    }
    if (!strcmp(word, "setsize")) {
        /* the number of elements of a set, as a decimal number */
        ctok(lx, &t);
        long v = set_size(lx, &t, 0);
        if (!(t.type == AT_OP && t.id == AO_SEMI)) {
            lex_error(lx, "';' expected after @setsize");
            lx->pending = t;
            lx->have_pending = 1;
        }
        char text[40];
        snprintf(text, sizeof(text), " ^d%ld ", v);
        push_copy(lx, text, file, lx->in ? lx->in->line : 0);
        return 1;
    }
    if (!strcmp(word, "repeat")) {
        long v = constant_expression(lx, &t);
        char *text = block_after(lx, &t, &line);
        if (text && v > 0 && v <= MAX_EXPANSIONS)
            for (long i = 0; i < v; i++) push_copy(lx, text, file, line);
        free(text);
        return 1;
    }
    if (!strcmp(word, "irp") || !strcmp(word, "irpc")) {
        ctok(lx, &t);
        char dummy[ABEL_NAME_MAX];
        snprintf(dummy, sizeof(dummy), "%s", t.text[0] == '?' ? t.text + 1 : t.text);
        if (t.type != AT_IDENT) lex_error(lx, "@%s needs a dummy argument", word);
        int n = 0;
        char **args = arguments(lx, &n);
        char *text = block(lx, &line);
        char *dummies[1] = {dummy};
        if (text && n > 0) {
            if (!strcmp(word, "irp")) {
                /* pushed last first, so that they are read in order */
                for (int i = n - 1; i >= 0; i--) {
                    char *one = substitute(text, dummies, 1, &args[i], 1);
                    if (one) push_copy(lx, one, file, line);
                    free(one);
                }
            } else {
                for (size_t i = strlen(args[0]); i-- > 0;) {
                    char ch[2] = {args[0][i], '\0'};
                    char *chp = ch;
                    char *one = substitute(text, dummies, 1, &chp, 1);
                    if (one) push_copy(lx, one, file, line);
                    free(one);
                }
            }
        }
        free(text);
        free_args(args, n);
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------ directives */

/* rest of a directive's operand: a number in the current radix (or with a
 * base prefix) and an optional ';' */
static int directive_number(abel_lexer *lx, long *value)
{
    abel_tok t;
    abel_lex_next(lx, &t);
    if (t.type != AT_NUMBER) {
        lex_error(lx, "a number must follow the directive");
        return 0;
    }
    *value = abel_num_small(t.num);
    skip_space(lx);
    if (peekc(lx, 0) == ';') getc_in(lx);
    return 1;
}

static void directive(abel_lexer *lx, abel_tok *tok)
{
    char word[32];
    size_t n = 0;
    while (isalnum(peekc(lx, 0)) || peekc(lx, 0) == '_') {
        int ch = getc_in(lx);
        if (n + 1 < sizeof(word)) word[n++] = (char)tolower(ch);
    }
    word[n] = '\0';
    (void)tok;
    if (!strcmp(word, "alternate")) { lx->alternate = 1; return; }
    if (!strcmp(word, "standard")) { lx->alternate = 0; return; }
    if (!strcmp(word, "dcset")) { lx->dcset = 1; return; }
    if (!strcmp(word, "onset")) { lx->dcset = 0; return; }
    if (!strcmp(word, "dcstate") || !strcmp(word, "page")) return;
    if (!strcmp(word, "radix")) {
        long v = 0;
        if (directive_number(lx, &v)) {
            if (v == 2 || v == 8 || v == 10 || v == 16) lx->radix = (int)v;
            else lex_error(lx, "@radix needs 2, 8, 10 or 16");
        }
        return;
    }
    if (!strcmp(word, "carry")) {
        long v = 0;
        if (directive_number(lx, &v)) {
            if (v >= 0 && v <= 128) lx->carry = (int)v;
            else lex_error(lx, "@carry needs a number of bits from 0 to 128");
        }
        return;
    }
    if (!strcmp(word, "message")) {
        abel_tok t;
        abel_lex_next(lx, &t);
        if (t.type == AT_STRING) fprintf(lx->msg, "%s\n", t.str);
        else lex_error(lx, "@message needs a string");
        skip_space(lx);
        if (peekc(lx, 0) == ';') getc_in(lx);
        return;
    }
    if (!strcmp(word, "exit")) {
        lex_error(lx, "@exit stops the compilation");
        while (lx->in) pop_input(lx);
        return;
    }
    if (text_directive(lx, word)) return;
    if (!n) lex_error(lx, "a directive name must follow '@'");
    else lex_error(lx, "the directive @%s is not supported", word);
}
