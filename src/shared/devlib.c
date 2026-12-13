/*
 * devlib.c - reading the device libraries (.dl), see devlib.h.
 */
#include "platform.h"
#include <string.h>
#include "devlib.h"

int dl_pls_sequencer_registers(const char *name, const uint8_t *header)
{
    if (header[8] != 20 || header[0x11] != 3 ||
        rd32(header + 0x15) != 2108) return 0;
    if (strcasecmp(name, "f155") == 0) return 4;
    if (strcasecmp(name, "f157") == 0) return 6;
    if (strcasecmp(name, "f159") == 0) return 8;
    return 0;
}

int dl_pls_bank_enable_fuse(const char *name, const uint8_t *header,
                            unsigned pin)
{
    int registers = dl_pls_sequencer_registers(name, header);
    if (registers == 4 && pin >= 14 && pin <= 17)
        return pin < 16 ? 2104 : 2106;
    if (registers == 6 && pin >= 13 && pin <= 18)
        return pin < 17 ? 2106 : 2104;
    if (registers == 8 && pin >= 12 && pin <= 19)
        return pin < 16 ? 2104 : 2106;
    return -1;
}

int dl_pls_bank_enable_node(const char *name, const uint8_t *header,
                            const uint8_t *node, const uint8_t *array)
{
    int fuse = dl_pls_bank_enable_fuse(name, header, rd16(node + 2));
    if (fuse < 0 || node[4] != 2 || node[5] != 4 || node[0x1b] != 1 ||
        node[0x24] != 0 ||
        rd16(node + 7) != 0 || rd32(node + 10) != (unsigned)fuse)
        return -1;
    if (rd16(array) != rd16(node) || rd16(array + 2) != 0 ||
        array[4] != 14 || array[5] != 1 || rd32(array + 10) != 0 ||
        array[0x1b] != 2 || rd16(array + 0x1f) != 1 || array[0x24] != 3)
        return -1;
    return fuse;
}

int dl_read_header(FILE *fp, uint8_t *header)
{
    if (fread(header, 1, DL_HEADER_SIZE, fp) != DL_HEADER_SIZE) {
        return DL_NO_HEADER;
    }
    if (rd16(header) != DL_MAGIC) {
        return DL_BAD_MAGIC;
    }
    if (rd16(header + 2) != DL_ACCESS_KEY) {
        return DL_BAD_KEY;
    }
    return DL_OK;
}

int dl_find_device(FILE *fp, const char *name, int match, uint8_t *entry)
{
    if (fseek(fp, DL_HEADER_SIZE, SEEK_SET) != 0) {
        return 0;
    }
    for (int i = 0; i < DL_MAX_ENTRIES; i++) {
        char entry_name[DL_ENTRY_NAME_SIZE + 1];
        if (fread(entry, 1, DL_ENTRY_SIZE, fp) != DL_ENTRY_SIZE) {
            break;
        }
        memcpy(entry_name, entry, DL_ENTRY_NAME_SIZE);
        entry_name[DL_ENTRY_NAME_SIZE] = '\0';
        if ((entry[DL_ENTRY_FLAGS] & 1) != 0 &&
            (match == DL_IGNORE_CASE ? strcasecmp(name, entry_name) : strcmp(name, entry_name)) == 0) {
            return 1;
        }
    }
    return 0;
}

int dl_seek_image(FILE *fp, const uint8_t *entry)
{
    return fseek(fp, (long)dl_image_offset(entry), SEEK_SET) == 0;
}

size_t dl_read_image(FILE *fp, uint8_t *image, size_t size)
{
    size_t done = 0;
    while (done < size) {
        size_t chunk = size - done < DL_READ_BLOCK ? size - done : DL_READ_BLOCK;
        size_t got = fread(image + done, 1, chunk, fp);
        done += got;
        if (got < chunk) {
            break;
        }
    }
    return done;
}

/* A bounded view of fixed-width records in an image section. */
static uint8_t *image_records(uint8_t *image, size_t size, unsigned section,
                              unsigned width, unsigned *count)
{
    *count = 0;
    if (size < DL_SECTIONS * DL_SECTION_HEADER_SIZE || section >= DL_SECTIONS) {
        return NULL;
    }
    const uint8_t *header = image + section * DL_SECTION_HEADER_SIZE;
    size_t offset = rd32(header + 8);
    unsigned n = rd16(header + 4);
    if (rd16(header + 6) != width || offset > size || n > (size - offset) / width ||
        (n != 0 && offset < DL_SECTIONS * DL_SECTION_HEADER_SIZE)) {
        return NULL;
    }
    *count = n;
    return image + offset;
}

static void correct_vp8_enable_pin(uint8_t *image, size_t size)
{
    unsigned pin_count, count;
    const uint8_t *pins = image_records(image, size, 6, 16, &pin_count);
    uint8_t *links = image_records(image, size, 10, 13, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *c = links + 13 * i;
        if (rd16(c + 5) != 0x11) {
            continue;
        }
        /* Resolve the enable by its pin record's line, not the stale
         * package number in the registered-mode connection record. */
        for (unsigned j = 0; j < pin_count; j++) {
            const uint8_t *p = pins + 16 * j;
            if (rd16(p) == rd16(c) && p[5] == 9) {
                wr16(c + 2, rd16(p + 2));
                break;
            }
        }
    }
}

/* A simple-mode output reference reads the pad without selecting input
 * mode. The default AC1 initializer still enables input-only uses. */
static void correct_gal16z8_simple_feedback(uint8_t *image, size_t size, int lcc)
{
    unsigned count, pin_count, node_count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd16(h + 8) != (lcc ? 28 : 24) ||
        h[2] != (lcc ? 14 : 12) || h[3] != (lcc ? 28 : 24) ||
        h[17] != 0 || rd32(h + 21) != 2195 || rd16(h + 25) != 0)
        return;
    static const unsigned cells[] = {0, 1, 2, 5, 6, 7};
    static const unsigned pins[2][6] = {{22, 21, 20, 17, 16, 15}, {26, 25, 24, 20, 19, 18}};
    uint8_t *rows = image_records(image, size, 6, 16, &pin_count);
    const uint8_t *nodes = image_records(image, size, 7, 39, &node_count);
    uint8_t *feedback[6] = {0};
    for (unsigned cell = 0; cell < 6; cell++) {
        unsigned array_matches = 0;
        for (unsigned i = 0; i < pin_count; i++) {
            uint8_t *p = rows + 16 * i;
            if (rd16(p + 2) != pins[lcc][cell] || p[4] || p[5] || p[6] ||
                p[7] != 6 + 4 * cell || p[8] != 7 + 4 * cell ||
                p[10] != 1 || p[11] != 1 || rd32(p + 12) != 2120 + cells[cell])
                continue;
            if (feedback[cell]) return;
            feedback[cell] = p;
        }
        for (unsigned i = 0; i < node_count; i++) {
            const uint8_t *n = nodes + 39 * i;
            if (rd16(n) == cells[cell] + 1 && rd16(n + 2) == pins[lcc][cell] &&
                n[4] == 14 && n[5] == 1 && rd32(n + 10) == 256 * cells[cell] &&
                n[27] == 32 && rd16(n + 31) == 8 && n[33] == 0)
                array_matches++;
        }
        if (!feedback[cell] || array_matches != 1) return;
    }
    for (unsigned cell = 0; cell < 6; cell++) {
        feedback[cell][5] = 7;
        memset(feedback[cell] + 10, 0, 6);
    }
}

static void correct_v8h_complex_mode(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *init = image_records(image, size, 9, 9, &count);
    int nonregistered = 0;
    for (unsigned i = 0; i < count; i++) {
        const uint8_t *r = init + 9 * i;
        if (rd32(r) == 2192 && rd32(r + 4) == 2192 && r[8] == 1) {
            nonregistered = 1;
        }
    }
    if (!nonregistered) {
        return;
    }
    for (unsigned i = 0; i < count; i++) {
        uint8_t *r = init + 9 * i;
        /* SG0/SG1 = 1/1 selects product-term output enable. The 1/0
         * setting instead selects simple outputs or dedicated inputs. */
        if (rd32(r) == 2193 && rd32(r + 4) == 2193 && r[8] == 0) {
            r[8] = 1;
        }
    }
}

