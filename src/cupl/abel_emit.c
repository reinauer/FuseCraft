/* SPDX-License-Identifier: BSD-2-Clause
 * ABEL-HDL front end: write the parsed module as CUPL source.
 *
 * Every output is declared so that its CUPL variable is the value of its
 * register (or of its sum term, for a combinational output): when the
 * device puts an inverter between the macrocell and the pin, the CUPL
 * pin is declared active-low. ABEL-HDL's active-low declarations,
 * pin-to-pin equations and feedback are resolved here, against that
 * polarity:
 *
 *   P   inverter between register and pin (fixed by the device, or
 *       chosen with 'invert'/'buffer')
 *   al  the signal is declared active-low (!name)
 *
 *   x  = e     sum term  = e ^ al ^ P
 *   x := e     next Q    = e ^ al ^ P
 *   x.D = e    next Q    = e
 *   x.Q        Q ^ al
 *   x.FB       Q ^ P ^ al       (the signal as seen at its pin)
 *   x.PIN      pin ^ al
 */
#include "platform.h"
#include "abel.h"
#include "devlib.h"
#include "le.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* CUPL leaves: a signal's variable, its pin feedback */
enum { CX_VAR = AX_COUNT + 1, CX_IO, CX_DQ };

/* CUPL extensions of an output */
enum {
    CE_EQ,      /* the variable itself: combinational */
    CE_D, CE_T, CE_J, CE_K, CE_S, CE_R, CE_CK, CE_OE, CE_AR, CE_AP, CE_SR, CE_SP,
    CE_CE, CE_L, CE_LE,
    CE_COUNT
};

static const char *const k_cupl_ext[CE_COUNT] = {
    "", ".d", ".t", ".j", ".k", ".s", ".r", ".ck", ".oe", ".ar", ".ap", ".sr", ".sp",
    ".ce", ".l", ".le",
};

enum { FAM_G16V8, FAM_G20V8, FAM_G22V10, FAM_F150X, FAM_PAL, FAM_CPLD, FAM_LIB };

/* functions of a macrocell in the device library (node functions) */
enum {
    LF_NONE = 0, LF_D = 1, LF_OE = 2, LF_SP = 3, LF_AP = 5, LF_SR = 6, LF_AR = 7, LF_S = 8,
    LF_R = 9, LF_J = 10, LF_K = 11, LF_CK = 15, LF_T = 27, LF_L = 28, LF_LE = 29, LF_CE = 31,
    LF_IO = 37
};

/* pin functions of the inputs that a register or latch can store */
enum { LF_DQ = 23, LF_LQ = 24 };

/* bits of lib_device.inreg */
enum { IR_DQ = 1, IR_LQ = 2 };

/* polarities of the sum term or register of a macrocell */
enum { LP_NEG = 1, LP_POS = 2 };

/* pin types of the device library (pin functions) */
enum { LT_CLOCK = 5, LT_ENABLE = 9, LT_CLOCK_INPUT = 12 };

/* a device described by the library alone: what each pin and node offers */
typedef struct {
    int pins, nodes;
    uint64_t *fn;               /* per pin or node: LF_* bits */
    unsigned char *pol_com;     /* per pin or node: LP_* bits of the sum term */
    unsigned char *pol_reg;     /* per pin or node: LP_* bits of the register */
    unsigned char *inreg;       /* per pin: IR_* bits, the input register and latch */
    unsigned char *enable;      /* per pin: an output enable pin */
    unsigned char *array_in;    /* per pin: the pin is an input of the AND array */
    int prom;                   /* a PROM: the enable pin enables when high in CUPL */
} lib_device;

typedef struct {
    int family;
    int fitter;                 /* pins may be left to the fitter, nodes exist */
    unsigned exts;              /* CE_* bits the macrocell offers */
    int has_io;                 /* registered outputs have pin feedback (.io) */
    int clock_pin;              /* dedicated clock pin of a PAL-type device */
    int clock_pin2;             /* the clock pin of pins clock2_from..clock2_to */
    int clock2_from, clock2_to;
    int quadrants;              /* EP1800: a clock pin per quadrant of 12 macrocells */
    int oe_pin;                 /* dedicated output enable of registered outputs */
    int inclk_pin;              /* the clock of the input registers and latches, 0 none */
    int ar_node, sp_node;       /* nodes of the global reset and preset terms */
    int pal_p;                  /* FAM_PAL: the fixed inverter of the outputs, -1 none */
    int nodes;                  /* buried registers exist at nodes */
    int (*node)(int abel);      /* the CUPL node of an ABEL-HDL node, 0 none */
    lib_device lib;             /* FAM_LIB */
} dev_traits;

enum { ROLE_UNUSED, ROLE_INPUT, ROLE_COM, ROLE_REG, ROLE_LATCH, ROLE_INTERMEDIATE };

typedef struct {
    int role;
    int p;                      /* inverter between macrocell and pin */
    int ff;                     /* CE_D, CE_T, CE_J (JK), CE_S (SR) */
    int nonconst_oe;
    int stored;                 /* an input pin read through its input register or latch:
                                 * LF_DQ or LF_LQ, 0 none */
    int via;                    /* the node that names that register, + 1; 0 none */
    int alias;                  /* a node naming the input register of a pin: the pin + 1 */
    int xi;                     /* fitted devices: the CUPL register is the complement of the
                                 * ABEL-HDL Q ('invert') */
    int val[ATG_COUNT];         /* combined ABEL equation per target, -1 none */
    const char *file;           /* first equation, for messages */
    int line;
    int busy;                   /* inlining in progress */
} sig_info;

typedef struct {
    abel_design *d;
    abel_net *net;
    abel_diag *diag;
    dev_traits dev;
    sig_info *info;
    int *memo;                  /* ABEL node -> CUPL node */
    int memo_cap;
    /* output */
    FILE *out;
    int col;
    int *refs;                  /* CUPL node -> number of uses */
    int *tmp;                   /* CUPL node -> intermediate number, 0 none */
    int ntmp;
    int count_cap;
    char tmp_prefix[16];
    int global_ar, global_sp;   /* CUPL nodes of the global terms, 0 none */
    char property[64];          /* the speed grade of the part number, "" none */
} emitter;

/* ------------------------------------------------------------- devices */

static const struct {
    const char *abel;
    const char *cupl;
} k_device_names[] = {
    {"P16V8", "g16v8"}, {"P16V8R", "g16v8"}, {"P16V8C", "g16v8"}, {"P16V8S", "g16v8"},
    {"P16V8AS", "g16v8"}, {"P16V8MA", "g16v8"}, {"P16V8MS", "g16v8"}, {"GAL16V8", "g16v8"},
    {"GAL16V8A", "g16v8"}, {"GAL16V8B", "g16v8"}, {"GAL16V8D", "g16v8"}, {"GAL16V8Z", "g16v8"},
    {"ATF16V8", "g16v8"}, {"ATF16V8B", "g16v8"}, {"ATF16V8BQL", "g16v8"}, {"ATF16V8C", "g16v8"},
    {"P20V8", "g20v8"}, {"P20V8R", "g20v8"}, {"P20V8C", "g20v8"}, {"P20V8S", "g20v8"},
    {"P20V8AS", "g20v8"}, {"P20V8MA", "g20v8"}, {"P20V8MS", "g20v8"}, {"GAL20V8", "g20v8"},
    {"GAL20V8A", "g20v8"}, {"GAL20V8B", "g20v8"}, {"ATF20V8", "g20v8"}, {"ATF20V8B", "g20v8"},
    {"P20V8LCC", "g20v8lcc"}, {"P20V8C_LCC", "g20v8lcc"},
    {"P22V10", "g22v10"}, {"P22V10G", "g22v10"}, {"GAL22V10", "g22v10"},
    {"GAL22V10B", "g22v10"}, {"GAL22V10D", "g22v10"}, {"ATF22V10", "g22v10"},
    {"ATF22V10B", "g22v10"}, {"ATF22V10C", "g22v10"}, {"ATF22V10CQZ", "g22v10"},
    {"P22V10GC", "g22v10lcc"}, {"P22V10LCC", "g22v10lcc"}, {"P22V10C", "g22v10lcc"},
};

/* ATV750: the buried register of pin p (14..23) is node p + 12 in
 * ABEL-HDL and p + 11 in CUPL */
static int node_v750(int n)
{
    return n >= 26 && n <= 35 ? n - 1 : 0;
}

/* ATV2500: the registers of pins 4..36 are nodes 217..240 (Q1) and 41..64
 * (Q2) in ABEL-HDL, 65..88 and 41..64 in CUPL */
static int node_v2500(int n)
{
    if (n >= 217 && n <= 240) return n - 152;
    return n >= 41 && n <= 64 ? n : 0;
}

/* GAL6001: ABEL-HDL numbers the eight buried macrocells 26..33, CUPL
 * 25..32; they are alike.  The input macrocells (nodes 70..89) are the
 * input registers and latches of their pins: see node_input_registers. */
static int node_g6001(int n)
{
    return n >= 26 && n <= 33 ? n - 1 : 0;
}

static int node_same(int n)
{
    return n;
}

/* a device image of the library and its tables */
typedef struct {
    uint8_t *image;
    const uint8_t *section[DL_SECTIONS];
    unsigned count[DL_SECTIONS], stride[DL_SECTIONS];
} lib_image;

static int read_lib_image(const char *library, const char *name, lib_image *li)
{
    uint8_t header[DL_HEADER_SIZE], entry[DL_ENTRY_SIZE];
    memset(li, 0, sizeof(*li));
    FILE *fp = fopen(library, "rb");
    if (!fp) return 0;
    int ok = dl_read_header(fp, header) == DL_OK &&
             dl_find_device(fp, name, DL_IGNORE_CASE, entry);
    uint32_t size = ok ? dl_image_size(entry) : 0;
    if (ok && (size < DL_SECTIONS * DL_SECTION_HEADER_SIZE || size >= DL_MAX_IMAGE_SIZE)) ok = 0;
    if (ok) li->image = malloc(size);
    ok = li->image && dl_seek_image(fp, entry) &&
         dl_read_device_image(fp, entry, li->image, size) == size;
    fclose(fp);
    for (unsigned i = 3; ok && i < DL_SECTIONS; i++) {
        const uint8_t *h = li->image + i * DL_SECTION_HEADER_SIZE;
        uint32_t offset = rd32(h + 8);
        li->count[i] = rd16(h + 4);
        li->stride[i] = rd16(h + 6);
        if (offset > size || (li->count[i] && (!li->stride[i] ||
                              (uint64_t)li->count[i] * li->stride[i] > size - offset)))
            ok = 0;
        else
            li->section[i] = li->image + offset;
    }
    /* attributes, extensions, pin functions, node functions */
    if (ok && (li->count[3] != 1 || li->stride[3] < 80 || (li->count[4] && li->stride[4] < 21) ||
               (li->count[6] && li->stride[6] < 6) || (li->count[7] && li->stride[7] < 6)))
        ok = 0;
    if (!ok) {
        free(li->image);
        memset(li, 0, sizeof(*li));
    }
    return ok;
}

/* the library family: 0 PAL, 1 PAL with product terms shared between
 * outputs (P20RS8, P32R16 ...), 3 IFL, 4 PROM, 9 fitted by a fitter */
static int lib_family(const lib_image *li)
{
    return li->section[3][17];
}

/* the macrocells of a PAL or IFL device: a sum term, maybe with a
 * register, and the controls the library gives each of them */
