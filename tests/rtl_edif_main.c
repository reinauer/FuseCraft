/* SPDX-License-Identifier: BSD-2-Clause */
#include "rtl_edif.h"

int main(int argc, char **argv)
{
    if (argc != 8) return 2;
    return rtl_edif_to_cupl(argv[1], argv[2], argv[3], argv[4], argv[5],
                            argv[6], argv[7], stderr);
}
