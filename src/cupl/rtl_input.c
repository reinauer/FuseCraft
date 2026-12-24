/* SPDX-License-Identifier: BSD-2-Clause
 * Run RTL synthesis as a separate tool and import its normalized EDIF.
 * The compiler phases retain the original source basename; only their
 * initial equation input is replaced with the generated .synth file.
 */
#include "platform.h"
#include "env.h"
#include "cupl_phases.h"
#include "rtl_input.h"
#include "rtl_edif.h"
#include "locate.h"
#include "runfit.h"
#include "strutil.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

int cupl_is_vhdl_source(const char *path)
{
    const char *dot = strrchr(path, '.');
    return dot && (!strcasecmp(dot, ".vhd") || !strcasecmp(dot, ".vhdl"));
}

int cupl_is_rtl_source(const char *path)
{
    const char *dot = strrchr(path, '.');
    return dot && (!strcasecmp(dot, ".v") || !strcasecmp(dot, ".sv") ||
                   cupl_is_vhdl_source(path));
}

static int vhdl_identifier(const char *name, size_t length)
{
    if (!length || !isalpha((unsigned char)name[0]) || name[length - 1] == '_')
        return 0;
    for (size_t i = 0; i < length; i++) {
        unsigned char ch = (unsigned char)name[i];
        if (ch >= 127 || !(isalnum(ch) || ch == '_') ||
            (i && ch == '_' && name[i - 1] == '_')) return 0;
    }
    return 1;
}

static int vhdl_options_used(const struct cupl_options *opt)
{
    return opt->vhdl_ghdl || opt->vhdl_standard || opt->vhdl_work ||
           opt->vhdl_architecture || opt->vhdl_generic_count || opt->vhdl_library_count;
}

static int validate_rtl_options(const struct cupl_options *opt, int vhdl)
{
    if (!vhdl && vhdl_options_used(opt)) {
        fprintf(stderr, "VHDL: VHDL synthesis options require a .vhd or .vhdl source.\n");
        return 0;
    }
    for (unsigned i = 0; i < opt->rtl_source_count; i++) {
        if (cupl_is_vhdl_source(opt->rtl_sources[i]) != vhdl) {
            fprintf(stderr, "RTL: source lists cannot mix VHDL and Verilog or other languages.\n");
            return 0;
        }
    }
    if (!vhdl) return 1;
    if (opt->rtl_include_count || opt->rtl_define_count) {
        fprintf(stderr, "VHDL: --include and --define apply only to Verilog.\n");
        return 0;
    }
    if (opt->vhdl_standard && strcmp(opt->vhdl_standard, "08") &&
        strcmp(opt->vhdl_standard, "93")) {
        fprintf(stderr, "VHDL: --vhdl-standard must be 93 or 08.\n");
        return 0;
    }
    const char *names[] = {opt->rtl_top, opt->vhdl_work, opt->vhdl_architecture};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (names[i] && !vhdl_identifier(names[i], strlen(names[i]))) {
            fprintf(stderr, "VHDL: top, architecture and library names must be basic identifiers.\n");
            return 0;
        }
    }
    if (opt->vhdl_architecture && !opt->rtl_top) {
        fprintf(stderr, "VHDL: --architecture requires --top.\n");
        return 0;
    }
    for (unsigned i = 0; i < opt->vhdl_generic_count; i++) {
        const char *value = opt->vhdl_generics[i], *equal = strchr(value, '=');
        if (!equal || !vhdl_identifier(value, (size_t)(equal - value)) ||
            !equal[1] || strpbrk(equal + 1, "\r\n")) {
            fprintf(stderr, "VHDL: --generic requires a basic NAME=VALUE.\n");
            return 0;
        }
        for (unsigned j = 0; j < i; j++) {
            const char *previous = opt->vhdl_generics[j];
            const char *previous_equal = strchr(previous, '=');
            size_t length = (size_t)(equal - value);
            if ((size_t)(previous_equal - previous) == length &&
                !strncasecmp(value, previous, length)) {
                fprintf(stderr, "VHDL: generic names must be unique regardless of case.\n");
                return 0;
            }
        }
    }
    for (unsigned i = 0; i < opt->vhdl_library_count; i++) {
        const char *value = opt->vhdl_libraries[i], *equal = strchr(value, '=');
        if (!equal || !vhdl_identifier(value, (size_t)(equal - value)) ||
            !equal[1] || !cupl_is_vhdl_source(equal + 1)) {
            fprintf(stderr, "VHDL: --library-source requires a basic NAME=file.vhd.\n");
            return 0;
        }
    }
    return 1;
}

