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
    eq_label_t *aliases = NULL;
    if (!sim_load_export(NULL, path, library, device, flags | SIM_EXPORT_PROJECT,
                         &e, pins, &aliases, error, size)) return 0;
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
    ok = file && print_labeled_equations(file, &e, SIM_EQ_PLD, aliases);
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
    free(aliases);
    sim_equations_free(&e);
    return ok;
}
