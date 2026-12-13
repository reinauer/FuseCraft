/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef LINCUPL_SIM_EXPORT_H
#define LINCUPL_SIM_EXPORT_H
#include <stdio.h>

enum { SIM_EXPORT_LABELS = 1u << 2 };

void sim_export_devices(FILE *out);
int sim_cupl_project(const char *dest, const char *path, const char *library,
                     const char *device, unsigned flags, const char *pins,
                     char *error, size_t size);

/* Load one design and write only after all target checks have passed. */
int sim_export(FILE *out, const char *path, const char *library, const char *device,
               unsigned flags, const char *format, const char *pins, char *error, size_t size);
#endif
