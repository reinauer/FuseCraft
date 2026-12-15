/* SPDX-License-Identifier: BSD-2-Clause
 * ABEL-HDL lexer: comments, numbers in any radix, strings, special
 * constants, keywords and operators, and the directives that change how
 * the following text is read (@alternate, @radix, @dcset, ...).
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

struct abel_lexer {
    abel_input *in;
    abel_input *retired;        /* finished inputs: their names stay valid */
    FILE *msg;
    char *main_file;
    char *str;                  /* the last string token */
    int radix;
    int alternate;
    int dcset;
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
int abel_lex_errors(const abel_lexer *lx) { return lx->errors; }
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

static void set_op(abel_tok *tok, int id, const char *text)
{
    tok->type = AT_OP;
    tok->id = id;
    snprintf(tok->text, sizeof(tok->text), "%s", text);
}

void abel_lex_next(abel_lexer *lx, abel_tok *tok)
{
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
        directive_number(lx, &v);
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
    if (!n) lex_error(lx, "a directive name must follow '@'");
    else lex_error(lx, "the directive @%s is not supported", word);
}