static int absolute_path(const char *path, char *out, size_t size)
{
    char norm[PATH_MAX], cwd[PATH_MAX];
    if (!path || strlen(path) >= sizeof(norm)) return 0;
    fusecraft_normalize_slashes(path, norm, sizeof(norm));
    int absolute = norm[0] == '/' ||
        (isalpha((unsigned char)norm[0]) && norm[1] == ':');
    if (absolute) return snprintf(out, size, "%s", norm) < (int)size;
    if (!getcwd(cwd, sizeof(cwd))) return 0;
    fusecraft_normalize_slashes(cwd, cwd, sizeof(cwd));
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
#endif

static FILE *temporary_file(char *path, size_t size)
{
#ifdef _WIN32
    char directory[MAX_PATH], name[MAX_PATH];
    DWORD length = GetTempPathA(sizeof(directory), directory);
    if (!length || length >= sizeof(directory) ||
        !GetTempFileNameA(directory, "lcr", 0, name)) return NULL;
    if (strlen(name) >= size) { DeleteFileA(name); return NULL; }
    fusecraft_normalize_slashes(name, path, size);
    FILE *result = fopen(path, "wb");
    if (!result) unlink(path);
    return result;
#else
    const char *directory = getenv("TMPDIR");
    if (!directory || !directory[0]) directory = "/tmp";
    if (snprintf(path, size, "%s/fusecraft-rtl-XXXXXX", directory) >= (int)size)
        return NULL;
    int fd = mkstemp(path);
    if (fd < 0) return NULL;
    FILE *result = fdopen(fd, "w");
    if (!result) { close(fd); unlink(path); }
    return result;
#endif
}

/* Basic VHDL identifiers are case-insensitive. Keep the index syntax intact
 * and let the shared EDIF constraint reader diagnose malformed assignments. */
static int vhdl_pin_constraints(const char *input, char *path, size_t size)
{
    FILE *source = fopen(input, "rb");
    if (!source) {
        fprintf(stderr, "VHDL: cannot open pin constraints '%s'.\n", input);
        return 0;
    }
    FILE *output = temporary_file(path, size);
    if (!output) { fclose(source); return 0; }
    int ch, name = 1;
    while ((ch = fgetc(source)) != EOF) {
        if (ch == ':' || ch == '#') name = 0;
        if (ch == '\n') name = 1;
        fputc(name ? tolower((unsigned char)ch) : ch, output);
    }
    int ok = !ferror(source) && !ferror(output);
    if (fclose(source)) ok = 0;
    if (fclose(output)) ok = 0;
    if (!ok) { unlink(path); path[0] = '\0'; }
    return ok;
}

#ifndef __EMSCRIPTEN__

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
    if (!specified || !specified[0]) specified = fusecraft_getenv("FUSECRAFT_YOSYS");
    if (specified && specified[0]) {
        if (fusecraft_is_reg_file(specified)) return absolute_path(specified, out, size);
        return program_on_path(specified, out, size);
    }
    char dir[PATH_MAX];
    if (fusecraft_get_exe_dir(dir, sizeof(dir))) {
        const char *relative[] = {
            "/yosys" FUSECRAFT_EXE_SUFFIX,
            "/../share/fusecraft/yosys/bin/yosys" FUSECRAFT_EXE_SUFFIX,
            "/../Resources/share/fusecraft/yosys/bin/yosys" FUSECRAFT_EXE_SUFFIX,
            "/share/fusecraft/yosys/bin/yosys" FUSECRAFT_EXE_SUFFIX,
            "/../share/lincupl/yosys/bin/yosys" FUSECRAFT_EXE_SUFFIX /* LinCUPL 2.x */
        };
        for (size_t i = 0; i < sizeof(relative) / sizeof(relative[0]); i++) {
            if (snprintf(out, size, "%s%s", dir, relative[i]) < (int)size &&
                fusecraft_is_reg_file(out)) return 1;
        }
    }
    /* Build trees and explicit data directories use the same staged layout. */
    if (opt->library[0]) {
        fusecraft_normalize_slashes(opt->library, dir, sizeof(dir));
        char *slash = strrchr(dir, '/');
        if (slash) {
            *slash = '\0';
            if (snprintf(out, size, "%s/yosys/bin/yosys%s", dir,
                         FUSECRAFT_EXE_SUFFIX) < (int)size && fusecraft_is_reg_file(out))
                return 1;
        }
    }
    return runfit_find_in_path("yosys", out, size);
}

