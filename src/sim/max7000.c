/* SPDX-License-Identifier: BSD-2-Clause
 * MAX 7000 logic readback. The POF begins with five
 * products per cell, then cell settings, the programmable interconnect
 * array (PIA), pad settings and device controls. Resolve connections
 * after allocating nodes so feedback can cross LAB boundaries.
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
    unsigned cell_width, pad_width, pads, first_pad, pia, tail;
} array_t;

static unsigned field(const unsigned char *s, unsigned width)
{
    unsigned value = 0;
    for (unsigned k = 0; k < width; k++) value |= (unsigned)s[k] << k;
    return value;
}

static unsigned reverse3(unsigned v) { return (v & 2) | (v >> 2 & 1) | (v << 2 & 4); }

static void layout(array_t *a)
{
    const max7_part_t *d = a->d;
    int s = d->order[7] == 'S', b = d->order[7] == 'B';
    a->cell_width = s ? 13 : b ? 15 : 14;
    a->pad_width = s ? 6 : b ? 12 : 7;
    a->pads = d->cells <= 64    ? d->cells
              : d->cells == 128 ? 96
              : d->cells == 160 ? 100
              : d->cells == 192 ? 120
                                : 160;
    a->pia = d->cells * (440 + a->cell_width);
    a->tail = s ? 27 : b ? 46 : 36;
    a->first_pad = d->bits - a->tail - a->pad_width * a->pads;
}

static unsigned port_signal(sim_equations_t *e, unsigned pin, int role)
{
    char name[16];
    snprintf(name, sizeof(name), "P%u", pin);
    return eq_signal(e, name, "", pin, role, 0, 0);
}

/* Each LAB sees the same four groups of nine input lines. The
 * middle groups exchange adjacent banks of four cells, and the
 * far half reverses cell order. Measure one quadrant by selecting
 * a single switch and observing the package pin or feedback node.
 * Positive values select pads, negative values select feedback,
 * and 100 selects the group's dedicated input. */
static int mux_source(const max7_part_t *d, unsigned line, unsigned pos)
{
    static const signed char small[9][4] = {
        {-4, 100, 11, 0},  {-20, -2, 27, 0},  {-20, -1, 28, 25},
        {-19, -3, 27, 12}, {-19, -1, 26, 10}, {-18, -4, 28, 10},
        {-18, -2, 25, 9},  {-17, -3, 26, 11}, {-17, 100, 12, 9}};
    static const signed char medium[9][8] = {
        {-40, -24, -2, 60, 48, 31, 11, 9},  {-52, -38, -22, 60, 46, 32, 29, 0},
        {-52, -37, -23, -4, 59, 48, 30, 0}, {-51, -39, -22, -3, 58, 47, 30, 11},
        {-51, -37, -21, -1, 57, 31, 10, 0}, {-50, -40, -23, -1, 58, 46, 12, 0},
        {-50, -38, -4, 100, 47, 45, 10, 9}, {-49, -39, -21, -2, 59, 45, 29, 0},
        {-49, -24, -3, 100, 57, 32, 12, 0}};
    if (pos >= d->cells / 8) return 0;
    unsigned group = line / 9;
    int path = d->cells == 32 ? small[line % 9][pos] : medium[line % 9][pos];
    if (!path) return 0;
    if (path == 100) return d->pads->dedicated[group];
    unsigned cell = (path < 0 ? -path : path) - 1;
    if (group == 1 || group == 2) cell ^= 4;
    if (group >= 2) cell = d->cells - 1 - cell;
    return path < 0 ? -(int)(cell + 1) : d->pads->pin[cell];
}

typedef struct {
    int source[16][36];
    unsigned node[256], expander[256], mode[256], out[256];
    unsigned char reserved[257], driven[257], enable[256], high[256];
    int oe[6], inverted[6];
} matrix_t;

/* Controlled single-selector probes, in physical buffer order.
 * For larger dies 1..160 are pad slots, 161..164 dedicated pins,
 * and negative values are internal macrocell feedback. */
static const short enable32[6][4] = {{-10, 163, 2, 18}, {-19, 161, 27, 11}, {-17, -1, 28, 12},
                                     {-22, -6, 31, 15}, {-24, -8, 29, 13},  {-14, -30, 7, 23}};
static const short enable64[6][8] = {
    {-11, -30, -46, 163, 3, 24, 40, 50},  {-51, -49, -21, -3, -1, 46, 19, 13},
    {-52, -40, -24, -4, 161, 57, 19, 13}, {-53, -35, -19, -5, 64, 41, 25, 16},
    {-36, -33, -20, -17, 63, 41, 25, 14}, {-25, -41, -62, 5, 17, 19, 35, 53}};
