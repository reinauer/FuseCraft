/*
 * newdesign.h - the starting files of a new design.
 *
 * The New Project dialog of the IDE and `cupl --new-design` write the same
 * files from the same description: the header fields, the language, the
 * device and the input pins, output pins and pinnodes. The source declares
 * the pins and gives every output a placeholder equation (the first output
 * is the AND of the inputs, the others are 0). Verilog and VHDL designs
 * take their package pins from a pin constraint file (.pins).
 *
 * The default pin numbers of a device come from the roles of its pins in
 * the device library. The New Simulation wizard's .si template is written
 * here too, from the signals the wizard lists.
 *
 * Text is UTF-8. Column widths count UTF-16 code units, as the IDE's
 * editor does, so a design has the same bytes from either. Strings
 * returned are allocated with malloc() and freed by the caller; NULL means
 * the memory ran out.
 */
#ifndef FUSECRAFT_NEWDESIGN_H
#define FUSECRAFT_NEWDESIGN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum nd_language {
    ND_CUPL = 0,
    ND_VERILOG = 1,
    ND_VHDL = 2,
    ND_ABEL = 3,
    ND_PALASM = 4
};
#define ND_LANGUAGES 5

/* The header fields of a design or simulation. A NULL field is empty. */
struct nd_header {
    const char *name;
    const char *partno;
    const char *date;       /* empty: today, as MM/DD/YYYY */
    const char *revision;
    const char *designer;
    const char *company;
    const char *assembly;
    const char *location;
    const char *device;
};

struct nd_pin {
    const char *number;     /* pin or node number or range; empty: none */
    const char *name;       /* empty: in<i>, out<i> or node<i> */
    int active_low;
    const char *comment;    /* description; empty: none */
};

struct nd_spec {
    struct nd_header header;
    int language;           /* enum nd_language */
    const struct nd_pin *inputs;
    int ninputs;
    const struct nd_pin *outputs;
    int noutputs;
    const struct nd_pin *pinnodes;
    int npinnodes;
};

/* The language's name ("ABEL-HDL"), the suffix of its sources without the
 * dot ("abl"), the file dialog filter for them, and its key in a spec
 * ("abel"); NULL for an unknown language. */
const char *nd_language_name(int language);
const char *nd_source_suffix(int language);
const char *nd_source_filter(int language);
const char *nd_language_key(int language);
/* The language of a key or suffix (case ignored), or -1. */
int nd_language_from_key(const char *key);

/* The source of the design in its language. */
char *nd_source(const struct nd_spec *spec);
char *nd_cupl_source(const struct nd_spec *spec);
char *nd_verilog_source(const struct nd_spec *spec);
char *nd_vhdl_source(const struct nd_spec *spec);
char *nd_abel_source(const struct nd_spec *spec);
char *nd_palasm_source(const struct nd_spec *spec);
/* The pin constraints (<name>.pins) of a Verilog or VHDL design. */
char *nd_pin_constraints(const struct nd_spec *spec);
/* The name of the Verilog module, VHDL entity or ABEL-HDL module: the
 * design name made a valid identifier of the language. */
char *nd_module_name(const struct nd_spec *spec);
/* The names of the pins that need a package pin number in the language but
 * have none; *count is set to their number. Free with nd_free_strings(). */
char **nd_unnumbered_pins(const struct nd_spec *spec, int *count);
void nd_free_strings(char **strings, int count);

/* What a package pin can be used for, from the device's pin records
 * (section 6), node records (section 7) and power pins (section 3). */
enum nd_pin_role_flags {
    ND_PIN_INPUT = 1,           /* feeds the AND array */
    ND_PIN_OUTPUT = 2,          /* driven by a macrocell */
    ND_PIN_COMBINATIONAL = 4,   /* an output that need not be registered */
    ND_PIN_CLOCK = 8,           /* a clock or output enable input */
    ND_PIN_RESERVED = 16        /* power, ground or not to be connected */
};

struct nd_pin_role {
    int pin;
    unsigned roles;             /* nd_pin_role_flags */
};

/* The roles of the package pins 1..pins of a device image of `size` bytes,
 * in ascending order of pin, into `roles` (room for `pins` entries); pins
 * without a role are left out. Returns the number of entries, or -1 if the
 * memory ran out. */
