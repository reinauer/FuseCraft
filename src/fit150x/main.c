/*
 * main.c - main, command line and the job function of the ATF150x fitter.
 *
 * One program serves the three devices: it is installed as fit1502, fit1504
 * and fit1508 and selects the device from the name it was started under
 * (then from the value of -dev / -device, then defaults to the 1508).
 *
 * The flow: banner, argv -> one command string ("fit1508 <in> -name value
 * ..."; "-str NAME VALUE" becomes " -NAME VALUE"), command string ->
 * parameter list, then the job: check the parameters, open the report,
 * read the design, apply the options, load the gate library and map the
 * design onto it, run the fit driver.
 *
 * The command file "-c file" is not supported. EDIF and EQN pin assignments are
 * read by the input stage when "-pinfile" is specified.
 *
 * FITTERDIR is joined with '/'; without FITTERDIR the directory holding
 * atmel.std is searched for; the temporary log is created in the system's
 * temporary directory.
 */
#include "platform.h"
#include "env.h"
#include "banner.h"
#include "cli.h"
#include "locate.h"
#include "runfit.h"

#include <signal.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base_int.h"
#include "dev.h"
#include "fit.h"
#include "lib.h"
#include "min.h"
#include "syn.h"
#include "tt.h"

FitOptions g_opt;               /* the options of the run */
int g_fit_mode;              /* enum FitMode */
const char *g_family;
char *g_version;
char *g_command;
char *g_fitterdir;
FitList *g_preassign;
char *g_in_base;
char *g_jedec_file;
char *g_vector_file;
char *g_verilog_file;
char *g_time_file;
char *g_tech_name;
char *g_in_name;

static int   g_signal_count;
static int   g_job_entered;
static char **g_main_argv;      /* the command line, for main_retry_fewer_terms */
static FILE *g_log_in;          /* never opened */
static FILE *g_log_out;         /* never opened */
static char *g_dir_copy_3;      /* third copy of the FITTERDIR prefix, never read */
static char *g_dir_copy_4;      /* fourth copy, never read */

void fit_drv_reset(void);      /* fit_drv.c: start state of the fit modules */

static void main_cleanup_exit(int reinstall);
static void main_install_signals(int enable);

static void not_supported(const char *what)
{
    fflush(stdout);
    fprintf(stderr, "fit150x: %s is not supported\n", what);
    exit(3);
}

/* Where atmel.std is when FITTERDIR does not say: the Fitters directory of
 * $FUSECRAFT_SHARE, the directory of the program, the usual places relative
 * to it, the system directories.  Returns a new string, "" if not found. */
static char *main_find_fitter_dir(void)
{
    static const char *const rel[] = {
        "", "/../share/fusecraft/Fitters", "/share/fusecraft/Fitters", "/../../share/fusecraft/Fitters", "/../Fitters",
        "/../../../share/fusecraft/Fitters", "/../../../../share/fusecraft/Fitters",
        /* where LinCUPL 2.x installed them */
        "/../share/lincupl/Fitters", "/share/lincupl/Fitters", "/../../share/lincupl/Fitters",
        "/../../../share/lincupl/Fitters", "/../../../../share/lincupl/Fitters"
    };
    static const char *const fixed[] = { "/usr/local/share/fusecraft/Fitters", "/usr/share/fusecraft/Fitters",
                                         "/usr/local/share/lincupl/Fitters", "/usr/share/lincupl/Fitters" };
    char cand[PATH_MAX], probe[PATH_MAX + 16], resolved[PATH_MAX], exe_dir[PATH_MAX];
    const char *share = fusecraft_getenv("FUSECRAFT_SHARE");

    if (share != NULL && share[0] != '\0') {
        snprintf(cand, sizeof(cand), "%s/Fitters", share);
        snprintf(probe, sizeof(probe), "%s/atmel.std", cand);
        if (fusecraft_resolve_ci_path(probe, resolved, sizeof(resolved)) == 0)
            return util_strdup(cand);
    }
    if (fusecraft_get_exe_dir(exe_dir, sizeof(exe_dir))) {
        for (size_t i = 0; i < sizeof(rel) / sizeof(rel[0]); i++) {
            snprintf(cand, sizeof(cand), "%s%s", exe_dir, rel[i]);
            snprintf(probe, sizeof(probe), "%s/atmel.std", cand);
            if (fusecraft_resolve_ci_path(probe, resolved, sizeof(resolved)) == 0)
                return util_strdup(cand);
        }
    }
    for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++) {
        snprintf(probe, sizeof(probe), "%s/atmel.std", fixed[i]);
        if (fusecraft_resolve_ci_path(probe, resolved, sizeof(resolved)) == 0)
            return util_strdup(fixed[i]);
    }
    return util_strdup("");
}

/* the directory of the gate library ($FITTERDIR) and the
 * prefixes made from it, ending in '/'; temporary files go to $TMPDIR
 * (default /tmp). */
static int main_init_paths(void)
{
    const char *env = util_getenv("FITTERDIR");
    const char *tmp = getenv("TMPDIR");
    char prefix[PATH_MAX];

    if (env == NULL || env[0] == '\0')
        g_fitterdir = main_find_fitter_dir();
    else
        g_fitterdir = util_strdup(env);
    g_lib_prefix = util_strdup(g_fitterdir);
    g_dir_copy_3 = util_strdup(g_fitterdir);
    g_dir_copy_4 = util_strdup(g_fitterdir);
    util_str_append(&g_lib_prefix, "/");
    util_str_append(&g_dir_copy_3, "/");
    util_str_append(&g_dir_copy_4, "/");
#ifdef _WIN32
    if (tmp == NULL || tmp[0] == '\0')
        tmp = getenv("TEMP");
    if (tmp == NULL || tmp[0] == '\0')
        tmp = getenv("TMP");
    if (tmp == NULL || tmp[0] == '\0')
        tmp = ".";
#else
    if (tmp == NULL || tmp[0] == '\0')
        tmp = "/tmp";
#endif
    snprintf(prefix, sizeof(prefix), "%s/fit150x.%ld.", tmp, (long)getpid());
    g_tmp_prefix = util_strdup(prefix);
    return 0;
}

/* start of a run: exit code, message stream, paths, entity table. */
static void main_init(FILE *log_in, FILE *log_out)
{
    g_signal_count = 0;
    g_tree_gc = NULL;
    g_exit_code = 0;
    (void)log_in;
    if (log_out == NULL)
        log_out = stdout;
    g_msg = log_out;
    util_echo_set(log_out);
    main_init_paths();
    g_verbose = 0;
    fit_prep_nop();
    entity_table_init();
    util_timer_reset();
}

/* Technology options have not been parsed yet, so name only the family. */
static void main_print_banner(void)
{
    g_family = dev_family_string();
    g_version = util_strdup(PROGRAM_VERSION);
    if (g_fit_fewer_terms != 0)     /* the run that tried first has printed it */
        return;
    fprintf(g_msg, "%s %s fit%s: ATF%s Fitter\n", PROGRAM_NAME, g_version, g_family, g_family);
    fprintf(g_msg, "%s\n", PROGRAM_COPYRIGHT);
}

/* index of `option` among argv[1], argv[3], argv[5] ... */
static int main_find_deb_option(int argc, char **argv, const char *option)
{
    for (int i = 1; i < argc; i += 2) {
        if (util_str_choice(argv[i], 1, option) != 0)
            return i;
    }
    return 0;
}

/* messages back to the console */
static void main_reset_msg(void)
{
    g_verbose = 1;
    if (g_msg != stdout)
        util_fclose(g_msg);
    g_msg = stdout;
    util_echo_off();
    util_echo_set(g_msg);
}

/* SIGINT prints "User Interruption" and returns to the job,
 * which ends the run with exit code 4; any other signal but SIGTERM is an
 * internal error and ends the program with status 7. */
static void main_signal_handler(int sig)
{
    signal(sig, main_signal_handler);
    main_reset_msg();
    if (sig == SIGINT) {
        g_exit_code = 4;
        fprintf(g_msg, "\nUser Interruption\n");
    } else {
        if (sig != SIGTERM) {
            g_exit_code = 7;
            fprintf(g_msg, "\n\nINTERNAL ERROR - Please contact your Hot-Line\n");
            exit(g_exit_code);
        }
        fflush(g_msg);
        g_exit_code = 0;
        main_cleanup_exit(1);
    }
    fflush(g_msg);
    g_signal_count++;
    if (g_signal_count < 0x32)
        longjmp(g_job_jmp, g_signal_count);
    fprintf(g_msg, "\nToo many internal errors or user interruptions. Exiting.\n");
    exit(g_exit_code);
}

/* removes the temporary files, closes the logs and exits with
 * g_exit_code. */
static void main_cleanup_exit(int reinstall)
{
    tmp_cleanup();
    if (g_log_in != NULL)
        util_fclose(g_log_in);
    if (g_log_out != NULL)
        util_fclose(g_log_out);
    util_final_cleanup();
    exit(g_exit_code);
    main_install_signals(reinstall);    /* not reached */
}

/* installs main_signal_handler for SIGSEGV, SIGABRT, SIGINT, SIGILL. */
static void main_install_signals(int enable)
{
    if (enable != 0) {
        signal(SIGSEGV, main_signal_handler);
        signal(SIGABRT, main_signal_handler);
        signal(SIGINT, main_signal_handler);
        signal(SIGILL, main_signal_handler);
    }
}

/* "-deb N" with N one of 0, 1, 2; the value is not used */
static int main_parse_debug_level(int argc, char **argv)
{
    int i = main_find_deb_option(argc, argv, "-deb");

    if (i == 0)
        return 0;
    if (i + 1 > argc || util_str_choice(argv[i + 1], 3, "0", "1", "2") == 0) {
        fprintf(stdout, "Argument expected for -deb is one out of 0, 1, 2\n");
        return 0;
    }
    return atoi(argv[i + 1]);
}

/* Help lines of the extended mode, each for some of the devices */
enum { D1502 = 1, D1504 = 2, D1508 = 4, DALL = 7 };

typedef struct {
    int devices;
    const char *text;
} HelpLine;

static void main_print_help(const HelpLine *lines, size_t n)
{
    int dev = util_str_icmp(g_family, "1502") == 0 ? D1502 : util_str_icmp(g_family, "1504") == 0 ? D1504 : D1508;

    for (size_t i = 0; i < n; i++) {
        if ((lines[i].devices & dev) != 0)
            fprintf(g_msg, "%s", lines[i].text);
    }
}

