/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, FuseCraft team
 *
 * Decode ATF150x routing and macrocells from their programmed fuse map.
 * The fitter's immutable package/routing tables describe the wiring;
 * all logic and register controls below are reconstructed from fuses.
 *
 * Combinational feedback: a loop of logic (a latch built from gates)
 * runs through a switch matrix input, a global output enable or a
 * foldback term. Every such source reads its value through a hold node;
 * in a design with a loop a hold gives the value of the previous
 * evaluation, and the logic is evaluated again until no hold changes,
 * starting from the values of the previous step. A latch keeps its level
 * that way; a loop that finds no stable value (a ring oscillator) reads
 * X, as does one whose start is unknown (an unwritten latch after
 * power-up).
 */
#include "sim.h"
#include "seq.h"
#include "equations.h"
#include "export/graph.h"
#include <ctype.h>
#include "../fit150x/dev.h"

enum { J_MAX_NODES = 70000, J_MAX_DEPTH = 2048, J_MAX_EVENTS = 256,
       J_MAX_HOLDS = 8 * 40 + 6 + 128 };
/* J_HOLD: a source of the logic read through a hold (see above) */
enum { J_CONST, J_WIRE, J_NOT, J_AND, J_OR, J_XOR, J_PAD, J_STATE, J_INVALID, J_HOLD };
enum {
    C_OE0, C_OE1, C_OE2, C_OUTPUT, C_DATA, C_CLOCK, C_CASCADE,
    C_GCLK0, C_LOW_POWER, C_PT1, C_XOR_B, C_INVERT,
    C_PT4, C_PT2, C_PT5, C_CLEAR, C_PT3, C_PRESET,
    C_FEEDBACK, C_GCLK1, C_OPEN_DRAIN, C_PT_POWER, C_SLEW, C_STORAGE
};

typedef struct {
    int op, a, b;
    uint8_t value, color, used;
    /* a hold: its level, and whether it found no stable value; any
     * node: whether its value depends on such a hold */
    uint8_t held, oscillating, unstable;
} jnode_t;

typedef struct {
    uint8_t cfg[24], q, previous_clock, used, toggle, invalid_storage;
    int pt[5], sum, cascade, foldback, feedback, logic;
    int state, data, clock, enable, clear, preset, output, oe, pin;
} jmacro_t;

typedef struct {
    const FitDeviceDesc *device;
    const FitPackageDesc *package;
    const uint8_t *fuses;
    uint8_t config[32], input_used[257], output_used[257], drive[257], keeper[257];
    uint8_t pd_pin[257], vref_pin[257], held_pins[257], held_nodes[257];
    uint8_t termination[257]; /* 0 none, 1 keeper, 2 pull-up, 3 pull-down */
    int power_down, be, jtag;
    int pin_sym[257], pin_mc[257], pad[257];
    int uim[8][40], goe[6], gclk[3], gclr, nnodes, sequential, evaluation_failed;
    int loops, nholds, holds[J_MAX_HOLDS];  /* combinational feedback */
    uint8_t unstable[257];                  /* an X output from a loop without a stable value */
    jmacro_t mc[128];
    jnode_t *nodes;
} jdevice_t;

static jdevice_t *chip;

int jed150x_active(void) { return chip != NULL; }
void jed150x_reset(void) { chip = NULL; }

static void bad(const char *detail)
{
    fatal_error(ERR_JEDEC_DEVICE, detail);
}

static int node(int op, int a, int b)
{
    if (chip->nnodes == J_MAX_NODES) bad("ATF150x logic graph is too large");
    int n = chip->nnodes++;
    chip->nodes[n].op = op;
    chip->nodes[n].a = a;
    chip->nodes[n].b = b;
    return n;
}

static int invert(int a)
{
    if (a < 2) return 1 - a;
    if (chip->nodes[a].op == J_NOT) return chip->nodes[a].a;
    return node(J_NOT, a, 0);
}

static int gate(int op, int a, int b)
{
    if (op == J_AND) {
        if (!a || !b) return 0;
        if (a == 1) return b;
        if (b == 1 || a == b) return a;
    } else if (op == J_OR) {
        if (a == 1 || b == 1) return 1;
        if (!a) return b;
        if (!b || a == b) return a;
    } else {
        if (a == b) return 0;
        if (!a) return b;
        if (!b) return a;
        if (a == 1) return invert(b);
        if (b == 1) return invert(a);
    }
    return node(op, a, b);
}

static void wire(int n, int target)
{
    chip->nodes[n].op = J_WIRE;
    chip->nodes[n].a = target;
}

/* The hold node of a source; one per source. */
static int hold(int source)
{
    if (source < 2) return source;
    for (int i = 0; i < chip->nholds; i++)
        if (chip->nodes[chip->holds[i]].a == source) return chip->holds[i];
    if (chip->nholds == J_MAX_HOLDS) bad("ATF150x logic graph is too large");
    int n = node(J_HOLD, source, 0);
    chip->nodes[n].held = LV_UNKNOWN;
    chip->holds[chip->nholds++] = n;
    return n;
}

static int source(const char *name)
{
    const FitPackageDesc *p = chip->package;
    int mc;
    if (!strcmp(name, "GND")) return 0;
    if (!strcmp(name, "GCLK")) return chip->pad[p->gclk_pins[0]];
    if (!strcmp(name, "GCLR")) return chip->pad[p->gclr_pin];
    if (!strcmp(name, "OE1")) return chip->pad[p->oe_pins[0]];
    if (!strcmp(name, "OE2")) return chip->pad[p->oe_pins[1]];
    if (name[0] >= 'A' && name[0] <= 'H' && (mc = atoi(name + 1)) > 0 &&
        mc <= chip->device->params.n_macrocells) {
        const char *suffix = name + 1;
        while (*suffix >= '0' && *suffix <= '9') suffix++;
        if (!strcmp(suffix, "fb")) return chip->mc[mc - 1].feedback;
        if (!strcmp(suffix, "p")) {
            int pin = chip->mc[mc - 1].pin;
            return pin ? chip->pad[pin] : node(J_INVALID, 0, 0);
        }
    }
    return node(J_INVALID, 0, 0);
}

static int selection(int address, int reverse, const char *const *choices)
{
    int chosen = -1, width = chip->device->params.uim_width;
    for (int i = 0; i < width; i++) {
        if (!chip->fuses[address + i]) {
            if (chosen >= 0) return node(J_INVALID, address, 0);
            chosen = reverse ? width - 1 - i : i;
        }
    }
    /* An erased switch disconnects all sources and supplies logic low. */
    return chosen < 0 ? 0 : source(choices[chosen]);
}

static void configuration(void)
{
    static const int groups[6][4] = {
        {16, 12, 14, 11}, {9, 6, 13, 10}, {20, 18, 8, 21},
        {7, 19, 22, 5}, {23, 4, 3, 15}, {0, 1, 17, 2}
    };
    int blocks = chip->device->params.n_blocks;
    int small = chip->device->id == FIT_DEV_1502;
    if (chip->be) {
        const uint8_t *f = chip->fuses;
        int base = chip->device->jedec->cfg_bits_addr;
        memset(chip->config, 1, sizeof(chip->config));
        for (int i = 0; i < blocks * 16; i++) {
            jmacro_t *m = &chip->mc[i];
            int start = fit_be_macrocell_base(chip->device->id, i);
            for (int k = 0; k < 24; k++)
                m->cfg[k] = fit_be_cfg_offsets[k] < 0 ? 0 : f[start + fit_be_cfg_offsets[k]];
            if (!small) {
                m->toggle = f[start + 8] && !f[start + 9];
                m->invalid_storage = f[start + 8] && f[start + 9];
                if (m->toggle) m->cfg[C_STORAGE] = 1;
            }
            if (m->pin) {
                int term = f[start] + 2 * f[start + 1];
                chip->termination[m->pin] = term == 3 ? 1 : term == 1 ? 2 : term == 2 ? 3 : 0;
                if (!small && f[start + 10]) {
                    int bank = i >= blocks * 8;
                    int ref_mc = fit_be_vref_macrocell(chip->device->id, bank);
                    int ref_pin = ref_mc < 0 ? 0 : chip->mc[ref_mc].pin;
                    if (!ref_pin) bad("ATF150x SSTL reference pin is not bonded");
                    if (f[start + 4]) bad("ATF150x input selects both SSTL and Schmitt trigger");
                    chip->vref_pin[ref_pin] = 1;
                }
            }
        }
        for (int i = 0; i < 6; i++)
            chip->config[27 - (small ? 5 - i : i)] = f[base + 1 + i];
        chip->config[21] = f[base + 7];
        for (int i = 0; i < 3; i++) {
            int c = 18 - i * 3, b = base + 8 + i * 3;
            chip->config[c + 2] = f[b];
            chip->config[c + 1] = f[b + 1];
            chip->config[c] = f[b + 2];
        }
        chip->config[29] = f[base + 34];
        chip->config[28] = f[base + 35];
        chip->jtag = f[base + 33];
        int inputs[4] = {chip->package->gclk_pins[0], chip->package->gclk_pins[1],
                         chip->package->oe_pins[0], chip->package->gclr_pin};
        for (int i = 0; i < 4; i++) {
            int term = f[base + 23 + i * 2] + 2 * f[base + 24 + i * 2];
            chip->termination[inputs[i]] = term == 3 ? 1 : term == 1 ? 3 : term == 2 ? 2 : 0;
        }
        return;
    }
    for (int half = 0; half < 2; half++) {
        int address = chip->device->jedec->cfg_half_addr[half];
        for (int group = 0; group < 6; group++) {
            for (int k = 0; k < blocks / 2; k++) {
                int block = half ? blocks - k - 1 : k;
                address += 16;
                for (int pair = 0; pair < 2; pair++) {
                    int backwards = pair ^ small;
                    for (int n = 0; n < 16; n++) {
                        int local = backwards ? 15 - n : n;
                        int swap = backwards ? !(local & 1) : local & 1;
                        uint8_t *c = chip->mc[block * 16 + local].cfg;
                        c[groups[group][pair * 2 + swap]] = chip->fuses[address++];
                        c[groups[group][pair * 2 + 1 - swap]] = chip->fuses[address++];
                    }
                }
            }
        }
    }
    for (int i = 0; i < 32; i++)
        chip->config[i] = chip->fuses[chip->device->jedec->cfg_bits_addr + 31 - i];
    chip->jtag = chip->fuses[chip->device->jedec->jtag_bits_addr + 1];
    for (int p = 1; p <= chip->package->n_pins; p++)
        if (chip->pin_mc[p] >= 0 && !chip->config[30]) chip->termination[p] = 1;
}