static const short select128[36][13] = {
    {-104, -84, -70, -55, -35, -22, -2, 161, 68, 58, 31, 22, 0},
    {-116, -102, -82, -55, -33, -23, -4, 92, 84, 60, 47, 22, 0},
    {-116, -101, -83, -72, -54, -35, -21, 93, 84, 59, 48, 33, 9},
    {-115, -103, -82, -71, -53, -34, -21, -2, 83, 67, 47, 32, 8},
    {-115, -101, -81, -69, -36, -22, -1, 92, 83, 59, 46, 24, 7},
    {-114, -104, -83, -69, -53, -33, -3, 91, 82, 68, 48, 24, 8},
    {-114, -102, -72, -56, -34, -24, -1, 161, 82, 60, 33, 23, 0},
    {-113, -103, -81, -70, -54, -24, -4, 91, 69, 67, 46, 31, 9},
    {-113, -84, -71, -56, -36, -23, -3, 93, 69, 58, 32, 23, 7},
    {-100, -88, -66, -51, -39, -18, -6, 162, 71, 55, 34, 19, 0},
    {-120, -98, -86, -51, -37, -19, -8, 95, 81, 57, 44, 19, 0},
    {-120, -97, -87, -68, -50, -39, -17, 96, 81, 56, 45, 36, 12},
    {-119, -99, -86, -67, -49, -38, -17, -6, 80, 70, 44, 35, 11},
    {-119, -97, -85, -65, -40, -18, -5, 95, 80, 56, 43, 21, 10},
    {-118, -100, -87, -65, -49, -37, -7, 94, 79, 71, 45, 21, 11},
    {-118, -98, -68, -52, -38, -20, -5, 162, 79, 57, 36, 20, 0},
    {-117, -99, -85, -66, -50, -20, -8, 94, 72, 70, 43, 34, 12},
    {-117, -88, -67, -52, -40, -19, -7, 96, 72, 55, 35, 20, 10},
    {-29, -41, -63, -78, -90, -111, -123, 163, 26, 42, 63, 78, 0},
    {-9, -31, -43, -78, -92, -110, -121, 2, 16, 40, 53, 78, 0},
    {-9, -32, -42, -61, -79, -90, -112, 1, 16, 41, 52, 61, 85},
    {-10, -30, -43, -62, -80, -91, -112, -123, 17, 27, 53, 62, 86},
    {-10, -32, -44, -64, -89, -111, -124, 2, 17, 41, 54, 76, 87},
    {-11, -29, -42, -64, -80, -92, -122, 3, 18, 26, 52, 76, 86},
    {-11, -31, -61, -77, -91, -109, -124, 163, 18, 40, 61, 77, 0},
    {-12, -30, -44, -63, -79, -109, -121, 3, 25, 27, 54, 63, 85},
    {-12, -41, -62, -77, -89, -110, -122, 1, 25, 42, 62, 77, 87},
    {-25, -45, -59, -74, -94, -107, -127, 164, 29, 39, 66, 75, 0},
    {-13, -27, -47, -74, -96, -106, -125, 5, 13, 37, 50, 75, 0},
    {-13, -28, -46, -57, -75, -94, -108, 4, 13, 38, 49, 64, 88},
    {-14, -26, -47, -58, -76, -95, -108, -127, 14, 30, 50, 65, 89},
    {-14, -28, -48, -60, -93, -107, -128, 5, 14, 38, 51, 73, 90},
    {-15, -25, -46, -60, -76, -96, -126, 6, 15, 29, 49, 73, 89},
    {-15, -27, -57, -73, -95, -105, -128, 164, 15, 37, 64, 74, 0},
    {-16, -26, -48, -59, -75, -105, -125, 6, 28, 30, 51, 66, 88},
    {-16, -45, -58, -73, -93, -106, -126, 4, 28, 39, 65, 74, 90},
};
static const short enable128[6][13] = {
    {-11, -32, -43, -64, -80, -91, -112, -123, 163, 18, 42, 54, 78},
    {-115, -101, -83, -69, -53, -35, -21, -3, 161, 84, 60, 48, 24},
    {-115, -104, -83, -72, -56, -35, -24, -3, 82, 58, 46, 22, 8},
    {-117, -99, -85, -67, -51, -37, -19, -5, 96, 72, 44, 36, 12},
    {-120, -99, -88, -67, -51, -40, -19, -8, 94, 70, 34, 20, 10},
    {-16, -27, -48, -59, -75, -96, -107, -128, 6, 30, 66, 74, 90},
};
static const short select160[36][15] = {
    {-136, -116, -102, -83, -67, -54, -34, -24, 161, 89, 68, 58, 39, 19, 0},
    {-148, -134, -114, -83, -65, -55, -36, -22, -4, 96, 77, 58, 27, 20, 7},
    {-148, -133, -115, -104, -82, -67, -53, -23, -4, 90, 88, 70, 47, 39, 18},
    {-147, -135, -114, -103, -81, -66, -53, -34, -3, 97, 77, 69, 46, 38, 18},
    {-147, -133, -113, -101, -68, -54, -33, -22, -3, 90, 76, 60, 40, 19, 0},
    {-146, -136, -115, -101, -81, -65, -35, -21, -2, 161, 88, 60, 46, 27, 6},
    {-146, -134, -104, -84, -66, -56, -33, -24, -2, 96, 70, 59, 38, 26, 0},
    {-145, -135, -113, -102, -82, -56, -36, -21, -1, 97, 76, 68, 47, 26, 7},
    {-145, -116, -103, -84, -68, -55, -35, -23, -1, 89, 69, 59, 40, 20, 6},
    {-152, -132, -118, -99, -71, -50, -38, -20, 162, 99, 78, 50, 36, 16, 0},
    {-88, -150, -130, -99, -69, -51, -40, -18, -8, 56, 87, 50, 29, 17, 9},
    {-88, -149, -131, -120, -98, -71, -49, -19, -8, 100, 98, 80, 49, 36, 10},
    {-87, -151, -130, -119, -97, -70, -49, -38, -7, 57, 87, 79, 48, 30, 10},
    {-87, -149, -129, -117, -72, -50, -37, -18, -7, 100, 86, 67, 37, 16, 0},
    {-86, -152, -131, -117, -97, -69, -39, -17, -6, 162, 98, 67, 48, 29, 8},
    {-86, -150, -120, -100, -70, -52, -37, -20, -6, 56, 80, 66, 30, 28, 0},
    {-85, -151, -129, -118, -98, -52, -40, -17, -5, 57, 86, 78, 49, 28, 9},
    {-85, -132, -119, -100, -72, -51, -39, -19, -5, 99, 79, 66, 37, 17, 8},
    {-29, -41, -63, -74, -122, -143, -155, -89, 163, 14, 35, 71, 85, 55, 0},
    {-9, -31, -43, -74, -124, -142, -153, -91, -109, 2, 21, 71, 92, 54, 64},
    {-9, -32, -42, -61, -75, -122, -144, -90, -109, 13, 15, 33, 72, 85, 63},
    {-10, -30, -43, -62, -76, -123, -144, -155, -110, 1, 21, 34, 83, 91, 63},
    {-10, -32, -44, -64, -121, -143, -156, -91, -110, 13, 22, 41, 84, 55, 0},
    {-11, -29, -42, -64, -76, -124, -154, -92, -111, 163, 15, 41, 83, 92, 65},
    {-11, -31, -61, -73, -123, -141, -156, -89, -111, 2, 33, 42, 91, 53, 0},
    {-12, -30, -44, -63, -75, -141, -153, -92, -112, 1, 22, 35, 72, 53, 64},
    {-12, -41, -62, -73, -121, -142, -154, -90, -112, 14, 34, 42, 84, 54, 65},
    {-25, -45, -59, -78, -138, -159, -95, -105, 164, 11, 32, 45, 94, 62, 0},
    {-13, -27, -47, -78, -140, -158, -93, -107, -125, 4, 23, 45, 51, 61, 74},
    {-13, -28, -46, -57, -79, -138, -160, -106, -125, 5, 12, 25, 81, 94, 73},
    {-14, -26, -47, -58, -80, -139, -160, -95, -126, 3, 23, 31, 82, 95, 73},
    {-14, -28, -48, -60, -137, -159, -96, -107, -126, 5, 24, 43, 93, 62, 0},
    {-15, -25, -46, -60, -80, -140, -94, -108, -127, 164, 12, 43, 82, 51, 75},
    {-15, -27, -57, -77, -139, -157, -96, -105, -127, 4, 25, 44, 95, 52, 0},
    {-16, -26, -48, -59, -79, -157, -93, -108, -128, 3, 24, 32, 81, 52, 74},
    {-16, -45, -58, -77, -137, -158, -94, -106, -128, 11, 31, 44, 93, 61, 75},
};
static const short enable160[6][15] = {
    {-11, -32, -43, -64, -75, -123, -144, -155, -91, -112, 163, 35, 85, 55, 65},
    {-145, -136, -115, -102, -83, -67, -54, -35, -24, -1, 161, 97, 77, 47, 27},
    {-147, -136, -115, -104, -83, -67, -56, -35, -24, -3, 90, 70, 60, 40, 20},
    {-86, -152, -129, -118, -99, -70, -51, -38, -17, -8, 57, 87, 67, 37, 17},
    {-88, -152, -131, -120, -99, -72, -51, -40, -19, -8, 100, 80, 50, 30, 10},
    {-16, -27, -48, -59, -80, -139, -160, -96, -107, -128, 5, 25, 45, 95, 75},
};
static const short select192[36][18] = {
    {-168, -148, -134, -115, -103, -86, -66, -56, -24, -4, 116, 108, 89, 69, 58, 46, 18, 0},
    {-180, -166, -146, -115, -101, -87, -68, -54, -36, -22, -2, 108, 77, 70, 60, 39, 27, 6},
    {-180, -165, -147, -136, -114, -103, -85, -55, -36, -21, -3, 161, 97, 89, 68, 40, 27, 0},
    {-179, -167, -146, -135, -113, -102, -85, -66, -35, -23, -2, 117, 96, 88, 68, 58, 26, 7},
    {-179, -165, -145, -133, -104, -86, -65, -54, -35, -21, -1, 110, 90, 69, 47, 39, 26, 0},
    {-178, -168, -147, -133, -113, -101, -67, -53, -34, -24, -3, 110, 96, 77, 59, 38, 20, 18},
    {-178, -166, -136, -116, -102, -88, -65, -56, -34, -22, 161, 109, 88, 76, 47, 46, 20, 6},
    {-177, -167, -145, -134, -114, -88, -68, -53, -33, -23, -1, 116, 97, 76, 60, 38, 19, 7},
    {-177, -148, -135, -116, -104, -87, -67, -55, -33, -4, 117, 109, 90, 70, 59, 40, 19, 0},
    {-184, -164, -150, -131, -119, -82, -70, -52, -20, -8, 66, 118, 99, 79, 50, 48, 10, 0},
    {-100, -182, -162, -131, -117, -83, -72, -50, -40, -18, -6, 118, 87, 80, 57, 36, 29, 8},
    {-100, -181, -163, -152, -130, -119, -81, -51, -40, -17, -7, 162, 107, 99, 78, 37, 29, 0},
    {-99, -183, -162, -151, -129, -118, -81, -70, -39, -19, -6, 67, 106, 98, 78, 50, 28, 9},
    {-99, -181, -161, -149, -120, -82, -69, -50, -39, -17, -5, 120, 100, 79, 49, 36, 28, 0},
    {-98, -184, -163, -149, -129, -117, -71, -49, -38, -20, -7, 120, 106, 87, 56, 30, 17, 10},
    {-98, -182, -152, -132, -118, -84, -69, -52, -38, -18, 162, 119, 98, 86, 49, 48, 17, 8},
    {-97, -183, -161, -150, -130, -84, -72, -49, -37, -19, -5, 66, 107, 86, 57, 30, 16, 9},
    {-97, -164, -151, -132, -120, -83, -71, -51, -37, -8, 67, 119, 100, 80, 56, 37, 16, 0},
    {-29, -41, -63, -74, -94, -143, -155, -173, -109, -121, 2, 15, 34, 54, 85, 92, 65, 0},
    {-9, -31, -43, -74, -96, -142, -153, -175, -185, -111, -123, 15, 41, 53, 83, 104, 111, 72},
    {-9, -32, -42, -61, -75, -94, -144, -174, -185, -112, -122, 163, 21, 34, 55, 103, 111, 0},
    {-10, -30, -43, -62, -76, -95, -144, -155, -186, -110, -123, 1, 22, 35, 55, 85, 112, 71},
    {-10, -32, -44, -64, -93, -143, -156, -175, -186, -112, -124, 13, 33, 54, 91, 104, 112, 0},
    {-11, -29, -42, -64, -76, -96, -154, -176, -187, -109, -122, 13, 22, 41, 84, 105, 63, 65},
    {-11, -31, -61, -73, -95, -141, -156, -173, -187, -111, 163, 14, 35, 42, 91, 92, 63, 72},
    {-12, -30, -44, -63, -75, -141, -153, -176, -188, -110, -124, 2, 21, 42, 83, 105, 64, 71},
    {-12, -41, -62, -73, -93, -142, -154, -174, -188, -121, 1, 14, 33, 53, 84, 103, 64, 0},
    {-25, -45, -59, -78, -90, -159, -171, -189, -125, -137, 4, 12, 31, 51, 95, 102, 75, 0},
    {-13, -27, -47, -78, -92, -158, -169, -191, -105, -127, -139, 12, 43, 45, 93, 114, 61, 82},
    {-13, -28, -46, -57, -79, -90, -160, -190, -105, -128, -138, 164, 23, 31, 52, 113, 61, 0},
    {-14, -26, -47, -58, -80, -91, -160, -171, -106, -126, -139, 3, 24, 32, 52, 95, 62, 81},
    {-14, -28, -48, -60, -89, -159, -172, -191, -106, -128, -140, 5, 25, 51, 101, 114, 62, 0},
    {-15, -25, -46, -60, -80, -92, -170, -192, -107, -125, -138, 5, 24, 43, 94, 115, 73, 75},
    {-15, -27, -57, -77, -91, -157, -172, -189, -107, -127, 164, 11, 32, 44, 101, 102, 73, 82},
    {-16, -26, -48, -59, -79, -157, -169, -192, -108, -126, -140, 4, 23, 44, 93, 115, 74, 81},
    {-16, -45, -58, -77, -89, -158, -170, -190, -108, -137, 3, 11, 25, 45, 94, 113, 74, 0},
};
static const short enable192[6][18] = {
    {-11, -32, -43, -64, -75, -96, -144, -155, -176, -187, -112, -123, 163, 35, 55, 85, 105, 65},
    {-179, -165, -147, -133, -115, -101, -85, -67, -53, -35, -21, -3, 161, 90, 70, 60, 40, 20},
    {-177, -166, -145, -134, -113, -102, -86, -65, -54, -33, -22, -1, 116, 96, 76, 46, 26, 6},
    {-99, -181, -163, -149, -131, -117, -83, -69, -51, -37, -19, -5, 120, 100, 80, 50, 30, 10},
    {-97, -182, -161, -150, -129, -118, -81, -70, -49, -38, -17, -6, 66, 106, 86, 56, 36, 16},
    {-16, -27, -48, -59, -80, -91, -160, -171, -192, -107, -128, -139, 5, 25, 45, 95, 115, 75},
};
static const short select256[36][24] = {
    {-200, -212, -150, -163, -231, -242, -182, -120, -40, -100, -86, -19,
     -7,   -66,  86,   129,  106,  157,  79,   36,   67,  17,   8,   46},
    {-132, -198, -210, -163, -229, -243, -184, -118, -52, -38, -98, -19,
     -5,   -67,  164,  137,  100,  149,  120,  36,   60,  58,  10,  0},
    {-132, -197, -211, -152, -162, -231, -241, -119, -52, -37, -99, -88,
     -18,  -7,   -65,  128,  100,  148,  156,  118,  30,  67,  16,  0},
    {-131, -199, -210, -151, -161, -230, -241, -182, -51, -39, -98, -87,
     -17,  -6,   -65,  86,   99,   150,  120,  80,   29,  66,  16,  8},
    {-131, -197, -209, -149, -232, -242, -181, -118, -51, -37, -97, -85,
     -8,   -66,  130,  137,  99,   148,  119,  78,   28,  17,  47,  0},
    {-130, -200, -211, -149, -161, -229, -183, -117, -50, -40, -99, -85,
     -17,  -5,   87,   136,  98,   106,  156,  78,   29,  60,  9,   0},
    {-130, -198, -152, -164, -230, -244, -181, -120, -50, -38, -88, -20,
     -6,   -68,  130,  129,  98,   149,  118,  37,   66,  59,  47,  46},
    {-129, -199, -209, -150, -162, -244, -184, -117, -49, -39, -97, -86,
     -18,  -68,  164,  136,  107,  150,  119,  79,   30,  59,  10,  0},
    {-129, -212, -151, -164, -232, -243, -183, -119, -49, -100, -87, -20,
     -8,   -67,  87,   128,  107,  157,  80,   37,   28,  58,   9,   0},
    {-136, -196, -214, -147, -167, -226, -246, -116, -36, -104, -82, -23,
     -3,   -70,  116,  89,   96,   147,  76,   38,   69,  19,   50,  48},
    {-180, -134, -194, -147, -165, -227, -248, -114, -56, -34, -102, -23,
     -1,   -71,  163,  127,  140,  109,  160,  38,   57,  20,  7,    0},
    {-180, -133, -195, -216, -146, -167, -225, -115, -56, -33, -103, -84,
     -22,  -3,   -69,  88,   140,  108,  146,  158,  27,  69,  18,   0},
    {-179, -135, -194, -215, -145, -166, -225, -246, -55, -35, -102, -83,
     -21,  -2,   -69,  116,  139,  110,  160,  77,   26,  68,  18,   50},
    {-179, -133, -193, -213, -168, -226, -245, -114, -55, -33, -101, -81,
     -4,   -70,  90,   127,  139,  108,  159,  40,   70,  19,  49,   0},
    {-178, -136, -195, -213, -145, -165, -247, -113, -54, -36, -103, -81,
     -21,  -1,   117,  126,  138,  96,   146,  40,   26,  57,  6,    0},
    {-178, -134, -216, -148, -166, -228, -245, -116, -54, -34, -84, -24,
     -2,   -72,  90,   89,   138,  109,  158,  39,   68,  56,  49,  48},
    {-177, -135, -193, -214, -146, -228, -248, -113, -53, -35, -101, -82,
     -22,  -72,  163,  126,  97,   110,  159,  76,   27,  56,  7,    0},
    {-177, -196, -215, -148, -168, -227, -247, -115, -53, -104, -83, -24,
     -4,   -71,  117,  88,   97,   147,  77,   39,   70,  20,   6,   0},
    {-13,  -25,  -95, -106, -46, -59, -127, -237, -157, -217, -207, -138,
     -190, -251, 42,  4,    62,  31,  144,  102,  131,  81,   115,  152},
    {-73,  -15,  -27, -106, -48, -58, -125, -239, -169, -159, -219, -138,
     -192, -250, 162, 11,   53,  24,  73,   102,  123,  125,  113,  0},
    {-73,  -16,  -26,  -93, -107, -46, -60, -238, -169, -160, -218, -205,
     -139, -190, -252, 5,   53,   25,  32,  75,   93,   131,  82,   0},
    {-74,  -14,  -27,  -94, -108, -47, -60, -127, -170, -158, -219, -206,
     -140, -191, -252, 42,  54,   23,  73,  143,  94,   132,  82,   115},
    {-74,  -16,  -28, -96, -45, -59, -128, -239, -170, -160, -220, -208,
     -189, -251, 3,   11,  54,  25,  74,   145,  95,   81,   151,  0},
    {-75,  -13,  -26, -96, -108, -48, -126, -240, -171, -157, -218, -208,
     -140, -192, 41,  12,  55,   62,  32,   145,  94,   123,  114,  0},
    {-75,  -15,  -93, -105, -47, -57, -128, -237, -171, -159, -205, -137,
     -191, -249, 3,   4,    55,  24,  75,   101,  132,  124,  151,  152},
    {-76,  -14,  -28, -95, -107, -57, -125, -240, -172, -158, -220, -207,
     -139, -249, 162, 12,  61,   23,  74,   144,  93,   124,  113,  0},
    {-76,  -25,  -94, -105, -45, -58, -126, -238, -172, -217, -206, -137,
     -189, -250, 41,  5,    61,  31,  143,  101,  95,   125,  114,  0},
    {-9,   -29,  -91, -110, -42, -63, -123, -173, -221, -201, -143, -186,
     -254, -235, 44,  1,    64,  33,  104,  92,   121,  111,  155,  142},
    {-77,  -11,  -31, -110, -44, -62, -121, -175, -153, -223, -203, -186,
     -256, -234, 161, 13,   15,  21,  35,   92,   83,   85,   153,  0},
    {-77,  -12,  -30,  -89, -111, -42, -64, -174, -153, -224, -202, -141,
     -187, -254, -236, 2,   15,   22,  34,  72,   133,  121,  112,  0},
    {-78,  -10,  -31,  -90, -112, -43, -64, -123, -154, -222, -203, -142,
     -188, -255, -236, 44,  51,   65,  35,  103,  134,  122,  112,  155},
    {-78,  -12,  -32, -92, -41, -63, -124, -175, -154, -224, -204, -144,
     -253, -235, 45,  13,  51,  22,  71,   105,  135,  111,  141,  0},
    {-79,  -9,   -30, -92, -112, -44, -122, -176, -155, -221, -202, -144,
     -188, -256, 43,  14,  52,   64,  34,   105,  134,  83,   154,  0},
    {-79,  -11,  -89, -109, -43, -61, -124, -173, -155, -223, -141, -185,
     -255, -233, 45,  1,    52,  21,  72,   91,   122,  84,   141,  142},
    {-80,  -10,  -32, -91, -111, -61, -121, -176, -156, -222, -204, -143,
     -187, -233, 161, 14,  63,   65,  71,   104,  133,  84,   153,  0},
    {-80,  -29,  -90, -109, -41, -62, -122, -174, -156, -201, -142, -185,
     -253, -234, 43,  2,    63,  33,  103,  91,   135,  85,   154,  0},
};
static const short enable256[6][24] = {
    {-73,  -16,  -25,  -96,  -105, -48, -57, -128, -240, -169, -160, -217,
     -208, -137, -192, -249, 162,  55,  25,  75,   145,  95,   125,  115},
    {-129, -200, -209, -152, -161, -232, -241, -184, -120, -49, -40, -97,
     -88,  -17,  -8,   -65,  164,  100,  150,  120,  80,   30,  60,  10},
    {-131, -197, -211, -149, -163, -229, -243, -181, -117, -51, -37, -99,
     -85,  -19,  -5,   -67,  87,   137,  107,  157,  37,   67,  17,  47},
    {-177, -136, -193, -216, -145, -168, -225, -248, -113, -56, -33, -104,
     -81,  -24,  -1,   -72,  90,   140,  110,  160,  40,   70,  20,  50},
    {-179, -133, -195, -213, -147, -165, -227, -245, -115, -53, -35, -101,
     -83,  -21,  -3,   -69,  117,  127,  97,   147,  77,   27,  57,  7},
    {-80,  -9,   -32,  -89,  -112, -41, -64, -121, -176, -153, -224, -201,
     -144, -185, -256, -233, 45,   15,  65,  35,   105,  135,  85,   155},
};