/* the short usage text of the extended mode; returns 0. */
static int main_usage_ext(void)
{
    static const HelpLine lines[] = {
        { DALL, " Options:\n" },
        { DALL, "   -help\n" },
        { DALL, "   -o output_file_name (for *.tt3 and *.jed)\n" },
        { D1508, "   -device package_type (PLCC84/TQFP100/PQFP100/PQFP160/CBGA132)\n" },
        { D1508, "   -tech tech_name (ATF1508AS/ATF1508ASV/ATF1508BE)\n" },
        { D1502, "   -device package_type (PLCC44/TQFP44)\n" },
        { D1502, "   -tech tech_name (ATF1502AS/ATF1502ASV/ATF1502BE)\n" },
        { D1504, "   -device package_type  (PLCC44/TQFP44/PLCC68/PLCC84/PQFP100/TQFP100)\n" },
        { D1504, "   -tech tech_name (ATF1504AS/ATF1504ASV/ATF1504BE)\n" },
        { DALL, "   -module module_name\n" },
        { DALL, "   -preassign TRY|keep|ignore (pin preassignment options)\n" },
        { DALL, "   -silent (no message on screen)\n" },
        { DALL, "   -h2 (advanced help option)\n" },
        { DALL, "   -has (advanced help option for AS)\n" },
        { DALL, "   -hbe (advanced help option for BE)\n" },
    };

    fprintf(g_msg, " Usage: fit%s [-i] input_file[.tt2] {options}\n", g_family);
    main_print_help(lines, sizeof(lines) / sizeof(lines[0]));
    return 0;
}

/* the -strategy options from Latch_Synthesis on, the same in every extended mode
 * help text; returns 0. */
static int main_usage_common_ext(void)
{
    static const char *const lines[] = {
        "   -strategy Latch_Synthesis [ON | off ]\n",
        "   -strategy Optimize [ON | off]\n",
        "   -strategy Cascade_Logic [ON | off |= pin_name1 ..pin_nameN]\n",
        "   -strategy Foldback_Logic [ON | off |= node_name1 ..node_nameN]\n",
        "   -strategy Soft_Buffer [on | OFF |= node_name1 ..node_nameN]\n",
        "   -strategy XOR_Synthesis [on | OFF |= pin_name1 ..pin_nameN]\n",
        "   -strategy Push_Gate [on | OFF]\n",
        "   -strategy Verilog_sim [sdf | Verilog | OFF]\n",
        "   -strategy Vhdl_sim [sdf | vhdl | OFF]\n",
        "   -strategy Out_Edif [on | OFF]\n",
        "   -strategy Global_Fold [node_name1 ..node_nameN]\n",
        "   -strategy Global_OE [node_name1 ..node_nameN]\n",
        "   -strategy OE_node [node_Number1..node_NumberN]\n",
        "   -strategy logic_doubling [on | OFF]\n",
        "   -strategy twoclock [clockname]\n",
        "   -strategy pinfile [file] \n"
    };

    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++)
        fprintf(g_msg, "%s", lines[i]);
    return 0;
}

/* the "-h2" text of the extended mode: the -strategy options of all technologies;
 * returns 0. */
static int main_usage_all_ext(void)
{
    static const HelpLine lines[] = {
        { DALL, "   -strategy c [command file name]\n" },
        { DALL, "   -strategy ifmt (input file format) [TT | edif | eqn]\n" },
        { DALL, "   -strategy lib (library file name for edif input)\n" },
        { DALL, "   -strategy MC_power = [   OFF |   on | = pin_name1 pin_name2...] \n" },
        { DALL, "   -strategy open_collector = [   OFF |   on  | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy JTAG = [   off |   ON ] \n" },
        { DALL, "   -strategy power_reset = [   OFF |   on ] \n" },
        { DALL, "   -strategy pd1 [   OFF |   on ] (power down 1)\n" },
        { DALL, "   -strategy pd2 [   OFF |   on ] (power down 2)\n" },
        { DALL, "   -strategy TDI_pullup = [   OFF |   on ] \n" },
        { DALL, "   -strategy TMS_pullup = [   OFF |   on ] \n" },
        { DALL, "   -strategy DEBUG = [   on |   OFF ]\n" },
        { DALL, "   -strategy output_fast [ON | off | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy pin_keep [ off | ON | = pin_name1 pin_name2...]\n" },
        { D1504 | D1508, "   -strategy no_tff [ OFF | on ] \n" },
        { DALL, "   -strategy ues [value ] (2 ASCII characters)\n" },
        { DALL, "   -strategy security [ OFF | on ]\n" },
        { DALL, "   -strategy tPD = [ 5 |15 | 7 | 10 | 20 | 25 ]\n" },
        { D1504 | D1508, "   -strategy voltage_level_A [ 1.5 | 1.8 | 2.5 | 3.3]\n" },
        { D1504 | D1508, "   -strategy voltage_level_B [ 1.5 | 1.8 | 2.5 | 3.3]\n" },
        { D1504 | D1508, "   -strategy SSTL_input [OFF | = pin_name1 pin_name2...]\n" },
        { D1502, "   -strategy voltage_level_A [ 1.8 | 2.5 | 3.3]\n" },
        { D1502, "   -strategy voltage_level_B [ 1.8 | 2.5 | 3.3]\n" },
        { DALL, "   -strategy fast_inlatch [ OFF | on | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy schmitt_trigger [ OFF | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy pull_up [ OFF | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy unused_To_PinKeeper [ off | ON ] \n" },
        { DALL, "   -strategy pull_up_unused [ OFF | on]\n" },
        { DALL, "   -strategy unused_To_Ground [ OFF | on]\n" },
        { DALL, "   -strategy pull_down [ OFF | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy GCLK_ITD = [ AUTO | on | off | GCLK1 | GCLK2 | GCLK3 ]\n" },
    };

    main_print_help(lines, sizeof(lines) / sizeof(lines[0]));
    return main_usage_common_ext();
}

/* the "-has" text of the extended mode: the -strategy options of AS devices; returns 0. */
static int main_usage_as_ext(void)
{
    static const HelpLine lines[] = {
        { DALL, "   -strategy c [command file name]\n" },
        { DALL, "   -strategy ifmt (input file format) [TT | edif | eqn]\n" },
        { DALL, "   -strategy lib (library file name for edif input)\n" },
        { DALL, "   -strategy MC_power = [   OFF |   on | = pin_name1 pin_name2...] \n" },
        { DALL, "   -strategy open_collector = [   OFF |   on  | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy JTAG = [   off |   ON ] \n" },
        { DALL, "   -strategy power_reset = [   OFF |   on ] \n" },
        { DALL, "   -strategy pd1 [   OFF |   on ] (power down 1)\n" },
        { DALL, "   -strategy pd2 [   OFF |   on ] (power down 2)\n" },
        { DALL, "   -strategy TDI_pullup = [   OFF |   on ] \n" },
        { DALL, "   -strategy TMS_pullup = [   OFF |   on ] \n" },
        { DALL, "   -strategy DEBUG = [   on |   OFF ]\n" },
        { DALL, "   -strategy output_fast [ON | off | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy pin_keep [ off | ON]\n" },
        { DALL, "   -strategy ues [value ] (2 ASCII characters)\n" },
        { DALL, "   -strategy security [ OFF | on ]\n" },
        { DALL, "   -strategy tPD = [ 15 | 7 | 10 | 20 | 25 ]\n" },
        { DALL, "   -strategy fast_inlatch [ OFF | on | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy GCLK_ITD = [ AUTO | on | off | GCLK1 | GCLK2 | GCLK3 ]\n" },
    };

    main_print_help(lines, sizeof(lines) / sizeof(lines[0]));
    return main_usage_common_ext();
}

/* the "-hbe" text of the extended mode: the -strategy options of BE devices; returns 0. */
static int main_usage_be_ext(void)
{
    static const HelpLine lines[] = {
        { DALL, "   -strategy c [command file name]\n" },
        { DALL, "   -strategy ifmt (input file format) [TT | edif | eqn]\n" },
        { DALL, "   -strategy lib (library file name for edif input)\n" },
        { DALL, "   -strategy open_collector = [   OFF |   on  | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy JTAG = [   off |   ON ] \n" },
        { DALL, "   -strategy pd1 [   OFF |   on ] (power down 1)\n" },
        { DALL, "   -strategy pd2 [   OFF |   on ] (power down 2)\n" },
        { DALL, "   -strategy TDI_pullup = [   OFF |   on ] \n" },
        { DALL, "   -strategy TMS_pullup = [   OFF |   on ] \n" },
        { DALL, "   -strategy DEBUG = [   on |   OFF ]\n" },
        { DALL, "   -strategy output_fast [on | OFF | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy pin_keep [ off | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy ues [value ] (2 ASCII characters)\n" },
        { DALL, "   -strategy security [ OFF | on ]\n" },
        { D1504 | D1508, "   -strategy no_tff [ OFF | on ] \n" },
        { DALL, "   -strategy tPD = [ 5 | 7 ]\n" },
        { D1504 | D1508, "   -strategy voltage_level_A [ 1.5 | 1.8 | 2.5 | 3.3]\n" },
        { D1504 | D1508, "   -strategy voltage_level_B [ 1.5 | 1.8 | 2.5 | 3.3]\n" },
        { D1504 | D1508, "   -strategy SSTL_input [OFF | = pin_name1 pin_name2...]\n" },
        { D1502, "   -strategy voltage_level_A [ 1.8 | 2.5 | 3.3]\n" },
        { D1502, "   -strategy voltage_level_B [ 1.8 | 2.5 | 3.3]\n" },
        { DALL, "   -strategy fast_inlatch [ OFF | on | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy schmitt_trigger [ OFF | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy pull_up [ OFF | = pin_name1 pin_name2...]\n" },
        { DALL, "   -strategy unused_To_PinKeeper [ off | ON ] \n" },
        { DALL, "   -strategy pull_up_unused [ OFF | on]\n" },
        { DALL, "   -strategy unused_To_Ground [ OFF | on]\n" },
        { DALL, "   -strategy pull_down [ OFF | = pin_name1 pin_name2...]\n" },
    };

    main_print_help(lines, sizeof(lines) / sizeof(lines[0]));
    return main_usage_common_ext();
}

/* the short usage text; returns 0. */
static int main_usage(void)
{
    if (FIT_EXT)
        return main_usage_ext();
    fprintf(g_msg, " Usage: fit%s [-i] input_file[.tt2] {options}\n", g_family);
    fprintf(g_msg, " Options:\n");
    fprintf(g_msg, "   -help\n");
    fprintf(g_msg, "   -o output_file_name (for *.tt3 and *.jed)\n");
    if (util_str_icmp(g_family, "1508") == 0)
        fprintf(g_msg, "   -device device_name (P1508C68/P1508C84/P1508T100/P1508Q100/P1508Q160)\n");
    else if (util_str_icmp(g_family, "1502") == 0)
        fprintf(g_msg, "   -device (or -dev) device_name (P1502C44/P1502T44)\n");
    else
        fprintf(g_msg, "   -device device_name (P1504C44/P1504T44/P1504C68/P1504C84/P1504Q100/P1504T100)\n");
    fprintf(g_msg, "   -module module_name\n");
    fprintf(g_msg, "   -preassign TRY|keep|ignore (pin preassignment options)\n");
    fprintf(g_msg, "   -silent (no message on screen)\n");
    fprintf(g_msg, "   -h2 (advanced help option)\n");
    return 0;
}