static void routing(void)
{
    const FitDeviceDesc *d = chip->device;
    int blocks = d->params.n_blocks, width = d->params.uim_width;
    for (int pair = 0; pair < blocks / 2; pair++) {
        int a = pair, b = blocks - pair - 1;
        int address = d->jedec->uim_addr[pair];
        if (d->id == FIT_DEV_1502) {
            for (int i = 39; i >= 0; i--) {
                chip->uim[a][i] = hold(selection(address, 0, d->uim_sources + i * width));
                address += width;
                chip->uim[b][i] = hold(selection(address, 0, d->uim_sources + i * width));
                address += width;
            }
        } else {
            for (int i = 0; i < 40; i += 2) {
                int targets[4][2] = {{a, i}, {b, i + 1}, {b, i}, {a, i + 1}};
                for (int k = 0; k < 4; k++) {
                    int index = targets[k][1];
                    chip->uim[targets[k][0]][index] = hold(selection(address,
                        d->id == FIT_DEV_1508, d->uim_sources + index * width));
                    address += width;
                }
            }
        }
    }
    for (int i = 0; i < 6; i++) {
        int index = d->id == FIT_DEV_1502 ? 5 - i : i;
        /* An output enable may read a pin that it enables. */
        int s = hold(selection(d->jedec->global_oe_addr + i * width, 0,
                               d->oe_sources + index * width));
        chip->goe[index] = chip->config[27 - index] ? s : invert(s);
    }
    for (int i = 0; i < 3; i++) {
        int offset = 18 - i * 3;
        int value = chip->config[offset] * 2 + chip->config[offset + 1];
        int index = value == 3 ? 0 : value == 1 ? 1 : value == 0 ? 2 : -1;
        int pin = index < 0 ? 0 : chip->package->gclk_pins[index];
        int s = pin ? chip->pad[pin] : node(J_INVALID, 0, 0);
        chip->gclk[i] = chip->config[offset + 2] ? invert(s) : s;
    }
    chip->gclr = chip->pad[chip->package->gclr_pin];
    if (!chip->config[21]) chip->gclr = invert(chip->gclr);
}

static int product(int mc, int term)
{
    const FitDeviceDesc *d = chip->device;
    int down = !(mc & 1);
    if (d->id != FIT_DEV_1502) down = !down;
    int address = d->jedec->pt_addr[mc] + (down ? 4 - term : term) * 96;
    const uint8_t *f = chip->fuses + address;
    if (chip->mc[mc].cfg[C_PT_POWER]) {
        for (int i = 0; i < 96; i++)
            if (f[i]) return node(J_INVALID, address, 0);
        return 0;
    }
    /* Contradictory literal pairs force an unused row low, independently
     * of its otherwise unconfigured input switches. */
    for (int i = 0; i < 40; i++)
        if (!f[16 + i * 2] && !f[17 + i * 2]) return 0;
    int result = 1;
    for (int i = 0; i < 16; i++)
        if (!f[i]) result = gate(J_AND, result, hold(chip->mc[(mc / 16) * 16 + i].foldback));
    for (int i = 0; i < 40; i++) {
        int positive = 16 + i * 2;
        if (d->id == FIT_DEV_1502 && (i & 1)) positive ^= 1;
        int s = chip->uim[mc / 16][i];
        if (!f[positive]) result = gate(J_AND, result, s);
        if (!f[positive ^ 1]) result = gate(J_AND, result, invert(s));
    }
    return result;
}

static void macrocell(int index)
{
    jmacro_t *m = &chip->mc[index];
    const uint8_t *c = m->cfg;
    static const int selects[5] = {C_PT1, C_PT2, C_PT3, C_PT4, C_PT5};
    int sum = index % 8 ? chip->mc[index - 1].cascade : 0;
    for (int i = 0; i < 5; i++) {
        m->pt[i] = product(index, i);
        if (!c[selects[i]]) sum = gate(J_OR, sum, m->pt[i]);
    }
    wire(m->sum, sum);
    wire(m->cascade, c[C_CASCADE] ? m->sum : 0);
    int y1 = c[C_PT1] ? m->pt[0] : 1;
    int y2 = c[C_PT2] ? m->pt[1] : 1;
    int rare = c[C_CASCADE] && !c[C_XOR_B] && c[C_INVERT];
    wire(m->foldback, rare ? 1 : c[C_PT1] ? invert(m->pt[0]) : 1);
    int a = c[C_CASCADE] ? y2 : m->sum;
    int b = c[C_XOR_B] ? invert(m->state) :
            !c[C_INVERT] ? 1 : c[C_CASCADE] ? y1 : y2;
    int logic = gate(J_XOR, a, b);
    if (!c[C_INVERT]) logic = invert(logic);
    wire(m->logic, logic);
    m->data = c[C_DATA] ? m->logic : c[C_OUTPUT] ? m->pt[1] :
              m->pin ? chip->pad[m->pin] : node(J_INVALID, 0, 0);
    m->output = c[C_OUTPUT] ? m->logic : m->state;
    wire(m->feedback, c[C_FEEDBACK] ? m->logic : m->state);
    m->clear = gate(J_OR, c[C_PT3] ? m->pt[2] : 0, c[C_CLEAR] ? 0 : chip->gclr);
    m->preset = c[C_PT5] && c[C_PRESET] ? m->pt[4] : 0;
    int clock = c[C_GCLK1] ? (c[C_GCLK0] ? 0 : 2) : 1;
    m->clock = c[C_CLOCK] ? (c[C_PT4] ? m->pt[3] : 1) :
               (!c[C_GCLK1] && c[C_GCLK0]) ? node(J_INVALID, 0, 0) : chip->gclk[clock];
    m->enable = !c[C_CLOCK] && c[C_PT4] ? m->pt[3] : 1;
    int oe = c[C_OE0] * 4 + c[C_OE1] * 2 + c[C_OE2];
    m->oe = !oe ? 0 : oe < 7 ? chip->goe[oe - 1] : c[C_PRESET] ? 1 : m->pt[4];
    /* Select 7 is product term 5 only while the term is routed to the
     * special function (S14) for the output enable (S17 clear), and always
     * on with S17 set. With the term in the sum and S17 clear the enable is
     * undefined; b names the macrocell for the message. */
    if (oe == 7 && !c[C_PRESET] && !c[C_PT5]) m->oe = node(J_INVALID, 0, index + 1);
}

static void reachable(int n, int depth)
{
    jnode_t *v = &chip->nodes[n];
    if (v->used) return;
    if (depth > J_MAX_DEPTH) bad("ATF150x combinational routing is too deep");
    v->used = 1;
    switch (v->op) {
    case J_INVALID:
        if (v->b) {
            char text[200];
            int mc = v->b - 1, pin = chip->mc[mc].pin;
            char where[24] = "";
            if (pin) snprintf(where, sizeof(where), " (pin %d)", pin);
            snprintf(text, sizeof(text),
                     "ATF150x macrocell %c%d%s enables its output by product term 5 while "
                     "that term is in the sum; this setting is undocumented",
                     'A' + mc / 16, mc + 1, where);
            bad(text);
        }
        bad("ATF150x active routing selects an invalid or unbonded source");
        break;
    case J_PAD:
        if (chip->pd_pin[v->a])
            bad("ATF150x power-down pin is also routed as a logic input");
        if (chip->vref_pin[v->a])
            bad("ATF150x SSTL VREF pin is also routed as a logic input");
        chip->input_used[v->a] = 1;
        break;
    case J_STATE: {
        jmacro_t *m = &chip->mc[v->a];
        if (m->invalid_storage) bad("ATF150x BE macrocell selects an invalid storage mode");
        m->used = chip->sequential = 1;
        reachable(m->data, depth + 1);
        reachable(m->clock, depth + 1);
        reachable(m->enable, depth + 1);
        reachable(m->clear, depth + 1);
        reachable(m->preset, depth + 1);
        break;
    }
    case J_CONST: break;
    default:
        reachable(v->a, depth + 1);
        if (v->op != J_WIRE && v->op != J_NOT && v->op != J_HOLD) reachable(v->b, depth + 1);
    }
}

/* Whether the logic that the outputs and registers read has a loop:
 * a depth-first search along the edges that value() follows, through
 * the holds, that meets a node on its own path. */
static int find_loop(int n, int depth)
{
    jnode_t *v = &chip->nodes[n];
    if (v->color == 2 || depth > J_MAX_DEPTH) return 0;
    if (v->color == 1) return 1;
    v->color = 1;
    int loop = 0;
    switch (v->op) {
    case J_PAD: {
        int p = v->a, mc = chip->pin_mc[p];
        if (mc >= 0 && chip->output_used[p])
            loop = find_loop(chip->mc[mc].oe, depth + 1) ||
                   find_loop(chip->mc[mc].output, depth + 1);
        break;
    }
    case J_WIRE: case J_NOT: case J_HOLD:
        loop = find_loop(v->a, depth + 1);
        break;
    case J_AND: case J_OR: case J_XOR:
        loop = find_loop(v->a, depth + 1) || find_loop(v->b, depth + 1);
        break;
    default: break;
    }
    v->color = 2;
    return loop;
}

