/* SPDX-License-Identifier: BSD-2-Clause
 * palasm.c - PALASM input.
 *
 * A PALASM design (.pds) is translated into CUPL source, which the
 * compiler phases then read in place of a .pld file, as they do for the
 * RTL inputs.  The translation keeps PALASM's meaning of polarity: a
 * slash in the pin list says the pin is active low (CUPL's "PIN n = !X"),
 * and a slash on the left side of an equation complements the signal
 * ("!X = ..."), so an output whose two polarities agree is active high.
 *
 * Supported: the TITLE, PATTERN, REVISION, AUTHOR, COMPANY and DATE
 * header, CHIP, the pin list after CHIP or PIN and NODE declarations,
 * and the EQUATIONS section with "=", ":=", .TRST, .CLKF, .RSTF, .SETF,
 * GLOBAL and the operators / * + :+: :*:.
 */
#include "platform.h"
#include "cupl_phases.h"
#include "devlib.h"
#include "locate.h"
#include "strutil.h"
#include "palasm_input.h"

#include <ctype.h>
#include <errno.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#define PAL_SOURCE_MAX (4u * 1024u * 1024u)
#define PAL_NAME_MAX 32         /* CUPL takes names of up to 31 characters */
#define PAL_PIN_MAX 4096        /* pin and node numbers of the device */

/* compiler pin types and node functions of the device library */
enum {
    PIN_TYPE_GROUND = 2, PIN_TYPE_SUPPLY = 3, PIN_TYPE_NEGATIVE_SUPPLY = 4,
    PIN_TYPE_CLOCK = 5, PIN_TYPE_ENABLE = 9, PIN_TYPE_CLOCK_INPUT = 12,
    PIN_TYPE_NOT_CONNECTED = 19
};
enum { ALTERNATIVE_USES_OE = 2, ALTERNATIVE_ALWAYS = 4 };
enum {
    FN_D = 1, FN_OE = 2, FN_SP = 3, FN_AP = 5, FN_SR = 6, FN_AR = 7, FN_CK = 15,
    FN_D_SPECIAL = 21
};

typedef struct {
    char name[PAL_NAME_MAX];        /* as written, in upper case */
    char cupl[PAL_NAME_MAX + 8];    /* the name in the CUPL source */
    int pin;                        /* pin or node number */
    int node;                       /* a buried node */
    int inverted;                   /* active low: "/" where it is declared */
    int line;
    int registered;                 /* has a ":=" equation, or a register anyway */
    int global;                     /* GLOBAL: the shared reset and preset */
    int defined;                    /* has a "=" or ":=" equation */
    int used;                       /* appears in an expression */
    int controlled;                 /* has a functional equation */
    int declared_registered;        /* REGISTERED in its PIN or NODE declaration */
    int declared_combinatorial;     /* COMBINATORIAL in its declaration */
} pal_signal_t;

enum { E_VAR, E_CONST, E_NOT, E_AND, E_OR, E_XOR, E_XNOR };

typedef struct pal_expr {
    int op;
    int value;                      /* signal index or constant */
    struct pal_expr *a, *b;
} pal_expr_t;

enum { EQ_COMB, EQ_REG, EQ_TRST, EQ_CLKF, EQ_RSTF, EQ_SETF };

typedef struct {
    int signal, inverted, kind, line, col;
    pal_expr_t *expr;
    pal_expr_t *cond;               /* the IF or CASE branch, or NULL */
} pal_equation_t;

enum {
    T_END, T_IDENT, T_ASSIGN, T_REG, T_AND, T_OR, T_XOR, T_XNOR, T_NOT,
    T_LP, T_RP, T_DOT, T_NUMBER, T_LB, T_RB, T_COMMA, T_RANGE, T_COLON, T_ARROW
};

typedef struct {
    int type, line, col;
    char text[PAL_NAME_MAX];
} pal_token_t;

typedef struct {
    char name[DL_ENTRY_NAME_SIZE + 1];
    int pins, ground, supply, nodes;
    int fitter;                     /* the device is fitted by a fitter */
    uint8_t *clock, *enable;        /* per pin: a dedicated clock / enable */
    uint8_t *usable;                /* per pin: has a function (not a supply pin) */
    uint64_t *functions;            /* per pin or node: node functions */
    char alternative[8][21];        /* the modes the compiler chooses from */
    uint8_t condition[8];
    int alternatives;
} pal_device_t;

typedef struct {
    const char *path;
    FILE *err;
    jmp_buf fail;
    int warnings;
    char *text;                     /* the source */
    char *header[6];                /* TITLE PATTERN REVISION AUTHOR COMPANY DATE */
    char chip[64], chip_device[64];
    int chip_line;
    pal_signal_t *signals;
    int nsignals, signals_cap;
    pal_equation_t *equations;
    int nequations, equations_cap;
    pal_token_t *tokens;
    int ntokens, tokens_cap, pos;
    void **blocks;                  /* allocations freed at the end */
    int nblocks, blocks_cap;
    pal_device_t device;
    int simulation_line;
    const char *selected;           /* the device given on the command line */
    int listed;                     /* names in the pin list, 0 for PIN declarations */
    int in_condition;               /* parsing the condition of IF: '=' compares */
    struct pal_condition { char name[PAL_NAME_MAX]; pal_expr_t *expr; } *conditions;
    int nconditions, conditions_cap;
    int conditions_start, conditions_end;   /* tokens of the CONDITIONS section */
    struct pal_state *states;
    int nstates, states_cap;
    int mealy, have_state, state_line;
    int state_first;                /* the line of a STATE segment before EQUATIONS */
    int state_bit[64], nstate_bits;
    int start_true[64], nstart_true;  /* registers true after power-up */
    int default_branch;             /* a state, or one of the DEFAULT_* below */
    const pal_token_t *default_token;
    int start_state, start_line;
    struct pal_string { char name[PAL_NAME_MAX]; char *text; int line; } *strings;
    int nstrings, strings_cap;
    const char *complement;         /* outputs to write complemented, or NULL */
    int complemented;
    char complemented_names[1024];  /* "Y, Z" */
} pal_t;

static const char *const k_header_keys[6] = {
    "TITLE", "PATTERN", "REVISION", "AUTHOR", "COMPANY", "DATE"
};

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

static void diag(pal_t *p, const char *severity, int line, int col,
                 const char *fmt, va_list ap)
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
static void fail_at(pal_t *p, int line, int col, const char *fmt, ...)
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
static void warn_at(pal_t *p, int line, int col, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    diag(p, "warning", line, col, fmt, ap);
    va_end(ap);
    p->warnings++;
}

static void *pal_alloc(pal_t *p, size_t size)
{
    if (p->nblocks == p->blocks_cap) {
        int cap = p->blocks_cap ? p->blocks_cap * 2 : 64;
        void **blocks = realloc(p->blocks, (size_t)cap * sizeof(*blocks));
        if (!blocks) fail_at(p, 0, 0, "out of memory");
        p->blocks = blocks;
        p->blocks_cap = cap;
    }
    void *block = calloc(1, size ? size : 1);
    if (!block) fail_at(p, 0, 0, "out of memory");
    p->blocks[p->nblocks++] = block;
    return block;
}

/* Grow an array of `*cap` elements of `size` bytes to hold one more. */
static void *grow(pal_t *p, void *array, int count, int *cap, size_t size)
{
    if (count < *cap) return array;
    int newcap = *cap ? *cap * 2 : 32;
    void *grown = realloc(array, (size_t)newcap * size);
    if (!grown) fail_at(p, 0, 0, "out of memory");
    *cap = newcap;
    return grown;
}