/* the "-h2" usage text of the -strategy options; returns 0. */
static int main_usage_advanced(void)
{
    static const char *const lines[] = {
        "   -strategy c [command file name]\n",
        "   -strategy ifmt (input file format) [TT2 | edif | eqn]\n",
        "   -strategy lib (library file name for edif input)\n",
        "   -strategy MC_power = [   OFF |   on | = pin_name1 pin_name2...] \n",
        "   -strategy open_collector = [   OFF |   on  | = pin_name1 pin_name2...]\n",
        "   -strategy JTAG = [   OFF |   on ] \n",
        "   -strategy power_reset = [   OFF |   on ] \n",
        "   -strategy pd1 [   OFF |   on | = pin_name ] (power down 1)\n",
        "   -strategy pd2 [   OFF |   on | = pin_name ] (power down 2)\n",
        "   -strategy TDI_pullup = [   OFF |   on ] \n",
        "   -strategy TMS_pullup = [   OFF |   on ] \n",
        "   -strategy DEBUG = [   on |   OFF ]\n",
        "   -strategy output_fast [on | OFF | = pin_name1 pin_name2...]\n",
        "   -strategy pin_keep [ off | ON | = pin_name1 pin_name2...]\n",
        "   -strategy security [ OFF | on ]\n",
        "   -strategy tPD = [ 15 | 7 | 10 | 12 | 25 ]\n",
        "   -strategy fast_inlatch [ OFF | on | = pin_name1 pin_name2...]\n",
        "   -strategy GCK_ITD = [ AUTO | on | off | GCK0 | GCK1 | GCK2 ]\n",
        "   -strategy Latch_Synthesis [ON | off ]\n",
        "   -strategy Optimize [ON | off]\n",
        "   -strategy Cascade_Logic [ON | off |= pin_name1 ..pin_nameN]\n",
        "   -strategy Foldback_Logic [ON | off |= node_name1 ..node_nameN]\n",
        "   -strategy Soft_Buffer [on | OFF |= node_name1 ..node_nameN]\n",
        "   -strategy XOR_Synthesis [on | OFF |= pin_name1 ..pin_nameN]\n",
        "   -strategy Push_Gate [on | OFF]\n",
        "   -strategy Verilog_sim [sdf | Verilog | OFF]\n",
        "   -strategy Vhdl_sim [sdf | vhdl | OFF]\n",
        "   -strategy Out_Edif [on | OFF]\n",
        "   -strategy Global_Fold [node_name1 ..node_nameN]\n",
        "   -strategy Global_OE [node_name1 ..node_nameN]\n",
        "   -strategy OE_node [node_Number1..node_NumberN]\n",
        "   -strategy logic_doubling [on | OFF]\n",
        "   -strategy twoclock [clockname]\n",
        "   -strategy pinfile [file] \n"
    };

    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++)
        fprintf(g_msg, "%s", lines[i]);
    return 0;
}

/* argv already contains literal characters. Quote and escape a value
 * for the command parser without interpreting any quotes from argv. */
static void main_append_value(char **cmd, const char *value)
{
    int quote = value[0] == '\0' || strpbrk(value, " \t\r\n\"") != NULL;

    if (!quote) {
        util_str_append(cmd, value);
        return;
    }
    util_str_append(cmd, "\"");
    for (; *value != '\0'; value++) {
        char character[2] = { *value, '\0' };

        if (*value == '"' || *value == '\\')
            util_str_append(cmd, "\\");
        util_str_append(cmd, character);
    }
    util_str_append(cmd, "\"");
}

/* A strategy value is missing when there is no word, the word is empty
 * or it is the next option. */
static int main_strategy_value_missing(const char *value)
{
    return value == NULL || value[0] == '\0' || value[0] == '-';
}

/* The error for an incomplete "-strategy": names the option, returns 0
 * (the usage exit status). */
static int main_strategy_error(const char *name)
{
    fflush(stdout);
    if (name == NULL || name[0] == '\0')
        fprintf(stderr, "fit150x: -strategy needs a name and a value\n");
    else
        fprintf(stderr, "fit150x: -strategy %s needs a value\n", name);
    return 0;
}

/* " -NAME V1,V2,..." from the value list of "NAME = V1 V2 ...": first is
 * V1, k the index of the word after it.  The list ends before the next
 * option; a comma is not doubled after a value that ends with one.  *pi
 * becomes the index of the last word taken. */
static void main_append_strategy_list(char **argv, int argc, int *pi, char **cmd,
                                      const char *name, const char *first, int k)
{
    char *value = util_strdup(first);

    util_str_append(cmd, " -");
    util_str_append(cmd, name);
    util_str_append(cmd, " ");
    *pi = k - 1;
    while (k < argc && argv[k] != NULL && argv[k][0] != '-') {
        if (value[0] == '\0' || value[strlen(value) - 1] != ',')
            util_str_append(&value, ",");
        util_str_append(&value, argv[k]);
        *pi = k++;
    }
    main_append_value(cmd, value);
    free(value);
}

/* "-str NAME VALUE", "-str NAME=VALUE", "-str NAME = V1 V2 ...", "-str
 * NAME =V1 V2 ..." or "-str NAME= V1 V2 ..." -> " -NAME VALUE" (several
 * values joined by commas) appended to the command string.  NAME is the
 * text before the first '=', VALUE the text after the last one, whatever
 * their lengths.  *pi is the index of NAME on entry and of the last
 * argument consumed on return.  Returns 0 after an error message when the
 * name or the value is missing. */
static int main_append_strategy(char **argv, int argc, int *pi, char **cmd)
{
    const char *arg = *pi < argc ? argv[*pi] : NULL;
    const char *next, *eq, *value;
    char *name;
    int ok = 1;

    if (arg == NULL)
        return main_strategy_error(NULL);
    next = *pi + 1 < argc ? argv[*pi + 1] : NULL;
    name = util_strdup(arg);
    eq = strchr(arg, '=');
    if (eq != NULL)
        name[eq - arg] = '\0';
    if (name[0] == '\0') {
        ok = main_strategy_error(NULL);
    } else if (eq != NULL && strrchr(arg, '=')[1] != '\0') {
        /* NAME=VALUE */
        value = strrchr(arg, '=') + 1;
        if (main_strategy_value_missing(value)) {
            ok = main_strategy_error(name);
        } else {
            util_str_append(cmd, " -");
            util_str_append(cmd, name);
            util_str_append(cmd, " ");
            main_append_value(cmd, value);
        }
    } else if (eq != NULL) {
        /* NAME= V1 V2 ... */
        if (main_strategy_value_missing(next))
            ok = main_strategy_error(name);
        else
            main_append_strategy_list(argv, argc, pi, cmd, name, next, *pi + 2);
    } else if (next != NULL && next[0] == '=') {
        /* NAME = V1 V2 ... or NAME =V1 V2 ... */
        int k = *pi + 2;

        value = next + 1;
        if (value[0] == '\0') {
            value = k < argc ? argv[k] : NULL;
            k++;
        }
        if (main_strategy_value_missing(value))
            ok = main_strategy_error(name);
        else
            main_append_strategy_list(argv, argc, pi, cmd, name, value, k);
    } else if (main_strategy_value_missing(next)) {
        ok = main_strategy_error(name);
    } else {
        /* NAME VALUE */
        util_str_append(cmd, " -");
        util_str_append(cmd, name);
        util_str_append(cmd, " ");
        main_append_value(cmd, next);
        (*pi)++;
    }
    free(name);
    return ok;
}

/* argv -> "fit<family> word -name value ...".  Returns 0 after
 * printing the usage (no arguments, -help, -h2, a lone option, a third
 * positional word) or an error message (a strategy without name or
 * value). */
static int main_build_command(int argc, char **argv, char **cmd)
{
    if (argc < 2)
        return main_usage();
    *cmd = util_strdup("fit");
    util_str_append(cmd, g_family);
    if (argc == 2) {
        if (util_str_icmp(argv[1], "-help") == 0)
            return main_usage();
        if (FIT_EXT) {
            if (util_str_icmp(argv[1], "-h2") == 0)
                return main_usage_all_ext();
            if (util_str_icmp(argv[1], "-has") == 0)
                return main_usage_as_ext();
            if (util_str_icmp(argv[1], "-hbe") == 0)
                return main_usage_be_ext();
        } else if (util_str_icmp(argv[1], "-h2") == 0) {
            return main_usage_advanced();
        }
        if (argv[1][0] == '-')
            return main_usage();
    }
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-') {
            if (util_str_icmp(argv[i], "-strategy") == 0 || util_str_icmp(argv[i], "-str") == 0) {
                i++;
                if (main_append_strategy(argv, argc, &i, cmd) == 0)
                    return 0;
            } else {
                /* Extended -i and -lib join all words up to the next
                 * option before quoting the complete value. */
                int many = FIT_EXT && (util_str_icmp(argv[i], "-i") == 0 || util_str_icmp(argv[i], "-lib") == 0);

                util_str_append(cmd, " ");
                util_str_append(cmd, argv[i]);
                if (i < argc - 1 && argv[i + 1][0] != '-') {
                    char *value = util_strdup(argv[++i]);

                    util_str_append(cmd, " ");
                    while (many && i + 1 < argc && argv[i + 1][0] != '-') {
                        i++;
                        util_str_append(&value, " ");
                        util_str_append(&value, argv[i]);
                    }
                    main_append_value(cmd, value);
                    free(value);
                }
            }
        } else {
            if (i > 2)
                return main_usage();
            util_str_append(cmd, " ");
            main_append_value(cmd, argv[i]);
        }
    }
    return 1;
}

/* command string (without the program name) -> parameter list;
 * the first two parameters, when they are plain words, are named "i" and
 * "o". */
static int main_command_to_params(char *cmd, FitList **params)
{
    FitParam *p;

    if (param_parse_command(cmd, params) == 0) {
        if (*params != NULL)
            list_destroy(params);
        return 0;
    }
    if (*params == NULL || (*params)->count < 1)    /* cannot happen: main requires an argument */
        return 1;
    p = (*params)->items[0];
    if (util_str_icmp(p->name, g_empty_str) == 0)
        strcpy(p->name, "i");
    if ((*params)->count > 1) {
        p = (*params)->items[1];
        if (util_str_icmp(p->name, g_empty_str) == 0)
            strcpy(p->name, "o");
    }
    return 1;
}

/* command string -> parameter list (the first word, the program name,
 * is dropped); reports a usage error and returns 0 when the string cannot
 * be parsed. */
static int main_parse_command(const char *command, FitList **params)
{
    char *copy = util_strdup(command);
    char *rest = copy;
    char *program = util_first_word(&rest);
    int ok;

    if (main_command_to_params(rest, params) == 0) {
        util_report_error(FIT_ERR_USAGE, program);
        free(program);
        ok = 0;
    } else {
        if (program != NULL)
            free(program);
        ok = 1;
    }
    free(copy);
    return ok;
}

/* index of `option` in argv, 0 if absent */
static int main_find_c_option(int argc, char **argv, const char *option)
{
    for (int i = 1; i < argc; i++) {
        if (util_str_choice(argv[i], 1, option) != 0)
            return i;
    }
    return 0;
}

/* a new string with what follows the last '.' of the file name,
 * NULL if the name has no '.'. */
