/*
 * new_design.c - cupl --new-design and --new-simulation.
 *
 * Writes the starting files of a new design (the IDE's File > New Project)
 * or a simulation template (File > New Simulation) from a spec file of
 * key=value lines, with the generators of src/shared/newdesign.c:
 *
 *   name=Counter            header fields: name, partno, date, revision,
 *   device=g22v10           designer, company, assembly, location, device
 *   language=verilog        cupl, verilog, vhdl, abel or palasm
 *   input=*;clk;0;Clock     pins: number;name;active-low (0/1);description
 *   output=23;q;1           (* numbers the pin from the device library)
 *   pinnode=;t;0
 *
 * Empty or missing fields take the dialog's defaults. --new-simulation
 * also reads the wizard's own list of signals (what --from-pld finds in a
 * design and --print spec prints):
 *
 *   signal=23;q;1;output;1  pin;name;active-low;role;include, with \\,
 *                           \; and \n escaping those characters
 */

#include "platform.h"
#include "cupl_phases.h"
#include "locate.h"
#include "newdesign.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { KIND_INPUT, KIND_OUTPUT, KIND_PINNODE, KIND_CLOCK, KINDS };

static const char *const kind_keys[KINDS] = {"input", "output", "pinnode", "clock"};

enum { H_NAME, H_PARTNO, H_DATE, H_REVISION, H_DESIGNER, H_COMPANY, H_ASSEMBLY, H_LOCATION,
       H_DEVICE, HEADER_FIELDS };

static const char *const header_keys[HEADER_FIELDS] = {
    "name", "partno", "date", "revision", "designer", "company", "assembly", "location", "device"};

/* the New Project dialog's values for empty fields (the date is today) */
static const char *const header_defaults[HEADER_FIELDS] = {
    "NewDesign", "00", "", "01", "Engineer", "FuseCraft", "None", "None", "g16v8a"};

/* the New Simulation wizard's, for a design without the field */
static const char *const simulation_defaults[HEADER_FIELDS] = {
    "Design1", "00", "", "01", "Engineer", "FuseCraft", "None", "None", "g16v8a"};

struct spec_pin {
    char *number;
    char *name;
    int active_low;
    char *comment;
    int automatic;   /* number "*": the device's default */
};

/* a signal= line: the New Simulation wizard's row */
struct spec_signal {
    char *pin;
    char *name;
    int active_low;
    int role;        /* enum nd_signal_role */
    int include;
};

struct spec_file {
    char *text;                          /* the file, cut into fields */
    const char *header[HEADER_FIELDS];
    char date[16];
    int language;
    const char *file;                    /* stem of the files written */
    int vectors;
    struct spec_pin *pins[KINDS];
    int counts[KINDS];
    int caps[KINDS];
    /* the pins in the order of the file, for --new-simulation */
    int *order_kind;
    int *order_index;
    int norder;
    /* signal= lines, for --new-simulation */
    struct spec_signal *signals;
    int nsignals;
    int signals_cap;
};

static void spec_free(struct spec_file *s)
{
    for (int k = 0; k < KINDS; k++) {
        for (int i = 0; i < s->counts[k]; i++) {
            if (s->pins[k][i].automatic) free(s->pins[k][i].number);
        }
        free(s->pins[k]);
    }
    free(s->order_kind);
    free(s->order_index);
    for (int i = 0; i < s->nsignals; i++) {
        free(s->signals[i].pin);
        free(s->signals[i].name);
    }
    free(s->signals);
    free(s->text);
}

static int is_blank(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

/* Cut blanks from both ends of s in place. */
static char *trim(char *s)
{
    size_t n;
    while (is_blank(*s)) s++;
    n = strlen(s);
    while (n > 0 && is_blank(s[n - 1])) s[--n] = '\0';
    return s;
}

static int same_key(const char *a, const char *b)
{
    return strcasecmp(a, b) == 0;
}

static char *read_all_n(const char *path, size_t *length)
{
    FILE *fp = strcmp(path, "-") == 0 ? stdin : fopen(path, "rb");
    char *text = NULL;
    size_t len = 0, cap = 0;
    if (!fp) return NULL;
    for (;;) {
        size_t got;
        if (cap - len < 4096) {
            char *p = (char *)realloc(text, cap + 65536);
            if (!p) {
                free(text);
                text = NULL;
                break;
            }
            text = p;
            cap += 65536;
        }
        got = fread(text + len, 1, cap - len - 1, fp);
        len += got;
        if (got == 0) break;
    }
    if (text) text[len] = '\0';
    if (fp != stdin) fclose(fp);
    *length = len;
    return text;
}

static char *read_all(const char *path)
{
    size_t length;
    return read_all_n(path, &length);
}

/* A number as the dialog reads one (QString::toInt): an optional sign and
 * decimal digits that fit an int. */
static int parse_int(const char *s, int *value)
{
    long long v = 0;
    int negative = 0;
    if (*s == '+' || *s == '-') negative = *s++ == '-';
    if (!*s) return 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return 0;
        v = v * 10 + (*s - '0');
        if (v > (long long)INT_MAX + 1) return 0;
    }
    if (negative) v = -v;
    if (v > INT_MAX || v < INT_MIN) return 0;
    *value = (int)v;
    return 1;
}