static char *dup_text(pal_t *p, const char *text, size_t length)
{
    char *copy = pal_alloc(p, length + 1);
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

static void upper(char *s)
{
    for (; *s; s++) *s = (char)toupper((unsigned char)*s);
}

static int name_char(int c)
{
    return c < 128 && (isalnum(c) || c == '_');
}

/* ---------------------------------------------------------------------- */
/* The device library                                                     */

static void load_device(pal_t *p, const char *library, const char *name, int line,
                        pal_device_t *d)
{
    uint8_t header[DL_HEADER_SIZE], entry[DL_ENTRY_SIZE];
    FILE *fp = fopen(library, "rb");
    if (!fp) fail_at(p, 0, 0, "cannot open the device library '%s'", library);
    if (dl_read_header(fp, header) != DL_OK) {
        fclose(fp);
        fail_at(p, 0, 0, "'%s' is not a device library", library);
    }
    if (!dl_find_device(fp, name, DL_IGNORE_CASE, entry)) {
        fclose(fp);
        fail_at(p, line, 0, "device '%s' is not in the library", name);
    }
    uint32_t size = dl_image_size(entry);
    if (size < DL_SECTIONS * DL_SECTION_HEADER_SIZE || size >= DL_MAX_IMAGE_SIZE) {
        fclose(fp);
        fail_at(p, 0, 0, "invalid device library image of '%s'", name);
    }
    uint8_t *image = pal_alloc(p, size);
    int ok = dl_seek_image(fp, entry) && dl_read_device_image(fp, entry, image, size) == size;
    fclose(fp);
    if (!ok) fail_at(p, 0, 0, "cannot read the device library image of '%s'", name);
    memcpy(d->name, entry, DL_ENTRY_NAME_SIZE);
    d->name[DL_ENTRY_NAME_SIZE] = '\0';
    for (char *c = d->name; *c; c++) *c = (char)tolower((unsigned char)*c);

    const uint8_t *section[DL_SECTIONS];
    unsigned count[DL_SECTIONS], stride[DL_SECTIONS];
    for (unsigned i = 3; i < DL_SECTIONS; i++) {
        const uint8_t *s = image + i * DL_SECTION_HEADER_SIZE;
        uint32_t offset = rd32(s + 8);
        count[i] = rd16(s + 4);
        stride[i] = rd16(s + 6);
        if (offset > size || (count[i] &&
            (!stride[i] || (uint64_t)count[i] * stride[i] > size - offset)))
            fail_at(p, 0, 0, "invalid device library section in '%s'", name);
        section[i] = image + offset;
    }
    if (count[3] != 1 || stride[3] < 80 || (count[6] && stride[6] < 6) ||
        (count[7] && stride[7] < 5))
        fail_at(p, 0, 0, "unsupported device library layout of '%s'", name);
    const uint8_t *info = section[3];
    d->pins = info[8];
    d->ground = info[2];
    d->supply = info[3];
    d->nodes = (int)rd16(info + 12);
    d->fitter = info[67] != 0;
    int limit = d->pins + d->nodes;
    if (d->pins <= 0 || limit >= PAL_PIN_MAX)
        fail_at(p, 0, 0, "unsupported pin count of '%s'", name);
    d->clock = pal_alloc(p, (size_t)limit + 1);
    d->enable = pal_alloc(p, (size_t)limit + 1);
    d->usable = pal_alloc(p, (size_t)limit + 1);
    d->functions = pal_alloc(p, ((size_t)limit + 1) * sizeof(uint64_t));
    for (unsigned i = 0; i < count[6]; i++) {
        const uint8_t *r = section[6] + (size_t)i * stride[6];
        unsigned pin = rd16(r + 2);
        if (pin < 1 || pin > (unsigned)limit) continue;
        if (r[5] == PIN_TYPE_CLOCK || r[5] == PIN_TYPE_CLOCK_INPUT) d->clock[pin] = 1;
        if (r[5] == PIN_TYPE_ENABLE) d->enable[pin] = 1;
        if (r[5] != PIN_TYPE_GROUND && r[5] != PIN_TYPE_SUPPLY &&
            r[5] != PIN_TYPE_NEGATIVE_SUPPLY && r[5] != PIN_TYPE_NOT_CONNECTED) d->usable[pin] = 1;
    }
    if (stride[12] >= 22)
        for (unsigned i = 0; i < count[12] && d->alternatives < 8; i++) {
            const uint8_t *r = section[12] + (size_t)i * stride[12];
            memcpy(d->alternative[d->alternatives], r, 20);
            d->alternative[d->alternatives][20] = '\0';
            d->condition[d->alternatives++] = r[20];
        }
    for (unsigned i = 0; i < count[7]; i++) {
        const uint8_t *r = section[7] + (size_t)i * stride[7];
        unsigned pin = rd16(r + 2);
        if (pin < 1 || pin > (unsigned)limit || r[4] >= 64) continue;
        d->functions[pin] |= UINT64_C(1) << r[4];
    }
}

static int device_exists(const char *library, const char *name)
{
    uint8_t header[DL_HEADER_SIZE], entry[DL_ENTRY_SIZE];
    FILE *fp = fopen(library, "rb");
    if (!fp) return 0;
    int found = dl_read_header(fp, header) == DL_OK &&
                dl_find_device(fp, name, DL_IGNORE_CASE, entry);
    fclose(fp);
    return found;
}

/* The device a CHIP line names: the CUPL name itself, or a PALASM part
 * number such as PAL16R4A-2, AmPAL22V10 or GAL16V8B. */
static int map_device(const char *library, const char *chip, char *out, size_t size)
{
    static const struct { const char *prefix, *replacement; } k_prefixes[] = {
        { "PAL10H20", "P1020" }, { "PAL16V8", "G16V8" }, { "PAL20V8", "G20V8" },
        { "N85C22V10", "P22V10LCC" }, { "85C22V10", "P22V10" }, { "AMPAL", "P" },
        { "TIBPAL", "P" }, { "MMIPAL", "P" }, { "PALCE16V8", "G16V8" },
        { "PALCE20V8", "G20V8" }, { "PALCE", "P" }, { "PALC", "P" }, { "PAL", "P" },
        { "GAL", "G" }, { "ATF16V8", "G16V8" }, { "ATF20V8", "G20V8" },
        { "ATF22V10", "G22V10" }, { "PEEL", "P" }
    };
    char name[64];
    if (strlen(chip) >= sizeof(name)) return 0;
    strcpy(name, chip);
    upper(name);
    if (strlen(name) < size && device_exists(library, name)) {
        strcpy(out, name);
        return 1;
    }
    name[strcspn(name, "-/")] = '\0';
    /* a bare architecture: 16V8, 22V10 */
    if (isdigit((unsigned char)name[0])) {
        for (const char *prefix = "GP"; *prefix; prefix++) {
            char candidate[96];
            snprintf(candidate, sizeof(candidate), "%c%s", *prefix, name);
            if (strlen(candidate) < size && device_exists(library, candidate)) {
                strcpy(out, candidate);
                return 1;
            }
        }
    }
    for (size_t i = 0; i < sizeof(k_prefixes) / sizeof(k_prefixes[0]); i++) {
        size_t n = strlen(k_prefixes[i].prefix);
        if (strncmp(name, k_prefixes[i].prefix, n) != 0) continue;
        char candidate[96];
        snprintf(candidate, sizeof(candidate), "%s%s", k_prefixes[i].replacement, name + n);
        /* drop speed and power grades: PAL16L8A, GAL22V10D, PAL16R8AL */
        for (size_t len = strlen(candidate); len >= 3; len--) {
            candidate[len] = '\0';
            if (len < size && device_exists(library, candidate)) {
                strcpy(out, candidate);
                return 1;
            }
            if (!isalpha((unsigned char)candidate[len - 1])) break;
        }
        break;
    }
    return 0;
}

/* ---------------------------------------------------------------------- */
/* Signals                                                                */

static int find_signal(const pal_t *p, const char *name)
{
    for (int i = 0; i < p->nsignals; i++)
        if (strcmp(p->signals[i].name, name) == 0) return i;
    return -1;
}

static int is_power(const char *name)
{
    return strcmp(name, "VCC") == 0 || strcmp(name, "GND") == 0;
}

/* a supply pin in a pin list: GND, VCC, or VCC1, GND2 ... of parts with
 * several supply pins */
static int is_power_pin(const char *name)
{
    if (strncasecmp(name, "VCC", 3) != 0 && strncasecmp(name, "GND", 3) != 0) return 0;
    for (const char *c = name + 3; *c; c++)
        if (!isdigit((unsigned char)*c)) return 0;
    return 1;
}

static void check_name(pal_t *p, const char *name, int line, int col)
{
    size_t length = strcspn(name, "[");
    if (!length) fail_at(p, line, col, "a signal name is missing");
    if (length >= PAL_NAME_MAX)
        fail_at(p, line, col, "the signal name '%s' is longer than %d characters",
                name, PAL_NAME_MAX - 1);
    for (const char *c = name; c < name + length; c++)
        if (!name_char((unsigned char)*c))
            fail_at(p, line, col, "'%s' is not a valid signal name", name);
}

/* "D[3]": the name of one bit of a vector */
static void element_name(pal_t *p, char *out, const char *base, int index, int line, int col)
{
    int n = snprintf(out, PAL_NAME_MAX, "%s[%d]", base, index);
    if (n < 0 || n >= PAL_NAME_MAX)
        fail_at(p, line, col, "the signal name '%s[%d]' is longer than %d characters",
                base, index, PAL_NAME_MAX - 1);
}

/* Indices of a vector: "3..0", "0..3", "7,5,1..0".  Returns the count. */
static int parse_index_list(pal_t *p, const char *text, int *out, int max, int line, int col)
{
    int count = 0;
    const char *c = text;
    for (;;) {
        char *end;
        long first = strtol(c, &end, 10);
        if (end == c || first < 0 || first > 9999)
            fail_at(p, line, col, "'%s' is not a list of numbers", text);
        long last = first;
        c = end;
        if (c[0] == '.' && c[1] == '.') {
            last = strtol(c + 2, &end, 10);
            if (end == c + 2 || last < 0 || last > 9999)
                fail_at(p, line, col, "'%s' is not a list of numbers", text);
            c = end;
        }
        for (long i = first;; i += first <= last ? 1 : -1) {
            if (count == max) fail_at(p, line, col, "'%s' has more than %d entries", text, max);
            out[count++] = (int)i;
            if (i == last) break;
        }
        if (*c == '\0') return count;
        if (*c != ',') fail_at(p, line, col, "'%s' is not a list of numbers", text);
        c++;
    }
}

static void add_signal(pal_t *p, const char *written, int pin, int node, int line, int col)
{
    int inverted = written[0] == '/';
    const char *name = written + inverted;
    char upper_name[PAL_NAME_MAX];
    check_name(p, name, line, col);
    if (strlen(name) >= sizeof(upper_name))
        fail_at(p, line, col, "the signal name '%s' is longer than %d characters", name,
                PAL_NAME_MAX - 1);
    strcpy(upper_name, name);
    upper(upper_name);
    if (is_power(upper_name))
        fail_at(p, line, col, "%s cannot be declared on pin %d", upper_name, pin);
    int other = find_signal(p, upper_name);
    if (other >= 0)
        fail_at(p, line, col, "'%s' is declared twice (line %d)", upper_name, p->signals[other].line);
    for (int i = 0; i < p->nsignals; i++)
        if (p->signals[i].pin == pin && p->signals[i].node == node)
            fail_at(p, line, col, "%s %d is declared twice ('%s' and '%s')",
                    node ? "node" : "pin", pin, p->signals[i].name, upper_name);
    p->signals = grow(p, p->signals, p->nsignals, &p->signals_cap, sizeof(*p->signals));
    pal_signal_t *s = &p->signals[p->nsignals++];
    memset(s, 0, sizeof(*s));
    strcpy(s->name, upper_name);
    s->pin = pin;
    s->node = node;
    s->inverted = inverted;
    s->line = line;
}

/* A GND or VCC entry: kept with a negative position for check_pins */
static void add_power(pal_t *p, const char *name, int pin, int line)
{
    p->signals = grow(p, p->signals, p->nsignals, &p->signals_cap, sizeof(*p->signals));
    pal_signal_t *s = &p->signals[p->nsignals++];
    memset(s, 0, sizeof(*s));
    fusecraft_strcpy_trunc(s->name, sizeof(s->name), name);
    upper(s->name);
    s->pin = -pin;
    s->line = line;
}

static int is_mach(const char *device)
{
    return strncasecmp(device, "MACH", 4) == 0;
}

/* CUPL names: the PALASM name, unless it is a CUPL keyword */
static int cupl_name_taken(const pal_t *p, int self, const char *name)
{
    for (int i = 0; i < p->nsignals; i++) {
        if (i == self) continue;
        if (strcmp(p->signals[i].name, name) == 0) return 1;
        if (i < self && strcmp(p->signals[i].cupl, name) == 0) return 1;
    }
    return 0;
}

static void assign_cupl_names(pal_t *p)
{
    for (int i = 0; i < p->nsignals; i++) {
        pal_signal_t *s = &p->signals[i];
        strcpy(s->cupl, s->name);
        char *bracket = strchr(s->cupl, '[');
        if (bracket) {
            /* D[3] is D3 in CUPL, or D3_ if a signal is called D3 */
            char *close = strchr(bracket, ']');
            if (close) *close = '\0';
            memmove(bracket, bracket + 1, strlen(bracket + 1) + 1);
            while (cupl_name_taken(p, i, s->cupl)) {
                size_t n = strlen(s->cupl);
                if (n + 2 > sizeof(s->cupl)) fail_at(p, s->line, 0, "cannot rename '%s'", s->name);
                s->cupl[n] = '_';
                s->cupl[n + 1] = '\0';
            }
        }
        int reserved = 0;
        for (size_t k = 0; k < sizeof(k_cupl_reserved) / sizeof(k_cupl_reserved[0]); k++)
            if (strcmp(s->name, k_cupl_reserved[k]) == 0) reserved = 1;
        if (!reserved || s->global) continue;
        for (;;) {
            size_t n = strlen(s->cupl);
            if (n + 2 > sizeof(s->cupl)) fail_at(p, s->line, 0, "cannot rename '%s'", s->name);
            s->cupl[n] = '_';
            s->cupl[n + 1] = '\0';
            if (find_signal(p, s->cupl) < 0) break;
        }
        warn_at(p, s->line, 0, "'%s' is a CUPL keyword; the signal is called '%s' in the CUPL source",
                s->name, s->cupl);
    }
}

/* ---------------------------------------------------------------------- */
/* Declarations                                                           */

/* the next whitespace-separated word of *cursor, or NULL */
static char *next_word(char **cursor, int *col, const char *line_start)
{
    char *s = *cursor;
    while (*s && isspace((unsigned char)*s)) s++;
    if (!*s) { *cursor = s; return NULL; }
    char *word = s;
    while (*s && !isspace((unsigned char)*s)) s++;
    if (*s) *s++ = '\0';
    *cursor = s;
    *col = (int)(word - line_start) + 1;
    return word;
}

static int parse_number(const char *text, int *value)
{
    if (!*text) return 0;
    long n = 0;
    for (const char *c = text; *c; c++) {
        if (!isdigit((unsigned char)*c) || n > 100000) return 0;
        n = n * 10 + (*c - '0');
    }
    *value = (int)n;
    return 1;
}

typedef struct {
    char *name;
    int line, col;
} pal_listed_t;

static void parse_pin_declaration(pal_t *p, char *rest, int line, const char *line_start, int node)
{
    int col = 0, number;
    const char *keyword = node ? "NODE" : "PIN";
    int first_signal = p->nsignals;
    char *field = next_word(&rest, &col, line_start);
    if (!field) fail_at(p, line, 0, "%s needs a number and a name", keyword);
    if (strcmp(field, "?") == 0)
        fail_at(p, line, col, "%s ? leaves the location to a fitter; give the %s number",
                keyword, node ? "node" : "pin");
    int name_col;
    char *name = next_word(&rest, &name_col, line_start);
    if (strpbrk(field, ",.")) {
        /* PIN 2..4 D[2..0], PIN 17,16,14..12 S[4..0] */
        int numbers[64], indices[64];
        int count = parse_index_list(p, field, numbers, 64, line, col);
        if (!name) fail_at(p, line, 0, "%s %s needs a name", keyword, field);
        int inverted = name[0] == '/';
        char *open = strchr(name, '[');
        char *close = open ? strchr(open, ']') : NULL;
        if (!open || !close || close[1])
            fail_at(p, line, name_col, "%s %s needs a vector such as %s[%d..0]", keyword, field,
                    name + inverted, count - 1);
        *open = *close = '\0';
        int bits = parse_index_list(p, open + 1, indices, 64, line, name_col);
        if (bits != count)
            fail_at(p, line, name_col, "%d %s numbers for %d bits of %s", count,
                    node ? "node" : "pin", bits, name + inverted);
        for (int i = 0; i < count; i++) {
            if (numbers[i] < 1)
                fail_at(p, line, col, "'%d' is not a %s number", numbers[i], node ? "node" : "pin");
            char element[PAL_NAME_MAX + 1];
            element[0] = '/';
            element_name(p, element + inverted, name + inverted, indices[i], line, name_col);
            add_signal(p, element, numbers[i], node, line, name_col);
        }
    } else {
        if (!parse_number(field, &number) || number < 1)
            fail_at(p, line, col, "'%s' is not a %s number", field, node ? "node" : "pin");
        if (!name) fail_at(p, line, 0, "%s %d needs a name", keyword, number);
        if (!node && is_power_pin(name)) {
            add_power(p, name, number, line);
            return;
        }
        if (!strcasecmp(name, "NC")) return;
        char *open = strchr(name, '[');
        if (open) {
            /* PIN 3 D[0] */
            int index;
            char *close = strchr(open, ']');
            if (!close || close[1] || (*close = '\0', !parse_number(open + 1, &index)))
                fail_at(p, line, name_col, "%s %d names one signal, not '%s'", keyword, number, name);
            *open = '\0';
            char element[PAL_NAME_MAX + 1];
            int inverted = name[0] == '/';
            element[0] = '/';
            element_name(p, element + inverted, name + inverted, index, line, name_col);
            add_signal(p, element, number, node, line, name_col);
        } else {
            add_signal(p, name, number, node, line, name_col);
        }
    }
    static const char *const k_storage[] = {
        "COMBINATORIAL", "COMB", "REGISTERED", "REG", "LATCHED", "LAT", "INPUT", "OUTPUT", "IO"
    };
    char *word;
    while ((word = next_word(&rest, &col, line_start)) != NULL) {
        upper(word);
        if (strcmp(word, "REGISTERED") == 0 || strcmp(word, "REG") == 0)
            for (int i = first_signal; i < p->nsignals; i++) p->signals[i].declared_registered = 1;
        if (strcmp(word, "COMBINATORIAL") == 0 || strcmp(word, "COMB") == 0)
            for (int i = first_signal; i < p->nsignals; i++) p->signals[i].declared_combinatorial = 1;
        int known = 0;
        for (size_t i = 0; i < sizeof(k_storage) / sizeof(k_storage[0]); i++)
            if (strcmp(word, k_storage[i]) == 0) known = 1;
        if (!known) warn_at(p, line, col, "'%s' in the %s declaration is ignored", word, keyword);
    }
}

static int find_string(const pal_t *p, const char *name)
{
    for (int i = 0; i < p->nstrings; i++)
        if (strcasecmp(p->strings[i].name, name) == 0) return i;
    return -1;
}

/* STRING name 'text': the text stands for the name in the equations and
 * the simulation */
static void parse_string(pal_t *p, char *rest, int line, const char *line_start)
{
    int col;
    char *name = next_word(&rest, &col, line_start);
    if (!name) fail_at(p, line, 0, "STRING needs a name and a quoted text");
    while (*rest && isspace((unsigned char)*rest)) rest++;
    char *open = rest;
    char *close = *open == '\'' ? strchr(open + 1, '\'') : NULL;
    if (!close)
        fail_at(p, line, (int)(open - line_start) + 1, "STRING %s needs its text in single quotes", name);
    for (char *c = close + 1; *c; c++)
        if (!isspace((unsigned char)*c))
            fail_at(p, line, (int)(c - line_start) + 1, "unexpected text after STRING %s", name);
    check_name(p, name, line, col);
    if (strchr(name, '[')) fail_at(p, line, col, "'%s' is not a valid STRING name", name);
    int other = find_string(p, name);
    if (other >= 0)
        fail_at(p, line, col, "STRING %s is declared twice (line %d)", name, p->strings[other].line);
    p->strings = grow(p, p->strings, p->nstrings, &p->strings_cap, sizeof(*p->strings));
    struct pal_string *str = &p->strings[p->nstrings++];
    /* check_name() limits the name to PAL_NAME_MAX - 1 characters */
    fusecraft_strcpy_trunc(str->name, sizeof(str->name), name);
    upper(str->name);
    str->text = dup_text(p, open + 1, (size_t)(close - open - 1));
    str->line = line;
}

static void parse_declarations(pal_t *p, int *first_equation_line)
{
    pal_listed_t *listed = NULL;
    int nlisted = 0, listed_cap = 0;
    int line = 0, in_equations = 0, declared_pins = 0;
    char *cursor = p->text;
    int have_chip = 0;
    *first_equation_line = 0;

    /* A design without CHIP is in the older format without keywords. */
    for (char *c = p->text; *c; ) {
        char *end = c + strcspn(c, "\n");
        char *s = c;
        while (s < end && isspace((unsigned char)*s)) s++;
        if (end - s >= 4 && strncasecmp(s, "CHIP", 4) == 0 &&
            (end - s == 4 || isspace((unsigned char)s[4]))) have_chip = 1;
        c = *end ? end + 1 : end;
    }
    if (!have_chip)
        fail_at(p, 0, 0, "there is no CHIP line; designs without the PALASM keywords "
                "(TITLE, CHIP, EQUATIONS) are not supported");

    have_chip = 0;
    while (*cursor && !in_equations) {
        char *line_start = cursor;
        char *end = cursor + strcspn(cursor, "\n");
        char *next = *end ? end + 1 : end;
        *end = '\0';
        line++;
        char *comment = strchr(line_start, ';');
        if (comment) *comment = '\0';
        char *rest = line_start;
        int col, c3_unused;
        char *word = next_word(&rest, &col, line_start);
        cursor = next;
        if (!word) continue;
        char key[16];
        fusecraft_strcpy_trunc(key, sizeof(key), word);
        upper(key);
        size_t key_length = strlen(key);
        if (key_length > 1 && key[key_length - 1] == ':') key[key_length - 1] = '\0';  /* TITLE: */
        if (strcmp(key, "AUTHORS") == 0) strcpy(key, "AUTHOR");
        int header = -1;
        for (int i = 0; i < 6; i++)
            if (strcmp(key, k_header_keys[i]) == 0) header = i;
        if (header >= 0) {
            while (*rest && isspace((unsigned char)*rest)) rest++;
            size_t length = strlen(rest);
            while (length && isspace((unsigned char)rest[length - 1])) length--;
            if (p->header[header])
                warn_at(p, line, col, "a second %s line is ignored", k_header_keys[header]);
            else
                p->header[header] = dup_text(p, rest, length);
        } else if (strcmp(key, "CHIP") == 0) {
            if (have_chip) fail_at(p, line, col, "a second CHIP line");
            int c1, c2, c3;
            char *chip = next_word(&rest, &c1, line_start);
            char *device = next_word(&rest, &c2, line_start);
            if (!chip || !device || next_word(&rest, &c3, line_start))
                fail_at(p, line, col, "CHIP needs a design name and a device: CHIP <name> <device>");
            fusecraft_strcpy_trunc(p->chip, sizeof(p->chip), chip);
            if (strlen(device) >= sizeof(p->chip_device))
                fail_at(p, line, c2, "the device name is too long");
            strcpy(p->chip_device, device);
            p->chip_line = line;
            have_chip = 1;
            if (is_mach(device) && (!p->selected || is_mach(p->selected)))
                fail_at(p, line, c2, "'%s' is a MACH device: a .pds file for a MACH device is a "
                        "MachXL design, which machxl from OpenMACHXL compiles", device);
        } else if (strcmp(key, "PIN") == 0 || strcmp(key, "NODE") == 0) {
            if (!have_chip) fail_at(p, line, col, "%s before the CHIP line", key);
            if (nlisted) fail_at(p, line, col, "%s declarations after a pin list", key);
            parse_pin_declaration(p, rest, line, line_start, key[0] == 'N');
            declared_pins = 1;
        } else if (strcmp(key, "EQUATIONS") == 0) {
            in_equations = 1;
            *first_equation_line = line + 1;
            if (next_word(&rest, &col, line_start))
                fail_at(p, line, col, "EQUATIONS stands on a line of its own");
        } else if (strcmp(key, "SIGNATURE") == 0) {
            warn_at(p, line, col, "the SIGNATURE is not written to the JEDEC file");
        } else if (strcmp(key, "STRING") == 0) {
            parse_string(p, rest, line, line_start);
        } else if (strcmp(key, "GROUP") == 0) {
            fail_at(p, line, col, "%s declarations are not supported", key);
        } else if (strcmp(key, "SIMULATION") == 0) {
            fail_at(p, line, col, "SIMULATION before EQUATIONS");
        } else if (strcmp(key, "STATE") == 0 && !next_word(&rest, &c3_unused, line_start)) {
            /* a STATE segment without EQUATIONS before it */
            in_equations = 1;
            *first_equation_line = line + 1;
            p->state_first = line;
        } else if (!have_chip) {
            fail_at(p, line, col, "'%s' before the CHIP line", word);
        } else {
            if (declared_pins) fail_at(p, line, col, "a pin list after PIN declarations");
            /* the pin list: one name per pin, in pin order */
            for (; word; word = next_word(&rest, &col, line_start)) {
                listed = grow(p, listed, nlisted, &listed_cap, sizeof(*listed));
                listed[nlisted].name = word;
                listed[nlisted].line = line;
                listed[nlisted].col = col;
                nlisted++;
            }
        }
    }
    if (!have_chip) { free(listed); fail_at(p, 0, 0, "there is no CHIP line"); }
    if (!in_equations) { free(listed); fail_at(p, 0, 0, "there is no EQUATIONS section"); }
    p->text = cursor;               /* the equations and what follows them */
    p->listed = nlisted;
    if (nlisted) {
        /* the pin list: names at their positions, power pins as negative
         * positions for check_pins */
        for (int i = 0; i < nlisted; i++) {
            char upper_name[PAL_NAME_MAX + 1];
            const char *name = listed[i].name;
            fusecraft_strcpy_trunc(upper_name, sizeof(upper_name), name);
            upper(upper_name);
            if (strcmp(upper_name, "NC") == 0 || is_power_pin(upper_name)) {
                if (is_power_pin(upper_name)) add_power(p, upper_name, i + 1, listed[i].line);
                continue;
            }
            add_signal(p, name, i + 1, 0, listed[i].line, listed[i].col);
        }
    }
    free(listed);
}

/* Check the pins against the device and drop the power pin entries. */
static void check_pins(pal_t *p, int listed)
{
    pal_device_t *d = &p->device;
    int kept = 0, supplies = 0;
    for (int i = 0; i < p->nsignals; i++) if (p->signals[i].pin < 0) supplies++;
    for (int i = 0; listed && i < p->nsignals; i++) {
        /* GLOBAL after the last pin is the shared reset and preset; the
         * buried registers that follow it are the device's nodes */
        int at = p->signals[i].pin;
        if (strcmp(p->signals[i].name, "GLOBAL") != 0 || at <= d->pins) continue;
        for (int j = 0; j < p->nsignals; j++)
            if (p->signals[j].pin > at) p->signals[j].pin--;
        p->signals[i].pin = d->pins + 1;
        p->signals[i].global = p->signals[i].node = 1;
        listed--;
        break;
    }
    int skipped = (d->ground > 0) + (d->supply > 0);
    if (listed && !supplies && skipped && listed == d->pins - skipped) {
        /* a pin list without the supply pins */
        for (int i = 0; i < p->nsignals; i++) {
            pal_signal_t *s = &p->signals[i];
            int pin = 0;
            for (int position = 0; position < s->pin; ) {
                pin++;
                if (pin != d->ground && pin != d->supply) position++;
            }
            s->pin = pin;
        }
        listed = d->pins;
    }
    for (int i = 0; i < p->nsignals; i++) {
        pal_signal_t *s = &p->signals[i];
        if (s->global || (strcmp(s->name, "GLOBAL") == 0 && s->node)) {
            /* the reset and preset terms all registers share */
            s->global = s->node = 1;
            p->signals[kept++] = *s;
            continue;
        }
        if (s->pin < 0) {
            int pin = -s->pin;
            int expected = strcmp(s->name, "GND") == 0 ? d->ground : d->supply;
            if (is_power(s->name) && pin != expected)
                warn_at(p, s->line, 0, "pin %d is declared %s; %s on the %s is pin %d",
                        pin, s->name, s->name, d->name, expected);
            continue;
        }
        if (listed && s->pin > d->pins) s->node = 1;
        if (s->node) {
            if (s->pin <= d->pins || s->pin > d->pins + d->nodes)
                fail_at(p, s->line, 0, "the %s has no node %d", d->name, s->pin);
        } else if (s->pin > d->pins) {
            fail_at(p, s->line, 0, "the %s has no pin %d (it has %d pins)", d->name, s->pin, d->pins);
        } else if (s->pin == d->ground || s->pin == d->supply) {
            fail_at(p, s->line, 0, "pin %d of the %s is %s", s->pin, d->name,
                    s->pin == d->ground ? "GND" : "VCC");
        }
        p->signals[kept++] = *s;
    }
    p->nsignals = kept;
    if (listed && listed < d->pins)
        fail_at(p, p->chip_line, 0, "the pin list has %d names; the %s has %d pins",
                listed, d->name, d->pins);
    if (listed > d->pins + d->nodes)
        fail_at(p, p->chip_line, 0, "the pin list has %d names; the %s has %d pins and %d nodes",
                listed, d->name, d->pins, d->nodes);
}

/* ---------------------------------------------------------------------- */
/* Equations                                                              */

static void add_token(pal_t *p, int type, const char *text, size_t length, int line, int col)
{
    p->tokens = grow(p, p->tokens, p->ntokens, &p->tokens_cap, sizeof(*p->tokens));
    pal_token_t *t = &p->tokens[p->ntokens++];
    t->type = type;
    t->line = line;
    t->col = col;
    if (length >= sizeof(t->text))
        fail_at(p, line, col, "the name '%.*s' is longer than %d characters",
                (int)length, text, PAL_NAME_MAX - 1);
    memcpy(t->text, text, length);
    t->text[length] = '\0';
    upper(t->text);
}

/* Tokens of one line of equations, or of the text of a STRING, which
 * takes the place of its name (`col` is then the column of the name). */
static void scan_text(pal_t *p, char *s, const char *line_start, int line, int fixed_col, int depth)
{
    while (*s) {
        int col = fixed_col ? fixed_col : (int)(s - line_start) + 1;
        unsigned char c = (unsigned char)*s;
        if (isspace(c)) { s++; continue; }
        if (name_char(c)) {
            char *start = s;
            while (name_char((unsigned char)*s)) s++;
            size_t length = (size_t)(s - start);
            char name[PAL_NAME_MAX];
            int str = -1;
            if (length < sizeof(name)) {
                memcpy(name, start, length);
                name[length] = '\0';
                str = find_string(p, name);
            }
            if (str >= 0) {
                if (depth >= 16)
                    fail_at(p, line, col, "STRING %s refers to itself", p->strings[str].name);
                char *copy = dup_text(p, p->strings[str].text, strlen(p->strings[str].text));
                scan_text(p, copy, copy, line, col, depth + 1);
                continue;
            }
            add_token(p, T_IDENT, start, length, line, col);
            continue;
        }
        int type;
        size_t length = 1;
        if (c == ':' && s[1] == '=') { type = T_REG; length = 2; }
        else if (c == ':' && s[1] == '+' && s[2] == ':') { type = T_XOR; length = 3; }
        else if (c == ':' && s[1] == '*' && s[2] == ':') { type = T_XNOR; length = 3; }
        else if (c == '=') type = T_ASSIGN;
        else if (c == '*') type = T_AND;
        else if (c == '+') type = T_OR;
        else if (c == '/') type = T_NOT;
        else if (c == '(') type = T_LP;
        else if (c == ')') type = T_RP;
        else if (c == '.' && s[1] == '.') { type = T_RANGE; length = 2; }
        else if (c == '.') type = T_DOT;
        else if (c == '[') type = T_LB;
        else if (c == ']') type = T_RB;
        else if (c == ',') type = T_COMMA;
        else if (c == ':') type = T_COLON;
        else if (c == '-' && s[1] == '>') { type = T_ARROW; length = 2; }
        else if (c == '#' && strchr("BbOoDdHh", s[1]) && isxdigit((unsigned char)s[2])) {
            /* #b1, #h0: a number, used here as a constant */
            char *start = s;
            s += 2;
            while (isxdigit((unsigned char)*s)) s++;
            add_token(p, T_NUMBER, start, (size_t)(s - start), line, col);
            continue;
        }
        else if (c >= 32 && c < 127) fail_at(p, line, col, "unexpected character '%c'", c);
        else fail_at(p, line, col, "unexpected character 0x%02x", c);
        add_token(p, type, s, length, line, col);
        s += length;
    }
}

static void tokenize(pal_t *p, int first_line)
{
    int line = first_line - 1;
    char *cursor = p->text;
    while (*cursor) {
        char *line_start = cursor;
        char *end = cursor + strcspn(cursor, "\n");
        char *next = *end ? end + 1 : end;
        *end = '\0';
        line++;
        cursor = next;
        char *comment = strchr(line_start, ';');
        if (comment) *comment = '\0';
        char *s = line_start;
        while (*s && isspace((unsigned char)*s)) s++;
        size_t word = strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz");
        if ((word == 10 && strncasecmp(s, "SIMULATION", 10) == 0) ||
            (word == 11 && strncasecmp(s, "DESCRIPTION", 11) == 0)) {
            if (s[word] == '\0' || isspace((unsigned char)s[word])) {
                if (toupper((unsigned char)s[0]) == 'S') p->simulation_line = line;
                break;
            }
        }
        scan_text(p, s, line_start, line, 0, 0);
    }
    add_token(p, T_END, "", 0, line, 1);
}

static const pal_token_t *peek(const pal_t *p) { return &p->tokens[p->pos]; }
static const pal_token_t *take(pal_t *p)
{
    const pal_token_t *t = &p->tokens[p->pos];
    if (t->type != T_END) p->pos++;
    return t;
}

static const char *token_text(const pal_token_t *t)
{
    switch (t->type) {
    case T_END: return "the end of the equations";
    case T_ASSIGN: return "'='";
    case T_REG: return "':='";
    case T_AND: return "'*'";
    case T_OR: return "'+'";
    case T_XOR: return "':+:'";
    case T_XNOR: return "':*:'";
    case T_NOT: return "'/'";
    case T_LP: return "'('";
    case T_RP: return "')'";
    case T_DOT: return "'.'";
    case T_NUMBER: return t->text;
    case T_LB: return "'['";
    case T_RB: return "']'";
    case T_COMMA: return "','";
    case T_RANGE: return "'..'";
    case T_COLON: return "':'";
    case T_ARROW: return "'->'";
    default: return t->text;
    }
}

static pal_expr_t *node(pal_t *p, int op, int value, pal_expr_t *a, pal_expr_t *b)
{
    pal_expr_t *e = pal_alloc(p, sizeof(*e));
    e->op = op;
    e->value = value;
    e->a = a;
    e->b = b;
    return e;
}

/* A value of the equations: one expression per bit of a vector, or a
 * number, whose bits are taken when the width is known. */
typedef struct {
    int width;                      /* 0 for a number */
    pal_expr_t **bits;              /* most significant (first written) first */
    unsigned long value;            /* of a number */
    int line, col;
} pal_vec_t;

static pal_vec_t vec_scalar(pal_t *p, pal_expr_t *e, int line, int col)
{
    pal_vec_t v = { 1, pal_alloc(p, sizeof(pal_expr_t *)), 0, line, col };
    v.bits[0] = e;
    return v;
}

/* bit i of v, in a vector of `width` bits */
static pal_expr_t *vec_bit(pal_t *p, const pal_vec_t *v, int i, int width)
{
    if (v->width == 0)
        return node(p, E_CONST, (int)((v->value >> (width - 1 - i)) & 1), NULL, NULL);
    return v->bits[v->width == 1 ? 0 : i];
}

/* the common width of two values: a single bit or a number goes with any */
static int vec_width(pal_t *p, const pal_vec_t *a, const pal_vec_t *b)
{
    if (a->width == 0 && b->width == 0) return 1;
    if (a->width == 0) return b->width;
    if (b->width == 0) return a->width;
    if (a->width == 1) return b->width;
    if (b->width == 1 || a->width == b->width) return a->width;
    fail_at(p, b->line, b->col, "a vector of %d bits and one of %d bits", a->width, b->width);
    return 0;
}

static pal_vec_t vec_op(pal_t *p, int op, pal_vec_t a, pal_vec_t b)
{
    int width = vec_width(p, &a, &b);
    if (a.width == 0 && b.width == 0) {
        /* both are numbers: keep the result a number */
        unsigned long x = a.value, y = b.value, r = 0;
        switch (op) {
        case E_AND: r = x & y; break;
        case E_OR: r = x | y; break;
        case E_XOR: r = x ^ y; break;
        default: r = ~(x ^ y); break;
        }
        pal_vec_t v = { 0, NULL, r, a.line, a.col };
        return v;
    }
    pal_vec_t v = { width, pal_alloc(p, (size_t)width * sizeof(pal_expr_t *)), 0, a.line, a.col };
    for (int i = 0; i < width; i++)
        v.bits[i] = node(p, op, 0, vec_bit(p, &a, i, width), vec_bit(p, &b, i, width));
    return v;
}

/* The signals a name stands for: "Q", "D[3]", "D[3..0]", "D[7,5]".
 * Returns the count; *signals is left NULL for VCC and GND. */
static int parse_name(pal_t *p, const pal_token_t *t, int **signals, int *constant)
{
    *signals = NULL;
    *constant = -1;
    if (peek(p)->type != T_LB) {
        int index = find_signal(p, t->text);
        if (index < 0) {
            if (strcmp(t->text, "VCC") == 0) { *constant = 1; return 1; }
            if (strcmp(t->text, "GND") == 0) { *constant = 0; return 1; }
            fail_at(p, t->line, t->col, "'%s' is not declared", t->text);
        }
        *signals = pal_alloc(p, sizeof(int));
        (*signals)[0] = index;
        return 1;
    }
    take(p);
    /* the indices as text, "3..0" or "7,5,1" */
    char list[128] = "";
    for (;;) {
        const pal_token_t *x = take(p);
        if (x->type == T_RB) break;
        const char *piece = x->type == T_IDENT ? x->text : x->type == T_RANGE ? ".." :
                            x->type == T_COMMA ? "," : NULL;
        if (!piece || strlen(list) + strlen(piece) + 1 > sizeof(list))
            fail_at(p, x->line, x->col, "expected the bits of '%s' but found %s", t->text,
                    token_text(x));
        strcat(list, piece);
    }
    int indices[64];
    int count = parse_index_list(p, list, indices, 64, t->line, t->col);
    *signals = pal_alloc(p, (size_t)count * sizeof(int));
    for (int i = 0; i < count; i++) {
        char name[PAL_NAME_MAX];
        element_name(p, name, t->text, indices[i], t->line, t->col);
        int index = find_signal(p, name);
        if (index < 0) fail_at(p, t->line, t->col, "'%s' is not declared", name);
        (*signals)[i] = index;
    }
    return count;
}

static pal_vec_t parse_vexpr(pal_t *p);
static pal_vec_t parse_compare(pal_t *p);
static int find_condition(const pal_t *p, const char *name);

static pal_vec_t parse_vfactor(pal_t *p)
{
    const pal_token_t *t = take(p);
    if (t->type == T_NOT) {
        pal_vec_t v = parse_vfactor(p);
        if (v.width == 0) {
            /* the complement of a number needs its width */
            pal_vec_t n = { 1, pal_alloc(p, sizeof(pal_expr_t *)), 0, t->line, t->col };
            if (v.value > 1) fail_at(p, t->line, t->col, "the complement of a number of several bits");
            n.bits[0] = node(p, E_CONST, !v.value, NULL, NULL);
            return n;
        }
        pal_vec_t n = { v.width, pal_alloc(p, (size_t)v.width * sizeof(pal_expr_t *)), 0,
                        t->line, t->col };
        for (int i = 0; i < v.width; i++) n.bits[i] = node(p, E_NOT, 0, v.bits[i], NULL);
        return n;
    }
    if (t->type == T_LP) {
        pal_vec_t v = p->in_condition ? parse_compare(p) : parse_vexpr(p);
        const pal_token_t *close = take(p);
        if (close->type != T_RP)
            fail_at(p, close->line, close->col, "expected ')' but found %s", token_text(close));
        return v;
    }
    if (t->type == T_NUMBER) {
        int base = t->text[1] == 'B' ? 2 : t->text[1] == 'O' ? 8 : t->text[1] == 'D' ? 10 : 16;
        char *end;
        errno = 0;
        unsigned long value = strtoul(t->text + 2, &end, base);
        if (*end || errno || value > 0xffffffffUL)
            fail_at(p, t->line, t->col, "%s is not a number this translation reads", t->text);
        pal_vec_t v = { 0, NULL, value, t->line, t->col };
        return v;
    }
    if (t->type != T_IDENT)
        fail_at(p, t->line, t->col, "expected a signal but found %s", token_text(t));
    if (peek(p)->type != T_LB && find_signal(p, t->text) < 0 && find_condition(p, t->text) >= 0)
        return vec_scalar(p, p->conditions[find_condition(p, t->text)].expr, t->line, t->col);
    if (strspn(t->text, "0123456789") == strlen(t->text) && find_signal(p, t->text) < 0) {
        /* a decimal number: OFF = 1 */
        pal_vec_t v = { 0, NULL, strtoul(t->text, NULL, 10), t->line, t->col };
        return v;
    }
    int *signals, constant;
    int count = parse_name(p, t, &signals, &constant);
    if (peek(p)->type == T_DOT)
        fail_at(p, peek(p)->line, peek(p)->col, "'%s.' cannot be used in an expression", t->text);
    if (!signals) return vec_scalar(p, node(p, E_CONST, constant, NULL, NULL), t->line, t->col);
    pal_vec_t v = { count, pal_alloc(p, (size_t)count * sizeof(pal_expr_t *)), 0, t->line, t->col };
    for (int i = 0; i < count; i++) {
        p->signals[signals[i]].used = 1;
        v.bits[i] = node(p, E_VAR, signals[i], NULL, NULL);
    }
    return v;
}

static pal_vec_t parse_vproduct(pal_t *p)
{
    pal_vec_t v = parse_vfactor(p);
    while (peek(p)->type == T_AND) {
        take(p);
        v = vec_op(p, E_AND, v, parse_vfactor(p));
    }
    return v;
}

static pal_vec_t parse_vsum(pal_t *p)
{
    pal_vec_t v = parse_vproduct(p);
    /* "+->" is the default branch of a STATE equation */
    while (peek(p)->type == T_OR && p->tokens[p->pos + 1].type != T_ARROW) {
        take(p);
        v = vec_op(p, E_OR, v, parse_vproduct(p));
    }
    return v;
}

/* XOR and XNOR bind less tightly than OR: A + B :+: C is (A + B) :+: C */
static pal_vec_t parse_vexpr(pal_t *p)
{
    pal_vec_t v = parse_vsum(p);
    while (peek(p)->type == T_XOR || peek(p)->type == T_XNOR) {
        int op = take(p)->type == T_XOR ? E_XOR : E_XNOR;
        v = vec_op(p, op, v, parse_vsum(p));
    }
    return v;
}

/* a = b, bit by bit */
static pal_expr_t *bit_equal(pal_t *p, pal_expr_t *a, pal_expr_t *b)
{
    if (b->op == E_CONST) return b->value ? a : node(p, E_NOT, 0, a, NULL);
    if (a->op == E_CONST) return a->value ? b : node(p, E_NOT, 0, b, NULL);
    return node(p, E_XNOR, 0, a, b);
}

static pal_expr_t *vec_equal(pal_t *p, const pal_vec_t *a, const pal_vec_t *b)
{
    int width = vec_width(p, a, b);
    if (a->width == 0 && b->width == 0) return node(p, E_CONST, a->value == b->value, NULL, NULL);
    if (a->width == 0 && width < 32 && (a->value >> width))
        fail_at(p, a->line, a->col, "the number does not fit in %d bits", width);
    if (b->width == 0 && width < 32 && (b->value >> width))
        fail_at(p, b->line, b->col, "the number does not fit in %d bits", width);
    pal_expr_t *e = NULL;
    for (int i = 0; i < width; i++) {
        pal_expr_t *bit = bit_equal(p, vec_bit(p, a, i, width), vec_bit(p, b, i, width));
        e = e ? node(p, E_AND, 0, e, bit) : bit;
    }
    return e;
}

static pal_expr_t *and_cond(pal_t *p, pal_expr_t *a, pal_expr_t *b)
{
    if (!a) return b;
    if (!b) return a;
    return node(p, E_AND, 0, a, b);
}

/* The condition of IF: an expression of one bit, or a comparison
 * "A = 0", "D[1..0] = #b10", "D[1..0] /= 2" */
static pal_vec_t parse_compare(pal_t *p)
{
    pal_vec_t a = parse_vexpr(p);
    int negate = 0;
    if (peek(p)->type == T_NOT && p->tokens[p->pos + 1].type == T_ASSIGN) {
        take(p);
        negate = 1;
    } else if (peek(p)->type != T_ASSIGN) {
        if (a.width == 0) a = vec_scalar(p, node(p, E_CONST, a.value != 0, NULL, NULL), a.line, a.col);
        if (a.width != 1) fail_at(p, a.line, a.col, "a condition of %d bits; compare it with a value", a.width);
        return a;
    }
    take(p);
    pal_vec_t b = parse_vexpr(p);
    pal_expr_t *e = vec_equal(p, &a, &b);
    return vec_scalar(p, negate ? node(p, E_NOT, 0, e, NULL) : e, a.line, a.col);
}

static int is_word(const pal_token_t *t, const char *word)
{
    return t->type == T_IDENT && strcmp(t->text, word) == 0;
}

static void expect_word(pal_t *p, const char *word, const char *after)
{
    const pal_token_t *t = take(p);
    if (!is_word(t, word))
        fail_at(p, t->line, t->col, "expected %s after %s but found %s", word, after, token_text(t));
}

static void parse_equation(pal_t *p, pal_expr_t *cond);

/* An equation, IF, CASE, or BEGIN ... END under the condition `cond` */
static void parse_statement(pal_t *p, pal_expr_t *cond)
{
    const pal_token_t *t = peek(p);
    if (is_word(t, "BEGIN")) {
        take(p);
        while (!is_word(peek(p), "END")) {
            if (peek(p)->type == T_END)
                fail_at(p, t->line, t->col, "BEGIN without END");
            parse_statement(p, cond);
        }
        take(p);
        return;
    }
    if (is_word(t, "IF")) {
        take(p);
        p->in_condition = 1;
        pal_vec_t c = parse_compare(p);
        p->in_condition = 0;
        expect_word(p, "THEN", "the condition of IF");
        parse_statement(p, and_cond(p, cond, c.bits[0]));
        if (is_word(peek(p), "ELSE")) {
            take(p);
            parse_statement(p, and_cond(p, cond, node(p, E_NOT, 0, c.bits[0], NULL)));
        }
        return;
    }
    if (is_word(t, "CASE")) {
        take(p);
        const pal_token_t *open = take(p);
        if (open->type != T_LP) fail_at(p, open->line, open->col, "expected '(' after CASE");
        /* the selector: signals and vectors, most significant first */
        pal_vec_t sel = { 0, NULL, 0, open->line, open->col };
        for (;;) {
            pal_vec_t part = parse_vexpr(p);
            if (part.width == 0) fail_at(p, part.line, part.col, "a number in the selector of CASE");
            pal_expr_t **bits = pal_alloc(p, (size_t)(sel.width + part.width) * sizeof(pal_expr_t *));
            if (sel.width) memcpy(bits, sel.bits, (size_t)sel.width * sizeof(pal_expr_t *));
            memcpy(bits + sel.width, part.bits, (size_t)part.width * sizeof(pal_expr_t *));
            sel.bits = bits;
            sel.width += part.width;
            const pal_token_t *x = take(p);
            if (x->type == T_RP) break;
            if (x->type != T_COMMA)
                fail_at(p, x->line, x->col, "expected ',' or ')' in the selector of CASE but found %s",
                        token_text(x));
        }
        expect_word(p, "BEGIN", "CASE (...)");
        pal_expr_t *any = NULL;     /* one of the values so far */
        while (!is_word(peek(p), "END")) {
            const pal_token_t *label = peek(p);
            pal_expr_t *match = NULL;
            if (is_word(label, "OTHERWISE")) {
                take(p);
                match = any ? node(p, E_NOT, 0, any, NULL) : node(p, E_CONST, 1, NULL, NULL);
            } else {
                for (;;) {
                    pal_vec_t low = parse_vfactor(p), high = low;
                    if (low.width != 0) fail_at(p, low.line, low.col, "a CASE value is a number");
                    if (peek(p)->type == T_RANGE) {
                        take(p);
                        const pal_token_t *h = peek(p);
                        if (h->type == T_IDENT && strspn(h->text, "0123456789") == strlen(h->text) &&
                            label->type == T_NUMBER) {
                            /* #d4..8: the second number in the base of the first */
                            take(p);
                            int base = label->text[1] == 'B' ? 2 : label->text[1] == 'O' ? 8 :
                                       label->text[1] == 'D' ? 10 : 16;
                            high.value = strtoul(h->text, NULL, base);
                        } else {
                            high = parse_vfactor(p);
                            if (high.width != 0) fail_at(p, high.line, high.col, "a CASE value is a number");
                        }
                    }
                    if (high.value < low.value || high.value - low.value > 4096)
                        fail_at(p, low.line, low.col, "the range of CASE values is empty or too large");
                    for (unsigned long v = low.value;; v++) {
                        pal_vec_t value = { 0, NULL, v, low.line, low.col };
                        pal_expr_t *eq = vec_equal(p, &sel, &value);
                        match = match ? node(p, E_OR, 0, match, eq) : eq;
                        if (v == high.value) break;
                    }
                    if (peek(p)->type != T_COMMA) break;
                    take(p);
                }
                any = any ? node(p, E_OR, 0, any, match) : match;
            }
            const pal_token_t *colon = take(p);
            if (colon->type != T_COLON)
                fail_at(p, colon->line, colon->col, "expected ':' after the CASE value but found %s",
                        token_text(colon));
            parse_statement(p, and_cond(p, cond, match));
            if (peek(p)->type == T_END) fail_at(p, t->line, t->col, "CASE without END");
        }
        take(p);
        return;
    }
    parse_equation(p, cond);
}

/* Equations of the same output in branches of IF and CASE become one:
 * the OR of each branch condition with its equation. */
static void merge_branches(pal_t *p)
{
    int kept = 0;
    for (int i = 0; i < p->nequations; i++) {
        pal_equation_t *eq = &p->equations[i];
        if (eq->signal < 0) continue;
        if (eq->cond) {
            pal_expr_t *sum = node(p, E_AND, 0, eq->cond, eq->expr);
            for (int j = i + 1; j < p->nequations; j++) {
                pal_equation_t *other = &p->equations[j];
                if (other->signal != eq->signal || other->kind != eq->kind) continue;
                if (other->inverted != eq->inverted)
                    fail_at(p, other->line, other->col, "the equations of '%s' in IF and CASE "
                            "branches need the same polarity (line %d)",
                            p->signals[eq->signal].name, eq->line);
                sum = node(p, E_OR, 0, sum, node(p, E_AND, 0, other->cond, other->expr));
                other->signal = -1;
            }
            eq->expr = sum;
            eq->cond = NULL;
        }
        p->equations[kept++] = *eq;
    }
    p->nequations = kept;
}

static void append_equation(pal_t *p, int index, int inverted, int kind, pal_expr_t *expr,
                            pal_expr_t *cond, int line, int col)
{
    for (int i = 0; i < p->nequations; i++) {
        const pal_equation_t *e = &p->equations[i];
        int same = e->kind == kind || ((e->kind == EQ_COMB || e->kind == EQ_REG) &&
                                       (kind == EQ_COMB || kind == EQ_REG));
        if (e->signal == index && same && cond && e->cond && e->kind != kind)
            fail_at(p, line, col, "'%s' has '=' and ':=' equations (line %d)",
                    p->signals[index].name, e->line);
        if (e->signal == index && same && !(cond && e->cond))
            fail_at(p, line, col, "'%s' already has an equation (line %d)",
                    p->signals[index].name, e->line);
    }
    p->equations = grow(p, p->equations, p->nequations, &p->equations_cap,
                        sizeof(*p->equations));
    pal_equation_t *eq = &p->equations[p->nequations++];
    eq->signal = index;
    eq->inverted = inverted;
    eq->kind = kind;
    eq->line = line;
    eq->col = col;
    eq->expr = expr;
    eq->cond = cond;
    if (kind == EQ_REG) p->signals[index].registered = 1;
    if (kind == EQ_REG || kind == EQ_COMB) p->signals[index].defined = 1;
    else p->signals[index].controlled = 1;
    if (p->signals[index].global && kind != EQ_RSTF && kind != EQ_SETF)
        fail_at(p, line, col, "GLOBAL has only .RSTF and .SETF equations");
}

static void parse_equation(pal_t *p, pal_expr_t *cond)
{
    {
        const pal_token_t *start = peek(p);
        int inverted = 0;
        if (start->type == T_NOT) { take(p); inverted = 1; }
        const pal_token_t *name = take(p);
        if (name->type != T_IDENT)
            fail_at(p, name->line, name->col, "expected an equation but found %s", token_text(name));
        if (!inverted && (strcmp(name->text, "MINIMIZE_ON") == 0 ||
                          strcmp(name->text, "MINIMIZE_OFF") == 0) &&
            peek(p)->type != T_ASSIGN && peek(p)->type != T_REG && peek(p)->type != T_DOT) {
            /* every equation is minimized */
            return;
        }
        int *lhs, constant;
        if (is_power(name->text) && peek(p)->type != T_LB)
            fail_at(p, name->line, name->col, "%s cannot be assigned", name->text);
        int lhs_count = parse_name(p, name, &lhs, &constant);
        int kind = EQ_COMB;
        if (peek(p)->type == T_DOT) {
            take(p);
            const pal_token_t *ext = take(p);
            if (ext->type != T_IDENT)
                fail_at(p, ext->line, ext->col, "expected an extension after '%s.'", name->text);
            if (strcmp(ext->text, "TRST") == 0) kind = EQ_TRST;
            else if (strcmp(ext->text, "CLKF") == 0) kind = EQ_CLKF;
            else if (strcmp(ext->text, "RSTF") == 0) kind = EQ_RSTF;
            else if (strcmp(ext->text, "SETF") == 0) kind = EQ_SETF;
            else fail_at(p, ext->line, ext->col, "the functional equation .%s is not supported", ext->text);
            /* "/Q.CLKF" repeats the polarity of Q's equation: it is not a
             * complement of the clock, enable, reset or preset */
            inverted = 0;
        }
        const pal_token_t *op = take(p);
        if (op->type == T_REG) {
            if (kind != EQ_COMB)
                fail_at(p, op->line, op->col, "a functional equation is written with '='");
            kind = EQ_REG;
        } else if (op->type != T_ASSIGN) {
            fail_at(p, op->line, op->col, "expected '=' or ':=' after '%s' but found %s%s",
                    name->text, token_text(op),
                    (op->type == T_IDENT || op->type == T_END) && p->nequations ? " (is an operator missing?)" : "");
        }
        pal_vec_t rhs = parse_vexpr(p);
        const pal_token_t *after = peek(p);
        if (after->type != T_END && after->type != T_IDENT && after->type != T_NOT &&
            after->type != T_NUMBER && after->type != T_OR)
            fail_at(p, after->line, after->col, "unexpected %s", token_text(after));
        int width = rhs.width == 0 ? lhs_count : rhs.width;
        if (width != 1 && width != lhs_count)
            fail_at(p, rhs.line, rhs.col, "%d bits for %d outputs", width, lhs_count);
        for (int bit = 0; bit < lhs_count; bit++) {
        int index = lhs[bit];
        pal_expr_t *expr = vec_bit(p, &rhs, bit, lhs_count);
        if (rhs.width == 0 && lhs_count == 1 && rhs.value > 1)
            fail_at(p, rhs.line, rhs.col, "a number of several bits for one output");
        append_equation(p, index, inverted, kind, expr, cond, start->line, start->col);
        }
    }
}

/* ---------------------------------------------------------------------- */
/* STATE segments: a Moore or Mealy machine, turned into equations for the
 * state bits and the outputs (doc/palasm.md) */

enum { DEFAULT_NONE = -1, DEFAULT_HOLD = -2, DEFAULT_NEXT = -3 };
#define PAL_BRANCHES 64

typedef struct pal_state {
    char name[PAL_NAME_MAX];
    int line, col;
    pal_expr_t *assignment;         /* S = Q1 * /Q0, or NULL */
    int transitions_line;           /* 0 without a transition equation */
    int nbranches;
    pal_expr_t *condition[PAL_BRANCHES];
    int target[PAL_BRANCHES];
    const pal_token_t *target_token[PAL_BRANCHES];
    int default_target;             /* a state or DEFAULT_NONE */
    const pal_token_t *default_token;
    int outputs_line, outputs_kind;
    int noutputs;                   /* Mealy: conditions and output values */
    pal_expr_t *output_condition[PAL_BRANCHES];
    pal_expr_t *output_value[PAL_BRANCHES];
    pal_expr_t *output_default;     /* Moore: the outputs; Mealy: +-> outputs */
    uint64_t code;                  /* bit b: state_bit[b] is true in the state */
} pal_state_t;

static int find_condition(const pal_t *p, const char *name)
{
    for (int i = 0; i < p->nconditions; i++)
        if (strcmp(p->conditions[i].name, name) == 0) return i;
    return -1;
}

static int find_state(const pal_t *p, const char *name)
{
    for (int i = 0; i < p->nstates; i++)
        if (strcmp(p->states[i].name, name) == 0) return i;
    return -1;
}

static int state_named(pal_t *p, const pal_token_t *t)
{
    int index = find_state(p, t->text);
    if (index >= 0) return index;
    if (find_signal(p, t->text) >= 0)
        fail_at(p, t->line, t->col, "'%s' is a signal, not a state", t->text);
    p->states = grow(p, p->states, p->nstates, &p->states_cap, sizeof(*p->states));
    pal_state_t *st = &p->states[p->nstates];
    memset(st, 0, sizeof(*st));
    strcpy(st->name, t->text);
    st->line = t->line;
    st->col = t->col;
    st->default_target = DEFAULT_NONE;
    return p->nstates++;
}

static int is_section(const pal_token_t *t)
{
    return is_word(t, "STATE") || is_word(t, "CONDITIONS") || is_word(t, "EQUATIONS");
}

/* CONDITIONS: NAME = expression; read before the STATE segment uses them */
static void parse_conditions(pal_t *p)
{
    p->conditions_start = p->conditions_end = -1;
    for (int i = 0; i < p->ntokens; i++) {
        if (!is_word(&p->tokens[i], "CONDITIONS")) continue;
        if (p->conditions_start >= 0)
            fail_at(p, p->tokens[i].line, p->tokens[i].col, "a second CONDITIONS section");
        p->conditions_start = i;
    }
    if (p->conditions_start < 0) return;
    p->pos = p->conditions_start + 1;
    while (peek(p)->type != T_END && !is_section(peek(p))) {
        const pal_token_t *name = take(p);
        const pal_token_t *op = take(p);
        if (name->type != T_IDENT || op->type != T_ASSIGN)
            fail_at(p, name->line, name->col, "expected a condition, NAME = expression");
        if (find_signal(p, name->text) >= 0 || find_condition(p, name->text) >= 0)
            fail_at(p, name->line, name->col, "the condition '%s' has the name of a signal or "
                    "another condition", name->text);
        pal_vec_t v = parse_vexpr(p);
        if (v.width == 0) v = vec_scalar(p, node(p, E_CONST, v.value != 0, NULL, NULL), v.line, v.col);
        if (v.width != 1) fail_at(p, name->line, name->col, "the condition '%s' has %d bits",
                                  name->text, v.width);
        p->conditions = grow(p, p->conditions, p->nconditions, &p->conditions_cap,
                             sizeof(*p->conditions));
        strcpy(p->conditions[p->nconditions].name, name->text);
        p->conditions[p->nconditions++].expr = v.bits[0];
    }
    p->conditions_end = p->pos;
}

static pal_expr_t *parse_bit_from(pal_t *p, pal_vec_t v)
{
    if (v.width == 0) v = vec_scalar(p, node(p, E_CONST, v.value != 0, NULL, NULL), v.line, v.col);
    if (v.width != 1) fail_at(p, v.line, v.col, "an expression of %d bits; one is needed", v.width);
    return v.bits[0];
}

static pal_expr_t *parse_bit(pal_t *p)
{
    return parse_bit_from(p, parse_vexpr(p));
}

/* the outputs of a branch: a product, so that "+" starts the next branch */
static pal_expr_t *parse_outputs(pal_t *p)
{
    return parse_bit_from(p, parse_vproduct(p));
}

/* "cond -> target + cond -> target +-> target": the branches of a
 * transition (targets are states) or of Mealy outputs (targets are
 * output values) */
static void parse_branches(pal_t *p, pal_state_t *st, int outputs)
{
    int *count = outputs ? &st->noutputs : &st->nbranches;
    for (;;) {
        if (peek(p)->type == T_ARROW || (peek(p)->type == T_OR &&
                                         p->tokens[p->pos + 1].type == T_ARROW)) {
            if (peek(p)->type == T_OR) take(p);
            take(p);
            if (outputs) {
                st->output_default = parse_outputs(p);
            } else {
                const pal_token_t *t = take(p);
                if (t->type != T_IDENT) fail_at(p, t->line, t->col, "expected a state after '+->'");
                st->default_token = t;
            }
            return;
        }
        if (*count == PAL_BRANCHES)
            fail_at(p, peek(p)->line, peek(p)->col, "more than %d branches", PAL_BRANCHES);
        pal_expr_t *cond = parse_bit(p);
        const pal_token_t *arrow = take(p);
        if (arrow->type != T_ARROW)
            fail_at(p, arrow->line, arrow->col, "expected '->' but found %s", token_text(arrow));
        if (outputs) {
            st->output_condition[*count] = cond;
            st->output_value[*count] = parse_outputs(p);
        } else {
            const pal_token_t *t = take(p);
            if (t->type != T_IDENT) fail_at(p, t->line, t->col, "expected a state after '->'");
            st->condition[*count] = cond;
            st->target_token[*count] = t;
        }
        (*count)++;
        if (peek(p)->type != T_OR) return;
        if (p->tokens[p->pos + 1].type != T_ARROW) take(p);
    }
}

static int output_value(pal_t *p, pal_expr_t *e, int signal, int line, int col);
static void output_signals(pal_t *p, pal_expr_t *e, int *list, int *count, int line, int col);

static void parse_state_segment(pal_t *p, int line, int col)
{
    if (p->have_state) fail_at(p, line, col, "a second STATE segment");
    p->have_state = 1;
    p->state_line = line;
    p->default_branch = DEFAULT_NONE;
    p->start_state = -1;
    while (peek(p)->type != T_END && !is_section(peek(p))) {
        const pal_token_t *t = take(p);
        if (t->type != T_IDENT)
            fail_at(p, t->line, t->col, "expected a state equation but found %s", token_text(t));
        if (strcmp(t->text, "MOORE_MACHINE") == 0) { p->mealy = 0; continue; }
        if (strcmp(t->text, "MEALY_MACHINE") == 0) { p->mealy = 1; continue; }
        if (strcmp(t->text, "DEFAULT_BRANCH") == 0) {
            const pal_token_t *d = take(p);
            if (d->type != T_IDENT) fail_at(p, d->line, d->col, "DEFAULT_BRANCH needs a state");
            p->default_token = d;
            p->default_branch = strcmp(d->text, "HOLD_STATE") == 0 ? DEFAULT_HOLD :
                                strcmp(d->text, "NEXT_STATE") == 0 ? DEFAULT_NEXT : DEFAULT_NONE;
            continue;
        }
        if (strcmp(t->text, "DEFAULT_OUTPUTS") == 0 || strcmp(t->text, "OUTPUT_HOLD") == 0)
            fail_at(p, t->line, t->col, "%s is not supported; give the outputs of each state",
                    t->text);
        if (strcmp(t->text, "START_UP") == 0) {
            if (peek(p)->type == T_DOT) {
                take(p);
                const pal_token_t *x = take(p);
                if (!is_word(x, "OUTF"))
                    fail_at(p, x->line, x->col, "expected START_UP.OUTF");
                const pal_token_t *op = take(p);
                if (op->type != T_ASSIGN && op->type != T_REG)
                    fail_at(p, op->line, op->col, "expected '=' or ':=' after START_UP.OUTF");
                const pal_token_t *when = take(p);
                if ((!is_word(when, "POWER_UP") && !is_word(when, "VCC")) ||
                    take(p)->type != T_ARROW)
                    fail_at(p, t->line, t->col, "expected START_UP.OUTF := POWER_UP -> outputs");
                pal_expr_t *values = parse_outputs(p);
                int list[64], count = 0;
                output_signals(p, values, list, &count, t->line, t->col);
                for (int k = 0; k < count; k++)
                    if (output_value(p, values, list[k], t->line, t->col)) {
                        if (p->nstart_true == 64) fail_at(p, t->line, t->col, "too many outputs");
                        p->start_true[p->nstart_true++] = list[k];
                    }
                continue;
            }
            const pal_token_t *op = take(p);
            const pal_token_t *power = take(p);
            const pal_token_t *arrow = take(p);
            const pal_token_t *state = take(p);
            if (op->type != T_REG || !is_word(power, "POWER_UP") || arrow->type != T_ARROW ||
                state->type != T_IDENT)
                fail_at(p, t->line, t->col, "expected START_UP := POWER_UP -> state");
            p->start_state = state_named(p, state);
            p->start_line = t->line;
            continue;
        }
        const pal_token_t *op = peek(p);
        if (op->type == T_DOT) {
            take(p);
            const pal_token_t *x = take(p);
            if (!is_word(x, "OUTF"))
                fail_at(p, x->line, x->col, "the state equation .%s is not supported", x->text);
            const pal_token_t *assign = take(p);
            if (assign->type != T_ASSIGN && assign->type != T_REG)
                fail_at(p, assign->line, assign->col, "expected '=' or ':=' after %s.OUTF", t->text);
            pal_state_t *st = &p->states[state_named(p, t)];
            if (st->outputs_line)
                fail_at(p, t->line, t->col, "the state '%s' already has outputs (line %d)",
                        st->name, st->outputs_line);
            st->outputs_line = t->line;
            st->outputs_kind = assign->type == T_REG ? EQ_REG : EQ_COMB;
            if (p->mealy) parse_branches(p, st, 1);
            else st->output_default = parse_outputs(p);
            continue;
        }
        take(p);
        if (op->type == T_ASSIGN) {
            /* S = Q1 * /Q0 */
            pal_state_t *st = &p->states[state_named(p, t)];
            if (st->assignment)
                fail_at(p, t->line, t->col, "the state '%s' is assigned twice", st->name);
            st->assignment = parse_bit(p);
            continue;
        }
        if (op->type == T_REG) {
            pal_state_t *st = &p->states[state_named(p, t)];
            if (st->transitions_line)
                fail_at(p, t->line, t->col, "the state '%s' already has transitions (line %d)",
                        st->name, st->transitions_line);
            st->transitions_line = t->line;
            parse_branches(p, st, 0);
            continue;
        }
        fail_at(p, op->line, op->col, "expected '=', ':=' or '.OUTF' after '%s' but found %s",
                t->text, token_text(op));
    }
}

/* The state bits of a state assignment, a product of state bits:
 * bit i of `value` is 1 for a true bit, `mask` says which bits it names. */
static void state_code(pal_t *p, const pal_state_t *st, pal_expr_t *e, int *bits, int *nbits,
                       uint64_t *value, uint64_t *mask)
{
    if (e->op == E_AND) {
        state_code(p, st, e->a, bits, nbits, value, mask);
        state_code(p, st, e->b, bits, nbits, value, mask);
        return;
    }
    int negated = e->op == E_NOT;
    pal_expr_t *v = negated ? e->a : e;
    if (v->op != E_VAR)
        fail_at(p, st->line, st->col, "the state '%s' is not a product of state bits", st->name);
    int bit = -1;
    for (int i = 0; i < *nbits; i++)
        if (bits[i] == v->value) bit = i;
    if (bit < 0) {
        if (*nbits == 64) fail_at(p, st->line, st->col, "more than 64 state bits");
        bit = (*nbits)++;
        bits[bit] = v->value;
    }
    if (*mask & (UINT64_C(1) << bit))
        fail_at(p, st->line, st->col, "the state '%s' names '%s' twice", st->name,
                p->signals[v->value].name);
    *mask |= UINT64_C(1) << bit;
    if (!negated) *value |= UINT64_C(1) << bit;
}

static pal_expr_t *or_expr(pal_t *p, pal_expr_t *a, pal_expr_t *b)
{
    return a ? node(p, E_OR, 0, a, b) : b;
}

/* the value (0 or 1) a product of outputs gives `signal`: 1 for a true
 * literal, 0 for a complemented one or one it does not name */
static int output_value(pal_t *p, pal_expr_t *e, int signal, int line, int col)
{
    if (!e) return 0;
    if (e->op == E_AND)
        return output_value(p, e->a, signal, line, col) | output_value(p, e->b, signal, line, col);
    if (e->op == E_VAR) return e->value == signal;
    if (e->op == E_NOT && e->a->op == E_VAR) return 0;
    if (e->op == E_CONST) return 0;
    fail_at(p, line, col, "the outputs of a state are a product of outputs, such as A * /B");
    return 0;
}

static void output_signals(pal_t *p, pal_expr_t *e, int *list, int *count, int line, int col)
{
    if (!e) return;
    if (e->op == E_AND) {
        output_signals(p, e->a, list, count, line, col);
        output_signals(p, e->b, list, count, line, col);
        return;
    }
    pal_expr_t *v = e->op == E_NOT ? e->a : e;
    if (v->op == E_CONST) return;
    if (v->op != E_VAR)
        fail_at(p, line, col, "the outputs of a state are a product of outputs, such as A * /B");
    for (int i = 0; i < *count; i++)
        if (list[i] == v->value) return;
    if (*count == 64) fail_at(p, line, col, "more than 64 outputs");
    list[(*count)++] = v->value;
}

/* The complement of e with the NOT moved to the signals (DeMorgan): the
 * compiler takes "!Y = !(f)" for "Y = f", but minimizes "!Y = f'" with
 * f' the complement of f written out, for registers and outputs alike. */
static pal_expr_t *complement(pal_t *p, pal_expr_t *e, int negate)
{
    switch (e->op) {
    case E_VAR:
        return negate ? node(p, E_NOT, 0, e, NULL) : e;
    case E_CONST:
        return negate ? node(p, E_CONST, !e->value, NULL, NULL) : e;
    case E_NOT:
        return complement(p, e->a, !negate);
    case E_AND:
    case E_OR: {
        int op = negate ? (e->op == E_AND ? E_OR : E_AND) : e->op;
        return node(p, op, 0, complement(p, e->a, negate), complement(p, e->b, negate));
    }
    default:                        /* XOR and XNOR: complement one side */
        return node(p, e->op, 0, complement(p, e->a, negate), complement(p, e->b, 0));
    }
}

/* A register that is true after power-up holds the complement of the
 * signal: "!Q.d = f'", so that the register's false is the signal's true. */
static void append_state_equation(pal_t *p, int signal, int kind, pal_expr_t *e, int line)
{
    int start_true = 0;
    for (int i = 0; i < p->nstart_true; i++)
        if (p->start_true[i] == signal) start_true = 1;
    if (start_true && kind != EQ_REG)
        fail_at(p, p->start_line ? p->start_line : line, 0, "'%s' is true after power-up, "
                "which only a registered output can be", p->signals[signal].name);
    if (start_true) append_equation(p, signal, 1, kind, complement(p, e, 1), NULL, line, 1);
    else append_equation(p, signal, 0, kind, e, NULL, line, 1);
}

static void build_state_machine(pal_t *p)
{
    if (!p->have_state) return;
    if (p->nstates == 0) fail_at(p, p->state_line, 0, "the STATE segment has no states");
    int bits[64], nbits = 0, outputs[64], noutputs = 0;
    uint64_t *code = pal_alloc(p, (size_t)p->nstates * sizeof(uint64_t));
    pal_expr_t **is = pal_alloc(p, (size_t)p->nstates * sizeof(pal_expr_t *));
    int assigned = 0;
    for (int i = 0; i < p->nstates; i++) {
        pal_state_t *st = &p->states[i];
        if (st->assignment) assigned++;
        if (p->mealy) {
            for (int k = 0; k < st->noutputs; k++)
                output_signals(p, st->output_value[k], outputs, &noutputs, st->outputs_line, 0);
        }
        output_signals(p, st->output_default, outputs, &noutputs, st->outputs_line, 0);
    }
    if (assigned == 0) {
        /* state bits on free registered pins, the START_UP state all false */
        int width = 1;
        while ((1 << width) < p->nstates) width++;
        int pins[64], npins = 0;
        const uint64_t registers = (UINT64_C(1) << FN_D) | (UINT64_C(1) << FN_D_SPECIAL);
        for (int pin = 1; pin <= p->device.pins && npins < width; pin++) {
            if (!p->device.usable[pin] || !(p->device.functions[pin] & registers)) continue;
            int taken = 0;
            for (int i = 0; i < p->nsignals; i++)
                if ((p->signals[i].pin == pin && !p->signals[i].node) || p->signals[i].pin == -pin)
                    taken = 1;
            if (!taken) pins[npins++] = pin;
        }
        if (npins < width)
            fail_at(p, p->state_line, 0, "the %d states need %d state bits, and the %s has %d "
                    "free registered pins; give each state a state assignment (S0 = /Q1 * /Q0)",
                    p->nstates, width, p->device.name, npins);
        int first = nbits;
        for (int b = 0; b < width; b++) {
            char name[PAL_NAME_MAX];
            snprintf(name, sizeof(name), "STATE_BIT%d", b);
            for (size_t n = strlen(name); find_signal(p, name) >= 0 && n + 1 < sizeof(name); n++) {
                name[n] = '_';
                name[n + 1] = '\0';
            }
            add_signal(p, name, pins[b], 0, p->state_line, 0);
            bits[first + b] = p->nsignals - 1;
            p->signals[p->nsignals - 1].used = 1;
        }
        int number = p->start_state >= 0 ? 1 : 0;
        for (int i = 0; i < p->nstates; i++) {
            int value = i == p->start_state ? 0 : number++;
            pal_expr_t *product = NULL;
            for (int b = width - 1; b >= 0; b--) {
                pal_expr_t *v = node(p, E_VAR, bits[first + b], NULL, NULL);
                if (!((value >> b) & 1)) v = node(p, E_NOT, 0, v, NULL);
                product = product ? node(p, E_AND, 0, product, v) : v;
            }
            p->states[i].assignment = product;
        }
    } else if (assigned != p->nstates) {
        for (int i = 0; i < p->nstates; i++)
            if (!p->states[i].assignment)
                fail_at(p, p->states[i].line, p->states[i].col, "the state '%s' has no state "
                        "assignment", p->states[i].name);
    }
    uint64_t all = 0;
    for (int i = 0; i < p->nstates; i++) {
        uint64_t value = 0, mask = 0;
        state_code(p, &p->states[i], p->states[i].assignment, bits, &nbits, &value, &mask);
        code[i] = value;
        all |= mask;
        is[i] = p->states[i].assignment;
    }
    for (int i = 0; i < p->nstates; i++) {
        uint64_t value = 0, mask = 0;
        state_code(p, &p->states[i], p->states[i].assignment, bits, &nbits, &value, &mask);
        if (mask != all)
            fail_at(p, p->states[i].line, p->states[i].col, "the state '%s' does not name every "
                    "state bit", p->states[i].name);
        for (int j = 0; j < i; j++)
            if (code[j] == code[i])
                fail_at(p, p->states[i].line, p->states[i].col, "the states '%s' and '%s' have "
                        "the same state bits", p->states[j].name, p->states[i].name);
    }
    /* targets and defaults */
    int global_default = p->default_branch;
    if (p->default_token && global_default == DEFAULT_NONE) {
        global_default = find_state(p, p->default_token->text);
        if (global_default < 0)
            fail_at(p, p->default_token->line, p->default_token->col, "'%s' is not a state",
                    p->default_token->text);
    }
    for (int i = 0; i < p->nstates; i++) {
        pal_state_t *st = &p->states[i];
        for (int k = 0; k < st->nbranches; k++) {
            st->target[k] = find_state(p, st->target_token[k]->text);
            if (st->target[k] < 0)
                fail_at(p, st->target_token[k]->line, st->target_token[k]->col,
                        "'%s' is not a state", st->target_token[k]->text);
        }
        if (st->default_token) {
            st->default_target = find_state(p, st->default_token->text);
            if (st->default_target < 0)
                fail_at(p, st->default_token->line, st->default_token->col, "'%s' is not a state",
                        st->default_token->text);
        } else if (global_default == DEFAULT_HOLD) {
            st->default_target = i;
        } else if (global_default == DEFAULT_NEXT) {
            if (i + 1 == p->nstates)
                fail_at(p, st->line, st->col, "NEXT_STATE: '%s' is the last state", st->name);
            st->default_target = i + 1;
        } else {
            st->default_target = global_default;
        }
    }
    for (int i = 0; i < p->nstates; i++) p->states[i].code = code[i];
    memcpy(p->state_bit, bits, sizeof(bits));
    p->nstate_bits = nbits;
    if (p->start_state >= 0) {
        /* the registers power up false: a bit true in the START_UP state
         * is held complemented */
        for (int b = 0; b < nbits; b++)
            if (code[p->start_state] & (UINT64_C(1) << b))
                p->start_true[p->nstart_true++] = bits[b];
    }
    /* for each state: the condition of each branch, and of its default */
    pal_expr_t **otherwise = pal_alloc(p, (size_t)p->nstates * sizeof(pal_expr_t *));
    for (int i = 0; i < p->nstates; i++) {
        pal_state_t *st = &p->states[i];
        pal_expr_t *any = NULL;
        for (int k = 0; k < st->nbranches; k++) any = or_expr(p, any, st->condition[k]);
        otherwise[i] = any ? node(p, E_NOT, 0, any, NULL) : node(p, E_CONST, 1, NULL, NULL);
    }
    /* the next state: a bit is set by every branch into a state where it
     * is true; overlapping branches add their state bits */
    for (int b = 0; b < nbits; b++) {
        pal_expr_t *next = NULL;
        for (int i = 0; i < p->nstates; i++) {
            pal_state_t *st = &p->states[i];
            for (int k = 0; k < st->nbranches; k++)
                if (code[st->target[k]] & (UINT64_C(1) << b))
                    next = or_expr(p, next, node(p, E_AND, 0, is[i], st->condition[k]));
            if (st->default_target >= 0 && (code[st->default_target] & (UINT64_C(1) << b)))
                next = or_expr(p, next, node(p, E_AND, 0, is[i], otherwise[i]));
        }
        if (!next) next = node(p, E_CONST, 0, NULL, NULL);
        append_state_equation(p, bits[b], EQ_REG, next, p->state_line);
    }
    /* the outputs */
    for (int o = 0; o < noutputs; o++) {
        int signal = outputs[o], kind = -1, line = p->state_line;
        for (int b = 0; b < nbits; b++)
            if (bits[b] == signal)
                fail_at(p, p->state_line, 0, "'%s' is a state bit and an output of the states",
                        p->signals[signal].name);
        for (int i = 0; i < p->nstates; i++) {
            pal_state_t *st = &p->states[i];
            if (!st->outputs_line) continue;
            if (kind >= 0 && st->outputs_kind != kind)
                fail_at(p, st->outputs_line, 0, "the outputs of the states use both '=' and ':='");
            kind = st->outputs_kind;
            line = st->outputs_line;
        }
        if (p->signals[signal].declared_registered || p->signals[signal].registered) kind = EQ_REG;
        pal_expr_t *e = NULL;
        if (p->mealy) {
            /* a registered output takes the value of the branch at the clock */
            for (int i = 0; i < p->nstates; i++) {
                pal_state_t *st = &p->states[i];
                pal_expr_t *any = NULL;
                for (int k = 0; k < st->noutputs; k++) {
                    if (output_value(p, st->output_value[k], signal, st->outputs_line, 0))
                        e = or_expr(p, e, node(p, E_AND, 0, is[i], st->output_condition[k]));
                    any = or_expr(p, any, st->output_condition[k]);
                }
                if (output_value(p, st->output_default, signal, st->outputs_line, 0))
                    e = or_expr(p, e, any ? node(p, E_AND, 0, is[i], node(p, E_NOT, 0, any, NULL))
                                          : is[i]);
            }
        } else {
            /* a registered output takes the value of the state at the clock */
            for (int i = 0; i < p->nstates; i++)
                if (output_value(p, p->states[i].output_default, signal, line, 0))
                    e = or_expr(p, e, is[i]);
        }
        if (!e) e = node(p, E_CONST, 0, NULL, NULL);
        append_state_equation(p, signal, kind, e, line);
    }
}

static void parse_equations(pal_t *p)
{
    parse_conditions(p);
    p->pos = 0;
    if (p->state_first) parse_state_segment(p, p->state_first, 1);
    while (peek(p)->type != T_END) {
        const pal_token_t *t = peek(p);
        if (is_word(t, "STATE")) {
            take(p);
            parse_state_segment(p, t->line, t->col);
        } else if (is_word(t, "CONDITIONS")) {
            p->pos = p->conditions_end;
        } else if (is_word(t, "EQUATIONS")) {
            take(p);
        } else {
            parse_statement(p, NULL);
        }
    }
    merge_branches(p);
    build_state_machine(p);
}

/* An output that is declared REGISTERED, that is always registered (the
 * PAL16R8 outputs) or that has a clock term is registered also when its
 * equation is written with "=".  One declared COMBINATORIAL is left to the
 * device (the registers of the P32R16 banks can be bypassed). */
static void registered_outputs(pal_t *p)
{
    const pal_device_t *d = &p->device;
    const uint64_t registers = (UINT64_C(1) << FN_D) | (UINT64_C(1) << FN_D_SPECIAL);
    for (int i = 0; i < p->nequations; i++) {
        pal_equation_t *eq = &p->equations[i];
        pal_signal_t *s = &p->signals[eq->signal];
        if (eq->kind != EQ_COMB || s->global || s->pin < 1 || s->pin > d->pins + d->nodes) continue;
        uint64_t f = d->functions[s->pin];
        int clocked = 0;
        for (int j = 0; j < p->nequations; j++)
            if (p->equations[j].signal == eq->signal && p->equations[j].kind == EQ_CLKF) clocked = 1;
        int always = (f & registers) && !(f & (UINT64_C(1) << FN_OE)) && !s->declared_combinatorial;
        if (always || clocked || s->declared_registered) {
            eq->kind = EQ_REG;
            s->registered = 1;
        }
    }
}

/* A GAL16V8 or GAL20V8 without registers and enables is compiled in its
 * simple mode, which has no inputs on two of its outputs. A design that
 * reads such a pin as an input needs the mode with output enables. */
static void choose_mode(pal_t *p, const char *library)
{
    pal_device_t *d = &p->device;
    const char *simple_name = NULL, *enabled_name = NULL;
    for (int i = 0; i < d->alternatives; i++) {
        if (d->condition[i] == ALTERNATIVE_ALWAYS) simple_name = d->alternative[i];
        if (d->condition[i] == ALTERNATIVE_USES_OE) enabled_name = d->alternative[i];
    }
    if (!simple_name || !enabled_name) return;
    for (int i = 0; i < p->nequations; i++)
        if (p->equations[i].kind != EQ_COMB) return;
    pal_device_t simple;
    memset(&simple, 0, sizeof(simple));
    load_device(p, library, simple_name, p->chip_line, &simple);
    for (int i = 0; i < p->nsignals; i++) {
        const pal_signal_t *s = &p->signals[i];
        if (!s->node && s->used && !s->defined && s->pin <= simple.pins && !simple.usable[s->pin]) {
            char name[sizeof(d->alternative[0])];
            strcpy(name, enabled_name);
            memset(d, 0, sizeof(*d));
            load_device(p, library, name, p->chip_line, d);
            return;
        }
    }
}

/* ---------------------------------------------------------------------- */
/* Output                                                                 */

typedef struct {
    pal_t *p;
    char *text;
    size_t length, cap;
} pal_buffer_t;

static void put_n(pal_buffer_t *b, const char *text, size_t n)
{
    /* an empty buffer has no text yet: the first call allocates it */
    if (!b->text || b->length + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 256;
        while (cap < b->length + n + 1) cap *= 2;
        char *grown = realloc(b->text, cap);
        if (!grown) fail_at(b->p, 0, 0, "out of memory");
        b->text = grown;
        b->cap = cap;
    }
    memcpy(b->text + b->length, text, n);
    b->length += n;
    b->text[b->length] = '\0';
}

static void put(pal_buffer_t *b, const char *text)
{
    put_n(b, text, strlen(text));
}

static void write_expr(const pal_t *p, pal_buffer_t *out, const pal_expr_t *e, int parent)
{
    static const char *const k_ops[] = { "", "", "", " & ", " # ", " $ ", " $ " };
    switch (e->op) {
    case E_VAR:
        put(out, p->signals[e->value].cupl);
        return;
    case E_CONST:
        put(out, e->value ? "'b'1" : "'b'0");
        return;
    case E_NOT:
        put(out, "!");
        write_expr(p, out, e->a, E_NOT);
        return;
    default:
        break;
    }
    /* parentheses unless the parent is the same associative operator */
    int bare = parent == e->op && e->op != E_XNOR;
    if (e->op == E_XNOR) put(out, "!(");
    else if (!bare) put(out, "(");
    write_expr(p, out, e->a, e->op);
    put(out, k_ops[e->op]);
    write_expr(p, out, e->b, e->op);
    if (!bare || e->op == E_XNOR) put(out, ")");
}

static void write_header_field(FILE *out, const char *key, const char *value)
{
    fprintf(out, "%-9s", key);
    if (value) {
        for (const char *c = value; *c; c++) {
            /* a header field ends at ';'; keep comments and other
             * characters than printable ASCII out of it */
            if (*c == ';' || (unsigned char)*c < 32 || (unsigned char)*c > 126) fputc(' ', out);
            else if (*c == '/' && c[1] == '*') fputc('|', out);
            else if (*c == '*' && c[1] == '/') fputc('|', out);
            else fputc(*c, out);
        }
    }
    fputs(";\n", out);
}

/* the expression is one signal: its index, with *negated set */
static int single_signal(const pal_expr_t *e, int *negated)
{
    *negated = 0;
    while (e->op == E_NOT) {
        *negated = !*negated;
        e = e->a;
    }
    return e->op == E_VAR ? e->value : -1;
}

/* Is the equation the dedicated clock or enable pin the device uses
 * anyway?  Such .CLKF and .TRST equations have no CUPL counterpart. */
static int implied_control(pal_t *p, const pal_equation_t *eq)
{
    const pal_device_t *d = &p->device;
    const pal_signal_t *s = &p->signals[eq->signal];
    uint64_t functions = s->pin <= d->pins + d->nodes ? d->functions[s->pin] : 0;
    int negated, index = single_signal(eq->expr, &negated);
    const pal_signal_t *control = index >= 0 ? &p->signals[index] : NULL;
    int dedicated = control && !control->node;
    if (eq->kind == EQ_CLKF) {
        if (functions & (UINT64_C(1) << FN_CK)) return 0;
        if (dedicated && d->clock[control->pin]) {
            if (negated != control->inverted)
                warn_at(p, eq->line, eq->col, "the registers of the %s are clocked on the rising "
                        "edge of pin %d; the inverted clock is ignored", d->name, control->pin);
            return 1;
        }
        return 0;
    }
    if (eq->kind != EQ_TRST) return 0;
    int own = (functions & (UINT64_C(1) << FN_OE)) != 0;
    if (dedicated && d->enable[control->pin] && (!own || s->registered)) {
        /* the pin enables the outputs when it is low */
        if (negated == control->inverted)
            warn_at(p, eq->line, eq->col, "pin %d enables the outputs when it is low; "
                    "this .TRST equation is ignored", control->pin);
        return 1;
    }
    if (!own) {
        warn_at(p, eq->line, eq->col, "pin %d of the %s has no output enable term; "
                "this .TRST equation is ignored", s->pin, d->name);
        return 1;
    }
    return 0;
}

static const char *control_extension(pal_t *p, const pal_equation_t *eq)
{
    const pal_device_t *d = &p->device;
    const pal_signal_t *s = &p->signals[eq->signal];
    uint64_t functions = d->functions[s->pin];
    switch (eq->kind) {
    case EQ_TRST: return "oe";
    case EQ_CLKF: return "ck";
    case EQ_RSTF:
        if (functions & (UINT64_C(1) << FN_AR)) return "ar";
        if (functions & (UINT64_C(1) << FN_SR)) return "sr";
        fail_at(p, eq->line, eq->col, "pin %d of the %s has no reset", s->pin, d->name);
    case EQ_SETF:
        if (functions & (UINT64_C(1) << FN_AP)) return "ap";
        if (functions & (UINT64_C(1) << FN_SP)) return "sp";
        fail_at(p, eq->line, eq->col, "pin %d of the %s has no preset", s->pin, d->name);
    default:
        return "";
    }
}

/* An output pin that the equations never name stays out of the design,
 * so that it does not keep the compiler from a mode without that input.
 * Input pins stay, so that test vectors can drive them. */
static int pin_written(const pal_t *p, const pal_signal_t *s)
{
    if (s->used || s->defined || s->controlled || s->node) return 1;
    return s->pin < 1 || s->pin > p->device.pins || p->device.functions[s->pin] == 0;
}

static void write_assignment(pal_t *p, FILE *out, const char *lhs, const pal_expr_t *expr)
{
    /* CUPL reads lines of up to 255 characters: break before operators */
    pal_buffer_t text = { p, NULL, 0, 0 };
    write_expr(p, &text, expr, -1);
    fprintf(out, "%s = ", lhs);
    int column = (int)strlen(lhs) + 3;
    for (char *c = text.text; *c; ) {
        char *space = strchr(c + 1, ' ');
        size_t n = space ? (size_t)(space - c) : strlen(c);
        if (column + (int)n > 78 && *c == ' ') {
            fputs("\n   ", out);
            column = 3;
        }
        fwrite(c, 1, n, out);
        column += (int)n;
        c += n;
    }
    free(text.text);
    fputs(";\n", out);
}

static int pin_order(const void *a, const void *b)
{
    const pal_signal_t *x = a, *y = b;
    if (x->node != y->node) return x->node - y->node;
    return x->pin - y->pin;
}

/* the header of the design and of its test vectors */
static void write_header(const pal_t *p, FILE *out, const char *name)
{
    write_header_field(out, "Name", name);
    write_header_field(out, "PartNo", p->header[1]);
    write_header_field(out, "Revision", p->header[2]);
    write_header_field(out, "Date", p->header[5]);
    write_header_field(out, "Designer", p->header[3]);
    write_header_field(out, "Company", p->header[4]);
    write_header_field(out, "Assembly", NULL);
    write_header_field(out, "Location", NULL);
    write_header_field(out, "Device", p->device.name);
}

/* one for a name in a list of names separated by spaces */
static int in_list(const char *list, const char *name)
{
    size_t length = strlen(name);
    for (const char *c = list; c && *c; ) {
        while (*c == ' ') c++;
        size_t word = strcspn(c, " ");
        if (word == length && strncasecmp(c, name, length) == 0) return 1;
        c += word;
    }
    return 0;
}

static void write_cupl(pal_t *p, const char *source, const char *name, const char *output)
{
    FILE *out = fopen(output, "w");
    if (!out) fail_at(p, 0, 0, "cannot write '%s'", output);
    const char *base = source + strlen(source);
    while (base > source && base[-1] != '/' && base[-1] != '\\') base--;
    fprintf(out, "/* %s, translated from PALASM */\n", base);
    if (p->header[0]) {
        fputs("/* TITLE ", out);
        for (const char *c = p->header[0]; *c; c++)
            fputc((*c == '*' && c[1] == '/') ? '|' :
                  (unsigned char)*c < 32 || (unsigned char)*c > 126 ? ' ' : *c, out);
        fputs(" */\n", out);
    }
    write_header(p, out, name);
    fputc('\n', out);

    pal_signal_t *sorted = pal_alloc(p, (size_t)(p->nsignals ? p->nsignals : 1) * sizeof(*sorted));
    memcpy(sorted, p->signals, (size_t)p->nsignals * sizeof(*sorted));
    qsort(sorted, (size_t)p->nsignals, sizeof(*sorted), pin_order);
    for (int i = 0; i < p->nsignals; i++) {
        const pal_signal_t *s = &sorted[i];
        if (s->global) continue;
        int unused = !pin_written(p, s);
        fprintf(out, "%s%s %d = %s%s;%s\n", unused ? "/* " : "", s->node ? "PINNODE" : "PIN",
                s->pin, s->inverted ? "!" : "", s->cupl, unused ? " not used */" : "");
    }
    fputc('\n', out);
    for (int i = 0; i < p->nequations; i++) {
        const pal_equation_t *eq = &p->equations[i];
        const pal_signal_t *s = &p->signals[eq->signal];
        char lhs[PAL_NAME_MAX + 16];
        if (s->global) {
            /* GLOBAL.RSTF and GLOBAL.SETF act on every register */
            int written = 0;
            for (int j = 0; j < p->nsignals; j++) {
                if (!p->signals[j].registered) continue;
                pal_equation_t each = *eq;
                each.signal = j;
                snprintf(lhs, sizeof(lhs), "%s.%s", p->signals[j].cupl, control_extension(p, &each));
                write_assignment(p, out, lhs, eq->expr);
                written = 1;
            }
            if (!written)
                warn_at(p, eq->line, eq->col, "there are no registers for the GLOBAL equation");
            continue;
        }
        if (implied_control(p, eq)) continue;
        if (eq->kind == EQ_COMB && in_list(p->complement, s->cupl)) {
            /* the same function, minimized from the other side */
            fprintf(out, "/* %s is written as the complement of its equation, to fit the "
                    "product terms of the output */\n", s->cupl);
            snprintf(lhs, sizeof(lhs), "%s%s", eq->inverted ? "" : "!", s->cupl);
            write_assignment(p, out, lhs, complement(p, eq->expr, 1));
            size_t used = strlen(p->complemented_names);
            snprintf(p->complemented_names + used, sizeof(p->complemented_names) - used, "%s%s",
                     p->complemented++ ? ", " : "", s->cupl);
            continue;
        }
        if (eq->kind == EQ_COMB) snprintf(lhs, sizeof(lhs), "%s%s", eq->inverted ? "!" : "", s->cupl);
        else if (eq->kind == EQ_REG) snprintf(lhs, sizeof(lhs), "%s%s.d", eq->inverted ? "!" : "", s->cupl);
        else snprintf(lhs, sizeof(lhs), "%s.%s", s->cupl, control_extension(p, eq));
        write_assignment(p, out, lhs, eq->expr);
    }
    int failed = ferror(out) != 0;
    if (fclose(out)) failed = 1;
    if (failed) {
        unlink(output);
        fail_at(p, 0, 0, "cannot write '%s'", output);
    }
}

/* ---------------------------------------------------------------------- */

static char *read_source(pal_t *p, const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) fail_at(p, 0, 0, "cannot open the design");
    char *text = pal_alloc(p, PAL_SOURCE_MAX + 1);
    size_t length = fread(text, 1, PAL_SOURCE_MAX + 1, fp);
    int error = ferror(fp);
    fclose(fp);
    if (error) fail_at(p, 0, 0, "cannot read the design");
    if (length > PAL_SOURCE_MAX) fail_at(p, 0, 0, "the design is larger than 4 MiB");
    text[length] = '\0';
    for (size_t i = 0; i < length; i++) {
        if (text[i] == '\r' && text[i + 1] != '\n') text[i] = '\n';  /* CR line ends */
        else if (text[i] == '\r' || text[i] == '\t' || text[i] == '\f' || text[i] == 0x1a) text[i] = ' ';
        else if (text[i] == '\0') fail_at(p, 0, 0, "the design contains a NUL character");
    }
    return text;
}