static char *main_extension_of(const char *path)
{
    const char *sep = util_strrchr(path, '\\');
    char *ext;
    size_t n = 0, len;
    int seen = 0;

    if (sep != NULL)
        path = sep + 1;
    if (strstr(path, ".") == NULL)
        return NULL;
    len = strlen(path);
    ext = util_calloc(1, len + 4);
    for (size_t u = 0; u <= len; u++) {
        if (path[u] == '.') {
            seen = 1;
            n = 0;
        } else if (seen) {
            ext[n++] = path[u];
        }
    }
    return ext;
}

/* the path without ".ext"; the path itself if the file name has
 * no '.' */
static char *main_strip_extension(char *path)
{
    char *ext = main_extension_of(path);
    char *out;
    size_t keep;

    if (ext == NULL)
        return path;
    keep = strlen(path) - strlen(ext) - 1;
    out = util_calloc(1, keep + 1);
    memcpy(out, path, keep);
    out[keep] = '\0';
    free(ext);
    return out;
}

/* a register (or latch, tri-state, wire) of the netlist that has
 * a name of its own (inst_name): the node feeding it is renamed to that name if
 * no variable has the name yet. */
static void main_rename_register_nodes(FitEntity *e)
{
    for (int i = 0; i < (e->net->items == NULL ? 0 : e->net->items->count); i++) {
        FitNetItem *item = e->net->items->items[i];
        FitInstance *inst;
        FitVariable *v;
        FitAlias *alias;
        char **field;
        int pos;

        if (item->kind != FIT_GATE_DFF && item->kind != FIT_GATE_TFF && item->kind != FIT_GATE_TH &&
            item->kind != FIT_GATE_LATCH && item->kind != FIT_GATE_WIRE)
            continue;
        inst = item->cell;
        if (inst->inst_name == NULL)
            continue;
        if (inst->pin != NULL)
            field = &inst->pin;
        else if (inst->d2 != NULL)
            field = &inst->d2;
        else
            field = &inst->d;
        if (*field == NULL)         /* no such field */
            continue;
        v = entity_find_var(e, *field);
        if (v == NULL)              /* no such variable */
            continue;
        if (entity_var_is_node(e, v) == 0)
            continue;
        if (entity_var_id_by_name(e, inst->inst_name) != 0)
            continue;
        flatten_free_ref((void **)field);
        *field = util_strdup(inst->inst_name);
        pos = list_find(e->net->aliases, v->name, alias_name_eq);
        if (pos != 0) {             /* no alias of that name */
            alias = e->net->aliases->items[pos - 1];
            flatten_free_ref((void **)&alias->name);
            alias->name = util_strdup(inst->inst_name);
        }
        snprintf(v->name, sizeof(v->name), "%s", inst->inst_name);
    }
}

/* -i is required; crit, ifmt, tt and debug are validated and get
 * their defaults AREA, tt, OFF, OFF */
static int main_check_params(FitList *params)
{
    char *v = param_get(params, "i");

    if (v == NULL) {
        fprintf(g_msg, "%s\n", "-i parameter required ...");
        return 0;
    }
    flatten_free_ref((void **)&v);

    v = param_get(params, "crit");
    if (v == NULL) {
        list_add(params, param_new("crit", "AREA"));
    } else if (util_str_choice(v, 4, "AREA", "SPEED", "SPEED_AREA", "AREA_SPEED") == 0) {
        util_report_error(FIT_ERR_PARAM_VALUE, "allowed values for -crit are AREA/SPEED/SPEED_AREA/AREA_SPEED ");
        return 0;
    }
    flatten_free_ref((void **)&v);

    v = param_get(params, "ifmt");
    if (v == NULL) {
        list_add(params, param_new("ifmt", "tt"));
    } else if (util_str_choice(v, 3, "EQN", "TT", "EDIF") == 0) {
        util_report_error(FIT_ERR_PARAM_VALUE, "allowed values for -ifmt are EQN/TT/EDIF ");
        return 0;
    }
    flatten_free_ref((void **)&v);

    v = param_get(params, "tt");
    if (v == NULL) {
        list_add(params, param_new("tt", "OFF"));
    } else if (util_str_choice(v, 2, "ON", "OFF") == 0) {
        util_report_error(FIT_ERR_PARAM_VALUE, "allowed values for -tt are ON/OFF ");
        return 0;
    }
    flatten_free_ref((void **)&v);

    v = param_get(params, "debug");
    if (v == NULL) {
        list_add(params, param_new("debug", "OFF"));
    } else if (util_str_choice(v, 2, "ON", "OFF") == 0) {
        util_report_error(FIT_ERR_PARAM_VALUE, "allowed values for -debug are ON/OFF ");
        return 0;
    }
    flatten_free_ref((void **)&v);
    return 1;
}

/* 1 when the netlist holds a gate of unknown kind. */
static int main_has_unknown_gate(FitEntity *e)
{
    FitList *items = e->net->items;

    for (int i = 0; i < (items == NULL ? 0 : items->count); i++) {
        if (((FitNetItem *)items->items[i])->kind == FIT_GATE_UNKNOWN)
            return 1;
    }
    return 0;
}

/* the file name part of a path */
static char *main_input_name(char *path)
{
    const char *sep = util_strrchr(path, '\\');

    if (sep == NULL)
        return path;
    return path + (sep - path) + 1;
}

static int str_ieq_cb(void *a, void *b)
{
    return util_str_ieq(a, b);
}

/* the signals named by foldback_Logic, global_fold and
 * soft_buffer must survive entity_simplified_copy: their ids go on
 * g_keep_ids.  A named local that nothing uses, but whose "<name>_PIN"
 * twin is used, swaps names with the twin. */
static int main_mark_kept_signals(void)
{
    FitEntity *e;
    void *object;
    FitList *names;
    int type, slot;

    if (entity_table_get("Fct", FIT_ENT_ENTITY, &type, &object, &slot) == 0) {
        fprintf(g_msg, "Not possible to read an entity: ENTITY_IS_FCT.\n");
        g_exit_code = FIT_EXIT_NO_ENTITY;
        return 0;
    }
    e = object;
    names = list_union(g_opt.foldback_list, g_opt.global_fold, str_ieq_cb);
    names = list_union(names, g_opt.soft_buffer, str_ieq_cb);   /* the first union is not released */
    if (names != NULL && names->count != 0)
        g_keep_ids = list_create();
    for (int i = 0; i < (names == NULL ? 0 : names->count); i++) {
        char *name = names->items[i];
        FitVariable *v = entity_find_var(e, name);
        FitVariable *w;
        char *pin_name;

        if (v == NULL)
            continue;
        if (tt2_count_id_uses(e, v->id) != 0) {
            list_add(g_keep_ids, FIT_INT2PTR(v->id));
            continue;
        }
        pin_name = util_strdup(name);
        util_str_append(&pin_name, "_PIN");
        w = entity_find_var(e, pin_name);
        if (w != NULL && tt2_count_id_uses(e, w->id) != 0 && entity_is_local(e, v->id) != 0) {
            list_add(g_keep_ids, FIT_INT2PTR(w->id));
            if (latch_find_alias(w->name, e->net) == 0) {
                snprintf(w->name, sizeof(w->name), "%s", v->name);
                snprintf(v->name, sizeof(v->name), "%s", pin_name);
            }
        }
        free(pin_name);
    }
    return 1;
}

/* "a,b,c" -> new list of new strings in *out */
static void main_split_list(FitList **out, const char *text)
{
    char word[0x100];
    size_t n = 0, len = strlen(text);

    *out = list_create();
    for (size_t u = 0; u <= len; u++) {
        char c = text[u];

        if (c == ',' || c == '\0') {
            word[n] = '\0';
            list_add(*out, util_strdup(word));
            n = 0;
        } else if (n < sizeof(word) - 1) {      /* longer words are cut */
            word[n++] = c;
        }
    }
}

static void set_package(const char *name)
{
    g_dev_package = util_strdup(name);
}

/* device name ("P1508C84") -> package name ("PLCC84") in
 * g_dev_package; a name that is not a package of this device gives a
 * warning and the default (PQFP100 on the 1508, PLCC44 on the others). */
static void main_device_package(void)
{
    static const struct {
        const char *suffix, *package;
    } map[] = {
        { "T44", "TQFP44" }, { "C44", "PLCC44" }, { "C68", "PLCC68" }, { "C84", "PLCC84" },
        { "Q100", "PQFP100" }, { "T100", "TQFP100" }, { "Q160", "PQFP160" }
    };

    fusecraft_strupr(g_dev_package);
    if (strstr(g_dev_package, "CBGA132") || strstr(g_dev_package, "B132") ||
        strstr(g_dev_package, "C132")) {
        fprintf(g_msg, "CBGA132 requires ATF1508BE in extended mode\n");
        util_abort_job(FIT_EXIT_USAGE);
    }
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (strstr(g_dev_package, map[i].suffix) != NULL) {
            set_package(map[i].package);
            break;
        }
    }
    if (util_str_choice(g_dev_package, 5, "PLCC68", "PLCC84", "PQFP100", "TQFP100", "PQFP160") == 0 &&
        util_str_icmp(g_family, "1508") == 0) {
        set_package("PQFP100");
        fprintf(g_msg, "Wrong device name, Defaulting to P1508Q100\n");
        return;
    }
    if (util_str_choice(g_dev_package, 2, "PLCC44", "TQFP44") != 0 || util_str_icmp(g_family, "1502") != 0) {
        if (util_str_choice(g_dev_package, 6, "PLCC68", "PLCC84", "PQFP100", "TQFP100", "PLCC44", "TQFP44") != 0)
            return;
        if (util_str_icmp(g_family, "1504") != 0)
            return;
    }
    set_package("PLCC44");
    fprintf(g_msg, "Wrong device name, Defaulting to PLCC44\n");
}

/* Extended mode: device name or package name -> package name in g_dev_package; a
 * name that is not a package of the device and technology gives a warning
 * and the default. */
