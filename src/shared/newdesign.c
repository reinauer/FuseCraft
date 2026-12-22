/*
 * newdesign.c - the starting files of a new design, see newdesign.h.
 */
#include "newdesign.h"
#include "devlib.h"
#include "le.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* -------------------------------------------------------------------------
 * Text: a growing buffer, column widths in UTF-16 code units
 * ------------------------------------------------------------------------- */

struct buf {
    char *p;
    size_t len;
    size_t cap;
    int failed;
};

static void buf_grow(struct buf *b, size_t extra)
{
    size_t want;
    char *p;
    if (b->failed) return;
    want = b->len + extra + 1;
    if (want <= b->cap) return;
    if (want < 256) want = 256;
    if (want < b->cap * 2) want = b->cap * 2;
    p = (char *)realloc(b->p, want);
    if (!p) {
        b->failed = 1;
        return;
    }
    b->p = p;
    b->cap = want;
}

static void put_n(struct buf *b, const char *s, size_t n)
{
    buf_grow(b, n);
    if (b->failed) return;
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = '\0';
}

static void put(struct buf *b, const char *s)
{
    put_n(b, s ? s : "", s ? strlen(s) : 0);
}

static void put_char(struct buf *b, char c)
{
    put_n(b, &c, 1);
}

static void put_int(struct buf *b, int v)
{
    char num[16];
    snprintf(num, sizeof(num), "%d", v);
    put(b, num);
}

/* The text of a buffer (an empty string for an empty buffer), or NULL if
 * the memory ran out; the buffer gives it up. */
static char *buf_take(struct buf *b)
{
    char *p;
    if (b->failed) {
        free(b->p);
        b->p = NULL;
        return NULL;
    }
    if (!b->p) {
        p = (char *)malloc(1);
        if (p) p[0] = '\0';
        return p;
    }
    p = b->p;
    b->p = NULL;
    b->len = b->cap = 0;
    return p;
}

static void buf_free(struct buf *b)
{
    free(b->p);
    b->p = NULL;
}

/* The length of UTF-8 text in UTF-16 code units: characters beyond the
 * Basic Multilingual Plane take two. */
static size_t u16_len(const char *s, size_t n)
{
    size_t units = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((c & 0xc0) != 0x80) units += c >= 0xf0 ? 2 : 1;
    }
    return units;
}

/* Spaces after the text from `start` to the end of the buffer up to
 * `width` columns (never cutting the text). */
static void pad_from(struct buf *b, size_t start, size_t width)
{
    size_t units;
    if (b->failed) return;
    units = u16_len(b->p + start, b->len - start);
    while (units++ < width) put_char(b, ' ');
}

static const char *str(const char *s)
{
    return s ? s : "";
}

/* -------------------------------------------------------------------------
 * Languages
 * ------------------------------------------------------------------------- */

static const char *const language_names[ND_LANGUAGES] = {
    "CUPL", "Verilog", "VHDL", "ABEL-HDL", "PALASM"};
static const char *const language_suffixes[ND_LANGUAGES] = {
    "pld", "v", "vhd", "abl", "pds"};
static const char *const language_filters[ND_LANGUAGES] = {
    "CUPL Source Files (*.pld *.PLD)",
    "Verilog Source Files (*.v *.sv)",
    "VHDL Source Files (*.vhd *.vhdl)",
    "ABEL-HDL Source Files (*.abl *.ABL)",
    "PALASM Source Files (*.pds *.PDS)"};
static const char *const language_keys[ND_LANGUAGES] = {
    "cupl", "verilog", "vhdl", "abel", "palasm"};

static int valid_language(int language)
{
    return language >= 0 && language < ND_LANGUAGES;
}

const char *nd_language_name(int language)
{
    return valid_language(language) ? language_names[language] : NULL;
}

const char *nd_source_suffix(int language)
{
    return valid_language(language) ? language_suffixes[language] : NULL;
}

const char *nd_source_filter(int language)
{
    return valid_language(language) ? language_filters[language] : NULL;
}

const char *nd_language_key(int language)
{
    return valid_language(language) ? language_keys[language] : NULL;
}

static int same_text_nocase(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        int ca = (unsigned char)*a, cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z') ca += 'a' - 'A';
        if (cb >= 'A' && cb <= 'Z') cb += 'a' - 'A';
        if (ca != cb) return 0;
    }
    return *a == *b;
}

int nd_language_from_key(const char *key)
{
    static const char *const aliases[][2] = {
        {"pld", "cupl"}, {"v", "verilog"}, {"sv", "verilog"}, {"vhd", "vhdl"},
        {"abl", "abel"}, {"abel-hdl", "abel"}, {"pds", "palasm"}};
    if (!key) return -1;
    for (size_t i = 0; i < sizeof(aliases) / sizeof(aliases[0]); i++) {
        if (same_text_nocase(key, aliases[i][0])) key = aliases[i][1];
    }
    for (int i = 0; i < ND_LANGUAGES; i++) {
        if (same_text_nocase(key, language_keys[i])) return i;
    }
    return -1;
}

void nd_today(char *buf, size_t size)
{
    time_t t = time(NULL);
    const struct tm *tm = localtime(&t);
    if (!size) return;
    if (!tm) {
        buf[0] = '\0';
        return;
    }
    snprintf(buf, size, "%02d/%02d/%04d", tm->tm_mon + 1, tm->tm_mday, tm->tm_year + 1900);
}

/* -------------------------------------------------------------------------
 * The pins as the generated sources name them
 * ------------------------------------------------------------------------- */

struct tpin {
    char *name;     /* the name, or in<i>, out<i>, node<i> */
    const char *pin;   /* the package pin number, or "" */
    int active_low;
    const char *comment;
};

struct tpins {
    struct tpin *pins;
    int count;
};