static int load_lib_device(const lib_image *li, lib_device *ld)
{
    ld->pins = li->section[3][8];
    ld->nodes = (int)rd16(li->section[3] + 12);
    int limit = ld->pins + ld->nodes + 1;
    ld->fn = calloc((size_t)limit, sizeof(uint64_t));
    ld->pol_com = calloc((size_t)limit, 1);
    ld->pol_reg = calloc((size_t)limit, 1);
    ld->inreg = calloc((size_t)limit, 1);
    ld->enable = calloc((size_t)limit, 1);
    ld->array_in = calloc((size_t)limit, 1);
    if (!ld->fn || !ld->pol_com || !ld->pol_reg || !ld->inreg || !ld->enable || !ld->array_in)
        return 0;
    for (unsigned i = 0; i < li->count[7]; i++) {
        const uint8_t *r = li->section[7] + (size_t)i * li->stride[7];
        unsigned pin = rd16(r + 2), fn = r[4], pol = r[5];
        if (pin < 1 || (int)pin >= limit || fn >= 64) continue;
        if (fn == 21) fn = LF_D;        /* the register of an asynchronous PAL */
        ld->fn[pin] |= UINT64_C(1) << fn;
        unsigned char bits = pol == 1 || pol == 5 ? LP_NEG : pol == 2 ? LP_POS
                           : pol == 3 ? LP_NEG | LP_POS : pol == 6 ? LP_NEG
                           : pol == 7 ? LP_POS : 0;
        if (fn == LF_NONE) ld->pol_com[pin] |= bits;
        else if (fn == LF_D || fn == LF_T || fn == LF_J || fn == LF_S || fn == LF_L)
            ld->pol_reg[pin] |= bits;
    }
    /* pin feedback of registered outputs */
    for (unsigned i = 0; i < li->count[6]; i++) {
        const uint8_t *r = li->section[6] + (size_t)i * li->stride[6];
        unsigned pin = rd16(r + 2);
        if (r[4] == LF_IO && pin >= 1 && (int)pin < limit) ld->fn[pin] |= UINT64_C(1) << LF_IO;
        if ((r[4] == LF_DQ || r[4] == LF_LQ) && pin >= 1 && (int)pin < limit)
            ld->inreg[pin] |= r[4] == LF_DQ ? IR_DQ : IR_LQ;
        if (r[5] == LT_ENABLE && pin >= 1 && (int)pin < limit) ld->enable[pin] = 1;
        /* the true and complement columns of a pin that feeds the array
         * differ; a dedicated clock pin (EP600) has neither */
        if (li->stride[6] >= 9 && r[7] != r[8] && pin >= 1 && (int)pin < limit)
            ld->array_in[pin] = 1;
    }
    return 1;
}

/* the dedicated pin of a type (clock, enable): the first one, 0 none */
static int lib_pin_of_type(const lib_image *li, int type)
{
    for (unsigned i = 0; i < li->count[6]; i++) {
        const uint8_t *r = li->section[6] + (size_t)i * li->stride[6];
        if (r[5] == type || (type == LT_CLOCK && r[5] == LT_CLOCK_INPUT)) return (int)rd16(r + 2);
    }
    return 0;
}

/* The clock pins of a PAL or IFL device: *out clocks the registers of
 * the macrocells, *in the input registers and latches.  A clock pin
 * outside the array is the macrocells' (GAL6001 pin 13); where there are
 * two, the other one, or a clock pin that feeds the array, is the inputs'
 * (P19R8R pin 14, GAL6001 pin 1).  0 where the library does not tell. */
static void lib_clock_pins(const lib_image *li, const lib_device *ld, int *out, int *in)
{
    int clocks[4], nclocks = 0, input = 0;
    for (unsigned i = 0; i < li->count[6]; i++) {
        const uint8_t *r = li->section[6] + (size_t)i * li->stride[6];
        int pin = (int)rd16(r + 2);
        if (pin < 1 || pin > ld->pins) continue;
        if (r[5] == LT_CLOCK_INPUT && !input) input = pin;
        if (r[5] != LT_CLOCK) continue;
        int seen = 0;
        for (int k = 0; k < nclocks; k++) seen |= clocks[k] == pin;
        if (!seen && nclocks < 4) clocks[nclocks++] = pin;
    }
    *out = lib_pin_of_type(li, LT_CLOCK);
    if (nclocks == 1 && input && !ld->array_in[clocks[0]]) *out = clocks[0];
    *in = input ? input : nclocks == 1 ? clocks[0]
        : nclocks == 2 ? (clocks[0] == *out ? clocks[1] : clocks[0]) : 0;
}

/* the CUPL extensions (CE_*) of a device fitted by a fitter */
static unsigned lib_extensions(const lib_image *li)
{
    static const struct { unsigned char lf, ce; } map[] = {
        {LF_D, CE_D}, {LF_T, CE_T}, {LF_J, CE_J}, {LF_K, CE_K}, {LF_S, CE_S}, {LF_R, CE_R},
        {LF_CK, CE_CK}, {LF_OE, CE_OE}, {LF_AR, CE_AR}, {LF_AP, CE_AP}, {LF_SR, CE_SR},
        {LF_SP, CE_SP}, {LF_CE, CE_CE}, {LF_L, CE_L}, {LF_LE, CE_LE},
    };
    unsigned exts = 0;
    for (unsigned i = 0; i < li->count[4]; i++) {
        unsigned fn = li->section[4][(size_t)i * li->stride[4] + 20];
        for (size_t k = 0; k < sizeof(map) / sizeof(map[0]); k++)
            if (map[k].lf == fn) exts |= 1u << map[k].ce;
    }
    return exts;
}

static int device_traits(const char *dev, dev_traits *t)
{
    memset(t, 0, sizeof(*t));
    t->pal_p = -1;
    int lcc = strstr(dev, "lcc") != NULL;
    if (!strncmp(dev, "g16v8", 5) && !strstr(dev, "z8")) {
        t->family = FAM_G16V8;
        t->exts = 1u << CE_D | 1u << CE_OE;
        t->clock_pin = 1;
        t->oe_pin = 11;
        return 1;
    }
    if (!strncmp(dev, "g20v8", 5)) {
        t->family = FAM_G20V8;
        t->exts = 1u << CE_D | 1u << CE_OE;
        t->clock_pin = lcc ? 2 : 1;
        t->oe_pin = lcc ? 16 : 13;
        return 1;
    }
    if (!strcmp(dev, "g22v10") || !strcmp(dev, "g22v10lcc") || !strcmp(dev, "p22v10") ||
        !strcmp(dev, "p22v10lcc") || !strcmp(dev, "g22v10cp") || !strcmp(dev, "g22v10cplcc")) {
        t->family = FAM_G22V10;
        t->exts = 1u << CE_D | 1u << CE_OE | 1u << CE_AR | 1u << CE_SP;
        t->clock_pin = lcc ? 2 : 1;
        /* the nodes of the global reset and preset terms */
        t->ar_node = lcc ? 29 : 25;
        t->sp_node = lcc ? 30 : 26;
        return 1;
    }
    /* XC9500, XC9500XL and ispMACH 4000, fitted by their own fitters */
    if (!strncmp(dev, "xc95", 4) || !strncmp(dev, "lc4", 3)) {
        t->family = FAM_CPLD;
        t->fitter = 1;
        t->nodes = 1;
        t->node = node_same;
        t->has_io = 1;
        t->exts = 1u << CE_D | 1u << CE_T | 1u << CE_CK | 1u << CE_OE | 1u << CE_AR |
                  1u << CE_AP | 1u << CE_CE | 1u << CE_L | 1u << CE_LE;
        return 1;
    }
    /* PALs of fixed polarity: p16l8, p16h8, p16r4, p20l10, p20r8 ... (DIP) */
    int size = 0, count = 0;
    char kind = 0, end = 0;
    if (sscanf(dev, "p%d%c%d%c", &size, &kind, &count, &end) == 3 &&
        (size == 10 || size == 12 || size == 14 || size == 16 || size == 18 || size == 20) &&
        (kind == 'l' || kind == 'h' || kind == 'r' || kind == 'p')) {
        t->family = FAM_PAL;
        t->exts = 1u << CE_OE;
        t->pal_p = kind == 'h' ? 0 : kind == 'p' ? -1 : 1;
        if (kind == 'r') {
            t->exts |= 1u << CE_D;
            t->clock_pin = 1;
            t->oe_pin = size == 20 ? 13 : 11;
        }
        return 1;
    }
    if (!strncmp(dev, "f1502", 5) || !strncmp(dev, "f1504", 5) || !strncmp(dev, "f1508", 5)) {
        t->family = FAM_F150X;
        t->fitter = 1;
        t->nodes = 1;
        t->node = node_same;
        t->has_io = 1;
        t->exts = 1u << CE_D | 1u << CE_T | 1u << CE_CK | 1u << CE_OE | 1u << CE_AR |
                  1u << CE_AP | 1u << CE_CE | 1u << CE_L | 1u << CE_LE;
        return 1;
    }
    return 0;
}

/* is the device in the library? */
static int library_has(const char *library, const char *dev)
{
    FILE *fp = fopen(library, "rb");
    uint8_t header[DL_HEADER_SIZE], entry[DL_ENTRY_SIZE];
    if (!fp) return -1;
    int found = dl_read_header(fp, header) == DL_OK &&
                dl_find_device(fp, dev, DL_IGNORE_CASE, entry);
    fclose(fp);
    return found;
}

/* An ordering code such as XC9572-7-PC84 or LC4256V-75T100I as the CUPL
 * device (xc9572pc84, lc4256v-tq100); 0 when it is none of them.  The CUPL
 * device has no speed grade, so the grade of the code goes into property,
 * as the PROPERTY statement a CUPL design gives the fitter for it ("" when
 * the code has none). */
static int part_number(const char *part, char *out, size_t size, char *property,
                       size_t property_size)
{
    property[0] = '\0';
    char p[64];
    size_t n = 0;
    for (const char *c = part; *c && n + 1 < sizeof(p); c++)
        if (!isspace((unsigned char)*c)) p[n++] = (char)toupper((unsigned char)*c);
    p[n] = '\0';
    int digits = 0, speed = 0, pins = 0;
    char fam[8] = "", pkg[8] = "";
    if (!strncmp(p, "XC95", 4)) {
        const char *c = p + 4;
        if (sscanf(c, "%d", &digits) != 1) return 0;
        while (isdigit((unsigned char)*c)) c++;
        int xl = !strncmp(c, "XL", 2) || !strncmp(c, "XV", 2);
        if (xl) c += 2;
        if (*c == '-' && isdigit((unsigned char)c[1])) {
            c++;
            speed = atoi(c);
            while (isdigit((unsigned char)*c)) c++;
        }
        if (*c == '-') c++;
        if (sscanf(c, "%7[A-Z]%d", pkg, &pins) != 2) return 0;
        for (char *k = pkg; *k; k++) *k = (char)tolower((unsigned char)*k);
        /* xc95fit: tPD = 7 for -7 */
        if (speed > 0) snprintf(property, property_size, "Property xilinx { tPD = %d };", speed);
        return snprintf(out, size, "xc95%d%s%s%d", digits, xl ? "xl" : "", pkg, pins) < (int)size;
    }
    if (!strncmp(p, "LC4", 3)) {
        char num[8];
        if (sscanf(p + 3, "%7[0-9]%7[A-Z]-%d%7[A-Z]%d", num, fam, &speed, pkg, &pins) != 5)
            return 0;
        if (strcmp(pkg, "T") && strcmp(pkg, "TN")) return 0;
        for (char *k = fam; *k; k++) *k = (char)tolower((unsigned char)*k);
        /* machfitr: tPD = 7.5 for -75, 2.5 for -25, 5 for -5, 10 for -10 */
        if (speed >= 10 && speed <= 99 && speed != 10)
            snprintf(property, property_size, "Property lattice { tPD = %d.%d };", speed / 10,
                     speed % 10);
        else if (speed > 0)
            snprintf(property, property_size, "Property lattice { tPD = %d };", speed);
        return snprintf(out, size, "lc4%s%s-tq%d", num, fam, pins) < (int)size;
    }
    return 0;
}

/* An ABEL-HDL device name that names a library device differently:
 * P750 and P2500 (ATV750, ATV2500), E0320 (EP320), F82S153 (F153),
 * MACH215A (MACH215), P19L8L (p19l8t) and F6001 (GAL6001). 0 when it is
 * none of them. */