static int resolve(const max7_part_t *d, int value)
{
    if (value <= 0) return value;
    return value > 160 ? d->pads->dedicated[value - 161] : d->pads->pin[value - 1];
}

unsigned max7_route_width(const max7_part_t *d)
{
    unsigned n = d->cells;
    return n == 32 ? 4 : n == 64 ? 8 : n == 128 ? 13 : n == 160 ? 15 : n == 192 ? 18 : 24;
}

int max7_route(const max7_part_t *d, unsigned line, unsigned pos)
{
    unsigned n = d->cells;
    if (line >= 36 || pos >= max7_route_width(d)) return 0;
    if (n <= 64) return mux_source(d, line, pos);
    return resolve(d, n == 128   ? select128[line][pos]
                      : n == 160 ? select160[line][pos]
                      : n == 192 ? select192[line][pos]
                                 : select256[line][pos]);
}

int max7_enable_route(const max7_part_t *d, unsigned k, unsigned pos)
{
    unsigned n = d->cells;
    if (k >= 6 || pos >= max7_route_width(d)) return 0;
    return resolve(d, n == 32    ? enable32[k][pos]
                      : n == 64  ? enable64[k][pos]
                      : n == 128 ? enable128[k][pos]
                      : n == 160 ? enable160[k][pos]
                      : n == 192 ? enable192[k][pos]
                                 : enable256[k][pos]);
}