/* A pin number of digits only (a trailing newline is let through, as the
 * IDE's pattern ^\d+$ does). */
static int plain_number(const char *s)
{
    size_t n = strlen(s), digits = 0;
    while (digits < n && s[digits] >= '0' && s[digits] <= '9') digits++;
    return digits > 0 && (digits == n || (digits + 1 == n && s[digits] == '\n'));
}

static char *default_name(const char *prefix, int index)
{
    char *p = (char *)malloc(strlen(prefix) + 12);
    if (p) sprintf(p, "%s%d", prefix, index);
    return p;
}

static char *copy_text(const char *s)
{
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static void tpins_free(struct tpins *t)
{
    for (int i = 0; i < t->count; i++) free(t->pins[i].name);
    free(t->pins);
    t->pins = NULL;
    t->count = 0;
}

static int tpins_make(struct tpins *t, const struct nd_pin *entries, int count, const char *prefix)
{
    t->count = 0;
    t->pins = NULL;
    if (count <= 0) return 1;
    t->pins = (struct tpin *)calloc((size_t)count, sizeof(*t->pins));
    if (!t->pins) return 0;
    for (int i = 0; i < count; i++) {
        const struct nd_pin *e = &entries[i];
        struct tpin *p = &t->pins[i];
        p->name = str(e->name)[0] ? copy_text(e->name) : default_name(prefix, i);
        t->count = i + 1;
        if (!p->name) {
            tpins_free(t);
            return 0;
        }
        p->pin = plain_number(str(e->number)) ? e->number : "";
        p->active_low = e->active_low != 0;
        p->comment = str(e->comment);
    }
    return 1;
}

/* The inputs, outputs and pinnodes of a spec. */
struct tdesign {
    struct tpins in, out, nodes;
};

static int tdesign_make(struct tdesign *d, const struct nd_spec *spec)
{
    memset(d, 0, sizeof(*d));
    if (tpins_make(&d->in, spec->inputs, spec->ninputs, "in") &&
        tpins_make(&d->out, spec->outputs, spec->noutputs, "out") &&
        tpins_make(&d->nodes, spec->pinnodes, spec->npinnodes, "node")) {
        return 1;
    }
    tpins_free(&d->in);
    tpins_free(&d->out);
    tpins_free(&d->nodes);
    return 0;
}

static void tdesign_free(struct tdesign *d)
{
    tpins_free(&d->in);
    tpins_free(&d->out);
    tpins_free(&d->nodes);
}

/* -------------------------------------------------------------------------
 * Shared pieces of the templates
 * ------------------------------------------------------------------------- */

static void put_date(struct buf *b, const char *date)
{
    char today[16];
    if (str(date)[0]) {
        put(b, date);
        return;
    }
    nd_today(today, sizeof(today));
    put(b, today);
}

/* The header fields, one per line, behind a comment marker: Verilog, VHDL
 * and ABEL-HDL have no statements for them. `quotes` replaces double
 * quotes by single ones (ABEL-HDL). */
static void put_value(struct buf *b, const char *value, int quotes)
{
    for (const char *s = str(value); *s; s++) put_char(b, (quotes && *s == '"') ? '\'' : *s);
}

static void header_comment(struct buf *b, const struct nd_header *h, const char *marker, int quotes)
{
    const char *const keys[9] = {"Name", "PartNo", "Date", "Revision", "Designer",
                                 "Company", "Assembly", "Location", "Device"};
    const char *const values[9] = {h->name, h->partno, h->date, h->revision, h->designer,
                                   h->company, h->assembly, h->location, h->device};
    for (int i = 0; i < 9; i++) {
        size_t start;
        put(b, marker);
        put_char(b, ' ');
        start = b->len;
        put(b, keys[i]);
        pad_from(b, start, 8);
        put_char(b, ' ');
        if (i == 2 && !str(values[i])[0]) {
            put_date(b, NULL);
        } else {
            put_value(b, values[i], quotes);
        }
        put_char(b, '\n');
    }
}

/* Ends a declaration that started at `start` with its description as a
 * comment, then the line. */
static void end_with_comment(struct buf *b, size_t start, const char *marker, const char *comment)
{
    if (str(comment)[0]) {
        pad_from(b, start, 28);
        put_char(b, ' ');
        put(b, marker);
        put_char(b, ' ');
        put(b, comment);
    }
    put_char(b, '\n');
}

/* The placeholder logic every template shares: the first output is the AND
 * of the inputs, the others are 0. Verilog and VHDL ports carry pin levels,
 * so active-low pins are inverted there to keep the CUPL meaning. */
static void and_of_inputs(struct buf *b, const struct tpins *in, const char *op, const char *not_op,
                          int levels)
{
    for (int i = 0; i < in->count; i++) {
        if (i) put(b, op);
        if (levels && in->pins[i].active_low) put(b, not_op);
        put(b, in->pins[i].name);
    }
}

static void vhdl_comment(struct buf *b, const struct tpin *p)
{
    if (p->active_low) put(b, "active low");
    if (p->comment[0]) {
        if (p->active_low) put(b, "; ");
        put(b, p->comment);
    }
}

/* -------------------------------------------------------------------------
 * Module names and unnumbered pins
 * ------------------------------------------------------------------------- */

static void module_name(struct buf *b, const struct nd_spec *spec)
{
    const int vhdl = spec->language == ND_VHDL;
    const char *s = str(spec->header.name);
    struct buf name = {0};

    /* every UTF-16 code unit that is no letter or digit becomes _ */
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            put_char(&name, (char)c);
        } else if ((c & 0xc0) != 0x80) {
            put_char(&name, '_');
            if (c >= 0xf0) put_char(&name, '_');
        }
    }
    if (name.failed) {
        b->failed = 1;
        return;
    }
    if (vhdl && name.p) {
        /* VHDL identifiers have no leading, trailing or doubled underscores */
        size_t w = 0;
        for (size_t r = 0; r < name.len; r++) {
            if (name.p[r] == '_' && (w == 0 || name.p[w - 1] == '_')) continue;
            name.p[w++] = name.p[r];
        }
        while (w > 0 && name.p[w - 1] == '_') w--;
        name.len = w;
        name.p[w] = '\0';
    }
    if (name.len == 0 || (name.p[0] >= '0' && name.p[0] <= '9')) put(b, vhdl ? "d" : "d_");
    if (name.len) put_n(b, name.p, name.len);
    buf_free(&name);
}

