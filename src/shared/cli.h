/*
 * cli.h - options and output time shared by the command-line programs
 *
 * Every program answers --version (or -V) with one line on stdout and
 * exit status 0.  Output files carry their creation time; when the
 * environment variable SOURCE_DATE_EPOCH holds a number of seconds since
 * 1970, that time is used instead of the clock and is written in UTC, so
 * the same inputs give byte-identical files
 * (https://reproducible-builds.org/specs/source-date-epoch/).
 */
#ifndef FUSECRAFT_CLI_H
#define FUSECRAFT_CLI_H

#include <time.h>

/* Print the tool's FuseCraft version line on stdout. */
void cli_print_version(const char *tool);

/* 1 if an argument before "--" is --version or -V; the version line of
 * `tool` has then been printed and the program should exit with 0. */
int cli_version_option(int argc, char **argv, const char *tool);

/* 1 if an argument before "--" is exactly `option` (e.g. "--help"). */
int cli_has_option(int argc, char **argv, const char *option);

/* The time to record in output files: SOURCE_DATE_EPOCH if it is set and
 * valid, else the current time.  An invalid value is reported once on
 * stderr and ignored. */
time_t cli_output_time(void);

/* `t` in the format of ctime(), including the newline; in UTC when the
 * time comes from SOURCE_DATE_EPOCH, else in local time. */
const char *cli_output_ctime(time_t t);

#endif /* FUSECRAFT_CLI_H */