static int device_alias(const char *abel, char *out, size_t size)
{
    char p[64];
    size_t n = 0;
    for (const char *c = abel; *c && n + 1 < sizeof(p); c++)
        if (!isspace((unsigned char)*c)) p[n++] = (char)tolower((unsigned char)*c);
    p[n] = '\0';
    if (!strncmp(p, "p750", 4) || !strncmp(p, "p2500", 5))
        return snprintf(out, size, "v%s", p + 1) < (int)size;
    if (p[0] == 'e' && isdigit((unsigned char)p[1])) {
        const char *c = p + 1;
        while (*c == '0') c++;
        return snprintf(out, size, "ep%s", c) < (int)size;
    }
    if (!strncmp(p, "f82s", 4)) return snprintf(out, size, "f%s", p + 4) < (int)size;
    if (!strncmp(p, "mach", 4) && n > 4 && p[n - 1] == 'a') {
        p[n - 1] = '\0';
        return snprintf(out, size, "%s", p) < (int)size;
    }
    /* the PALs with input latches: ABEL-HDL P19L8L, CUPL p19l8t */
    if (!strncmp(p, "p19", 3) && n == 6 && (p[3] == 'l' || p[3] == 'r') &&
        isdigit((unsigned char)p[4]) && p[5] == 'l') {
        p[5] = 't';
        return snprintf(out, size, "%s", p) < (int)size;
    }
    /* the Lattice GAL6001 */
    if (!strcmp(p, "f6001")) return snprintf(out, size, "g6001") < (int)size;
    return 0;
}

/* The traits of a CUPL device that ABEL-HDL input compiles for: one, or
 * zero for the devices it does not support. */
static int supported_traits(const char *library, const char *out, dev_traits *t)
{
    if (device_traits(out, t)) return 1;
    lib_image li;
    int ok = 0;
    if (read_lib_image(library, out, &li)) {
        int family = lib_family(&li);
        if (family == 9 && !strncmp(out, "mach", 4)) {
            /* MACH 1xx-4xx, fitted by machfitr */
            t->family = FAM_CPLD;
            t->fitter = 1;
            t->has_io = 1;
            /* CUPL takes the clock of a register as .ck, which machfitr
             * reads as the register's clock term and routes from the
             * clock pin it names, numbered or not */
            t->exts = lib_extensions(&li) | 1u << CE_CK;
            t->clock_pin = lib_pin_of_type(&li, LT_CLOCK);
            t->nodes = 1;
            t->node = node_same;
            ok = 1;
        } else if ((family == 0 || family == 1 || family == 3 || family == 4) &&
                   load_lib_device(&li, &t->lib)) {
            t->family = FAM_LIB;
            t->pal_p = -1;
            lib_clock_pins(&li, &t->lib, &t->clock_pin, &t->inclk_pin);
            t->oe_pin = lib_pin_of_type(&li, LT_ENABLE);
            /* EP600: pin 1 clocks the macrocells of pins 3..10, pin 13
             * those of pins 15..22; P32R16: pin 36 clocks the registers of
             * pins 1..4 and 37..40, pin 16 those of pins 17..24 */
            if (!strcmp(out, "ep600")) {
                t->clock_pin2 = 13;
                t->clock2_from = 13;
                t->clock2_to = 24;
            } else if (!strcmp(out, "p32r16")) {
                t->clock_pin = 36;
                t->clock_pin2 = 16;
                t->clock2_from = 17;
                t->clock2_to = 24;
            }
            if (!strcmp(out, "ep1800")) t->quadrants = 1;
            t->lib.prom = family == 4;
            if (!strncmp(out, "v750", 4)) t->node = node_v750;
            else if (!strncmp(out, "v2500", 5)) t->node = node_v2500;
            else if (!strcmp(out, "g6001")) t->node = node_g6001;
            t->nodes = t->node != NULL;
            ok = 1;
        }
        free(li.image);
    }
    return ok;
}

static int choose_device(emitter *e, const char *library, const char *cmdline, char *out,
                         size_t size)
{
    abel_design *d = e->d;
    if (cmdline && cmdline[0]) {
        snprintf(out, size, "%s", cmdline);
    } else if (d->device) {
        out[0] = '\0';
        /* a CUPL device name in lower case is that device ('p22v10'), while
         * 'P22V10' is the ABEL-HDL name of the GAL22V10 */
        int lower = 1;
        for (const char *c = d->device; *c; c++)
            if (isupper((unsigned char)*c)) lower = 0;
        if (lower && library_has(library, d->device) == 1)
            snprintf(out, size, "%s", d->device);
        for (size_t i = 0; !out[0] && i < sizeof(k_device_names) / sizeof(k_device_names[0]); i++)
            if (!strcasecmp(d->device, k_device_names[i].abel))
                snprintf(out, size, "%s", k_device_names[i].cupl);
        if (!out[0]) {
            snprintf(out, size, "%s", d->device);
            for (char *c = out; *c; c++) *c = (char)tolower((unsigned char)*c);
            char part[64], property[sizeof(e->property)];
            if (library_has(library, out) != 1 &&
                part_number(d->device, part, sizeof(part), property, sizeof(property)) &&
                library_has(library, part) == 1) {
                snprintf(out, size, "%s", part);
                snprintf(e->property, sizeof(e->property), "%s", property);
            }
            if (library_has(library, out) != 1 && device_alias(d->device, part, sizeof(part)) &&
                library_has(library, part) == 1)
                snprintf(out, size, "%s", part);
            if (library_has(library, out) != 1) {
                abel_error(e->diag, d->device_file, d->device_line,
                           "unknown device '%s': the device library has no such device; select "
                           "one on the command line", d->device);
                return 0;
            }
        }
    } else {
        abel_error(e->diag, abel_lex_main_file(d->lexer), 0,
                   "no device: add a device statement or select one on the command line");
        return 0;
    }
    if (supported_traits(library, out, &e->dev)) return 1;
    abel_error(e->diag, d->device_file ? d->device_file : abel_lex_main_file(d->lexer),
               d->device_line,
               "ABEL-HDL input supports the PAL, GAL, EPLD and IFL devices of the library and "
               "the ATF1502/1504/1508, XC9500, MACH and ispMACH 4000 families; %s is not "
               "one of them",
               out);
    return 0;
}

/* Does ABEL-HDL input compile for the CUPL device?  The compiler's ABEL-HDL
 * output (-za) asks before it writes a module. */
int abel_device_supported(const char *library, const char *device, int *pin_level_registers)
{
    dev_traits t;
    memset(&t, 0, sizeof(t));
    int ok = supported_traits(library, device, &t);
    if (pin_level_registers) *pin_level_registers = t.family == FAM_F150X || t.family == FAM_CPLD;
    free(t.lib.fn);
    free(t.lib.pol_com);
    free(t.lib.pol_reg);
    free(t.lib.inreg);
    free(t.lib.enable);
    free(t.lib.array_in);
    return ok;
}

/* The ABEL-HDL number of CUPL node n of the device, 0 if it has none. */
int abel_node_number(const char *device, int n)
{
    if (!strncmp(device, "v750", 4)) return n >= 25 && n <= 34 ? n + 1 : 0;
    if (!strncmp(device, "v2500", 5)) {
        if (n >= 65 && n <= 88) return n + 152;
        return n >= 41 && n <= 64 ? n : 0;
    }
    if (!strcmp(device, "g6001")) return n >= 25 && n <= 32 ? n + 1 : 0;
    return n;
}

/* ------------------------------------------------------------- names */

/* the keywords of CUPL and of the simulator's input (ORDER, VECTORS ...),
 * which a signal name must not be */
static const char *const k_cupl_keywords[] = {
    "APPEND", "ASSEMBLY", "ASSY", "COMPANY", "CONDITION", "DATE", "DECLARE", "DEFAULT",
    "DEMORGAN", "DESIGNER", "DEVICE", "EXIT", "EXTERN", "FIELD", "FLD", "FORMAT", "FUNCTION",
    "GLOBAL", "GROUP", "GRP", "IF", "INIT_TO", "LOC", "LOCATION", "MIN", "MSG", "NAME",
    "NEXT", "NODE", "OUT", "PARTNO", "PIN", "PINNODE", "PRESENT", "PROPERTY",
    "REGISTER_SELECT", "REV", "REVISION", "SEQUENCE", "SEQUENCED", "SEQUENCEJK",
    "SEQUENCERS", "SEQUENCET", "TABLE", "TROFF", "TRON",
    /* the simulator's */
    "BASE", "BINARY", "CALL", "COMP", "DECIMAL", "DO", "ELSE", "ENDF", "ENDIF", "ENDW", "FOR",
    "HEX", "MACRO", "MEND", "OCTAL", "ORDER", "PRELOAD", "REPEAT", "SET", "SIMOFF", "SIMON",
    "STUCKH", "STUCKL", "TRACE", "UNTIL", "VAR", "VECTORS", "WHILE",
};

static int cupl_keyword(const char *name)
{
    for (size_t i = 0; i < sizeof(k_cupl_keywords) / sizeof(k_cupl_keywords[0]); i++)
        if (!strcasecmp(name, k_cupl_keywords[i])) return 1;
    return 0;
}

static int name_taken(const abel_design *d, int upto, const char *name)
{
    for (int i = 0; i < upto; i++)
        if (d->sigs[i].cname && !strcmp(d->sigs[i].cname, name)) return 1;
    return 0;
}

static void make_names(emitter *e)
{
    abel_design *d = e->d;
    for (int i = 0; i < d->nsigs; i++) {
        char buf[ABEL_NAME_MAX + 16];
        size_t n = 0;
        for (const char *s = d->sigs[i].name; *s && n + 1 < ABEL_NAME_MAX; s++)
            buf[n++] = *s == '~' || *s == '/' ? '_' : *s;
        buf[n] = '\0';
        if (cupl_keyword(buf)) {
            buf[n++] = '_';
            buf[n] = '\0';
        }
        char base[ABEL_NAME_MAX + 16];
        snprintf(base, sizeof(base), "%s", buf);
        for (int k = 2;; k++) {
            /* free unless an earlier signal has it, or another signal is
             * called that in the source */
            int other = abel_find_signal(d, buf);
            if (!name_taken(d, i, buf) && (other < 0 || other == i)) break;
            snprintf(buf, sizeof(buf), "%s_%d", base, k);
        }
        d->sigs[i].cname = abel_arena_strdup(d->ctx.arena, buf);
    }
    /* intermediate variables: a prefix no signal starts with */
    for (int k = 0;; k++) {
        snprintf(e->tmp_prefix, sizeof(e->tmp_prefix), k ? "_t%d_" : "_t", k);
        size_t len = strlen(e->tmp_prefix);
        int clash = 0;
        for (int i = 0; i < d->nsigs && !clash; i++)
            if (!strncmp(d->sigs[i].cname, e->tmp_prefix, len)) clash = 1;
        if (!clash) break;
    }
}

/* ------------------------------------------------------- classification */

static int is_register_target(int t)
{
    switch (t) {
    case ATG_PIN_REG: case AX_D: case AX_T: case AX_J: case AX_K: case AX_S: case AX_R:
    case AX_CLK: case AX_AR: case AX_AP: case AX_SR: case AX_SP: case AX_ACLR: case AX_ASET:
    case AX_CLR: case AX_SET: case AX_CE: case AX_PR: case AX_RE:
        return 1;
    default:
        return 0;
    }
}

/* combine the equations of each signal and target */
static int combine(emitter *e)
{
    abel_design *d = e->d;
    abel_net *n = e->net;
    int *pos = malloc(sizeof(int) * (size_t)d->nsigs * ATG_COUNT);
    int *neg = malloc(sizeof(int) * (size_t)d->nsigs * ATG_COUNT);
    if (!pos || !neg) {
        free(pos);
        free(neg);
        return 0;
    }
    for (int i = 0; i < d->nsigs * ATG_COUNT; i++) pos[i] = neg[i] = -1;
    for (int i = 0; i < d->neqns; i++) {
        abel_eqn *q = &d->eqns[i];
        sig_info *s = &e->info[q->sig];
        if (!s->file) {
            s->file = q->file;
            s->line = q->line;
        }
        if (q->dc) continue;    /* a don't care set only widens the choice */
        int term = abel_n_and(n, q->cond, q->rhs);
        int *slot = (q->negate ? neg : pos) + q->sig * ATG_COUNT + q->target;
        *slot = *slot < 0 ? term : abel_n_or(n, *slot, term);
    }
    for (int s = 0; s < d->nsigs; s++) {
        for (int t = 0; t < ATG_COUNT; t++) {
            int p = pos[s * ATG_COUNT + t], q = neg[s * ATG_COUNT + t];
            int v = -1;
            if (p >= 0 && q >= 0) {
                abel_error(e->diag, e->info[s].file, e->info[s].line,
                           "%s%s%s is assigned both with and without '!'", d->sigs[s].name,
                           t < AX_COUNT && t != AX_NONE ? "." : "",
                           t < AX_COUNT && t != AX_NONE ? abel_ext_name(t) : "");
                v = p;
            } else if (p >= 0) {
                v = p;
            } else if (q >= 0) {
                v = abel_n_not(n, q);
            }
            e->info[s].val[t] = v;
        }
    }
    free(pos);
    free(neg);
    return 1;
}

