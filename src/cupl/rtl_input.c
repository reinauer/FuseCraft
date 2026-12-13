/* SPDX-License-Identifier: BSD-2-Clause
 * Run RTL synthesis as a separate tool and import its normalized EDIF.
 * The compiler phases retain the original source basename; only their
 * initial equation input is replaced with the generated .synth file.
 */
#include "platform.h"
#include "cupl_phases.h"
#include "rtl_input.h"
#include "rtl_edif.h"
#include "locate.h"
#include "runfit.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

int cupl_is_rtl_source(const char *path)
{
    const char *dot = strrchr(path, '.');
    return dot && (!strcasecmp(dot, ".v") || !strcasecmp(dot, ".sv"));
}

static int absolute_path(const char *path, char *out, size_t size)
{
    char norm[PATH_MAX], cwd[PATH_MAX];
    if (!path || strlen(path) >= sizeof(norm)) return 0;
    lincupl_normalize_slashes(path, norm, sizeof(norm));
    int absolute = norm[0] == '/' ||
        (isalpha((unsigned char)norm[0]) && norm[1] == ':');
    if (absolute) return snprintf(out, size, "%s", norm) < (int)size;
    if (!getcwd(cwd, sizeof(cwd))) return 0;
    lincupl_normalize_slashes(cwd, cwd, sizeof(cwd));
    return snprintf(out, size, "%s/%s", cwd, norm) < (int)size;
}

static int output_path(const char *source, const char *suffix,
                       char *out, size_t size)
{
    if (!absolute_path(source, out, size)) return 0;
    char *slash = strrchr(out, '/'), *dot = strrchr(out, '.');
    if (dot && (!slash || dot > slash)) *dot = '\0';
    size_t length = strlen(out);
    if (length + strlen(suffix) >= size) return 0;
    memcpy(out + length, suffix, strlen(suffix) + 1);
    return 1;
}

#ifndef __EMSCRIPTEN__
/* Yosys scripts have their own quoting, independent of the host shell.
 * Spawn the executable directly and quote every source/option argument. */
static int quoted(FILE *file, const char *text)
{
    fputc('"', file);
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (*p < 32 || *p == 127) return 0;
        if (*p == '\\' || *p == '"') fputc('\\', file);
        fputc(*p, file);
    }
    fputc('"', file);
    return !ferror(file);
}

static FILE *temporary_file(char *path, size_t size)
{
#ifdef _WIN32
    char directory[MAX_PATH], name[MAX_PATH];
    DWORD length = GetTempPathA(sizeof(directory), directory);
    if (!length || length >= sizeof(directory) ||
        !GetTempFileNameA(directory, "lcr", 0, name)) return NULL;
    if (strlen(name) >= size) { DeleteFileA(name); return NULL; }
    lincupl_normalize_slashes(name, path, size);
    FILE *result = fopen(path, "wb");
    if (!result) unlink(path);
    return result;
#else
    const char *directory = getenv("TMPDIR");
    if (!directory || !directory[0]) directory = "/tmp";
    if (snprintf(path, size, "%s/lincupl-rtl-XXXXXX", directory) >= (int)size)
        return NULL;
    int fd = mkstemp(path);
    if (fd < 0) return NULL;
    FILE *result = fdopen(fd, "w");
    if (!result) { close(fd); unlink(path); }
    return result;
#endif
}

static int program_on_path(const char *name, char *out, size_t size)
{
    char executable[PATH_MAX];
    if (snprintf(executable, sizeof(executable), "%s", name) >= (int)sizeof(executable)) return 0;
#ifdef _WIN32
    size_t length = strlen(executable);
    if (length > 4 && !strcasecmp(executable + length - 4, ".exe")) executable[length - 4] = '\0';
#endif
    return runfit_find_in_path(executable, out, size);
}