/* Keep the holds that the logic reads; find out whether it has a loop. */
static void find_loops(void)
{
    int n = 0;
    for (int i = 0; i < chip->nholds; i++)
        if (chip->nodes[chip->holds[i]].used) chip->holds[n++] = chip->holds[i];
    chip->nholds = n;
    for (int i = 0; i < chip->nnodes && !chip->loops; i++)
        if (chip->nodes[i].used) chip->loops = find_loop(i, 0);
    for (int i = 0; i < chip->nnodes; i++) chip->nodes[i].color = 0;
}

static void device_view(void)
{
    int count = chip->package->n_pins;
    size_t header = DL_SECTIONS * DL_SECTION_HEADER_SIZE;
    size_t pins = header + 152, size = pins + count * DEV_PIN_REC_SIZE;
    uint8_t *record = alloc_tracked(size, "ATF150x device");
    wr32(record + DEV_SEC_HEADER * DL_SECTION_HEADER_SIZE + 8, (uint32_t)header);
    wr16(record + DEV_SEC_HEADER * DL_SECTION_HEADER_SIZE + 4, 1);
    wr32(record + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 8, (uint32_t)pins);
    wr16(record + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)count);
    record[header + 8] = (uint8_t)count;
    wr16(record + header + 0x19, chip->sequential ? 1 : 0);
    for (int p = 1; p <= count; p++) {
        uint8_t *pin = record + pins + (p - 1) * DEV_PIN_REC_SIZE;
        wr16(pin + 2, (uint16_t)p);
        if (chip->pad[p] && !chip->vref_pin[p]) pin[5] = chip->pin_mc[p] >= 0 ? 16 : 12;
    }
    use_device_image(record, size);
}

static const FitDeviceDesc *device_for_fuses(unsigned nfuses)
{
    for (int i = 0; i < 3; i++) {
        const FitJedecLayout *be = fit_be_jedec_layout(g_dev_descs[i].id);
        if ((unsigned)g_dev_descs[i].jedec->n_fuses == nfuses ||
            (be && (unsigned)be->n_fuses == nfuses))
            return &g_dev_descs[i];
    }
    return NULL;
}

static const FitPackageDesc *package_for_name(const FitDeviceDesc *d, const char *name)
{
    if (!d || !name || !*name) return NULL;
    for (int i = 0; i < d->n_packages; i++) {
        char canonical[80];
        const FitPackageDesc *p = &d->packages[i];
        const char *grades[] = {"AS", "ASV", "BE"};
        for (unsigned k = 0; k < sizeof(grades)/sizeof(*grades); k++) {
            snprintf(canonical, sizeof(canonical), "ATF%.4s%s%s", d->jedec->part + 3, grades[k], p->name);
            if (!strcasecmp(name, canonical)) return p;
        }
        snprintf(canonical, sizeof(canonical), "f%.4s%s", d->jedec->part + 3, p->name);
        if (!strcasecmp(name, canonical) || !strcasecmp(name, p->dev_name)) return p;
        snprintf(canonical, sizeof(canonical), "f%.4sisp%s", d->jedec->part + 3, p->name);
        if (!strcasecmp(name, canonical)) return p;
        /* The device library calls the 100-pin PQFP f1504qfp100 and
         * f1504ispqfp100 (likewise for the ATF1508). */
        if (p->id == FIT_PKG_PQFP100) {
            snprintf(canonical, sizeof(canonical), "f%.4sqfp100", d->jedec->part + 3);
            if (!strcasecmp(name, canonical)) return p;
            snprintf(canonical, sizeof(canonical), "f%.4sispqfp100", d->jedec->part + 3);
            if (!strcasecmp(name, canonical)) return p;
        }
    }
    return NULL;
}

int jed150x_name_matches(const char *name, unsigned nfuses, unsigned pins)
{
    const FitPackageDesc *p = package_for_name(device_for_fuses(nfuses), name);
    return p && (!pins || pins == (unsigned)p->n_pins);
}

int jed150x_same_package(const char *name)
{
    return !*name || package_for_name(chip->device, name) == chip->package;
}

int jed150x_ball_pin(const char *name)
{
    if (!chip || !chip->package->balls) return 0;
    if (!strncasecmp(name, "BALL_", 5)) name += 5;
    else if ((name[0] == 'P' || name[0] == 'p') && isdigit((unsigned char)name[1]))
        return 0; /* P<n> remains the numeric JEDEC vector position. */
    for (int p = 1; p <= chip->package->n_pins; p++)
        if (!strcasecmp(name, chip->package->balls[p - 1].name)) return p;
    return 0;
}

/* The programmer writes the package after the bare die name. The
 * native fitter puts a series name here and a Device line below it.
 * Only use a complete two-word part/package heading as pin evidence. */
static const FitPackageDesc *programmer_package(const FitDeviceDesc *d,
                                                const char *description)
{
    static const char prefix[] = "JEDEC file for: ATF";
    const FitPackageDesc *found = NULL;
    for (const char *line = description; line && *line; ) {
        const char *s = line + strspn(line, " \t");
        const char *end = s + strcspn(s, "\r\n");
        line = end + strspn(end, "\r\n");
        if (strncasecmp(s, prefix, sizeof(prefix) - 1)) continue;
        s += sizeof(prefix) - 1;
        if (end - s < 6 || (s[4] != ' ' && s[4] != '\t')) continue;
        const char *pkg = s + 4 + strspn(s + 4, " \t");
        size_t len = strcspn(pkg, " \t\r\n");
        if (!len || pkg + len + strspn(pkg + len, " \t") != end) continue;
        if (strncmp(s, d->jedec->part + 3, 4))
            bad("ATF150x programmer heading disagrees with QF fuse count");
        int i;
        for (i = 0; i < d->n_packages; i++) {
            const FitPackageDesc *p = &d->packages[i];
            if (strlen(p->name) != len || strncasecmp(pkg, p->name, len)) continue;
            if (found && found != p) bad("conflicting ATF150x programmer packages");
            found = p;
            break;
        }
        if (i == d->n_packages) bad("unknown ATF150x programmer package");
    }
    return found;
}

int jed150x_load(const uint8_t *fuses, unsigned nfuses, unsigned pins,
                const char *name, const char *description)
{
    const FitDeviceDesc *d = device_for_fuses(nfuses);
    if (!d) return 0;
    const FitPackageDesc *p = programmer_package(d, description);
    int be = nfuses != (unsigned)d->jedec->n_fuses;
    char be_name[16];
    snprintf(be_name, sizeof(be_name), "ATF%.4sBE", d->jedec->part + 3);
    for (const char *s = description; s && *s; s++)
        if (!strncasecmp(s, be_name, strlen(be_name)) && !be)
            bad("ATF150x BE-series description disagrees with QF fuse count");
    char family[8];
    snprintf(family, sizeof(family), "%.4s", d->jedec->part + 3);
    if (name && *name) {
        if (!strstr(name, family)) bad("ATF150x device name disagrees with QF fuse count");
        if (!strncasecmp(name, "ATF", 3) && be != !strncasecmp(name+7, "BE", 2))
            bad("ATF150x series disagrees with QF fuse count");
        const FitPackageDesc *named = package_for_name(d, name);
        if (!named) bad("unknown ATF150x package; select an f1502/f1504/f1508 package mnemonic");
        if (p && named != p) bad("ATF150x package disagrees with programmer heading");
        p = named;
    } else if (!p) {
        int candidates = 0;
        for (int i = 0; i < d->n_packages; i++)
            if ((unsigned)d->packages[i].n_pins == pins) { p = &d->packages[i]; candidates++; }
        if (candidates != 1) bad("ATF150x package is ambiguous; specify the device explicitly");
    }
    if (pins && pins != (unsigned)p->n_pins) bad("ATF150x package disagrees with QP pin count");
    if (!be && p->id == FIT_PKG_CBGA132)
        bad("ATF1508 CBGA132 requires a BE-series fuse map");
    chip = alloc_tracked(sizeof(*chip), "ATF150x decoder");
    chip->nodes = alloc_tracked(J_MAX_NODES * sizeof(*chip->nodes), "ATF150x logic");
    chip->device = d; chip->package = p; chip->fuses = fuses; chip->be = be;
    node(J_CONST, LV_LOW, 0); node(J_CONST, LV_HIGH, 0);
    for (int pin = 0; pin <= 256; pin++) chip->pin_mc[pin] = chip->pin_sym[pin] = -1;
    for (int i = 0; i < d->params.n_macrocells + d->params.n_ded_inputs; i++) {
        int pin = p->rows[i].pin;
        if (pin) chip->pad[pin] = node(J_PAD, pin, 0);
        if (i < d->params.n_macrocells) {
            jmacro_t *m = &chip->mc[i];
            m->pin = pin;
            if (pin) chip->pin_mc[pin] = i;
            m->sum = node(J_WIRE, 0, 0);
            m->cascade = node(J_WIRE, 0, 0);
            m->foldback = node(J_WIRE, 0, 0);
            m->feedback = node(J_WIRE, 0, 0);
            m->logic = node(J_WIRE, 0, 0);
            m->state = node(J_STATE, i, 0);
        }
    }
    configuration();
    for (int i = 0; i < 2; i++) {
        if (chip->config[29 - i]) continue;
        int pin = p->pd_pins[i];
        if (!pin || !chip->pad[pin]) bad("ATF150x power-down pin is not bonded");
        if (chip->vref_pin[pin]) bad("ATF150x power-down pin conflicts with SSTL VREF");
        chip->pd_pin[pin] = chip->input_used[pin] = 1;
        chip->power_down = chip->sequential = 1;
    }
    routing();
    for (int i = 0; i < d->params.n_macrocells; i++) macrocell(i);
    for (int i = 0; i < d->params.n_macrocells; i++) {
        jmacro_t *m = &chip->mc[i];
        int jtag = 0;
        if (m->pin && chip->vref_pin[m->pin] && m->oe != 0)
            bad("ATF150x SSTL VREF pin is also configured as an output");
        if (chip->jtag)
            for (int k = 0; k < 4; k++) if (m->pin == p->jtag_pins[k]) jtag = 1;
        if (m->pin && m->oe != 0 && !jtag && !chip->pd_pin[m->pin]) {
            chip->output_used[m->pin] = 1;
            reachable(m->output, 0);
            reachable(m->oe, 0);
        }
    }
    find_loops();
    snprintf(g_device_name, sizeof(g_device_name), "f%s%s", family, p->name);
    for (char *s = g_device_name; *s; s++) *s = (char)tolower((unsigned char)*s);
    device_view();
    return 1;
}

