/* SPDX-License-Identifier: BSD-2-Clause
 * Filesystem operations for GHDL in Emscripten's private virtual filesystem.
 */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE 1
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

int fusecraft_fs_open(const char *path, int writing)
{
    return open(path, writing ? O_WRONLY | O_CREAT | O_TRUNC : O_RDONLY,
                0666);
}

int fusecraft_fs_close(int fd)
{
    return close(fd);
}

int fusecraft_fs_length(int fd)
{
    struct stat info;
    if (fstat(fd, &info) || info.st_size < 0 || info.st_size > INT_MAX)
        return -1;
    return (int)info.st_size;
}

int fusecraft_fs_read(int fd, void *buffer, unsigned length)
{
    unsigned char *cursor = buffer;
    if (!length) return read(fd, buffer, 0) < 0 ? -1 : 0;
    while (length) {
        ssize_t count = read(fd, cursor, length);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return -1;
        cursor += count;
        length -= (unsigned)count;
    }
    return 0;
}

int fusecraft_fs_write(int fd, const void *buffer, unsigned length)
{
    const unsigned char *cursor = buffer;
    if (!length) return write(fd, buffer, 0) < 0 ? -1 : 0;
    while (length) {
        ssize_t count = write(fd, cursor, length);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return -1;
        cursor += count;
        length -= (unsigned)count;
    }
    return 0;
}

int fusecraft_fs_kind(const char *path, int kind)
{
    struct stat info;
    if (stat(path, &info)) return 0;
    switch (kind) {
    case 0: return S_ISREG(info.st_mode);
    case 1: return S_ISDIR(info.st_mode);
    case 2: return S_ISREG(info.st_mode) && (info.st_mode & 0111) &&
                   access(path, X_OK) == 0;
    default: return 0;
    }
}

int64_t fusecraft_fs_mtime(const char *path)
{
    struct stat info;
    if (stat(path, &info)) return INT64_MIN;
#ifdef __APPLE__
    return (int64_t)info.st_mtimespec.tv_sec * 1000 +
           info.st_mtimespec.tv_nsec / 1000000;
#else
    return (int64_t)info.st_mtim.tv_sec * 1000 +
           info.st_mtim.tv_nsec / 1000000;
#endif
}

char *fusecraft_fs_getcwd(void)
{
    return getcwd(NULL, 0);
}

void fusecraft_fs_free(void *pointer)
{
    free(pointer);
}

int fusecraft_fs_delete(const char *path)
{
    return unlink(path);
}

int fusecraft_fs_rename(const char *before, const char *after)
{
    return rename(before, after);
}

int fusecraft_fs_now(int *year, int *month, int *day, int *seconds, int *ms)
{
    struct timeval now;
    if (gettimeofday(&now, NULL)) return -1;
    time_t stamp = now.tv_sec;
    int fraction = (int)(now.tv_usec / 1000);
    const char *epoch = getenv("SOURCE_DATE_EPOCH");
    if (epoch && *epoch) {
        char *end;
        errno = 0;
        double value = strtod(epoch, &end);
        /* Keep the public Ada calendar's 1970..2399 contract. */
        if (!errno && !*end && isfinite(value) &&
            value >= 0 && value < 13569465600.0) {
            stamp = (time_t)value;
            fraction = (int)((value - (double)stamp) * 1000);
            if (fraction > 999) fraction = 999;
        }
    }
    struct tm utc;
    if (!gmtime_r(&stamp, &utc) || utc.tm_year < 70 || utc.tm_year > 499)
        return -1;
    *year = utc.tm_year + 1900;
    *month = utc.tm_mon + 1;
    *day = utc.tm_mday;
    *seconds = (utc.tm_hour * 60 + utc.tm_min) * 60 + utc.tm_sec;
    *ms = fraction;
    return 0;
}

char *fusecraft_fs_locate(const char *command)
{
    if (!*command) return NULL;
    if (strchr(command, '/'))
        return fusecraft_fs_kind(command, 2) ? strdup(command) : NULL;
    const char *path = getenv("PATH");
    if (!path) return NULL;
    for (;;) {
        const char *end = strchr(path, ':');
        size_t length = end ? (size_t)(end - path) : strlen(path);
        size_t needed = length + strlen(command) + 2;
        char *candidate = malloc(needed);
        if (!candidate) return NULL;
        if (length) snprintf(candidate, needed, "%.*s/%s", (int)length,
                             path, command);
        else snprintf(candidate, needed, "%s", command);
        if (fusecraft_fs_kind(candidate, 2)) return candidate;
        free(candidate);
        if (!end) return NULL;
        path = end + 1;
    }
}
