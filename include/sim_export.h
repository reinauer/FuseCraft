/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef LINCUPL_SIM_EXPORT_H
#define LINCUPL_SIM_EXPORT_H
#include <stdio.h>

enum { SIM_EXPORT_LABELS = 1u << 2 };

/* Only the two standalone converters link the generated dictionary.
 * An empty library path selects it after normal discovery failed. */
typedef size_t (*sim_image_reader_t)(const char *, unsigned char *);
size_t sim_builtin_device(const char *name, unsigned char *image);
void sim_set_builtin_reader(sim_image_reader_t reader);

void sim_export_devices(FILE *out);
int sim_cupl_project(const char *dest, const char *path, const char *library,
                     const char *device, unsigned flags, const char *pins,
                     char *error, size_t size);

/* Xilinx ISE project for an XC9500 or XC9500XL map: synthesizable
 * HDL, pin locks and the commands to rebuild it. */
int sim_ise_project(const char *dest, const char *path, const char *library,
                    const char *device, unsigned flags, const char *pins, int vhdl,
                    char *error, size_t size);
/* The native HDL and UCF pin locks of one design. target receives the
 * decoded device; keeper is 1 for keeper termination, 0 for float and
 * -1 when no pad is used. */
int sim_ise_sources(FILE *hdl, FILE *ucf, const char *path, const char *library, const char *device,
                    unsigned flags, const char *pins, int vhdl, char *target, size_t target_size,
                    int *keeper, char *error, size_t size);

/* Load one design and write only after all target checks have passed. */
int sim_export(FILE *out, const char *path, const char *library, const char *device,
               unsigned flags, const char *format, const char *pins, char *error, size_t size);
#endif