/* the CUPL pin or node of a signal, 0 none */
static int cupl_pin(const emitter *e, const abel_signal *sg)
{
    if (!sg->is_node) return sg->pin;
    return sg->pin && e->dev.node ? e->dev.node(sg->pin) : 0;
}

/* does the registered output of signal s have pin feedback (.io)? */
static int has_io(const emitter *e, int s)
{
    if (e->dev.family != FAM_LIB) return e->dev.has_io;
    int pin = cupl_pin(e, &e->d->sigs[s]);
    const lib_device *ld = &e->dev.lib;
    return pin >= 1 && pin <= ld->pins + ld->nodes && (ld->fn[pin] >> LF_IO & 1);
}

/* Does FuseCraft number the pins and nodes that the design leaves without?
 * On the ATV750 and ATV2500, which ABEL-HDL placed with its own fitter. */
static int placed(const emitter *e)
{
    return e->dev.family == FAM_LIB && (e->dev.node == node_v750 || e->dev.node == node_v2500);
}

/* Number the pins and nodes of the ATV750 and ATV2500 that the design
 * leaves without, in the order of their declaration: an output takes the
 * first free pin with a macrocell that has what it needs (a register, a
 * sum term), an input the first free pin that only feeds the array and
 * then a free macrocell pin, and a buried register the first free buried
 * node (ATV750 26..35, ATV2500 Q2 41..64).  The original fitter may have
 * placed them otherwise, and it may fit a design this does not. */
static void assign_pins(emitter *e)
{
    abel_design *d = e->d;
    const lib_device *ld = &e->dev.lib;
    int v750 = e->dev.node == node_v750;
    if (!placed(e)) return;
    unsigned char *used = calloc((size_t)ld->pins + 300, 1);
    if (!used) return;
    for (int s = 0; s < d->nsigs; s++) {
        const abel_signal *sg = &d->sigs[s];
        if (sg->pin > 0 && sg->pin < ld->pins + 300) used[sg->is_node ? ld->pins + sg->pin - 1 : sg->pin] = 1;
    }
    const uint64_t macrocell = UINT64_C(1) << LF_NONE | UINT64_C(1) << LF_D;
    for (int pass = 0; pass < 3; pass++) {
        for (int s = 0; s < d->nsigs; s++) {
            abel_signal *sg = &d->sigs[s];
            sig_info *in = &e->info[s];
            if (sg->pin || sg->inst || sg->carry) continue;
            int output = 0;
            for (int t = 0; t < ATG_COUNT; t++) output |= in->val[t] >= 0;
            int reg = (sg->attrs & AA_REG) || in->val[ATG_PIN_REG] >= 0 || in->val[AX_D] >= 0 ||
                      in->val[AX_T] >= 0 || in->val[AX_CLK] >= 0;
            int pick = 0;
            if (sg->is_node) {
                if (pass != 0 || !reg) continue;
                int first = v750 ? 26 : 41, last = v750 ? 35 : 64;
                for (int n = first; n <= last && !pick; n++)
                    if (!used[ld->pins + n - 1]) pick = n;
                if (pick) used[ld->pins + pick - 1] = 1;
            } else {
                if (output != (pass == 0)) continue;
                for (int pin = 1; pin <= ld->pins && !pick; pin++) {
                    if (used[pin]) continue;
                    if (output) {
                        if ((reg ? ld->pol_reg[pin] : ld->pol_com[pin]) && (ld->fn[pin] & macrocell))
                            pick = pin;
                    } else if (ld->array_in[pin] && (pass == 2 || !ld->pol_com[pin])) {
                        pick = pin;
                    }
                }
                if (pick) used[pick] = 1;
                else if (!output && pass == 1) continue;  /* an I/O pin in the next pass */
            }
            if (!pick) continue;    /* reported with the pins and nodes */
            sg->pin = pick;
            abel_warning(e->diag, sg->file, sg->line, "%s placed on %s %d", sg->name,
                         sg->is_node ? "node" : "pin", pick);
        }
    }
    free(used);
}

/* The signal that the expression reads plainly at its pin: an input
 * without equations of its own; -1 otherwise. */
static int plain_input(const emitter *e, int node)
{
    const abel_node *x = abel_net_node(e->net, node);
    if (x->op != AN_REF || (x->b != AX_NONE && x->b != AX_PIN)) return -1;
    const abel_signal *sg = &e->d->sigs[x->a];
    if (sg->is_node || sg->active_low) return -1;
    for (int t = 0; t < ATG_COUNT; t++)
        if (e->info[x->a].val[t] >= 0) return -1;
    return x->a;
}

/* Input registers and latches written as nodes (P19L8R `node 29..36`,
 * the GAL6001 ILMC and IOLMC nodes 70..89): a node whose .D is an input
 * pin with an input register, clocked (.CLK) or enabled (.LE, .LH) by the
 * input clock pin, is that pin's input register or latch.  The node
 * number does not matter: the D input names the register. */
static void node_input_registers(emitter *e)
{
    abel_design *d = e->d;
    if (e->dev.family != FAM_LIB) return;
    for (int s = 0; s < d->nsigs; s++) {
        sig_info *in = &e->info[s];
        abel_signal *sg = &d->sigs[s];
        if (!sg->is_node || sg->active_low) continue;
        int data = in->val[AX_D];
        int latch = in->val[AX_LE] >= 0 || in->val[AX_LH] >= 0;
        int clock = latch ? (in->val[AX_LH] >= 0 ? in->val[AX_LH] : in->val[AX_LE]) : in->val[AX_CLK];
        if (data < 0 || clock < 0) continue;
        int other = 0;
        for (int t = 0; t < ATG_COUNT; t++)
            if (in->val[t] >= 0 && t != AX_D && t != AX_CLK && t != AX_LE && t != AX_LH) other = 1;
        if (other || (latch && in->val[AX_CLK] >= 0) || (in->val[AX_LE] >= 0 && in->val[AX_LH] >= 0))
            continue;
        int p = plain_input(e, data);
        int pin = p >= 0 ? d->sigs[p].pin : 0;
        unsigned bit = latch ? IR_LQ : IR_DQ;
        if (pin < 1 || pin > e->dev.lib.pins || !(e->dev.lib.inreg[pin] & bit)) continue;
        int c = plain_input(e, clock);
        if (e->dev.inclk_pin && (c < 0 || d->sigs[c].pin != e->dev.inclk_pin)) {
            /* a buried register that stores the pin (GAL6001) */
            if (e->dev.nodes) continue;
            abel_error(e->diag, sg->file, sg->line,
                       "%s: the input %s of pin %d is %s by pin %d", sg->name,
                       latch ? "latch" : "register", pin, latch ? "enabled" : "clocked",
                       e->dev.inclk_pin);
            continue;
        }
        if (e->info[p].via) {
            abel_error(e->diag, sg->file, sg->line,
                       "%s and %s both name the input register of pin %d", sg->name,
                       d->sigs[e->info[p].via - 1].name, pin);
            continue;
        }
        e->info[p].stored = latch ? LF_LQ : LF_DQ;
        e->info[p].via = s + 1;
        in->alias = p + 1;
        for (int t = 0; t < ATG_COUNT; t++) in->val[t] = -1;
    }
}

static void classify(emitter *e)
{
    abel_design *d = e->d;
    node_input_registers(e);
    for (int s = 0; s < d->nsigs; s++) {
        sig_info *in = &e->info[s];
        abel_signal *sg = &d->sigs[s];
        if (in->alias) {
            in->role = ROLE_UNUSED;
            continue;
        }
        int any = 0, reg = 0, latch = 0, com = in->val[ATG_PIN_COM] >= 0;
        for (int t = 0; t < ATG_COUNT; t++) {
            if (in->val[t] < 0) continue;
            any = 1;
            if (is_register_target(t)) reg = 1;
            if (t == AX_LE || t == AX_LH) latch = 1;
        }
        /* an output only declared by its attributes and dc equations */
        if (!any) {
            for (int i = 0; i < d->neqns; i++)
                if (d->eqns[i].sig == s) any = 1;
        }
        if (!any) {
            in->role = sg->is_node ? ROLE_UNUSED : ROLE_INPUT;
            in->p = sg->active_low;
            /* an input pin declared registered or latched is read through
             * the input register of the pin (P19R8R) */
            if (!sg->is_node && (sg->attrs & (AA_REG | AA_REG_D | AA_REG_L | AA_REG_G))) {
                int pin = cupl_pin(e, sg);
                int fn = e->dev.family == FAM_LIB && pin >= 1 && pin <= e->dev.lib.pins
                             ? e->dev.lib.inreg[pin] : 0;
                int want = sg->attrs & (AA_REG_L | AA_REG_G) ? LF_LQ : LF_DQ;
                if (fn & (want == LF_LQ ? IR_LQ : IR_DQ))
                    in->stored = want;
                else if (pin)
                    abel_error(e->diag, sg->file, sg->line,
                               "%s: pin %d of this device has no input %s", sg->name, pin,
                               want == LF_LQ ? "latch" : "register");
            }
            continue;
        }
        if (in->val[AX_OE] >= 0 && in->val[AX_OE] != 1) in->nonconst_oe = 1;
        if ((sg->attrs & AA_REG) && !latch) reg = 1;
        if (latch) {
            in->role = ROLE_LATCH;
            if (com) {
                abel_error(e->diag, in->file, in->line,
                           "the latch %s takes its data with := or .D, not =", sg->name);
            }
        } else if (reg) {
            in->role = ROLE_REG;
            if (com && in->val[ATG_PIN_REG] < 0 && (sg->attrs & AA_REG)) {
                /* = on a signal declared registered is its next state */
                const abel_eqn *q = NULL;
                for (int i = 0; i < d->neqns && !q; i++)
                    if (d->eqns[i].sig == s && d->eqns[i].target == ATG_PIN_COM) q = &d->eqns[i];
                abel_warning(e->diag, q ? q->file : in->file, q ? q->line : in->line,
                             "%s is declared registered; = is taken as :=", sg->name);
                in->val[ATG_PIN_REG] = in->val[ATG_PIN_COM];
                in->val[ATG_PIN_COM] = -1;
            } else if (com) {
                abel_error(e->diag, in->file, in->line,
                           "%s is registered: use := or a dot extension such as .D, not =",
                           sg->name);
            }
        } else if (sg->is_node && !sg->pin &&
                   !((sg->carry || (sg->attrs & AA_KEEP)) && e->dev.fitter)) {
            /* a node without a number is collapsed into its users; the
             * carry nodes of @carry and nodes declared 'keep' stay nodes
             * where a fitter places them */
            in->role = ROLE_INTERMEDIATE;
        } else {
            in->role = ROLE_COM;
        }
        /* flip-flop type */
        in->ff = CE_D;
        if (in->val[AX_T] >= 0 || (sg->attrs & AA_REG_T)) in->ff = CE_T;
        if (in->val[AX_J] >= 0 || in->val[AX_K] >= 0 || (sg->attrs & AA_REG_JK)) in->ff = CE_J;
        if (in->val[AX_S] >= 0 || in->val[AX_R] >= 0 || (sg->attrs & AA_REG_SR)) in->ff = CE_S;
        int kinds = (in->val[AX_D] >= 0 || in->val[ATG_PIN_REG] >= 0) + (in->val[AX_T] >= 0) +
                    (in->val[AX_J] >= 0 || in->val[AX_K] >= 0) +
                    (in->val[AX_S] >= 0 || in->val[AX_R] >= 0);
        if (kinds > 1)
            abel_error(e->diag, in->file, in->line,
                       "%s mixes the inputs of different flip-flop types", sg->name);
        /* polarity */
        int programmable = 1;
        if (e->dev.family == FAM_F150X || e->dev.family == FAM_CPLD) {
            /* the CUPL variable is the pin; 'invert' on a register puts an
             * inverter between Q and the pin, which .D, .Q, .AR and .AP
             * see: the CUPL register then holds the complement of Q */
            programmable = 0;
            in->p = 0;
            in->xi = (in->role == ROLE_REG || in->role == ROLE_LATCH) && !sg->is_node &&
                     (sg->attrs & AA_INVERT) != 0;
        } else if ((e->dev.family == FAM_G16V8 || e->dev.family == FAM_G20V8) &&
                   in->role != ROLE_COM && in->role != ROLE_INTERMEDIATE) {
            programmable = 0;
            in->p = 1;
        } else if (e->dev.pal_p >= 0) {
            programmable = 0;
            in->p = e->dev.pal_p;
        } else if (e->dev.family == FAM_LIB && in->role != ROLE_INTERMEDIATE) {
            /* the polarities the library gives the sum term or register */
            int pin = cupl_pin(e, sg);
            const lib_device *ld = &e->dev.lib;
            int pol = 0;
            if (pin >= 1 && pin <= ld->pins + ld->nodes)
                pol = in->role == ROLE_COM ? ld->pol_com[pin] : ld->pol_reg[pin];
            if (pol == LP_NEG || pol == LP_POS) {
                programmable = 0;
                in->p = pol == LP_NEG;
            }
        }
        if (in->role == ROLE_INTERMEDIATE) {
            in->p = sg->active_low;
        } else if (programmable) {
            if (sg->attrs & AA_INVERT) in->p = 1;
            else if (sg->attrs & AA_BUFFER) in->p = 0;
            else in->p = in->role == ROLE_COM ? sg->active_low : 0;
        }
    }
}