void jed150x_symbols(void)
{
    for (int i = 2; i < g_nsyms; i++) {
        int p = g_syms[i].pin;
        if (p < 1 || p > chip->package->n_pins) continue;
        chip->pin_sym[p] = i;
        g_syms[i].flags &= 0x10;
        if (chip->output_used[p]) g_syms[i].flags |= 0x40;
        if (chip->input_used[p]) g_syms[i].flags |= 0x80;
    }
}

void jed150x_bind(void)
{
    for (int i = 0; i < g_nsyms; i++) {
        cell_t *c = &g_cells[i];
        int p = g_syms[i].pin;
        c->number = (uint16_t)p;
        c->clock_enable = -1;
        c->true_out = c->true_fb = 1;
        c->node_type = -1;
        c->bound = 1;
        c->kind = p > 0 && chip->output_used[p] ? 3 : 1;
        g_feedback_sym[i] = (uint16_t)i;
    }
}

static void clear_cache(void);
static void observe(uint8_t *pins, uint8_t *nodes);
static void settle_loops(void);

void jed150x_powerup(void)
{
    if (!chip) return;
    memset(chip->keeper, LV_UNKNOWN, sizeof(chip->keeper));
    memset(chip->drive, LV_HIGHZ, sizeof(chip->drive));
    for (int i = 0; i < chip->device->params.n_macrocells; i++) {
        chip->mc[i].q = chip->mc[i].cfg[C_INVERT] ? LV_HIGH : LV_LOW;
        chip->mc[i].previous_clock = LV_UNKNOWN;
    }
    /* A loop starts unknown. */
    for (int i = 0; i < chip->nholds; i++) {
        chip->nodes[chip->holds[i]].held = LV_UNKNOWN;
        chip->nodes[chip->holds[i]].oscillating = 0;
    }
    settle_loops();
    observe(chip->held_pins, chip->held_nodes);
}

static int not_level(int a)
{
    return a == LV_LOW ? LV_HIGH : a == LV_HIGH ? LV_LOW : LV_UNKNOWN;
}

static int value(int id, int depth);

static int output_value(jmacro_t *m, int depth)
{
    int enable = value(m->oe, depth + 1);
    if (enable == LV_LOW) return LV_HIGHZ;
    if (enable != LV_HIGH) return LV_UNKNOWN;
    int result = value(m->output, depth + 1);
    return m->cfg[C_OPEN_DRAIN] && result == LV_HIGH ? LV_HIGHZ : result;
}

static int value(int id, int depth)
{
    jnode_t *n = &chip->nodes[id];
    int a, b, result = LV_UNKNOWN;
    if (n->color == 2) return n->value;
    if (n->color == 1) return LV_UNKNOWN;
    if (depth > J_MAX_DEPTH) {
        chip->evaluation_failed = 1;
        return LV_UNKNOWN;
    }
    n->color = 1;
    n->unstable = 0;
    switch (n->op) {
    case J_CONST: result = n->a; break;
    case J_STATE: result = chip->mc[n->a].q; break;
    case J_HOLD:
        if (chip->loops) {
            result = n->held;
            n->unstable = n->oscillating;
        } else {
            result = value(n->a, depth + 1);
            n->unstable = chip->nodes[n->a].unstable;
        }
        break;
    case J_PAD: {
        int p = n->a, external = chip->drive[p];
        int mc = chip->pin_mc[p];
        result = mc >= 0 && chip->output_used[p] ?
                 output_value(&chip->mc[mc], depth + 1) : LV_HIGHZ;
        if (mc >= 0 && chip->output_used[p])
            n->unstable = chip->nodes[chip->mc[mc].oe].unstable |
                          chip->nodes[chip->mc[mc].output].unstable;
        if (result == LV_HIGHZ) {
            result = external;
            if (result == LV_HIGHZ)
                result = chip->termination[p] == 1 ? chip->keeper[p] :
                         chip->termination[p] == 2 ? LV_HIGH :
                         chip->termination[p] == 3 ? LV_LOW : LV_UNKNOWN;
        }
        else if ((external == LV_LOW || external == LV_HIGH) && external != result)
            result = LV_UNKNOWN;
        break;
    }
    case J_WIRE: result = value(n->a, depth + 1); n->unstable = chip->nodes[n->a].unstable; break;
    case J_NOT:
        result = not_level(value(n->a, depth + 1));
        n->unstable = chip->nodes[n->a].unstable;
        break;
    case J_AND:
    case J_OR:
    case J_XOR:
        a = value(n->a, depth + 1);
        b = value(n->b, depth + 1);
        n->unstable = chip->nodes[n->a].unstable | chip->nodes[n->b].unstable;
        if (n->op == J_AND) {
            if (a == LV_LOW || b == LV_LOW) result = LV_LOW;
            else if (a == LV_HIGH && b == LV_HIGH) result = LV_HIGH;
        } else if (n->op == J_OR) {
            if (a == LV_HIGH || b == LV_HIGH) result = LV_HIGH;
            else if (a == LV_LOW && b == LV_LOW) result = LV_LOW;
        } else if ((a == LV_LOW || a == LV_HIGH) && (b == LV_LOW || b == LV_HIGH))
            result = a == b ? LV_LOW : LV_HIGH;
        break;
    default: break;
    }
    n->value = (uint8_t)result;
    n->color = 2;
    return result;
}

static void clear_cache(void)
{
    for (int i = 0; i < chip->nnodes; i++) chip->nodes[i].color = 0;
}

/* Evaluate the logic again until no hold changes; all holds take their
 * new values together, as if every source read through a hold had the
 * same delay. A path without a loop passes at most every hold once, so a
 * design that has not settled after that many rounds oscillates: from
 * then on a hold that changes again reads X and stays X, which ends
 * within as many rounds more. */
static void settle_loops(void)
{
    uint8_t next[J_MAX_HOLDS];
    if (!chip->loops) {
        clear_cache();
        return;
    }
    int bound = chip->nholds + 2;
    for (int round = 0; round <= 2 * bound; round++) {
        int changed = 0, oscillating = round >= bound;
        clear_cache();
        for (int i = 0; i < chip->nholds; i++)
            next[i] = (uint8_t)value(chip->nodes[chip->holds[i]].a, 0);
        for (int i = 0; i < chip->nholds; i++) {
            jnode_t *h = &chip->nodes[chip->holds[i]];
            if (next[i] == h->held) continue;
            if (oscillating) {
                changed |= h->held != LV_UNKNOWN;
                h->held = LV_UNKNOWN;
                h->oscillating = 1;
            } else {
                changed = 1;
                h->held = next[i];
                h->oscillating = 0;
            }
        }
        if (!changed) break;
    }
    clear_cache();
}

/* Snapshot all D/clock/control values before changing any register.
 * Derived clocks are then reevaluated until no further event is pending. */
static int advance(int pass)
{
    uint8_t next_state[128];
    chip->evaluation_failed = 0;
    for (int event = 0; event < J_MAX_EVENTS; event++) {
        int changed = 0;
        settle_loops();
        for (int i = 0; i < chip->device->params.n_macrocells; i++) {
            jmacro_t *m = &chip->mc[i];
            int result = m->q;
            if (m->used) {
                int reset = value(m->clear, 0), preset = value(m->preset, 0);
                int clock = value(m->clock, 0), enable = value(m->enable, 0);
                int data = value(m->data, 0);
                if (m->toggle)
                    data = data == LV_LOW ? m->q : data == LV_HIGH ? not_level(m->q) : LV_UNKNOWN;
                if (reset == LV_HIGH && preset == LV_LOW) result = LV_LOW;
                else if (preset == LV_HIGH && reset == LV_LOW) result = LV_HIGH;
                else if (reset != LV_LOW || preset != LV_LOW) result = LV_UNKNOWN;
                else if (!m->cfg[C_STORAGE]) {
                    if (clock == LV_HIGH && enable == LV_HIGH) result = data;
                    else if (clock != LV_LOW && enable != LV_LOW && data != result)
                        result = LV_UNKNOWN;
                } else if (pass > 1 && clock != LV_LOW && m->previous_clock != LV_HIGH) {
                    if (clock == LV_HIGH && m->previous_clock == LV_LOW && enable == LV_HIGH)
                        result = data;
                    else if (enable != LV_LOW && data != result) result = LV_UNKNOWN;
                }
                if (pass > 1 || m->previous_clock == LV_UNKNOWN)
                    m->previous_clock = (uint8_t)clock;
            }
            next_state[i] = (uint8_t)result;
            if (result != m->q) changed = 1;
        }
        for (int i = 0; i < chip->device->params.n_macrocells; i++) chip->mc[i].q = next_state[i];
        if (!changed) break;
        if (event == J_MAX_EVENTS - 1) return 0;
    }
    clear_cache();
    return !chip->evaluation_failed;
}