char *nd_module_name(const struct nd_spec *spec)
{
    struct buf b = {0};
    module_name(&b, spec);
    return buf_take(&b);
}

void nd_free_strings(char **strings, int count)
{
    if (!strings) return;
    for (int i = 0; i < count; i++) free(strings[i]);
    free(strings);
}

char **nd_unnumbered_pins(const struct nd_spec *spec, int *count)
{
    struct tdesign d;
    const struct tpins *groups[3] = {NULL, NULL, NULL};
    char **names;
    int total = 0, n = 0;

    *count = 0;
    if (!tdesign_make(&d, spec)) return NULL;
    switch (spec->language) {
    case ND_PALASM:
        groups[2] = &d.nodes;
        /* fall through */
    case ND_VERILOG:
    case ND_VHDL:
        groups[0] = &d.in;
        groups[1] = &d.out;
        break;
    default:
        /* a fitter places pins without numbers */
        break;
    }
    for (int g = 0; g < 3; g++) {
        if (groups[g]) total += groups[g]->count;
    }
    names = (char **)calloc((size_t)total + 1, sizeof(*names));
    if (!names) {
        tdesign_free(&d);
        return NULL;
    }
    for (int g = 0; g < 3; g++) {
        if (!groups[g]) continue;
        for (int i = 0; i < groups[g]->count; i++) {
            struct tpin *p = &groups[g]->pins[i];
            if (p->pin[0]) continue;
            names[n++] = p->name;
            p->name = NULL;
        }
    }
    tdesign_free(&d);
    *count = n;
    return names;
}

/* -------------------------------------------------------------------------
 * CUPL
 * ------------------------------------------------------------------------- */

static void cupl_declaration(struct buf *b, const char *keyword, const struct nd_pin *p,
                             const char *prefix, int index)
{
    size_t start = b->len;
    put(b, keyword);
    if (str(p->number)[0]) {
        put_char(b, ' ');
        put(b, p->number);
    }
    pad_from(b, start, 12);
    put(b, " = ");
    if (p->active_low) put_char(b, '!');
    if (str(p->name)[0]) {
        put(b, p->name);
    } else {
        put(b, prefix);
        put_int(b, index);
    }
    put(b, " ;");
    if (str(p->comment)[0]) {
        put(b, " /* ");
        put(b, p->comment);
        put(b, " */");
    }
    put_char(b, '\n');
}

char *nd_cupl_source(const struct nd_spec *spec)
{
    const struct nd_header *h = &spec->header;
    struct buf b = {0};
    int named = 0;

    put(&b, "Name     "); put(&b, h->name); put(&b, " ;\n");
    put(&b, "PartNo   "); put(&b, h->partno); put(&b, " ;\n");
    put(&b, "Date     "); put_date(&b, h->date); put(&b, " ;\n");
    put(&b, "Revision "); put(&b, h->revision); put(&b, " ;\n");
    put(&b, "Designer "); put(&b, h->designer); put(&b, " ;\n");
    put(&b, "Company  "); put(&b, h->company); put(&b, " ;\n");
    put(&b, "Assembly "); put(&b, h->assembly); put(&b, " ;\n");
    put(&b, "Location "); put(&b, h->location); put(&b, " ;\n");
    put(&b, "Device   "); put(&b, h->device); put(&b, " ;\n");
    put(&b, "\n");

    put(&b, "/* *************** INPUT PINS *********************/\n");
    for (int i = 0; i < spec->ninputs; i++) cupl_declaration(&b, "PIN", &spec->inputs[i], "in", i);
    put(&b, "\n");
    put(&b, "/* *************** OUTPUT PINS ********************/\n");
    for (int i = 0; i < spec->noutputs; i++) cupl_declaration(&b, "PIN", &spec->outputs[i], "out", i);
    put(&b, "\n");
    if (spec->npinnodes > 0) {
        put(&b, "/* *************** PINNODES ***********************/\n");
        for (int i = 0; i < spec->npinnodes; i++) {
            cupl_declaration(&b, "PINNODE", &spec->pinnodes[i], "node", i);
        }
        put(&b, "\n");
    }

    put(&b, "/* *************** LOGIC EQUATIONS ****************/\n");
    /* the first output is the AND of the named inputs */
    for (int i = 0; i < spec->ninputs; i++) {
        if (str(spec->inputs[i].name)[0]) named++;
    }
    for (int i = 0; i < spec->noutputs; i++) {
        const struct nd_pin *out = &spec->outputs[i];
        if (str(out->name)[0]) {
            put(&b, out->name);
        } else {
            put(&b, "out");
            put_int(&b, i);
        }
        put(&b, " = ");
        if (i == 0 && named > 0) {
            int first = 1;
            for (int k = 0; k < spec->ninputs; k++) {
                if (!str(spec->inputs[k].name)[0]) continue;
                if (!first) put(&b, " & ");
                put(&b, spec->inputs[k].name);
                first = 0;
            }
        } else {
            put(&b, "'b'0");
        }
        put(&b, " ;\n");
    }
    return buf_take(&b);
}

/* -------------------------------------------------------------------------
 * Verilog
 * ------------------------------------------------------------------------- */