/* ---------------------------------------------------------------------- */
/* SIMULATION                                                             */

#define PAL_VECTORS_MARK "/* Test vectors from the SIMULATION section of "

typedef struct {
    pal_t *p;
    int *signal;                    /* per column: the signal */
    int columns;
    char *drive;                    /* per column: '0', '1', 'X' or 0 */
    char *changed;                  /* per column: set since the last vector */
    char *vector;                   /* the vector being built */
    int open;                       /* vector holds a vector not written yet */
    int registers;                  /* the design has registers */
    pal_buffer_t out;
    int vectors;
} pal_sim_t;

static int sim_column(const pal_sim_t *sim, int signal)
{
    for (int c = 0; c < sim->columns; c++)
        if (sim->signal[c] == signal) return c;
    return -1;
}

static void sim_flush(pal_sim_t *sim)
{
    if (!sim->open) return;
    put_n(&sim->out, sim->vector, (size_t)sim->columns);
    put_n(&sim->out, "\n", 1);
    sim->open = 0;
    sim->vectors++;
}

/* start a vector with the inputs as they are driven now */
static void sim_start(pal_sim_t *sim)
{
    sim_flush(sim);
    for (int c = 0; c < sim->columns; c++) {
        const pal_signal_t *s = &sim->p->signals[sim->signal[c]];
        char drive = sim->drive[c];
        if (s->defined) sim->vector[c] = drive ? drive : '*';
        else sim->vector[c] = drive ? drive : 'X';
    }
    sim->open = 1;
    memset(sim->changed, 0, (size_t)sim->columns);
}