static void correct_v8h_simple_input(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *pins = image_records(image, size, 6, 16, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *p = pins + 16 * i;
        /* The unlatched input on line 16 names ground pin 20 instead
         * of pin 12. Require the matching LQ route before changing it. */
        if (rd16(p) != 16 || rd16(p + 2) != 20 || p[4] != 0 || p[5] != 0 ||
            p[7] != 30 || p[8] != 31 || p[10] != 1 || p[11] != 1 ||
            rd32(p + 12) != 2209) {
            continue;
        }
        for (unsigned j = 0; j < count; j++) {
            const uint8_t *q = pins + 16 * j;
            if (rd16(q) == rd16(p) && rd16(q + 2) == 12 &&
                q[4] == 0x18 && q[5] == 0 && q[10] == 0 &&
                memcmp(q + 6, p + 6, 4) == 0 &&
                memcmp(q + 11, p + 11, 5) == 0) {
                wr16(p + 2, rd16(q + 2));
                break;
            }
        }
    }
}

/* PAL10H20G8 PLCC pin 2 is the first latch gate; pin 1 is NC. */
static void correct_ecl_g8_plcc_gate(uint8_t *image, size_t size)
{
    unsigned count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd16(h) != 2 || h[2] != 14 || h[3] != 28 ||
        rd16(h + 8) != 28 || h[10] != 8 || h[11] != 4 || h[17] != 1 ||
        rd32(h + 21) != 1352 || rd16(h + 25) != 8 || rd16(h + 27) != 8 ||
        rd16(h + 29) != 32 || rd16(h + 39) != 5)
        return;
    uint8_t *pins = image_records(image, size, 6, 16, &count);
    if (count != 28) return;
    uint8_t *gate = NULL;
    unsigned nc_count = 0;
    for (unsigned i = 0; i < count; i++) {
        uint8_t *p = pins + 16 * i;
        if (rd16(p + 2) == 2) return;
        if (rd16(p) == 2 && rd16(p + 2) == 1 && !p[4] && p[5] == 12 &&
            !p[6] && p[7] == 2 && p[8] == 3 && !p[10] && !p[11] &&
            !rd32(p + 12)) {
            if (gate) return;
            gate = p;
        }
        if (rd16(p) == 25 && rd16(p + 2) == 1 && !p[4] && p[5] == 19 &&
            !p[6] && !p[7] && !p[8] && !p[10] && !p[11] && !rd32(p + 12))
            nc_count++;
    }
    uint8_t *links = image_records(image, size, 10, 13, &count);
    if (count != 10 || !gate || nc_count != 1) return;
    uint8_t *link = NULL;
    for (unsigned i = 0; i < count; i++) {
        uint8_t *p = links + 13 * i;
        if (rd16(p) == 2 && rd16(p + 2) == 1 && !p[4] && p[5] == 29 &&
            !p[6] && rd16(p + 7) == 1 && p[9] == 1 && p[10] == 1 &&
            !p[11] && !p[12]) {
            if (link) return;
            link = p;
        }
    }
    if (!link) return;
    wr16(gate + 2, 2);
    wr16(link + 2, 2);
}

static void correct_gal16z8_simple_input(uint8_t *image, size_t size)
{
    unsigned count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd16(h + 8) != 28 || rd32(h + 21) != 2195 ||
        h[2] != 14 || h[3] != 28 || rd16(h + 25) != 0 || h[27] != 0)
        return;
    uint8_t *pins = image_records(image, size, 6, 16, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *p = pins + 16 * i;
        if (rd16(p) != 11 || rd16(p + 2) != 8 || p[4] != 0 ||
            p[5] != 0 || p[6] != 0 || p[7] != 20 || p[8] != 21 ||
            p[10] != 0 || p[11] != 0 || rd32(p + 12) != 0)
            continue;
        for (unsigned j = 0; j < count; j++) {
            const uint8_t *nc = pins + 16 * j;
            /* DIP input 8 is PLCC pin 10. Pin 8 is a no-connect;
             * retain its distinct package record. */
            if (rd16(nc) == 24 && rd16(nc + 2) == 8 &&
                nc[4] == 0 && nc[5] == 19) {
                wr16(p + 2, 10);
                break;
            }
        }
    }
}

static void correct_atf750_output_feedback(uint8_t *image, size_t size)
{
    unsigned count;
    const uint8_t *attrs = image_records(image, size, 3, 152, &count);
    if (count != 1) {
        return;
    }
    unsigned npins = attrs[8];
    uint8_t *nodes = image_records(image, size, 7, 39, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *n = nodes + 39 * i;
        unsigned pin = rd16(n + 2);
        if (pin > 0 && pin <= npins && (n[4] == 1 || n[4] == 0x1b) &&
            (n[5] == 6 || n[5] == 7)) {
            /* Register feedback taps Q before the output inverter. The
             * mapper and ABS simulator need the inverse of pad polarity. */
            n[6] = n[5] == 6;
        }
    }
}

static void correct_atf750_feedback(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *pins = image_records(image, size, 6, 16, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *p = pins + 16 * i;
        /* TFB names a feedback path. Only the D/T equation may select
         * the register type; a read must not turn a D register into T. */
        if (p[4] == 0x24) {
            p[11] = 0;
        }
    }
}

static void correct_2500_buried_functions(uint8_t *image, size_t size)
{
    unsigned count;
    const uint8_t *attrs = image_records(image, size, 3, 152, &count);
    if (count != 1) {
        return;
    }
    unsigned npins = attrs[8];
    uint8_t *nodes = image_records(image, size, 7, 39, &count);
    for (unsigned i = 0; i < count;) {
        uint8_t *n = nodes + 39 * i;
        unsigned number = rd16(n + 2);
        /* The first 24 internal nodes are buried registers. Their data
         * sum has no combinational bypass; output-register aliases follow. */
        if (number > npins && number <= npins + 24 && n[4] == 0) {
            memmove(n, n + 39, (count - i - 1) * 39);
            wr16(image + 7 * DL_SECTION_HEADER_SIZE + 4, --count);
        } else {
            i++;
        }
    }
}

static void correct_gal24v10_rows(uint8_t *image, size_t size)
{
    enum { NODE_SECTION = 7, NODE_SIZE = 39, INIT_SECTION = 9, INIT_SIZE = 9 };
    unsigned count;
    uint8_t *nodes = image_records(image, size, NODE_SECTION, NODE_SIZE, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *n = nodes + i * NODE_SIZE;
        /* Pin 19 has eight 48-fuse rows at 2304. Combinational mode
         * reserves the first for OE, so data starts at 2352. */
        if (rd16(n + 2) == 19 && n[4] == 14 && rd32(n + 10) == 2452) {
            wr32(n + 10, 2352);
        }
        /* Its enable array contains only the first row. Treating all
         * eight rows as OE can overwrite data with extra enable terms. */
        if (rd16(n + 2) == 19 && n[4] == 14 && rd32(n + 10) == 2304 &&
            rd16(n + 31) == 8) {
            for (unsigned j = 0; j < count; j++) {
                const uint8_t *enable = nodes + j * NODE_SIZE;
                if (enable[4] == 2 && rd16(enable) == rd16(n) &&
                    rd16(enable + 2) == 19) {
                    wr16(n + 31, 1);
                    break;
                }
            }
        }
        /* The combinational array loses one data row to output enable.
         * Registered arrays on the same pin retain all eight rows. */
        if (n[4] == 14 && rd16(n + 2) >= 16 && rd16(n + 2) <= 19 &&
            rd16(n + 31) == 8) {
            for (unsigned j = 0; j < count; j++) {
                const uint8_t *output = nodes + j * NODE_SIZE;
                if (output[4] == 0 && rd16(output) == rd16(n) &&
                    rd16(output + 2) == rd16(n + 2)) {
                    wr16(n + 31, 7);
                    break;
                }
            }
        }
    }
    uint8_t *links = image_records(image, size, 10, 13, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *c = links + 13 * i;
        /* Pin 26's D output is array 3. Array 1 is its combinational OE
         * term and cannot identify the registered member of this group. */
        if (rd16(c) == 1 && rd16(c + 2) == 26 && c[5] == 1 &&
            rd16(c + 7) == 1 && c[9] == 0 && c[10] == 0) {
            wr16(c, 3);
        }
    }
    uint8_t *initializers = image_records(image, size, INIT_SECTION, INIT_SIZE, &count);
    for (unsigned i = 0; i < count;) {
        uint8_t *r = initializers + i * INIT_SIZE;
        /* This GAL20V8 product-term-disable range is inside the GAL24V10
         * AND array. Removing it leaves unused rows at constant false. */
        if (rd32(r) == 2640 && rd32(r + 4) == 2703 && r[8] == 1) {
            memmove(r, r + INIT_SIZE, (count - i - 1) * INIT_SIZE);
            wr16(image + INIT_SECTION * DL_SECTION_HEADER_SIZE + 4, --count);
        } else {
            i++;
        }
    }
}

