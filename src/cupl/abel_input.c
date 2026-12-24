/* SPDX-License-Identifier: BSD-2-Clause
 * ABEL-HDL input: translate the module into CUPL equations (<base>.synth)
 * that the compiler phases read in place of a .pld source, and its test
 * vectors into simulation input (<base>.si).
 */
#include "platform.h"
#include "cupl_phases.h"
#include "abel_input.h"
#include "abel.h"
#include "locate.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int cupl_is_abel_source(const char *path)
{
    const char *dot = strrchr(path, '.');
    const char *slash = strrchr(path, '/');
    if (slash && dot && dot < slash) return 0;
    return dot && !strcasecmp(dot, ".abl");
}

static int absolute_path(const char *path, char *out, size_t size)
{
    char norm[PATH_MAX], cwd[PATH_MAX];
    if (!path || strlen(path) >= sizeof(norm)) return 0;
    fusecraft_normalize_slashes(path, norm, sizeof(norm));
    int absolute = norm[0] == '/' || (isalpha((unsigned char)norm[0]) && norm[1] == ':');
    if (absolute) return snprintf(out, size, "%s", norm) < (int)size;
    if (!getcwd(cwd, sizeof(cwd))) return 0;
    fusecraft_normalize_slashes(cwd, cwd, sizeof(cwd));
    return snprintf(out, size, "%s/%s", cwd, norm) < (int)size;
}

#define GENERATED_MARK "/* Generated from the ABEL-HDL module"

/* whether a file is missing (0), written by this front end (1) or
 * another file (2) */
static int generated_file(const char *path)
{
    char line[sizeof(GENERATED_MARK)];
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t n = fread(line, 1, sizeof(line) - 1, f);
    fclose(f);
    line[n] = '\0';
    return strcmp(line, GENERATED_MARK) ? 2 : 1;
}

int cupl_prepare_abel(const struct cupl_options *opt, char *input, size_t size, char *device,
                      size_t device_size)
{
    char stem[PATH_MAX], temp[PATH_MAX + 8], si_path[PATH_MAX + 8], si_temp[PATH_MAX + 8];
    input[0] = '\0';
    device[0] = '\0';
    if (!absolute_path(opt->source, stem, sizeof(stem))) {
        fprintf(stderr, "ABEL-HDL: the design path is too long.\n");
        return 1;
    }
    char *dot = strrchr(stem, '.');
    if (dot) *dot = '\0';
    const char *name = strrchr(stem, '/');
    name = name ? name + 1 : stem;
    if (!name[0] || strlen(name) >= 64) {
        fprintf(stderr, "ABEL-HDL: the design basename must contain 1 to 63 characters.\n");
        return 1;
    }
    if (snprintf(input, size, "%s.synth", stem) >= (int)size ||
        snprintf(temp, sizeof(temp), "%s.synth~", stem) >= (int)sizeof(temp) ||
        snprintf(si_path, sizeof(si_path), "%s.si", stem) >= (int)sizeof(si_path) ||
        snprintf(si_temp, sizeof(si_temp), "%s.si~", stem) >= (int)sizeof(si_temp)) {
        fprintf(stderr, "ABEL-HDL: the design path is too long.\n");
        input[0] = '\0';
        return 1;
    }

    abel_diag diag = {stderr, 0, 0};
    abel_design design;
    int failed = abel_parse(opt->source, NULL, &design, &diag);
    FILE *out = NULL, *si = NULL;
    if (!failed) {
        out = fopen(temp, "w");
        if (!out) {
            fprintf(stderr, "ABEL-HDL: cannot write %s.\n", temp);
            failed = 1;
        }
    }
    /* the test vectors go to <base>.si, unless that file was written by
     * hand; vectors written for an earlier version are removed */
    int si_kind = failed ? 0 : generated_file(si_path);
    if (!failed && design.nvecs) {
        if (si_kind == 2) {
            fprintf(stderr, "%s: warning: %s was not generated from ABEL-HDL; "
                            "the test vectors of the module are not written to it\n",
                    opt->source, si_path);
        } else if (!(si = fopen(si_temp, "w"))) {
            fprintf(stderr, "ABEL-HDL: cannot write %s.\n", si_temp);
            failed = 1;
        }
    } else if (!failed && si_kind == 1) {
        if (remove(si_path) != 0 && errno != ENOENT)
            fprintf(stderr, "%s: warning: cannot remove the old test vectors %s: %s\n", opt->source,
                    si_path, strerror(errno));
    }
    if (!failed) {
        failed = abel_emit(&design, opt->library, opt->device, name, out, si, &diag, device,
                           device_size);
        if (fclose(out)) failed = 1;
        if (si && fclose(si)) failed = 1;
        if (failed) {
            fusecraft_discard_temp(temp, stderr);
            if (si) fusecraft_discard_temp(si_temp, stderr);
        } else {
            if (fusecraft_replace_file(temp, input)) {
                fprintf(stderr, "ABEL-HDL: cannot write %s.\n", input);
                fusecraft_discard_temp(temp, stderr);
                failed = 1;
            }
            if (si && fusecraft_replace_file(si_temp, si_path)) {
                fprintf(stderr, "ABEL-HDL: cannot write %s.\n", si_path);
                fusecraft_discard_temp(si_temp, stderr);
                failed = 1;
            }
        }
    } else if (out) {
        fclose(out);
        fusecraft_discard_temp(temp, stderr);
    }
    abel_design_free(&design);
    if (failed) {
        fprintf(stderr, "ABEL-HDL: %d error%s.\n", diag.errors ? diag.errors : 1,
                diag.errors == 1 || !diag.errors ? "" : "s");
        input[0] = '\0';
        return 1;
    }
    return 0;
}