static void main_device_package_ext(void)
{
    static const struct {
        const char *code, *package;
    } map[] = {
        { "T44", "TQFP44" }, { "C44", "PLCC44" }, { "C68", "PLCC68" }, { "C84", "PLCC84" },
        { "Q100", "PQFP100" }, { "T100", "TQFP100" }, { "Q160", "PQFP160" },
        { "B132", "CBGA132" }, { "C132", "CBGA132" }
    };
    const char *def = NULL, *msg = NULL;
    int is1508 = util_str_icmp(g_family, "1508") == 0;
    int is1502 = util_str_icmp(g_family, "1502") == 0;
    int is1504 = util_str_icmp(g_family, "1504") == 0;

    fusecraft_strupr(g_dev_package);
    fusecraft_strupr(g_tech_name);
    if (strstr(g_tech_name, "BE") != NULL)
        g_opt.be = 1;
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (strstr(g_dev_package, map[i].code) != NULL || strstr(g_dev_package, map[i].package) != NULL) {
            set_package(map[i].package);
            break;
        }
    }
    if (util_str_ieq(g_dev_package, "CBGA132") && (!is1508 || !g_opt.be)) {
        fprintf(g_msg, "CBGA132 requires ATF1508BE\n");
        util_abort_job(FIT_EXIT_USAGE);
    }
    if (util_str_choice(g_dev_package, 5, "PLCC68", "PLCC84", "PQFP100", "TQFP100", "PQFP160") == 0 && is1508 &&
        g_opt.be == 0) {
        def = "PQFP100";
        msg = "Wrong device name, Defaulting to P1508Q100\n";
    } else if (util_str_choice(g_dev_package, 2, "TQFP100", "CBGA132") == 0 && is1508 && g_opt.be != 0) {
        def = "TQFP100";
        msg = "Wrong device name, Defaulting to TQFP100\n";
    } else if (util_str_choice(g_dev_package, 2, "PLCC44", "TQFP44") == 0 && is1502 && g_opt.be == 0) {
        def = "PLCC44";
        msg = "Wrong device name, Defaulting to PLCC44\n";
    } else if (util_str_choice(g_dev_package, 1, "TQFP44") == 0 && is1502 && g_opt.be != 0) {
        def = "TQFP44";
        msg = "Wrong device name, Defaulting to TQFP44\n";
    } else if (util_str_choice(g_dev_package, 6, "PLCC68", "PLCC84", "PQFP100", "TQFP100", "PLCC44", "TQFP44") == 0 &&
               is1504 && g_opt.be == 0) {
        def = "PLCC44";
        msg = "Wrong device name, Defaulting to PLCC44\n";
    } else if (util_str_choice(g_dev_package, 2, "TQFP100", "TQFP44") == 0 && is1504 && g_opt.be != 0) {
        def = "TQFP44";
        msg = "Wrong device name, Defaulting to TQFP44\n";
    }
    if (def != NULL) {
        set_package(def);
        fprintf(g_msg, "%s", msg);
    }
}

/* Extended mode: the name the technology is taken from (-device, -dev, else "AS"),
 * -tech, the package */
static void main_tech_options(FitList *params)
{
    char *v = param_get(params, "device");

    if (v == NULL)
        v = param_get(params, "dev");
    if (v != NULL)
        g_tech_name = v;
    else if (g_tech_name == NULL)
        g_tech_name = util_strdup("AS");
    v = param_get(params, "tech");
    if (v != NULL) {
        fusecraft_strupr(v);
        if (strstr(v, "BE") != NULL)
            g_opt.be = 1;
        if (strstr(v, "ASV") != NULL)
            g_opt.asv = 1;
    }
    v = param_get(params, "device");
    if (v == NULL)
        v = param_get(params, "dev");
    if (v == NULL && g_dev_package == NULL) {
        if (g_opt.be == 0)
            v = util_strdup(util_str_icmp(g_family, "1508") == 0 ? "PQFP100" : "PLCC44");
        else
            v = util_strdup(util_str_icmp(g_family, "1508") == 0 ? "TQFP100" : "TQFP44");
    }
    if (v != NULL)
        g_dev_package = v;
    main_device_package_ext();
    g_opt.device_package = g_dev_package;
}

/* the fitting options of the command line.  They are applied
 * after the design has been read, on top of what its PROPERTY lines set. */
static void main_fit_options(FitList *params)
{
    char *v;

    v = param_get(params, "Global_OE");
    if (v != NULL && util_str_icmp(v, "OFF") != 0 && util_str_icmp(v, "ON") != 0) {
        main_split_list(&g_opt.global_oe, v);
        free(v);
        v = param_get(params, "OE_node");
        if (v != NULL) {
            /* the n-th number of OE_node is the pin of "<n-th name>_OE" */
            char number[0x100];
            size_t n = 0, len = strlen(v);
            int k = 0;

            for (size_t u = 0; u <= len; u++) {
                char c = v[u];

                if (c == ',' || c == '\0') {
                    struct { char *name; int pin; int is_pin; } *item;
                    char name[0x100];
                    int pin;

                    number[n] = '\0';
                    n = 0;
                    char *end;
                    pin = dev_parse_pin(params, number, &end);
                    while (isspace((unsigned char)*end)) end++;
                    if (!pin || *end) {
                        fprintf(g_msg, "Invalid OE pin location: %s\n", number);
                        util_abort_job(FIT_EXIT_USAGE);
                    }
                    k++;
                    if ((g_opt.global_oe == NULL ? 0 : g_opt.global_oe->count) < k)
                        break;
                    snprintf(name, sizeof(name), "%s_OE", (char *)g_opt.global_oe->items[k - 1]);
                    item = util_calloc(1, sizeof(*item));
                    item->pin = pin;
                    item->name = util_strdup(name);
                    list_add(g_preassign, item);
                } else if (n < sizeof(number) - 1) {    /* longer numbers are cut */
                    number[n++] = c;
                }
            }
        }
    }
    flatten_free_ref((void **)&v);

    v = param_get(params, "cascade_logic");
    if (v != NULL && util_str_icmp(v, "OFF") != 0) {
        g_opt.cascade_logic = 1;
        if (util_str_icmp(v, "ON") != 0)
            main_split_list(&g_opt.cascade_list, v);
    }
    flatten_free_ref((void **)&v);

    v = param_get(params, "foldback_Logic");
    if (v != NULL && util_str_icmp(v, "OFF") == 0) {
        /* given explicitly: no foldback terms at all (the extended mode's
         * default prints as OFF too, but does not switch them off) */
        g_opt.foldback = 0;
        g_opt.foldback_off = 1;
    } else if (FIT_EXT) {
        /* the extended mode starts with foldback logic off */
        if (v != NULL) {
            g_opt.foldback = 1;
            if (util_str_icmp(v, "ON") != 0)
                main_split_list(&g_opt.foldback_list, v);
        }
    } else if (v != NULL) {
        /* an explicit ON or list overrides an OFF property of the design */
        g_opt.foldback = 1;
        g_opt.foldback_off = 0;
        if (util_str_icmp(v, "ON") != 0)
            main_split_list(&g_opt.foldback_list, v);
    }
    flatten_free_ref((void **)&v);

    v = param_get(params, "global_fold");
    if (v != NULL && util_str_icmp(v, "OFF") != 0 && util_str_icmp(v, "ON") != 0)
        main_split_list(&g_opt.global_fold, v);
    flatten_free_ref((void **)&v);

    v = param_get(params, "xor_synthesis");
    if (v != NULL && util_str_icmp(v, "OFF") != 0) {
        if (util_str_icmp(v, "ON") == 0)
            g_opt.xor_synthesis = 1;
        else
            main_split_list(&g_opt.xor_list, v);
    }
    flatten_free_ref((void **)&v);

    v = param_get(params, "soft_buffer");
    if (v != NULL && util_str_icmp(v, "OFF") != 0 && util_str_icmp(v, "ON") != 0)
        main_split_list(&g_opt.soft_buffer, v);
    free(v);

    v = param_get(params, "fast_inlatch");
    if (v != NULL && util_str_icmp(v, "OFF") != 0) {
        g_opt.fast_inlatch = 1;
        if (util_str_icmp(v, "ON") == 0)
            g_opt.fast_inlatch_list = NULL;
        else
            main_split_list(&g_opt.fast_inlatch_list, v);
    }
    free(v);

    v = param_get(params, "push_gate");
    if (v != NULL && util_str_icmp(v, "OFF") == 0)
        g_opt.push_gate = 0;
    free(v);

    v = param_get(params, "preassign");
    if (v == NULL)
        v = param_get(params, "pre");
    if (v != NULL) {
        if (util_str_icmp(v, "keep") == 0)
            g_opt.preassign = FIT_PREASSIGN_KEEP;
        else
            g_opt.preassign = util_str_icmp(v, "try") != 0 ? FIT_PREASSIGN_IGNORE : FIT_PREASSIGN_TRY;
        flatten_free_ref((void **)&v);
    }

    v = param_get(params, "optimize");
    if (v != NULL && util_str_icmp(v, "off") == 0)
        g_opt.optimize = 0;
    free(v);

    v = param_get(params, "Latch_Synthesis");
    if (v != NULL && util_str_icmp(v, "ON") == 0)
        g_opt.latch_synthesis = 1;
    free(v);

    if (FIT_EXT) {
        main_tech_options(params);
        return;
    }
    v = param_get(params, "device");
    if (v == NULL)
        v = param_get(params, "dev");
    if (v == NULL) {
        if (g_dev_package == NULL) {
            g_dev_package = util_strdup(util_str_icmp(g_family, "1508") == 0 ? "PQFP100" : "PLCC44");
            main_device_package();
        } else {
            main_device_package();
        }
    } else {
        g_dev_package = v;
        main_device_package();
    }
    g_opt.device_package = g_dev_package;
}

/* "OFF" | "ON" | "a,b,c": the extended mode's flag-and-list options; returns 1 and
 * sets *list (NULL for ON) unless the value is absent or OFF */
static int main_flag_list(FitList *params, const char *name, FitList **list)
{
    char *v = param_get(params, name);
    int on = v != NULL && util_str_icmp(v, "OFF") != 0;

    if (on) {
        if (util_str_icmp(v, "ON") == 0)
            *list = NULL;
        else
            main_split_list(list, v);
    }
    free(v);
    return on;
}

/* Extended mode: an option that only BE devices know; warns otherwise, or when
 * one of the conflicting options is set already */
static void main_be_only(FitList *params, const char *name, int *flag, int other1, int other2, const char *conflict)
{
    char *v = param_get(params, name);

    if (v != NULL && util_str_icmp(v, "OFF") != 0) {
        if (g_opt.be == 0)
            fprintf(g_msg, "Warning : %s parameter only valid for BE devices\n", name);
        else if (other1 != 0 || other2 != 0)
            fprintf(g_msg, "Warning : %s parameter cannot be set while %s is also set\n", name, conflict);
        else
            *flag = 1;
    }
    free(v);
}

/* Bank supply levels are timing and electrical constraints, not fuses. */
/* -str Verilog_sim: sdf (or any other value) the Verilog netlist and the
 * SDF file, Verilog the netlist alone, OFF neither.  -str timing_netlist
 * ON / OFF (PROPERTY ATMEL timing_netlist) is the same as sdf / OFF;
 * Verilog_sim wins when both are given. */
static void main_verilog_sim(FitList *params)
{
    char *v = param_get(params, "Verilog_Sim");

    if (v != NULL) {
        if (util_str_icmp(v, "OFF") == 0)
            g_opt.verilog_sim = 0;
        else
            g_opt.verilog_sim = util_str_icmp(v, "Verilog") == 0 ? 1 : 2;
    } else {
        v = param_get(params, "timing_netlist");
        if (v != NULL)
            g_opt.verilog_sim = util_str_icmp(v, "OFF") != 0 ? 2 : 0;
    }
    free(v);
}

static void main_voltage_level(FitList *params, const char *name, int *level)
{
    char *v = param_get(params, name);

    if (v != NULL) {
        if (util_str_icmp(v, "3.3") == 0)
            *level = 3;
        else if (util_str_icmp(v, "2.5") == 0)
            *level = 2;
        else if (util_str_icmp(v, "1.8") == 0)
            *level = 1;
        else if (util_str_icmp(v, "1.5") == 0 && g_dev_desc->id != FIT_DEV_1502)
            *level = 0;
        else {
            fprintf(g_msg, "Invalid %s: %s V for ATF%sBE\n", name, v, g_family);
            *level = -1;
        }
    }
    free(v);
}