/* A value of a SETF, CHECK or PRELOAD word: the signal is true without a
 * slash; the vectors give the levels of the logical signals. */
static int sim_value(const pal_sim_t *sim, const char *word, int *column, int line)
{
    pal_t *p = sim->p;
    int inverted = *word == '/';
    char name[PAL_NAME_MAX + 1];
    fusecraft_strcpy_trunc(name, sizeof(name), word + inverted);
    upper(name);
    int signal = find_signal(p, name);
    *column = signal < 0 ? -1 : sim_column(sim, signal);
    if (*column < 0) {
        warn_at(p, line, 0, "the SIMULATION section names '%s', which is not a pin of the "
                "design; no test vectors are written", name);
        return -1;
    }
    return !inverted;
}

/* CLOCKF without a name pulses the dedicated clock pin */
static int sim_clock(pal_sim_t *sim, int clock, int line)
{
    if (clock < 0) {
        warn_at(sim->p, line, 0, "CLOCKF without a signal needs the clock pin of the %s in the "
                "design; no test vectors are written", sim->p->device.name);
        return 0;
    }
    sim_start(sim);
    sim->vector[clock] = sim->registers ? 'C' : '0';
    sim->drive[clock] = '0';
    return 1;
}

static int sim_command(const char *word)
{
    static const char *const k_commands[] = {
        "SETF", "CLOCKF", "CHECK", "CHECKQ", "TRACE_ON", "TRACE_OFF"
    };
    for (size_t i = 0; i < sizeof(k_commands) / sizeof(k_commands[0]); i++)
        if (strcasecmp(word, k_commands[i]) == 0) return (int)i;
    return -1;
}