/* Select the other end of the two-by-two switch. LABs in opposing
 * halves are paired. The 256-cell die preserves the low two LAB bits.
 * The second bank of line switches is the inverse of the first. */
static unsigned partner(unsigned cells, unsigned slot)
{
    static const unsigned char paired[2][36] = {
        {9,  11, 10, 13, 12, 15, 14, 17, 16, 1,  0,  3,  2,  5,  4,  7,  6,  8,
         28, 27, 30, 29, 32, 31, 34, 33, 35, 18, 20, 19, 22, 21, 24, 23, 26, 25},
        {10, 9,  12, 11, 14, 13, 16, 15, 17, 0,  2,  1,  4,  3,  6,  5,  8,  7,
         27, 29, 28, 31, 30, 33, 32, 35, 34, 19, 18, 21, 20, 23, 22, 25, 24, 26}};
    unsigned lab = slot / 36, other = cells == 256 ? lab ^ 12u : cells / 16 - 1 - lab;
    return other * 36 + paired[lab >= cells / 32][slot % 36];
}

static void switches(array_t *a, matrix_t *m)
{
    const max7_part_t *d = a->d;
    unsigned n = d->cells, lines = n / 16 * 36;
    unsigned width = n == 32 ? 4 : n == 64 ? 8 : n == 128 ? 13 : n == 160 ? 15 : n == 192 ? 18 : 24;
    unsigned step = width + (n >= 128) + (d->order[7] == 'B' ? 2 : 0);
    unsigned pos = a->pia;
    int buffer[576] = {0};
    for (unsigned i = 0; i < lines; i++) {
        const unsigned char *b = a->bits + pos;
        pos += step;
        unsigned line = i % 36;
        int selected = 0;
        for (unsigned j = 0; j < step; j++) {
            if (b[j] || (n >= 128 && j == width)) continue;
            if (j >= width || selected) bad("invalid MAX 7000 PIA selection");
            int v = n <= 64 ? mux_source(d, line, j)
                            : resolve(d, n == 128   ? select128[line][j]
                                         : n == 160 ? select160[line][j]
                                         : n == 192 ? select192[line][j]
                                                    : select256[line][j]);
            /* Unused lines can select an unbonded pad. Validate the
             * resolved source when a product actually reads the line. */
            selected = 1;
            buffer[i] = v;
        }
    }
    for (unsigned i = 0; i < lines; i++) {
        unsigned pick = n >= 128 && !a->bits[a->pia + i * step + width] ? partner(n, i) : i;
        m->source[i / 36][i % 36] = buffer[pick];
    }
    /* Each global enable has its own selector and polarity. B dies
     * follow each with two more bits, which every fit leaves erased. */
    for (unsigned i = 0; i < 6; i++) {
        for (unsigned j = 0; j < width; j++, pos++) {
            if (a->bits[pos]) continue;
            int v = resolve(d, n == 32    ? enable32[i][j]
                               : n == 64  ? enable64[i][j]
                               : n == 128 ? enable128[i][j]
                               : n == 160 ? enable160[i][j]
                               : n == 192 ? enable192[i][j]
                                          : enable256[i][j]);
            if (!v || m->oe[i]) bad("invalid MAX 7000 global route");
            m->oe[i] = v;
        }
        m->inverted[i] = a->bits[pos++];
        if (!m->oe[i] && !m->inverted[i]) bad("incomplete MAX 7000 global route");
        if (d->order[7] == 'B' && !(a->bits[pos++] && a->bits[pos++]))
            bad("unsupported MAX 7000 global route");
    }
    if (pos > a->first_pad || memchr(a->bits + pos, 0, a->first_pad - pos))
        bad("unsupported MAX 7000 global route");
}