static void correct_buried_d_polarity(uint8_t *image, size_t size)
{
    unsigned count;
    const uint8_t *attrs = image_records(image, size, 3, 152, &count);
    if (count != 1) {
        return;
    }
    unsigned npins = attrs[8];
    uint8_t *nodes = image_records(image, size, 7, 39, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *n = nodes + 39 * i;
        /* Buried D registers have fixed positive polarity, not the
         * polarity-neutral behavior used for control terms. */
        if (rd16(n + 2) > npins && n[4] == 1 && n[5] == 4) {
            n[5] = 2;
        }
    }
}

static void correct_atf750_alias_columns(uint8_t *image, size_t size)
{
    unsigned count, pin_count;
    const uint8_t *attrs = image_records(image, size, 3, 152, &count);
    if (count != 1) {
        return;
    }
    unsigned npins = attrs[8];
    const uint8_t *nodes = image_records(image, size, 7, 39, &count);
    uint8_t *pins = image_records(image, size, 6, 16, &pin_count);
    for (unsigned i = 0; i < count; i++) {
        const uint8_t *alias = nodes + 39 * i;
        if (rd16(alias + 2) <= npins || alias[4] != 1) {
            continue;
        }
        for (unsigned j = 0; j < count; j++) {
            const uint8_t *parent = nodes + 39 * j;
            if (rd16(parent) != rd16(alias) || rd16(parent + 2) > npins ||
                parent[4] != 1 || parent[5] != 7) {
                continue;
            }
            for (unsigned k = 0; k < pin_count; k++) {
                const uint8_t *source = pins + 16 * k;
                if (rd16(source + 2) != rd16(parent + 2) || source[4] != 0 || source[6] != 1) {
                    continue;
                }
                /* A register alias has fixed polarity. Derive its columns
                 * from the positive physical output's register feedback. */
                unsigned flip = (alias[6] != 0) != (parent[6] != 0);
                for (unsigned p = 0; p < pin_count; p++) {
                    uint8_t *target = pins + 16 * p;
                    if (rd16(target + 2) == rd16(alias + 2) && target[4] == 0 &&
                        target[5] == 0x17 && target[6] == 0) {
                        target[7] = source[7 + flip];
                        target[8] = source[8 - flip];
                    }
                }
            }
        }
    }
}

static void correct_pal26_feedback(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *pins = image_records(image, size, 6, 16, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *io = pins + 16 * i;
        if (io[4] != 0x25 || rd16(io + 2) < 15 || rd16(io + 2) > 20) {
            continue;
        }
        /* IO and DFB select the same macrocell feedback mux. The IO
         * records for these six pins point ten fuses before that mux. */
        for (unsigned j = 0; j < count; j++) {
            const uint8_t *dfb = pins + 16 * j;
            if (dfb[4] == 0x22 && rd16(io + 2) == rd16(dfb + 2) &&
                rd32(io + 12) + 10 == rd32(dfb + 12)) {
                wr32(io + 12, rd32(dfb + 12));
                break;
            }
        }
    }
}

static void correct_5000_latch_selector(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *pins = image_records(image, size, 6, 16, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *iol = pins + 16 * i;
        if (rd16(iol + 2) != 25 || iol[4] != 0x34) {
            continue;
        }
        /* IOL and LQ select the same input latch. The pin 25 IOL record
         * instead names the sum-C join fuse of a different macrocell. */
        for (unsigned j = 0; j < count; j++) {
            const uint8_t *lq = pins + 16 * j;
            if (lq[4] == 0x18 && rd16(lq) == rd16(iol) &&
                rd16(lq + 2) == rd16(iol + 2) && lq[11] == iol[11]) {
                wr32(iol + 12, rd32(lq + 12));
                break;
            }
        }
    }
}

static void correct_v8h_plcc_reset(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *attr = image_records(image, size, 3, 152, &count);
    /* The PLCC register state resets low, just like the DIP package. */
    if (count == 1 && attr[8] == 28 && rd32(attr + 21) == 2226 &&
        rd16(attr + 25) == 8 && attr[27] == 8 && attr[49] == 0) {
        attr[49] = 1;
    }
}

static void correct_peel_output_enable(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *nodes = image_records(image, size, 7, 39, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *n = nodes + 39 * i;
        /* Generate a constant-true OE term only when no equation supplies
         * it. Explicit output-enable equations keep their own value. */
        if (n[4] == 2 && n[34] == 0) {
            n[34] = 2;
        }
    }
}

static void correct_ecl_reset_polarity(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *pins = image_records(image, size, 6, 16, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *p = pins + 16 * i;
        /* LCC pin 2 is the same active-high master reset as DIP pin 1. */
        if (rd16(p + 2) == 2 && p[5] == 0x12) {
            p[5] = 0x18;
        }
    }
    uint8_t *links = image_records(image, size, 10, 13, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *c = links + 13 * i;
        if (rd16(c + 2) == 2 && rd16(c + 5) == 0x1a) {
            wr16(c + 5, 0x2f);
        }
    }
}

static void correct_pls157_enable_banks(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || h[2] != 10 || h[3] != 20 || h[8] != 20 || h[17] != 3 ||
        rd32(h + 21) != 2108 || rd16(h + 25) != 6 ||
        rd16(h + 27) != 6 || rd16(h + 29) != 43) return;
    uint8_t *nodes = image_records(image, size, 7, 39, &count);
    if (count != 74) return;
    uint8_t *outputs[6] = {0};
    unsigned banks = 0, pins = 0;
    for (unsigned i = 0; i < count; i++) {
        uint8_t *n = nodes + 39 * i;
        unsigned array = rd16(n), pin = rd16(n + 2);
        if (array != 11 && array != 12) continue;
        if (n[4] == 14) {
            unsigned bit = 1u << (array - 11);
            if ((banks & bit) || pin != 0 || n[5] != 1 ||
                rd32(n + 10) != 0 || n[27] != 2 ||
                rd16(n + 31) != 1 || n[36] != 3) return;
            banks |= bit;
        } else {
            if (pin < 13 || pin > 18 || array != (pin < 17 ? 11u : 12u) ||
                n[4] != 2 || n[5] != 4 || n[6] != 0 || rd16(n + 7) != 0 ||
                rd32(n + 10) != (pin < 17 ? 2104u : 2106u) || n[27] != 1)
                return;
            unsigned bit = 1u << (pin - 13);
            if (pins & bit) return;
            outputs[pin - 13] = n;
            pins |= bit;
        }
    }
    if (banks != 3 || pins != 0x3f) return;
    /* Data I/O's numbered F157 diagram assigns EA to 2106/2107 and
     * EB to 2104/2105. Repair only the complete reversed catalog view. */
    for (unsigned i = 0; i < 6; i++)
        wr32(outputs[i] + 10, i < 4 ? 2106 : 2104);
}

/* PAL10H20G8 selector 0 retains the latch; selector 1 bypasses it. */
static void correct_ecl_g8_output_modes(uint8_t *image, size_t size, unsigned pins)
{
    static const unsigned dip[] = {4, 5, 7, 8, 17, 18, 20, 21};
    static const unsigned lcc[] = {5, 6, 9, 10, 20, 21, 24, 25};
    const unsigned *outputs = pins == 24 ? dip : lcc;
    unsigned count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd16(h) != 2 || h[2] != pins / 2 || h[3] != pins ||
        rd16(h + 8) != pins || h[17] != 1 || rd32(h + 21) != 1352 ||
        rd16(h + 25) != 8 || rd16(h + 27) != 8 || rd16(h + 29) != 32 ||
        rd16(h + 39) != 5) return;
    uint8_t *nodes = image_records(image, size, 7, 39, &count);
    if (count != 20) return;
    unsigned arrays = 0, selectors = 0;
    for (unsigned i = 0; i < count; i++) {
        const uint8_t *n = nodes + 39 * i;
        unsigned bank = rd16(n), pin = rd16(n + 2);
        uint8_t expected[39] = {0};
        if (bank < 1 || bank > 4) return;
        wr16(expected, bank);
        if (n[4] == 14) {
            unsigned bit = 1u << (bank - 1);
            if (arrays & bit) return;
            arrays |= bit;
            expected[4] = 14;
            expected[5] = 1;
            wr32(expected + 10, 320 * (bank - 1));
            wr32(expected + 14, 1288 + 16 * (bank - 1));
            expected[27] = 40;
            expected[28] = 2;
            wr16(expected + 31, 8);
        } else {
            unsigned side = pin == outputs[2 * bank - 1];
            unsigned cell = 2 * (bank - 1) + side;
            if (pin != outputs[cell] || (n[5] != 6 && n[5] != 7)) return;
            unsigned bypass = n[5] == 6;
            unsigned bit = 1u << (2 * cell + bypass);
            if (selectors & bit) return;
            selectors |= bit;
            wr16(expected + 2, pin);
            expected[4] = 28;
            expected[5] = n[5];
            wr16(expected + 7, bypass);
            wr32(expected + 10, 1280 + cell);
            wr32(expected + 14, side);
            expected[27] = 1;
            expected[35] = 1;
            expected[37] = 1;
        }
        /* Retain the compatibility byte without treating it as geometry. */
        expected[26] = n[26];
        if (memcmp(n, expected, sizeof(expected)) != 0) return;
    }
    if (arrays != 0xf || selectors != 0xffff) return;
    for (unsigned i = 0; i < count; i++) {
        uint8_t *n = nodes + 39 * i;
        if (n[4] == 28) {
            if (n[5] == 6) n[4] = 0;
            n[5] = 2;
        }
    }
}

