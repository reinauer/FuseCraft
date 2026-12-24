/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_SIM_EXPORT_H
#define FUSECRAFT_SIM_EXPORT_H
#include <stdio.h>

enum { SIM_EXPORT_LABELS = 1u << 2 };

/* Only the two standalone converters link the generated dictionary.
 * An empty library path selects it after normal discovery failed. */
typedef size_t (*sim_image_reader_t)(const char *, unsigned char *);
size_t sim_builtin_device(const char *name, unsigned char *image);
void sim_set_builtin_reader(sim_image_reader_t reader);
/* The package pins of the built-in decoders without an image: kind[p]
 * for pins 1 to the returned count, as device_package_kinds gives them. */
size_t sim_builtin_package(const char *name, unsigned char *kind);
void sim_set_builtin_package(sim_image_reader_t reader);

void sim_export_devices(FILE *out);

/* The device options of a fuse map that the logic does not show:
 * security, user code, JTAG pins, termination, and slew rate, power
 * mode and open drain of each output pin. One item per setting, e.g.
 * "security" = "off" or "pin 12 slew" = "fast". A project target sets
 * carried for every item its sources reproduce. */
typedef struct {
    char key[40], value[72];
    int carried;
} sim_option_t;
typedef struct {
    sim_option_t *items;
    unsigned count, capacity;
    char family[24];            /* "atf150x", "xc9500xl", ..., "" if unknown */
    char device[48];            /* the decoded device */
} sim_options_t;
int sim_option_add(sim_options_t *o, const char *key, const char *format, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 3, 4)))
#endif
    ;
sim_option_t *sim_option_find(sim_options_t *o, const char *key);
void sim_options_free(sim_options_t *o);
/* Decode the options of a map; 0 with a message if it cannot be read. */
int sim_load_options(const char *path, const char *library, const char *device, unsigned flags,
                     sim_options_t *options, char *error, size_t size);
/* "KEY VALUE" lines, in decoding order. */
int sim_print_options(FILE *out, const sim_options_t *o);

/* Where validate.py of a project finds the FuseCraft programs first. */
typedef struct {
    const char *tools;          /* directory of the FuseCraft programs, or NULL */
    const char *library;        /* the -u library given to jedsim, or NULL */
} sim_project_env_t;

int sim_cupl_project(const char *dest, const char *path, const char *library,
                     const char *device, unsigned flags, const char *pins,
                     const sim_project_env_t *env, char *error, size_t size);

/* Xilinx ISE project for an XC9500 or XC9500XL map: synthesizable
 * HDL, pin locks and the commands to rebuild it. */
int sim_ise_project(const char *dest, const char *path, const char *library,
                    const char *device, unsigned flags, const char *pins, int vhdl,
                    const sim_project_env_t *env, char *error, size_t size);
/* The native HDL and UCF pin locks of one design. target receives the
 * decoded device; keeper is 1 for keeper termination, 0 for float and
 * -1 when no pad is used. Pin options of opts that the UCF sets are
 * marked carried; opts may be NULL. */
int sim_ise_sources(FILE *hdl, FILE *ucf, const char *path, const char *library, const char *device,
                    unsigned flags, const char *pins, int vhdl, char *target, size_t target_size,
                    int *keeper, sim_options_t *opts, char *error, size_t size);

/* A FuseCraft Verilog or VHDL project for a GAL or PAL map: the HDL,
 * a .pins file, test vectors and the cupl --top command that compiles
 * them. sim_hdl_model() says whether cupl --top maps the device. */
int sim_hdl_model(const char *device);
int sim_hdl_project(const char *dest, const char *path, const char *library,
                    const char *device, unsigned flags, const char *pins, int vhdl,
                    const sim_project_env_t *env, char *error, size_t size);
/* The HDL and the pin constraints (NAME : PIN) of one design; target
 * receives the device mnemonic that cupl takes. */
int sim_fusecraft_hdl_sources(FILE *hdl, FILE *constraints, const char *path, const char *library,
                            const char *device, unsigned flags, const char *pins, int vhdl,
                            char *target, size_t target_size, char *error, size_t size);