static int find_ghdl(const struct cupl_options *opt, char *out, size_t size)
{
    const char *specified = opt->vhdl_ghdl;
    if (!specified || !specified[0]) specified = fusecraft_getenv("FUSECRAFT_GHDL");
    if (specified && specified[0]) {
        if (fusecraft_is_reg_file(specified)) return absolute_path(specified, out, size);
        return program_on_path(specified, out, size);
    }
    char dir[PATH_MAX];
    if (fusecraft_get_exe_dir(dir, sizeof(dir))) {
        const char *relative[] = {
            "/ghdl" FUSECRAFT_EXE_SUFFIX,
            "/../share/fusecraft/ghdl/bin/ghdl" FUSECRAFT_EXE_SUFFIX,
            "/../Resources/share/fusecraft/ghdl/bin/ghdl" FUSECRAFT_EXE_SUFFIX,
            "/share/fusecraft/ghdl/bin/ghdl" FUSECRAFT_EXE_SUFFIX,
            "/../share/lincupl/ghdl/bin/ghdl" FUSECRAFT_EXE_SUFFIX /* LinCUPL 2.x */
        };
        for (size_t i = 0; i < sizeof(relative) / sizeof(relative[0]); i++)
            if (snprintf(out, size, "%s%s", dir, relative[i]) < (int)size &&
                fusecraft_is_reg_file(out)) return 1;
    }
    fusecraft_normalize_slashes(opt->library, dir, sizeof(dir));
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
        if (snprintf(out, size, "%s/ghdl/bin/ghdl%s", dir,
                     FUSECRAFT_EXE_SUFFIX) < (int)size && fusecraft_is_reg_file(out))
            return 1;
    }
    return runfit_find_in_path("ghdl", out, size);
}

typedef struct {
    char name[1024];
    char netlist[1024];
    const char *mode;
    int vector;
    long left, right;
    unsigned width;
} Vhdl_Port;

static int vhdl_bound(const char *text, long *value)
{
    if (!text[0] || (text[0] != '-' && !isdigit((unsigned char)text[0]))) return 0;
    char *end;
    errno = 0;
    long long parsed = strtoll(text, &end, 10);
    if (*end || errno || parsed < -2147483647LL - 1 || parsed > 2147483647LL)
        return 0;
    *value = (long)parsed;
    return 1;
}

static int vhdl_metadata_line(FILE *input, char *line, size_t size)
{
    if (!fgets(line, (int)size, input)) return 0;
    size_t length = strlen(line);
    if (!length || line[length - 1] != '\n') return -1;
    line[--length] = '\0';
    if (length && line[length - 1] == '\r') line[--length] = '\0';
    return 1;
}

/* One Verilog identifier at text[*at]: simple, or escaped up to white space.
 * Returns its length (0 if none) and the offset of its first character. */
static size_t verilog_identifier(const char *text, size_t length, size_t *at)
{
    size_t start = *at, end = start;
    if (start < length && text[start] == '\\') {
        end = ++start;
        while (end < length && !isspace((unsigned char)text[end])) end++;
    } else {
        if (start >= length || !(isalpha((unsigned char)text[start]) || text[start] == '_'))
            return 0;
        while (end < length && (isalnum((unsigned char)text[end]) ||
                                text[end] == '_' || text[end] == '$')) end++;
    }
    *at = start;
    return end - start;
}

static void vhdl_netlist_port(const char *text, size_t from, size_t to,
                              Vhdl_Port *ports, size_t count)
{
    size_t name = 0, name_length = 0;
    for (size_t i = from; i < to; ) {
        size_t at = i, n = verilog_identifier(text, to, &at);
        if (n) { name = at; name_length = n; i = at + n; }
        else i++;
    }
    for (size_t p = 0; name_length && p < count; p++)
        if (strlen(ports[p].name) == name_length &&
            !strncasecmp(ports[p].name, text + name, name_length)) {
            memcpy(ports[p].netlist, text + name, name_length);
            ports[p].netlist[name_length] = '\0';
        }
}