static int find_yosys(const struct cupl_options *opt, char *out, size_t size)
{
    const char *specified = opt->rtl_yosys;
    if (!specified || !specified[0]) specified = getenv("LINCUPL_YOSYS");
    if (specified && specified[0]) {
        if (lincupl_is_reg_file(specified)) return absolute_path(specified, out, size);
        return program_on_path(specified, out, size);
    }
    char dir[PATH_MAX];
    if (lincupl_get_exe_dir(dir, sizeof(dir))) {
        const char *relative[] = {
            "/yosys" LINCUPL_EXE_SUFFIX,
            "/../share/lincupl/yosys/bin/yosys" LINCUPL_EXE_SUFFIX,
            "/../Resources/share/lincupl/yosys/bin/yosys" LINCUPL_EXE_SUFFIX,
            "/share/lincupl/yosys/bin/yosys" LINCUPL_EXE_SUFFIX
        };
        for (size_t i = 0; i < sizeof(relative) / sizeof(relative[0]); i++) {
            if (snprintf(out, size, "%s%s", dir, relative[i]) < (int)size &&
                lincupl_is_reg_file(out)) return 1;
        }
    }
    /* Build trees and explicit data directories use the same staged layout. */
    if (opt->library[0]) {
        lincupl_normalize_slashes(opt->library, dir, sizeof(dir));
        char *slash = strrchr(dir, '/');
        if (slash) {
            *slash = '\0';
            if (snprintf(out, size, "%s/yosys/bin/yosys%s", dir,
                         LINCUPL_EXE_SUFFIX) < (int)size && lincupl_is_reg_file(out))
                return 1;
        }
    }
    return runfit_find_in_path("yosys", out, size);
}

static int uses_system_verilog(const struct cupl_options *opt)
{
    const char *dot = strrchr(opt->source, '.');
    if (dot && !strcasecmp(dot, ".sv")) return 1;
    for (unsigned i = 0; i < opt->rtl_source_count; i++) {
        dot = strrchr(opt->rtl_sources[i], '.');
        if (dot && !strcasecmp(dot, ".sv")) return 1;
    }
    return 0;
}

static int find_iverilog(const struct cupl_options *opt, char *out, size_t size)
{
    const char *specified = getenv("LINCUPL_IVERILOG");
    if (specified && specified[0]) {
        if (lincupl_is_reg_file(specified)) return absolute_path(specified, out, size);
        return program_on_path(specified, out, size);
    }
    char dir[PATH_MAX];
    if (lincupl_get_exe_dir(dir, sizeof(dir))) {
        const char *relative[] = {
            "/iverilog" LINCUPL_EXE_SUFFIX,
            "/../share/lincupl/iverilog/bin/iverilog" LINCUPL_EXE_SUFFIX,
            "/../Resources/iverilog/bin/iverilog" LINCUPL_EXE_SUFFIX,
            "/iverilog/bin/iverilog" LINCUPL_EXE_SUFFIX
        };
        for (size_t i = 0; i < sizeof(relative) / sizeof(relative[0]); i++)
            if (snprintf(out, size, "%s%s", dir, relative[i]) < (int)size &&
                lincupl_is_reg_file(out)) return 1;
    }
    lincupl_normalize_slashes(opt->library, dir, sizeof(dir));
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
        if (snprintf(out, size, "%s/iverilog/bin/iverilog%s", dir,
                     LINCUPL_EXE_SUFFIX) < (int)size && lincupl_is_reg_file(out)) return 1;
    }
    return runfit_find_in_path("iverilog", out, size);
}

static int ivlpp_at_prefix(const char *iverilog, char *out, size_t size)
{
    char directory[PATH_MAX];
    lincupl_normalize_slashes(iverilog, directory, sizeof(directory));
    char *slash = strrchr(directory, '/');
    if (!slash) return 0;
    *slash = '\0';
    const char *relative[] = {
        "/../lib/ivl/ivlpp" LINCUPL_EXE_SUFFIX,
        "/../lib64/ivl/ivlpp" LINCUPL_EXE_SUFFIX,
        "/../Resources/iverilog/lib/ivl/ivlpp" LINCUPL_EXE_SUFFIX,
#ifdef LINCUPL_LIBRARY_ARCHITECTURE
        "/../lib/" LINCUPL_LIBRARY_ARCHITECTURE "/ivl/ivlpp" LINCUPL_EXE_SUFFIX,
#endif
    };
    for (size_t i = 0; i < sizeof(relative) / sizeof(relative[0]); i++)
        if (snprintf(out, size, "%s%s", directory, relative[i]) < (int)size &&
                lincupl_is_reg_file(out)) return 1;
    return 0;
}