/* A port line: its text, a separator unless it is the last port, and its
 * description. */
static void port_line(struct buf *b, const char *indent, const char *before, const char *name,
                      const char *after, const char *separator, const struct tpin *p,
                      const char *marker)
{
    size_t start = b->len;
    struct buf comment = {0};
    put(b, indent);
    put(b, before);
    put(b, name);
    put(b, after);
    put(b, separator);
    vhdl_comment(&comment, p);
    if (comment.failed) b->failed = 1;
    end_with_comment(b, start, marker, comment.p);
    buf_free(&comment);
}

char *nd_verilog_source(const struct nd_spec *spec)
{
    struct tdesign d;
    struct buf b = {0};
    int ports;

    if (!tdesign_make(&d, spec)) return NULL;
    header_comment(&b, &spec->header, "//", 0);
    put(&b, "//\n");
    put(&b, "// The project settings (.rtl.json) name the device; the pin\n");
    put(&b, "// constraints (.pins) give the package pin of each port.\n");
    put(&b, "\n");

    ports = d.in.count + d.out.count;
    put(&b, "module ");
    module_name(&b, spec);
    if (ports == 0) {
        put(&b, ";\n");
    } else {
        int n = 0;
        put(&b, " (\n");
        for (int i = 0; i < d.in.count; i++, n++) {
            port_line(&b, "    ", "input  wire ", d.in.pins[i].name, "", n + 1 < ports ? "," : "",
                      &d.in.pins[i], "//");
        }
        for (int i = 0; i < d.out.count; i++, n++) {
            port_line(&b, "    ", "output wire ", d.out.pins[i].name, "", n + 1 < ports ? "," : "",
                      &d.out.pins[i], "//");
        }
        put(&b, ");\n");
    }
    put(&b, "\n");

    if (d.nodes.count > 0) {
        put(&b, "    // Buried nodes: declare them as wires or registers.\n");
        for (int i = 0; i < d.nodes.count; i++) {
            size_t start = b.len;
            put(&b, "    // ");
            put(&b, d.nodes.pins[i].name);
            end_with_comment(&b, start, "-", d.nodes.pins[i].comment);
        }
        put(&b, "\n");
    }

    for (int i = 0; i < d.out.count; i++) {
        const int logic = i == 0 && d.in.count > 0;
        put(&b, "    assign ");
        put(&b, d.out.pins[i].name);
        put(&b, " = ");
        if (logic && d.out.pins[i].active_low) {
            put(&b, "~(");
            and_of_inputs(&b, &d.in, " & ", "~", 1);
            put(&b, ")");
        } else if (logic) {
            and_of_inputs(&b, &d.in, " & ", "~", 1);
        } else {
            put(&b, d.out.pins[i].active_low ? "1'b1" : "1'b0");
        }
        put(&b, ";\n");
    }
    if (d.out.count > 0) put(&b, "\n");
    put(&b, "endmodule\n");
    tdesign_free(&d);
    return buf_take(&b);
}

/* -------------------------------------------------------------------------
 * VHDL
 * ------------------------------------------------------------------------- */

char *nd_vhdl_source(const struct nd_spec *spec)
{
    struct tdesign d;
    struct buf b = {0};
    int ports;

    if (!tdesign_make(&d, spec)) return NULL;
    header_comment(&b, &spec->header, "--", 0);
    put(&b, "--\n");
    put(&b, "-- The project settings (.rtl.json) name the device; the pin\n");
    put(&b, "-- constraints (.pins) give the package pin of each port.\n");
    put(&b, "\n");
    put(&b, "library ieee;\n");
    put(&b, "use ieee.std_logic_1164.all;\n");
    put(&b, "\n");
    put(&b, "entity ");
    module_name(&b, spec);
    put(&b, " is\n");
    ports = d.in.count + d.out.count;
    if (ports > 0) {
        int n = 0;
        put(&b, "    port (\n");
        for (int i = 0; i < d.in.count; i++, n++) {
            port_line(&b, "        ", "", d.in.pins[i].name, " : in  std_logic", n + 1 < ports ? ";" : "",
                      &d.in.pins[i], "--");
        }
        for (int i = 0; i < d.out.count; i++, n++) {
            port_line(&b, "        ", "", d.out.pins[i].name, " : out std_logic", n + 1 < ports ? ";" : "",
                      &d.out.pins[i], "--");
        }
        put(&b, "    );\n");
    }
    put(&b, "end entity;\n");
    put(&b, "\n");
    put(&b, "architecture rtl of ");
    module_name(&b, spec);
    put(&b, " is\n");
    if (d.nodes.count > 0) {
        put(&b, "    -- Buried nodes: declare them as signals.\n");
        for (int i = 0; i < d.nodes.count; i++) {
            size_t start = b.len;
            put(&b, "    -- signal ");
            put(&b, d.nodes.pins[i].name);
            put(&b, " : std_logic;");
            end_with_comment(&b, start, "-", d.nodes.pins[i].comment);
        }
    }
    put(&b, "begin\n");
    for (int i = 0; i < d.out.count; i++) {
        const int logic = i == 0 && d.in.count > 0;
        put(&b, "    ");
        put(&b, d.out.pins[i].name);
        put(&b, " <= ");
        if (logic && d.out.pins[i].active_low) {
            put(&b, "not (");
            and_of_inputs(&b, &d.in, " and ", "not ", 1);
            put(&b, ")");
        } else if (logic) {
            and_of_inputs(&b, &d.in, " and ", "not ", 1);
        } else {
            put(&b, d.out.pins[i].active_low ? "'1'" : "'0'");
        }
        put(&b, ";\n");
    }
    put(&b, "end architecture;\n");
    tdesign_free(&d);
    return buf_take(&b);
}