/* GHDL writes module and port names as the source spells them, while the
 * port metadata holds lower-case identifiers. Verilog names are
 * case-sensitive, so the instance takes its names from the netlist's
 * header of the top module; a name the netlist does not show keeps the
 * metadata form. */
static void vhdl_netlist_names(const char *verilog, char *top, size_t top_size,
                               Vhdl_Port *ports, size_t count)
{
    FILE *input = fopen(verilog, "rb");
    char *text = NULL;
    if (!input || fseek(input, 0, SEEK_END)) goto done;
    long bytes = ftell(input);
    if (bytes <= 0 || bytes > 256L * 1024 * 1024 || fseek(input, 0, SEEK_SET)) goto done;
    size_t length = (size_t)bytes;
    text = malloc(length + 1);
    if (!text || fread(text, 1, length, input) != length) goto done;
    text[length] = '\0';
    for (size_t line = 0; line < length; ) {
        size_t i = line;
        while (i < length && (text[i] == ' ' || text[i] == '\t')) i++;
        char *newline = memchr(text + line, '\n', length - line);
        size_t next = newline ? (size_t)(newline - text) + 1 : length;
        line = next;
        if (length - i < 7 || strncmp(text + i, "module", 6) || !isspace((unsigned char)text[i + 6]))
            continue;
        i += 6;
        while (i < length && isspace((unsigned char)text[i])) i++;
        size_t at = i, n = verilog_identifier(text, length, &at);
        if (!n || n != strlen(top) || strncasecmp(text + at, top, n) || n >= top_size) continue;
        memcpy(top, text + at, n);
        top[n] = '\0';
        i = at + n;
        while (i < length && isspace((unsigned char)text[i])) i++;
        if (i >= length || text[i] != '(') break;
        size_t entry = ++i;
        int depth = 0;
        while (i < length) {
            if (text[i] == '(' && i + 1 < length && text[i + 1] == '*') {
                size_t from = i;
                i += 2;
                while (i + 1 < length && !(text[i] == '*' && text[i + 1] == ')')) {
                    if (text[i] == '"') {
                        for (i++; i < length && text[i] != '"'; i++)
                            if (text[i] == '\\' && i + 1 < length) i++;
                        if (i >= length) break;
                    }
                    i++;
                }
                /* past the "*)", or the end of an unterminated comment */
                i = i + 1 < length ? i + 2 : length;
                if (entry == from) entry = i;
                continue;
            }
            if (text[i] == '\\') {
                while (i < length && !isspace((unsigned char)text[i])) i++;
                continue;
            }
            if (text[i] == '[' || text[i] == '(') depth++;
            else if ((text[i] == ']' || text[i] == ')') && depth) depth--;
            else if (text[i] == ',' || text[i] == ')') {
                vhdl_netlist_port(text, entry, i, ports, count);
                if (text[i] == ')') break;
                entry = i + 1;
            }
            i++;
        }
        break;
    }
done:
    if (input) fclose(input);
    free(text);
}

/* The adapter reports elaborated bounds, including generic-dependent ranges.
 * A wrapper retains those port identities while leaving normalized internal
 * bit selections untouched. Vector association maps the leftmost bits. */