enum { SIM_SETF, SIM_CLOCKF, SIM_CHECK, SIM_CHECKQ, SIM_TRACE_ON, SIM_TRACE_OFF };

/* Translate the SIMULATION section into CUPL test vectors.  Returns the
 * vectors, or NULL when the section uses something without a CUPL
 * counterpart (a warning says what). */
static char *translate_simulation(pal_t *p, char *text, int first_line)
{
    pal_sim_t sim;
    memset(&sim, 0, sizeof(sim));
    sim.p = p;
    sim.out.p = p;
    sim.signal = pal_alloc(p, ((size_t)p->nsignals + 1) * sizeof(int));
    for (int pin = 1; pin <= p->device.pins; pin++)
        for (int i = 0; i < p->nsignals; i++) {
            const pal_signal_t *s = &p->signals[i];
            if (s->pin == pin && !s->node && !s->global && pin_written(p, s)) sim.signal[sim.columns++] = i;
        }
    if (!sim.columns) return NULL;
    for (int i = 0; i < p->nsignals; i++)
        if (p->signals[i].registered) sim.registers = 1;
    sim.drive = pal_alloc(p, (size_t)sim.columns);
    sim.changed = pal_alloc(p, (size_t)sim.columns);
    sim.vector = pal_alloc(p, (size_t)sim.columns + 1);
    int clock = -1;                 /* the column of the dedicated clock */
    for (int c = 0; c < sim.columns; c++)
        if (p->device.clock[p->signals[sim.signal[c]].pin] && !p->signals[sim.signal[c]].defined)
            clock = c;

    int command = -1, line = first_line, ok = 1, names = 0;
    for (char *c = text; *c && ok; ) {
        /* the next word; ';' starts a comment that ends with the line */
        if (*c == '\n') { line++; c++; continue; }
        if (isspace((unsigned char)*c) || *c == ',') { c++; continue; }
        if (*c == ';') { while (*c && *c != '\n') c++; continue; }
        char *start = c;
        while (*c && !isspace((unsigned char)*c) && *c != ';' && *c != ',') c++;
        char word[PAL_NAME_MAX + 2];
        size_t n = (size_t)(c - start);
        if (n >= sizeof(word)) n = sizeof(word) - 1;
        memcpy(word, start, n);
        word[n] = '\0';

        int next = sim_command(word);
        if (next >= 0) {
            if (command == SIM_CLOCKF && !names && !sim_clock(&sim, clock, line)) { ok = 0; break; }
            command = next;
            names = 0;
            continue;
        }
        static const char *const k_unsupported[] = {
            "FOR", "WHILE", "IF", "THEN", "ELSE", "BEGIN", "END", "DO", "TO", "VECTOR", "BASE",
            "PRELOAD", "PRLDF"     /* register contents, not levels of signals */
        };
        int unsupported = command < 0 ||
                          (!isalnum((unsigned char)word[0]) && word[0] != '/' && word[0] != '_');
        for (size_t k = 0; k < sizeof(k_unsupported) / sizeof(k_unsupported[0]); k++)
            if (strcasecmp(word, k_unsupported[k]) == 0) unsupported = 1;
        if (unsupported) {
            for (char *u = word; *u; u++) *u = (char)toupper((unsigned char)*u);
            warn_at(p, line, 0, "the SIMULATION section uses %s, which is not translated; no "
                    "test vectors are written", word);
            ok = 0;
            break;
        }
        if (command == SIM_TRACE_ON || command == SIM_TRACE_OFF) continue;
        names++;
        char state_name[PAL_NAME_MAX + 1];
        fusecraft_strcpy_trunc(state_name, sizeof(state_name), word);
        upper(state_name);
        int state = find_signal(p, state_name) < 0 ? find_state(p, state_name) : -1;
        if (state >= 0 && (command == SIM_CHECK || command == SIM_CHECKQ)) {
            /* CHECK S: the state bits of the state */
            if (!sim.open) sim_start(&sim);
            for (int b = 0; b < p->nstate_bits; b++) {
                int column = sim_column(&sim, p->state_bit[b]);
                if (column < 0) {
                    warn_at(p, line, 0, "CHECK %s: the state bit '%s' is not a pin; no test "
                            "vectors are written", state_name, p->signals[p->state_bit[b]].name);
                    ok = 0;
                    break;
                }
                if (strchr("HL", sim.vector[column])) sim_start(&sim);
            }
            for (int b = 0; ok && b < p->nstate_bits; b++)
                sim.vector[sim_column(&sim, p->state_bit[b])] =
                    (p->states[state].code >> b) & 1 ? 'H' : 'L';
            continue;
        }
        int column;
        int value = sim_value(&sim, word, &column, line);
        if (value < 0) { ok = 0; break; }
        const pal_signal_t *s = &p->signals[sim.signal[column]];
        switch (command) {
        case SIM_SETF:
            /* the vector before applies the old levels; a signal set twice
             * gets a vector in between, so that no edge is lost */
            if (sim.open) {
                sim_flush(&sim);
            } else if (sim.changed[column] && sim.drive[column] != '0' + value) {
                sim_start(&sim);
                sim_flush(&sim);
            }
            sim.drive[column] = (char)('0' + value);
            sim.changed[column] = 1;
            break;
        case SIM_CLOCKF:
            if (s->defined) {
                warn_at(p, line, 0, "CLOCKF %s: '%s' is an output; no test vectors are written",
                        s->name, s->name);
                ok = 0;
                break;
            }
            sim_start(&sim);
            /* a design without registers sees no pulse, only the level after it */
            sim.vector[column] = sim.registers ? (value ? 'C' : 'K') : (char)('0' + !value);
            sim.drive[column] = (char)('0' + !value);
            break;
        case SIM_CHECK:
        case SIM_CHECKQ:
            if (!s->defined) {
                warn_at(p, line, 0, "CHECK %s: '%s' is not an output; no test vectors are written",
                        s->name, s->name);
                ok = 0;
                break;
            }
            if (!sim.open || strchr("HL", sim.vector[column])) sim_start(&sim);
            sim.vector[column] = value ? 'H' : 'L';
            break;
        }
    }
    if (ok && command == SIM_CLOCKF && !names && !sim_clock(&sim, clock, line)) ok = 0;
    if (!ok) { free(sim.out.text); return NULL; }
    if (!sim.open && memchr(sim.changed, 1, (size_t)sim.columns)) sim_start(&sim);
    sim_flush(&sim);
    if (!sim.vectors) { free(sim.out.text); return NULL; }

    /* the ORDER line, wrapped */
    pal_buffer_t order = { p, NULL, 0, 0 };
    put_n(&order, "ORDER:", 6);
    size_t width = 6;
    for (int k = 0; k < sim.columns; k++) {
        const char *name = p->signals[sim.signal[k]].cupl;
        if (width + strlen(name) + 2 > 76) { put_n(&order, "\n      ", 7); width = 6; }
        put_n(&order, " ", 1);
        put_n(&order, name, strlen(name));
        put_n(&order, k + 1 < sim.columns ? "," : ";", 1);
        width += strlen(name) + 2;
    }
    put_n(&order, "\n\nVECTORS:\n", 11);
    put_n(&order, sim.out.text, sim.out.length);
    free(sim.out.text);
    return order.text;
}