static int add_pin(struct spec_file *s, int kind, char *value, const char *path, int line)
{
    char *fields[4] = {value, NULL, NULL, NULL};
    struct spec_pin *pin;
    int nfields = 1;
    /* number;name;active-low;description - the description takes the rest */
    for (char *p = value; *p && nfields < 4; p++) {
        if (*p == ';') {
            *p = '\0';
            fields[nfields++] = p + 1;
        }
    }
    for (int i = 0; i < 4; i++) fields[i] = trim(fields[i] ? fields[i] : (char *)"");
    if (s->counts[kind] == s->caps[kind]) {
        int cap = s->caps[kind] ? s->caps[kind] * 2 : 16;
        struct spec_pin *p = (struct spec_pin *)realloc(s->pins[kind], (size_t)cap * sizeof(*p));
        if (!p) return 0;
        s->pins[kind] = p;
        s->caps[kind] = cap;
    }
    pin = &s->pins[kind][s->counts[kind]];
    memset(pin, 0, sizeof(*pin));
    pin->number = fields[0];
    pin->name = fields[1];
    pin->comment = fields[3];
    if (strcmp(fields[2], "1") == 0) {
        pin->active_low = 1;
    } else if (fields[2][0] && strcmp(fields[2], "0") != 0) {
        fprintf(stderr, "%s:%d: active low is 0 or 1, not \"%s\"\n", path, line, fields[2]);
        return -1;
    }
    if (strcmp(pin->number, "*") == 0) {
        if (kind == KIND_PINNODE) {
            fprintf(stderr, "%s:%d: a pinnode gets no default number\n", path, line);
            return -1;
        }
        pin->automatic = 1;
        pin->number = NULL;
    }
    {
        int *k = (int *)realloc(s->order_kind, (size_t)(s->norder + 1) * sizeof(int));
        int *x;
        if (!k) return 0;
        s->order_kind = k;
        x = (int *)realloc(s->order_index, (size_t)(s->norder + 1) * sizeof(int));
        if (!x) return 0;
        s->order_index = x;
        s->order_kind[s->norder] = kind;
        s->order_index[s->norder] = s->counts[kind];
        s->norder++;
    }
    s->counts[kind]++;
    return 1;
}

/* Cut a signal= value at the ';' not escaped; the fields keep their escapes. */
static int split_escaped(char *value, char **fields, int max)
{
    int n = 1;
    fields[0] = value;
    for (char *p = value; *p; p++) {
        if (*p == '\\' && p[1]) {
            p++;
        } else if (*p == ';') {
            if (n == max) return -1;
            *p = '\0';
            fields[n++] = p + 1;
        }
    }
    return n;
}

/* A field without its escapes, newly allocated. */
static char *unescape(const char *s)
{
    char *out = (char *)malloc(strlen(s) + 1), *p = out;
    if (!out) return NULL;
    for (; *s; s++) {
        if (*s == '\\' && s[1]) {
            s++;
            *p++ = *s == 'n' ? '\n' : *s == 'r' ? '\r' : *s;
        } else {
            *p++ = *s;
        }
    }
    *p = '\0';
    return out;
}