static int vhdl_wrapper(const char *metadata, const char *verilog)
{
    FILE *input = fopen(metadata, "rb"), *output = NULL;
    char line[4096], top[1024] = "";
    Vhdl_Port *ports = NULL;
    size_t count = 0;
    unsigned bit_count = 0;
    int ok = 0;
    if (!input || fseek(input, 0, SEEK_END)) goto cleanup;
    long bytes = ftell(input);
    if (bytes < 0 || bytes > 1024 * 1024 || fseek(input, 0, SEEK_SET)) goto cleanup;
    if (vhdl_metadata_line(input, line, sizeof(line)) != 1 ||
        strcmp(line, "LINCUPL_VHDL_PORTS\t1")) goto cleanup;
    if (vhdl_metadata_line(input, line, sizeof(line)) != 1 || strncmp(line, "TOP\t", 4)) goto cleanup;
    size_t length = strlen(line + 4);
    if (length >= sizeof(top) || !vhdl_identifier(line + 4, length)) goto cleanup;
    memcpy(top, line + 4, length + 1);
    int read;
    while ((read = vhdl_metadata_line(input, line, sizeof(line))) != 0) {
        if (read != 1 || strncmp(line, "PORT\t", 5)) goto cleanup;
        char *parts[5], *cursor = line + 5;
        for (unsigned i = 0; i < 5; i++) {
            parts[i] = cursor;
            char *tab = strchr(cursor, '\t');
            if (i == 4) { if (tab) goto cleanup; }
            else { if (!tab) goto cleanup; *tab = '\0'; cursor = tab + 1; }
        }
        size_t name_length = strlen(parts[0]);
        if (name_length >= sizeof(ports[0].name) ||
            !vhdl_identifier(parts[0], name_length)) goto cleanup;
        Vhdl_Port port;
        memset(&port, 0, sizeof(port));
        memcpy(port.name, parts[0], name_length + 1);
        if (!strcmp(parts[1], "input")) port.mode = "input";
        else if (!strcmp(parts[1], "output")) port.mode = "output";
        else if (!strcmp(parts[1], "inout")) port.mode = "inout";
        else goto cleanup;
        if (!strcmp(parts[2], "vector")) port.vector = 1;
        else if (strcmp(parts[2], "scalar")) goto cleanup;
        if (!vhdl_bound(parts[3], &port.left) || !vhdl_bound(parts[4], &port.right) ||
            (!port.vector && (port.left || port.right))) goto cleanup;
        long long span = (long long)port.right - port.left;
        unsigned long long width = (unsigned long long)(span < 0 ? -span : span) + 1;
        if (width > 65536 - bit_count) goto cleanup;
        port.width = (unsigned)width;
        bit_count += port.width;
        for (size_t i = 0; i < count; i++)
            if (!strcasecmp(ports[i].name, port.name)) goto cleanup;
        if (count == SIZE_MAX / sizeof(*ports)) goto cleanup;
        Vhdl_Port *grown = realloc(ports, (count + 1) * sizeof(*ports));
        if (!grown) goto cleanup;
        ports = grown;
        ports[count++] = port;
    }
    if (ferror(input)) goto cleanup;
    vhdl_netlist_names(verilog, top, sizeof(top), ports, count);
    output = fopen(verilog, "ab");
    if (!output) goto cleanup;
    fputs("\nmodule __fusecraft_vhdl_top (\n", output);
    unsigned emitted = 0;
    for (size_t i = 0; i < count; i++) {
        for (unsigned bit = 0; bit < ports[i].width; bit++) {
            fprintf(output, "  %s \\%s", ports[i].mode, ports[i].name);
            if (ports[i].vector) {
                long index = ports[i].left + (ports[i].right >= ports[i].left ? (long)bit : -(long)bit);
                fprintf(output, "[%ld]", index);
            }
            fprintf(output, " %s\n", ++emitted < bit_count ? "," : "");
        }
    }
    fprintf(output, ");\n\\%s  __fusecraft_vhdl_design (\n", top);
    for (size_t i = 0; i < count; i++) {
        fprintf(output, "  .\\%s (", ports[i].netlist[0] ? ports[i].netlist : ports[i].name);
        if (ports[i].width > 1) fputc('{', output);
        for (unsigned bit = 0; bit < ports[i].width; bit++) {
            fprintf(output, "\\%s", ports[i].name);
            if (ports[i].vector) {
                long index = ports[i].left + (ports[i].right >= ports[i].left ? (long)bit : -(long)bit);
                fprintf(output, "[%ld]", index);
            }
            fprintf(output, " %s", bit + 1 < ports[i].width ? ", " : "");
        }
        if (ports[i].width > 1) fputc('}', output);
        fprintf(output, ")%s\n", i + 1 < count ? "," : "");
    }
    fputs(");\nendmodule\n", output);
    ok = !ferror(output);
cleanup:
    if (input && fclose(input)) ok = 0;
    if (output && fclose(output)) ok = 0;
    free(ports);
    if (!ok) fprintf(stderr, "VHDL: invalid or unavailable elaborated port metadata.\n");
    return ok;
}