/* -------------------------------------------------------------------------
 * Pin constraints of Verilog and VHDL designs
 * ------------------------------------------------------------------------- */

char *nd_pin_constraints(const struct nd_spec *spec)
{
    struct tdesign d;
    struct buf b = {0};

    if (!tdesign_make(&d, spec)) return NULL;
    put(&b, "# Package pins of ");
    module_name(&b, spec);
    put(&b, " on ");
    put(&b, spec->header.device);
    put(&b, ": one \"port : pin\" per line.\n");
    for (int g = 0; g < 2; g++) {
        const struct tpins *t = g ? &d.out : &d.in;
        for (int i = 0; i < t->count; i++) {
            if (!t->pins[i].pin[0]) {
                put(&b, "# ");
                put(&b, t->pins[i].name);
                put(&b, " : (choose a package pin)\n");
            } else {
                put(&b, t->pins[i].name);
                put(&b, " : ");
                put(&b, t->pins[i].pin);
                put(&b, "\n");
            }
        }
    }
    tdesign_free(&d);
    return buf_take(&b);
}

/* -------------------------------------------------------------------------
 * ABEL-HDL
 * ------------------------------------------------------------------------- */

static void abel_declaration(struct buf *b, const struct tpin *p, const char *kind, const char *suffix)
{
    size_t start = b->len;
    struct buf comment = {0};
    put(b, "    ");
    if (p->active_low) put_char(b, '!');
    put(b, p->name);
    put_char(b, ' ');
    put(b, kind);
    if (p->pin[0]) {
        put_char(b, ' ');
        put(b, p->pin);
    }
    put(b, suffix);
    put_char(b, ';');
    /* a double quote starts or ends an ABEL-HDL comment */
    put_value(&comment, p->comment, 1);
    if (comment.failed) b->failed = 1;
    end_with_comment(b, start, "\"", comment.p);
    buf_free(&comment);
}

char *nd_abel_source(const struct nd_spec *spec)
{
    struct tdesign d;
    struct buf b = {0};

    if (!tdesign_make(&d, spec)) return NULL;
    put(&b, "module ");
    module_name(&b, spec);
    put(&b, "\n");
    /* a quote ends a string */
    put(&b, "title '");
    for (const char *s = str(spec->header.name); *s; s++) {
        if (*s != '\'') put_char(&b, *s);
    }
    put(&b, "'\n");
    header_comment(&b, &spec->header, "\"", 1);
    put(&b, "\n");
    put(&b, "declarations\n");
    put(&b, "    device '");
    for (const char *s = str(spec->header.device); *s; s++) {
        if (*s != '\'') put_char(&b, *s);
    }
    put(&b, "';\n");
    put(&b, "\n");
    put(&b, "    \" Input pins\n");
    for (int i = 0; i < d.in.count; i++) abel_declaration(&b, &d.in.pins[i], "pin", "");
    put(&b, "\n");
    put(&b, "    \" Output pins\n");
    for (int i = 0; i < d.out.count; i++) abel_declaration(&b, &d.out.pins[i], "pin", " istype 'com'");
    if (d.nodes.count > 0) {
        put(&b, "\n");
        put(&b, "    \" Buried nodes\n");
        for (int i = 0; i < d.nodes.count; i++) {
            abel_declaration(&b, &d.nodes.pins[i], "node", " istype 'com'");
        }
    }
    put(&b, "\n");
    put(&b, "equations\n");
    for (int i = 0; i < d.out.count; i++) {
        put(&b, "    ");
        put(&b, d.out.pins[i].name);
        put(&b, " = ");
        if (i == 0 && d.in.count > 0) {
            and_of_inputs(&b, &d.in, " & ", "", 0);
        } else {
            put(&b, "0");
        }
        put(&b, ";\n");
    }
    put(&b, "\n");
    put(&b, "end ");
    module_name(&b, spec);
    put(&b, "\n");
    tdesign_free(&d);
    return buf_take(&b);
}

/* -------------------------------------------------------------------------
 * PALASM
 * ------------------------------------------------------------------------- */

static void palasm_declaration(struct buf *b, const struct tpin *p, const char *kind, const char *suffix)
{
    size_t start = b->len;
    if (!p->pin[0]) {
        put(b, "; ");
        put(b, kind);
        put(b, " ? ");
        if (p->active_low) put_char(b, '/');
        put(b, p->name);
        put(b, suffix);
        put(b, " (choose a pin number)\n");
        return;
    }
    put(b, kind);
    put_char(b, ' ');
    put(b, p->pin);
    put_char(b, ' ');
    if (p->active_low) put_char(b, '/');
    put(b, p->name);
    put(b, suffix);
    end_with_comment(b, start, ";", p->comment);
}

