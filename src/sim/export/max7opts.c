/* SPDX-License-Identifier: BSD-2-Clause
 * Device options of a MAX 7000 programming file: JTAG, user code, and
 * the slew rate, open drain and turbo bit of every output pin. The
 * layout is the one max7fit writes (src/max7fit/max7_cfg.c) and the
 * MAX 7000 reader decodes: five product terms of 88 bits per cell, the
 * cell settings, the PIA and global enables, the pad bits, then 27, 36
 * or 46 device bits.
 *
 * sim_max7_complement writes registers that power up high for cupl.
 */
#include "graph.h"
#include "sim_export.h"
#include "sim_equations.h"
#include "max7.h"
#include "pof.h"
#include <stdlib.h>
#include <string.h>

static int output_pin(const sim_equations_t *e, unsigned pin)
{
    for (unsigned i = 0; i < e->nsignals; i++)
        if (e->signals[i].pin == pin && (e->signals[i].role == SIM_EQ_OUTPUT ||
                                         e->signals[i].role == SIM_EQ_REGISTERED)) return 1;
    return 0;
}

int sim_max7_options(sim_options_t *o, const char *path, const sim_equations_t *e)
{
    FILE *fp = fopen(path, "rb");
    jed_map_t map;
    pof_info_t info;
    char why[128];
    memset(&map, 0, sizeof(map));
    if (!fp) return 0;
    int ok = pof_read_stream(fp, &map, &info, why, sizeof(why));
    fclose(fp);
    if (!ok) return 0;
    const max7_part_t *d = max7_part(e->device);
    if (!d || map.nfuses != d->bits) {
        jed_free(&map);
        return 0;
    }
    const unsigned char *bits = map.fuses;
    int s = d->order[7] == 'S', b = d->order[7] == 'B';
    unsigned cell_width = s ? 13 : b ? 15 : 14, pad_width = (s ? 6u : b ? 12u : 7u) + (d->cells == 512);
    unsigned tail = s ? 27 : b ? 46 : 36, pads = 0;
    for (unsigned i = 0; i < d->cells; i++) pads += max7_bonded(d, i) != 0;
    unsigned first_pad = d->bits - tail - pad_width * pads, code_bits = s ? 16 : 32;
    unsigned long code = 0;
    for (unsigned k = 0; k < code_bits; k++) code |= (unsigned long)(bits[d->bits - code_bits + k] & 1) << k;
    ok = sim_option_add(o, "security", "%s", info.security ? "on" : "off") &&
         sim_option_add(o, "jtag", "%s", bits[d->bits - (s ? 17 : 33)] ? "on" : "off") &&
         sim_option_add(o, "user-code", s ? "0x%04lX" : "0x%08lX", code);
    for (unsigned i = 0, slot = 0; ok && i < d->cells; i++) {
        if (!max7_bonded(d, i)) continue;
        unsigned pin = d->pads->pin[slot];
        const unsigned char *pad = bits + first_pad + pad_width * slot++;
        if (!pin || !output_pin(e, pin)) continue;
        /* Slow slew: bit 3 on S, bit 0 on AE and B. Open drain: a clear
         * bit 5 on S, 2 on AE, 1 on B. Bit 11 of the cell setting turns
         * the turbo bit off. */
        int slow = s ? pad[3] : pad[0], drain = !(s ? pad[5] : b ? pad[1] : pad[2]);
        int low = bits[d->cells * 440 + cell_width * i + 11];
        char key[40];
        snprintf(key, sizeof(key), "pin %u slew", pin);
        ok = sim_option_add(o, key, "%s", slow ? "slow" : "fast");
        snprintf(key, sizeof(key), "pin %u open-drain", pin);
        ok = ok && sim_option_add(o, key, "%s", drain ? "on" : "off");
        snprintf(key, sizeof(key), "pin %u power", pin);
        ok = ok && sim_option_add(o, key, "%s", low ? "low" : "standard");
    }
    jed_free(&map);
    return ok;
}

/* A MAX 7000 AE or B register that powers up high. A cupl register
 * starts low, and max7fit stores the complement of an active-low node,
 * which then starts high. So declare the node active low and write the
 * logic of its complement: the data inverted, every read inverted, and
 * reset and preset exchanged. A toggle input stays as it is. */
void sim_max7_complement(sim_equations_t *e)
{
    for (unsigned s = 0; s < e->nsignals; s++) {
        sim_eq_signal_t *sig = &e->signals[s];
        if (sig->initial != 1) continue;
        sig->initial = 0;
        sig->low ^= 1;
        for (unsigned i = 0; i < e->nequations; i++) {
            sim_eq_equation_t *eq = &e->equations[i];
            if (eq->signal == s) {
                if (!strcmp(eq->ext, "d") || !strcmp(eq->ext, "l") || !eq->ext[0]) eq->negated ^= 1;
                else if (!strcmp(eq->ext, "ar")) strcpy(eq->ext, "ap");
                else if (!strcmp(eq->ext, "ap")) strcpy(eq->ext, "ar");
            }
            for (unsigned g = 0; g < eq->ngroups; g++)
                for (unsigned t = 0; t < eq->group[g].nterms; t++)
                    for (unsigned k = 0; k < eq->group[g].terms[t].nliterals; k++)
                        if (eq->group[g].terms[t].literals[k].signal == s)
                            eq->group[g].terms[t].literals[k].negated ^= 1;
        }
    }
}