static int vhdl_argument(char **args, size_t *count, size_t capacity,
                         const char *prefix, const char *value, int lower)
{
    if (*count + 1 >= capacity) return 0;
    size_t length = strlen(prefix) + strlen(value) + 1;
    char *text = malloc(length);
    if (!text) return 0;
    snprintf(text, length, "%s%s", prefix, value);
    if (lower) fusecraft_strlwr(text + strlen(prefix));
    args[(*count)++] = text;
    args[*count] = NULL;
    return 1;
}

static int preprocess_vhdl(const struct cupl_options *opt, const char *output)
{
    char program[PATH_MAX], metadata[PATH_MAX] = "", path[PATH_MAX];
    char *args[512] = {NULL};
    size_t count = 0;
    int ok = 0;
    const char *work = opt->vhdl_work ? opt->vhdl_work : "work";
    if (!find_ghdl(opt, program, sizeof(program))) {
        fprintf(stderr, "VHDL: GHDL was not found. Install the FuseCraft GHDL runtime or select it with --ghdl.\n");
        return 1;
    }
    FILE *file = temporary_file(metadata, sizeof(metadata));
    if (!file) goto cleanup;
    if (fclose(file)) goto cleanup;
#define VHDL_ARG(prefix, value, lower) \
    do { if (!vhdl_argument(args, &count, sizeof(args) / sizeof(args[0]), \
                            prefix, value, lower)) goto cleanup; } while (0)
    VHDL_ARG("", program, 0);
    VHDL_ARG("", "--synth", 0);
    VHDL_ARG("--std=", opt->vhdl_standard ? opt->vhdl_standard : "08", 0);
    VHDL_ARG("--work=", work, 1);
    VHDL_ARG("", "--out=verilog", 0);
    VHDL_ARG("-o=", output, 0);
    VHDL_ARG("--lincupl-ports=", metadata, 0);
    for (unsigned i = 0; i < opt->vhdl_generic_count; i++)
        VHDL_ARG("-g", opt->vhdl_generics[i], 0);
    for (unsigned i = 0; i < opt->vhdl_library_count; i++) {
        const char *value = opt->vhdl_libraries[i], *equal = strchr(value, '=');
        size_t length = (size_t)(equal - value);
        if (length >= sizeof(path)) goto cleanup;
        memcpy(path, value, length); path[length] = '\0';
        VHDL_ARG("--work=", path, 1);
        if (!absolute_path(equal + 1, path, sizeof(path))) goto cleanup;
        VHDL_ARG("", path, 0);
    }
    VHDL_ARG("--work=", work, 1);
    char primary[PATH_MAX];
    if (!absolute_path(opt->source, primary, sizeof(primary))) goto cleanup;
    for (unsigned i = 0; i < opt->rtl_source_count; i++) {
        if (!absolute_path(opt->rtl_sources[i], path, sizeof(path))) goto cleanup;
        if (!strcmp(primary, path)) continue;
        VHDL_ARG("", path, 0);
    }
    VHDL_ARG("", primary, 0);
    VHDL_ARG("", "-e", 0);
    if (opt->rtl_top) VHDL_ARG("", opt->rtl_top, 1);
    if (opt->vhdl_architecture) VHDL_ARG("", opt->vhdl_architecture, 1);
    const char *programs[] = {program, NULL};
    printf("Synthesizing VHDL with %s\n", program);
    fflush(stdout);
    int status = runfit_spawn(programs, args, NULL);
    if (status) {
        fprintf(stderr, "VHDL: synthesis failed (status %d).\n", status);
        goto cleanup;
    }
    ok = vhdl_wrapper(metadata, output);
cleanup:
    for (size_t i = 0; i < count; i++) free(args[i]);
    if (metadata[0]) unlink(metadata);
    return !ok;
#undef VHDL_ARG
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
    const char *specified = fusecraft_getenv("FUSECRAFT_IVERILOG");
    if (specified && specified[0]) {
        if (fusecraft_is_reg_file(specified)) return absolute_path(specified, out, size);
        return program_on_path(specified, out, size);
    }
    char dir[PATH_MAX];
    if (fusecraft_get_exe_dir(dir, sizeof(dir))) {
        const char *relative[] = {
            "/iverilog" FUSECRAFT_EXE_SUFFIX,
            "/../share/fusecraft/iverilog/bin/iverilog" FUSECRAFT_EXE_SUFFIX,
            "/../Resources/iverilog/bin/iverilog" FUSECRAFT_EXE_SUFFIX,
            "/iverilog/bin/iverilog" FUSECRAFT_EXE_SUFFIX,
            "/../share/lincupl/iverilog/bin/iverilog" FUSECRAFT_EXE_SUFFIX /* LinCUPL 2.x */
        };
        for (size_t i = 0; i < sizeof(relative) / sizeof(relative[0]); i++)
            if (snprintf(out, size, "%s%s", dir, relative[i]) < (int)size &&
                fusecraft_is_reg_file(out)) return 1;
    }
    fusecraft_normalize_slashes(opt->library, dir, sizeof(dir));
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
        if (snprintf(out, size, "%s/iverilog/bin/iverilog%s", dir,
                     FUSECRAFT_EXE_SUFFIX) < (int)size && fusecraft_is_reg_file(out)) return 1;
    }
    return runfit_find_in_path("iverilog", out, size);
}