static void correct_ecl_storage_selectors(uint8_t *image, size_t size,
                                        unsigned pins, unsigned registers, unsigned function)
{
    static const unsigned dip[] = { 21, 4, 20, 5, 18, 7, 17, 8 };
    static const unsigned lcc[] = { 25, 5, 24, 6, 21, 9, 20, 10 };
    const unsigned *outputs = pins == 24 ? dip : lcc;
    unsigned count;
    uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || h[2] != pins / 2 || h[3] != pins || h[8] != pins ||
        rd32(h + 21) != 2056 || rd16(h + 25) != registers ||
        h[27] != registers || rd16(h + 29) != 64) return;
    uint8_t *nodes = image_records(image, size, 7, 39, &count);
    if (count != 24 + registers) return;
    unsigned arrays = 0, selectors = 0;
    for (unsigned i = 0; i < count; i++) {
        uint8_t *n = nodes + 39 * i;
        unsigned array = rd16(n), pin = rd16(n + 2);
        if (array < 1 || array > 8 || pin != outputs[array - 1]) return;
        if (n[4] == 14) {
            unsigned bit = 1u << (array - 1);
            if ((arrays & bit) || n[5] != 1 || rd32(n + 10) != 256 * (array - 1) ||
                n[27] != 32 || rd16(n + 31) != 8) return;
            arrays |= bit;
        } else if (n[5] == 6 || n[5] == 7) {
            unsigned node_function = registers == 4 && (array <= 2 || array >= 7) ? 0 : function;
            unsigned bit = 1u << (2 * (array - 1) + (n[5] == 7));
            if ((selectors & bit) || n[4] != node_function || n[6] != 0 ||
                rd16(n + 7) != (unsigned)(n[5] == 7) ||
                rd32(n + 10) != 2047 + array || n[27] != 1 || n[37] != 1) return;
            selectors |= bit;
        }
    }
    if (arrays != 0xff || selectors != 0xffff) return;
    /* Intact polarity fuses produce true outputs; programmed fuses invert. */
    for (unsigned i = 0; i < count; i++) {
        uint8_t *n = nodes + 39 * i;
        if (n[5] == 6 || n[5] == 7) wr16(n + 7, n[5] == 6);
    }
}

static void correct_ecl_storage_state_polarity(uint8_t *image, size_t size,
                                            unsigned pins, unsigned registers)
{
    unsigned count;
    uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count == 1 && h[2] == pins / 2 && h[3] == pins && h[8] == pins &&
        rd32(h + 21) == 2056 && rd16(h + 25) == registers &&
        h[27] == registers && rd16(h + 29) == 64 && h[47] == 0) {
        /* Polarity precedes D, so reset clears the physical output Q. */
        h[47] = 1;
    }
}

static void correct_gal20x_register_polarity(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *header = image_records(image, size, 3, 152, &count);
    /* The XOR precedes D; the output buffer always inverts Q. This also
     * makes every registered output high after power-up clears Q. */
    if (count == 1 && rd32(header + 0x15) == 1671 && header[0x2f] == 0)
        header[0x2f] = 2;
}

static void correct_gal16z8_startup(uint8_t *image, size_t size,
                                  unsigned package_pins, unsigned polarity)
{
    unsigned count;
    uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count == 1 && rd16(h + 8) == package_pins &&
        h[2] == (package_pins == 28 ? 14 : 12) && h[3] == package_pins &&
        rd32(h + 21) == 2195 && rd16(h + 25) == 8 && h[27] == 8 &&
        rd16(h + 29) == 64 && h[47] == polarity && h[49] == 0) {
        /* Power-on reset clears raw Q. The fixed register output
         * inverter makes enabled pads high, independent of the XOR. */
        h[49] = 1;
    }
}

static void correct_pal18_feedback(uint8_t *image, size_t size)
{
    unsigned count, pin_count, node_count;
    const uint8_t *header = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd32(header + 0x15) != 2752)
        return;
    uint8_t *pins = image_records(image, size, 6, 16, &pin_count);
    const uint8_t *nodes = image_records(image, size, 7, 39, &node_count);
    for (unsigned i = 0; i < pin_count; i++) {
        uint8_t *p = pins + 16 * i;
        if (p[4] != 0 || p[5] != 7 || p[10] != 1 || p[11] != 1 ||
            rd32(p + 12) < 2752)
            continue;
        for (unsigned j = 0; j < node_count; j++) {
            const uint8_t *n = nodes + 39 * j;
            /* S1 selects pad feedback for either combinational polarity.
             * Its address is the high bit of this pin's S1/S0 field. */
            if (rd16(n + 2) == rd16(p + 2) && n[4] == 0 &&
                (n[5] == 6 || n[5] == 7) && n[27] == 2 &&
                rd16(n + 7) == (n[5] == 6 ? 2 : 3) &&
                rd32(n + 10) < 2751) {
                wr32(p + 12, rd32(n + 10) + 1);
                break;
            }
        }
    }
}

static void correct_peel18_register_feedback(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *nodes = image_records(image, size, 7, 39, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *n = nodes + 39 * i;
        unsigned pin = rd16(n + 2);
        if (pin >= 12 && pin <= 19 && n[4] == 1 &&
            (n[5] == 6 || n[5] == 7) && n[27] == 4 &&
            rd32(n + 10) == 2664 + 4 * (19 - pin)) {
            /* The array receives Q-bar independently of output polarity. */
            n[6] = n[5] == 7;
        }
    }
}

static void correct_pal22vp10_register_feedback(uint8_t *image, size_t size,
                                                unsigned package_pins)
{
    static const uint8_t lcc_outputs[] = {27, 26, 25, 24, 23, 21, 20, 19, 18, 17};
    unsigned count, pin_count, node_count;
    const uint8_t *header = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd32(header + 21) != 5838 ||
        rd16(header + 8) != package_pins)
        return;
    uint8_t *pins = image_records(image, size, 6, 16, &pin_count);
    const uint8_t *nodes = image_records(image, size, 7, 39, &node_count);
    for (unsigned i = 0; i < pin_count; i++) {
        uint8_t *p = pins + 16 * i;
        unsigned fuse = rd32(p + 12);
        if (p[4] != 0x22 || p[5] != 11 || p[6] != 0 ||
            p[10] != 1 || p[11] != 1 || fuse < 5828 || fuse >= 5838)
            continue;
        unsigned cell = fuse - 5828;
        unsigned physical = package_pins == 28 ? lcc_outputs[cell] : 23 - cell;
        if (rd16(p + 2) != physical ||
            p[7] != 2 + 4 * cell || p[8] != 3 + 4 * cell)
            continue;
        for (unsigned j = 0; j < node_count; j++) {
            const uint8_t *n = nodes + 39 * j;
            if (rd16(n + 2) == rd16(p + 2) && n[4] == 1 &&
                (n[5] == 6 || n[5] == 7) && n[27] == 2 &&
                rd32(n + 10) == 5808 + 2 * cell) {
                /* S2 clear selects Q-bar in registered mode. Setting
                 * it selects the physical pin, including output enable. */
                p[10] = 0;
                break;
            }
        }
    }
}

/* PLC16V8/PLC20V8 feed Q-bar into the same columns as the pad.
 * Some compiler views invert that path a second time. */
static void correct_plc_v8_registers(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || h[17] != 0) return;
    unsigned fuses = rd32(h + 21);
    if ((fuses != 2617 || h[8] != 20) && (fuses != 3193 || h[8] != 24)) return;
    /* The polarity XOR precedes D. Power-up clears raw Q, so the
     * fixed output inverter drives every registered pin high. */
    if (h[47] == 0) h[47] = 2;
    if (h[49] == 0) h[49] = 1;
    unsigned last = fuses == 2617 ? 19 : 22;
    uint8_t *pins = image_records(image, size, 6, 16, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *p = pins + 16 * i;
        unsigned pin = rd16(p + 2);
        if (pin < last - 7 || pin > last || p[4] != 0 || p[5] != 11 || p[6] != 1) continue;
        unsigned column = 4 * (last - pin) + (fuses == 2617 ? 2 : 6);
        if (p[7] == column + 1 && p[8] == column) {
            p[7] = (uint8_t)column;
            p[8] = (uint8_t)(column + 1);
        }
    }
    uint8_t *nodes = image_records(image, size, 7, 39, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *n = nodes + 39 * i;
        unsigned pin = rd16(n + 2);
        if (pin >= last - 7 && pin <= last && n[4] == 1 &&
            (n[5] == 6 || n[5] == 7) && n[6] == 1 && n[27] == 1 &&
            rd32(n + 10) == (fuses == 2617 ? 2592 : 3168) + last - pin)
            n[6] = 0;
    }
}

