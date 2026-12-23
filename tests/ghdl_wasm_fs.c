/* SPDX-License-Identifier: BSD-2-Clause */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE 1
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int fusecraft_fs_open(const char *, int);
int fusecraft_fs_close(int);
int fusecraft_fs_length(int);
int fusecraft_fs_read(int, void *, unsigned);
int fusecraft_fs_write(int, const void *, unsigned);
int fusecraft_fs_kind(const char *, int);
int64_t fusecraft_fs_mtime(const char *);
char *fusecraft_fs_getcwd(void);
void fusecraft_fs_free(void *);
int fusecraft_fs_delete(const char *);
int fusecraft_fs_rename(const char *, const char *);
int fusecraft_fs_now(int *, int *, int *, int *, int *);
char *fusecraft_fs_locate(const char *);

int main(void)
{
    char directory[] = "/tmp/fusecraft-ghdl-fs-XXXXXX";
    assert(mkdtemp(directory));
    char before[256], after[256];
    assert(snprintf(before, sizeof(before), "%s/quoted \"file's\".bin",
                    directory) < (int)sizeof(before));
    assert(snprintf(after, sizeof(after), "%s/runtime", directory) <
           (int)sizeof(after));
    assert(fusecraft_fs_kind(directory, 1));
    assert(!fusecraft_fs_kind(directory, 0));
    assert(!fusecraft_fs_kind(before, 0));
    assert(fusecraft_fs_mtime(before) == INT64_MIN);
    assert(fusecraft_fs_open(before, 0) == -1);
    assert(fusecraft_fs_delete(before) == -1);
    const unsigned char bytes[] = {0, 1, 127, 255};
    int fd = fusecraft_fs_open(before, 1);
    assert(fd >= 0);
    assert(!fusecraft_fs_write(fd, bytes, sizeof(bytes)));
    assert(fusecraft_fs_length(fd) == (int)sizeof(bytes));
    assert(!fusecraft_fs_close(fd));
    assert(fusecraft_fs_kind(before, 0));
    assert(!fusecraft_fs_kind(before, 2));
    assert(fusecraft_fs_mtime(before) != INT64_MIN);
    fd = fusecraft_fs_open(before, 0);
    assert(fd >= 0);
    unsigned char result[sizeof(bytes)];
    assert(!fusecraft_fs_read(fd, result, sizeof(result)));
    assert(!memcmp(bytes, result, sizeof(bytes)));
    assert(fusecraft_fs_read(fd, result, 1) == -1);
    assert(!fusecraft_fs_close(fd));
    assert(fusecraft_fs_read(-1, result, 0) == -1);
    assert(fusecraft_fs_write(-1, result, 0) == -1);
    assert(fusecraft_fs_length(-1) == -1);
    assert(!fusecraft_fs_rename(before, after));
    assert(!fusecraft_fs_kind(before, 0));
    assert(fusecraft_fs_kind(after, 0));
    assert(chmod(after, 0755) == 0);
    assert(fusecraft_fs_kind(after, 2));
    assert(setenv("PATH", directory, 1) == 0);
    char *found = fusecraft_fs_locate("runtime");
    assert(found && !strcmp(found, after));
    fusecraft_fs_free(found);
    assert(!fusecraft_fs_locate("missing"));
    char *cwd = fusecraft_fs_getcwd();
    assert(cwd && cwd[0] == '/');
    fusecraft_fs_free(cwd);
    int year, month, day, seconds, ms;
    assert(setenv("SOURCE_DATE_EPOCH", "946684800.125", 1) == 0);
    assert(!fusecraft_fs_now(&year, &month, &day, &seconds, &ms));
    assert(year == 2000 && month == 1 && day == 1 && seconds == 0 && ms == 125);
    assert(setenv("SOURCE_DATE_EPOCH", "nan", 1) == 0);
    assert(!fusecraft_fs_now(&year, &month, &day, &seconds, &ms));
    assert(year > 1970 && year <= 2399 && month >= 1 && month <= 12);
    assert(day >= 1 && day <= 31 && seconds >= 0 && seconds <= 86400);
    assert(ms >= 0 && ms <= 999);
    assert(!fusecraft_fs_delete(after));
    assert(!fusecraft_fs_kind(after, 0));
    assert(rmdir(directory) == 0);
    puts("GHDL filesystem bridge checks passed");
    return 0;
}