int nd_image_pin_roles(const uint8_t *image, uint32_t size, int pins,
                       struct nd_pin_role *roles);

/* The package pin count and pin roles of `device` (case ignored) in the
 * library `path`, read as the IDE's device browser reads it. *roles is
 * allocated (free() it) and *count set. Returns 1 if the device was found,
 * 0 if the library has no such device, -1 if the library cannot be read or
 * the memory ran out. */
int nd_library_pin_roles(const char *path, const char *device, int *pins,
                         struct nd_pin_role **roles, int *count);

/* The default pin numbers of `inputs` input and `outputs` output pins on a
 * device: inputs take the input-only pins (clock and enable inputs last),
 * then the input/output pins the outputs leave; outputs take the pins with
 * a macrocell, combinational ones first. Pins in `taken`, power, ground and
 * reserved pins are left out; a pin without a suitable package pin gets 0. */
void nd_default_pin_numbers(const struct nd_pin_role *roles, int nroles,
                            int inputs, int outputs,
                            const int *taken, int ntaken,
                            int *input_pins, int *output_pins);

/* The New Simulation wizard: a .si template with `vectors` vectors (at
 * least 1) for the included signals. Inputs step through binary counts,
 * clocks get C and outputs * (computed by the simulator). The date is used
 * as given. */
enum nd_signal_role {
    ND_SIGNAL_INPUT = 0,
    ND_SIGNAL_CLOCK = 1,
    ND_SIGNAL_OUTPUT = 2
};

struct nd_signal {
    const char *name;
    int active_low;
    int role;                   /* enum nd_signal_role */
    int include;
};

char *nd_simulation(const struct nd_header *header,
                    const struct nd_signal *list, int count, int vectors);

/* Whether the wizard takes an input signal for a clock: named clk or clock
 * (case ignored), or on pin 1 with "ck" in its name. */
int nd_looks_like_clock(const char *name, const char *pin);

/* The New Simulation wizard's reading of a CUPL design (newsim.c): the
 * header statements, the signals of its PIN, PINNODE and NODE declarations
 * in their order, whether the design drives each, and its FIELDs. This is
 * pattern matching, not the compiler: it reads what the IDE's wizard has
 * always read, quirks included (a pin numbered x1 or +7, or named with
 * other than ASCII letters, is left out; a header value ends at ';'). */
#define ND_HEADER_FIELDS 9

struct nd_pld_signal {
    char *name;
    char *pin;          /* the number, or the declaration's list as written */
    int active_low;     /* declared !name */
    int output;         /* driven by an equation, SEQUENCE, TABLE, OUT or function */
    int clock;          /* an input named like a clock (nd_looks_like_clock) */
};

struct nd_pld_field {
    char *name;
    char *expr;         /* [a, b, q3..0] */
    char **members;     /* without '!' */
    int nmembers;
};

struct nd_pld_summary {
    /* name, partno, date, revision, designer, company, assembly, location,
     * device; a field the design lacks is the wizard's default (Design1,
     * 00, today, 01, Engineer, FuseCraft, None, None, g16v8a) */
    char *header[ND_HEADER_FIELDS];
    struct nd_pld_signal *list;     /* not "signals", a Qt keyword */
    int nsignals;
    struct nd_pld_field *fields;
    int nfields;
};

/* Reads `length` bytes of UTF-8 design text. Returns 0, or -1 if the memory
 * ran out or a list expands to more than a million signals (*summary is
 * then empty). Free with nd_free_pld_summary(). */
int nd_parse_pld(const char *text, size_t length, struct nd_pld_summary *summary);
void nd_free_pld_summary(struct nd_pld_summary *summary);
/* The names of a signal list ("[a, !b, q3..0]" or one name), as the wizard
 * expands it; *count is set. NULL if the memory ran out. Free with
 * nd_free_strings(). */
char **nd_expand_signal_list(const char *expr, int *count);

/* Today's date as the dialogs show it, MM/DD/YYYY, into buf (>= 11 bytes). */
void nd_today(char *buf, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* FUSECRAFT_NEWDESIGN_H */
