/*
 * main.c - cupl
 *
 * Reads the command line (cupl_parse_options), prints the usage or the
 * "no library" message when it is not usable and otherwise runs the
 * compiler driver (cupl_driver_run).
 */

#include "platform.h"
#include "banner.h"
#include "cli.h"
#include "cupl_phases.h"

#include <stdio.h>

/* First lines of the usage and "no library" messages; the build date is
 * when this file was compiled. */
static void cupl_banner(void) {
    printf("\n%s %s cupl: Universal Compiler for Programmable Logic\n", PROGRAM_NAME, PROGRAM_VERSION);
    printf("%s\n", PROGRAM_COPYRIGHT);
    printf("Created %s %s\n\n", __DATE__, __TIME__);
}

static void cupl_usage(void) {
    cupl_banner();
    printf("USAGE: cupl [-flags] [library] [device] file\n");
    printf("FLAGS:\n");
    printf(" -a create absolute file               -p create PDIF file\n");
    printf(" -b create Berkeley PLA file           -qsubtle warnings OFF\n");
    printf(" -c create central fuse numbers        -r Do NOT expand Macro Products\n");
    printf(" -d append fuses in doc file           -sWINSIM follows CUPL\n");
    printf(" -e create expanded macro definition   -t append truth table in doc file\n");
    printf(" -f create Function file               -u use specified library\n");
    printf(" -g create Gates file                  -w simulate & generate waveform (.wo)\n");
    printf(" -h create ALL download files          -x create extended listing in doc file\n");
    printf(" -i create IFL file                    -zDeactivate unused global OR gates\n");
    printf(" -j create JEDEC file                  -V, --version  show the version\n");
    printf(" -jx create JEDEC file with expanded listing\n");
    printf(" -kb Optimize product term usage (overrides the DEMORGAN statement in file)\n");
    printf(" -kd Demorganize all pins and pinnodes (overrides the DEMORGAN statement)\n");
    printf(" -ks Force product term sharing (enable group reduction)\n");
    printf(" -kx Do not expand XOR equations (virtual or fitter that supports XOR gates)\n");
    printf(" -za create ABEL-HDL source of the compiled design (.abl)\n");
    printf(" -l create listing file                \n");
    printf(" -m0 NO minimization                   -n use the Logic file Name for the Output\n");
    printf(" -m1 Quick minimization(default)       -o ONE Hot state machine Bit Encoding\n");
    printf(" -m2 Quine-McCluskey \n");
    printf(" -m3 Presto          \n");
    printf(" -m4 Espresso        \n");
    printf("RTL input (.v/.sv/.vhd/.vhdl):\n");
    printf(" --top name         select the top module/entity (default: automatic)\n");
    printf(" --pins file.pins   assign port bits to device pins\n");
    printf(" --source file      add another source file (repeatable)\n");
    printf(" --yosys program    select the gate synthesis executable\n");
    printf(" --edif file.edf    import a synthesized netlist\n");
    printf("Verilog/SystemVerilog options:\n");
    printf(" --include dir      add an include directory (repeatable)\n");
    printf(" --define NAME=val  define a preprocessor macro (repeatable)\n");
    printf("VHDL options:\n");
    printf(" --ghdl program     select the VHDL synthesis executable\n");
    printf(" --vhdl-standard 93|08  select the language standard (default: 08)\n");
    printf(" --work-library name   select the primary library (default: work)\n");
    printf(" --architecture name   select an architecture of --top\n");
    printf(" --generic NAME=value  override a generic (repeatable)\n");
    printf(" --library-source NAME=file  add a dependency library source\n");
    printf("New designs (File > New Project and New Simulation of the IDE):\n");
    printf(" --new-design spec      print the source of a new design described by the spec\n");
    printf(" --new-simulation spec  print a simulation template (.si) for the spec's signals\n");
    printf(" --new-simulation --from-pld design  the template for the signals of a CUPL design\n");
    printf("   --print what         source (default), pins, spec, module or unnumbered;\n");
    printf("                        for --new-simulation si (default) or spec\n");
    printf("   --output-dir dir     write name.pld/.v/.vhd/.abl/.pds (and name.pins) or name.si there\n");
    printf("   -u library           number the pins marked * from this device library\n");
    printf("Normal exit\n");
}

int main(int argc, char **argv) {
    fusecraft_init_file_mode();
    static struct cupl_options opt;

    if (cli_version_option(argc, argv, "cupl")) {
        return 0;
    }
    if (cli_has_option(argc, argv, "--help")) {
        cupl_usage();
        return 0;
    }
    {
        int rc = cupl_new_design_main(argc, argv);
        if (rc >= 0) return rc;
    }
    switch (cupl_parse_options(argc, argv, &opt)) {
    case CUPL_OPTIONS_USAGE:
        cupl_usage();
        return 1;
    case CUPL_OPTIONS_NO_LIBRARY:
        cupl_banner();
        printf("Could not find LIBCUPL in ENVIRONMENT\n");
        printf("Normal exit\n");
        return 1;
    default:
        break;
    }

    int rc = cupl_driver_run(&opt);
    printf("\nNormal exit\n");
    printf("Error Code = %d\n\n", rc);
    return rc;
}