static int add_signal(struct spec_file *s, char *value, const char *path, int line)
{
    char *fields[5] = {NULL, NULL, NULL, NULL, NULL};
    struct spec_signal *sig;
    const int n = split_escaped(value, fields, 5);
    if (n < 0) {
        fprintf(stderr, "%s:%d: a signal is pin;name;active-low;role;include\n", path, line);
        return -1;
    }
    for (int i = 0; i < 5; i++) fields[i] = trim(fields[i] ? fields[i] : (char *)"");
    if (s->nsignals == s->signals_cap) {
        int cap = s->signals_cap ? s->signals_cap * 2 : 16;
        struct spec_signal *p =
            (struct spec_signal *)realloc(s->signals, (size_t)cap * sizeof(*p));
        if (!p) return 0;
        s->signals = p;
        s->signals_cap = cap;
    }
    sig = &s->signals[s->nsignals];
    memset(sig, 0, sizeof(*sig));
    if (strcmp(fields[2], "1") == 0) {
        sig->active_low = 1;
    } else if (fields[2][0] && strcmp(fields[2], "0") != 0) {
        fprintf(stderr, "%s:%d: active low is 0 or 1, not \"%s\"\n", path, line, fields[2]);
        return -1;
    }
    if (!fields[3][0] || same_key(fields[3], "input")) {
        sig->role = ND_SIGNAL_INPUT;
    } else if (same_key(fields[3], "clock")) {
        sig->role = ND_SIGNAL_CLOCK;
    } else if (same_key(fields[3], "output")) {
        sig->role = ND_SIGNAL_OUTPUT;
    } else {
        fprintf(stderr, "%s:%d: a signal's role is input, clock or output, not \"%s\"\n", path,
                line, fields[3]);
        return -1;
    }
    if (!fields[4][0] || strcmp(fields[4], "1") == 0) {
        sig->include = 1;
    } else if (strcmp(fields[4], "0") != 0) {
        fprintf(stderr, "%s:%d: include is 0 or 1, not \"%s\"\n", path, line, fields[4]);
        return -1;
    }
    sig->pin = unescape(fields[0]);
    sig->name = unescape(fields[1]);
    if (!sig->pin || !sig->name) {
        free(sig->pin);
        free(sig->name);
        return 0;
    }
    s->nsignals++;
    return 1;
}

/* Read a spec; 0 on success, else an error was reported. */
static int spec_read(struct spec_file *s, const char *path, int simulation)
{
    char *line, *next;
    int number = 0;

    memset(s, 0, sizeof(*s));
    s->language = ND_CUPL;
    s->vectors = 8;
    s->text = read_all(path);
    if (!s->text) {
        fprintf(stderr, "cupl: cannot read %s\n", path);
        return 1;
    }
    line = s->text;
    if ((unsigned char)line[0] == 0xef && (unsigned char)line[1] == 0xbb &&
        (unsigned char)line[2] == 0xbf) {
        line += 3;
    }
    for (; line; line = next) {
        char *eq, *key, *value;
        int k, done = 0;
        next = strchr(line, '\n');
        if (next) *next++ = '\0';
        number++;
        key = trim(line);
        if (!*key || *key == '#') continue;
        eq = strchr(key, '=');
        if (!eq) {
            fprintf(stderr, "%s:%d: expected key=value\n", path, number);
            return 1;
        }
        *eq = '\0';
        key = trim(key);
        value = trim(eq + 1);
        for (k = 0; k < HEADER_FIELDS && !done; k++) {
            if (same_key(key, header_keys[k])) {
                s->header[k] = value;
                done = 1;
            }
        }
        for (k = 0; k < KINDS && !done; k++) {
            if (same_key(key, kind_keys[k])) {
                int r;
                if (k == KIND_CLOCK && !simulation) {
                    fprintf(stderr, "%s:%d: clock lines are for --new-simulation; "
                                    "declare clocks as inputs\n", path, number);
                    return 1;
                }
                r = add_pin(s, k, value, path, number);
                if (r < 0) return 1;
                if (r == 0) {
                    fprintf(stderr, "cupl: out of memory\n");
                    return 1;
                }
                done = 1;
            }
        }
        if (done) continue;
        if (same_key(key, "signal")) {
            int r;
            if (!simulation) {
                fprintf(stderr, "%s:%d: signal lines are for --new-simulation\n", path, number);
                return 1;
            }
            r = add_signal(s, value, path, number);
            if (r < 0) return 1;
            if (r == 0) {
                fprintf(stderr, "cupl: out of memory\n");
                return 1;
            }
            continue;
        }
        if (same_key(key, "language")) {
            s->language = value[0] ? nd_language_from_key(value) : ND_CUPL;
            if (s->language < 0) {
                fprintf(stderr, "%s:%d: unknown language \"%s\" "
                                "(cupl, verilog, vhdl, abel or palasm)\n", path, number, value);
                return 1;
            }
        } else if (same_key(key, "file")) {
            s->file = value;
        } else if (same_key(key, "vectors")) {
            if (!parse_int(value, &s->vectors) || s->vectors < 1 || s->vectors > 65536) {
                fprintf(stderr, "%s:%d: vectors is a number from 1 to 65536\n", path, number);
                return 1;
            }
        } else {
            fprintf(stderr, "%s:%d: unknown key \"%s\"\n", path, number, key);
            return 1;
        }
    }
    if (s->nsignals > 0) {
        if (s->norder > 0) {
            fprintf(stderr, "%s: give the signals either as signal= lines or as pins\n", path);
            return 1;
        }
        /* the wizard's header of a design: missing fields are its defaults,
         * the others stay as given */
        for (int k = 0; k < HEADER_FIELDS; k++) {
            if (!s->header[k]) s->header[k] = k == H_DATE ? NULL : simulation_defaults[k];
        }
        if (!s->header[H_DATE]) {
            nd_today(s->date, sizeof(s->date));
            s->header[H_DATE] = s->date;
        }
        return 0;
    }
    for (int k = 0; k < HEADER_FIELDS; k++) {
        if (!s->header[k] || !s->header[k][0]) s->header[k] = header_defaults[k];
    }
    if (!s->header[H_DATE][0]) {
        nd_today(s->date, sizeof(s->date));
        s->header[H_DATE] = s->date;
    }
    return 0;
}