/* Write <design>.si from the SIMULATION section.  A .si file that cupl
 * did not write is the user's and stays; one it wrote goes when the
 * design no longer gives vectors. */
static void write_vectors(pal_t *p, const char *source, const char *name, const char *path)
{
    char first[sizeof(PAL_VECTORS_MARK)] = "";
    FILE *old = fopen(path, "rb");
    int ours = 1;
    if (old) {
        ours = fread(first, 1, sizeof(first) - 1, old) == sizeof(first) - 1 &&
               memcmp(first, PAL_VECTORS_MARK, sizeof(first) - 1) == 0;
        fclose(old);
    }
    char *vectors = NULL;
    if (p->simulation_line) {
        if (!ours) {
            warn_at(p, p->simulation_line, 0, "'%s' was not written by cupl; the SIMULATION "
                    "section is not translated", path);
            return;
        }
        char *text = read_source(p, source);
        char *c = text;
        for (int line = 1; line <= p->simulation_line && *c; c++)
            if (*c == '\n') line++;
        vectors = translate_simulation(p, c, p->simulation_line + 1);
    }
    if (!vectors) {
        if (old && ours) unlink(path);
        return;
    }
    FILE *out = fopen(path, "wb");
    if (!out) {
        free(vectors);
        fail_at(p, 0, 0, "cannot write '%s'", path);
    }
    const char *base = strrchr(source, '/');
    fprintf(out, "%s%s; written by cupl */\n", PAL_VECTORS_MARK, base ? base + 1 : source);
    write_header(p, out, name);
    fputc('\n', out);
    fputs(vectors, out);
    free(vectors);
    int failed = ferror(out) != 0;
    if (fclose(out)) failed = 1;
    if (failed) {
        unlink(path);
        fail_at(p, 0, 0, "cannot write '%s'", path);
    }
}

