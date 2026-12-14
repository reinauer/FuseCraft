/* SPDX-License-Identifier: BSD-2-Clause
 * Altera Classic. The library entry supplies the physical pin, column
 * and product-row assignments. Each group of eight sums shares an
 * asynchronous clear product and an OE / local clock product per cell.
 */
#include "sim.h"
#include "classic.h"
#include "max5000.h"
#include "equations.h"
#include <ctype.h>
#include <stdlib.h>

typedef struct {
    const char *name, *alternative, *entry;
    unsigned cells, width, pins, bits;
    int pga;
} layout_t;

static const layout_t parts[] = {
    {"ep610",  "ep600i",  "ep600",    16, 40, 24, 6482, 0},
    {"ep610",  "ep600i",  "ep600lcc", 16, 40, 28, 6482, 0},
    {"ep910",  "ep900i",  "ep900",    24, 72, 40, 17402, 0},
    {"ep910",  "ep900i",  "ep900lcc", 24, 72, 44, 17402, 0},
    {"ep1810", "ep1800i", "ep1800",   48, 88, 68, 42490, 0},
    {"ep1810", "ep1800i", "ep1800",   48, 88, 68, 42490, 1}
};

void classic_devices(FILE *out)
{
    for (unsigned i = 0; i < sizeof(parts)/sizeof(*parts); i++) {
        const layout_t *d = &parts[i];
        const char *package = d->pga ? "pga" : d->pins == 68 ? "j" : d->pins % 8 ? "lcc" : "dip";
        fprintf(out, "%s%s\t%u\t%u\tdecode,step,export\n", d->name, package, d->pins, d->bits);
        fprintf(out, "%s%s\t%u\t%u\tdecode,step,export\n", d->alternative, package, d->pins, d->bits);
    }
}

static const layout_t *lookup(const char *part)
{
    for (unsigned i = 0; i < sizeof(parts)/sizeof(*parts); i++) {
        const layout_t *d = &parts[i];
        if (!strcasecmp(part, d->entry)) return d;
        const char *p = NULL;
        if (!strncasecmp(part, d->name, strlen(d->name))) p = part + strlen(d->name);
        else if (!strncasecmp(part, d->alternative, strlen(d->alternative)))
            p = part + strlen(d->alternative);
        if (!p) continue;
        if (toupper((unsigned char)*p) == 'I' && d->cells != 48) p++;
        int leaded = d->cells == 48, pga = 0;
        if (!strcasecmp(p, "pga") || !strcasecmp(p, "pga68")) {
            pga = 1;
        } else if (!strcasecmp(p, "dip") || !strcasecmp(p, "dip24") || !strcasecmp(p, "dip40")) {
            if (p[3] && atoi(p + 3) != (int)d->pins) continue;
            leaded = 0;
        } else if (!strcasecmp(p, "lcc") || !strcasecmp(p, "plcc") ||
                   !strcasecmp(p, "j28") || !strcasecmp(p, "j44") || !strcasecmp(p, "j68")) {
            if (toupper((unsigned char)*p) == 'J' && atoi(p+1) != (int)d->pins) continue;
            leaded = 1;
        } else {
            int package = toupper((unsigned char)*p);
            if (package && package != '-') {
                if (!strchr("JLPSDG", package)) return NULL;
                pga = package == 'G';
                leaded = pga || package == 'L' || package == 'J';
                p++;
                if (*p && strchr("CIM", toupper((unsigned char)*p))) p++;
                if (!strncasecmp(p, "883B", 4)) {
                    p += 4;
                    if (toupper((unsigned char)*p) == 'X') p++;
                }
            }
            if (*p == '-') {
                p++;
                if (!isdigit((unsigned char)*p)) return NULL;
                while (isdigit((unsigned char)*p)) p++;
                if (toupper((unsigned char)*p) == 'T') p++;
            }
            if (*p) return NULL;
        }
        if (pga != d->pga || leaded != (d->pins % 8 != 0)) continue;
        return d;
    }
    return NULL;
}

typedef struct {
    unsigned pin[48], clock[4], column[44], output[48], input[69];
    const unsigned char *arch;
    int owner[69];
} array_t;

static void bad_classic(const char *text)
{
    fatal_error(ERR_JEDEC_DEVICE, text);
}