static int find_ivlpp(const struct cupl_options *opt, char *out, size_t size)
{
    const char *specified = getenv("LINCUPL_IVLPP");
    if (specified && specified[0]) {
        if (lincupl_is_reg_file(specified)) return absolute_path(specified, out, size);
        return program_on_path(specified, out, size);
    }
    char program[PATH_MAX], directory[PATH_MAX];
    if (find_iverilog(opt, program, sizeof(program))) {
        /* The app bundle's executable is a symlink into MacOS. Its helper
         * files remain under the original Resources installation prefix. */
        if (ivlpp_at_prefix(program, out, size)) return 1;
#ifndef _WIN32
        char resolved[PATH_MAX];
        if (realpath(program, resolved) && ivlpp_at_prefix(resolved, out, size)) return 1;
#endif
    }
    specified = getenv("LINCUPL_IVERILOG");
    if (specified && specified[0]) return 0;
    if (lincupl_get_exe_dir(directory, sizeof(directory))) {
        const char *relative[] = {
            "/../share/lincupl/iverilog/lib/ivl/ivlpp" LINCUPL_EXE_SUFFIX,
            "/../Resources/iverilog/lib/ivl/ivlpp" LINCUPL_EXE_SUFFIX,
            "/iverilog/lib/ivl/ivlpp" LINCUPL_EXE_SUFFIX
        };
        for (size_t i = 0; i < sizeof(relative) / sizeof(relative[0]); i++)
            if (snprintf(out, size, "%s%s", directory, relative[i]) < (int)size &&
                    lincupl_is_reg_file(out)) return 1;
    }
    lincupl_normalize_slashes(opt->library, directory, sizeof(directory));
    char *slash = strrchr(directory, '/');
    if (slash) {
        *slash = '\0';
        if (snprintf(out, size, "%s/iverilog/lib/ivl/ivlpp%s", directory,
                     LINCUPL_EXE_SUFFIX) < (int)size && lincupl_is_reg_file(out)) return 1;
    }
    return runfit_find_in_path("ivlpp", out, size);
}

/* Call Icarus's preprocessor directly: the iverilog -E driver suppresses
 * source-line markers, so syntax errors would refer to our temporary file.
 * Its flag/source files also preserve spaces and shell punctuation without
 * passing include paths or definitions through Yosys's command parser. */
static int preprocess_rtl(const struct cupl_options *opt, const char *output)
{
    char program[PATH_MAX], flags_path[PATH_MAX] = "", sources_path[PATH_MAX] = "";
    if (!find_ivlpp(opt, program, sizeof(program))) {
        fprintf(stderr, "Verilog: Icarus's ivlpp was not found. Install Icarus or set LINCUPL_IVLPP.\n");
        return 1;
    }
    FILE *flags = temporary_file(flags_path, sizeof(flags_path));
    FILE *sources = temporary_file(sources_path, sizeof(sources_path));
    char **names = calloc((size_t)opt->rtl_source_count + 1, sizeof(*names));
    unsigned count = 0;
    int result = 1;
    const char *failure = "cannot create preprocessor input";
    if (!flags || !sources || !names) goto cleanup;
    fputs("D:__ICARUS__=1\nD:SYNTHESIS=1\nD:YOSYS=1\nrelative include:true\n", flags);
    failure = "invalid source path or macro definition";
    for (unsigned i = 0; i < opt->rtl_define_count; i++) {
        const char *name = opt->rtl_defines[i];
        size_t n = strcspn(name, "=");
        if (!n || !(isalpha((unsigned char)name[0]) || name[0] == '_') ||
                strpbrk(name, "\r\n")) goto cleanup;
        for (size_t j = 1; j < n; j++)
            if (!(isalnum((unsigned char)name[j]) || name[j] == '_')) goto cleanup;
        fprintf(flags, "D:%s\n", name);
    }
    for (unsigned i = 0; i < opt->rtl_include_count; i++) {
        char full[PATH_MAX];
        if (!absolute_path(opt->rtl_includes[i], full, sizeof(full)) ||
                strpbrk(full, "\r\n")) goto cleanup;
        fprintf(flags, "I:%s\n", full);
    }
    for (unsigned i = 0; i <= opt->rtl_source_count; i++) {
        char full[PATH_MAX];
        const char *source = i ? opt->rtl_sources[i - 1] : opt->source;
        if (!absolute_path(source, full, sizeof(full)) || strpbrk(full, "\r\n")) goto cleanup;
        int duplicate = 0;
        for (unsigned j = 0; j < count; j++)
            if (!strcmp(names[j], full)) duplicate = 1;
        if (duplicate) continue;
        names[count] = strdup(full);
        if (!names[count]) { failure = "out of memory preparing sources"; goto cleanup; }
        count++;
        fprintf(sources, "%s\n", full);
    }
    int written = !ferror(flags) && !ferror(sources);
    if (fclose(flags)) written = 0;
    if (fclose(sources)) written = 0;
    flags = sources = NULL;
    if (!written) { failure = "cannot write preprocessor input"; goto cleanup; }
    failure = NULL;
    char *args[] = {program, "-L", "-F", flags_path, "-f", sources_path,
                    "-o", (char *)output, NULL};
    const char *programs[] = {program, NULL};
    result = runfit_spawn(programs, args, NULL);
    if (result) fprintf(stderr, "Verilog: preprocessing failed (status %d).\n", result);
cleanup:
    if (flags) fclose(flags);
    if (sources) fclose(sources);
    for (unsigned i = 0; i < count; i++) free(names[i]);
    free(names);
    if (flags_path[0]) unlink(flags_path);
    if (sources_path[0]) unlink(sources_path);
    if (failure) fprintf(stderr, "Verilog: %s.\n", failure);
    return result != 0;
}

