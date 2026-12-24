/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_SIM_PLD_H
#define FUSECRAFT_SIM_PLD_H

#include <stdio.h>
int jed2pld_cli(int argc, char **argv);
int sim_pld_write(FILE *out, FILE *err, const char *path, const char *device, const char *format,
                   const char *pins, int strict, int alternate, int labels);
#endif
