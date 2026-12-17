/* SPDX-License-Identifier: BSD-2-Clause
 * Device options of a fuse map: the list that jedsim --options prints
 * and that a project compares after the refit.
 */
#include "sim_export.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

int sim_option_add(sim_options_t *o, const char *key, const char *format, ...)
{
    if (o->count == o->capacity) {
        unsigned capacity = o->capacity ? 2 * o->capacity : 32;
        sim_option_t *grown = realloc(o->items, capacity * sizeof(*grown));
        if (!grown) return 0;
        o->items = grown;
        o->capacity = capacity;
    }
    sim_option_t *item = &o->items[o->count++];
    va_list args;
    memset(item, 0, sizeof(*item));
    snprintf(item->key, sizeof(item->key), "%s", key);
    va_start(args, format);
    vsnprintf(item->value, sizeof(item->value), format, args);
    va_end(args);
    return 1;
}

sim_option_t *sim_option_find(sim_options_t *o, const char *key)
{
    for (unsigned i = 0; i < o->count; i++)
        if (!strcmp(o->items[i].key, key)) return &o->items[i];
    return NULL;
}

void sim_options_free(sim_options_t *o)
{
    free(o->items);
    memset(o, 0, sizeof(*o));
}

int sim_print_options(FILE *out, const sim_options_t *o)
{
    for (unsigned i = 0; i < o->count; i++)
        fprintf(out, "%s %s\n", o->items[i].key, o->items[i].value);
    return !ferror(out);
}
