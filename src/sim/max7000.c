/* SPDX-License-Identifier: BSD-2-Clause
 * MAX 7000 direct combinational readback. The POF begins with five
 * products per cell, then cell settings, the programmable interconnect
 * array (PIA), pad settings and device controls. Require a known idle
 * value for every unused resource, including unbonded macrocells.
 */
#include "max7000.h"
#include "equations.h"
#include "max7.h"
#include "sim.h"

void max7_devices(FILE *out)
{
    for (size_t i = 0; i < max7_count; i++) {
        const max7_part_t *p = max7_parts + i;
        fprintf(out, "%s\t%u\t%u\tdecode,step,export\n", p->name, p->pins, p->bits);
    }
}

void max7_ball(const char *device, unsigned pin, char *ball, size_t size)
{
    const max7_part_t *p = max7_part(device);
    if (!p || !strstr(p->name, "fbga") || !pin || pin > p->pins) return;
    unsigned width = p->pins == 100 ? 10 : 16;
    snprintf(ball, size, "%c%u", "ABCDEFGHJKLMNPRT"[(pin - 1) / width], 1 + (pin - 1) % width);
}

static void bad(const char *s) { fatal_error(ERR_JEDEC_DEVICE, s); }

typedef struct {
    sim_equations_t *e;
    const max7_part_t *d;
    const unsigned char *bits;
    unsigned cell_width, pad_width, pads, first_pad, pia;
    unsigned source[36], driver[16], pin[16];
    unsigned selections;
} array_t;

static unsigned field(const unsigned char *s, unsigned width)
{
    unsigned value = 0;
    for (unsigned k = 0; k < width; k++) value |= (unsigned)s[k] << k;
    return value;
}

static void route(array_t *a, unsigned offset, unsigned line, unsigned pin)
{
    if (!a->bits[a->pia + offset]) {
        a->selections++;
        a->source[line] = pin;
    }
}

static void layout(array_t *a)
{
    const max7_part_t *d = a->d;
    const max7_paths_t *p = d->paths;
    int s = d->order[7] == 'S', b = d->order[7] == 'B';
    a->cell_width = s ? 13 : b ? 15 : 14;
    a->pad_width = s ? 6 : b ? 12 : 7;
    a->pads = d->cells <= 64    ? d->cells
              : d->cells == 128 ? 96
              : d->cells == 160 ? 100
              : d->cells == 192 ? 120
                                : 160;
    a->pia = d->cells * (440 + a->cell_width);
    a->first_pad = d->bits - (s ? 27 : b ? 43 : 32) - a->pad_width * a->pads;
    for (unsigned j = 0; j < 3; j++) {
        a->driver[p->cell[j]] = 1 + p->pad[j];
        a->pin[p->cell[j]] = p->output[j];
        route(a, p->select[j] + (b ? 2 * j : 0), j, p->input[j]);
    }
    /* Additional paths through LC16 seen on the leaded S parts. */
    if (s && !strncmp(d->order + 8, "LC", 2) &&
        (d->cells == 32 || (d->pins == 84 && (d->cells == 64 || d->cells == 128)))) {
        a->driver[15] = d->cells == 128 ? 12 : 16;
        a->pin[15] = d->cells == 32 ? 21 : 4;
        if (d->cells == 32) {
            route(a, 78, 19, 5);
            route(a, 82, 20, 4);
        } else if (d->cells == 64) {
            route(a, 147, 18, 22);
            route(a, 164, 20, 21);
        } else {
            route(a, 273, 19, 12);
            if (a->bits[a->pia + 307] != a->bits[a->pia + 3941])
                bad("incomplete MAX 7000 PIA selection");
            route(a, 307, 21, 11);
            route(a, 3941, 21, 11);
        }
    }
    /* Each route above consumes a distinct active-low switch. */
    unsigned active = 0;
    for (unsigned i = a->pia; i < a->first_pad; i++) active += !a->bits[i];
    if (active != a->selections) bad("unverified MAX 7000 PIA or global route");
}