/* Yosys accepts line markers only when their quoted filename contains no
 * whitespace. Preserve the source location with a reversible URL encoding. */
static int normalize_line_paths(char *source, size_t size)
{
    char filtered[PATH_MAX], line[PATH_MAX + 128];
    FILE *input = fopen(source, "rb");
    if (!input) return 0;
    FILE *output = temporary_file(filtered, sizeof(filtered));
    if (!output) { fclose(input); return 0; }
    int at_start = 1;
    while (fgets(line, sizeof(line), input)) {
        size_t length = strlen(line);
        char *first = NULL, *last = NULL;
        if (at_start && !strncmp(line, "`line ", 6)) {
            first = strchr(line, '"');
            if (first) last = strrchr(first + 1, '"');
        }
        if (first && last) {
            fwrite(line, 1, (size_t)(first + 1 - line), output);
            for (const unsigned char *p = (unsigned char *)first + 1;
                    p < (unsigned char *)last; p++) {
                if (*p <= 32 || *p == '%' || *p == '"' || *p == '\\' || *p == 127)
                    fprintf(output, "%%%02X", *p);
                else fputc(*p, output);
            }
            fputs(last, output);
        } else fputs(line, output);
        at_start = length && line[length - 1] == '\n';
    }
    int ok = !ferror(input) && !ferror(output);
    if (fclose(input)) ok = 0;
    if (fclose(output)) ok = 0;
    if (ok && strlen(filtered) < size) {
        unlink(source);
        strcpy(source, filtered);
        return 1;
    }
    unlink(filtered);
    return 0;
}

static int write_script(FILE *script, const struct cupl_options *opt,
                        const char *source, const char *edif)
{
    fprintf(script, "read_verilog%s ", uses_system_verilog(opt) ? " -sv" : "");
    if (!quoted(script, source)) return 0;
    fputs("\nhierarchy -check ", script);
    if (opt->rtl_top) {
        fputs("-top ", script);
        if (!(isalpha((unsigned char)opt->rtl_top[0]) || opt->rtl_top[0] == '_')) return 0;
        for (const unsigned char *p = (const unsigned char *)opt->rtl_top; *p; p++)
            if (!(isalnum(*p) || *p == '_' || *p == '$')) return 0;
        fputs(opt->rtl_top, script);
    } else fputs("-auto-top", script);
    fputs("\ntribuf\nsynth -flatten -noabc -nofsm\n"
          "dffunmap\nclean\ncheck -noinit -assert\n"
          "delete t:$scopeinfo\n"
          "setattr -unset src\nsetattr -mod -unset src\n"
          "autoname\n"
          "write_edif -attrprop -pvector bra ", script);
    if (!quoted(script, edif)) return 0;
    fputc('\n', script);
    return !ferror(script);
}