static void observe(uint8_t *pins, uint8_t *nodes)
{
    for (int p = 1; p <= chip->package->n_pins; p++) {
        int mc = chip->pin_mc[p];
        int result = chip->pad[p] ? value(chip->pad[p], 0) : LV_UNKNOWN;
        if (result == LV_LOW || result == LV_HIGH) chip->keeper[p] = (uint8_t)result;
        nodes[p] = (uint8_t)result;
        chip->unstable[p] = 0;
        if (chip->output_used[p]) {
            jmacro_t *m = &chip->mc[mc];
            nodes[p] = (uint8_t)value(m->output, 0);
            result = output_value(m, 0);
            chip->unstable[p] = result == LV_UNKNOWN &&
                                (chip->nodes[m->oe].unstable || chip->nodes[m->output].unstable);
        }
        pins[p] = (uint8_t)result;
    }
}

/* Power-down blocks every ordinary input and retains both the output
 * value and its enable. Restoring inputs on wake-up lets the normal
 * event engine see transitions from the last active clock levels. */
static int transition(const uint8_t *drive, int pass, uint8_t *pins, uint8_t *nodes)
{
    int pd = LV_LOW;
    for (int p = 1; p <= chip->package->n_pins; p++) {
        if (!chip->pd_pin[p]) continue;
        if (drive[p] == LV_HIGH) { pd = LV_HIGH; break; }
        if (drive[p] != LV_LOW) pd = LV_UNKNOWN;
    }
    if (pd != LV_LOW) {
        if (pd == LV_UNKNOWN) {
            for (int i = 0; i < chip->device->params.n_macrocells; i++) {
                chip->mc[i].q = LV_UNKNOWN;
                chip->mc[i].previous_clock = LV_UNKNOWN;
            }
            for (int i = 0; i < chip->nholds; i++) {
                chip->nodes[chip->holds[i]].held = LV_UNKNOWN;
                chip->nodes[chip->holds[i]].oscillating = 0;
            }
            memset(chip->held_pins, LV_UNKNOWN, sizeof(chip->held_pins));
            memset(chip->held_nodes, LV_UNKNOWN, sizeof(chip->held_nodes));
            memset(chip->unstable, 0, sizeof(chip->unstable));
        }
        memcpy(pins, chip->held_pins, sizeof(chip->held_pins));
        memcpy(nodes, chip->held_nodes, sizeof(chip->held_nodes));
        for (int p = 1; p <= chip->package->n_pins; p++) {
            if (!chip->pad[p]) continue;
            /* Pin hold circuits remain active independently of the
             * sleeping logic. Preserve externally driven keeper levels
             * for the next active evaluation, including tri-state I/O. */
            int level = chip->output_used[p] ? chip->held_pins[p] : LV_HIGHZ;
            if (level == LV_HIGHZ) {
                level = drive[p];
                if (level == LV_HIGHZ)
                    level = chip->termination[p] == 1 ? chip->keeper[p] :
                            chip->termination[p] == 2 ? LV_HIGH :
                            chip->termination[p] == 3 ? LV_LOW : LV_UNKNOWN;
            } else if ((drive[p] == LV_LOW || drive[p] == LV_HIGH) && drive[p] != level) {
                level = LV_UNKNOWN;
            }
            if (level == LV_LOW || level == LV_HIGH) chip->keeper[p] = (uint8_t)level;
            if (!chip->output_used[p]) pins[p] = nodes[p] = (uint8_t)level;
        }
        return 1;
    }
    memcpy(chip->drive, drive, sizeof(chip->drive));
    if (!advance(pass)) return 0;
    observe(pins, nodes);
    memcpy(chip->held_pins, pins, sizeof(chip->held_pins));
    memcpy(chip->held_nodes, nodes, sizeof(chip->held_nodes));
    return !chip->evaluation_failed;
}

void jed150x_step(int pass)
{
    uint8_t pins[257] = {0}, nodes[257] = {0}, drive[257];
    if (!chip) return;
    memset(drive, LV_HIGHZ, sizeof(drive));
    for (int i = 0; i < g_value_count; i++) {
        const order_t *o = &g_order[i];
        int p = o->sym->pin;
        if (p < 1 || p > chip->package->n_pins) continue;
        if (pass == 0 && chip->pin_mc[p] >= 0 && chip->mc[chip->pin_mc[p]].used) {
            jmacro_t *m = &chip->mc[chip->pin_mc[p]];
            if (o->value == T_VAL_0 || o->value == T_VAL_1 || o->value == T_VAL_X)
                m->q = o->value == T_VAL_X ? LV_UNKNOWN :
                       o->value == T_VAL_1 ? LV_HIGH : LV_LOW;
            continue;
        }
        if (pass == 0 && chip->output_used[p] &&
            (o->value == T_VAL_0 || o->value == T_VAL_1))
            bad("ATF150x preload value targets a macrocell without active storage");
        if (o->value == T_VAL_C || o->value == T_VAL_K)
            drive[p] = g_sig_value[o->sym_index];
        else if (o->value == T_VAL_0 || o->value == T_VAL_1 || o->value == T_VAL_R)
            drive[p] = g_vec_level[o->sym_index];
        else if (o->value == T_VAL_X)
            drive[p] = LV_UNKNOWN;
    }
    if (pass == 0) {
        /* P loads storage directly. It neither clocks registers nor
         * applies asynchronous controls. Establish clock history after
         * all loads so a changed buried state cannot create a pulse. */
        memcpy(chip->drive, drive, sizeof(chip->drive));
        settle_loops();
        for (int i = 0; i < chip->device->params.n_macrocells; i++)
            if (chip->mc[i].used)
                chip->mc[i].previous_clock = (uint8_t)value(chip->mc[i].clock, 0);
        observe(pins, nodes);
        memcpy(chip->held_pins, pins, sizeof(chip->held_pins));
        memcpy(chip->held_nodes, nodes, sizeof(chip->held_nodes));
    } else if (!transition(drive, pass, pins, nodes)) {
        bad("ATF150x register/control feedback did not settle");
    }
    if (chip->evaluation_failed) bad("ATF150x combinational routing is too deep");
    for (int p = 1; p <= chip->package->n_pins; p++) {
        int sym = chip->pin_sym[p];
        if (sym < 0) continue;
        g_node_level[sym] = nodes[p];
        g_sig_out[sym] = chip->output_used[p] ? pins[p] : LV_NONE;
        g_sig_value[sym] = pins[p];
    }
}

/* Registers or a loop of logic: the outputs need not follow the inputs. */
int jed150x_sequential(void) { return chip && (chip->sequential || chip->loops); }

void jed150x_truth_pins(sim_truth_t *table)
{
    table->npins = (unsigned)chip->package->n_pins;
    snprintf(table->device, sizeof(table->device), "%s", g_device_name);
    for (unsigned p = 1; p <= table->npins; p++) {
        if (chip->output_used[p]) {
            table->role[p] = SIM_PIN_OUTPUT;
            table->outputs[table->noutputs++] = p;
        } else if (chip->pad[p] && !chip->vref_pin[p]) {
            table->role[p] = SIM_PIN_INPUT;
            if (chip->input_used[p]) table->inputs[table->ninputs++] = p;
        }
    }
}

void jed150x_clock_pins(uint8_t *pins)
{
    for (int i = 0; i < chip->device->params.n_macrocells; i++) {
        const jmacro_t *m = &chip->mc[i];
        if (!m->used) continue;
        int n = m->clock;
        while (n >= 2 && (chip->nodes[n].op == J_WIRE || chip->nodes[n].op == J_NOT ||
                          chip->nodes[n].op == J_HOLD))
            n = chip->nodes[n].a;
        if (n >= 2 && chip->nodes[n].op == J_PAD) pins[chip->nodes[n].a] = 1;
    }
}

/* Retain a decoded graph after the compiler phase releases its transient
 * allocations. Graph evaluation and state changes use the same engine as
 * csim; traversal of reachable paired states lives in jedcompare. */
typedef struct {
    jdevice_t device;
    sim_truth_t pins;
    uint8_t powerup[128];
} jseq_t;

static const sim_seq_ops_t jseq_ops;

sim_seq_model_t *jed150x_seq_copy(char *error, size_t size)
{
    jseq_t *model = calloc(1, sizeof(*model));
    if (!model) {
        snprintf(error, size, "out of memory for sequential model");
        return NULL;
    }
    model->device = *chip;
    size_t bytes = (size_t)chip->nnodes * sizeof(*chip->nodes);
    model->device.nodes = malloc(bytes);
    if (!model->device.nodes) {
        free(model);
        snprintf(error, size, "out of memory for sequential logic graph");
        return NULL;
    }
    memcpy(model->device.nodes, chip->nodes, bytes);
    model->device.fuses = NULL;
    jed150x_truth_pins(&model->pins);
    jdevice_t *saved = chip;
    chip = &model->device;
    jed150x_powerup();
    for (int i = 0; i < chip->device->params.n_macrocells; i++)
        model->powerup[i] = chip->mc[i].q;
    chip = saved;
    sim_seq_model_t *result = sim_seq_create(model, &jseq_ops);
    if (result && chip->package->balls)
        for (int p = 1; p <= chip->package->n_pins; p++)
            sim_seq_set_ball(result, (unsigned)p, chip->package->balls[p-1].name);
    if (!result) {
        free(model->device.nodes);
        free(model);
        snprintf(error, size, "out of memory for sequential model");
    }
    return result;
}