static unsigned port_signal(sim_equations_t *e, unsigned pin, int role)
{
    char name[16];
    snprintf(name, sizeof(name), "P%u", pin);
    return eq_signal(e, name, "", pin, role, 0, 0);
}

static void product(array_t *a, sim_eq_equation_t *q, const unsigned char *term)
{
    if (!memchr(term, 1, 88)) return;
    if (memchr(term + 72, 0, 16)) bad("unsupported MAX 7000 expander");
    sim_eq_literal_t lit[36];
    unsigned n = 0;
    for (unsigned j = 0; j < 36; j++) {
        unsigned pair = field(term + 2 * j, 2);
        if (pair == 3) continue;
        if (!pair || !a->source[j]) bad("invalid MAX 7000 product input");
        lit[n++] = (sim_eq_literal_t){port_signal(a->e, a->source[j], SIM_EQ_INPUT), pair == 1};
    }
    eq_add_term(a->e, q, 0, lit, n, 0);
}

int max7_decode(sim_equations_t *e, const char *part, const char *header, const unsigned char *bits,
                unsigned count)
{
    const max7_part_t *d = max7_part(header);
    if (!d || (*part && max7_part(part) != d) || count != d->bits)
        bad("MAX 7000 device or package mismatch");
    array_t a = {0};
    a.e = e;
    a.d = d;
    a.bits = bits;
    layout(&a);
    int s = d->order[7] == 'S';
    unsigned tail = s ? 27 : 36;
    for (unsigned j = 1; j <= tail; j++) {
        if (s && j == 26) continue;
        unsigned expected = j != tail && j != (s ? 17u : 33u);
        if (bits[count - j] != expected) bad("unsupported MAX 7000 global or JTAG setting");
    }
    e->npins = d->pins;
    snprintf(e->device, sizeof(e->device), "%s", d->name);
    unsigned char driven[160] = {0};
    unsigned outputs = 0;
    for (unsigned i = 0; i < d->cells; i++) {
        const unsigned char *row = bits + 440 * i;
        const unsigned char *mode = bits + 440 * d->cells + a.cell_width * i;
        if (memchr(mode + 13, 0, a.cell_width - 13)) bad("unsupported MAX 7000 storage option");
        unsigned value = field(mode, 13);
        if (value == 0x182f && !memchr(row, 0, 440)) continue;
        if (i >= 16 || !a.driver[i]) bad("unverified MAX 7000 output path");
        if ((value & ~0x200u) != 0x43c || memchr(row + 176, 1, 264))
            bad("unsupported MAX 7000 cell mode or product allocation");
        for (unsigned j = 0; j < 36; j++)
            if (a.source[j] == a.pin[i]) bad("unsupported MAX 7000 output feedback");
        driven[a.driver[i] - 1] = 1;
        unsigned id = port_signal(e, a.pin[i], SIM_EQ_OUTPUT);
        sim_eq_equation_t *q = eq_equation(e, id, "");
        q->negated = !!(value & 0x200);
        product(&a, q, row);
        product(&a, q, row + 88);
        outputs++;
    }
    for (unsigned i = 0; i < a.pads; i++) {
        unsigned start = a.first_pad + i * a.pad_width;
        unsigned stop = i + 1 == a.pads ? count - tail : start + a.pad_width;
        const unsigned char *pad = bits + start;
        if (field(pad, 3) != (driven[i] ? 7u : s ? 4u : 1u))
            bad("unsupported MAX 7000 output enable");
        if (s) {
            if (field(pad + 3, 3) != 6) bad("unsupported MAX 7000 pad mode");
        } else if (memchr(pad + 3, 0, stop - start - 3))
            bad("unsupported MAX 7000 pad mode");
    }
    if (!outputs) bad("no supported MAX 7000 output");
    return 1;
}
