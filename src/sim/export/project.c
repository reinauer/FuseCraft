/* SPDX-License-Identifier: BSD-2-Clause
 * Stage a native CUPL project beside its destination. No path from
 * the input or a user-supplied signal is used as an output filename.
 */
#ifdef __linux__
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif
#include "platform.h"
#include "sim_export.h"
#include "graph.h"
#include "jedread.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#define rmdir _rmdir
#endif

static int publish(const char *stage, const char *dest)
{
#ifdef _WIN32
    return MoveFileA(stage, dest) != 0;
#elif defined(__APPLE__)
    return renamex_np(stage, dest, RENAME_EXCL) == 0;
#elif defined(__linux__) && defined(RENAME_NOREPLACE)
    return renameat2(AT_FDCWD, stage, AT_FDCWD, dest, RENAME_NOREPLACE) == 0;
#else
    (void)stage;
    (void)dest;
    return 0;
#endif
}

static int stage_directory(char *stage, size_t size, const char *dest)
{
    for (unsigned attempt = 0; attempt < 100; attempt++) {
        int n = snprintf(stage, size, "%s.tmp.%ld.%u", dest, (long)getpid(), attempt);
        if (n < 0 || (size_t)n + 16 >= size) return 0;
#ifdef _WIN32
        if (!_mkdir(stage)) return 1;
#else
        if (!mkdir(stage, 0700)) return 1;
#endif
        if (errno != EEXIST) return 0;
    }
    return 0;
}

int sim_cupl_project(const char *dest, const char *path, const char *library,
                     const char *device, unsigned flags, const char *pins,
                     char *error, size_t size)
{
    char stage[PATH_MAX], source[PATH_MAX], report[PATH_MAX];
    if (!*dest || !access(dest, F_OK)) {
        snprintf(error, size, "project needs a new directory");
        return 0;
    }
    sim_equations_t e;
    eq_metadata_t meta = {0};
    if (!sim_load_export(NULL, path, library, device, flags | SIM_EXPORT_PROJECT,
                         &e, pins, &meta, error, size)) return 0;
    int ok = 0;
    for (unsigned i = 0; i < e.nequations; i++) {
        if (e.equations[i].truncated) {
            snprintf(error, size, "%s: truncated equation for %s", e.device,
                     e.signals[e.equations[i].signal].name);
            goto done;
        }
    }
    if (!stage_directory(stage, sizeof(stage), dest)) {
        snprintf(error, size, "cannot stage project beside %s", dest);
        goto done;
    }
    cupl_device_name(&e);
    strcpy(e.name, "recovered");
    snprintf(source, sizeof(source), "%s/recovered.pld", stage);
    snprintf(report, sizeof(report), "%s/project.json", stage);
    FILE *file = fopen(source, "wb");
    ok = file && print_labeled_equations(file, &e, SIM_EQ_PLD, &meta);
    if (file && fclose(file)) ok = 0;
    if (ok) {
        file = fopen(report, "wb");
        ok = file && fprintf(file,
            "{\n  \"device\": \"%s\",\n  \"positions\": %u,\n"
            "  \"source\": \"recovered.pld\",\n  \"profile\": \"native\",\n"
            "  \"command\": \"cupl -jxm1 recovered.pld\",\n"
            "  \"preserved\": [\"digital logic\", \"pin assignments\"],\n"
            "  \"warnings\": [\"Check electrical options, security and timing separately\"],\n"
            "  \"validation\": \"decoded only, fit and compare before programming\"\n}\n",
            e.device, e.npins) > 0;
        if (file && fclose(file)) ok = 0;
    }
    if (ok) ok = publish(stage, dest);
    if (!ok) {
        snprintf(error, size, "cannot write or exclusively publish project %s", dest);
        unlink(source);
        unlink(report);
        rmdir(stage);
    }
done:
    free(meta.labels);
    sim_equations_free(&e);
    return ok;
}

/* "XC9536-15-PC44" names TARGET ("xc9536pc44") with a speed grade.
 * Writes the ISE part name, "xc9536-15-PC44", to part. */
static int ise_part(const char *name, const char *target, char *part, size_t size)
{
    char copy[96], joined[96];
    if (!name || strlen(name) >= sizeof(copy)) return 0;
    for (size_t i = 0; i <= strlen(name); i++) copy[i] = (char)tolower((unsigned char)name[i]);
    char *speed = strchr(copy, '-');
    char *package = speed ? strchr(speed + 1, '-') : NULL;
    if (!speed || !package || strchr(package + 1, '-')) return 0;
    *speed++ = *package++ = '\0';
    if (!*speed || strspn(speed, "0123456789") != strlen(speed)) return 0;
    snprintf(joined, sizeof(joined), "%s%s", copy, package);
    if (strcmp(joined, target)) return 0;
    for (char *p = package; *p; p++) *p = (char)toupper((unsigned char)*p);
    return snprintf(part, size, "%s-%s-%s", copy, speed, package) < (int)size;
}