/* -------------------------------------------------------- substitution */

static int cupl_of(emitter *e, int node);

static int leaf(emitter *e, int sig, int kind, int invert)
{
    int r = abel_n_ref(e->net, sig, kind);
    return invert ? abel_n_not(e->net, r) : r;
}

/* the next state of a register as a function of Q (CUPL nodes) */
static int next_state(emitter *e, int s)
{
    sig_info *in = &e->info[s];
    abel_signal *sg = &e->d->sigs[s];
    abel_net *n = e->net;
    /* the ABEL-HDL Q; the CUPL register is its complement where xi */
    int q = leaf(e, s, CX_VAR, in->xi);
    int r;
    /* := gives the next value at the pin, whatever the flip-flop */
    if (in->val[ATG_PIN_REG] >= 0)
        return abel_n_xor(n, cupl_of(e, in->val[ATG_PIN_REG]), sg->active_low ^ in->p);
    switch (in->ff) {
    case CE_T:
        r = abel_n_xor(n, in->val[AX_T] >= 0 ? cupl_of(e, in->val[AX_T]) : 0, q);
        break;
    case CE_J: {
        int j = in->val[AX_J] >= 0 ? cupl_of(e, in->val[AX_J]) : 0;
        int k = in->val[AX_K] >= 0 ? cupl_of(e, in->val[AX_K]) : 0;
        /* one statement per node: see abel_n_mux */
        int set = abel_n_and(n, j, abel_n_not(n, q));
        int hold = abel_n_and(n, abel_n_not(n, k), q);
        r = abel_n_or(n, set, hold);
        break;
    }
    case CE_S: {
        int set = in->val[AX_S] >= 0 ? cupl_of(e, in->val[AX_S]) : 0;
        int rst = in->val[AX_R] >= 0 ? cupl_of(e, in->val[AX_R]) : 0;
        r = abel_n_or(n, set, abel_n_and(n, abel_n_not(n, rst), q));
        break;
    }
    default:
        r = in->val[AX_D] >= 0 ? cupl_of(e, in->val[AX_D]) : 0;
        break;
    }
    return abel_n_xor(n, r, in->xi);
}

static int inline_value(emitter *e, int s, int ext)
{
    sig_info *in = &e->info[s];
    abel_signal *sg = &e->d->sigs[s];
    int r;
    if (in->busy) {
        abel_error(e->diag, in->file, in->line, "%s.%s depends on itself", sg->name,
                   abel_ext_name(ext));
        return 0;
    }
    in->busy = 1;
    if (in->role == ROLE_REG || in->role == ROLE_LATCH) {
        r = next_state(e, s);
        /* .COM is the next value at the pin */
        if (ext == AX_COM) r = abel_n_xor(e->net, r, in->p ^ sg->active_low);
        else r = abel_n_xor(e->net, r, in->xi);    /* .D: the next Q */
    } else {
        r = in->val[ATG_PIN_COM] >= 0 ? cupl_of(e, in->val[ATG_PIN_COM]) : 0;
    }
    in->busy = 0;
    return r;
}

static int ref_of(emitter *e, int s, int ext)
{
    sig_info *in = &e->info[s];
    abel_signal *sg = &e->d->sigs[s];
    int al = sg->active_low;
    const char *where_file = e->d->ctx.file;
    int where_line = e->d->ctx.line;
    if (in->alias) {
        /* a node that names the input register of a pin */
        if (ext == AX_NONE || ext == AX_Q || ext == AX_FB) return leaf(e, in->alias - 1, CX_DQ, 0);
        abel_error(e->diag, where_file, where_line, "%s is the input %s of pin %d; it has no .%s",
                   sg->name, e->info[in->alias - 1].stored == LF_LQ ? "latch" : "register",
                   e->d->sigs[in->alias - 1].pin, abel_ext_name(ext));
        return 0;
    }
    switch (in->role) {
    case ROLE_UNUSED:
        if (sg->port)
            abel_error(e->diag, sg->file, sg->line,
                       "%s, a pin of a functional block, is used but nothing drives it",
                       sg->name);
        else
            abel_error(e->diag, sg->file, sg->line, "the node %s is used but never assigned",
                       sg->name);
        return 0;
    case ROLE_INPUT:
        if (in->via && (ext == AX_NONE || ext == AX_PIN || ext == AX_Q)) {
            abel_error(e->diag, where_file, where_line,
                       "%s: pin %d is read through its input %s %s; the device cannot also read "
                       "it directly", sg->name, sg->pin, in->stored == LF_LQ ? "latch" : "register",
                       e->d->sigs[in->via - 1].name);
            return 0;
        }
        if (in->stored && (ext == AX_NONE || ext == AX_Q)) return leaf(e, s, CX_DQ, 0);
        if (ext == AX_NONE || ext == AX_PIN) return leaf(e, s, CX_VAR, 0);
        abel_error(e->diag, where_file, where_line, "%s is an input; it has no .%s", sg->name,
                   abel_ext_name(ext));
        return 0;
    case ROLE_INTERMEDIATE:
        if (ext == AX_NONE || ext == AX_FB || ext == AX_COM || ext == AX_D)
            return leaf(e, s, CX_VAR, 0);
        abel_error(e->diag, where_file, where_line, "the node %s has no .%s", sg->name,
                   abel_ext_name(ext));
        return 0;
    case ROLE_COM:
        /* The pin follows what drives it from outside while the output is
         * disabled: read it, not the sum, where the device can; a pin
         * without a number is one too where a fitter places it. */
        if (ext == AX_PIN && has_io(e, s) && (sg->pin || e->dev.fitter) && !sg->is_node)
            return leaf(e, s, CX_IO, in->p ^ al);
        if (ext == AX_NONE || ext == AX_FB || ext == AX_PIN) return leaf(e, s, CX_VAR, in->p ^ al);
        if (ext == AX_COM || ext == AX_D) return inline_value(e, s, ext);
        abel_error(e->diag, where_file, where_line, "%s is combinational; it has no .%s",
                   sg->name, abel_ext_name(ext));
        return 0;
    default:    /* register or latch */
        switch (ext) {
        case AX_Q:
            return leaf(e, s, CX_VAR, al ^ in->xi);
        case AX_FB:
            return leaf(e, s, CX_VAR, in->p ^ al);
        case AX_NONE:
            if (in->nonconst_oe && has_io(e, s) && sg->pin && !sg->is_node)
                return leaf(e, s, CX_IO, in->p ^ al);
            return leaf(e, s, CX_VAR, in->p ^ al);
        case AX_PIN:
            if (has_io(e, s) && !sg->is_node) return leaf(e, s, CX_IO, in->p ^ al);
            abel_error(e->diag, where_file, where_line,
                       "%s.pin: this device has no pin feedback for registered outputs", sg->name);
            return 0;
        case AX_D:
        case AX_COM:
            return inline_value(e, s, ext);
        default:
            abel_error(e->diag, where_file, where_line, "%s.%s cannot be read", sg->name,
                       abel_ext_name(ext));
            return 0;
        }
    }
}

static int cupl_of(emitter *e, int node)
{
    if (node < e->memo_cap && e->memo[node] >= 0) return e->memo[node];
    const abel_node x = *abel_net_node(e->net, node);
    int r;
    switch (x.op) {
    case AN_ZERO: case AN_DC: r = 0; break;
    case AN_ONE: r = 1; break;
    case AN_REF: r = ref_of(e, x.a, x.b); break;
    case AN_NOT: r = abel_n_not(e->net, cupl_of(e, x.a)); break;
    default: {
        /* one statement per operand: see abel_n_mux */
        int a = cupl_of(e, x.a);
        int b = cupl_of(e, x.b);
        r = x.op == AN_AND ? abel_n_and(e->net, a, b)
          : x.op == AN_OR ? abel_n_or(e->net, a, b)
          : abel_n_xor(e->net, a, b);
        break;
    }
    }
    if (node >= e->memo_cap) {
        int cap = e->memo_cap ? e->memo_cap : 1024;
        while (cap <= node) cap *= 2;
        int *grown = realloc(e->memo, sizeof(int) * (size_t)cap);
        if (!grown) {
            fprintf(stderr, "ABEL-HDL: out of memory\n");
            exit(1);
        }
        for (int i = e->memo_cap; i < cap; i++) grown[i] = -1;
        e->memo = grown;
        e->memo_cap = cap;
    }
    e->memo[node] = r;
    return r;
}

/* ------------------------------------------------------- CUPL equations */

typedef struct {
    int sig;
    int ext;                    /* CE_* */
    int node;                   /* CUPL node */
} out_eqn;

typedef struct {
    out_eqn *v;
    int n, cap;
} out_list;

static void push_eqn(out_list *l, int sig, int ext, int node)
{
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 64;
        out_eqn *grown = realloc(l->v, sizeof(out_eqn) * (size_t)l->cap);
        if (!grown) {
            fprintf(stderr, "ABEL-HDL: out of memory\n");
            exit(1);
        }
        l->v = grown;
    }
    l->v[l->n].sig = sig;
    l->v[l->n].ext = ext;
    l->v[l->n].node = node;
    l->n++;
}

/* add an equation, ORed into one already there for the same extension */
static void add_out(emitter *e, out_list *l, int sig, int ext, int node)
{
    for (int i = 0; i < l->n; i++) {
        if (l->v[i].sig == sig && l->v[i].ext == ext) {
            l->v[i].node = abel_n_or(e->net, l->v[i].node, node);
            return;
        }
    }
    push_eqn(l, sig, ext, node);
}

/* does the macrocell of signal s have a CUPL extension (CE_*)? */
static int has_ext(const emitter *e, int s, int ext)
{
    if (e->dev.family != FAM_LIB) return (e->dev.exts & (1u << ext)) != 0;
    static const unsigned char lf[CE_COUNT] = {
        [CE_D] = LF_D, [CE_T] = LF_T, [CE_J] = LF_J, [CE_K] = LF_K, [CE_S] = LF_S,
        [CE_R] = LF_R, [CE_CK] = LF_CK, [CE_OE] = LF_OE, [CE_AR] = LF_AR, [CE_AP] = LF_AP,
        [CE_SR] = LF_SR, [CE_SP] = LF_SP, [CE_CE] = LF_CE, [CE_L] = LF_L, [CE_LE] = LF_LE,
    };
    int pin = cupl_pin(e, &e->d->sigs[s]);
    const lib_device *ld = &e->dev.lib;
    if (pin < 1 || pin > ld->pins + ld->nodes || ext <= CE_EQ || ext >= CE_COUNT) return 0;
    return (ld->fn[pin] >> lf[ext] & 1) != 0;
}

