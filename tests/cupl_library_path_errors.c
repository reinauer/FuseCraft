/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * The minimize and fuse-map phases name the device library they were given
 * when it cannot be opened or is not a device library, not WinCUPL's
 * "cupl.dl".  The library comes from -u, LIBCUPL or the default fusecraft.dl.
 *
 * usage: cupl_library_path_errors_test
 */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif
#include "platform.h"
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cfile.h"
#include "cupl_phases.h"

static void fail(const char *name, const char *message, const char *output)
{
    fprintf(stderr, "%s: %s\n", name, message);
    if (output != NULL) {
        fprintf(stderr, "output:\n%s\n", output);
    }
    exit(1);
}

static void put16(uint8_t *p, unsigned v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)(v >> 8);
}

/* CM123456 with one design of one symbol: enough for the minimizer to get
 * to the device library */
static void write_cm(void)
{
    uint8_t header[CF_HEADER_SIZE] = { 0 };
    uint8_t symbol[CF_SYMBOL_SIZE] = { 0 };
    FILE *fp = fopen("CM123456", "wb");
    if (fp == NULL) {
        fail("setup", "cannot create CM123456", NULL);
    }
    put16(header + CF_HDR_MAGIC, CF_MAGIC_CM);
    put16(header + CF_HDR_SYMBOLS, 1);
    header[CF_HDR_FORMAT] = 'x';
    memcpy(header + CF_HDR_DESIGN, "t", 2);
    memcpy(header + CF_HDR_DEVICE, "g22v10", 7);
    memcpy(symbol, "a", 2);
    int ok = fwrite(header, sizeof(header), 1, fp) == 1 && fwrite(symbol, sizeof(symbol), 1, fp) == 1;
    if (fclose(fp) != 0 || !ok) {
        fail("setup", "cannot write CM123456", NULL);
    }
}

static void write_text(const char *path, const char *text)
{
    FILE *fp = fopen(path, "wb");
    if (fp == NULL || fputs(text, fp) < 0 || fclose(fp) != 0) {
        fail("setup", "cannot write a file", path);
    }
}

/* Run one phase with stdout sent to a file; return what it printed. */
static char *run_captured(const char *name, int phase, const char *library)
{
    char *args[] = { "cupl", "x", (char *)library, "123456", "", "t", "", NULL };
    static char buf[8192];
    int saved, fd, rc;
    FILE *fp;
    size_t n;

    fflush(stdout);
    saved = dup(STDOUT_FILENO);
    fd = open("phase.out", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (saved < 0 || fd < 0 || dup2(fd, STDOUT_FILENO) < 0) {
        fail(name, "cannot redirect stdout", NULL);
    }
    close(fd);
    if (phase == 'm') {
        write_cm();
        rc = minimize_run(7, args);
    } else {
        rc = fusemap_run(7, args, 0);
    }
    fflush(stdout);
    dup2(saved, STDOUT_FILENO);
    close(saved);

    fp = fopen("phase.out", "rb");
    if (fp == NULL) {
        fail(name, "cannot read the phase output", NULL);
    }
    n = fread(buf, 1, sizeof(buf) - 1, fp);
    buf[n] = '\0';
    fclose(fp);
    remove("phase.out");
    if (rc == 0) {
        fail(name, "the phase accepted a missing or damaged library", buf);
    }
    return buf;
}

static void expect_named(const char *name, int phase, const char *library)
{
    const char *out = run_captured(name, phase, library);
    if (strstr(out, library) == NULL) {
        fail(name, "the error does not name the library given", out);
    }
    if (strstr(out, "cupl.dl") != NULL) {
        fail(name, "the error names cupl.dl instead of the library given", out);
    }
}

int main(void)
{
    char dir[] = "/tmp/cupl-library-path-XXXXXX";
    char missing[sizeof(dir) + 32];
    char damaged[sizeof(dir) + 32];

    if (mkdtemp(dir) == NULL || chdir(dir) != 0) {
        fail("setup", "cannot create a work directory", NULL);
    }
    snprintf(missing, sizeof(missing), "%s/no-such/custom.dl", dir);
    snprintf(damaged, sizeof(damaged), "%s/damaged.dl", dir);
    write_text(damaged, "not a device library\n");

    expect_named("minimize-missing", 'm', missing);
    expect_named("minimize-damaged", 'm', damaged);
    expect_named("fusemap-missing", 'f', missing);
    expect_named("fusemap-damaged", 'f', damaged);

    remove(damaged);
    remove("CM123456");
    remove("CC123456");
    if (chdir("/") != 0 || rmdir(dir) != 0) {
        fail("cleanup", "cannot remove the work directory", NULL);
    }
    puts("PASS: minimize and fusemap name the device library they cannot use");
    return 0;
}