/* The speed grade from -d, else from the N DEVICE note of the map. */
static int ise_speed(const char *device, const char *path, const char *target,
                     char *part, size_t size)
{
    if (ise_part(device, target, part, size)) return 1;
    FILE *fp = fopen(path, "rb");
    jed_map_t map;
    char err[128];
    int ok = 0;
    if (!fp) return 0;
    memset(&map, 0, sizeof(map));
    if (jed_read(fp, &map, err, sizeof(err))) {
        for (size_t i = 0; i < map.nfields && !ok; i++)
            if (!strncmp(map.fields[i], "N DEVICE ", 9))
                ok = ise_part(map.fields[i] + 9, target, part, size);
        jed_free(&map);
    }
    fclose(fp);
    return ok;
}

static int write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    int ok = f && fputs(text, f) >= 0;
    if (f && fclose(f)) ok = 0;
    return ok;
}

int sim_ise_project(const char *dest, const char *path, const char *library,
                    const char *device, unsigned flags, const char *pins, int vhdl,
                    char *error, size_t size)
{
    enum { HDL, UCF, PRJ, XST, BUILD, REPORT, NFILES };
    static const char *const names[NFILES] = {
        NULL, "recovered.ucf", "recovered.prj", "recovered.xst", "build.sh", "project.json"
    };
    const char *source = vhdl ? "recovered.vhd" : "recovered.v";
    char stage[PATH_MAX], file[NFILES][PATH_MAX], target[48] = "", part[96], text[2048];
    int keeper = -1, ok = 0;
    if (size) *error = '\0';
    if (!*dest || !access(dest, F_OK)) {
        snprintf(error, size, "project needs a new directory");
        return 0;
    }
    if (!stage_directory(stage, sizeof(stage), dest)) {
        snprintf(error, size, "cannot stage project beside %s", dest);
        return 0;
    }
    for (int i = 0; i < NFILES; i++)
        snprintf(file[i], sizeof(file[i]), "%s/%s", stage, i == HDL ? source : names[i]);
    FILE *hdl = fopen(file[HDL], "wb"), *ucf = fopen(file[UCF], "wb");
    if (!hdl || !ucf) snprintf(error, size, "cannot write project %s", dest);
    else ok = sim_ise_sources(hdl, ucf, path, library, device, flags, pins,
                              vhdl, target, sizeof(target), &keeper, error, size);
    if (hdl && fclose(hdl)) ok = 0;
    if (ucf && fclose(ucf)) ok = 0;
    if (ok && !ise_speed(device, path, target, part, sizeof(part))) {
        snprintf(error, size, "%s: ISE needs a speed grade; name the part as in -d XC9536-15-PC44",
                 target);
        ok = 0;
    }
    const char *terminate = !ok || !strstr(target, "xl") || keeper < 0 ? "" :
                            keeper ? " -terminate keeper" : " -terminate float";
    if (ok) {
        snprintf(text, sizeof(text), "%s work \"%s\"\n", vhdl ? "vhdl" : "verilog", source);
        ok = write_file(file[PRJ], text);
    }
    if (ok) {
        snprintf(text, sizeof(text), "run\n-ifn recovered.prj\n-ifmt mixed\n-ofn recovered\n"
                 "-ofmt NGC\n-p %s\n-top recovered\n", part);
        ok = write_file(file[XST], text);
    }
    if (ok) {
        snprintf(text, sizeof(text),
                 "#!/bin/sh\n# Rebuild the recovered %s design with Xilinx ISE.\nset -e\n"
                 "xst -ifn recovered.xst -ofn recovered.syr\n"
                 "ngdbuild -p %s -aul -uc recovered.ucf recovered.ngc recovered.ngd\n"
                 "cpldfit -p %s -keepio%s recovered.ngd\n"
                 "hprep6 -i recovered.vm6\n", target, part, part, terminate);
        ok = write_file(file[BUILD], text);
    }
    if (ok) {
        snprintf(text, sizeof(text),
                 "{\n  \"device\": \"%s\",\n  \"part\": \"%s\",\n  \"source\": \"%s\",\n"
                 "  \"constraints\": \"recovered.ucf\",\n  \"profile\": \"native\",\n"
                 "  \"tool\": \"Xilinx ISE\",\n  \"command\": \"sh build.sh\",\n"
                 "  \"output\": \"recovered.jed\",\n"
                 "  \"preserved\": [\"digital logic\", \"register power-up states\", \"pin assignments\"%s],\n"
                 "  \"warnings\": [\"Macrocell placement, slew rate, power mode, user code and "
                 "security are not preserved\"],\n"
                 "  \"validation\": \"decoded only, fit and compare before programming\"\n}\n",
                 target, part, source, *terminate ? ", \"input termination\"" : "");
        ok = write_file(file[REPORT], text);
    }
    if (ok) ok = publish(stage, dest);
    if (!ok) {
        if (!*error) snprintf(error, size, "cannot write or exclusively publish project %s", dest);
        for (int i = 0; i < NFILES; i++) unlink(file[i]);
        rmdir(stage);
    }
    return ok;
}
