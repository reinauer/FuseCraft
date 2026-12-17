/* SPDX-License-Identifier: BSD-2-Clause
 * Print the files that cupl takes for GALasm sources: "galasm PATH". */
#include "galasm_input.h"

#include <stdio.h>

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++)
        if (cupl_is_galasm_source(argv[i])) printf("galasm %s\n", argv[i]);
    return 0;
}