/* Enhanced RP/XRP polarity precedes D; raw-Q reset drives Q-bar high. */
static void correct_pal20rp_startup(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || h[17] != 0 || (rd16(h + 8) != 24 && rd16(h + 8) != 28)) return;
    unsigned fuses = rd32(h + 21);
    if (fuses != 3210 && fuses != 3290 && fuses != 3370 && fuses != 3450) return;
    if (h[47] == 0) h[47] = 2;
    if (h[49] == 0) h[49] = 1;
}

/* PAL20X power-up reset clears Q behind the fixed output inverter. */
static void correct_pal20x_startup(uint8_t *image, size_t size, unsigned registers)
{
    unsigned count;
    uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || h[17] != 0 || rd32(h + 21) != 1600 ||
        (rd16(h + 8) != 24 && rd16(h + 8) != 28) ||
        rd16(h + 25) != registers || h[27] != registers ||
        rd16(h + 29) != 40 || h[49] != 0)
        return;
    const uint8_t *nodes = image_records(image, size, 7, 39, &count);
    unsigned data = 0, sums = 0;
    for (unsigned i = 0; i < count; i++) {
        const uint8_t *n = nodes + 39 * i;
        if (n[4] == 1 && n[5] == 1 && n[6] == 0 && n[27] == 0)
            data++;
        if (n[4] == 14 && n[5] == 1 && n[27] == 40 &&
            rd16(n + 31) == 4 && n[33] == 2)
            sums++;
    }
    if (data == registers && sums == registers) h[49] = 1;
}

/* XRP4 group four must link its own OE and data arrays. */
static void correct_pal20xrp4_connections(uint8_t *image, size_t size, int lcc)
{
    unsigned count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    unsigned pin = lcc ? 25 : 21;
    if (count != 1 || rd16(h + 8) != (lcc ? 28 : 24) ||
        h[2] != (lcc ? 14 : 12) || h[3] != (lcc ? 28 : 24) ||
        h[17] != 0 || rd32(h + 21) != 3450 || rd16(h + 25) != 4)
        return;
    const uint8_t *nodes = image_records(image, size, 7, 39, &count);
    const uint8_t *arrays[3] = {NULL, NULL, NULL};
    for (unsigned i = 0; i < count; i++) {
        const uint8_t *n = nodes + 39 * i;
        unsigned id = rd16(n);
        if (id < 4 || id > 6 || n[4] != 14) continue;
        if (arrays[id - 4]) return;
        arrays[id - 4] = n;
    }
    for (unsigned i = 0; i < 3; i++) {
        const uint8_t *n = arrays[i];
        if (!n || rd16(n + 2) != pin + (i == 0) ||
            n[5] != (i == 1 ? 4 : 1) ||
            rd32(n + 10) != (i == 0 ? 400 : i == 1 ? 720 : 760) ||
            n[27] != 40 || rd16(n + 31) != (i == 1 ? 1 : 8) || n[33] != 0)
            return;
    }
    uint8_t *rows = image_records(image, size, 10, 13, &count);
    uint8_t *enable = NULL, *data = NULL;
    unsigned members = 0;
    for (unsigned i = 0; i < count; i++) {
        uint8_t *r = rows + 13 * i;
        if (rd16(r + 7) != 4) continue;
        members++;
        if (rd16(r + 2) != pin || r[4] != 0 || rd16(r + 11) != 1)
            return;
        if (rd16(r) == 4 && rd16(r + 5) == 2 && rd16(r + 9) == 1)
            enable = r;
        else if (rd16(r) == 5 && rd16(r + 5) == 0 && rd16(r + 9) == 0)
            data = r;
        else
            return;
    }
    if (members != 2 || !enable || !data) return;
    wr16(enable, 5);
    wr16(data, 6);
}

/* Older RSP8 entries repeat the penultimate register instead of linking
 * the last one to clock and OE. Repair only those duplicated endpoints. */
static void correct_rsp8_connections(uint8_t *image, size_t size, int plcc)
{
    unsigned count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || h[8] != (plcc ? 28 : 24) || h[17] != 2 || rd32(h + 21) != 2696)
        return;
    uint8_t *rows = image_records(image, size, 10, 13, &count);
    unsigned previous = plcc ? 19 : 16, last = plcc ? 18 : 15;
    for (unsigned group = 1; group <= 2; group++) {
        uint8_t *first = NULL, *second = NULL;
        unsigned duplicates = 0, present = 0;
        for (unsigned i = 0; i < count; i++) {
            uint8_t *r = rows + 13 * i;
            if (rd16(r) != 4 || rd16(r + 5) != 1 || rd16(r + 7) != group || rd16(r + 9) != 0)
                continue;
            if (rd16(r + 2) == last) present++;
            if (rd16(r + 2) == previous) {
                if (!first) first = r;
                else second = r;
                duplicates++;
            }
        }
        if (!present && duplicates == 2 && memcmp(first, second, 13) == 0)
            wr16(second + 2, (uint16_t)last);
    }
}

/* PAL20G10 package entries must clock D arrays rather than OE arrays. */
static void correct_pal20g10_clock_connections(uint8_t *image, size_t size)
{
    unsigned count, nodes_count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd16(h + 8) != 28 || h[17] != 0 || rd32(h + 21) != 3990)
        return;
    const uint8_t *nodes = image_records(image, size, 7, 39, &nodes_count);
    uint8_t *links = image_records(image, size, 10, 13, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *c = links + 13 * i;
        unsigned line = rd16(c);
        if (line < 2 || line > 29 || line % 3 != 2 || rd16(c + 5) != 1 ||
            rd16(c + 7) != 1 || rd16(c + 9) != 0 || c[11] != 0)
            continue;
        for (unsigned j = 0; j < nodes_count; j++) {
            const uint8_t *n = nodes + 39 * j;
            /* The endpoint names the adjacent OE array instead of D. */
            if (rd16(n) == line - 1 && rd16(n + 2) == rd16(c + 2) &&
                n[4] == 1 && (n[5] == 6 || n[5] == 7) && n[27] == 3 &&
                rd32(n + 10) == 3960 + line - 2) {
                wr16(c, (uint16_t)(line - 1));
                break;
            }
        }
    }
}

/* PAL19 LCC input storage uses pin 3; pin 2 is the output clock. */
static void correct_pal19_input_connection(uint8_t *image, size_t size)
{
    unsigned count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd16(h + 8) != 28 || h[17] != 0 || rd32(h + 21) != 2443)
        return;
    uint8_t *rows = image_records(image, size, 10, 13, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *r = rows + 13 * i;
        if (rd16(r) == 2 && rd16(r + 2) == 2 &&
            (r[5] == 0x17 || r[5] == 0x18) && rd16(r + 9) == 0x100)
            wr16(r + 2, 3);
    }
}

/* The archived VP8 PLCC numbering starts one side before the package
 * mark. Correct every physical endpoint by seven pin positions. */
static unsigned vp8_plcc_pin(unsigned pin)
{
    return pin >= 1 && pin <= 28 ? (pin + 6) % 28 + 1 : pin;
}

static void correct_vp8_plcc_pins(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || h[8] != 28 || h[17] != 0 || rd32(h + 21) != 2714 ||
        h[2] != 14 || h[3] != 28)
        return;
    h[2] = 21;
    h[3] = 7;
    const unsigned sections[] = { 6, 7, 10 };
    const unsigned widths[] = { 16, 39, 13 };
    for (unsigned section = 0; section < 3; section++) {
        uint8_t *rows = image_records(image, size, sections[section], widths[section], &count);
        for (unsigned i = 0; i < count; i++) {
            uint8_t *r = rows + widths[section] * i;
            wr16(r + 2, (uint16_t)vp8_plcc_pin(rd16(r + 2)));
        }
    }
    uint8_t *rows = image_records(image, size, 8, 27, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *r = rows + 27 * i;
        /* SET of the pin-label counter; fuse addresses are unchanged. */
        if (r[9] == 14 && rd32(r + 11) == 2)
            wr32(r + 15, vp8_plcc_pin(rd32(r + 15)));
    }
}