static int need_ext(emitter *e, int s, int ext, const char *what)
{
    if (has_ext(e, s, ext)) return 1;
    abel_error(e->diag, e->info[s].file, e->info[s].line, "%s: this device has no %s",
               e->d->sigs[s].name, what);
    return 0;
}

/* is node the signal at a dedicated pin, uninverted at the pin? */
static int is_pin_signal(emitter *e, int node, int pin, int inverted)
{
    const abel_node *x = abel_net_node(e->net, node);
    int neg = 0;
    if (x->op == AN_NOT) {
        neg = 1;
        x = abel_net_node(e->net, x->a);
    }
    if (x->op != AN_REF || (x->b != AX_NONE && x->b != AX_PIN)) return 0;
    abel_signal *sg = &e->d->sigs[x->a];
    /* a pin without a number is reported with the pins */
    if (!sg->pin && !sg->is_node && e->info[x->a].role == ROLE_INPUT) return 1;
    if (sg->is_node || sg->pin != pin || e->info[x->a].role != ROLE_INPUT) return 0;
    /* the value at the pin is name ^ active_low */
    return (neg ^ sg->active_low) == inverted;
}

/* EP1800: the clock pins of the quadrants of pins 2..13, 23..34, 36..47
 * and 57..68 */
static const int k_ep1800_clocks[4] = {17, 19, 51, 53};

static int ep1800_quadrant(int pin)
{
    if (pin >= 2 && pin <= 13) return 0;
    if (pin >= 23 && pin <= 34) return 1;
    if (pin >= 36 && pin <= 47) return 2;
    if (pin >= 57 && pin <= 68) return 3;
    return -1;
}

/* the dedicated clock pin of the register of signal s, 0 none */
static int clock_pin_of(const emitter *e, int s)
{
    int pin = cupl_pin(e, &e->d->sigs[s]);
    if (e->dev.quadrants) {
        int q = ep1800_quadrant(pin);
        return q < 0 ? 0 : k_ep1800_clocks[q];
    }
    if (e->dev.clock_pin2 && pin >= e->dev.clock2_from && pin <= e->dev.clock2_to)
        return e->dev.clock_pin2;
    return e->dev.clock_pin;
}

/* is node one of the dedicated clock pins? */
static int is_clock_pin(emitter *e, int node)
{
    if (e->dev.quadrants) {
        for (int i = 0; i < 4; i++)
            if (is_pin_signal(e, node, k_ep1800_clocks[i], 0)) return 1;
        return 0;
    }
    return (e->dev.clock_pin && is_pin_signal(e, node, e->dev.clock_pin, 0)) ||
           (e->dev.clock_pin2 && is_pin_signal(e, node, e->dev.clock_pin2, 0));
}

static void register_outputs(emitter *e, out_list *l, int s)
{
    sig_info *in = &e->info[s];
    abel_signal *sg = &e->d->sigs[s];
    abel_net *n = e->net;
    int al = sg->active_low, qinv = al ^ in->p;
    int sync_reset = 0, sync_set = 0, has_sync = 0;
    /* .RE and .PR are the register's own reset and preset: synchronous
     * on a macrocell that has only those (ATV750: .PR) */
    int re_sync = in->val[AX_RE] >= 0 && !has_ext(e, s, CE_AR) && has_ext(e, s, CE_SR);
    int pr_sync = in->val[AX_PR] >= 0 && !has_ext(e, s, CE_AP) && has_ext(e, s, CE_SP);

    /* data inputs */
    if (in->role == ROLE_LATCH) {
        if (need_ext(e, s, CE_L, "latches")) {
            add_out(e, l, s, CE_L, next_state(e, s));
            int le = in->val[AX_LH] >= 0 ? cupl_of(e, in->val[AX_LH]) : 0;
            if (in->val[AX_LE] >= 0)
                le = abel_n_or(n, le, abel_n_not(n, cupl_of(e, in->val[AX_LE])));
            add_out(e, l, s, CE_LE, le);
        }
    } else {
        /* synchronous reset and preset: in the macrocell or in the data */
        int sr = in->val[AX_SR] >= 0 ? cupl_of(e, in->val[AX_SR]) : 0;
        int sp = in->val[AX_SP] >= 0 ? cupl_of(e, in->val[AX_SP]) : 0;
        if (re_sync) sr = abel_n_or(n, sr, cupl_of(e, in->val[AX_RE]));
        if (pr_sync) sp = abel_n_or(n, sp, cupl_of(e, in->val[AX_PR]));
        if (in->xi) {
            /* they act on Q, the complement of the CUPL register */
            int t = sr;
            sr = sp;
            sp = t;
        }
        if (in->val[AX_CLR] >= 0) {
            int v = cupl_of(e, in->val[AX_CLR]);
            if (qinv) sp = abel_n_or(n, sp, v);
            else sr = abel_n_or(n, sr, v);
        }
        if (in->val[AX_SET] >= 0) {
            int v = cupl_of(e, in->val[AX_SET]);
            if (qinv) sr = abel_n_or(n, sr, v);
            else sp = abel_n_or(n, sp, v);
        }
        if (sr && !has_ext(e, s, CE_SR)) {
            sync_reset = sr;
            has_sync = 1;
            sr = 0;
        }
        if (sp && !has_ext(e, s, CE_SP)) {
            sync_set = sp;
            has_sync = 1;
            sp = 0;
        }
        if (sr) add_out(e, l, s, CE_SR, sr);
        if (sp) add_out(e, l, s, CE_SP, sp);

        int ff = in->ff;
        if (ff == CE_J || ff == CE_S || has_sync || !has_ext(e, s, ff)) ff = CE_D;
        /* flip-flops without a D input take the next state through their
         * own inputs: T = next ^ Q, J = S = next, K = R = !next */
        if (ff == CE_D && !has_ext(e, s, CE_D)) {
            if (has_ext(e, s, CE_T)) ff = CE_T;
            else if (has_ext(e, s, CE_J) && has_ext(e, s, CE_K)) ff = CE_J;
            else if (has_ext(e, s, CE_S) && has_ext(e, s, CE_R)) ff = CE_S;
        }
        if (ff == CE_D || ff == CE_J || ff == CE_S) {
            int next = next_state(e, s);
            if (has_sync) {
                int released = abel_n_not(n, sync_reset);
                next = abel_n_and(n, released, abel_n_or(n, sync_set, next));
            }
            if (ff == CE_D) {
                add_out(e, l, s, CE_D, next);
            } else {
                add_out(e, l, s, ff, next);
                add_out(e, l, s, ff == CE_J ? CE_K : CE_R, abel_n_not(n, next));
            }
        } else if (has_sync) {
            int released = abel_n_not(n, sync_reset);
            int next = abel_n_and(n, released, abel_n_or(n, sync_set, next_state(e, s)));
            int q = leaf(e, s, CX_VAR, 0);
            add_out(e, l, s, CE_T, abel_n_xor(n, next, q));
        } else {
            int t;
            if (in->val[AX_T] >= 0) {
                t = cupl_of(e, in->val[AX_T]);
            } else {
                int next = next_state(e, s);
                t = abel_n_xor(n, next, leaf(e, s, CX_VAR, 0));
            }
            add_out(e, l, s, CE_T, t);
        }
    }

    /* clock */
    if (in->val[AX_CLK] >= 0) {
        /* a macrocell with a clock term takes the clock there, also from
         * the clock pin where that feeds the array (ATV750B/C), except on
         * the EP1800, whose quadrant clock pins leave the term to the
         * output enable; a clock pin outside the array (EP600) clocks its
         * registers directly */
        int clock = clock_pin_of(e, s);
        int dedicated = clock && e->dev.family == FAM_LIB && clock <= e->dev.lib.pins &&
                        !e->dev.lib.array_in[clock];
        if (has_ext(e, s, CE_CK) && !e->dev.quadrants && !dedicated) clock = 0;
        if (e->dev.family == FAM_LIB && clock &&
            is_pin_signal(e, in->val[AX_CLK], clock, 0)) {
            /* the register's dedicated clock pin */
        } else if (e->dev.family == FAM_LIB && clock && !e->dev.quadrants &&
                   is_clock_pin(e, in->val[AX_CLK])) {
            /* (the clock pins of the EP1800 also feed the array, so another
             * quadrant's clock is a product-term clock) */
            abel_error(e->diag, in->file, in->line,
                       "%s.clk: the register of pin %d is clocked by pin %d", sg->name,
                       cupl_pin(e, sg), clock);
        } else if (has_ext(e, s, CE_CK)) {
            add_out(e, l, s, CE_CK, cupl_of(e, in->val[AX_CLK]));
        } else if (!clock) {
            abel_error(e->diag, in->file, in->line, "%s.clk: this register has no clock input",
                       sg->name);
        } else if (!is_pin_signal(e, in->val[AX_CLK], clock, 0)) {
            abel_error(e->diag, in->file, in->line,
                       "%s.clk: the registers of this device are clocked by pin %d", sg->name,
                       clock);
        }
    } else if (e->dev.fitter && in->role == ROLE_REG) {
        abel_error(e->diag, in->file, in->line, "the register %s has no clock (.clk)", sg->name);
    }
    if (in->val[AX_CE] >= 0 && need_ext(e, s, CE_CE, "clock enable (.ce)"))
        add_out(e, l, s, CE_CE, cupl_of(e, in->val[AX_CE]));

    /* asynchronous reset and preset act on Q */
    int ar = 0, ap = 0;
    if (in->val[AX_AR] >= 0) ar = abel_n_or(n, ar, cupl_of(e, in->val[AX_AR]));
    if (in->val[AX_RE] >= 0 && !re_sync) ar = abel_n_or(n, ar, cupl_of(e, in->val[AX_RE]));
    if (in->val[AX_AP] >= 0) ap = abel_n_or(n, ap, cupl_of(e, in->val[AX_AP]));
    if (in->val[AX_PR] >= 0 && !pr_sync) ap = abel_n_or(n, ap, cupl_of(e, in->val[AX_PR]));
    if (in->xi) {
        int t = ar;
        ar = ap;
        ap = t;
    }
    if (in->val[AX_ACLR] >= 0) {
        int v = cupl_of(e, in->val[AX_ACLR]);
        if (qinv) ap = abel_n_or(n, ap, v);
        else ar = abel_n_or(n, ar, v);
    }
    if (in->val[AX_ASET] >= 0) {
        int v = cupl_of(e, in->val[AX_ASET]);
        if (qinv) ar = abel_n_or(n, ar, v);
        else ap = abel_n_or(n, ap, v);
    }
    /* the global terms of the device act on every register */
    if (e->global_ar) ar = abel_n_or(n, ar, e->global_ar);
    if (e->global_sp && in->role == ROLE_REG) {
        int sp = e->global_sp;
        add_out(e, l, s, CE_SP, sp);
    }
    if (ar && need_ext(e, s, CE_AR, "asynchronous reset of the register")) add_out(e, l, s, CE_AR, ar);
    if (ap && need_ext(e, s, CE_AP, "asynchronous preset of the register")) add_out(e, l, s, CE_AP, ap);
}

/* an AND without its factors that are the given pin, low */
static int strip_pin(emitter *e, int node, int pin)
{
    if (is_pin_signal(e, node, pin, 1)) return 1;
    const abel_node *x = abel_net_node(e->net, node);
    if (x->op != AN_AND) return node;
    int a = x->a, b = x->b;
    a = strip_pin(e, a, pin);           /* one statement each: see abel_n_mux */
    b = strip_pin(e, b, pin);
    return abel_n_and(e->net, a, b);
}