static unsigned matrix_input(array_t *a, matrix_t *m, int source)
{
    if (source < 0) {
        unsigned c = (unsigned)(-source - 1);
        if (!m->node[c]) bad("MAX 7000 feedback from inactive cell");
        return m->node[c] - 1;
    }
    if (!source || m->reserved[source]) bad("invalid MAX 7000 product input");
    if (m->driven[source]) {
        char name[16];
        snprintf(name, sizeof(name), "P%d", source);
        return eq_signal(a->e, name, "io", source, SIM_EQ_INPUT, 0, 0);
    }
    return port_signal(a->e, (unsigned)source, SIM_EQ_INPUT);
}

/* A direct product uses the XOR input alone. The other use of
 * bit 7 passes products to the next cell in the LAB. */
static int direct_product(unsigned mode) { return (mode & 0x182) == 0x82; }

static int donor(unsigned mode) { return (mode & 0x182) == 0x80; }

static void matrix_term(array_t *a, matrix_t *m, unsigned cell, unsigned row, sim_eq_equation_t *q)
{
    const unsigned char *term = a->bits + 440 * cell + 88 * row;
    if (!memchr(term, 1, 88)) return;
    sim_eq_literal_t lit[52];
    unsigned n = 0;
    for (unsigned j = 0; j < 36; j++) {
        unsigned pair = field(term + 2 * j, 2);
        if (pair == 3) continue;
        if (!pair) bad("invalid MAX 7000 product input");
        lit[n++] = (sim_eq_literal_t){matrix_input(a, m, m->source[cell / 16][j]), pair == 1};
    }
    for (unsigned j = 0; j < 16; j++)
        if (!term[72 + j]) {
            unsigned id = m->expander[cell / 16 * 16 + j];
            if (!id || (row == 0 && (m->mode[cell] & 1))) bad("unsupported MAX 7000 expander");
            lit[n++] = (sim_eq_literal_t){id - 1, 0};
        }
    unsigned mode = m->mode[cell];
    eq_add_term(a->e, q, row == 1 && (mode & 2) && !direct_product(mode), lit, n, 0);
}