/* Number the pins marked * as the dialog does: numbers given (and those of
 * all pinnodes) stay, the others take the device's free pins. */
static int spec_number_pins(struct spec_file *s, const char *library)
{
    int automatic[2] = {0, 0};
    int *taken = NULL, ntaken = 0, total = 0;
    int *numbers[2] = {NULL, NULL};
    struct nd_pin_role *roles = NULL;
    int pins = 0, nroles = 0, result = 1;
    char path[PATH_MAX];

    for (int k = 0; k < KINDS; k++) {
        total += s->counts[k];
        for (int i = 0; i < s->counts[k]; i++) {
            if (s->pins[k][i].automatic) automatic[k == KIND_OUTPUT]++;
        }
    }
    if (automatic[0] + automatic[1] == 0) return 0;
    if (library ? !fusecraft_resolve_explicit_dl(library, path, sizeof(path))
                : !fusecraft_find_default_dl(path, sizeof(path))) {
        fprintf(stderr, "cupl: no device library to number the pins marked * "
                        "(name one with -u)\n");
        return 1;
    }
    switch (nd_library_pin_roles(path, s->header[H_DEVICE], &pins, &roles, &nroles)) {
    case 1:
        break;
    case 0:
        fprintf(stderr, "cupl: warning: %s has no device %s; the pins marked * get no number\n",
                path, s->header[H_DEVICE]);
        break;
    default:
        fprintf(stderr, "cupl: cannot read the device library %s\n", path);
        return 1;
    }
    taken = (int *)malloc((size_t)(total + 1) * sizeof(int));
    numbers[0] = (int *)malloc((size_t)(automatic[0] + 1) * sizeof(int));
    numbers[1] = (int *)malloc((size_t)(automatic[1] + 1) * sizeof(int));
    if (!taken || !numbers[0] || !numbers[1]) {
        fprintf(stderr, "cupl: out of memory\n");
        goto done;
    }
    for (int k = 0; k < KINDS; k++) {
        for (int i = 0; i < s->counts[k]; i++) {
            int pin;
            if (!s->pins[k][i].automatic && parse_int(s->pins[k][i].number, &pin)) taken[ntaken++] = pin;
        }
    }
    nd_default_pin_numbers(roles, nroles, automatic[0], automatic[1], taken, ntaken,
                           numbers[0], numbers[1]);
    {
        int next[2] = {0, 0};
        /* the inputs in the order of the file (clocks are inputs too) */
        for (int o = 0; o < s->norder; o++) {
            const int k = s->order_kind[o];
            struct spec_pin *p = &s->pins[k][s->order_index[o]];
            const int g = k == KIND_OUTPUT;
            int pin;
            if (!p->automatic) continue;
            pin = numbers[g][next[g]++];
            p->number = (char *)malloc(16);
            if (!p->number) {
                fprintf(stderr, "cupl: out of memory\n");
                goto done;
            }
            if (pin) {
                snprintf(p->number, 16, "%d", pin);
            } else {
                p->number[0] = '\0';
            }
        }
    }
    result = 0;
done:
    free(roles);
    free(taken);
    free(numbers[0]);
    free(numbers[1]);
    return result;
}

/* The spec in the form of newdesign.h; `pins` holds the pin arrays. */
static void spec_design(const struct spec_file *s, struct nd_spec *spec, struct nd_pin *pins[3])
{
    const char **header[HEADER_FIELDS] = {
        &spec->header.name, &spec->header.partno, &spec->header.date, &spec->header.revision,
        &spec->header.designer, &spec->header.company, &spec->header.assembly,
        &spec->header.location, &spec->header.device};
    memset(spec, 0, sizeof(*spec));
    for (int k = 0; k < HEADER_FIELDS; k++) *header[k] = s->header[k];
    spec->language = s->language;
    for (int k = 0; k < 3; k++) {
        for (int i = 0; i < s->counts[k]; i++) {
            const struct spec_pin *p = &s->pins[k][i];
            pins[k][i].number = p->number ? p->number : "";
            pins[k][i].name = p->name;
            pins[k][i].active_low = p->active_low;
            pins[k][i].comment = p->comment;
        }
    }
    spec->inputs = pins[0];
    spec->ninputs = s->counts[KIND_INPUT];
    spec->outputs = pins[1];
    spec->noutputs = s->counts[KIND_OUTPUT];
    spec->pinnodes = pins[2];
    spec->npinnodes = s->counts[KIND_PINNODE];
}