static void bind_array(const layout_t *d, array_t *a)
{
    load_device_entry(d->entry);
    if (dev_header()[8] != d->pins || rd32(dev_header()+21) != d->bits)
        bad_classic("Classic device library geometry mismatch");
    for (int i = 0; i < dev_section_count(DEV_SEC_NODES); i++) {
        const uint8_t *row = dev_node(i);
        if (row[4] != 14 || rd16(row+31) != 8) continue;
        unsigned base = rd32(row+10), pin = rd16(row+2);
        unsigned cell = base / (10*d->width);
        if (cell >= d->cells || base % (10*d->width) || row[27] != d->width ||
            !pin || pin > d->pins || a->pin[cell] || a->owner[pin])
            bad_classic("invalid Classic output matrix");
        a->pin[cell] = pin;
        a->owner[pin] = (int)cell + 1;
    }
    for (unsigned i = 0; i < d->cells; i++)
        if (!a->pin[i]) bad_classic("missing Classic macrocell");
    unsigned clocks = 0;
    for (int i = 0; i < dev_section_count(DEV_SEC_PINS); i++) {
        const uint8_t *r = dev_pin(i);
        unsigned pin = rd16(r+2);
        if (r[4] || !pin || pin > d->pins) continue;
        if (r[5] == 5 && clocks < 2) a->clock[clocks++] = pin;
        if (r[7] != r[8]+1 || r[7] >= d->width || (r[8] & 1)) continue;
        unsigned pair = r[8]/2;
        if (d->cells == 48 && pair < 12) continue;
        if (a->column[pair] && a->column[pair] != pin) bad_classic("ambiguous Classic column");
        a->column[pair] = pin;
    }
    for (unsigned i = d->cells == 48 ? 12 : 0; i < d->width/2; i++)
        if (!a->column[i]) bad_classic("missing Classic input column");
    if (d->cells == 48) {
        /* Global clock columns in quadrant order A, B, C, D. */
        a->clock[0] = a->column[42];
        a->clock[1] = a->column[41];
        a->clock[2] = a->column[40];
        a->clock[3] = a->column[43];
    } else {
        if (clocks != 2) bad_classic("missing Classic clock pins");
        unsigned tmp = a->clock[0];
        a->clock[0] = a->clock[1];
        a->clock[1] = tmp;
    }
}

static unsigned input(sim_equations_t *e, array_t *a, unsigned pin)
{
    if (!a->input[pin]) {
        char name[20];
        snprintf(name, sizeof(name), "P%u", pin);
        a->input[pin] = eq_signal(e, name, a->owner[pin] ? "io" : "", pin, SIM_EQ_INPUT, 0, 0) + 1;
    }
    return a->input[pin] - 1;
}

static unsigned source(sim_equations_t *e, const layout_t *d, array_t *a,
                       unsigned cell, unsigned pair)
{
    unsigned pin = a->column[pair];
    if (d->cells == 48 && pair < 12) {
        unsigned q = cell / 12;
        unsigned local = (q & 1) ? pair : 11 - pair;
        unsigned index = q*12 + local;
        if (pair < 4 || a->arch[5*index+3]) return a->output[index];
        pin = a->pin[index];
    } else if (d->cells != 48 && a->owner[pin]) {
        unsigned index = a->owner[pin]-1;
        if (a->arch[5*index+3]) return a->output[index];
    }
    return input(e, a, pin);
}

static void product(sim_equations_t *e, const layout_t *d, array_t *a, unsigned cell,
                    sim_eq_equation_t *q, const unsigned char *row)
{
    sim_eq_literal_t terms[44];
    unsigned n = 0;
    for (unsigned col = 0; col < d->width; col += 2)
        if (!(row[col] | row[col+1])) return;
    for (unsigned col = 0; col < d->width; col += 2)
        if (!row[col] || !row[col+1])
            terms[n++] = (sim_eq_literal_t){source(e, d, a, cell, col/2), !row[col]};
    eq_add_term(e, q, 0, terms, n, 0);
}

