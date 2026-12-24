/*
 * fusecraft_embed.h - how fusecraft embeds the Espresso sources in this directory.
 *
 * The files under espresso/ are compiled unchanged as one translation unit
 * (fusecraft_embed.c).  This header is included in front of espresso.h by that
 * unit and by the code that calls the library (src/cupl/minimize_espresso.c,
 * src/xc95fit/xc95_esp.c):
 *
 *   - fusecraft_rename.h gives every external symbol of the library the
 *     prefix fusecraft_esp_, so that names like cube, expand or verify cannot
 *     collide with the rest of the program;
 *   - malloc/realloc/free are routed to a small tracking allocator, so that
 *     everything the library allocated can be released after a call even
 *     when it stopped in the middle;
 *   - exit() and abort(), which the library calls on internal errors
 *     (fatal() in cvrmisc.c, fail() in mincov.c, assert), return control to
 *     fusecraft_esp_run() instead of ending the process.
 *
 * This file is part of FuseCraft, not of Espresso.
 */
#ifndef FUSECRAFT_ESPRESSO_EMBED_H
#define FUSECRAFT_ESPRESSO_EMBED_H

/* everything port.h includes, before the names below become macros */
#include <stdio.h>
#include <ctype.h>
#include <sys/types.h>
#include <math.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <limits.h>
#include <stddef.h>

#include "fusecraft_rename.h"

enum {
    FUSECRAFT_ESP_OK = 0,
    FUSECRAFT_ESP_FATAL = 1,      /* the library called exit() */
    FUSECRAFT_ESP_NO_MEMORY = 2,  /* an allocation failed */
    FUSECRAFT_ESP_ABORT = 3       /* the library called abort() */
};

/* Run body(arg).  Returns FUSECRAFT_ESP_OK, or the reason why the library
 * gave up; in that case body did not return.  Not reentrant: one call at a
 * time (the library keeps its state in global variables). */
int fusecraft_esp_run(void (*body)(void *arg), void *arg);

/* Called from the allocator now and then, so that the caller can show that
 * the program is still working.  NULL for none. */
void fusecraft_esp_set_tick(void (*tick)(void));

/* Blocks the library currently holds. */
long fusecraft_esp_live_blocks(void);

/* Release every block the library still holds and put its static state
 * (cube structure, free lists, the reduce ordering switch) back to what it
 * is when the program starts. */
void fusecraft_esp_teardown(void);

void *fusecraft_esp_malloc(size_t size);
void *fusecraft_esp_realloc(void *block, size_t size);
void fusecraft_esp_free(void *block);
void fusecraft_esp_exit(int status);
void fusecraft_esp_abort(void);

#define malloc(size) fusecraft_esp_malloc(size)
#define realloc(block, size) fusecraft_esp_realloc(block, size)
#define free(block) fusecraft_esp_free(block)
#define exit(status) fusecraft_esp_exit(status)
#define abort() fusecraft_esp_abort()

#endif