/* PAL32VX10 LCC pin 19 uses the register feedback pair 44/45. */
static void correct_pal32vx10_lcc_feedback(uint8_t *image, size_t size)
{
    unsigned count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd16(h + 8) != 28 || h[2] != 14 || h[3] != 28 ||
        h[17] != 0 || rd32(h + 21) != 9738)
        return;
    uint8_t *rows = image_records(image, size, 6, 16, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *r = rows + 16 * i;
        if (rd16(r) == 22 && rd16(r + 2) == 19 && r[5] == 11 &&
            ((r[4] == 0 && r[6] == 1) || (r[4] == 34 && r[6] == 0)) &&
            r[7] == 44 && r[8] == 43 && r[10] == 0 && r[11] == 0 &&
            rd32(r + 12) == 0)
            r[8] = 45;
    }
}

/* PAL16RA8 pin 1 is active-low preload, not asynchronous preset. */
static void correct_pal16ra8_preload(uint8_t *image, size_t size)
{
    unsigned count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || h[8] != 20 || h[2] != 10 || h[3] != 20 ||
        h[17] != 0 || rd32(h + 21) != 2056 || rd16(h + 25) != 8 ||
        h[27] != 8 || rd16(h + 29) != 64 || h[46] != 3 || h[47] != 2)
        return;
    uint8_t *pins = image_records(image, size, 6, 16, &count);
    uint8_t *preload = NULL, *link = NULL;
    for (unsigned i = 0; i < count; i++) {
        uint8_t *p = pins + 16 * i;
        if (rd16(p + 2) != 1) continue;
        if (preload || rd16(p) != 1 || p[4] != 0 || p[5] != 10 ||
            p[6] != 0 || p[7] != 0 || p[8] != 0 || p[10] != 0 ||
            p[11] != 0 || rd32(p + 12) != 0)
            return;
        preload = p;
    }
    uint8_t *rows = image_records(image, size, 10, 13, &count);
    unsigned outputs = 0;
    for (unsigned i = 0; i < count; i++) {
        uint8_t *r = rows + 13 * i;
        if (rd16(r + 7) != 33) continue;
        unsigned pin = rd16(r + 2);
        if (pin == 1) {
            if (link || rd16(r) != 1 || rd16(r + 5) != 18 ||
                r[9] != 1 || r[10] != 1 || r[11] != 0 || r[12] != 0)
                return;
            link = r;
        } else {
            if (pin < 12 || pin > 19 || rd16(r) != 5 * (20 - pin) ||
                rd16(r + 5) != 21 || r[9] != 0 || r[10] != 0 ||
                r[11] != 0 || r[12] != 0 || (outputs & (1u << (pin - 12))))
                return;
            outputs |= 1u << (pin - 12);
        }
    }
    if (preload && link && outputs == 255) {
        preload[5] = 17;
        wr16(link + 5, 25);
    }
}

static void correct_pal20ra10_startup(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count == 1 && h[17] == 0 && rd32(h + 21) == 3210 &&
        (rd16(h + 8) == 24 || rd16(h + 8) == 28) && h[0x31] == 0)
        h[0x31] = 1;
}

/* PAL16RA8 resets raw Q before the fixed output inverter. */
static void correct_pal16ra8_startup(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count == 1 && h[8] == 20 && h[17] == 0 &&
        rd32(h + 21) == 2056 && rd16(h + 25) == 8 && h[27] == 8 &&
        rd16(h + 29) == 64 && h[46] == 3 && h[47] == 2 && h[49] == 0)
        h[49] = 1;
}

/* PAL20RP LCC feedback pairs must follow the output package pins. */
static void correct_pal20rp_lcc_feedback(uint8_t *image, size_t size, int registers)
{
    unsigned count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd16(h + 8) != 28 || h[17] != 0 || rd32(h + 21) != 2568)
        return;
    uint8_t *rows = image_records(image, size, 6, 16, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *r = rows + 16 * i;
        if (r[4] != 0 || r[5] != (registers == 8 ? 11 : 7)) continue;
        if (rd16(r + 2) == 16 && r[7] == 30 && r[8] == 31)
            wr16(r + 2, 19);
        if (registers == 8 && rd16(r + 2) == 15 && r[7] == 34 && r[8] == 35)
            wr16(r + 2, 18);
    }
}

/* Enhanced PAL20RP8 LCC input pair 20/21 is pin 9; pin 8 is NC. */
static void correct_pal20rp8_input_pin(uint8_t *image, size_t size)
{
    unsigned count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd16(h + 8) != 28 || h[17] != 0 || rd32(h + 21) != 3290)
        return;
    uint8_t *rows = image_records(image, size, 6, 16, &count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *r = rows + 16 * i;
        if (rd16(r + 2) == 8 && r[4] == 0 && r[5] == 0 && r[7] == 20 && r[8] == 21)
            wr16(r + 2, 9);
    }
}

/* PAL20X8 has one enable row followed by three data rows on its first pad. */
static void correct_pal20x8_enable(uint8_t *image, size_t size,
                                  unsigned pins, unsigned ground)
{
    unsigned count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd16(h + 8) != pins || h[2] != ground ||
        h[3] != pins || h[17] != 0 || rd32(h + 21) != 1600)
        return;
    unsigned pin = pins - 1, enables = 0, data_arrays = 0, data_outputs = 0;
    uint8_t *nodes = image_records(image, size, 7, 39, &count);
    uint8_t *array = NULL;
    for (unsigned i = 0; i < count; i++) {
        uint8_t *n = nodes + 39 * i;
        unsigned id = rd16(n);
        if (id != 1 && id != 2) continue;
        if (rd16(n + 2) != pin) return;
        if (id == 1) {
            enables++;
            if (n[4] == 14 && n[5] == 1 && rd32(n + 10) == 0 &&
                n[27] == 40 && rd16(n + 31) == 3 && n[33] == 0) {
                if (array) return;
                array = n;
            } else if (n[4] != 2 || n[5] != 4 || n[27] != 0) {
                return;
            }
        } else {
            if (n[4] == 14) {
                if (n[5] != 1 || rd32(n + 10) != 40 || n[27] != 40 ||
                    rd16(n + 31) != 3 || n[33] != 0) return;
                data_arrays++;
            } else if (n[4] != 0 || n[5] != 1 || n[27] != 0) {
                return;
            } else {
                data_outputs++;
            }
        }
    }
    if (array && enables == 2 && data_arrays == 1 && data_outputs == 1) {
        array[5] = 4;
        wr16(array + 31, 1);
    }
}

/* PAL12L10 LCC array 9 drives pin 18; pin 16 is a dedicated input. */
static void correct_pal12l10_lcc_output(uint8_t *image, size_t size)
{
    unsigned count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd16(h + 8) != 28 || h[17] != 0 ||
        h[2] != 14 || h[3] != 28 || rd32(h + 21) != 480)
        return;
    const uint8_t *pins = image_records(image, size, 6, 16, &count);
    unsigned inputs = 0;
    for (unsigned i = 0; i < count; i++) {
        const uint8_t *p = pins + 16 * i;
        if (rd16(p + 2) == 16 && p[4] == 0 && p[5] == 0 &&
            p[7] == 22 && p[8] == 23)
            inputs++;
    }
    if (inputs != 1) return;
    uint8_t *nodes = image_records(image, size, 7, 39, &count);
    uint8_t *array = NULL, *output = NULL;
    unsigned arrays = 0, outputs = 0;
    for (unsigned i = 0; i < count; i++) {
        uint8_t *n = nodes + 39 * i;
        if (rd16(n + 2) == 18) return;
        if (rd16(n) != 9 || rd16(n + 2) != 16) continue;
        if (n[4] == 14 && rd32(n + 10) == 384 && n[27] == 24 &&
            rd16(n + 31) == 2) {
            array = n;
            arrays++;
        }
        if (n[4] == 0 && n[5] == 1 && n[27] == 0) {
            output = n;
            outputs++;
        }
    }
    if (arrays == 1 && outputs == 1) {
        wr16(array + 2, 18);
        wr16(output + 2, 18);
    }
}

/* The MMI LCC package has adjacent outputs 23/22; pin 21 is an input. */
static void correct_pal20l2_mlcc_output(uint8_t *image, size_t size)
{
    unsigned count;
    const uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd16(h + 8) != 28 || h[17] != 0 || rd32(h + 21) != 640)
        return;
    uint8_t *nodes = image_records(image, size, 7, 39, &count);
    uint8_t *array = NULL, *output = NULL;
    for (unsigned i = 0; i < count; i++) {
        uint8_t *n = nodes + 39 * i;
        if (rd16(n) != 2 || rd16(n + 2) != 21)
            continue;
        if (n[4] == 14 && rd32(n + 10) == 320 && n[27] == 40 && rd16(n + 31) == 8)
            array = n;
        if (n[4] == 0)
            output = n;
    }
    if (array && output) {
        wr16(array + 2, 22);
        wr16(output + 2, 22);
    }
}