static int translate(const char *source, const char *library, const char *device,
                     const char *name, const char *output, const char *vectors,
                     const char *complement, char *done, size_t done_size, FILE *err)
{
    pal_t *volatile p = calloc(1, sizeof(pal_t));
    if (!p) {
        fprintf(err, "%s: error: out of memory\n", source);
        return 1;
    }
    p->path = source;
    p->err = err;
    p->complement = complement;
    p->selected = device && *device ? device : NULL;
    int result = 1;
    if (setjmp(p->fail) == 0) {
        int first_equation_line;
        p->text = read_source(p, source);
        parse_declarations(p, &first_equation_line);
        char mapped[DL_ENTRY_NAME_SIZE + 1];
        if (device && *device) {
            fusecraft_strcpy_trunc(mapped, sizeof(mapped), device);
        } else if (!map_device(library, p->chip_device, mapped, sizeof(mapped))) {
            /* a part without its own entry that a library device can stand in for */
            const char *instead = strncasecmp(p->chip_device, "85C220", 6) == 0 ? "GAL16V8 (g16v8)" : NULL;
            if (instead)
                fail_at(p, p->chip_line, 0, "the device '%s' is not in the library; to compile "
                        "the design for a %s, name that device on the command line",
                        p->chip_device, instead);
            fail_at(p, p->chip_line, 0, "the device '%s' is not in the library; select one "
                    "on the command line", p->chip_device);
        }
        if (is_mach(mapped))
            fail_at(p, p->chip_line, 0, "'%s' is a MACH device: a .pds file for a MACH device is "
                    "a MachXL design, which machxl from OpenMACHXL compiles", mapped);
        load_device(p, library, mapped, p->chip_line, &p->device);
        if (p->device.fitter)
            fail_at(p, p->chip_line, 0, "the %s is fitted by a fitter; PALASM designs are "
                    "compiled for PAL and GAL devices", p->device.name);
        check_pins(p, p->listed);
        tokenize(p, first_equation_line);
        parse_equations(p);
        registered_outputs(p);
        if (!p->selected) choose_mode(p, library);
        assign_cupl_names(p);
        write_cupl(p, source, name, output);
        if (vectors) write_vectors(p, source, name, vectors);
        result = complement ? p->complemented : 0;
        if (done) fusecraft_strcpy_trunc(done, done_size, p->complemented_names);
    } else if (complement) {
        result = -1;
    }
    free(p->signals);
    free(p->equations);
    free(p->tokens);
    for (int i = 0; i < p->nblocks; i++) free(p->blocks[i]);
    free(p->blocks);
    free(p);
    return result;
}