int classic_decode(sim_equations_t *e, const char *part, const char *hint,
                   const unsigned char *fuses, unsigned count, unsigned pins)
{
    const layout_t *d = lookup(*part ? part : hint);
    if (!d) return 0;
    if (count != d->bits || (pins && pins != d->pins)) {
        char msg[192];
        snprintf(msg, sizeof(msg), "%s Classic device does not match fuse count or package",
                 *part ? part : hint);
        bad_classic(msg);
    }
    if (*part && *hint && lookup(hint) && lookup(hint) != d)
        bad_classic("Classic device and file header disagree");
    if (fuses[count-1] != fuses[count-2]) bad_classic("Classic turbo bits disagree");
    array_t a = {0};
    a.arch = fuses + d->cells*10*d->width;
    bind_array(d, &a);
    snprintf(e->device, sizeof(e->device), "%s", d->pga ? "ep1810pga" : d->entry);
    e->npins = d->pins;
    for (unsigned i = 0; i < d->cells; i++) {
        char name[20];
        snprintf(name, sizeof(name), "P%u", a.pin[i]);
        a.output[i] = eq_signal(e, name, "", a.pin[i], a.arch[5*i+4] ?
                                SIM_EQ_REGISTERED : SIM_EQ_OUTPUT, 0, 0);
    }
    for (unsigned i = 0; i < d->cells; i++) {
        unsigned out = a.output[i];
        const unsigned char *cfg = a.arch + 5*i;
        const unsigned char *row = fuses + 10*i*d->width;
        int local = cfg[1], reg = cfg[4];
        unsigned sum = out;
        if (reg && !cfg[0]) {
            /* The inverter precedes the register, including for T mode. */
            char name[20];
            snprintf(name, sizeof(name), "sum%u", i+1);
            sum = eq_signal(e, name, "", 0, SIM_EQ_INTERMEDIATE, 0, 0);
        }
        const char *ext = !reg ? "" : cfg[2] ? "t" : "d";
        sim_eq_equation_t *q = eq_equation(e, sum, sum == out ? ext : "");
        q->negated = !cfg[0];
        for (unsigned t = 0; t < 8; t++) product(e, d, &a, i, q, row + t*d->width);
        if (sum != out) {
            q = eq_equation(e, out, ext);
            sim_eq_literal_t lit = {sum, 0};
            eq_add_term(e, q, 0, &lit, 1, 0);
        }
        if (reg) {
            if (!local) q->clock = (int)input(e, &a, a.clock[i / (d->cells == 16 ? 8 : 12)]);
            product(e, d, &a, i, eq_equation(e, out, "ar"), row + 8*d->width);
        }
        if (!local || reg)
            product(e, d, &a, i, eq_equation(e, out, local ? "ck" : "oe"), row + 9*d->width);
    }
    if (d->pga) {
        for (unsigned i = 0; i < e->nsignals; i++) {
            sim_eq_signal_t *s = &e->signals[i];
            if (s->pin) classic_ball(s->pin, s->name, sizeof(s->name));
        }
    }
    return 1;
}

/* The PGA bonds alternate between the two outer rings on an 11x11
 * grid with missing corners. Start at F2 in bottom view, tracing the
 * left side upwards. A half turn gives positions 35 through 68.
 * Keep library pin numbers as stable indices for each array column. */
void classic_ball(unsigned pin, char *name, size_t size)
{
    unsigned n = (pin - 1) % 34;
    unsigned row, col;
    if (n < 8) {
        row = 5 + n/2;
        col = 2 - n%2;
    } else if (n < 11) {
        row = 9 + (n == 10);
        col = 1 + (n != 8);
    } else if (n < 25) {
        row = 9 + (n-11)%2;
        col = 3 + (n-11)/2;
    } else if (n < 28) {
        row = 9 + (n == 25);
        col = 10 + (n == 27);
    } else {
        row = 8 - (n-28)/2;
        col = 10 + n%2;
    }
    if (pin > 34) {
        row = 10 - row;
        col = 12 - col;
    }
    snprintf(name, size, "%c%u", "ABCDEFGHJKL"[row], col);
}

/* Classic programming files store eight cells in parallel. Each byte
 * describes one crosspoint in the same product of up to eight cells. */
static unsigned lane(const layout_t *d, unsigned cell, unsigned *bank)
{
    if (d->cells == 16) {
        *bank = cell/8;
        return cell%8;
    }
    if (d->cells == 24) {
        unsigned group = cell%12, pos = group%6;
        *bank = cell/12;
        if (pos == 2 || pos == 3) {
            *bank += 2;
            return pos-1 + 4*(group/6);
        }
        return (pos < 2 ? pos : pos-2) + 4*(group/6);
    }
    unsigned quarter = cell/12, group = cell%12/4;
    unsigned index = quarter == 1 || quarter == 3 ? 2-group : group;
    int backwards = quarter == 0 || quarter == 3;
    *bank = 2*index + backwards;
    return (quarter >= 2 ? 4 : 0) + (backwards ? 3-cell%4 : cell%4);
}