/* All PAL24R10-series packages put VCC on 7 and ground on 21. */
static void correct_pal24_power_pins(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || rd16(h + 8) != 28 || h[17] != 0 || rd32(h + 21) != 3840 ||
        h[2] != 7 || h[3] != 21)
        return;
    uint8_t *pins = image_records(image, size, 6, 16, &count);
    uint8_t *ground = NULL, *supply = NULL;
    for (unsigned i = 0; i < count; i++) {
        uint8_t *p = pins + 16 * i;
        if (rd16(p + 2) == 7 && p[5] == 2) ground = p;
        if (rd16(p + 2) == 21 && p[5] == 3) supply = p;
    }
    if (ground && supply) {
        h[2] = 21;
        h[3] = 7;
        wr16(ground + 2, 21);
        wr16(supply + 2, 7);
    }
}

/* PAL20L10 MLCC also duplicates its ground record on array input 14. */
static void correct_pal20l10_mlcc_ground(uint8_t *image, size_t size)
{
    unsigned count;
    uint8_t *h = image_records(image, size, 3, 152, &count);
    if (count != 1 || h[2] != 14 || h[3] != 28 || rd16(h + 8) != 28 ||
        h[17] != 0 || rd32(h + 21) != 1600)
        return;
    uint8_t *pins = image_records(image, size, 6, 16, &count), *ground = NULL;
    int grounds = 0, supplies = 0, supply28 = 0, input14 = 0, input16 = 0, pin15 = 0;
    for (unsigned i = 0; i < count; i++) {
        uint8_t *p = pins + 16 * i;
        if (p[5] == 2) {
            grounds++;
            if (rd16(p + 2) == 14) ground = p;
        }
        if (p[5] == 3) {
            supplies++;
            if (rd16(p + 2) == 28) supply28++;
        }
        if (rd16(p + 2) == 15) pin15++;
        if (p[4] == 0 && p[5] == 0) {
            if (rd16(p + 2) == 14 && p[7] == 36 && p[8] == 37) input14++;
            if (rd16(p + 2) == 16 && p[7] == 38 && p[8] == 39) input16++;
        }
    }
    if (grounds == 1 && ground && supplies == 1 && supply28 == 1 &&
        input14 == 1 && input16 == 1 && !pin15) {
        h[2] = 15;
        wr16(ground + 2, 15);
    }
}

/* The older LCC pinout puts ground on 15; 14 remains an array input. */
static void correct_mlcc_ground(uint8_t *image, size_t size, const char *name)
{
    static const struct { const char *name; uint32_t fuses; unsigned family; } parts[] = {
        {"p14l8mlcc", 560, 0}, {"p16l6mlcc", 640, 0}, {"p18l4mlcc", 720, 0},
        {"p20c1mlcc", 640, 0}, {"p20l2mlcc", 640, 0}, {"p20l8mlcc", 2560, 0},
        {"p20r4mlcc", 2560, 0}, {"p20r6mlcc", 2560, 0}, {"p20r8mlcc", 2560, 0},
        {"p20ra10slcc", 3210, 0}, {"p20rs10mlcc", 3338, 1}, {"p20rs4mlcc", 3338, 1},
        {"p20rs8mlcc", 3338, 1}, {"p20s10mlcc", 3322, 1}, {"p20x10mlcc", 1600, 0},
        {"p20x4mlcc", 1600, 0}, {"p20x8mlcc", 1600, 0}
    };
    for (size_t part = 0; part < sizeof(parts) / sizeof(parts[0]); part++) {
        if (strcasecmp(name, parts[part].name) != 0) continue;
        unsigned count;
        uint8_t *h = image_records(image, size, 3, 152, &count);
        if (count != 1 || h[2] != 14 || h[3] != 28 || rd16(h + 8) != 28 ||
            h[17] != parts[part].family || rd32(h + 21) != parts[part].fuses)
            return;
        const uint8_t *pins = image_records(image, size, 6, 16, &count);
        int ground = 0, supply = 0;
        for (unsigned i = 0; i < count; i++) {
            const uint8_t *p = pins + 16 * i;
            if (rd16(p + 2) == 15 && p[5] == 2) ground++;
            if (rd16(p + 2) == 28 && p[5] == 3) supply++;
        }
        if (ground == 1 && supply == 1) h[2] = 15;
        return;
    }
}

size_t dl_read_device_image(FILE *fp, const uint8_t *entry, uint8_t *image, size_t size)
{
    size_t got = dl_read_image(fp, image, size);
    char name[DL_ENTRY_NAME_SIZE + 1];
    memcpy(name, entry, DL_ENTRY_NAME_SIZE);
    name[DL_ENTRY_NAME_SIZE] = '\0';
    dl_normalize_device_image(name, image, got);
    return got;
}