static int synthesize(const struct cupl_options *opt, char *edif, size_t size)
{
    char program[PATH_MAX], script_path[PATH_MAX] = "", expanded[PATH_MAX] = "";
    if (!find_yosys(opt, program, sizeof(program))) {
        fprintf(stderr, "Verilog: Yosys was not found. Install Yosys or select it with --yosys.\n");
        return 1;
    }
    FILE *output = temporary_file(edif, size);
    if (!output) {
        fprintf(stderr, "Verilog: cannot create synthesis output: %s\n", strerror(errno));
        return 1;
    }
    fclose(output);
    FILE *script = temporary_file(script_path, sizeof(script_path));
    if (!script) {
        fprintf(stderr, "Verilog: cannot create synthesis script: %s\n", strerror(errno));
        unlink(edif); edif[0] = '\0';
        return 1;
    }
    FILE *preprocessed = temporary_file(expanded, sizeof(expanded));
    int written = preprocessed != NULL;
    if (preprocessed && fclose(preprocessed)) written = 0;
    if (written && preprocess_rtl(opt, expanded)) written = 0;
    if (written && !normalize_line_paths(expanded, sizeof(expanded))) written = 0;
    if (written) written = write_script(script, opt, expanded, edif);
    if (fclose(script)) written = 0;
    int result = 1;
    if (!written) {
        fprintf(stderr, "Verilog: invalid source path, macro definition or synthesis option.\n");
    } else {
        const char *programs[] = { program, NULL };
        char *args[] = { program, "-Q", "-T", "-e", "Exporting x-bit", "-s", script_path, NULL };
        printf("Synthesizing Verilog with %s\n", program);
        fflush(stdout);
        result = runfit_spawn(programs, args, NULL);
        if (result) fprintf(stderr, "Verilog: synthesis failed (status %d).\n", result);
    }
    unlink(script_path);
    if (expanded[0]) unlink(expanded);
    if (result) { unlink(edif); edif[0] = '\0'; }
    return result != 0;
}
#endif

int cupl_prepare_rtl(const struct cupl_options *opt, char *input, size_t size)
{
    input[0] = '\0';
    if (!cupl_is_rtl_source(opt->source) && !opt->rtl_edif) {
        if (opt->rtl_top || opt->rtl_pins || opt->rtl_yosys ||
            opt->rtl_source_count || opt->rtl_include_count || opt->rtl_define_count) {
            fprintf(stderr, "Verilog: synthesis options require a .v or .sv source.\n");
            return 1;
        }
        return 0;
    }
    if (!opt->device[0]) {
        fprintf(stderr, "Verilog: select a device on the command line.\n");
        return 1;
    }
    char pins[PATH_MAX], map[PATH_MAX], edif[PATH_MAX] = "", stem[PATH_MAX];
    if (!output_path(opt->source, ".synth", input, size) ||
        !output_path(opt->source, ".rtlmap", map, sizeof(map)) ||
        !output_path(opt->source, ".pins", pins, sizeof(pins)) ||
        !output_path(opt->source, "", stem, sizeof(stem))) {
        fprintf(stderr, "Verilog: the design path is too long.\n");
        return 1;
    }
    const char *name = strrchr(stem, '/'); name = name ? name + 1 : stem;
    if (!name[0] || strlen(name) >= 64) {
        fprintf(stderr, "Verilog: the design basename must contain 1 to 63 characters.\n");
        return 1;
    }
    const char *pinfile = opt->rtl_pins ? opt->rtl_pins :
        (lincupl_is_reg_file(pins) ? pins : NULL);
    const char *netlist = opt->rtl_edif;
    if (!netlist) {
#ifdef __EMSCRIPTEN__
        fprintf(stderr, "Verilog: synthesize in the browser worker, then pass --edif.\n");
        return 1;
#else
        if (synthesize(opt, edif, sizeof(edif))) return 1;
        netlist = edif;
#endif
    }
    int result = rtl_edif_to_cupl(netlist, pinfile, opt->library, opt->device,
                                  name, input, map, stderr);
    if (edif[0]) unlink(edif);
    if (result) input[0] = '\0';
    return result;
}
