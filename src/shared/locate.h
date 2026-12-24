/*
 * locate.h - file names and data files
 *
 * Helpers shared by the driver, the kernel and the phases: slash
 * normalization, case-insensitive lookup and fopen(), the directory of the
 * running executable, and the search for the device library (.dl).
 */
#ifndef FUSECRAFT_LOCATE_H
#define FUSECRAFT_LOCATE_H

#include <limits.h>
#include <stddef.h>
#include <stdio.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Copy a path, turning every backslash into a slash. */
void fusecraft_normalize_slashes(const char *in_path, char *out_path, size_t out_sz);

/* 1 if path names an existing regular file / directory. */
int fusecraft_is_reg_file(const char *path);
int fusecraft_is_dir(const char *path);

/*
 * Resolve `raw_path` case-insensitively component-by-component on POSIX
 * filesystems so designs and data files whose names differ in case from the
 * names used to refer to them (`TTL.M`, `ttl.m`, `FIT1500.M`, `Join2500.si`,
 * `Atmel.dl`) work identically on Linux and macOS.
 * Returns 0 on match (writing matched path to `resolved`), -1 if not found
 * (writing slash-normalized `raw_path` to `resolved`).
 */
int fusecraft_resolve_ci_path(const char *raw_path, char *resolved, size_t resolved_sz);

/*
 * Portable fopen wrapper:
 * - Drops the 't' (text) mode letter ("rt" -> "r", "wt" -> "w").
 * - Normalizes backslashes to forward slashes.
 * - Falls back to case-insensitive path resolution when opening existing files.
 * - For write/create modes where parent directories have different casing on
 *   Linux, resolves the parent directory case-insensitively.
 */
FILE *fusecraft_fopen_ci(const char *raw_path, const char *raw_mode);

/* Move the file `from` to `to`, replacing a file `to` that exists.
 * Returns 0 on success, -1 with errno set otherwise. */
int fusecraft_replace_file(const char *from, const char *to);

/* Warn about a leftover temporary output without replacing the original error. */
void fusecraft_discard_temp(const char *path, FILE *errors);

/* Path of the running executable (symbolic links resolved where the system
 * allows); 0 if it cannot be determined. */
int fusecraft_get_exe_path(char *path_out, size_t path_sz);

/* Directory containing the running executable; 0 if it
 * cannot be determined. */
int fusecraft_get_exe_dir(char *dir_out, size_t dir_sz);

/*
 * Resolve an explicit library path (e.g. from `-u <lib>` or `LIBCUPL=<lib>`)
 * case-insensitively on POSIX filesystems. Supports either a `.dl` file path
 * (e.g. `/path/to/atmel.dl` -> `/path/to/Atmel.dl`) or a directory containing
 * `fusecraft.dl`, else `lincupl.dl`, `Atmel.dl` or `cupl.dl`. If not found on disk, preserves slash-normalized
 * `raw_lib` so error diagnostics report the caller's path verbatim.
 */
int fusecraft_resolve_explicit_dl(const char *raw_lib, char *out, size_t out_sz);

/*
 * Locate the default CUPL device library (.dl) on the host system:
 *   1. LIBCUPL environment variable (file path or directory)
 *   2. FUSECRAFT_SHARE environment variable (directory or file path)
 *   3. Relative to executable path (../share/fusecraft, share/fusecraft,
 *      ../../share/fusecraft, ../Shared)
 *   4. Relative to working directory (., ../share/fusecraft, share/fusecraft,
 *      ../../share/fusecraft, ../Shared)
 *   5. The installed data directory (FUSECRAFT_DATADIR, from CMake), then the
 *      standard system share prefixes (/usr/local/share/fusecraft, /usr/share/fusecraft)
 *   6. The same places with share/lincupl, where LinCUPL 2.x installed them
 * Steps 2 to 6 look for fusecraft.dl, and in each directory without it for
 * lincupl.dl (its name in LinCUPL); WinCUPL's Atmel.dl and
 * cupl.dl are used when named with LIBCUPL or -u.
 * Returns 1 when an existing library (or explicit LIBCUPL) is found, 0 otherwise.
 */
int fusecraft_find_default_dl(char *out, size_t out_sz);

/*
 * Keep the source name short for the phases: when na[5] contains a directory
 * prefix and is >= 80 chars, save CWD, absolutize na[2] (and na[1] if
 * active), chdir() into the resolved source directory, and rewrite na[5] to
 * its basename.  Returns 1 if the directory was changed; the caller changes
 * back to saved_cwd when the phases are done.
 */
int fusecraft_enter_long_source_dir(const char **src_io, const char **lib_io, const char **work_io,
                                  char *saved_cwd, size_t saved_cwd_sz,
                                  char *abs_lib_buf, size_t abs_lib_sz,
                                  char *abs_work_buf, size_t abs_work_sz,
                                  char *short_src_buf, size_t short_src_sz);

#ifdef __cplusplus
}
#endif

#endif /* FUSECRAFT_LOCATE_H */