/* Extended mode: the pin keeper wins over pull up and pull down, pull down over
 * pull up */
static void main_check_pin_pulls(void)
{
    if (g_opt.pin_keep != 0 && g_opt.pin_keep_list == NULL) {
        for (int i = 0; i < (g_opt.pull_down_list == NULL ? 0 : g_opt.pull_down_list->count); i++) {
            fprintf(g_msg, "Warning: Pin name: %s cannot be pulled down and to pin keeper at the same time.\n",
                    (char *)g_opt.pull_down_list->items[i]);
            fprintf(g_msg, "Only pin keeper is enabled.\n");
        }
        g_opt.pull_down_list = list_create();
        for (int i = 0; i < (g_opt.pull_up_list == NULL ? 0 : g_opt.pull_up_list->count); i++) {
            fprintf(g_msg, "Warning: Pin name: %s cannot be pulled up and to pin keeper at the same time.\n",
                    (char *)g_opt.pull_up_list->items[i]);
            fprintf(g_msg, "Only pin keeper is enabled.\n");
        }
        g_opt.pull_up_list = list_create();
    }
    for (int i = 0; i < (g_opt.pin_keep_list == NULL ? 0 : g_opt.pin_keep_list->count); i++) {
        char *name = g_opt.pin_keep_list->items[i];
        int pos = list_find(g_opt.pull_down_list, name, str_ieq_cb);

        if (pos != 0) {
            fprintf(g_msg, "Warning: Pin name: %s cannot be pulled down and set to pin keeper at the same time.\n", name);
            fprintf(g_msg, "Only pin keeper is enabled.\n");
            list_del_shift(g_opt.pull_down_list, pos);
        }
        pos = list_find(g_opt.pull_up_list, name, str_ieq_cb);
        if (pos != 0) {
            fprintf(g_msg, "Warning: Pin name: %s cannot be pulled up and set to pin keeper at the same time.\n", name);
            fprintf(g_msg, "Only pin keeper is enabled.\n");
            list_del_shift(g_opt.pull_up_list, pos);
        }
    }
    for (int i = 0; i < (g_opt.pull_down_list == NULL ? 0 : g_opt.pull_down_list->count); i++) {
        char *name = g_opt.pull_down_list->items[i];
        int pos = list_find(g_opt.pull_up_list, name, str_ieq_cb);

        if (pos != 0) {
            fprintf(g_msg, "Warning: Pin name: %s cannot be pulled down and up at the same time.\n", name);
            fprintf(g_msg, "Only pull down is enabled.\n");
            list_del_shift(g_opt.pull_up_list, pos);
        }
    }
}

/* the device options of the command line, the extended mode */
static void main_device_options_ext(FitList *params)
{
    char *v;

    v = param_get(params, "security");
    if (v != NULL && util_str_icmp(v, "ON") == 0)
        g_opt.security = 1;
    free(v);
    if (main_flag_list(params, "pin_keep", &g_opt.pin_keep_list))
        g_opt.pin_keep = 1;
    v = param_get(params, "jtag");
    if (v != NULL && util_str_icmp(v, "OFF") == 0)
        g_opt.jtag = 0;
    free(v);
    v = param_get(params, "power_reset");
    if (v != NULL && util_str_icmp(v, "ON") == 0)
        g_opt.power_reset = 1;
    free(v);
    v = param_get(params, "pd1");
    if (v != NULL && util_str_icmp(v, "ON") == 0)
        g_opt.pd1 = 1;
    free(v);
    v = param_get(params, "pd2");
    if (v != NULL && util_str_icmp(v, "ON") == 0)
        g_opt.pd2 = 1;
    free(v);
    v = param_get(params, "TDI_pullup");
    if (v != NULL && util_str_icmp(v, "ON") == 0)
        g_opt.tdi_pullup = 1;
    free(v);
    v = param_get(params, "TMS_pullup");
    if (v != NULL && util_str_icmp(v, "ON") == 0)
        g_opt.tms_pullup = 1;
    free(v);
    v = param_get(params, "POR");
    if (v != NULL && util_str_icmp(v, "one") == 0)
        g_opt.por = 1;
    free(v);

    /* GCLKn of the extended mode are GCK0..GCK2; BE devices have no input transition
     * detection */
    v = g_opt.be == 0 ? param_get(params, "GCLK_ITD") : NULL;
    if (v != NULL) {
        if (util_str_icmp(v, "OFF") == 0) {
            g_opt.gck_itd[0] = g_opt.gck_itd[1] = g_opt.gck_itd[2] = 0;
        } else if (util_str_icmp(v, "GCLK1") == 0) {
            g_opt.gck_itd[2] = 0;
            g_opt.gck_itd[1] = 0;
        } else if (util_str_icmp(v, "GCLK2") == 0) {
            g_opt.gck_itd[2] = 0;
            g_opt.gck_itd[0] = 0;
        } else if (util_str_icmp(v, "GCLK3") == 0) {
            g_opt.gck_itd[0] = 0;
            g_opt.gck_itd[1] = 0;
        }
    }
    free(v);

    /* output_fast is on by default */
    v = param_get(params, "output_fast");
    if (v != NULL && util_str_icmp(v, "OFF") == 0)
        g_opt.output_fast = 0;
    else if (v == NULL || util_str_icmp(v, "ON") == 0)
        g_opt.output_fast_list = NULL;
    else
        main_split_list(&g_opt.output_fast_list, v);
    free(v);
    if (main_flag_list(params, "mc_power", &g_opt.mc_power_list))
        g_opt.mc_power = 1;
    if (main_flag_list(params, "open_collector", &g_opt.open_collector_list))
        g_opt.open_collector = 1;
    if (main_flag_list(params, "schmitt_trigger", &g_opt.schmitt_list))
        g_opt.schmitt_trigger = 1;
    v = param_get(params, "pull_up");
    if (v != NULL && util_str_icmp(v, "OFF") != 0)
        main_split_list(&g_opt.pull_up_list, v);
    free(v);
    v = param_get(params, "pull_down");
    if (v != NULL && util_str_icmp(v, "OFF") != 0)
        main_split_list(&g_opt.pull_down_list, v);
    free(v);
    v = param_get(params, "no_tff");
    if (v != NULL && util_str_icmp(v, "OFF") != 0) {
        if (g_opt.be == 0)
            fprintf(g_msg, "Warning : no_tff parameter only valid for BE devices\n");
        else
            g_opt.tff_ok = 0;
    }
    free(v);
    main_be_only(params, "pull_up_unused", &g_opt.pull_up_unused, g_opt.unused_to_ground, g_opt.unused_to_pinkeeper,
                 "unused_To_Ground/unused_To_PinKeeper");
    main_be_only(params, "unused_To_Ground", &g_opt.unused_to_ground, g_opt.pull_up_unused, g_opt.unused_to_pinkeeper,
                 "pull_up_unused/unused_To_PinKeeper");
    main_be_only(params, "unused_To_PinKeeper", &g_opt.unused_to_pinkeeper, g_opt.pull_up_unused,
                 g_opt.unused_to_ground, "pull_up_unused/unused_To_Ground");

    g_opt.ues = param_get(params, "ues");

    /* tPD -> speed grade code: AS 7 (25 ns), 6 (20), 5 (15), 4 (10), 3
     * (7); ASV 9 (20), 8 (other); BE 1 (7), 0 (5) */
    v = param_get(params, "tPD");
    if (v != NULL) {
        g_opt.tpd_text = v;
        g_opt.tpd = atoi(v);
        g_opt.tpd_ns = abs(g_opt.tpd);
        if (g_opt.asv != 0) {
            g_opt.tpd = (g_opt.tpd == 20) + 8;
        } else if (g_opt.be != 0) {
            if (g_opt.tpd == 7) {
                g_opt.tpd = 1;
            } else {
                if (g_opt.tpd != 5) {
                    fprintf(g_msg, "Warning : BE devices only support tpd -5 or -7\n");
                    fprintf(g_msg, "Warning : tpd value set to: -5\n");
                    fprintf(g_fit_report, "Warning : BE devices only support tpd -5 or -7, tpd value set to: -5 \n");
                }
                g_opt.tpd = 0;
            }
        } else {
            if (g_opt.tpd == 25)
                g_opt.tpd = 7;
            else if (g_opt.tpd == 20)
                g_opt.tpd = 6;
            else if (g_opt.tpd == 15)
                g_opt.tpd = 5;
            else
                g_opt.tpd = (g_opt.tpd == 10) + 3;
        }
    }
    if (g_opt.be != 0) {
        main_voltage_level(params, "voltage_level_A", &g_opt.voltage_a);
        main_voltage_level(params, "voltage_level_B", &g_opt.voltage_b);
    }
    if (main_flag_list(params, "SSTL_input", &g_opt.sstl_list))
        g_opt.sstl_input = 1;
    if (g_opt.be && (g_opt.por || g_opt.power_reset))
        fprintf(g_msg, "Info: POR and power_reset do not change BE configuration fuses.\n");
    main_check_pin_pulls();

    v = param_get(params, "Vhdl_sim");
    if (v == NULL)
        v = param_get(params, "Out_sim");
    if (v != NULL)
        g_opt.vhdl_sim = 2 - (util_str_icmp(v, "VHDL") != 0);
    free(v);
    main_verilog_sim(params);
    v = param_get(params, "timing_report");
    if (v != NULL)
        g_opt.timing_report = util_str_icmp(v, "OFF") != 0;
    free(v);
    /* 3.3 (or 3V3) for a 3.3 V I/O supply, 5.0 for 5 V */
    v = param_get(params, "timing_vccio");
    if (v != NULL)
        g_opt.timing_vccio = atof(v) < 4 ? 2 : 1;
    free(v);
    v = param_get(params, "out_edif");
    if (v != NULL && util_str_icmp(v, "on") == 0)
        g_opt.out_edif = 1;
    free(v);

    g_jedec_file = param_get(params, "jedec_file");
    g_vector_file = param_get(params, "vector_file");
    g_verilog_file = param_get(params, "verilog_file");
    g_time_file = param_get(params, "time_file");
}

