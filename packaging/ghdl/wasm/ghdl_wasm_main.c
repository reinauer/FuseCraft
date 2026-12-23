/* SPDX-License-Identifier: BSD-2-Clause */
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int saved_argc, saved_status;
static char **saved_argv;
extern void ghdlwasm_init(void);
extern void _ada_fusecraft_ghdl(void *static_link);

int fusecraft_arg_count(void) { return saved_argc - 1; }
int fusecraft_arg_length(int index) { return (int)strlen(saved_argv[index]); }
void fusecraft_arg_copy(int index, char *buffer) {
    memcpy(buffer, saved_argv[index], strlen(saved_argv[index]));
}
void fusecraft_exit_status(int status) { saved_status = status; }
int fusecraft_ghdl_run(int argc, char **argv) {
    saved_argc = argc;
    saved_argv = argv;
    saved_status = 0;
    ghdlwasm_init();
    _ada_fusecraft_ghdl(NULL);
    fflush(NULL);
    return saved_status;
}

static char cwd[PATH_MAX];
int fusecraft_cwd_length(void) {
    return getcwd(cwd, sizeof(cwd)) ? (int)strlen(cwd) : -1;
}
void fusecraft_cwd_copy(char *buffer) { memcpy(buffer, cwd, strlen(cwd)); }

struct directory_search {
    DIR *directory;
    char *path, *pattern;
    const char *name;
    int mask;
};
void *fusecraft_dir_open(const char *path, const char *pattern, int mask) {
    struct directory_search *search = calloc(1, sizeof(*search));
    if (!search) return NULL;
    search->directory = opendir(path);
    search->path = strdup(path);
    search->pattern = strdup(pattern);
    search->mask = mask;
    if (!search->directory || !search->path || !search->pattern) {
        if (search->directory) closedir(search->directory);
        free(search->path); free(search->pattern); free(search);
        return NULL;
    }
    return search;
}
int fusecraft_dir_next(struct directory_search *search) {
    struct dirent *entry;
    for (;;) {
        errno = 0;
        entry = readdir(search->directory);
        if (!entry) return errno ? -2 : -1;
        if (fnmatch(search->pattern, entry->d_name, 0)) continue;
        size_t length = strlen(search->path) + strlen(entry->d_name) + 2;
        char *path = malloc(length);
        if (!path) return -2;
        strcpy(path, search->path); strcat(path, "/"); strcat(path, entry->d_name);
        struct stat info;
        int result = stat(path, &info);
        free(path);
        if (result) return -2;
        int mask = S_ISDIR(info.st_mode) ? 1 : S_ISREG(info.st_mode) ? 2 : 4;
        if (!(search->mask & mask)) continue;
        search->name = entry->d_name;
        return (int)strlen(search->name);
    }
}
void fusecraft_dir_copy(struct directory_search *search, char *buffer) {
    memcpy(buffer, search->name, strlen(search->name));
}
void fusecraft_dir_close(struct directory_search *search) {
    closedir(search->directory);
    free(search->path); free(search->pattern); free(search);
}