static const sim_truth_t *jseq_pins(const void *context)
{
    const jseq_t *model = context;
    return &model->pins;
}

static size_t jseq_size(const void *context)
{
    const jseq_t *model = context;
    size_t size = 1;  /* whether initial input settling has happened */
    for (int i = 0; i < model->device.device->params.n_macrocells; i++)
        if (model->device.mc[i].used) size += 2;
    if (model->device.power_down)
        for (int p = 1; p <= model->device.package->n_pins; p++)
            if (model->device.output_used[p]) size += 2;
    for (int p = 1; p <= model->device.package->n_pins; p++)
        if (model->device.termination[p] == 1) size++;
    if (model->device.loops) size += (size_t)model->device.nholds;
    return size;
}

static void save_state(unsigned char *state, int initialized)
{
    *state++ = (unsigned char)initialized;
    for (int i = 0; i < chip->device->params.n_macrocells; i++) {
        if (!chip->mc[i].used) continue;
        *state++ = chip->mc[i].q;
        *state++ = chip->mc[i].previous_clock;
    }
    if (chip->power_down)
        for (int p = 1; p <= chip->package->n_pins; p++) {
            if (!chip->output_used[p]) continue;
            *state++ = chip->held_pins[p];
            *state++ = chip->held_nodes[p];
        }
    for (int p = 1; p <= chip->package->n_pins; p++)
        if (chip->termination[p] == 1) *state++ = chip->keeper[p];
    if (chip->loops)
        for (int i = 0; i < chip->nholds; i++) {
            const jnode_t *h = &chip->nodes[chip->holds[i]];
            *state++ = (unsigned char)(h->held | (h->oscillating ? 0x80 : 0));
        }
}

static void jseq_initial(void *context, unsigned char *state)
{
    jseq_t *model = context;
    jdevice_t *saved = chip;
    chip = &model->device;
    jed150x_powerup();
    save_state(state, 0);
    chip = saved;
}

static int drive_level(int code)
{
    return code == SIM_SEQ_X ? LV_UNKNOWN :
           SIM_SEQ_UNDRIVEN_CODE(code) ? LV_HIGHZ :
           code ? LV_HIGH : LV_LOW;
}

static int jseq_step(void *context, const unsigned char *state,
                     unsigned char *next, const unsigned char *inputs,
                     unsigned flags, unsigned char *outputs,
                     unsigned char *status, char *error, size_t size)
{
    jseq_t *model = context;
    jdevice_t *saved = chip;
    int success = 0;
    int initialized = *state++;
    uint8_t pins[257] = {0}, nodes[257] = {0}, drive[257];
    chip = &model->device;
    for (int i = 0; i < chip->device->params.n_macrocells; i++) {
        if (!chip->mc[i].used) continue;
        chip->mc[i].q = *state++;
        chip->mc[i].previous_clock = *state++;
    }
    if (chip->power_down)
        for (int p = 1; p <= chip->package->n_pins; p++) {
            if (!chip->output_used[p]) continue;
            chip->held_pins[p] = *state++;
            chip->held_nodes[p] = *state++;
        }
    memset(drive, LV_HIGHZ, sizeof(drive));
    memset(chip->keeper, LV_UNKNOWN, sizeof(chip->keeper));
    for (int p = 1; p <= chip->package->n_pins; p++)
        if (chip->termination[p] == 1) chip->keeper[p] = *state++;
    if (chip->loops)
        for (int i = 0; i < chip->nholds; i++, state++) {
            jnode_t *h = &chip->nodes[chip->holds[i]];
            h->held = *state & 0x7f;
            h->oscillating = (*state & 0x80) != 0;
        }
    for (unsigned i = 0; i < model->pins.ninputs; i++) {
        unsigned p = model->pins.inputs[i];
        drive[p] = (uint8_t)drive_level(inputs[p]);
    }
    if (flags & SIM_SEQ_DRIVE_OUTPUTS)
        for (unsigned i = 0; i < model->pins.noutputs; i++) {
            unsigned p = model->pins.outputs[i];
            drive[p] = (uint8_t)drive_level(inputs[p]);
        }
    if (!initialized && chip->power_down) {
        /* A preload also changes the output level held when power-down
         * is asserted in the first vector. It does not clock storage. */
        memset(chip->drive, LV_HIGHZ, sizeof(chip->drive));
        clear_cache();
        observe(chip->held_pins, chip->held_nodes);
    }
    if (!transition(drive, 1, pins, nodes) || !transition(drive, 2, pins, nodes)) {
        snprintf(error, size, "register/control feedback did not settle");
        goto done;
    }
    if (chip->evaluation_failed) {
        snprintf(error, size, "combinational routing is too deep");
        goto done;
    }
    memset(outputs, 0, SIM_TRUTH_PINS);
    for (unsigned i = 0; i < model->pins.noutputs; i++) {
        unsigned p = model->pins.outputs[i];
        switch (pins[p]) {
        case LV_LOW: outputs[p] = '0'; break;
        case LV_HIGH: outputs[p] = '1'; break;
        case LV_HIGHZ: outputs[p] = 'Z'; break;
        default: outputs[p] = 'X'; break;
        }
        if (chip->unstable[p]) status[p] |= SIM_SEQ_UNSTABLE;
    }
    save_state(next, 1);
    success = 1;
done:
    chip = saved;
    return success;
}

static void jseq_free(void *context)
{
    jseq_t *model = context;
    if (model) {
        free(model->device.nodes);
        free(model);
    }
}

static unsigned jseq_storage_count(const void *context)
{
    const jseq_t *model = context;
    unsigned count = 0;
    for (int i = 0; i < model->device.device->params.n_macrocells; i++)
        count += model->device.mc[i].used != 0;
    return count;
}

static int jseq_storage(const void *context, unsigned index, char *name,
                         size_t size, unsigned char *powerup)
{
    const jseq_t *model = context;
    for (int i = 0; i < model->device.device->params.n_macrocells; i++) {
        if (!model->device.mc[i].used || index--) continue;
        snprintf(name, size, "MC%d", i + 1);
        int level = model->powerup[i];
        *powerup = level == LV_LOW ? '0' : level == LV_HIGH ? '1' : 'X';
        return 1;
    }
    return 0;
}

/* State layout of save_state(): storage index i is the i-th used
 * macrocell, with Q and clock history. */
static int jseq_set_storage(void *context, unsigned char *state,
                            unsigned index, int value)
{
    const jseq_t *model = context;
    if (index >= jseq_storage_count(model)) return 0;
    state[1 + 2 * index] = (unsigned char)(value == SIM_SEQ_X ? LV_UNKNOWN :
                                           value ? LV_HIGH : LV_LOW);
    return 1;
}

static int jseq_storage_value(const void *context, const unsigned char *state,
                              unsigned index)
{
    const jseq_t *model = context;
    if (index >= jseq_storage_count(model)) return 0;
    int level = state[1 + 2 * index];
    return level == LV_LOW ? '0' : level == LV_HIGH ? '1' : 'X';
}

/* Every byte after the first holds a level (a loop's level with its
 * oscillation flag in bit 7). */
static int jseq_unknown(const void *context, const unsigned char *state, unsigned char *unknown)
{
    size_t n = jseq_size(context);
    int count = 0;
    unknown[0] = 0;
    for (size_t i = 1; i < n; i++) {
        unknown[i] = (state[i] & 0x7f) == LV_UNKNOWN;
        count += unknown[i];
    }
    return count;
}

/* The layout of save_state(). */
static int jseq_keepers(const void *context, unsigned *pin)
{
    const jseq_t *model = context;
    const jdevice_t *d = &model->device;
    size_t at = 1;
    int count = 0;
    memset(pin, 0, jseq_size(context) * sizeof(*pin));
    for (int i = 0; i < d->device->params.n_macrocells; i++)
        if (d->mc[i].used) at += 2;
    if (d->power_down)
        for (int p = 1; p <= d->package->n_pins; p++)
            if (d->output_used[p]) at += 2;
    for (int p = 1; p <= d->package->n_pins; p++)
        if (d->termination[p] == 1) {
            pin[at++] = (unsigned)p;
            count++;
        }
    return count;
}

static const sim_seq_ops_t jseq_ops = {
    jseq_pins, jseq_size, jseq_initial, jseq_step, jseq_free,
    jseq_storage_count, jseq_storage, jseq_set_storage, jseq_storage_value, jseq_unknown,
    jseq_keepers
};

/* -------------------------------------------------------------------------
 * Equations: the graph read back as sums of products. A macrocell is
 * named after its pin when the pin is an output, else MCn (a buried
 * node); register Q, combinational feedback and a pin read through its
 * pad (.io) are literals, and a foldback is the intermediate MCn.fb.
 * ------------------------------------------------------------------------- */
enum { EQ150_PRODUCTS = 4096 };
enum { LEAF_NONE, LEAF_Q, LEAF_FEEDBACK, LEAF_FOLDBACK };

typedef struct {
    unsigned n;
    sim_eq_literal_t *l;
} jprod_t;

typedef struct {
    jprod_t *p;
    unsigned n;
} jsop_t;

typedef struct {
    sim_equations_t *e;
    uint8_t *leaf;              /* per graph node */
    int *leaf_mc;
    uint8_t need_q[128], need_logic[128], need_fb[128];
    uint8_t done_q[128], done_logic[128], done_fb[128];
    int overflow;
} jwalk_t;

static void sop_free(jsop_t *s)
{
    for (unsigned i = 0; i < s->n; i++) free(s->p[i].l);
    free(s->p);
    s->p = NULL;
    s->n = 0;
}

