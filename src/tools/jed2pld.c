/* SPDX-License-Identifier: BSD-2-Clause */
#include "sim_pld.h"
#include "sim_export.h"

int main(int argc, char **argv)
{
    sim_set_builtin_reader(sim_builtin_device);
    sim_set_builtin_package(sim_builtin_package);
    return jed2pld_cli(argc, argv);
}
