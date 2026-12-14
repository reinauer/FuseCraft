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

int lincupl_fs_open(const char *, int);
int lincupl_fs_close(int);
int lincupl_fs_length(int);
int lincupl_fs_read(int, void *, unsigned);
int lincupl_fs_write(int, const void *, unsigned);
int lincupl_fs_kind(const char *, int);
int64_t lincupl_fs_mtime(const char *);
char *lincupl_fs_getcwd(void);
void lincupl_fs_free(void *);
int lincupl_fs_delete(const char *);
int lincupl_fs_rename(const char *, const char *);
int lincupl_fs_now(int *, int *, int *, int *, int *);
char *lincupl_fs_locate(const char *);

int main(void)
{
    char directory[] = "/tmp/lincupl-ghdl-fs-XXXXXX";
    assert(mkdtemp(directory));
    char before[256], after[256];
    assert(snprintf(before, sizeof(before), "%s/quoted \"file's\".bin",
                    directory) < (int)sizeof(before));
    assert(snprintf(after, sizeof(after), "%s/runtime", directory) <
           (int)sizeof(after));
    assert(lincupl_fs_kind(directory, 1));
    assert(!lincupl_fs_kind(directory, 0));
    assert(!lincupl_fs_kind(before, 0));
    assert(lincupl_fs_mtime(before) == INT64_MIN);
    assert(lincupl_fs_open(before, 0) == -1);
    assert(lincupl_fs_delete(before) == -1);
    const unsigned char bytes[] = {0, 1, 127, 255};
    int fd = lincupl_fs_open(before, 1);
    assert(fd >= 0);
    assert(!lincupl_fs_write(fd, bytes, sizeof(bytes)));
    assert(lincupl_fs_length(fd) == (int)sizeof(bytes));
    assert(!lincupl_fs_close(fd));
    assert(lincupl_fs_kind(before, 0));
    assert(!lincupl_fs_kind(before, 2));
    assert(lincupl_fs_mtime(before) != INT64_MIN);
    fd = lincupl_fs_open(before, 0);
    assert(fd >= 0);
    unsigned char result[sizeof(bytes)];
    assert(!lincupl_fs_read(fd, result, sizeof(result)));
    assert(!memcmp(bytes, result, sizeof(bytes)));
    assert(lincupl_fs_read(fd, result, 1) == -1);
    assert(!lincupl_fs_close(fd));
    assert(lincupl_fs_read(-1, result, 0) == -1);
    assert(lincupl_fs_write(-1, result, 0) == -1);
    assert(lincupl_fs_length(-1) == -1);
    assert(!lincupl_fs_rename(before, after));
    assert(!lincupl_fs_kind(before, 0));
    assert(lincupl_fs_kind(after, 0));
    assert(chmod(after, 0755) == 0);
    assert(lincupl_fs_kind(after, 2));
    assert(setenv("PATH", directory, 1) == 0);
    char *found = lincupl_fs_locate("runtime");
    assert(found && !strcmp(found, after));
    lincupl_fs_free(found);
    assert(!lincupl_fs_locate("missing"));
    char *cwd = lincupl_fs_getcwd();
    assert(cwd && cwd[0] == '/');
    lincupl_fs_free(cwd);
    int year, month, day, seconds, ms;
    assert(setenv("SOURCE_DATE_EPOCH", "946684800.125", 1) == 0);
    assert(!lincupl_fs_now(&year, &month, &day, &seconds, &ms));
    assert(year == 2000 && month == 1 && day == 1 && seconds == 0 && ms == 125);
    assert(setenv("SOURCE_DATE_EPOCH", "nan", 1) == 0);
    assert(!lincupl_fs_now(&year, &month, &day, &seconds, &ms));
    assert(year > 1970 && year <= 2399 && month >= 1 && month <= 12);
    assert(day >= 1 && day <= 31 && seconds >= 0 && seconds <= 86400);
    assert(ms >= 0 && ms <= 999);
    assert(!lincupl_fs_delete(after));
    assert(!lincupl_fs_kind(after, 0));
    assert(rmdir(directory) == 0);
    puts("GHDL filesystem bridge checks passed");
    return 0;
}