static void single(sim_equations_t *e, unsigned id, const char *ext, unsigned source, int inv)
{
    sim_eq_literal_t v = {source, inv};
    eq_add_term(e, eq_equation(e, id, ext), 0, &v, 1, 0);
}

static void sum_terms(array_t *a, matrix_t *m, unsigned i, sim_eq_equation_t *q)
{
    unsigned mode = m->mode[i];
    if (!(mode & 1)) matrix_term(a, m, i, 0, q);
    matrix_term(a, m, i, 1, q);
    if (!(mode & 4)) matrix_term(a, m, i, 2, q);
    if (!(mode & 8)) matrix_term(a, m, i, 3, q);
    if (!(mode & 0x10)) matrix_term(a, m, i, 4, q);
}

static void logic(array_t *a, matrix_t *m, unsigned i)
{
    unsigned mode = m->mode[i];
    sim_equations_t *e = a->e;
    if (m->expander[i]) {
        sim_eq_equation_t *q = eq_equation(e, m->expander[i] - 1, "");
        q->negated = 1;
        matrix_term(a, m, i, 0, q);
    }
    if (!m->node[i]) return;
    unsigned id = m->node[i] - 1;
    int reg = !(mode & 0x400) && !donor(mode);
    sim_eq_equation_t *q = eq_equation(e, id, reg ? (mode & 0x100 ? "t" : "d") : "");
    if (reg && m->high[i]) e->signals[id].initial = 1;
    if (direct_product(mode)) {
        matrix_term(a, m, i, 1, q);
    } else if (mode & 0x80) {
        eq_add_term(e, q, 0, NULL, 0, 0);
    } else {
        for (unsigned j = i; j % 16 && donor(m->mode[j - 1]); j--) sum_terms(a, m, j - 1, q);
        if (mode & 2) q->ngroups = 2;
        sum_terms(a, m, i, q);
        if ((mode & 0x200) && !(mode & 2)) {
            if (reg) {
                q->ngroups = 2;
                eq_add_term(e, q, 1, NULL, 0, 0);
            } else
                q->negated = 1;
        }
    }
    if (reg) {
        const unsigned short *ded = a->d->pads->dedicated;
        int second = !(mode & 0x1000);
        int alternate = second && !a->bits[a->d->bits - (a->cell_width == 13 ? 26 : 35)];
        if (mode & 0x20)
            matrix_term(a, m, i, 3, eq_equation(e, id, "ck"));
        else {
            /* The 256-cell die numbers the dedicated inputs in the
             * opposite order from the smaller dies. */
            unsigned clock = (a->d->cells == 256) != alternate ? 0 : 3;
            single(e, id, "ck", matrix_input(a, m, ded[clock]), second && !alternate);
            if (mode & 8) matrix_term(a, m, i, 3, eq_equation(e, id, "ce"));
        }
        if (mode & 0x10) matrix_term(a, m, i, 4, eq_equation(e, id, "ap"));
        if (mode & 0x40)
            single(e, id, "ar", matrix_input(a, m, ded[a->d->cells == 256 ? 2 : 1]), 1);
        else if (mode & 4)
            matrix_term(a, m, i, 2, eq_equation(e, id, "ar"));
    }
    if (m->out[i]) {
        single(e, m->out[i] - 1, "", id, 0);
        if (m->enable[i]) {
            unsigned k = m->enable[i] - 1;
            single(e, m->out[i] - 1, "oe", matrix_input(a, m, m->oe[k]), m->inverted[k]);
        }
    }
}