char *nd_palasm_source(const struct nd_spec *spec)
{
    const struct nd_header *h = &spec->header;
    struct tdesign d;
    struct buf b = {0};

    if (!tdesign_make(&d, spec)) return NULL;
    put(&b, "TITLE    "); put(&b, h->name); put(&b, "\n");
    put(&b, "PATTERN  "); put(&b, h->partno); put(&b, "\n");
    put(&b, "REVISION "); put(&b, h->revision); put(&b, "\n");
    put(&b, "AUTHOR   "); put(&b, h->designer); put(&b, "\n");
    put(&b, "COMPANY  "); put(&b, h->company); put(&b, "\n");
    put(&b, "DATE     "); put_date(&b, h->date); put(&b, "\n");
    /* PALASM has no header lines for these */
    put(&b, "; Assembly "); put(&b, h->assembly); put(&b, "\n");
    put(&b, "; Location "); put(&b, h->location); put(&b, "\n");
    put(&b, "\n");
    put(&b, "CHIP ");
    module_name(&b, spec);
    put(&b, " ");
    put(&b, h->device);
    put(&b, "\n");
    put(&b, "\n");
    put(&b, "; Input pins\n");
    for (int i = 0; i < d.in.count; i++) palasm_declaration(&b, &d.in.pins[i], "PIN", "");
    put(&b, "\n");
    put(&b, "; Output pins\n");
    for (int i = 0; i < d.out.count; i++) palasm_declaration(&b, &d.out.pins[i], "PIN", " COMBINATORIAL");
    if (d.nodes.count > 0) {
        put(&b, "\n");
        put(&b, "; Buried nodes\n");
        for (int i = 0; i < d.nodes.count; i++) palasm_declaration(&b, &d.nodes.pins[i], "NODE", "");
    }
    put(&b, "\n");
    put(&b, "EQUATIONS\n");
    put(&b, "\n");
    for (int i = 0; i < d.out.count; i++) {
        if (!d.out.pins[i].pin[0]) continue;
        put(&b, d.out.pins[i].name);
        put(&b, " = ");
        if (i == 0 && d.in.count > 0) {
            and_of_inputs(&b, &d.in, " * ", "", 0);
        } else {
            put(&b, "GND");
        }
        put(&b, "\n");
    }
    tdesign_free(&d);
    return buf_take(&b);
}

char *nd_source(const struct nd_spec *spec)
{
    switch (spec->language) {
    case ND_CUPL: return nd_cupl_source(spec);
    case ND_VERILOG: return nd_verilog_source(spec);
    case ND_VHDL: return nd_vhdl_source(spec);
    case ND_ABEL: return nd_abel_source(spec);
    case ND_PALASM: return nd_palasm_source(spec);
    default: break;
    }
    return copy_text("");
}

/* -------------------------------------------------------------------------
 * Pin roles and default pin numbers
 * ------------------------------------------------------------------------- */

/* The records of a section of a device image, or NULL if the section
 * header does not describe records of `width` bytes within the image. */
static const uint8_t *section_records(const uint8_t *image, uint32_t size, int section,
                                      uint32_t width, uint32_t *count)
{
    const uint8_t *header = image + section * DL_SECTION_HEADER_SIZE;
    const uint32_t n = rd16(header + 4);
    const uint32_t offset = rd32(header + 8);
    *count = 0;
    if (rd16(header + 6) != width || offset > size || n > (size - offset) / width) return NULL;
    *count = n;
    return image + offset;
}

/* A pin record (section 6) is an input of the AND array; its kind tells
 * power and unconnected pins, clock and enable inputs and the feedback of
 * a macrocell. A node record (section 7) on a package pin is a macrocell
 * driving it, combinational if it has no extension. Fitter devices have no
 * node records: a pin with feedback is an output of the fitter. The device
 * attributes (section 3) name the ground and supply pins. */
int nd_image_pin_roles(const uint8_t *image, uint32_t size, int pins, struct nd_pin_role *result)
{
    enum {
        KIND_GROUND = 2, KIND_SUPPLY = 3, KIND_NEGATIVE_SUPPLY = 4, KIND_CLOCK = 5,
        KIND_FEEDBACK = 7, KIND_OUTPUT_ENABLE = 9, KIND_REGISTER_FEEDBACK = 11,
        KIND_CLOCK_INPUT = 12, KIND_COMBINATIONAL = 16, KIND_NOT_CONNECTED = 19
    };
    enum { EXT_NONE = 0, EXT_D = 1, EXT_S = 8, EXT_R = 9, EXT_J = 10, EXT_K = 11, EXT_T = 27, EXT_L = 28 };
    const uint32_t attr_size = 152, pin_size = 16, node_size = 39;
    unsigned *roles;
    unsigned char *feedback;
    const uint8_t *records;
    uint32_t count = 0;
    int macrocells = 0, n = 0;

    if (pins <= 0 || !image || size < DL_SECTIONS * DL_SECTION_HEADER_SIZE) return 0;
    roles = (unsigned *)calloc((size_t)pins + 1, sizeof(*roles));
    feedback = (unsigned char *)calloc((size_t)pins + 1, 1);
    if (!roles || !feedback) {
        free(roles);
        free(feedback);
        return -1;
    }
    records = section_records(image, size, 3, attr_size, &count);
    if (records && count >= 1) {
        const unsigned power[2] = {records[2], records[3]};
        for (int i = 0; i < 2; i++) {
            if (power[i] >= 1 && power[i] <= (unsigned)pins) roles[power[i]] |= ND_PIN_RESERVED;
        }
    }
    records = section_records(image, size, 6, pin_size, &count);
    if (records) {
        for (uint32_t i = 0; i < count; i++) {
            const uint8_t *p = records + i * pin_size;
            const unsigned pin = rd16(p + 2);
            if (pin < 1 || pin > (unsigned)pins) continue;
            switch (p[5]) {
            case KIND_GROUND:
            case KIND_SUPPLY:
            case KIND_NEGATIVE_SUPPLY:
            case KIND_NOT_CONNECTED:
                roles[pin] |= ND_PIN_RESERVED;
                break;
            case KIND_CLOCK:
            case KIND_OUTPUT_ENABLE:
            case KIND_CLOCK_INPUT:
                roles[pin] |= ND_PIN_INPUT | ND_PIN_CLOCK;
                break;
            case KIND_FEEDBACK:
            case KIND_REGISTER_FEEDBACK:
            case KIND_COMBINATIONAL:
                roles[pin] |= ND_PIN_INPUT;
                feedback[pin] = 1;
                break;
            default:
                roles[pin] |= ND_PIN_INPUT;
                break;
            }
        }
    }
    records = section_records(image, size, 7, node_size, &count);
    if (records) {
        for (uint32_t i = 0; i < count; i++) {
            const uint8_t *node = records + i * node_size;
            const unsigned pin = rd16(node + 2);
            if (pin < 1 || pin > (unsigned)pins) continue;
            switch (node[4]) {
            case EXT_NONE:
                roles[pin] |= ND_PIN_OUTPUT | ND_PIN_COMBINATIONAL;
                macrocells = 1;
                break;
            case EXT_D: case EXT_S: case EXT_R: case EXT_J: case EXT_K: case EXT_T: case EXT_L:
                roles[pin] |= ND_PIN_OUTPUT;
                macrocells = 1;
                break;
            default:
                break;
            }
        }
    }
    for (int pin = 1; pin <= pins; pin++) {
        unsigned r = roles[pin];
        if (!macrocells && feedback[pin]) r |= ND_PIN_OUTPUT | ND_PIN_COMBINATIONAL;
        if (r & ND_PIN_RESERVED) r = ND_PIN_RESERVED;
        if (r != 0) {
            result[n].pin = pin;
            result[n].roles = r;
            n++;
        }
    }
    free(roles);
    free(feedback);
    return n;
}