static void sop_push(jwalk_t *w, jsop_t *s, const sim_eq_literal_t *l, unsigned n)
{
    if (s->n >= EQ150_PRODUCTS) {
        w->overflow = 1;
        return;
    }
    if (!s->p || !(s->n & (s->n - 1))) {
        jprod_t *grown = realloc(s->p, (size_t)(s->n ? s->n * 2 : 1) * sizeof(*grown));
        if (!grown) fatal_error(ERR_OUT_OF_MEMORY, "equations");
        s->p = grown;
    }
    jprod_t *p = &s->p[s->n++];
    p->n = n;
    p->l = malloc((n ? n : 1) * sizeof(*p->l));
    if (!p->l) fatal_error(ERR_OUT_OF_MEMORY, "equations");
    if (n) memcpy(p->l, l, n * sizeof(*l));
}

static jsop_t sop_constant(jwalk_t *w, int one)
{
    jsop_t r = {NULL, 0};
    if (one) sop_push(w, &r, NULL, 0);
    return r;
}

static jsop_t sop_or(jsop_t a, jsop_t b, jwalk_t *w)
{
    for (unsigned i = 0; i < b.n; i++) sop_push(w, &a, b.p[i].l, b.p[i].n);
    sop_free(&b);
    return a;
}

static jsop_t sop_and(jsop_t a, jsop_t b, jwalk_t *w)
{
    jsop_t r = {NULL, 0};
    sim_eq_literal_t *buffer = NULL;
    size_t capacity = 0;
    for (unsigned i = 0; i < a.n && !w->overflow; i++) {
        for (unsigned j = 0; j < b.n && !w->overflow; j++) {
            const jprod_t *x = &a.p[i], *y = &b.p[j];
            unsigned n = 0;
            int contradiction = 0;
            if (capacity < x->n + y->n + 1) {
                capacity = (x->n + y->n + 1) * 2;
                buffer = realloc(buffer, capacity * sizeof(*buffer));
                if (!buffer) fatal_error(ERR_OUT_OF_MEMORY, "equations");
            }
            for (unsigned k = 0; k < x->n; k++) buffer[n++] = x->l[k];
            for (unsigned k = 0; k < y->n && !contradiction; k++) {
                int seen = 0;
                for (unsigned m = 0; m < x->n; m++) {
                    if (x->l[m].signal != y->l[k].signal) continue;
                    if (x->l[m].negated != y->l[k].negated) contradiction = 1;
                    seen = 1;
                }
                if (!seen) buffer[n++] = y->l[k];
            }
            if (!contradiction) sop_push(w, &r, buffer, n);
        }
    }
    free(buffer);
    sop_free(&a);
    sop_free(&b);
    return r;
}

static void pin_name(int pin, char *name, size_t size, int *low, int *named)
{
    int sym = chip->pin_sym[pin];
    *low = 0;
    *named = jedec_pin_name((unsigned)pin, low) != NULL;
    if (!*named) *low = 0;
    if (sym >= 0) snprintf(name, size, "%s", g_syms[sym].name);
    else snprintf(name, size, "P%d", pin);
}

/* A design's registers power up 0, so a registered output without a .pld
 * name whose storage powers up 1 (jed150x_powerup) is described as active
 * low: as the complement of a register. */
static int registered_low(int pin, int low, int named)
{
    const jmacro_t *m;
    if (named || chip->pin_mc[pin] < 0) return low;
    m = &chip->mc[chip->pin_mc[pin]];
    if (m->output == m->state && m->cfg[C_INVERT]) return 1;
    return low;
}

/* The name of a macrocell: its pin when that is an output. */
static unsigned mc_signal(jwalk_t *w, int mc)
{
    const jmacro_t *m = &chip->mc[mc];
    char name[40];
    int low, named;
    if (m->pin && chip->output_used[m->pin]) {
        pin_name(m->pin, name, sizeof(name), &low, &named);
        low = registered_low(m->pin, low, named);
        return eq_signal(w->e, name, "", (unsigned)m->pin, SIM_EQ_OUTPUT, low, named);
    }
    snprintf(name, sizeof(name), "MC%d", mc + 1);
    return eq_signal(w->e, name, "", 0, SIM_EQ_NODE, 0, 0);
}

static unsigned pad_signal(jwalk_t *w, int pin)
{
    char name[40];
    int low, named;
    pin_name(pin, name, sizeof(name), &low, &named);
    if (chip->output_used[pin]) {
        /* The pad of an output pin: the pin read back. */
        mc_signal(w, chip->pin_mc[pin]);
        low = registered_low(pin, low, named);
        return eq_signal(w->e, name, "io", (unsigned)pin, SIM_EQ_OUTPUT, low, named);
    }
    return eq_signal(w->e, name, "", (unsigned)pin, SIM_EQ_INPUT, low, named);
}

/* The register of a macrocell with a combinational output has no CUPL
 * name of its own. */
static unsigned q_signal(jwalk_t *w, int mc)
{
    const jmacro_t *m = &chip->mc[mc];
    if (m->pin && chip->output_used[m->pin] && m->output != m->state) {
        char name[40];
        snprintf(name, sizeof(name), "MC%dQ", mc + 1);
        eq_note(w->e, "A register behind a combinational output is shown as node MCnQ.");
        return eq_signal(w->e, name, "", 0, SIM_EQ_NODE, 0, 0);
    }
    return mc_signal(w, mc);
}

static jsop_t sop_literal(jwalk_t *w, unsigned signal, int negated)
{
    jsop_t r = {NULL, 0};
    sim_eq_literal_t l;
    l.signal = signal;
    l.negated = (unsigned char)((negated != 0) ^ w->e->signals[signal].low);
    sop_push(w, &r, &l, 1);
    return r;
}

static jsop_t expand(jwalk_t *w, int id, int negated, int depth)
{
    const jnode_t *n = &chip->nodes[id];
    jsop_t none = {NULL, 0};
    if (depth > J_MAX_DEPTH) bad("ATF150x combinational routing is too deep");
    if (w->overflow) return none;
    int mc = w->leaf_mc[id];
    switch (w->leaf[id]) {
    case LEAF_Q:
        w->need_q[mc] = 1;
        return sop_literal(w, q_signal(w, mc), negated);
    case LEAF_FEEDBACK:
        if (n->a == chip->mc[mc].state) {
            w->need_q[mc] = 1;
            return sop_literal(w, q_signal(w, mc), negated);
        }
        w->need_logic[mc] = 1;
        return sop_literal(w, mc_signal(w, mc), negated);
    case LEAF_FOLDBACK: {
        char name[40];
        snprintf(name, sizeof(name), "MC%d", mc + 1);
        w->need_fb[mc] = 1;
        return sop_literal(w, eq_signal(w->e, name, "fb", 0, SIM_EQ_INTERMEDIATE, 0, 0),
                           negated);
    }
    default: break;
    }
    switch (n->op) {
    case J_CONST: return sop_constant(w, (n->a == LV_HIGH) ^ (negated != 0));
    case J_WIRE:
    case J_HOLD: return expand(w, n->a, negated, depth + 1);
    case J_NOT: return expand(w, n->a, !negated, depth + 1);
    case J_PAD: return sop_literal(w, pad_signal(w, n->a), negated);
    case J_STATE:
        w->need_q[n->a] = 1;
        return sop_literal(w, q_signal(w, n->a), negated);
    case J_AND:
    case J_OR:
        if ((n->op == J_AND) != (negated != 0))
            return sop_and(expand(w, n->a, negated, depth + 1),
                           expand(w, n->b, negated, depth + 1), w);
        return sop_or(expand(w, n->a, negated, depth + 1),
                      expand(w, n->b, negated, depth + 1), w);
    case J_XOR: {
        /* a $ b = a & !b # !a & b; its complement a & b # !a & !b. */
        jsop_t x = sop_and(expand(w, n->a, 0, depth + 1),
                           expand(w, n->b, !negated, depth + 1), w);
        jsop_t y = sop_and(expand(w, n->a, 1, depth + 1),
                           expand(w, n->b, negated, depth + 1), w);
        return sop_or(x, y, w);
    }
    default:
        bad("ATF150x logic graph has an invalid node");
        return none;
    }
}

static void add_sop(jwalk_t *w, unsigned index, int group, jsop_t s)
{
    for (unsigned i = 0; i < s.n; i++)
        eq_add_term(w->e, &w->e->equations[index], group, s.p[i].l, s.p[i].n, 0);
    sop_free(&s);
}

/* lhs.ext = node; an XOR at the top stays two groups. For the value of
 * a macrocell (main) an inversion at the top moves to the left and the
 * polarity of the pin applies; controls keep theirs on the right. */
static void equation(jwalk_t *w, unsigned signal, const char *ext, int id, int main)
{
    unsigned index = w->e->nequations;
    int negated = 0;
    eq_equation(w->e, signal, ext);
    w->overflow = 0;
    while (w->leaf[id] == LEAF_NONE &&
           (chip->nodes[id].op == J_WIRE || chip->nodes[id].op == J_HOLD ||
            (main && chip->nodes[id].op == J_NOT))) {
        negated ^= chip->nodes[id].op == J_NOT;
        id = chip->nodes[id].a;
    }
    w->e->equations[index].negated =
        (unsigned char)(negated ^ (main && w->e->signals[signal].low));
    if (w->leaf[id] == LEAF_NONE && chip->nodes[id].op == J_XOR) {
        int a = chip->nodes[id].a, b = chip->nodes[id].b;
        w->e->equations[index].ngroups = 2;
        add_sop(w, index, 0, expand(w, a, 0, 0));
        add_sop(w, index, 1, expand(w, b, 0, 0));
    } else {
        add_sop(w, index, 0, expand(w, id, 0, 0));
    }
    if (w->overflow) w->e->equations[index].truncated = 1;
}