/* Check combinations before decoding the individual controls. Accept
 * only the settings that fitted images have shown on the die family
 * ('S', 'A' for AE, or 'B'); bit 11, the turbo bit, is already clear. */
static int listed(const unsigned short *list, size_t n, unsigned mode)
{
    for (size_t i = 0; i < n; i++)
        if (list[i] == mode) return 1;
    return 0;
}

static int supported_mode(unsigned mode, int family)
{
    /* Seen on all three families: in MAX+PLUS II fits (among them
     * probes of five-term sums, of registers with single controls, and
     * of the settings Quartus II S fits had shown, on either global
     * clock with clock enable, clear or preset), and (0x10a1, 0x114d,
     * 0x11cf, 0x142d, 0x1622) in Quartus II fits of one design on S, AE
     * and B parts. */
    static const unsigned short shared[] = {
        0x0000, 0x0001, 0x0009, 0x000d, 0x0041, 0x0049, 0x008b, 0x009f, 0x0100, 0x0101, 0x0109,
        0x010d, 0x0141, 0x0201, 0x0202, 0x0203, 0x020d, 0x021b, 0x025b, 0x0300, 0x0301, 0x0309,
        0x030d, 0x1000, 0x1001, 0x1004, 0x1005, 0x1009, 0x100d, 0x1010, 0x102f, 0x1041, 0x108b,
        0x108f, 0x109b, 0x109f, 0x10a1, 0x10ab, 0x10bf, 0x10cb, 0x10df, 0x1100, 0x1101, 0x1104,
        0x1105, 0x1109, 0x110d, 0x1119, 0x111d, 0x1139, 0x113d, 0x1140, 0x1141, 0x1148, 0x114d,
        0x115d, 0x1179, 0x11cf, 0x1200, 0x1201, 0x1204, 0x1207, 0x1208, 0x120b, 0x120d, 0x1210,
        0x1212, 0x1217, 0x121b, 0x121d, 0x123b, 0x123e, 0x125b, 0x127b, 0x1301, 0x130d, 0x131d,
        0x1420, 0x1421, 0x142d, 0x1439, 0x14bf, 0x1620, 0x1621, 0x1622, 0x1623, 0x163b, 0x163d,
        0x16a0, 0x16b1};
    /* Seen on S only: Quartus II S fits, in forms MAX+PLUS II does not
     * produce on any family (a product clock without bit 12, a lender
     * with register bits, rows 2 or 3 skipped while row 4 holds a term,
     * a direct toggle or a single row that is neither direct nor
     * inverted). */
    static const unsigned short s_only[] = {
        0x002d, 0x004d, 0x0068, 0x006d, 0x0129, 0x012d, 0x0168, 0x0169, 0x016d, 0x018f, 0x01af,
        0x0228, 0x026d, 0x032d, 0x101d, 0x104d, 0x10a0, 0x10a9, 0x10ad, 0x118f, 0x1429, 0x1629,
        0x162b, 0x162d};
    static const unsigned short ae_only[] = {0xffff}; /* none yet */
    static const unsigned short b_only[] = {0xffff}; /* none yet */
#define LISTED(a) listed(a, sizeof(a) / sizeof(*(a)), mode)
    if (LISTED(shared)) return 1;
    return family == 'S' ? LISTED(s_only) : family == 'B' ? LISTED(b_only) : LISTED(ae_only);
#undef LISTED
}

int max7_known_mode(unsigned mode, int family) { return supported_mode(mode, family); }

/* Unallocated products can be either erased or tied low. In
 * register modes rows 2 through 4 can instead carry controls. */
static int valid_products(unsigned mode, const unsigned char *row)
{
    /* The clock select and the global clear leave the rows alone. */
    switch ((mode | 0x1000) & ~0x40u) {
    case 0x14bf:
    case 0x163d:
        return !memchr(row + 176, 0, 264);
    case 0x1439:
    case 0x163b:
        return !memchr(row + 264, 0, 176);
    case 0x108b:
        return !memchr(row + 176, 0, 88) && !memchr(row + 352, 0, 88);
    case 0x108f:
        return !memchr(row + 352, 0, 88);
    default:
        if (!(mode & 0x400)) return 1;
        return !((mode & 4) && memchr(row + 176, 1, 88)) &&
               !((mode & 8) && memchr(row + 264, 0, 88));
    }
}