static void print_spec(FILE *out, const struct spec_file *s)
{
    for (int k = 0; k < HEADER_FIELDS; k++) fprintf(out, "%s=%s\n", header_keys[k], s->header[k]);
    fprintf(out, "language=%s\n", nd_language_key(s->language));
    if (s->file) fprintf(out, "file=%s\n", s->file);
    for (int o = 0; o < s->norder; o++) {
        const int k = s->order_kind[o];
        const struct spec_pin *p = &s->pins[k][s->order_index[o]];
        fprintf(out, "%s=%s;%s;%d;%s\n", kind_keys[k], p->number ? p->number : "", p->name,
                p->active_low, p->comment);
    }
}

static int write_text(const char *path, const char *text)
{
    FILE *fp = fopen(path, "wb");
    size_t n = strlen(text);
    if (!fp || fwrite(text, 1, n, fp) != n) {
        fprintf(stderr, "cupl: cannot write %s: %s\n", path, strerror(errno));
        if (fp) fclose(fp);
        return 0;
    }
    if (fclose(fp) != 0) {
        fprintf(stderr, "cupl: cannot write %s: %s\n", path, strerror(errno));
        return 0;
    }
    return 1;
}

static int exists(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    fclose(fp);
    return 1;
}

/* dir/stem.suffix; 0 if it does not fit */
static int output_path(char *out, size_t size, const char *dir, const char *stem, const char *suffix)
{
    size_t n = strlen(dir);
    int sep = n > 0 && dir[n - 1] != '/' && dir[n - 1] != '\\';
    int len = snprintf(out, size, "%s%s%s.%s", dir, sep ? "/" : "", stem, suffix);
    return len > 0 && (size_t)len < size;
}

/* The name of the files written: the spec's file=, else the design name. */
static const char *file_stem(const char *stem)
{
    if (!stem[0] || strcmp(stem, ".") == 0 || strcmp(stem, "..") == 0 || strchr(stem, '/') ||
        strchr(stem, '\\')) {
        fprintf(stderr, "cupl: \"%s\" is no file name; give one with file= in the spec\n", stem);
        return NULL;
    }
    return stem;
}

static const char *output_stem(const struct spec_file *s)
{
    return file_stem(s->file ? s->file : s->header[H_NAME]);
}

static void new_design_usage(void)
{
    fprintf(stderr,
            "USAGE: cupl --new-design spec [-u library] [--print what] [--output-dir dir]\n"
            "       cupl --new-simulation spec [-u library] [--print si|spec] [--output-dir dir]\n"
            "       cupl --new-simulation --from-pld design [--print si|spec] [--output-dir dir]\n"
            "what: source (default), pins, spec, module or unnumbered\n");
}

/* A value of a spec line: \\, ; and newlines escaped. */
static void put_escaped(FILE *out, const char *s)
{
    for (; *s; s++) {
        if (*s == '\\' || *s == ';') {
            fputc('\\', out);
            fputc(*s, out);
        } else if (*s == '\n') {
            fputs("\\n", out);
        } else if (*s == '\r') {
            fputs("\\r", out);
        } else {
            fputc(*s, out);
        }
    }
}

/* Whether text is UTF-8. */
static int valid_utf8(const unsigned char *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        const unsigned c = s[i];
        size_t need, k;
        unsigned v;
        if (c < 0x80) {
            i++;
            continue;
        }
        if (c >= 0xc2 && c <= 0xdf) need = 1, v = c & 0x1f;
        else if (c >= 0xe0 && c <= 0xef) need = 2, v = c & 0x0f;
        else if (c >= 0xf0 && c <= 0xf4) need = 3, v = c & 0x07;
        else return 0;
        if (n - i <= need) return 0;
        for (k = 1; k <= need; k++) {
            if ((s[i + k] & 0xc0) != 0x80) return 0;
            v = (v << 6) | (s[i + k] & 0x3fu);
        }
        if ((need == 2 && (v < 0x800 || (v >= 0xd800 && v < 0xe000))) ||
            (need == 3 && (v < 0x10000 || v > 0x10ffff))) {
            return 0;
        }
        i += need + 1;
    }
    return 1;
}

