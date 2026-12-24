#ifndef CUPL_PHASES_H
#define CUPL_PHASES_H

#include <limits.h>
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* The cupl command line, "cupl [-flags] [library] [device] file", as
 * cupl_parse_options leaves it for cupl_driver_run. */
struct cupl_options {
    char flags[64];             /* "&" and the option letters for the phases */
    int run_fitter;             /* -j, -zq or -zx: run the fitter the device names */
    int run_simulator;          /* -s or -w */
    int flag_j;                 /* -j, -n, -w: also passed to the simulator */
    int flag_n;
    int flag_w;
    char library[PATH_MAX];     /* device library */
    char device[128];           /* lower case; "" if none was given */
    char source[PATH_MAX];      /* design file */
    /* RTL synthesis options point into the original argv. */
    const char *rtl_top, *rtl_pins, *rtl_yosys, *rtl_edif;
    const char *rtl_sources[64], *rtl_includes[64], *rtl_defines[64];
    unsigned rtl_source_count, rtl_include_count, rtl_define_count;
    const char *vhdl_ghdl, *vhdl_standard, *vhdl_work, *vhdl_architecture;
    const char *vhdl_generics[64], *vhdl_libraries[64];
    unsigned vhdl_generic_count, vhdl_library_count;
};

enum {
    CUPL_OPTIONS_OK = 0,
    CUPL_OPTIONS_USAGE,         /* unknown flag or missing operand */
    CUPL_OPTIONS_NO_LIBRARY     /* no device library found */
};

/* The csim command line, "csim [-flags] [library] [device] file", as
 * csim_parse_options leaves it for csim_driver_run. */
struct csim_options {
    char flags[8];              /* "&" and the option letters for the simulator
                                 * (at most six: f, j, l, n, w and v) */
    char library[PATH_MAX];
    char device[128];           /* lower case; "" if none was given */
    char source[PATH_MAX];
};

enum {
    CSIM_OPTIONS_OK = 0,
    CSIM_OPTIONS_USAGE,         /* no arguments or too many operands */
    CSIM_OPTIONS_NO_LIBRARY,    /* no device library found */
    CSIM_OPTIONS_NO_SOURCE      /* no design file given */
};

/* Parse the command line of cupl / csim (argv[0] is the program) and find
 * the device library.  csim_parse_options prints "Unknown flag -x" for
 * flags it ignores.  Returns one of the *_OPTIONS_* codes. */
int cupl_parse_options(int argc, char **argv, struct cupl_options *opt);
int csim_parse_options(int argc, char **argv, struct csim_options *opt);

/* Run the compiler phases / the simulator.  The result is 0 on success. */
int cupl_driver_run(const struct cupl_options *opt);
int csim_driver_run(const struct csim_options *opt);

/* cupl --new-design / --new-simulation (src/cupl/new_design.c): the exit
 * status, or -1 if the command line asks for neither. */
int cupl_new_design_main(int argc, char **argv);

/* Entry points of the compiler phases and the simulators.  argv is the
 * argument vector the driver builds for each phase (phase name, work
 * directory, library, id, device, source file, flags, ...).  The result is
 * 0 on success. */
int preprocess_run(int argc, char **argv);
/* Read generated equations while retaining argv[5] for artifact names. */
int preprocess_run_source(int argc, char **argv, const char *input_path);
int parse_run(int argc, char **argv);
int expand_run(int argc, char **argv);
int minimize_run(int argc, char **argv);
/* A default fit may defer product-capacity diagnostics and request one
 * stronger minimization pass. Explicit minimization never takes this path. */
enum { CUPL_RETRY_MINIMIZATION = 2 };
int fusemap_run(int argc, char **argv, int retry_minimize);
/* The outputs without an extension that had more product terms than the
 * device gives them in the last fusemap_run, separated by spaces. */
const char *fusemap_capacity_names(void);

/* The XOR form of the fitter PLA (doc/pla-xor.md).  expand_run sets
 * cupl_xor_form_written when it keeps an XOR for the fitter; with
 * cupl_xor_form_off set it multiplies every XOR out.  The driver sets
 * cupl_xor_form_off to compile again when the design does not fit that
 * way. */
extern int cupl_xor_form_written;
extern int cupl_xor_form_off;

/* How the XOR form is used: $FUSECRAFT_PLA_XOR, else the design's
 * PROPERTY FUSECRAFT { xor_form = auto | on | off; } (cupl_xor_form_property,
 * set by the parser), else auto.  With auto, expand_run sets
 * cupl_xor_form_auto when it writes the XOR form, and the driver fits the
 * design both ways and keeps the better result. */
enum { CUPL_XOR_FORM_UNSET = -1, CUPL_XOR_FORM_OFF, CUPL_XOR_FORM_AUTO, CUPL_XOR_FORM_ON };
extern int cupl_xor_form_property;
extern int cupl_xor_form_auto;
/* auto: the work expand_run may take, 0 for no limit; it sets
 * cupl_xor_form_over_budget and fails when it needs more */
extern long cupl_xor_form_budget;
extern int cupl_xor_form_over_budget;
/* the design name of the Name field; the .jed file is named after it */
extern char cupl_design_name[64];
/* the CUPL_XOR_FORM_* a setting names ("flat" and "always" are the
 * former names of off and on), CUPL_XOR_FORM_UNSET for another word */
int cupl_xor_form_value(const char *text);

/* The simulator; vsima 0 simulates the fuse map (csima), 1 the equations
 * of a virtual or fitted device (vsima). */
int sim_run(int vsima, int argc, char **argv);

#ifdef __cplusplus
}
#endif

#endif /* CUPL_PHASES_H */
