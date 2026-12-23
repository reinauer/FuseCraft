/*
 * env.c - environment variables of FuseCraft and their LinCUPL names
 */
#include "env.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ENV_PREFIX "FUSECRAFT_"
#define ENV_LEGACY_PREFIX "LINCUPL_"
#define ENV_MAX_WARNED 16

const char *fusecraft_getenv(const char *name)
{
    static char warned[ENV_MAX_WARNED][64];
    static int warned_count;
    const size_t prefix = sizeof(ENV_PREFIX) - 1;
    char legacy[64];
    const char *value;
    int i;

    if (name == NULL) return NULL;
    value = getenv(name);
    if (value != NULL || strncmp(name, ENV_PREFIX, prefix) != 0) return value;
    i = snprintf(legacy, sizeof(legacy), ENV_LEGACY_PREFIX "%s", name + prefix);
    if (i < 0 || (size_t)i >= sizeof(legacy)) return NULL;
    value = getenv(legacy);
    if (value == NULL) return NULL;
    for (i = 0; i < warned_count; i++) {
        if (strcmp(warned[i], name) == 0) return value;
    }
    fprintf(stderr, "warning: %s is deprecated; set %s instead\n", legacy, name);
    if (warned_count < ENV_MAX_WARNED) {
        snprintf(warned[warned_count], sizeof(warned[0]), "%s", name);
        warned_count++;
    }
    return value;
}