/* The design text as UTF-8: a file that is not UTF-8 is read as Latin-1,
 * as the IDE reads a design that is not open. */
static char *design_text(char *raw, size_t n, size_t *length)
{
    char *out, *p;
    if (valid_utf8((const unsigned char *)raw, n)) {
        *length = n;
        return raw;
    }
    out = (char *)malloc(n * 2 + 1);
    if (!out) {
        free(raw);
        return NULL;
    }
    p = out;
    for (size_t i = 0; i < n; i++) {
        const unsigned char c = (unsigned char)raw[i];
        if (c < 0x80) {
            *p++ = (char)c;
        } else {
            *p++ = (char)(0xc0 | (c >> 6));
            *p++ = (char)(0x80 | (c & 0x3f));
        }
    }
    *p = '\0';
    *length = (size_t)(p - out);
    free(raw);
    return out;
}

static const char *const role_keys[3] = {"input", "clock", "output"};

/* The wizard's .si, or with --print spec its signals as a spec: from a
 * spec (signal= lines, or the pins of a New Project spec) or from the
 * design --from-pld reads. */
static int new_simulation(const char *spec_path, const char *pld_path, const char *library,
                          const char *print, const char *dir)
{
    struct spec_file s;
    struct nd_pld_summary pld;
    int have_spec = 0, have_pld = 0, rc = 1, n = 0, vectors = 8;
    struct nd_signal *signals = NULL;
    const char **pins = NULL;
    char **names = NULL;
    const char *header[HEADER_FIELDS];
    const char *file = NULL;
    char *text = NULL, *stem_copy = NULL;
    struct nd_header h;

    memset(&s, 0, sizeof(s));
    if (print && strcmp(print, "si") != 0 && strcmp(print, "spec") != 0) {
        new_design_usage();
        return 1;
    }
    if (pld_path) {
        size_t raw_length, length;
        char *raw = read_all_n(pld_path, &raw_length), *design;
        if (!raw) {
            fprintf(stderr, "cupl: cannot read %s\n", pld_path);
            return 1;
        }
        design = design_text(raw, raw_length, &length);
        if (!design) goto oom;
        if (nd_parse_pld(design, length, &pld) != 0) {
            free(design);
            fprintf(stderr, "cupl: cannot read the signals of %s: out of memory, or a list of "
                            "more than a million signals\n", pld_path);
            return 1;
        }
        free(design);
        have_pld = 1;
        for (int k = 0; k < HEADER_FIELDS; k++) header[k] = pld.header[k];
        signals = (struct nd_signal *)calloc((size_t)pld.nsignals + 1, sizeof(*signals));
        pins = (const char **)calloc((size_t)pld.nsignals + 1, sizeof(*pins));
        if (!signals || !pins) goto oom;
        for (int i = 0; i < pld.nsignals; i++) {
            const struct nd_pld_signal *p = &pld.list[i];
            signals[i].name = p->name;
            signals[i].active_low = p->active_low;
            signals[i].role = p->output ? ND_SIGNAL_OUTPUT : p->clock ? ND_SIGNAL_CLOCK : ND_SIGNAL_INPUT;
            signals[i].include = 1;
            pins[i] = p->pin;
        }
        n = pld.nsignals;
        /* the design's name: dir/counter.pld writes counter.si */
        if (strcmp(pld_path, "-") != 0) {
            const char *base = pld_path, *dot;
            for (const char *q = pld_path; *q; q++) {
                if (*q == '/' || *q == '\\') base = q + 1;
            }
            dot = strrchr(base, '.');
            stem_copy = dot && dot > base ? (char *)malloc((size_t)(dot - base) + 1) : NULL;
            if (stem_copy) {
                memcpy(stem_copy, base, (size_t)(dot - base));
                stem_copy[dot - base] = '\0';
                file = stem_copy;
            } else if (base[0]) {
                file = base;
            }
        }
    } else {
        if (spec_read(&s, spec_path, 1) != 0) return 1;
        have_spec = 1;
        if (spec_number_pins(&s, library) != 0) goto done;
        for (int k = 0; k < HEADER_FIELDS; k++) header[k] = s.header[k];
        vectors = s.vectors;
        file = s.file;
        signals = (struct nd_signal *)calloc((size_t)(s.norder + s.nsignals) + 1, sizeof(*signals));
        pins = (const char **)calloc((size_t)(s.norder + s.nsignals) + 1, sizeof(*pins));
        names = (char **)calloc((size_t)(s.norder + s.nsignals) + 1, sizeof(char *));
        if (!signals || !pins || !names) goto oom;
        for (int i = 0; i < s.nsignals; i++) {
            signals[i].name = s.signals[i].name;
            signals[i].active_low = s.signals[i].active_low;
            signals[i].role = s.signals[i].role;
            signals[i].include = s.signals[i].include;
            pins[i] = s.signals[i].pin;
        }
        n = s.nsignals;
        /* the wizard's signals of the generated design: inputs (clocks
         * by name) and pinnodes, then the outputs */
        for (int pass = 0; pass < 3; pass++) {
            for (int o = 0; o < s.norder; o++) {
                const int k = s.order_kind[o], i = s.order_index[o];
                const struct spec_pin *p = &s.pins[k][i];
                const int want = k == KIND_OUTPUT ? 2 : k == KIND_PINNODE ? 1 : 0;
                if (want != pass) continue;
                if (p->name[0]) {
                    signals[n].name = p->name;
                } else {
                    const char *prefix = k == KIND_OUTPUT ? "out" : k == KIND_PINNODE ? "node" : "in";
                    names[n] = (char *)malloc(strlen(prefix) + 12);
                    if (!names[n]) goto oom;
                    sprintf(names[n], "%s%d", prefix, i);
                    signals[n].name = names[n];
                }
                pins[n] = p->number ? p->number : "";
                signals[n].active_low = p->active_low;
                signals[n].include = 1;
                if (k == KIND_OUTPUT) {
                    signals[n].role = ND_SIGNAL_OUTPUT;
                } else if (k == KIND_CLOCK || nd_looks_like_clock(signals[n].name, pins[n])) {
                    signals[n].role = ND_SIGNAL_CLOCK;
                } else {
                    signals[n].role = ND_SIGNAL_INPUT;
                }
                n++;
            }
        }
    }

    h.name = header[H_NAME];
    h.partno = header[H_PARTNO];
    h.date = header[H_DATE];
    h.revision = header[H_REVISION];
    h.designer = header[H_DESIGNER];
    h.company = header[H_COMPANY];
    h.assembly = header[H_ASSEMBLY];
    h.location = header[H_LOCATION];
    h.device = header[H_DEVICE];
    text = nd_simulation(&h, signals, n, vectors);
    if (!text) goto oom;

    if (dir) {
        char path[PATH_MAX];
        const char *stem = file_stem(file ? file : header[H_NAME]);
        if (!stem) goto done;
        if (!output_path(path, sizeof(path), dir, stem, "si")) {
            fprintf(stderr, "cupl: the path in %s is too long\n", dir);
            goto done;
        }
        if (exists(path)) {
            fprintf(stderr, "cupl: Choose a new name. This file already exists:\n%s\n", path);
            goto done;
        }
        if (!write_text(path, text)) goto done;
    }
    if (print && strcmp(print, "spec") == 0) {
        for (int k = 0; k < HEADER_FIELDS; k++) printf("%s=%s\n", header_keys[k], header[k]);
        printf("vectors=%d\n", vectors);
        if (file) printf("file=%s\n", file);
        for (int i = 0; i < n; i++) {
            fputs("signal=", stdout);
            put_escaped(stdout, pins[i] ? pins[i] : "");
            fputc(';', stdout);
            put_escaped(stdout, signals[i].name);
            printf(";%d;%s;%d\n", signals[i].active_low, role_keys[signals[i].role],
                   signals[i].include);
        }
    } else if (print || !dir) {
        fputs(text, stdout);
    }
    rc = 0;
    goto done;
oom:
    fprintf(stderr, "cupl: out of memory\n");
done:
    fflush(stdout);
    free(text);
    if (names) {
        for (int i = 0; i < n; i++) free(names[i]);
        free(names);
    }
    free(signals);
    free(pins);
    free(stem_copy);
    if (have_pld) nd_free_pld_summary(&pld);
    if (have_spec) spec_free(&s);
    return rc;
}