void dl_normalize_device_image(const char *name, uint8_t *image, size_t got)
{
    correct_mlcc_ground(image, got, name);
    if (strcasecmp(name, "p16ra8") == 0)
        correct_pal16ra8_preload(image, got);
    if (strcasecmp(name, "p32vx10lcc") == 0)
        correct_pal32vx10_lcc_feedback(image, got);
    if (strcasecmp(name, "p20x8") == 0)
        correct_pal20x8_enable(image, got, 24, 12);
    if (strcasecmp(name, "p20x8lcc") == 0)
        correct_pal20x8_enable(image, got, 28, 14);
    if (strcasecmp(name, "p20x8mlcc") == 0)
        correct_pal20x8_enable(image, got, 28, 15);
    if (strcasecmp(name, "p12l10lcc") == 0)
        correct_pal12l10_lcc_output(image, got);
    if (strcasecmp(name, "p20l10mlcc") == 0)
        correct_pal20l10_mlcc_ground(image, got);
    if (strcasecmp(name, "p20l2mlcc") == 0)
        correct_pal20l2_mlcc_output(image, got);
    if (strcasecmp(name, "p24l10") == 0 || strcasecmp(name, "p24r10") == 0)
        correct_pal24_power_pins(image, got);
    if (strcasecmp(name, "p20g10lcc") == 0 || strcasecmp(name, "p20g10slcc") == 0 ||
        strcasecmp(name, "p20g10mlcc") == 0)
        correct_pal20g10_clock_connections(image, got);
    if (strcasecmp(name, "f16v8") == 0 || strcasecmp(name, "f16v8d") == 0 ||
        strcasecmp(name, "f16v8s") == 0 || strcasecmp(name, "f20v8") == 0 ||
        strcasecmp(name, "f20v8d") == 0 || strcasecmp(name, "f20v8s") == 0)
        correct_plc_v8_registers(image, got);
    if (strcasecmp(name, "p20rp4a") == 0 || strcasecmp(name, "p20rp4alcc") == 0 ||
        strcasecmp(name, "p20rp6a") == 0 || strcasecmp(name, "p20rp6alcc") == 0 ||
        strcasecmp(name, "p20rp8a") == 0 || strcasecmp(name, "p20rp8alcc") == 0 ||
        strcasecmp(name, "p20rp10a") == 0 || strcasecmp(name, "p20rp10alcc") == 0 ||
        strcasecmp(name, "p20xrp4") == 0 || strcasecmp(name, "p20xrp4lcc") == 0 ||
        strcasecmp(name, "p20xrp6") == 0 || strcasecmp(name, "p20xrp6lcc") == 0 ||
        strcasecmp(name, "p20xrp8") == 0 || strcasecmp(name, "p20xrp8lcc") == 0 ||
        strcasecmp(name, "p20xrp10") == 0 || strcasecmp(name, "p20xrp10lcc") == 0)
        correct_pal20rp_startup(image, got);
    if (strcasecmp(name, "p20x4") == 0 || strcasecmp(name, "p20x4lcc") == 0 ||
        strcasecmp(name, "p20x4mlcc") == 0)
        correct_pal20x_startup(image, got, 4);
    if (strcasecmp(name, "p20x8") == 0 || strcasecmp(name, "p20x8lcc") == 0 ||
        strcasecmp(name, "p20x8mlcc") == 0)
        correct_pal20x_startup(image, got, 8);
    if (strcasecmp(name, "p20x10") == 0 || strcasecmp(name, "p20x10lcc") == 0 ||
        strcasecmp(name, "p20x10mlcc") == 0)
        correct_pal20x_startup(image, got, 10);
    if (strcasecmp(name, "p20xrp4") == 0 || strcasecmp(name, "p20xrp4lcc") == 0)
        correct_pal20xrp4_connections(image, got, strcasecmp(name, "p20xrp4lcc") == 0);
    if (strcasecmp(name, "p20rsp8") == 0 || strcasecmp(name, "p20rsp8lcc") == 0)
        correct_rsp8_connections(image, got, strcasecmp(name, "p20rsp8lcc") == 0);
    if (strcasecmp(name, "p20rp4lcc") == 0 || strcasecmp(name, "p20rp8lcc") == 0)
        correct_pal20rp_lcc_feedback(image, got, strcasecmp(name, "p20rp8lcc") == 0 ? 8 : 4);
    if (strcasecmp(name, "p20rp8alcc") == 0)
        correct_pal20rp8_input_pin(image, got);
    if (strcasecmp(name, "p19l8rlcc") == 0 || strcasecmp(name, "p19l8tlcc") == 0 ||
        strcasecmp(name, "p19r4rlcc") == 0 || strcasecmp(name, "p19r4tlcc") == 0 ||
        strcasecmp(name, "p19r6rlcc") == 0 || strcasecmp(name, "p19r6tlcc") == 0 ||
        strcasecmp(name, "p19r8rlcc") == 0 || strcasecmp(name, "p19r8tlcc") == 0)
        correct_pal19_input_connection(image, got);
    if (strcasecmp(name, "p20ra10") == 0 || strcasecmp(name, "p20ra10lcc") == 0 ||
        strcasecmp(name, "p20ra10slcc") == 0 || strcasecmp(name, "p20ra10mlcc") == 0)
        correct_pal20ra10_startup(image, got);
    if (strcasecmp(name, "p16ra8") == 0)
        correct_pal16ra8_startup(image, got);
    if (strcasecmp(name, "p18v8") == 0)
        correct_pal18_feedback(image, got);
    if (strcasecmp(name, "g16z8s") == 0 || strcasecmp(name, "g16z8slcc") == 0)
        correct_gal16z8_simple_feedback(image, got, strcasecmp(name, "g16z8slcc") == 0);
    if (strcasecmp(name, "p18cv8") == 0)
        correct_peel18_register_feedback(image, got);
    if (strcasecmp(name, "p22vp10") == 0 || strcasecmp(name, "p22vp10lcc") == 0)
        correct_pal22vp10_register_feedback(image, got,
            strcasecmp(name, "p22vp10lcc") == 0 ? 28 : 24);
    if (strcasecmp(name, "g20xv10i") == 0 || strcasecmp(name, "g20xv10f") == 0 ||
        strcasecmp(name, "g20xv10ilcc") == 0 || strcasecmp(name, "g20xv10flcc") == 0)
        correct_gal20x_register_polarity(image, got);
    if (strcasecmp(name, "g16z8") == 0 || strcasecmp(name, "g16z8ms") == 0 ||
        strcasecmp(name, "g16z8lcc") == 0 || strcasecmp(name, "g16z8mslcc") == 0)
        correct_gal16z8_startup(image, got,
            strcasecmp(name, "g16z8lcc") == 0 || strcasecmp(name, "g16z8mslcc") == 0 ? 28 : 24,
            strcasecmp(name, "g16z8ms") == 0 || strcasecmp(name, "g16z8mslcc") == 0 ? 2 : 0);
    if (strcasecmp(name, "v2500b") == 0 || strcasecmp(name, "v2500blcc") == 0 ||
        strcasecmp(name, "v2500c") == 0 || strcasecmp(name, "v2500clcc") == 0 ||
        strcasecmp(name, "v2500cppk") == 0 || strcasecmp(name, "v2500cppklcc") == 0) {
        correct_2500_buried_functions(image, got);
    }
    if (strncasecmp(name, "v750", 4) == 0) {
        correct_atf750_output_feedback(image, got);
    }
    if (strncasecmp(name, "v750c", 5) == 0) {
        correct_atf750_feedback(image, got);
        correct_atf750_alias_columns(image, got);
    }
    if (strcasecmp(name, "g20vp8lcc") == 0 || strcasecmp(name, "g20vp8malcc") == 0 ||
        strcasecmp(name, "g20vp8mslcc") == 0 || strcasecmp(name, "g20vp8slcc") == 0)
        correct_vp8_plcc_pins(image, got);
    if (strcasecmp(name, "g16vp8ms") == 0) {
        correct_vp8_enable_pin(image, got);
    }
    if (strcasecmp(name, "g16v8hmslcc") == 0) {
        correct_v8h_plcc_reset(image, got);
    }
    if (strcasecmp(name, "g16v8hslcc") == 0) {
        correct_v8h_simple_input(image, got);
    }
    if (strcasecmp(name, "p1020g8lcc") == 0)
        correct_ecl_g8_plcc_gate(image, got);
    if (strcasecmp(name, "p1020g8") == 0 || strcasecmp(name, "p1020g8lcc") == 0)
        correct_ecl_g8_output_modes(image, got, strcasecmp(name, "p1020g8lcc") == 0 ? 28 : 24);
    if (strcasecmp(name, "g16z8slcc") == 0)
        correct_gal16z8_simple_input(image, got);
    if (strcasecmp(name, "g16v8hma") == 0 || strcasecmp(name, "g16v8hmalcc") == 0) {
        correct_v8h_complex_mode(image, got);
    }
    if (strcasecmp(name, "g24v10ms") == 0) {
        correct_gal24v10_rows(image, got);
    } else if (strcasecmp(name, "f18v8z") == 0 || strcasecmp(name, "f18v8zd") == 0 ||
               strcasecmp(name, "f18v8zs") == 0) {
        correct_peel_output_enable(image, got);
    } else if (strcasecmp(name, "v5000") == 0) {
        correct_5000_latch_selector(image, got);
    } else if (strcasecmp(name, "p26v12") == 0) {
        correct_pal26_feedback(image, got);
    }
    if (strncasecmp(name, "v750", 4) == 0 || strcasecmp(name, "v2500lcc") == 0) {
        correct_buried_d_polarity(image, got);
    }
    if (strcasecmp(name, "p1016rd4lcc") == 0 || strcasecmp(name, "p1016rd8lcc") == 0) {
        correct_ecl_reset_polarity(image, got);
    }
    if (strcasecmp(name, "p1016ld4lcc") == 0 || strcasecmp(name, "p1016ld8lcc") == 0) {
        unsigned count;
        uint8_t *h = image_records(image, got, 3, 152, &count);
        unsigned registers = strcasecmp(name, "p1016ld4lcc") == 0 ? 4 : 8;
        if (count == 1 && h[2] == 14 && h[3] == 28 && h[8] == 28 &&
            rd32(h + 21) == 2056 && rd16(h + 25) == registers &&
            h[27] == registers && rd16(h + 29) == 64) {
            correct_ecl_reset_polarity(image, got);
        }
    }
    if (strcasecmp(name, "f157") == 0)
        correct_pls157_enable_banks(image, got);
    if (strcasecmp(name, "p1016ld8") == 0) {
        correct_ecl_storage_selectors(image, got, 24, 8, 28);
    } else if (strcasecmp(name, "p1016ld8lcc") == 0) {
        correct_ecl_storage_selectors(image, got, 28, 8, 28);
    } else if (strcasecmp(name, "p1016ld4lcc") == 0) {
        correct_ecl_storage_selectors(image, got, 28, 4, 28);
    } else if (strcasecmp(name, "p1016rd8lcc") == 0) {
        correct_ecl_storage_selectors(image, got, 28, 8, 1);
    } else if (strcasecmp(name, "p1016rd4lcc") == 0) {
        correct_ecl_storage_selectors(image, got, 28, 4, 1);
    }
    if (strcasecmp(name, "p1016ld8") == 0) {
        correct_ecl_storage_state_polarity(image, got, 24, 8);
    } else if (strcasecmp(name, "p1016ld8lcc") == 0) {
        correct_ecl_storage_state_polarity(image, got, 28, 8);
    } else if (strcasecmp(name, "p1016ld4lcc") == 0) {
        correct_ecl_storage_state_polarity(image, got, 28, 4);
    } else if (strcasecmp(name, "plsi1016ld4") == 0) {
        /* The catalog's DIP LD4 already has the corrected selectors. */
        correct_ecl_storage_state_polarity(image, got, 24, 4);
    } else if (strcasecmp(name, "p1016rd4") == 0) {
        correct_ecl_storage_state_polarity(image, got, 24, 4);
    } else if (strcasecmp(name, "p1016rd8lcc") == 0) {
        correct_ecl_storage_state_polarity(image, got, 28, 8);
    } else if (strcasecmp(name, "p1016rd4lcc") == 0) {
        correct_ecl_storage_state_polarity(image, got, 28, 4);
    }
}