/* A directory name as the device browser shows it: up to 17 bytes, blanks
 * around it removed, in lower case. */
static void entry_name(const uint8_t *entry, char *out)
{
    size_t len = 0, start = 0;
    while (len < 17 && entry[len] != 0) len++;
    while (start < len && (entry[start] == ' ' || (entry[start] >= 9 && entry[start] <= 13) ||
                           entry[start] == 0x85 || entry[start] == 0xa0)) {
        start++;
    }
    while (len > start && (entry[len - 1] == ' ' || (entry[len - 1] >= 9 && entry[len - 1] <= 13) ||
                           entry[len - 1] == 0x85 || entry[len - 1] == 0xa0)) {
        len--;
    }
    for (size_t i = start; i < len; i++) {
        char c = (char)entry[i];
        out[i - start] = (c >= 'A' && c <= 'Z') ? (char)(c + 'a' - 'A') : c;
    }
    out[len - start] = '\0';
}

int nd_library_pin_roles(const char *path, const char *device, int *pins,
                         struct nd_pin_role **roles, int *count)
{
    FILE *fp;
    uint8_t *directory = NULL, *image = NULL;
    char want[64];
    long file_size;
    uint32_t found_off = 0, found_size = 0;
    int found = 0, result = -1;
    size_t n = 0;
    const char *s = str(device);

    *pins = 0;
    *roles = NULL;
    *count = 0;
    /* the device name in lower case, blanks around it removed */
    while (*s == ' ' || (*s >= 9 && *s <= 13)) s++;
    for (; *s && n + 1 < sizeof(want); s++) {
        want[n++] = (*s >= 'A' && *s <= 'Z') ? (char)(*s + 'a' - 'A') : *s;
    }
    while (n > 0 && (want[n - 1] == ' ' || (want[n - 1] >= 9 && want[n - 1] <= 13))) n--;
    want[n] = '\0';
    if (*s) return 0;   /* longer than any device name */

    fp = fopen(path, "rb");
    if (!fp) return -1;
    if (fseek(fp, 0, SEEK_END) != 0 || (file_size = ftell(fp)) < DL_DATA_START ||
        fseek(fp, 0, SEEK_SET) != 0) {
        goto done;
    }
    directory = (uint8_t *)malloc(DL_DATA_START);
    if (!directory || fread(directory, 1, DL_DATA_START, fp) != DL_DATA_START) goto done;
    if (rd16(directory) != DL_MAGIC || rd16(directory + 2) != DL_ACCESS_KEY) goto done;
    /* the last entry of a name is the one the browser keeps */
    for (int slot = 0; slot < DL_MAX_ENTRIES; slot++) {
        const uint8_t *entry = directory + DL_HEADER_SIZE + slot * DL_ENTRY_SIZE;
        char name[18];
        uint32_t size, offset;
        if ((entry[DL_ENTRY_FLAGS] & 1) == 0) continue;
        entry_name(entry, name);
        size = dl_image_size(entry);
        offset = dl_image_offset(entry);
        if (!name[0] || strcmp(name, want) != 0) continue;
        if (size < DL_SECTIONS * DL_SECTION_HEADER_SIZE ||
            (uint64_t)offset + size > (uint64_t)file_size) {
            continue;
        }
        found = 1;
        found_off = offset;
        found_size = size;
    }
    if (!found) {
        result = 0;
        goto done;
    }
    image = (uint8_t *)malloc(found_size);
    if (!image || fseek(fp, (long)found_off, SEEK_SET) != 0 ||
        fread(image, 1, found_size, fp) != found_size) {
        goto done;
    }
    {
        const uint32_t info = rd32(image + DL_INFO_OFFSET);
        if ((uint64_t)info + 0x1f <= found_size) *pins = image[info + 0x08];
    }
    if (*pins > 0) {
        int got;
        *roles = (struct nd_pin_role *)malloc((size_t)*pins * sizeof(**roles));
        if (!*roles) goto done;
        got = nd_image_pin_roles(image, found_size, *pins, *roles);
        if (got < 0) {
            free(*roles);
            *roles = NULL;
            goto done;
        }
        *count = got;
    }
    result = 1;
done:
    free(directory);
    free(image);
    fclose(fp);
    return result;
}

static int contains(const int *list, int n, int value)
{
    for (int i = 0; i < n; i++) {
        if (list[i] == value) return 1;
    }
    return 0;
}

