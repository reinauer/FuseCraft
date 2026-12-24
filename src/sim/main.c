/*
 * csim - command line front end of the CUPL simulator.
 *
 * Reads "csim -flags [library] [device] filename" (csim_parse_options),
 * prints the usage or the "no library" message when it is not usable and
 * otherwise runs the simulator driver (csim_driver_run).
 */
#include "platform.h"
#include "cupl_phases.h"
#include "cli.h"

#include <stdio.h>
#include <stdlib.h>

static void csim_usage(int status) {
    printf("Usage: csim -flags <library.dl> filename\n");
    printf("Where -flags:\n");
    printf("  -j Attach test vectors to jedec file\n");
    printf("  -n download filename=PLD filename\n");
    printf("  -l listing file (generate error listing in .so file)\n");
    printf("  -w simulate and generate waveform (.wo and .so files)\n");
    printf("  -f simulate the fuse map in filename.jed (no .abs file required)\n");
    printf("  -u Use specified library (overrides Environment Variable)\n");
    printf("  -V, --version  show the version\n");
    exit(status);
}

int main(int argc, char **argv) {
    fusecraft_init_file_mode();
    static struct csim_options opt;

    if (cli_version_option(argc, argv, "csim")) {
        return 0;
    }
    if (cli_has_option(argc, argv, "--help")) {
        csim_usage(0);
    }
    switch (csim_parse_options(argc, argv, &opt)) {
    case CSIM_OPTIONS_USAGE:
        csim_usage(1);
    case CSIM_OPTIONS_NO_LIBRARY:
        printf("            Unable to read environment variable: LIBCUPL  \n");
        printf("  Please set this variable to point to the directory where the CUPL library \n");
        printf("  is installed or specify the library with the -u flag. \n");
        printf("         (e.g. csim -u %s/fusecraft.dl design). \n", FUSECRAFT_DATADIR);
        return 1;
    case CSIM_OPTIONS_NO_SOURCE:
        printf("Missing input file name\n\n");
        csim_usage(1);
    default:
        break;
    }
    return csim_driver_run(&opt);
}