int palasm_to_cupl(const char *source, const char *library, const char *device,
                   const char *name, const char *output, const char *vectors, FILE *err)
{
    return translate(source, library, device, name, output, vectors, NULL, NULL, 0, err);
}

int cupl_is_palasm_source(const char *path)
{
    const char *dot = strrchr(path, '.');
    const char *slash = strrchr(path, '/');
    return dot && (!slash || dot > slash) && !strcasecmp(dot, ".pds");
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

/* The paths of the CUPL source and the test vectors of a PALASM design,
 * and the Name of the generated design */
static int palasm_paths(const struct cupl_options *opt, char *input, size_t size,
                        char *vectors, size_t vectors_size, char *name, size_t name_size)
{
    char stem[PATH_MAX];
    if (!derived_path(opt->source, ".cupl", input, size) ||
        !derived_path(opt->source, "", stem, sizeof(stem)) ||
        !derived_path(opt->source, ".si", vectors, vectors_size)) {
        fprintf(stderr, "PALASM: the design path is too long.\n");
        return 0;
    }
    const char *base = strrchr(stem, '/');
    base = base ? base + 1 : stem;
    if (!base[0] || strlen(base) >= name_size) {
        fprintf(stderr, "PALASM: the design basename must contain 1 to %d characters.\n",
                (int)name_size - 1);
        return 0;
    }
    strcpy(name, base);
    return 1;
}

int cupl_prepare_palasm(const struct cupl_options *opt, char *input, size_t size)
{
    char vectors[PATH_MAX], name[64];
    input[0] = '\0';
    if (!cupl_is_palasm_source(opt->source)) return 0;
    if (!palasm_paths(opt, input, size, vectors, sizeof(vectors), name, sizeof(name))) {
        input[0] = '\0';
        return 1;
    }
    printf("Translating PALASM design %s\n", opt->source);
    fflush(stdout);
    if (palasm_to_cupl(opt->source, opt->library, opt->device[0] ? opt->device : NULL,
                       name, input, vectors, stderr)) {
        input[0] = '\0';
        return 1;
    }
    return 0;
}

int cupl_palasm_complement(const struct cupl_options *opt, const char *names, char *done,
                           size_t done_size)
{
    char input[PATH_MAX], vectors[PATH_MAX], name[64];
    if (!palasm_paths(opt, input, sizeof(input), vectors, sizeof(vectors), name, sizeof(name)))
        return -1;
    return translate(opt->source, opt->library, opt->device[0] ? opt->device : NULL,
                     name, input, NULL, names, done, done_size, stderr);
}