void nd_default_pin_numbers(const struct nd_pin_role *roles, int nroles, int inputs, int outputs,
                            const int *taken, int ntaken, int *input_pins, int *output_pins)
{
    /* outputs: combinational macrocells first (the template's equations
     * are combinational), then the others; inputs: plain inputs, clock and
     * enable inputs, then the input/output pins the outputs leave */
    int *order = NULL, *used = NULL;
    int nfirst = 0, nlater = 0, nplain = 0, nclock = 0, nused = 0, k;

    for (int i = 0; i < inputs; i++) input_pins[i] = 0;
    for (int i = 0; i < outputs; i++) output_pins[i] = 0;
    if (nroles <= 0) return;
    order = (int *)malloc((size_t)nroles * 2 * sizeof(*order));
    used = (int *)malloc((size_t)nroles * sizeof(*used));
    if (!order || !used) {
        free(order);
        free(used);
        return;
    }
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < nroles; i++) {
            const struct nd_pin_role *p = &roles[i];
            if (contains(taken, ntaken, p->pin) || (p->roles & ND_PIN_RESERVED)) continue;
            const int later = (p->roles & ND_PIN_COMBINATIONAL) == 0;
            if ((p->roles & ND_PIN_OUTPUT) && later == pass) {
                order[pass ? nfirst + nlater++ : nfirst++] = p->pin;
            }
        }
    }
    for (int i = 0; i < outputs && i < nfirst + nlater; i++) {
        output_pins[i] = order[i];
        used[nused++] = order[i];
    }
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < nroles; i++) {
            const struct nd_pin_role *p = &roles[i];
            if (contains(taken, ntaken, p->pin) || (p->roles & ND_PIN_RESERVED)) continue;
            const int clock = (p->roles & ND_PIN_CLOCK) != 0;
            if (!(p->roles & ND_PIN_OUTPUT) && (p->roles & ND_PIN_INPUT) && clock == pass) {
                order[pass ? nplain + nclock++ : nplain++] = p->pin;
            }
        }
    }
    k = nplain + nclock;
    for (int i = 0; i < nroles; i++) {
        const struct nd_pin_role *p = &roles[i];
        if ((p->roles & ND_PIN_OUTPUT) && (p->roles & ND_PIN_INPUT) && !contains(used, nused, p->pin) &&
            !contains(taken, ntaken, p->pin)) {
            order[k++] = p->pin;
        }
    }
    for (int i = 0; i < inputs && i < k; i++) input_pins[i] = order[i];
    free(order);
    free(used);
}

/* -------------------------------------------------------------------------
 * The New Simulation wizard
 * ------------------------------------------------------------------------- */

int nd_looks_like_clock(const char *name, const char *pin)
{
    const char *s = str(name);
    if (same_text_nocase(s, "clk") || same_text_nocase(s, "clock")) return 1;
    if (strcmp(str(pin), "1") != 0) return 0;
    for (; s[0] && s[1]; s++) {
        if ((s[0] == 'c' || s[0] == 'C') && (s[1] == 'k' || s[1] == 'K')) return 1;
    }
    return 0;
}

char *nd_simulation(const struct nd_header *h, const struct nd_signal *list, int count,
                    int vectors)
{
    struct buf b = {0};
    int ninputs = 0, noutputs = 0, stim_bits = 0, first = 1;

    put(&b, "Name     "); put(&b, h->name); put(&b, ";\n");
    put(&b, "PartNo   "); put(&b, h->partno); put(&b, ";\n");
    put(&b, "Date     "); put(&b, h->date); put(&b, ";\n");
    put(&b, "Revision "); put(&b, h->revision); put(&b, ";\n");
    put(&b, "Designer "); put(&b, h->designer); put(&b, ";\n");
    put(&b, "Company  "); put(&b, h->company); put(&b, ";\n");
    put(&b, "Assembly "); put(&b, h->assembly); put(&b, ";\n");
    put(&b, "Location "); put(&b, h->location); put(&b, ";\n");
    put(&b, "Device   "); put(&b, h->device); put(&b, ";\n");
    put(&b, "\n");
    put(&b, "/****************************************************************/\n");
    put(&b, "/* Simulation Vectors generated by LinCUPL                      */\n");
    put(&b, "/****************************************************************/\n");
    put(&b, "\n");

    for (int i = 0; i < count; i++) {
        if (!list[i].include) continue;
        if (list[i].role == ND_SIGNAL_OUTPUT) {
            noutputs++;
        } else {
            ninputs++;
            if (list[i].role != ND_SIGNAL_CLOCK) stim_bits++;
        }
    }
    if (ninputs + noutputs == 0) {
        put(&b, "ORDER: ;\n");
        put(&b, "\n");
        put(&b, "VECTORS:");
        return buf_take(&b);
    }

    /* inputs, then outputs, %2 (two spaces) between them */
    put(&b, "ORDER: ");
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1 && ninputs && noutputs) {
            put(&b, ", %2");
        }
        for (int i = 0; i < count; i++) {
            const struct nd_signal *s = &list[i];
            if (!s->include || (s->role == ND_SIGNAL_OUTPUT) != pass) continue;
            if (!first) put(&b, ", ");
            first = 0;
            if (s->active_low) put_char(&b, '!');
            put(&b, s->name);
        }
    }
    put(&b, ";\n");
    put(&b, "\n");
    put(&b, "VECTORS:\n");

    if (vectors < 1) vectors = 1;
    for (int v = 0; v < vectors; v++) {
        int bit = stim_bits - 1;
        for (int i = 0; i < count; i++) {
            const struct nd_signal *s = &list[i];
            if (!s->include || s->role == ND_SIGNAL_OUTPUT) continue;
            if (s->role == ND_SIGNAL_CLOCK) {
                put_char(&b, 'C');
            } else {
                const int value = (bit >= 0 && bit < 20) ? ((v >> bit) & 1) : 0;
                put_char(&b, value ? '1' : '0');
                bit--;
            }
        }
        if (ninputs && noutputs) put(&b, "  ");
        for (int i = 0; i < noutputs; i++) put_char(&b, '*');
        put_char(&b, '\n');
    }
    return buf_take(&b);
}