static void output_enable(emitter *e, out_list *l, int s)
{
    sig_info *in = &e->info[s];
    abel_signal *sg = &e->d->sigs[s];
    if (in->val[AX_OE] < 0) return;
    if (sg->is_node) {
        abel_error(e->diag, in->file, in->line, "the node %s has no output enable", sg->name);
        return;
    }
    if (e->dev.family == FAM_LIB) {
        /* the output enable pin acts on the output anyway */
        int term = e->dev.oe_pin ? strip_pin(e, in->val[AX_OE], e->dev.oe_pin) : in->val[AX_OE];
        int oe = term == 1 ? 1 : cupl_of(e, term);
        if (oe == 1) return;
        if (has_ext(e, s, CE_OE))
            add_out(e, l, s, CE_OE, oe);
        else if (e->dev.oe_pin)
            abel_error(e->diag, in->file, in->line,
                       "%s.oe: this output is enabled by pin %d (low)", sg->name, e->dev.oe_pin);
        else
            abel_error(e->diag, in->file, in->line, "%s.oe: this output has no output enable",
                       sg->name);
        return;
    }
    if (e->dev.oe_pin && in->role != ROLE_COM) {
        /* registered outputs of these devices are enabled by a pin */
        if (!is_pin_signal(e, in->val[AX_OE], e->dev.oe_pin, 1))
            abel_error(e->diag, in->file, in->line,
                       "%s.oe: registered outputs of this device are enabled by pin %d (low)",
                       sg->name, e->dev.oe_pin);
        return;
    }
    int oe = cupl_of(e, in->val[AX_OE]);
    if (oe != 1) add_out(e, l, s, CE_OE, oe);
}

static void build_outputs(emitter *e, out_list *l)
{
    abel_design *d = e->d;
    /* nodes of the global reset and preset terms (22V10: 25 and 26) */
    for (int s = 0; s < d->nsigs; s++) {
        abel_signal *sg = &d->sigs[s];
        sig_info *in = &e->info[s];
        if (!sg->is_node || !sg->pin || (sg->pin != e->dev.ar_node && sg->pin != e->dev.sp_node))
            continue;
        int v = in->val[ATG_PIN_COM] >= 0 ? cupl_of(e, in->val[ATG_PIN_COM]) : 0;
        v = abel_n_xor(e->net, v, sg->active_low);
        if (sg->pin == e->dev.ar_node) e->global_ar = v;
        else e->global_sp = v;
        in->role = ROLE_UNUSED;
    }
    for (int s = 0; s < d->nsigs; s++) {
        sig_info *in = &e->info[s];
        abel_signal *sg = &d->sigs[s];
        d->ctx.file = in->file;
        d->ctx.line = in->line;
        switch (in->role) {
        case ROLE_COM:
        case ROLE_INTERMEDIATE: {
            if (sg->is_node && sg->pin && e->dev.family == FAM_LIB) {
                /* special nodes of a device, such as the preset terms of
                 * the F159, are not known here */
                abel_error(e->diag, sg->file, sg->line,
                           "%s: node %d of this device is not supported", sg->name, sg->pin);
                break;
            }
            int v = in->val[ATG_PIN_COM] >= 0 ? cupl_of(e, in->val[ATG_PIN_COM]) : 0;
            if (in->val[ATG_PIN_COM] >= 0 || in->role == ROLE_COM)
                add_out(e, l, s, CE_EQ, abel_n_xor(e->net, v, sg->active_low ^ in->p));
            for (int t = 0; t < AX_COUNT; t++) {
                if (t == AX_OE || in->val[t] < 0) continue;
                abel_error(e->diag, in->file, in->line,
                           "%s is combinational; .%s does not apply", sg->name, abel_ext_name(t));
            }
            if (in->role == ROLE_COM && (sg->pin || e->dev.fitter)) output_enable(e, l, s);
            break;
        }
        case ROLE_REG:
        case ROLE_LATCH:
            if (sg->is_node && !e->dev.nodes) {
                abel_error(e->diag, sg->file, sg->line,
                           "%s: this device has no buried registers", sg->name);
                break;
            }
            if (sg->is_node && !e->dev.fitter && !cupl_pin(e, sg)) {
                if (sg->pin)
                    abel_error(e->diag, sg->file, sg->line,
                               "%s: node %d is not a buried register of this device", sg->name,
                               sg->pin);
                else if (placed(e))
                    abel_error(e->diag, sg->file, sg->line,
                               "%s: no buried register of this device is left for it", sg->name);
                else
                    abel_error(e->diag, sg->file, sg->line,
                               "%s needs a node number on this device (only fitted devices "
                               "place pins and nodes)", sg->name);
                break;
            }
            /* a pin without a number is reported with the pins; its
             * register cannot be checked against a macrocell */
            if (!sg->is_node && !sg->pin && !e->dev.fitter) break;
            register_outputs(e, l, s);
            output_enable(e, l, s);
            break;
        default:
            break;
        }
    }
}

/* ------------------------------------------------------------- writing */

static void grow_counts(emitter *e)
{
    int need = abel_net_count(e->net);
    if (need <= e->count_cap) return;
    int cap = need + 1024;
    int *refs = realloc(e->refs, sizeof(int) * (size_t)cap);
    if (refs) e->refs = refs;
    int *tmp = realloc(e->tmp, sizeof(int) * (size_t)cap);
    if (tmp) e->tmp = tmp;
    if (!refs || !tmp) {
        fprintf(stderr, "ABEL-HDL: out of memory\n");
        exit(1);
    }
    for (int i = e->count_cap; i < cap; i++) e->refs[i] = e->tmp[i] = 0;
    e->count_cap = cap;
}

static int compound(const abel_node *x)
{
    return x->op == AN_AND || x->op == AN_OR || x->op == AN_XOR;
}

/* count the uses of each node reachable from node */
static void count_refs(emitter *e, int node)
{
    const abel_node *x = abel_net_node(e->net, node);
    /* an inversion is written in place: its operand counts each use */
    if (x->op == AN_NOT) {
        count_refs(e, x->a);
        return;
    }
    if (e->refs[node]++) return;
    if (compound(x)) {
        count_refs(e, x->a);
        count_refs(e, x->b);
    }
}

static void put(emitter *e, const char *text)
{
    size_t len = strlen(text);
    if (e->col + (int)len > 96 && e->col > 8) {
        fputs("\n        ", e->out);
        e->col = 8;
    }
    fputs(text, e->out);
    e->col += (int)len;
}

static void write_node(emitter *e, int node, int parent_op, int top);

static void write_leaf(emitter *e, int node)
{
    const abel_node *x = abel_net_node(e->net, node);
    char buf[ABEL_NAME_MAX + 32];
    if (e->tmp[node]) {
        snprintf(buf, sizeof(buf), "%s%d", e->tmp_prefix, e->tmp[node]);
    } else if (x->op == AN_REF) {
        snprintf(buf, sizeof(buf), "%s%s", e->d->sigs[x->a].cname,
                 x->b == CX_IO ? ".io"
                 : x->b != CX_DQ ? ""
                 : e->info[x->a].stored == LF_LQ ? ".lq" : ".dq");
    } else {
        snprintf(buf, sizeof(buf), "%s", x->op == AN_ONE ? "'b'1" : "'b'0");
    }
    put(e, buf);
}

static void write_node(emitter *e, int node, int parent_op, int top)
{
    const abel_node *x = abel_net_node(e->net, node);
    if ((e->tmp[node] && !top) || x->op == AN_REF || x->op == AN_ZERO || x->op == AN_ONE ||
        x->op == AN_DC) {
        write_leaf(e, node);
        return;
    }
    if (x->op == AN_NOT) {
        put(e, "!");
        write_node(e, x->a, AN_NOT, 0);
        return;
    }
    /* chains of one operator need no parentheses */
    int paren = parent_op != -1 && parent_op != x->op;
    if (paren) put(e, "(");
    const char *op = x->op == AN_AND ? " & " : x->op == AN_OR ? " # " : " $ ";
    write_node(e, x->a, x->op, 0);
    put(e, op);
    write_node(e, x->b, x->op, 0);
    if (paren) put(e, ")");
}

/* intermediate variables for shared parts, in an order that defines each
 * before its use */
static void write_temps(emitter *e, int node)
{
    const abel_node *x = abel_net_node(e->net, node);
    if (x->op == AN_NOT) {
        write_temps(e, x->a);
        return;
    }
    if (!compound(x) || e->tmp[node] < 0) return;
    if (e->tmp[node] > 0) return;
    e->tmp[node] = -1;      /* visiting */
    write_temps(e, x->a);
    write_temps(e, x->b);
    if (e->refs[node] > 1) {
        e->tmp[node] = 0;
        char buf[32];
        snprintf(buf, sizeof(buf), "%s%d = ", e->tmp_prefix, ++e->ntmp);
        e->col = 0;
        put(e, buf);
        write_node(e, node, -1, 1);
        fputs(";\n", e->out);
        e->tmp[node] = e->ntmp;
    } else {
        e->tmp[node] = 0;
    }
}

static void write_header(emitter *e, const char *dev, const char *design_name)
{
    abel_design *d = e->d;
    fprintf(e->out, "/* Generated from the ABEL-HDL module %s; edit the .abl source instead. */\n",
            d->module ? d->module : "?");
    fprintf(e->out, "Name     %s;\nPartNo   00;\nRevision 01;\nDate     ;\nDesigner ;\n"
                    "Company  ;\nAssembly ;\nLocation ;\nDevice   %s;\n\n",
            design_name, dev);
    if (e->property[0]) fprintf(e->out, "%s\n\n", e->property);
}

static int write_pins(emitter *e)
{
    abel_design *d = e->d;
    int ok = 1;
    for (int s = 0; s < d->nsigs; s++) {
        abel_signal *sg = &d->sigs[s];
        sig_info *in = &e->info[s];
        if (in->role == ROLE_INTERMEDIATE || in->role == ROLE_UNUSED) continue;
        const char *inv = in->p ? "!" : "";
        /* the enable pin of a PROM enables the outputs when it is low;
         * CUPL enables them when the signal at the pin is true */
        if (e->dev.lib.prom && in->role == ROLE_INPUT && sg->pin >= 1 &&
            sg->pin <= e->dev.lib.pins && e->dev.lib.enable[sg->pin])
            inv = in->p ? "" : "!";
        if (sg->is_node) {
            if (!e->dev.nodes) continue;    /* reported with the outputs */
            if (sg->pin && cupl_pin(e, sg))
                fprintf(e->out, "PINNODE %d = %s%s;\n", cupl_pin(e, sg), inv, sg->cname);
            else if (sg->pin) continue;     /* reported with the outputs */
            else fprintf(e->out, "PINNODE = %s%s;\n", inv, sg->cname);
        } else if (sg->pin) {
            fprintf(e->out, "PIN %d = %s%s;\n", sg->pin, inv, sg->cname);
        } else if (e->dev.fitter) {
            fprintf(e->out, "PIN = %s%s;\n", inv, sg->cname);
        } else if (placed(e)) {
            abel_error(e->diag, sg->file, sg->line,
                       "%s: no pin of this device is left that can take it", sg->name);
            ok = 0;
        } else {
            abel_error(e->diag, sg->file, sg->line,
                       "%s needs a pin number on this device (only fitted devices place pins "
                       "and nodes)", sg->name);
            ok = 0;
        }
    }
    return ok;
}

/* A complemented sum or product on the right side of a register input
 * would be taken as an output polarity choice, which changes the level
 * the register resets to at the pin. Move the complement inside. */
static int push_not(emitter *e, int node)
{
    abel_net *n = e->net;
    const abel_node *x = abel_net_node(n, node);
    if (x->op != AN_NOT) return node;
    const abel_node c = *abel_net_node(n, x->a);
    switch (c.op) {
    case AN_AND: {
        /* one statement per node: see abel_n_mux */
        int na = abel_n_not(n, c.a);
        return abel_n_or(n, na, abel_n_not(n, c.b));
    }
    case AN_OR: {
        int na = abel_n_not(n, c.a);
        return abel_n_and(n, na, abel_n_not(n, c.b));
    }
    case AN_XOR: {
        /* keep the XOR for XOR PALs: complement an operand instead */
        int nb = push_not(e, abel_n_not(n, c.b));
        if (abel_net_node(n, nb)->op != AN_NOT) return abel_n_xor(n, c.a, nb);
        int na = push_not(e, abel_n_not(n, c.a));
        if (abel_net_node(n, na)->op != AN_NOT) return abel_n_xor(n, na, c.b);
        int both = abel_n_and(n, c.a, c.b);
        int not_a = abel_n_not(n, c.a);
        int neither = abel_n_and(n, not_a, abel_n_not(n, c.b));
        return abel_n_or(n, both, neither);
    }
    default:
        return node;
    }
}

