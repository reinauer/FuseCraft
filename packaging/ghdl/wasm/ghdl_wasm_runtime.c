/* SPDX-License-Identifier: BSD-2-Clause */
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

const int __gnat_constant_eof = EOF;
const int __gnat_constant_iofbf = _IOFBF;
const int __gnat_constant_iolbf = _IOLBF;
const int __gnat_constant_ionbf = _IONBF;
const int __gnat_constant_seek_cur = SEEK_CUR;
const int __gnat_constant_seek_end = SEEK_END;
const int __gnat_constant_seek_set = SEEK_SET;
const int __gnat_constant_l_tmpnam = L_tmpnam;

FILE *__gnat_constant_stdin(void) { return stdin; }
FILE *__gnat_constant_stdout(void) { return stdout; }
FILE *__gnat_constant_stderr(void) { return stderr; }
int __gnat_feof(FILE *stream) { return feof(stream); }
int __gnat_ferror(FILE *stream) { return ferror(stream); }
int __gnat_fileno(FILE *stream) { return fileno(stream); }
FILE *__gnat_fopen(const char *path, const char *mode, int encoding) {
    /* All browser paths are UTF-8, as in GNAT's POSIX implementation. */
    (void)encoding;
    return fopen(path, mode);
}
FILE *__gnat_freopen(const char *path, const char *mode, FILE *stream, int encoding) {
    (void)encoding;
    return freopen(path, mode, stream);
}
int __gnat_unlink(const char *path, int encoding) {
    (void)encoding;
    return unlink(path);
}
int __gnat_file_exists(const char *path) {
    struct stat info;
    return stat(path, &info) == 0;
}
int __gnat_is_regular_file_fd(int fd) {
    struct stat info;
    return fstat(fd, &info) == 0 && S_ISREG(info.st_mode);
}
void __gnat_put_int(int value) { fprintf(stdout, "%d", value); }
void __gnat_put_char(char value) { fputc(value, stdout); }
void __gnat_put_string(const char *value, int length) {
    if (length > 0) fwrite(value, 1, (size_t)length, stdout);
}

/* Each failed invocation owns a fresh module; no partial outputs are returned. */
_Noreturn void __gnat_last_chance_handler(const char *message, int line) {
    if (line > 0)
        fprintf(stderr, "%.*s:%d: GHDL runtime error\n", 512, message, line);
    else
        fputs("GHDL could not complete this synthesis invocation\n", stderr);
    fflush(NULL);
#ifdef __EMSCRIPTEN__
    emscripten_force_exit(1);
#else
    exit(1);
#endif
}