/* the device options of the command line */
static void main_device_options(FitList *params)
{
    char *v;

    if (FIT_EXT) {
        main_device_options_ext(params);
        return;
    }
    v = param_get(params, "security");
    if (v != NULL && util_str_icmp(v, "ON") == 0)
        g_opt.security = 1;
    free(v);
    v = param_get(params, "pin_keep");
    if (v != NULL && util_str_icmp(v, "OFF") == 0)
        g_opt.pin_keep = 0;
    free(v);
    v = param_get(params, "jtag");
    if (v != NULL && util_str_icmp(v, "OFF") == 0)
        g_opt.jtag = 0;
    free(v);
    v = param_get(params, "power_reset");
    if (v != NULL && util_str_icmp(v, "ON") == 0)
        g_opt.power_reset = 1;
    free(v);
    v = param_get(params, "pd1");
    if (v != NULL && util_str_icmp(v, "ON") == 0)
        g_opt.pd1 = 1;
    free(v);
    v = param_get(params, "pd2");
    if (v != NULL && util_str_icmp(v, "ON") == 0)
        g_opt.pd2 = 1;
    free(v);
    v = param_get(params, "TDI_pullup");
    if (v != NULL && util_str_icmp(v, "ON") == 0)
        g_opt.tdi_pullup = 1;
    free(v);
    v = param_get(params, "TMS_pullup");
    if (v != NULL && util_str_icmp(v, "ON") == 0)
        g_opt.tms_pullup = 1;
    free(v);

    v = param_get(params, "GCK_ITD");
    if (v != NULL) {
        if (util_str_icmp(v, "OFF") == 0) {
            g_opt.gck_itd[2] = 0;
            g_opt.gck_itd[1] = 0;
            g_opt.gck_itd[0] = 0;
        } else if (util_str_icmp(v, "GCK0") == 0) {
            g_opt.gck_itd[2] = 0;
            g_opt.gck_itd[1] = 0;
        } else if (util_str_icmp(v, "GCK1") == 0) {
            g_opt.gck_itd[2] = 0;
            g_opt.gck_itd[0] = 0;
        } else if (util_str_icmp(v, "GCK2") == 0) {
            g_opt.gck_itd[0] = 0;
            g_opt.gck_itd[1] = 0;
        }
    }
    free(v);

    v = param_get(params, "output_fast");
    if (v != NULL && util_str_icmp(v, "OFF") != 0) {
        g_opt.output_fast = 1;
        if (util_str_icmp(v, "ON") == 0)
            g_opt.output_fast_list = NULL;
        else
            main_split_list(&g_opt.output_fast_list, v);
    }
    free(v);
    v = param_get(params, "mc_power");
    if (v != NULL && util_str_icmp(v, "OFF") != 0) {
        g_opt.mc_power = 1;
        if (util_str_icmp(v, "ON") == 0)
            g_opt.mc_power_list = NULL;
        else
            main_split_list(&g_opt.mc_power_list, v);
    }
    free(v);
    v = param_get(params, "open_collector");
    if (v != NULL && util_str_icmp(v, "OFF") != 0) {
        g_opt.open_collector = 1;
        if (util_str_icmp(v, "ON") == 0)
            g_opt.open_collector_list = NULL;
        else
            main_split_list(&g_opt.open_collector_list, v);
    }
    free(v);

    g_opt.ues = param_get(params, "ues");

    v = param_get(params, "tPD");
    if (v != NULL) {
        int tpd = atoi(v);

        g_opt.tpd_ns = abs(tpd);
        if (tpd == 0x19)
            g_opt.tpd = 4;
        else if (tpd == 0x14)
            g_opt.tpd = 3;
        else if (tpd == 0xf)
            g_opt.tpd = 2;
        else
            g_opt.tpd = tpd == 10;
    }
    free(v);

    v = param_get(params, "Vhdl_sim");
    if (v == NULL)
        v = param_get(params, "Out_sim");
    if (v != NULL)
        g_opt.vhdl_sim = 2 - (util_str_icmp(v, "VHDL") != 0);
    free(v);
    main_verilog_sim(params);
    v = param_get(params, "timing_report");
    if (v != NULL)
        g_opt.timing_report = util_str_icmp(v, "OFF") != 0;
    free(v);
    /* 3.3 (or 3V3) for a 3.3 V I/O supply, 5.0 for 5 V */
    v = param_get(params, "timing_vccio");
    if (v != NULL)
        g_opt.timing_vccio = atof(v) < 4 ? 2 : 1;
    free(v);
    v = param_get(params, "out_edif");
    if (v != NULL && util_str_icmp(v, "on") == 0)
        g_opt.out_edif = 1;
    free(v);

    g_jedec_file = param_get(params, "jedec_file");
    g_vector_file = param_get(params, "vector_file");
    g_verilog_file = param_get(params, "verilog_file");
    g_time_file = param_get(params, "time_file");
}

/* -logic_doubling, -twoclock */
static void main_logic_options(FitList *params)
{
    char *v;

    v = param_get(params, "logic_doubling");
    if (v != NULL && util_str_icmp(v, "ON") == 0)
        g_opt.logic_doubling = 1;
    flatten_free_ref((void **)&v);
    g_opt.twoclock = list_create();
    v = param_get(params, "twoclock");
    if (v != NULL)
        list_add(g_opt.twoclock, v);
}

/* a message that ends the job; the extended mode writes it to the report as well */
static void main_job_error(const char *text)
{
    fputs(text, g_msg);
    if (FIT_EXT && g_fit_report != NULL)
        fputs(text, g_fit_report);
}

/* the whole run.  Returns nonzero when the design fits. */
static int main_fit_job(FitList *params)
{
    FitList *sub;
    FitEntity *ent;
    void *object;
    char *v, *base;
    int type, slot;

    g_dev_package = NULL;
    g_tech_name = NULL;
    v = param_get(params, "cupl");
    if (v != NULL)
        g_opt.cupl = 1;
    free(v);
    v = param_get(params, "ifmt");
    if (util_str_icmp(v, "edif") == 0)
        g_opt.ifmt_edif = 1;
    free(v);
    g_opt.cascade_list = NULL;
    g_opt.xor_list = NULL;
    g_opt.soft_buffer = NULL;
    g_opt.foldback_list = NULL;
    g_opt.global_fold = NULL;
    g_opt.global_oe = NULL;
    g_opt.fast_inlatch_list = NULL;
    g_opt.open_collector_list = NULL;
    g_opt.mc_power_list = NULL;
    g_opt.output_fast_list = NULL;
    g_opt.pin_keep_list = NULL;
    g_opt.pull_down_list = NULL;
    g_opt.pull_up_list = NULL;
    g_opt.schmitt_list = NULL;
    if (main_check_params(params) == 0) {
        g_exit_code = FIT_EXIT_USAGE;
        return 0;
    }

    /* output base name: -o, else the input name; both without extension */
    v = param_get(params, "o");
    if (v == NULL)
        v = param_get(params, "i");
    base = main_strip_extension(v);
    g_opt.out_base = util_strdup(base);
    report_open(base);
    v = param_get(params, "i");
    g_in_name = main_input_name(v);
    g_in_base = main_strip_extension(g_in_name);
    free(param_get(params, "crit"));    /* fetched and dropped */

    v = param_get(params, "DEBUG");
    if (util_str_icmp(v, "ON") == 0) {
        g_opt.debug = 1;
        fprintf(g_msg, "Mode debug ... \n");
    }
    flatten_free_ref((void **)&v);
    /* the extended mode reads the PROPERTY lines of the design into the parameters,
     * so these two are taken after the design */
    if (!FIT_EXT)
        main_logic_options(params);
    g_preassign = list_create();

    /* read the design; it is registered as entity "Fct" */
    sub = list_create_sized(7);
    param_copy_into(params, sub, "i");
    param_copy_into(params, sub, "ifmt");
    param_copy_into(params, sub, "lib");
    param_copy_into(params, sub, "c");
    param_copy_into(params, sub, "ff");
    param_copy_into(params, sub, "ffsense");
    list_add(sub, param_new("d", "Fct"));
    if (input_read(sub, params) == 0) {
        main_job_error("Reading input file failed ...\n");
        if (g_exit_code == 0)
            g_exit_code = FIT_EXIT_INPUT_FAILED;
        return 0;
    }
    list_free_all(&sub, util_free_ptr);
    if (FIT_EXT)
        main_logic_options(params);

    v = param_get(params, "pinfile");
    if (v != NULL) {
        g_opt.pinfile = 1;
        if (g_opt.pin_filename == NULL)
            not_supported("-pinfile");
    }
    free(v);

    /* options, then the gate library and the mapping onto it */
    sub = list_create_sized(4);
    list_add(sub, param_new("tech", "atmel.std"));
    list_add(sub, param_new("s", "Fct"));
    list_add(sub, param_new("tsbuf", "ON"));
    main_fit_options(params);
    main_device_options(params);
    if (main_mark_kept_signals() == 0)
        return 0;
    v = tmp_log_name();
    msg_redirect_to(v);
    flatten_free_ref((void **)&v);
    if (lib_load_library(sub) == 0) {
        msg_restore();
        main_job_error("Checking Extra wiring failed ...\n");
        return 0;
    }
    msg_restore();
    list_free_all(&sub, util_free_ptr);

    if (entity_table_get("Fct", FIT_ENT_ENTITY, &type, &object, &slot) == 0) {
        main_job_error("Not possible to read an entity: ENTITY_IS_FCT.\n");
        g_exit_code = FIT_EXIT_NO_ENTITY;
        return 0;
    }
    ent = object;
    main_rename_register_nodes(ent);
    if (main_has_unknown_gate(ent) != 0) {
        main_job_error("UNKNOWN_GATE not supported.\n");
        return 0;
    }
    latch_fixup_entity(ent);
    return fit_driver(ent, base, g_opt.preassign, g_opt.latch_synthesis) != 0;
}

/* Environment of the runs started by main_retry_fewer_terms: how many
 * registers take the polarity with fewer product terms, and whether the run
 * is a probe (no messages, no output files). */
#define MAIN_FEWER_TERMS_ENV "FUSECRAFT_FIT150X_FEWER_TERMS"
#define MAIN_PROBE_ENV       "FUSECRAFT_FIT150X_PROBE"

static void main_set_env(const char *name, const char *value)
{
#ifdef _WIN32
    _putenv_s(name, value != NULL ? value : "");
#else
    if (value != NULL)
        setenv(name, value, 1);
    else
        unsetenv(name);
#endif
}

/* exit codes of a design that does not fit: the macrocells, the partition,
 * the placement, the routing or the fuse map failed */
static int main_is_no_fit(int code)
{
    return code == FIT_EXIT_NO_FIT || code == 0x192 || (code >= 0x1f5 && code <= 0x1fa);
}

/* this program on the same command line, with k registers in the polarity
 * with fewer product terms; a probe only finds out whether the design fits.
 * Returns the exit status of the run (RUNFIT_* when it did not end normally). */
static int main_run_with_fewer_terms(const char *exe, int k, int probe)
{
    const char *progs[2] = { exe, NULL };
    char count[16];

    snprintf(count, sizeof(count), "%d", k);
    main_set_env(MAIN_FEWER_TERMS_ENV, count);
    main_set_env(MAIN_PROBE_ENV, probe != 0 ? "1" : NULL);
    fflush(NULL);
    return runfit_spawn(progs, g_main_argv, NULL);
}

/* A shared foldback can tie outputs assigned to different blocks
 * together. Try expanding these functions before changing any register
 * polarity. As with the polarity search, keep the original failure report
 * unless a probe of the complete fit succeeds. */