static int new_design(const char *spec_path, const char *library, const char *print,
                      const char *dir)
{
    struct spec_file s;
    struct nd_spec spec;
    struct nd_pin *pins[3] = {NULL, NULL, NULL};
    char *text = NULL, *pin_text = NULL, **missing = NULL;
    int nmissing = 0, rc = 1;

    if (spec_read(&s, spec_path, 0) != 0 || spec_number_pins(&s, library) != 0) goto done;
    for (int k = 0; k < 3; k++) {
        pins[k] = (struct nd_pin *)calloc((size_t)s.counts[k] + 1, sizeof(struct nd_pin));
        if (!pins[k]) goto oom;
    }
    spec_design(&s, &spec, pins);
    {
        const int rtl = s.language == ND_VERILOG || s.language == ND_VHDL;

        text = nd_source(&spec);
        pin_text = rtl ? nd_pin_constraints(&spec) : NULL;
        missing = nd_unnumbered_pins(&spec, &nmissing);
        if (!text || (rtl && !pin_text) || !missing) goto oom;

        if (dir) {
            char path[PATH_MAX], pins_path[PATH_MAX];
            const char *stem = output_stem(&s);
            if (!stem) goto done;
            if (nmissing > 0) {
                fprintf(stderr, "cupl: %s designs need a package pin number for every pin. "
                                "Enter a number for: ", nd_language_name(s.language));
                for (int i = 0; i < nmissing; i++) fprintf(stderr, "%s%s", i ? ", " : "", missing[i]);
                fprintf(stderr, "\n");
                goto done;
            }
            if (!output_path(path, sizeof(path), dir, stem, nd_source_suffix(s.language)) ||
                !output_path(pins_path, sizeof(pins_path), dir, stem, "pins")) {
                fprintf(stderr, "cupl: the path in %s is too long\n", dir);
                goto done;
            }
            if (exists(path) || (rtl && exists(pins_path))) {
                fprintf(stderr, "cupl: Choose a new project name. This file already exists:\n%s\n",
                        exists(path) ? path : pins_path);
                goto done;
            }
            if (!write_text(path, text) || (rtl && !write_text(pins_path, pin_text))) goto done;
        }
        if (print || !dir) {
            const char *what = print ? print : "source";
            if (strcmp(what, "source") == 0) {
                fputs(text, stdout);
            } else if (strcmp(what, "pins") == 0) {
                if (!rtl) {
                    fprintf(stderr, "cupl: only Verilog and VHDL designs have pin constraints\n");
                    goto done;
                }
                fputs(pin_text, stdout);
            } else if (strcmp(what, "spec") == 0) {
                print_spec(stdout, &s);
            } else if (strcmp(what, "module") == 0) {
                char *module = nd_module_name(&spec);
                if (!module) goto oom;
                printf("%s\n", module);
                free(module);
            } else if (strcmp(what, "unnumbered") == 0) {
                for (int i = 0; i < nmissing; i++) printf("%s\n", missing[i]);
            } else {
                new_design_usage();
                goto done;
            }
        }
        rc = 0;
        goto done;
    }
oom:
    fprintf(stderr, "cupl: out of memory\n");
done:
    fflush(stdout);
    free(text);
    free(pin_text);
    nd_free_strings(missing, nmissing);
    for (int k = 0; k < 3; k++) free(pins[k]);
    spec_free(&s);
    return rc;
}