static int ivlpp_at_prefix(const char *iverilog, char *out, size_t size)
{
    char directory[PATH_MAX];
    fusecraft_normalize_slashes(iverilog, directory, sizeof(directory));
    char *slash = strrchr(directory, '/');
    if (!slash) return 0;
    *slash = '\0';
    const char *relative[] = {
        "/../lib/ivl/ivlpp" FUSECRAFT_EXE_SUFFIX,
        "/../lib64/ivl/ivlpp" FUSECRAFT_EXE_SUFFIX,
        "/../Resources/iverilog/lib/ivl/ivlpp" FUSECRAFT_EXE_SUFFIX,
#ifdef FUSECRAFT_LIBRARY_ARCHITECTURE
        "/../lib/" FUSECRAFT_LIBRARY_ARCHITECTURE "/ivl/ivlpp" FUSECRAFT_EXE_SUFFIX,
#endif
    };
    for (size_t i = 0; i < sizeof(relative) / sizeof(relative[0]); i++)
        if (snprintf(out, size, "%s%s", directory, relative[i]) < (int)size &&
                fusecraft_is_reg_file(out)) return 1;
    return 0;
}

static int find_ivlpp(const struct cupl_options *opt, char *out, size_t size)
{
    const char *specified = fusecraft_getenv("FUSECRAFT_IVLPP");
    if (specified && specified[0]) {
        if (fusecraft_is_reg_file(specified)) return absolute_path(specified, out, size);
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
    specified = fusecraft_getenv("FUSECRAFT_IVERILOG");
    if (specified && specified[0]) return 0;
    if (fusecraft_get_exe_dir(directory, sizeof(directory))) {
        const char *relative[] = {
            "/../share/fusecraft/iverilog/lib/ivl/ivlpp" FUSECRAFT_EXE_SUFFIX,
            "/../Resources/iverilog/lib/ivl/ivlpp" FUSECRAFT_EXE_SUFFIX,
            "/iverilog/lib/ivl/ivlpp" FUSECRAFT_EXE_SUFFIX,
            "/../share/lincupl/iverilog/lib/ivl/ivlpp" FUSECRAFT_EXE_SUFFIX /* LinCUPL 2.x */
        };
        for (size_t i = 0; i < sizeof(relative) / sizeof(relative[0]); i++)
            if (snprintf(out, size, "%s%s", directory, relative[i]) < (int)size &&
                    fusecraft_is_reg_file(out)) return 1;
    }
    fusecraft_normalize_slashes(opt->library, directory, sizeof(directory));
    char *slash = strrchr(directory, '/');
    if (slash) {
        *slash = '\0';
        if (snprintf(out, size, "%s/iverilog/lib/ivl/ivlpp%s", directory,
                     FUSECRAFT_EXE_SUFFIX) < (int)size && fusecraft_is_reg_file(out)) return 1;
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
        fprintf(stderr, "Verilog: Icarus's ivlpp was not found. Install Icarus or set FUSECRAFT_IVLPP.\n");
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
    int vhdl = cupl_is_vhdl_source(opt->source);
    fprintf(script, "read_verilog%s ", uses_system_verilog(opt) ? " -sv" : "");
    if (!quoted(script, source)) return 0;
    fputs("\nhierarchy -check ", script);
    if (vhdl) fputs("-top __fusecraft_vhdl_top", script);
    else if (opt->rtl_top) {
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
    int vhdl = cupl_is_vhdl_source(opt->source);
    const char *language = vhdl ? "VHDL" : "Verilog";
    if (!find_yosys(opt, program, sizeof(program))) {
        fprintf(stderr, "%s: Yosys was not found. Install Yosys or select it with --yosys.\n", language);
        return 1;
    }
    FILE *output = temporary_file(edif, size);
    if (!output) {
        fprintf(stderr, "%s: cannot create synthesis output: %s\n", language, strerror(errno));
        return 1;
    }
    fclose(output);
    FILE *script = temporary_file(script_path, sizeof(script_path));
    if (!script) {
        fprintf(stderr, "%s: cannot create synthesis script: %s\n", language, strerror(errno));
        unlink(edif); edif[0] = '\0';
        return 1;
    }
    FILE *preprocessed = temporary_file(expanded, sizeof(expanded));
    int written = preprocessed != NULL;
    if (preprocessed && fclose(preprocessed)) written = 0;
    if (written && (vhdl ? preprocess_vhdl(opt, expanded) : preprocess_rtl(opt, expanded))) written = 0;
    if (written && !vhdl && !normalize_line_paths(expanded, sizeof(expanded))) written = 0;
    if (written) written = write_script(script, opt, expanded, edif);
    if (fclose(script)) written = 0;
    int result = 1;
    if (!written) {
        fprintf(stderr, "%s: invalid source path or synthesis option.\n", language);
    } else {
        const char *programs[] = { program, NULL };
        char *args[] = { program, "-Q", "-T", "-e", "Exporting x-bit", "-s", script_path, NULL };
        printf("Synthesizing %s gates with %s\n", language, program);
        fflush(stdout);
        result = runfit_spawn(programs, args, NULL);
        if (result) fprintf(stderr, "%s: synthesis failed (status %d).\n", language, result);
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
    int vhdl = cupl_is_vhdl_source(opt->source);
    const char *language = vhdl ? "VHDL" : "Verilog";
    if (!validate_rtl_options(opt, vhdl)) return 1;
    if (!cupl_is_rtl_source(opt->source) && !opt->rtl_edif) {
        if (opt->rtl_top || opt->rtl_pins || opt->rtl_yosys ||
            opt->rtl_source_count || opt->rtl_include_count || opt->rtl_define_count) {
            fprintf(stderr, "RTL: synthesis options require a .v, .sv, .vhd or .vhdl source.\n");
            return 1;
        }
        return 0;
    }
    if (!opt->device[0]) {
        fprintf(stderr, "%s: select a device on the command line.\n", language);
        return 1;
    }
    char pins[PATH_MAX], map[PATH_MAX], edif[PATH_MAX] = "", stem[PATH_MAX];
    char normalized_pins[PATH_MAX] = "";
    if (!output_path(opt->source, ".synth", input, size) ||
        !output_path(opt->source, ".rtlmap", map, sizeof(map)) ||
        !output_path(opt->source, ".pins", pins, sizeof(pins)) ||
        !output_path(opt->source, "", stem, sizeof(stem))) {
        fprintf(stderr, "%s: the design path is too long.\n", language);
        return 1;
    }
    const char *name = strrchr(stem, '/'); name = name ? name + 1 : stem;
    if (!name[0] || strlen(name) >= 64) {
        fprintf(stderr, "%s: the design basename must contain 1 to 63 characters.\n", language);
        return 1;
    }
    const char *pinfile = opt->rtl_pins ? opt->rtl_pins :
        (fusecraft_is_reg_file(pins) ? pins : NULL);
    const char *netlist = opt->rtl_edif;
    if (!netlist) {
#ifdef __EMSCRIPTEN__
        fprintf(stderr, "%s: synthesize in the browser worker, then pass --edif.\n", language);
        return 1;
#else
        if (synthesize(opt, edif, sizeof(edif))) return 1;
        netlist = edif;
#endif
    }
    if (vhdl && pinfile) {
        if (!vhdl_pin_constraints(pinfile, normalized_pins, sizeof(normalized_pins))) {
            if (edif[0]) unlink(edif);
            input[0] = '\0';
            return 1;
        }
        pinfile = normalized_pins;
    }
    int result = rtl_edif_to_cupl(netlist, pinfile, opt->library, opt->device,
                                  name, input, map, stderr);
    if (edif[0]) unlink(edif);
    if (normalized_pins[0]) unlink(normalized_pins);
    if (result) input[0] = '\0';
    return result;
}
