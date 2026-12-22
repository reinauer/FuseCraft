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
 * Empty or missing fields take the dialog's defaults.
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
    "NewDesign", "00", "", "01", "Engineer", "LinCUPL", "None", "None", "g16v8a"};

struct spec_pin {
    char *number;
    char *name;
    int active_low;
    char *comment;
    int automatic;   /* number "*": the device's default */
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

static char *read_all(const char *path)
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
    return text;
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
    if (library ? !lincupl_resolve_explicit_dl(library, path, sizeof(path))
                : !lincupl_find_default_dl(path, sizeof(path))) {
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
static const char *output_stem(const struct spec_file *s)
{
    const char *stem = s->file ? s->file : s->header[H_NAME];
    if (!stem[0] || strcmp(stem, ".") == 0 || strcmp(stem, "..") == 0 || strchr(stem, '/') ||
        strchr(stem, '\\')) {
        fprintf(stderr, "cupl: \"%s\" is no file name; give one with file= in the spec\n", stem);
        return NULL;
    }
    return stem;
}

static void new_design_usage(void)
{
    fprintf(stderr,
            "USAGE: cupl --new-design spec [-u library] [--print what] [--output-dir dir]\n"
            "       cupl --new-simulation spec [-u library] [--output-dir dir]\n"
            "what: source (default), pins, spec, module or unnumbered\n");
}

static int new_design(const char *spec_path, const char *library, const char *print,
                      const char *dir, int simulation)
{
    struct spec_file s;
    struct nd_spec spec;
    struct nd_pin *pins[3] = {NULL, NULL, NULL};
    char *text = NULL, *pin_text = NULL, **missing = NULL;
    int nmissing = 0, rc = 1;

    if (spec_read(&s, spec_path, simulation) != 0 || spec_number_pins(&s, library) != 0) goto done;
    for (int k = 0; k < 3; k++) {
        pins[k] = (struct nd_pin *)calloc((size_t)s.counts[k] + 1, sizeof(struct nd_pin));
        if (!pins[k]) goto oom;
    }
    spec_design(&s, &spec, pins);
    {
        const int rtl = s.language == ND_VERILOG || s.language == ND_VHDL;

        if (simulation) {
            /* the wizard's signals of the generated design: inputs (clocks
             * by name) and pinnodes, then the outputs */
            struct nd_signal *signals =
                (struct nd_signal *)calloc((size_t)s.norder + 1, sizeof(*signals));
            char **names = (char **)calloc((size_t)s.norder + 1, sizeof(char *));
            int n = 0;
            if (!signals || !names) {
                free(signals);
                free(names);
                goto oom;
            }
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
                        if (names[n]) sprintf(names[n], "%s%d", prefix, i);
                        signals[n].name = names[n] ? names[n] : "";
                    }
                    signals[n].active_low = p->active_low;
                    signals[n].include = 1;
                    if (k == KIND_OUTPUT) {
                        signals[n].role = ND_SIGNAL_OUTPUT;
                    } else if (k == KIND_CLOCK ||
                               nd_looks_like_clock(signals[n].name, p->number ? p->number : "")) {
                        signals[n].role = ND_SIGNAL_CLOCK;
                    } else {
                        signals[n].role = ND_SIGNAL_INPUT;
                    }
                    n++;
                }
            }
            text = nd_simulation(&spec.header, signals, n, s.vectors);
            for (int i = 0; i < n; i++) free(names[i]);
            free(names);
            free(signals);
            if (!text) goto oom;
            if (dir) {
                char path[PATH_MAX];
                const char *stem = output_stem(&s);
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
            } else {
                fputs(text, stdout);
            }
            rc = 0;
            goto done;
        }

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
    const char *spec = NULL, *library = NULL, *print = NULL, *dir = NULL;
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
            value = &spec;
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
    if (mode < 0 || mode == 2 || !spec || (mode == 1 && print)) {
        new_design_usage();
        return 1;
    }
#ifdef _WIN32
    /* the files have LF line ends on every host */
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    return new_design(spec, library, print, dir, mode == 1);
}