static int constant_node(int id, int value)
{
    while (chip->nodes[id].op == J_WIRE || chip->nodes[id].op == J_HOLD) id = chip->nodes[id].a;
    return id == value;
}

static void storage_equations(jwalk_t *w, int mc)
{
    const jmacro_t *m = &chip->mc[mc];
    unsigned q = q_signal(w, mc);
    int latch = !m->cfg[C_STORAGE];
    equation(w, q, latch ? "l" : m->toggle ? "t" : "d", m->data, 1);
    equation(w, q, latch ? "le" : "ck", m->clock, 0);
    if (!constant_node(m->enable, 1)) equation(w, q, "ce", m->enable, 0);
    /* The clear of an active-low register sets the signal: its preset. */
    int low = w->e->signals[q].low;
    if (!constant_node(m->clear, 0)) equation(w, q, low ? "ap" : "ar", m->clear, 0);
    if (!constant_node(m->preset, 0)) equation(w, q, low ? "ar" : "ap", m->preset, 0);
}

void jed150x_equations(sim_equations_t *e)
{
    jwalk_t *w = alloc_tracked(sizeof(*w), "equations");
    int count = chip->device->params.n_macrocells;
    memset(w, 0, sizeof(*w));
    w->e = e;
    w->leaf = alloc_tracked((size_t)chip->nnodes, "equations");
    w->leaf_mc = alloc_tracked((size_t)chip->nnodes * sizeof(int), "equations");
    memset(w->leaf, LEAF_NONE, (size_t)chip->nnodes);
    for (int i = 0; i < count; i++) {
        const jmacro_t *m = &chip->mc[i];
        w->leaf[m->state] = LEAF_Q;
        w->leaf[m->feedback] = LEAF_FEEDBACK;
        w->leaf[m->foldback] = LEAF_FOLDBACK;
        w->leaf_mc[m->state] = w->leaf_mc[m->feedback] = w->leaf_mc[m->foldback] = i;
    }
    e->npins = (unsigned)chip->package->n_pins;
    snprintf(e->device, sizeof(e->device), "%s", g_device_name);
    /* Inputs first, in pin order, so that the declarations read well. */
    for (int p = 1; p <= chip->package->n_pins; p++)
        if (chip->input_used[p] && !chip->pd_pin[p] && !chip->output_used[p]) pad_signal(w, p);
    for (int i = 0; i < count; i++) {
        const jmacro_t *m = &chip->mc[i];
        if (!m->pin || !chip->output_used[m->pin]) continue;
        unsigned y = mc_signal(w, i);
        if (m->output == m->state) {
            w->need_q[i] = 1;
            e->signals[y].role = SIM_EQ_REGISTERED;
        } else {
            equation(w, y, "", m->output, 1);
            w->done_logic[i] = 1;
        }
        if (!constant_node(m->oe, 1) || m->cfg[C_OPEN_DRAIN]) {
            equation(w, y, "oe", m->oe, 0);
            if (m->cfg[C_OPEN_DRAIN]) {
                /* A high output floats: the enable alone does not say so. */
                eq_note(e, "Open-drain outputs are marked in comments only.");
                snprintf(e->equations[e->nequations - 1].comment,
                         sizeof(e->equations[0].comment), "open drain");
            }
        }
    }
    for (int changed = 1; changed;) {
        changed = 0;
        for (int i = 0; i < count; i++) {
            const jmacro_t *m = &chip->mc[i];
            if (w->need_q[i] && !w->done_q[i]) {
                w->done_q[i] = changed = 1;
                storage_equations(w, i);
            }
            if (w->need_logic[i] && !w->done_logic[i]) {
                w->done_logic[i] = changed = 1;
                equation(w, mc_signal(w, i), "", m->logic, 1);
            }
            if (w->need_fb[i] && !w->done_fb[i]) {
                char name[40];
                w->done_fb[i] = changed = 1;
                snprintf(name, sizeof(name), "MC%d", i + 1);
                unsigned fb = eq_signal(e, name, "fb", 0, SIM_EQ_INTERMEDIATE, 0, 0);
                unsigned index = e->nequations;
                /* A foldback stays a sum: no inversion on the left. */
                eq_equation(e, fb, "");
                w->overflow = 0;
                add_sop(w, index, 0, expand(w, chip->nodes[m->foldback].a, 0, 0));
                if (w->overflow) e->equations[index].truncated = 1;
            }
        }
    }
    if (chip->power_down) eq_note(e, "Power-down pins are not described.");
}

/* Export the live gates before the diagnostic equation walker expands
 * them into products. Unused configuration bits do not create logic. */
void jed150x_project_check(void)
{
    if (!chip) bad("native CUPL projects require an ATF150x AS fuse map");
    if (chip->be) bad("ATF150x BE projects need a BE fitter profile");
    if (chip->power_down) bad("ATF150x project cannot preserve power-down controls");
    if (chip->loops) bad("ATF150x project cannot preserve combinational hold loops");
}

/* The device options of the map; the configuration bits are those
 * fit150x writes (src/fit150x/jed.c, jed_map_device_bits). */
void jed150x_options(sim_options_t *o)
{
    snprintf(o->family, sizeof(o->family), "%s", chip->be ? "atf150x-be" : "atf150x");
    sim_option_add(o, "jtag", "%s", chip->jtag ? "on" : "off");
    if (!chip->be) {
        static const char *const pins[3] = {"gck0", "gck1", "gck2"};
        char itd[24] = "";
        sim_option_add(o, "pin-keep", "%s", chip->config[30] ? "off" : "on");
        sim_option_add(o, "power-reset", "%s", chip->config[6] ? "off" : "on");
        if (chip->jtag) {
            sim_option_add(o, "tdi-pullup", "%s", chip->config[7] ? "off" : "on");
            sim_option_add(o, "tms-pullup", "%s", chip->config[8] ? "off" : "on");
        }
        for (int k = 0; k < 3; k++)
            if (!chip->config[11 - k])
                snprintf(itd + strlen(itd), sizeof(itd) - strlen(itd), "%s%s", *itd ? "," : "", pins[k]);
        sim_option_add(o, "input-transition-detection", "%s", *itd ? itd : "off");
        sim_option_add(o, "power-down", "%s", chip->power_down ? "on" : "off");
    }
    unsigned ues = 0;
    for (int i = 0; i < 16; i++)
        ues = ues << 1 | (chip->fuses[chip->device->jedec->ues_bits_addr + i] & 1u);
    sim_option_add(o, "user-code", "0x%04X", ues);
    for (int p = 1; p <= chip->package->n_pins; p++) {
        if (chip->pin_mc[p] < 0 || !chip->output_used[p]) continue;
        const jmacro_t *m = &chip->mc[chip->pin_mc[p]];
        char key[40];
        snprintf(key, sizeof(key), "pin %d slew", p);
        sim_option_add(o, key, "%s", m->cfg[C_SLEW] ? "slow" : "fast");
        snprintf(key, sizeof(key), "pin %d open-drain", p);
        sim_option_add(o, key, "%s", m->cfg[C_OPEN_DRAIN] ? "on" : "off");
        snprintf(key, sizeof(key), "pin %d power", p);
        sim_option_add(o, key, "%s", m->cfg[C_LOW_POWER] ? "low" : "standard");
    }
}

void jed150x_graph(graph_t *g)
{
    static const enum gate kind[] = {
        [J_CONST] = G_CONST, [J_WIRE] = G_WIRE, [J_NOT] = G_NOT,
        [J_AND] = G_AND, [J_OR] = G_OR, [J_XOR] = G_XOR,
        [J_PAD] = G_PAD, [J_STATE] = G_STATE, [J_HOLD] = G_WIRE
    };
    if (chip->loops) bad("portable export cannot represent a combinational hold loop");
    if (chip->power_down) bad("portable export cannot represent ATF150x power-down inputs");

    int count = chip->device->params.n_macrocells;
    graph_init(g, g_device_name, chip->nnodes, chip->package->n_pins, count);
    for (int i = 2; i < chip->nnodes; i++) {
        const jnode_t *n = &chip->nodes[i];
        if (!n->used) continue;
        if (n->op == J_INVALID) bad("invalid live logic source");
        g->nets[i] = (net_t){kind[n->op], (unsigned)n->a, (unsigned)n->b};
    }
    for (unsigned pin = 1; pin <= g->npins; pin++) {
        if (!chip->input_used[pin] && !chip->output_used[pin]) continue;
        int low = 0;
        const char *label = jedec_pin_name(pin, &low);
        if (chip->package->balls)
            snprintf(g->pins[pin].ball, sizeof(g->pins[pin].ball), "%s", chip->package->balls[pin-1].name);
        g->pins[pin].named = label != NULL;
        g->pins[pin].label_low = low;
        graph_pin(g, pin, label, chip->input_used[pin], chip->output_used[pin]);
        pad_t *p = &g->pins[pin];
        p->termination = chip->termination[pin];
        if (!p->output) continue;
        const jmacro_t *m = &chip->mc[chip->pin_mc[pin]];
        p->drive = m->output;
        p->enable = m->oe;
        p->drain = m->cfg[C_OPEN_DRAIN];
        snprintf(p->cell, sizeof(p->cell), "MC%d", chip->pin_mc[pin] + 1);
    }
    for (int i = 0; i < count; i++) {
        const jmacro_t *m = &chip->mc[i];
        if (!m->used) continue;
        g->regs[i] = (storage_t){
            .q = m->state, .data = m->data, .clock = m->clock, .enable = m->enable,
            .clear = m->clear, .preset = m->preset, .toggle = m->toggle,
            .init = m->cfg[C_INVERT], .latch = !m->cfg[C_STORAGE]
        };
        snprintf(g->regs[i].cell, sizeof(g->regs[i].cell), "MC%d", i + 1);
    }
}