static void routed(array_t *a)
{
    const max7_part_t *d = a->d;
    int s = d->order[7] == 'S', jtag = a->bits[d->bits - (s ? 17 : 33)];
    unsigned input = 4;
    matrix_t m = {0};
    unsigned outputs = 0;
    switches(a, &m);
    static const unsigned char test_pads[][4] = {
        {3, 8, 24, 19},   {7, 31, 47, 55},   {23, 35, 71, 83},  {16, 24, 74, 86},
        {8, 38, 88, 118}, {47, 67, 107, 87}, {19, 69, 109, 139}};
    unsigned family = d->cells == 32    ? 0
                      : d->cells == 64  ? 1
                      : d->cells == 128 ? 2
                      : d->cells == 160 ? 3
                      : d->cells == 192 ? 4
                      : d->pins == 208  ? 5
                                        : 6;
    unsigned slot = 0;
    unsigned tied[160], ties = 0;
    int tristate_unused = 0;
    for (unsigned i = 0; i < d->cells; i++) {
        unsigned mask = d->cells <= 64 ? 0xffff : d->cells == 128 ? 0xbdbd : 0xb5b5;
        int bonded = !!(mask & (1u << (i % 16)));
        unsigned pin = 0, pad = input;
        int drain = 0, unused = 0, reserved = 0;
        if (bonded) {
            if (slot >= a->pads) bad("MAX 7000 pad count mismatch");
            unsigned start = a->first_pad + slot * a->pad_width;
            const unsigned char *padbits = a->bits + start;
            pin = d->pads->pin[slot];
            if (s) {
                pad = field(padbits, 3);
                unsigned opts = field(padbits + 3, 3);
                if (opts < 2 || (opts > 3 && opts < 6)) bad("unsupported MAX 7000 pad mode");
                unused = field(padbits, 6) == 63;
                drain = !padbits[5];
            } else if (d->order[7] == 'B') {
                /* Bit 0 selects the slow slew rate, a clear bit 1 an
                 * open drain. The enable field is in reverse order. */
                pad = reverse3(field(padbits + 3, 3));
                unsigned opts = field(padbits, 12) & ~(7u << 3);
                unused = opts == 0xfc3 && pad == 7;
                drain = !(opts & 2);
                if (!unused && (pad == input ? opts != 0x7c6 && opts != 0xfc7 : (opts | 3) != 0xfc7))
                    bad("unsupported MAX 7000 pad mode");
            } else {
                /* Bit 0 selects the slow slew rate, a clear bit 2 an
                 * open drain. The enable field is in reverse order. */
                pad = reverse3(field(padbits + 4, 3));
                unsigned opts = field(padbits, 4);
                unused = opts == 7 && pad == 7;
                drain = !(opts & 4);
                if (!unused && (opts | 5) != 15) bad("unsupported MAX 7000 pad mode");
                if (drain && pad == input) bad("unsupported MAX 7000 pad mode");
            }
            if (jtag) {
                for (unsigned k = 0; k < 4; k++)
                    if (slot == test_pads[family][k]) reserved = 1;
                if (reserved && pin) m.reserved[pin] = 1;
                /* A reserved pad never carries the cell's output; the
                 * fitter may still place buried logic in the cell. */
                if (reserved && pad == 7) pad = input;
            }
            if (pin && !reserved && pad == input) tristate_unused = 1;
            slot++;
        }
        const unsigned char *row = a->bits + i * 440;
        const unsigned char *cfg = a->bits + d->cells * 440 + a->cell_width * i;
        unsigned mode = field(cfg, 13);
        /* Bit 11 turns the cell's turbo bit off: the cell runs at low
         * power and the same logic. An idle cell has it set. */
        if (!(mode == 0x182f && !memchr(row, 0, 440))) mode &= ~0x800u;
        m.mode[i] = mode;
        /* On AE and B a clear bit 13 makes the register power up high.
         * The last bit on B stays erased on a register; MAX+PLUS II
         * leaves it erased on a combinational cell too, Quartus II
         * clears it there. */
        if (a->cell_width > 13) {
            int comb = (mode & 0x400) != 0;
            m.high[i] = !cfg[13];
            if ((!comb && memchr(cfg + 14, 0, a->cell_width - 14)) || (m.high[i] && comb))
                bad("unsupported MAX 7000 storage option");
        }
        /* An idle cell may still supply its shared expander. */
        if (mode == 0x102f) {
            if (memchr(row + 88, 0, 352)) bad("unsupported MAX 7000 product allocation");
            if (pad != input && !(pad == 7 && (unused || reserved)))
                bad("unsupported MAX 7000 output enable");
            if (!memchr(row, 0, 88)) continue;
            pad = input;
        }
        if (mode == 0x182f && !memchr(row, 0, 440)) {
            if (unused && !reserved) {
                if (pin) tied[ties++] = pin;
                continue;
            }
            if (pin && pad != input) bad("unsupported MAX 7000 output enable");
            continue;
        }
        char name[24];
        unsigned base = mode & ~0x200u;
        if (base == 0x43c) {
            if (memchr(row + 176, 1, 264)) bad("unsupported MAX 7000 product allocation");
        } else if (supported_mode(mode, d->order[7])) {
            if (!valid_products(mode, row)) bad("unsupported MAX 7000 product allocation");
            if (mode & 1) {
                snprintf(name, sizeof(name), "EXP%u", i + 1);
                m.expander[i] = 1 + eq_signal(a->e, name, "", 0, SIM_EQ_NODE, 0, 0);
            }
        } else
            bad("unsupported MAX 7000 cell mode");
        if (mode != 0x102f) {
            snprintf(name, sizeof(name), "LC%u", i + 1);
            m.node[i] = 1 + eq_signal(a->e, name, "", 0, SIM_EQ_NODE, 0, 0);
        }
        if (pad == input) continue;
        if (unused && (!pin || ((mode & 0x180) == 0x80))) continue;
        if (pad != 7) {
            unsigned index = pad >= 5 ? pad - 5 : pad + 2;
            if (!m.oe[index]) bad("invalid MAX 7000 output enable");
            m.enable[i] = 1 + index;
            pad = 7;
        }
        if (pad != 7 || !pin || reserved || !m.node[i]) bad("unsupported MAX 7000 output enable");
        m.driven[pin] = 1;
        m.out[i] = 1 + port_signal(a->e, pin, SIM_EQ_OUTPUT);
        if (drain) a->e->signals[m.out[i] - 1].drain = 1;
        outputs++;
    }
    if (tristate_unused)
        for (unsigned j = 0; j < ties; j++) {
            unsigned pin = tied[j];
            m.driven[pin] = 1;
            eq_equation(a->e, port_signal(a->e, pin, SIM_EQ_OUTPUT), "");
        }
    if (slot != a->pads) bad("MAX 7000 pad count mismatch");
    if (!outputs) bad("no supported MAX 7000 output");
    for (unsigned i = 0; i < d->cells; i++) logic(a, &m, i);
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
    for (unsigned j = 1; j <= a.tail; j++) {
        /* JTAG, the second global clock (GCLK2 or inverted GCLK1) and
         * the user code in the last bits: 16 on S, 32 on AE and B (bit
         * 31 of the code last). */
        if (s ? (j == 26 || j == 17 || j <= 16) : (j == 35 || j == 33 || j <= 32)) continue;
        unsigned expected = j != (s ? 27u : 36u);
        if (bits[count - j] != expected) bad("unsupported MAX 7000 global or JTAG setting");
    }
    e->npins = d->pins;
    snprintf(e->device, sizeof(e->device), "%s", d->name);
    routed(&a);
    return 1;
}