static int main_retry_without_foldbacks(FitList *params)
{
    char exe[PATH_MAX];
    const char *progs[2] = { exe, NULL };
    char **args, *option;
    size_t n = 0;
    int r;

    if (g_exit_code != FIT_EXIT_GROUPING || !g_opt.ifmt_edif
        || g_opt.preassign != FIT_PREASSIGN_KEEP || !g_preassign || !g_preassign->count
        || g_opt.foldback_off || (g_opt.global_fold && g_opt.global_fold->count)
        || g_fit_probe || g_fit_fewer_terms || !g_main_argv)
        return -1;
    option = param_get(params, "foldback_logic");
    if (option) {
        free(option);
        return -1;
    }
    if (!fusecraft_get_exe_path(exe, sizeof(exe)))
        return -1;
    while (g_main_argv[n])
        n++;
    args = util_calloc(n + 3, sizeof(*args));
    memcpy(args, g_main_argv, n * sizeof(*args));
    args[n] = "-foldback_logic";
    args[n + 1] = "OFF";
    main_set_env(MAIN_PROBE_ENV, "1");
    fflush(NULL);
    r = runfit_spawn(progs, args, NULL);
    main_set_env(MAIN_PROBE_ENV, NULL);
    if (r == 0) {
        fprintf(g_msg, " Retrying with fixed pins and foldback logic disabled ... \n");
        fflush(NULL);
        r = runfit_spawn(progs, args, NULL);
        if (r < 0) r = FIT_EXIT_NO_FIT;
    } else {
        r = -1;
    }
    free(args);
    return r;
}

/* The design does not fit with every register in the polarity of its
 * power-up level.  When some registers have a complement with fewer product
 * terms (g_fit_fewer_terms_candidates, fit_prep_register_polarities), the run
 * is repeated in processes of its own with the first k of them in that
 * polarity: probes find the smallest k that fits, then the run with that k
 * writes the results and warns about each register that powers up at 1.
 * Returns the exit status of that run, or -1 when the design does not fit
 * that way either; the messages and the report of this run then stand. */
static int main_retry_fewer_terms(void)
{
    char exe[PATH_MAX];
    int n = g_fit_fewer_terms_candidates;
    int lo = 0, hi = n;
    int r;

    if (n == 0 || g_fit_fewer_terms != 0 || g_fit_probe != 0 || g_main_argv == NULL
        || fusecraft_get_exe_path(exe, sizeof(exe)) == 0)
        return -1;
    fprintf(g_msg, " Trying the polarity with fewer product terms for up to %d register%s"
            " ... \n", n, n == 1 ? "" : "s");
    if (main_run_with_fewer_terms(exe, n, 1) != 0) {
        fprintf(g_msg, " Design does not fit with that polarity either \n");
        return -1;
    }
    while (hi - lo > 1) {
        int mid = lo + (hi - lo) / 2;

        if (main_run_with_fewer_terms(exe, mid, 1) == 0)
            hi = mid;
        else
            lo = mid;
    }
    r = main_run_with_fewer_terms(exe, hi, 0);
    return r < 0 ? FIT_EXIT_NO_FIT : r;
}

/* The design does not fit where the XOR form uses the macrocells' XOR
 * gates (g_tt2_gate_xors): the run is repeated in a process of its own
 * without them ($FUSECRAFT_FIT150X_XOR_GATE=off), which writes the results
 * and its messages, and tries the polarity with fewer product terms itself.
 * Also run on an internal error (g_fit_error_retry).  Returns its exit
 * status, or -1 when there were no XOR gates. */
static int main_retry_without_xor_gate(void)
{
    char exe[PATH_MAX];
    const char *progs[2] = { exe, NULL };
    const char *gate = fusecraft_getenv("FUSECRAFT_FIT150X_XOR_GATE");
    int r;

    if (g_tt2_gate_xors == NULL || g_tt2_gate_xors->count == 0 || g_fit_fewer_terms != 0
        || g_fit_probe != 0 || g_main_argv == NULL
        || (gate != NULL && util_str_icmp(gate, "off") == 0)
        || fusecraft_get_exe_path(exe, sizeof(exe)) == 0)
        return -1;
    fprintf(g_msg, " Trying the XOR form without the XOR gates of the macrocells ... \n");
    main_set_env("FUSECRAFT_FIT150X_XOR_GATE", "off");
    fflush(NULL);
    r = runfit_spawn(progs, g_main_argv, NULL);
    return r < 0 ? FIT_EXIT_NO_FIT : r;
}

/* run the job once.  Fatal errors and signals longjmp back to
 * the setjmp here; the second return ends the function at once. */
static void main_run_job(const char *command)
{
    static FitList *params;     /* static: its value must survive the longjmp */
    char *silent;
    int r;

    /* a longjmp comes back with g_job_entered already counted */
    if (setjmp(g_job_jmp) != 0 || g_job_entered != 0) {
        g_job_entered++;
        return;
    }
    g_job_entered++;
    params = NULL;
    util_job_init();
    g_fit_error_retry = main_retry_without_xor_gate;
    r = main_parse_command(command, &params);
    if (r == 0)
        g_exit_code = FIT_EXIT_USAGE;
    util_timer_update();
    silent = param_get(params, "silent");
    if (silent != NULL) {
        char *log = tmp_log_name();

        free(silent);
        msg_redirect_to(log);
        flatten_free_ref((void **)&log);
    }
    if (main_fit_job(params) == 0) {
        if (g_exit_code == 0)
            g_exit_code = FIT_EXIT_NO_FIT;
        if (main_is_no_fit(g_exit_code)) {
            r = main_retry_without_xor_gate();
            if (r < 0)
                r = main_retry_without_foldbacks(params);
            if (r < 0)
                r = main_retry_fewer_terms();
            if (r >= 0) {
                /* that run has written the results and its messages */
                g_exit_code = r;
                silent = param_get(params, "silent");
                if (silent != NULL) {
                    free(silent);
                    msg_restore();
                }
                list_free_all(&params, util_free_ptr);
                return;
            }
        }
    } else {
        g_exit_code = 0;
    }
    util_timer_update();
    util_timer_print(g_msg);
    fprintf(g_msg, " \n");
    silent = param_get(params, "silent");
    if (silent != NULL) {
        free(silent);
        msg_restore();
        if (g_exit_code == FIT_EXIT_NO_FIT) {
            fprintf(g_msg, "DESIGN FAIL TO FIT\n");
        } else {
            fprintf(g_msg, "DESIGN FITS\n");
            fprintf(g_msg, " Output files: %s.tt3, %s.fit, %s.jed\n", g_opt.out_base, g_opt.out_base, g_opt.out_base);
        }
    }
    list_free_all(&params, util_free_ptr);
}

/* the mode to run in: $FUSECRAFT_FIT150X_MODE, "extended" for the extended
 * mode; unset, empty or anything else gives the legacy mode */
static void main_select_mode(void)
{
    const char *v = fusecraft_getenv("FUSECRAFT_FIT150X_MODE");

    g_fit_mode = v != NULL && strcmp(v, "extended") == 0 ? FIT_MODE_EXTENDED : FIT_MODE_LEGACY;
}

/* everything a run starts from */
static void main_reset_state(void)
{
    static const FitOptions initial = {
        .preassign = FIT_PREASSIGN_TRY,
        .optimize = 1,
        .foldback = 1,
        .push_gate = 1,
        .jtag = 1,
        .gck_itd = { 1, 1, 1 },
        .pin_keep = 1
    };
    /* Extended mode: foldback logic and the pin keeper off, fast outputs on */
    static const FitOptions initial_ext = {
        .preassign = FIT_PREASSIGN_TRY,
        .optimize = 1,
        .push_gate = 1,
        .jtag = 1,
        .gck_itd = { 1, 1, 1 },
        .output_fast = 1,
        .voltage_a = 1,
        .voltage_b = 1,
        .tff_ok = 1
    };

    base_util_reset();
    base_list_reset();
    base_lex_reset();
    base_entity_reset();
    lib_reset();
    min_reset();
    fit_drv_reset();
    g_opt = FIT_EXT ? initial_ext : initial;
    g_family = NULL;
    g_version = NULL;
    g_command = NULL;
    g_fitterdir = NULL;
    g_preassign = NULL;
    g_keep_ids = NULL;
    g_depth_visited = NULL;
    g_in_base = NULL;
    g_in_name = NULL;
    g_tech_name = NULL;
    g_jedec_file = NULL;
    g_vector_file = NULL;
    g_verilog_file = NULL;
    g_time_file = NULL;
    g_signal_count = 0;
    g_job_entered = 0;
    g_log_in = NULL;
    g_log_out = NULL;
}

/* a run started by main_retry_fewer_terms; a probe writes no messages */
static void main_read_fewer_terms_env(void)
{
    const char *v = getenv(MAIN_FEWER_TERMS_ENV);

    g_fit_fewer_terms = v != NULL ? atoi(v) : 0;
    v = getenv(MAIN_PROBE_ENV);
    g_fit_probe = v != NULL && strcmp(v, "1") == 0;
    if (g_fit_probe != 0) {
        if (freopen(FIT_NULL_DEVICE, "w", stdout) == NULL
            || freopen(FIT_NULL_DEVICE, "w", stderr) == NULL)
            exit(FIT_EXIT_NO_FIT);
    }
}

/* the device this run is for: from the program name, else from -dev */
static void main_select_device(int argc, char **argv)
{
    if (argc > 0 && argv[0] != NULL && dev_select_by_name(argv[0]) != 0)
        return;
    for (int i = 1; i + 1 < argc; i++) {
        if ((util_str_icmp(argv[i], "-dev") == 0 || util_str_icmp(argv[i], "-device") == 0) &&
            dev_select_by_name(argv[i + 1]) != 0)
            return;
    }
    dev_select(FIT_DEV_1508);
}

/* the fitter's main: selects the device, prints the banner, builds the
 * command string from argv and runs the job.  Returns the exit code. */
int fit150x_main(int argc, char **argv)
{
    char *command = NULL;

    main_select_mode();
    main_reset_state();
    main_read_fewer_terms_env();
    g_main_argv = argv;
    main_select_device(argc, argv);
    if (cli_has_option(argc, argv, "--version") || cli_has_option(argc, argv, "-V")) {
        char tool[16];
        snprintf(tool, sizeof(tool), "fit%s", dev_family_string());
        cli_print_version(tool);
        return 0;
    }
    g_open_files = list_create();
    g_msg = stdout;
    main_init(g_log_in, g_log_out);
    (void)main_parse_debug_level(argc, argv);
    fit_prep_nop();     /* called with the debug level, which it ignores */
    main_print_banner();
    main_install_signals(1);
    if (argc >= 3 && main_find_c_option(argc, argv, "-c") != 0)
        not_supported("-c file");
    if (main_build_command(argc, argv, &command) == 0)
        return FIT_EXIT_USAGE;
    g_command = util_strdup(command);
    main_run_job(command);
    tmp_cleanup();
    if (g_log_in != NULL)
        util_fclose(g_log_in);
    if (g_log_out != NULL)
        util_fclose(g_log_out);
    util_final_cleanup();
    fflush(stdout);
    return g_exit_code;
}

int main(int argc, char **argv)
{
    fusecraft_init_file_mode();
    return fit150x_main(argc, argv);
}