int cupl_new_design_main(int argc, char **argv)
{
    const char *spec = NULL, *pld = NULL, *library = NULL, *print = NULL, *dir = NULL;
    int mode = -1;

    for (int i = 1; i < argc && mode < 0; i++) {
        if (strcmp(argv[i], "--new-design") == 0 || strcmp(argv[i], "--new-simulation") == 0) mode = 3;
    }
    if (mode < 0) return -1;
    mode = -1;
    for (int i = 1; i < argc; i++) {
        const char **value = NULL;
        if (strcmp(argv[i], "--new-design") == 0) {
            if (mode == 1) mode = 2;
            else if (mode < 0) mode = 0;
            value = &spec;
        } else if (strcmp(argv[i], "--new-simulation") == 0) {
            if (mode == 0) mode = 2;
            else if (mode < 0) mode = 1;
            /* --new-simulation --from-pld design takes no spec */
            if (i + 1 < argc && strcmp(argv[i + 1], "--from-pld") == 0) continue;
            value = &spec;
        } else if (strcmp(argv[i], "--from-pld") == 0) {
            value = &pld;
        } else if (strcmp(argv[i], "-u") == 0) {
            value = &library;
        } else if (strcmp(argv[i], "--print") == 0) {
            value = &print;
        } else if (strcmp(argv[i], "--output-dir") == 0) {
            value = &dir;
        } else {
            new_design_usage();
            return 1;
        }
        if (++i == argc || !argv[i][0] || *value) {
            new_design_usage();
            return 1;
        }
        *value = argv[i];
    }
    if (mode < 0 || mode == 2 || (mode == 0 && (!spec || pld)) ||
        (mode == 1 && (spec ? pld != NULL : pld == NULL))) {
        new_design_usage();
        return 1;
    }
#ifdef _WIN32
    /* the files have LF line ends on every host */
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    if (mode == 1) return new_simulation(spec, pld, library, print, dir);
    return new_design(spec, library, print, dir);
}