static unsigned crc16(const unsigned char *data, size_t size)
{
    unsigned crc = 65535;
    while (size--) {
        unsigned byte = *data++;
        for (int mask = 1; mask != 256; mask <<= 1) {
            unsigned feedback = (crc & 1) ^ !!(byte & mask);
            crc >>= 1;
            if (feedback) crc ^= 0x8408;
        }
    }
    return crc ^ 65535;
}

static int unpack(const unsigned char *data, size_t length, jed_map_t *map)
{
    if (length < 12 || memcmp(data, "POF\0", 4) || rd32(data+4) != 65536) return 0;
    unsigned packets = rd32(data+8);
    size_t at = 12;
    unsigned seen = 0, banks = 0;
    const unsigned char *matrix[7], *config = NULL;
    unsigned max5 = 0;
    const char *name = NULL;
    const layout_t *d = NULL;
    for (unsigned i = 0; i < packets; i++) {
        if (length-at < 6) return 0;
        unsigned tag = rd16(data+at), bytes = rd32(data+at+2);
        at += 6;
        if (bytes > length-at || tag > 8 || (tag != 7 && (seen & (1u << tag)))) return 0;
        const unsigned char *p = data+at;
        seen |= 1u << tag;
        if (tag >= 1 && tag <= 3) {
            if (!bytes || p[bytes-1] || memchr(p, 0, bytes-1) || banks || config) return 0;
            if (tag == 2) {
                if (bytes < 2 || bytes > 33) return 0;
                for (unsigned k = 0; k < bytes-1; k++)
                    if (p[k] < 33 || p[k] > 126) return 0;
                name = (const char *)p;
                d = lookup(name);
                if (!d && !(max5 = max5_cells(name))) return 0;
            }
        } else if (tag == 5) {
            if (bytes != 2 || rd16(p) > 1) return 0;
        } else if (tag == 7 && max5) {
            if (!max5_packet(max5, banks, p, bytes)) return 0;
            matrix[banks++] = p+12;
        } else if (tag == 7) {
            if (!d || banks == 6 || config || bytes != 12 + 10*d->width) return 0;
            unsigned stride = d->cells == 16 ? 64 : 128;
            unsigned mask = d->cells == 24 && banks >= 2 ? 0x66 : 0xff;
            if (rd16(p) != 16*(banks/2) || rd16(p+2) != stride*(banks%2) ||
                rd16(p+4) != 10 || rd16(p+6) != d->width || rd16(p+8) != mask || rd16(p+10))
                return 0;
            matrix[banks++] = p+12;
        } else if (tag == 6) {
            if (!d || banks != (d->cells == 24 ? 4 : d->cells/8)) return 0;
            unsigned first = 10*d->width*d->cells;
            if (bytes != 8 + (d->bits-first+7)/8 || rd32(p) != first ||
                rd16(p+4) != d->bits-first || rd16(p+6) != 1) return 0;
            config = p+8;
        } else if (tag == 8) {
            if (bytes != 2 || i+1 != packets || rd16(p) != crc16(data, at)) return 0;
        } else return 0;
        at += bytes;
    }
    if (at != length) return 0;
    if (max5)
        return banks == 7 && (seen & ~(1u<<3)) == 0x1a6 &&
               max5_unpack(map, max5, name, matrix);
    if (!d || !config || (seen & ~(1u<<3)) != 0x1e6) return 0;
    map->fuses = malloc(d->bits);
    map->design = malloc(strlen(name)+1);
    if (!map->fuses || !map->design) {
        jed_free(map);
        return 0;
    }
    strcpy(map->design, name);
    map->nfuses = map->qf = d->bits;
    map->pins = d->pins;
    unsigned width = d->width*10;
    for (unsigned cell = 0; cell < d->cells; cell++) {
        unsigned bank;
        unsigned bit = lane(d, cell, &bank);
        for (unsigned j = 0; j < width; j++)
            map->fuses[cell*width+j] = (matrix[bank][j] >> bit) & 1;
    }
    for (unsigned j = 0; j < d->bits-d->cells*width; j++)
        map->fuses[d->cells*width+j] = (config[j/8] >> (j%8)) & 1;
    return 1;
}

int classic_pof(FILE *fp, jed_map_t *map, char *reason, size_t length)
{
    unsigned char image[65536];
    size_t n = fread(image, 1, sizeof(image), fp);
    memset(map, 0, sizeof(*map));
    if (n < sizeof(image) && !ferror(fp) && unpack(image, n, map)) return 1;
    snprintf(reason, length, "invalid or unsupported Altera POF packet, geometry or CRC");
    return 0;
}