/* ------------------------------------------------------------ vectors */

/* The test vectors as simulation input. Its values are those of the CUPL
 * variables: the ABEL-HDL value of a column, inverted for !x in the
 * header, for an active-low signal and for an inverter between macrocell
 * and pin. Signals of several sections share one column; a column a
 * section leaves out keeps its last input level, is an unknown input
 * before it has one, or is not checked. */
static int in_inputs(const abel_vectors *t, int s)
{
    for (int i = 0; i < t->nin; i++)
        if (t->sig[i] == s) return 1;
    return 0;
}

/* a pin that is an input while its output enable is off */
static int is_bidir(const emitter *e, int s)
{
    const sig_info *in = &e->info[s];
    return in->nonconst_oe && !e->d->sigs[s].is_node &&
           (in->role == ROLE_COM || ((in->role == ROLE_REG || in->role == ROLE_LATCH) &&
                                     has_io(e, s)));
}

static void write_vectors(emitter *e, FILE *si, const char *dev, const char *design_name)
{
    abel_design *d = e->d;
    int *column = malloc(sizeof(int) * (size_t)(d->nsigs ? d->nsigs : 1));
    int *order = malloc(sizeof(int) * (size_t)(d->nsigs ? d->nsigs : 1));
    char *last = malloc((size_t)(d->nsigs ? d->nsigs : 1) + 1);
    char *prev = malloc((size_t)(d->nsigs ? d->nsigs : 1) + 1);
    if (!column || !order || !last || !prev) {
        abel_error(e->diag, NULL, 0, "out of memory");
        goto done;
    }
    int ncols = 0;
    for (int s = 0; s < d->nsigs; s++) column[s] = -1;
    for (int v = 0; v < d->nvecs; v++) {
        abel_vectors *t = &d->vecs[v];
        for (int i = 0; i < t->nin + t->nout; i++) {
            int s = t->sig[i];
            if (s < 0 || column[s] != -1) continue;
            if (d->sigs[s].is_node) {
                abel_warning(e->diag, t->file, t->line,
                             "%s is a node; the test vectors check pins only", d->sigs[s].name);
                column[s] = -2;
                continue;
            }
            column[s] = ncols;
            order[ncols++] = s;
        }
    }
    if (!ncols) goto done;
    /* inputs no vector names are held at 0, as a .X. input is */
    for (int s = 0; s < d->nsigs; s++)
        if (column[s] == -1 && !d->sigs[s].is_node && d->sigs[s].pin &&
            e->info[s].role == ROLE_INPUT) {
            column[s] = ncols;
            order[ncols++] = s;
        }
    fprintf(si, "/* Generated from the ABEL-HDL module %s; edit the .abl source instead. */\n",
            d->module ? d->module : "?");
    fprintf(si, "Name     %s;\nPartNo   00;\nRevision 01;\nDate     ;\nDesigner ;\n"
                "Company  ;\nAssembly ;\nLocation ;\nDevice   %s;\n\nORDER:",
            design_name, dev);
    int col = 6;
    for (int c = 0; c < ncols; c++) {
        const char *name = d->sigs[order[c]].cname;
        if (col + (int)strlen(name) > 76) {
            fputs("\n      ", si);
            col = 6;
        }
        fprintf(si, " %s%s", name, c + 1 < ncols ? "," : ";");
        col += (int)strlen(name) + 2;
    }
    fputs("\n\nVECTORS:\n", si);
    memset(last, 0, (size_t)ncols);     /* 0: no input level yet */
    for (int v = 0; v < d->nvecs; v++) {
        abel_vectors *t = &d->vecs[v];
        int width = t->nin + t->nout;
        for (int r = 0; r < t->nrows; r++) {
            const char *row = t->vals + (size_t)r * (size_t)width;
            char line[1024 + 1];
            char *buf = ncols < 1024 ? line : malloc((size_t)ncols + 1);
            if (!buf) break;
            memcpy(prev, last, (size_t)ncols);
            /* columns left out keep their last input level, or are
             * not checked; a bidirectional pin is not driven, as it may
             * be an output now */
            for (int c = 0; c < ncols; c++)
                buf[c] = is_bidir(e, order[c]) ? 'N'
                       : last[c] ? last[c] : e->info[order[c]].role == ROLE_INPUT ? '0' : 'N';
            /* .P. on an input preloads the registers given as inputs;
             * the other registers keep their state, and nothing is
             * checked */
            int preload = memchr(row, 'P', (size_t)t->nin) != NULL;
            if (preload)
                for (int c = 0; c < ncols; c++) {
                    int role = e->info[order[c]].role;
                    if (role != ROLE_INPUT) buf[c] = role == ROLE_REG ? 'N' : 'X';
                }
            for (int i = 0; i < width; i++) {
                int s = t->sig[i];
                int c = s < 0 ? -1 : column[s];
                if (c < 0) continue;
                const abel_signal *sg = &d->sigs[s];
                char ch = row[i];
                if (i < t->nin) {
                    /* the variable of an input pin has the value of the
                     * ABEL-HDL signal; that of a bidirectional pin is
                     * the register or sum term behind the pin */
                    int flip = t->neg[i] ^ sg->active_low ^ e->info[s].p;
                    if (preload && e->info[s].role == ROLE_REG) {
                        /* a preload value is the complement of the variable */
                        int v = (ch - '0') ^ t->neg[i] ^ sg->active_low ^ e->info[s].p ^ 1;
                        buf[c] = ch == '0' || ch == '1' ? (char)('0' + v) : 'X';
                        last[c] = 0;
                        continue;
                    }
                    /* a don't care input is 0; a bidirectional pin is
                     * not driven, as it may be an output */
                    if (ch == 'X' && !is_bidir(e, s)) ch = '0';
                    else if (ch == 'X') ch = 'N';
                    switch (ch) {
                    case '0': case '1': ch = (char)(flip ? '0' + '1' - ch : ch); break;
                    case 'C': ch = flip ? 'K' : 'C'; break;
                    case 'K': ch = flip ? 'C' : 'K'; break;
                    case 'U': ch = flip ? '0' : '1'; break;
                    case 'D': ch = flip ? '1' : '0'; break;
                    case 'P': case 'N': break;
                    default: ch = 'X'; break;    /* .Z. .F. */
                    }
                    /* only inputs and outputs with an output enable can be
                     * driven */
                    if (e->info[s].role != ROLE_INPUT && !is_bidir(e, s)) {
                        buf[c] = 'N';
                        last[c] = 0;
                        continue;
                    }
                    buf[c] = ch;
                    last[c] = ch == 'C' ? '0' : ch == 'K' ? '1' : ch;
                } else if (!preload) {
                    int flip = t->neg[i] ^ sg->active_low ^ e->info[s].p;
                    switch (ch) {
                    case '0': ch = flip ? 'H' : 'L'; break;
                    case '1': ch = flip ? 'L' : 'H'; break;
                    case 'Z': ch = 'Z'; break;
                    default: ch = 'N'; break;    /* .X.: not checked */
                    }
                    /* a signal that is also an input of the section keeps
                     * its input level where it is not checked */
                    if (ch == 'N' && in_inputs(t, s)) continue;
                    /* a bidirectional pin driven in the same row is
                     * checked to be off by being driven */
                    if (ch == 'Z' && (buf[c] == '0' || buf[c] == '1') && in_inputs(t, s) &&
                        is_bidir(e, s))
                        continue;
                    buf[c] = ch;
                    last[c] = 0;
                }
            }
            buf[ncols] = '\0';
            /* .C. pulses a clock low-high-low and .K. high-low-high from
             * whatever level it had; the simulator's C and K start at the
             * pulse level. A clock left at that level is first taken to
             * the other one, in a vector of its own that checks nothing. */
            int arm = 0;
            for (int c = 0; c < ncols; c++)
                if ((buf[c] == 'C' && prev[c] == '1') || (buf[c] == 'K' && prev[c] == '0'))
                    arm = 1;
            if (arm) {
                for (int c = 0; c < ncols; c++) {
                    char ch = buf[c];
                    if (ch == 'C') ch = '0';
                    else if (ch == 'K') ch = '1';
                    else if (ch == 'H' || ch == 'L' || ch == 'Z') ch = 'N';
                    fputc(ch, si);
                }
                fputc('\n', si);
            }
            fprintf(si, "%s\n", buf);
            if (buf != line) free(buf);
        }
    }
    if (ferror(si)) abel_error(e->diag, NULL, 0, "cannot write the test vectors");
done:
    free(column);
    free(order);
    free(last);
    free(prev);
}

int abel_emit(abel_design *d, const char *library, const char *device, const char *design_name,
              FILE *out, FILE *si, abel_diag *diag, char *chosen, size_t chosen_size)
{
    emitter e;
    char dev[64];
    out_list l = {0};
    memset(&e, 0, sizeof(e));
    e.d = d;
    e.net = d->ctx.net;
    e.diag = diag;
    e.out = out;
    if (!choose_device(&e, library, device, dev, sizeof(dev))) goto done;
    snprintf(chosen, chosen_size, "%s", dev);
    e.info = calloc((size_t)(d->nsigs ? d->nsigs : 1), sizeof(sig_info));
    if (!e.info) {
        abel_error(diag, NULL, 0, "out of memory");
        goto done;
    }
    make_names(&e);
    if (!combine(&e)) goto done;
    assign_pins(&e);
    classify(&e);
    build_outputs(&e, &l);
    for (int i = 0; i < l.n; i++)
        if (l.v[i].ext == CE_D || l.v[i].ext == CE_T || l.v[i].ext == CE_L)
            l.v[i].node = push_not(&e, l.v[i].node);
    if (diag->errors) goto done;

    if (d->nfuses && e.dev.fitter) {
        abel_error(diag, d->fuses_file, d->fuses_line,
                   "the fitter writes the fuse map of %s; a fuses section is not supported", dev);
        goto done;
    }
    if (d->nfuses > 299) {
        abel_error(diag, d->fuses_file, d->fuses_line,
                   "the fuses section sets %d fuses; at most 299 are supported", d->nfuses);
        goto done;
    }
    write_header(&e, dev, design_name);
    if (!write_pins(&e)) goto done;
    fputc('\n', out);
    /* the fuses section, set in the fuse map after the equations */
    for (int i = 0; i < d->nfuses; i++)
        fprintf(out, "FUSE(%ld, %d);\n", d->fuse_num[i], d->fuse_val[i]);
    if (d->nfuses) fputc('\n', out);
    grow_counts(&e);
    for (int i = 0; i < l.n; i++) count_refs(&e, l.v[i].node);
    for (int i = 0; i < l.n; i++) write_temps(&e, l.v[i].node);
    if (e.ntmp) fputc('\n', out);
    for (int i = 0; i < l.n; i++) {
        char buf[ABEL_NAME_MAX + 16];
        snprintf(buf, sizeof(buf), "%s%s = ", d->sigs[l.v[i].sig].cname, k_cupl_ext[l.v[i].ext]);
        e.col = 0;
        put(&e, buf);
        /* a shared root is written by its name */
        write_node(&e, l.v[i].node, -1, 0);
        fputs(";\n", out);
    }
    if (ferror(out)) abel_error(diag, NULL, 0, "cannot write the CUPL equations");
    if (si && d->nvecs && !diag->errors) write_vectors(&e, si, dev, design_name);
done:
    free(l.v);
    free(e.info);
    free(e.dev.lib.fn);
    free(e.dev.lib.pol_com);
    free(e.dev.lib.pol_reg);
    free(e.dev.lib.inreg);
    free(e.dev.lib.enable);
    free(e.dev.lib.array_in);
    free(e.memo);
    free(e.refs);
    free(e.tmp);
    return diag->errors ? 1 : 0;
}