/* Quartus II 13.0 project for a MAX 7000 programming file: the
 * synthesizable HDL, a .qsf with the device, pin locations and device
 * options, and the command to rebuild it. */
int sim_quartus_project(const char *dest, const char *path, const char *library,
                        const char *device, unsigned flags, const char *pins, int vhdl,
                        const sim_project_env_t *env, char *error, size_t size);
/* The native HDL and the pin assignments of the .qsf: the location of
 * every used pad, and the slew rate, open drain and turbo bit of every
 * output pin, which are marked carried in opts (may be NULL). */
int sim_quartus_sources(FILE *hdl, FILE *qsf, const char *path, const char *library, const char *device,
                        unsigned flags, const char *pins, int vhdl, char *target, size_t target_size,
                        sim_options_t *opts, char *error, size_t size);
/* MAX+PLUS II project for a MAX 5000, MAX 9000, classic EPLD or MAX 7000
 * map: AHDL, an .acf with device, pin locks and device options, and the
 * command to rebuild it. */
int sim_maxplus_project(const char *dest, const char *path, const char *library,
                        const char *device, unsigned flags, const char *pins,
                        const sim_project_env_t *env, char *error, size_t size);
/* ispLEVER Classic 2.1 project for an ispLSI 1000 map: ABEL, the .xpn pin
 * locks, the .par device options, and the ispEXPERT steps to rebuild it. */
int sim_isplever_project(const char *dest, const char *path, const char *library,
                         const char *device, unsigned flags, const char *pins,
                         const sim_project_env_t *env, char *error, size_t size);
/* XACT 6.0.1 project for an XC7300 map: PLUSASM with the pins locked
 * in the source, a VMF of the same locks for XACT 5.0 FITEQN -f, the
 * XEMAKE6 control file and the step that rebuilds RECOVER.PRG. */
int sim_xepld_project(const char *dest, const char *path, const char *library,
                      const char *device, unsigned flags, const char *pins,
                      const sim_project_env_t *env, char *error, size_t size);
/* ispLEVER Classic 2.1 project for an ispMACH 4000 map: ABEL, the .lct
 * constraint file (part, pin locations, pad settings, power-up levels and
 * device options) and the ispLEVER steps to rebuild it with lpf4k. */
int sim_isplever4k_project(const char *dest, const char *path, const char *library,
                           const char *device, unsigned flags, const char *pins,
                           const sim_project_env_t *env, char *error, size_t size);
/* The portable source of FORMAT (ahdl, or abel-isplever: ABEL whose pins
 * have no numbers) and one pin lock per used pad: "  |NAME : INPUT_PIN = 4;"
 * for an .acf, "NAME<tab><tab>IN<tab>4" for an ispLEVER .xpn, or with
 * plusasm-xact (PLUSASM with output enables and the pins locked in the
 * source) "NAME PIN4" VMF lines. A ball name replaces the number.
 * With ahdl and logic, *logic receives the LOGIC_OPTIONS lines of the
 * output pins (slow slew, turbo off; NULL for none, free it), and the
 * pin options of opts they set are marked carried. *unknown, if not
 * NULL, becomes nonzero when a register's clear and preset can be active
 * together on a device that leaves the level unknown then (MAX 5000,
 * MAX 9000): the source keeps that, and only a three-valued comparison
 * (jedcompare --match-unknown) can prove the rebuilt map equal. */
int sim_boolean_sources(FILE *src, FILE *locks, const char *path, const char *library,
                        const char *device, unsigned flags, const char *pins, const char *format,
                        char *target, size_t target_size, sim_options_t *opts, char **logic,
                        int *unknown, char *error, size_t size);
/* Whether the library has a CUPL entry named device. */
int sim_library_entry(const char *library, const char *device);

/* The source of validate.py, which every project directory receives. */
extern const char sim_validate_script[];

/* Load one design and write only after all target checks have passed. */
int sim_export(FILE *out, const char *path, const char *library, const char *device,
               unsigned flags, const char *format, const char *pins, char *error, size_t size);
#endif
