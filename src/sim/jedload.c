/*
 * sim_jedload - the design taken from a JEDEC fuse map instead of an
 * absolute file (option f): <design>.jed is decoded with the library entry
 * of its device into the symbols and product term rows that load_design()
 * would read from <design>.abs, so that the binder and the simulation run
 * on it unchanged.
 *
 * Device detection uses the family table below and the JEDEC heading.
 * Fixed-polarity PAL maps require an explicit device name. Array sharing,
 * feedback and clock routing are decoded into the existing cell models;
 * architecture-specific layouts supply their own device records.
 *
 * How the library describes the fuses (see also src/cupl/fusemap.h and
 * build_fuse_map() in src/cupl/jedec.c, which this reverses):
 *   - a pin record gives the two columns of a pin in every product term
 *     row: the fuse of the true and of the complement input;
 *   - a node record of type "OR array" gives the first fuse, the fuses per
 *     row and the number of rows of an array;
 *   - the other node records are what a pin can be: each names its array
 *     and the configuration fuses that select it (polarity, registered or
 *     combinatorial).  The record whose fuses match is the macrocell as
 *     programmed;
 *   - the connection table ties an output to the node records of its
 *     output enable, reset and preset terms, as the binder uses it.
 *
 * Part of the CUPL simulator (see sim.c).
 */
#include "sim.h"
#include <ctype.h>
#include "pld/model.h"
#include "classic.h"
#include "max5000.h"
#include "max5lab.h"
#include "max9000.h"
#include "max7000.h"
#include "pof.h"
#include "flash370.h"
#include "ultra37k.h"
#include "isplsi.h"
#include "xc7300.h"
#include "coolrunner2.h"
#include "export/graph.h"
#include "pld/cupl.h"
#include "jedread.h"
#include "strutil.h"
#include "devdecode.h"
#include "devdecode_feedback.h"
#include "devdecode_v8.h"
#include "devdecode_pal_controls.h"
#include "devdecode_pal_sequence.h"
#include "devdecode_pls.h"
#include "devdecode_plc.h"
#include "devdecode_generic.h"
#include "devdecode_pal_async.h"
#include "devdecode_xv.h"
#include "devdecode_plane.h"
#include "devdecode_m16.h"
#include "devdecode_pal_v.h"
#include "devdecode_latch.h"
#include "devdecode_v5000.h"
#include "devdecode_ecl.h"

/* Offsets in the records of the device (names as in src/cupl/fusemap.h) */
enum {
    HDR_PINS = 0x08,            /* u8 */
    HDR_TYPE = 0x11,            /* u8: 0 = AND array with fixed OR arrays */
    HDR_FUSES = 0x15,           /* u32 */
    HDR_ARRAYS = 0x27,          /* u16: size of the term table */
    HDR_UES_BITS = 0x3d,        /* u8 */
    HDR_UES_FUSE = 0x3e,        /* u32 */
    PIN_NUMBER = 0x02,          /* u16 */
    PIN_EXTENSION = 0x04,       /* u8 */
    PIN_TRUE_COL = 0x07,        /* u8 */
    PIN_COMP_COL = 0x08,        /* u8 */
    PIN_SELECT_FUSE = 0x0c,     /* u32 */
    NODE_ARRAY = 0x00,          /* u16 */
    NODE_NUMBER = 0x02,         /* u16 */
    NODE_TYPE = 0x04,           /* u8: NT_xxx */
    NODE_POLARITY = 0x05,       /* u8: zero for an unspecified compiler placeholder */
    NODE_SEL_VALUE = 0x07,      /* u16 */
    NODE_CFG_VALUE = 0x09,      /* u8 */
    NODE_ROW_FUSE = 0x0a,       /* u32: first fuse of an array; of the select fuses otherwise */
    NODE_OR_FUSE = 0x0e,        /* u32: first steering fuse; output column otherwise */
    NODE_CFG_FUSE = 0x12,       /* u32 */
    NODE_PAIR_FUSE = 0x16,      /* u32: control-input selection */
    NODE_ROW_WIDTH = 0x1b,      /* u8: fuses per row; number of select fuses otherwise */
    NODE_OR_WIDTH = 0x1c,       /* u8: steering fuses per product term */
    NODE_CFG_BITS = 0x1d,       /* u8 */
    NODE_MAX_TERMS = 0x1f,      /* u16 */
    NODE_SPLIT_TERMS = 0x21,    /* u8: terms in the first XOR operand */
    SEC_INIT = 9,               /* 9-byte records: first fuse, last fuse (u32), value */
    INIT_SIZE = 9,
    SEC_CONNECTIONS = 10,       /* 13-byte records, see bind.c */
    CONN_SIZE = 13
};

/* Types of node records */
enum {
    NT_COMBINATORIAL = 0x00,
    NT_REGISTER = 0x01,
    NT_ENABLE = 0x02,           /* output enable term */
    NT_PRESET = 0x03,           /* synchronous preset term */
    NT_ASYNC_PRESET = 0x05,
    NT_SYNC_RESET = 0x06,
    NT_BYPASS = 0x13,
    NT_RESET = 0x07,            /* asynchronous reset term */
    NT_ARRAY = 0x0e,
    NT_CLOCK = 0x0f,
    NT_ASYNC_REGISTER = 0x15,   /* RA8/RA10: AR + AP bypass the register */
    NT_TOGGLE = 0x1b,
    NT_LATCH = 0x1c,
    NT_CLOCK_ENABLE = 0x1f,
    NT_OBSERVE = 0x20,
    NT_CLOCK_SELECT = 0x2a,
    NT_ENABLE_SELECT = 0x2b,
    NT_BUFFER = 0x2d
};

enum { PIN_KIND_CLOCK = 5, PIN_KIND_REGISTER_FEEDBACK = 11, PIN_KIND_ENABLE = 9 };

/* Symbol kinds and flags as cupl writes them (src/shared/absdump.c) */
enum {
    KIND_PIN = 2, KIND_PIN_EXT = 5, KIND_CONST0 = 6, KIND_CONST1 = 7,
    KIND_NODE = 9, KIND_NODE_EXT = 10,
    SYMF_INPUT = 0x80, SYMF_OUTPUT = 0x40, SYMF_LOW = 0x10
};

#define MAX_PINS 255
#define MAX_COLUMNS 256             /* column pairs of a product term row */
#define NAME_SIZE 0x20

/* The devices a fuse map is taken for when neither csim nor the file names
 * one, by the number of fuses, in the order they are tried; ptd_fuse is the
 * first product term disable fuse.  The PLCC package of the GAL20V8 and the
 * GAL22V10 has 28 pins and counts them differently: its devices are for a
 * file that says so (QP28). Zero fuse counts use generated metadata. */
static const struct {
    uint32_t fuses;
    uint8_t pins;               /* only for a file with this QP field; 0: for any */
    const char *device;
    uint32_t ptd_fuse;
} k_families[] = {
    { 2600, 0, "p18p8", 0 },
    { 2624, 0, "p18g8", 0 },
    { 3136, 0, "m16v8a", 0 },
    { 3120, 0, "m16v8a", 0 },
    { 0, 0, "p18v8", 0 },
    { 0, 28, "p22rx8lcc", 0 },
    { 0, 0, "p22rx8", 0 },
    { 2617, 0, "f16v8d", 0 },
    { 3193, 0, "f20v8d", 0 },
    { 2689, 0, "f18v8zd", 0 },
    { 2696, 20, "p18cv8", 0 }, /* PAL20RSP8 has the same QF */
    { 4088, 28, "p20cg10lcc", 0 },
    { 4088, 0, "p20cg10", 0 },
    { 5838, 0, "p22cv10lcc", 0 },
    { 5873, 0, "p22cv10z", 0 },
    { 5849, 0, "p22cv10z", 0 },
    { 1671, 28, "g20xv10lcc", 0 },
    { 1631, 28, "g20xv10lcc", 0 },
    { 1671, 0, "g20xv10", 0 },
    { 1631, 0, "g20xv10", 0 },
    { 7848, 0, "p26v12", 0 },
    { 2202, 0, "g16vp8", 0 },
    { 2714, 28, "g20vp8lcc", 0 },
    { 2714, 0, "g20vp8", 0 },
    { 2226, 28, "g16v8hlcc", 0 },
    { 2226, 0, "g16v8h", 0 },
    { 2707, 28, "g20v8cplcc", 0 },
    { 2707, 28, "g20v8lcc", 0 }, /* extra option fuse cleared */
    { 2706, 28, "g20v8lcc", 0 },
    { 2706, 28, "g20v8alcc", 0 },
    { 0, 28, "g22v10cplcc", 0 },
    { 0, 28, "g22v10lcc", 0 },
    { 0, 0, "g24v10", 0 },
    { 2194, 0, "g16v8", 0 },
    { 2194, 0, "g16v8a", 0 },
    { 2195, 0, "g16v8cp", 0 },
    { 2195, 0, "g16v8", 0 },
    { 2707, 0, "g20v8cp", 0 },
    { 2707, 0, "g20v8", 0 },
    { 2706, 0, "g20v8", 0 },
    { 2706, 0, "g20v8a", 0 },    /* Atmel.dl has the simple mode only as g20v8as */
    { 0, 0, "g22v10cp", 0 },
    { 0, 0, "g22v10", 0 },
    { 0, 0, "g26cv12", 0 },
    { 14394, 28, "v750lcc", 0 },
    { 14435, 28, "v750blcc", 0 },
    { 14504, 28, "v750clcc", 0 },
    { 14504, 28, "v750cextlcc", 0 },
    { 14504, 28, "v750cppklcc", 0 },
    { 14504, 28, "v750cextppklcc", 0 },
    { 71648, 44, "v2500lcc", 0 },
    { 71745, 44, "v2500blcc", 0 },
    { 71816, 44, "v2500clcc", 0 },
    { 71816, 44, "v2500cppklcc", 0 },
    { 14394, 0, "v750", 0 },
    { 14435, 0, "v750b", 0 },
    { 14504, 0, "v750c", 0 },
    { 14504, 0, "v750cext", 0 },
    { 14504, 0, "v750cppk", 0 },
    { 14504, 0, "v750cextppk", 0 },
    { 71648, 0, "v2500", 0 },
    { 71745, 0, "v2500b", 0 },
    { 71816, 0, "v2500c", 0 },
    { 71816, 0, "v2500cppk", 0 },
    { 163164, 0, "v5000", 0 },
};

typedef struct {
    int16_t in_rec;             /* pin record of the pin as an input, -1 none */
    int16_t reg_rec;            /* pin record of the register feedback, -1 none */
    int16_t column;             /* its column pair, -1 none */
    int16_t node;               /* node record of the macrocell as programmed, -1: no output */
    int16_t array;              /* OR array of the macrocell, -1: the pin has none */
    int16_t off_enable;         /* output enable term of a macrocell that is turned off, -1 none */
    int16_t enable;             /* node records of the output enable, */
    int16_t reset;              /* reset */
    int16_t preset;             /* and preset term, -1 none */
    uint8_t observe_target;
    int16_t observe, observe_sym; /* common buried-register observation */
    int16_t bypass, bypass_sym; /* live output bypass, independent of stored Q */
    int16_t sym;                /* symbol of the pin */
    int16_t out_sym;            /* symbol the product terms drive */
    int16_t enable_sym;
    int16_t reset_sym;
    int16_t preset_sym;
    int16_t clock, clock_sym, clock_select, clock_select_sym;
    int16_t io_rec, io_sym;     /* separate physical input of an ATF output */
    int16_t stored_rec, latch_sym, buffer, buffer_sym;
    int16_t alias;              /* same flip-flop as this pin, or -1 */
    int16_t feedback;           /* independent buried register, or -1 */
    uint8_t named;              /* the name is from the .pld file */
    uint8_t low;                /* and declared active low (!name) */
    char name[NAME_SIZE];       /* P<number> unless named */
} jpin_t;

typedef struct {
    uint8_t true_col;
    uint8_t comp_col;
    uint16_t pin;
    uint8_t used;               /* some product term has the input */
    int16_t sym;
    uint8_t inverted;
    uint8_t quadrant;           /* ATV5000 regional bus, 5 for universal */
    uint8_t unknown;            /* read by a term, but carries no defined level */
} column_t;

static struct {
    uint8_t *fuses;             /* one byte per fuse */
    uint32_t nfuses;
    unsigned qp;                /* the QP field (number of pins), 0 if the file has none */
    char device[DL_ENTRY_NAME_SIZE + 1]; /* the device the file names, in lower case, "" if none */
    uint32_t ptd_fuse;          /* 0: the device has no product term disable fuses */
    int npins;
    int nsignals;              /* includes the numbered buried registers */
    int atf;                   /* 750 or 2500, zero for GAL devices */
    int pls;                   /* 155/159 shared terms, fold-back and JK storage */
    const devdecode_xv_t *gal20x; /* generated split-XOR controls, load-only */
    int ra10;                  /* asynchronous RA8/RA10 controls and pad feedback */
    int global_enable;         /* the shared OE pin controls an XOR cell */
    int hd;                    /* PALCE16V8HD latch and buffer controls */
    int vp;                    /* GAL VP8 output-buffer controls */
    int pal26;                 /* independent output/feedback and clock muxes */
    int pal20x;                 /* two two-product sums XORed into D */
    int pal20xrp;               /* two-plus-six product sums XORed into D */
    int pal22rx8;               /* one product XOR eight products per cell */
    int pal23;                  /* PAL23S8 observation and separate feedback */
    int pal32;                  /* XOR data, output bypass and dual feedback */
    int fixed_pal;             /* fixed output cells, without mode fuses */
    int ecl_latch;             /* low-enable ECL storage capability */
    const devdecode_ecl_t *ecl; /* fixed ECL model, used only during loading */
    const devdecode_latch_t *latch; /* gated fixed latches, named interface */
    int ecl_g8;                /* bypassable ECL latches with two gate banks */
    int pal22xp10;             /* combinational two-plus-six OR-XOR cells */
    int pal19;                 /* selectable input registers or latches */
    int pal18n8;               /* NAND cells with pad or raw-product feedback */
    int steering;              /* 1: exclusive routing, 2: shared sums */
    const devdecode_plane_t *plane; /* validated banks, used during loading */
    int peel;                  /* 18CV8 or the 20CG10/22CV10 macrocell */
    const devdecode_plc_t *plc; /* generated, used only while loading */
    int palg;                  /* Cypress generic macrocell */
    int pal18u8;               /* split mode banks and pin/product OE */
    int pla;                   /* Shared PLA AND/OR planes */
    int m16;                   /* M16V8: 1 simple, 2 complex, 3 registered */
    int input_storage;         /* selected input paths need their control pin */
    int power_pin;             /* input reserved by the option fuse */
    const devdecode_device_t *decoder; /* immutable, used only while loading */
    const devdecode_feedback_device_t *feedback_decoder;
    const devdecode_v8_t *v8;  /* candidate until structural admission */
    const devdecode_power_t *power; /* generated option, load-only */
    const devdecode_pal_controls_t *pal_controls; /* load-time control model */
    const devdecode_pal_sequence_t *pal_sequence;
    const devdecode_pal_async_t *pal_async;
    const devdecode_m16_t *m16_decoder;
    const devdecode_pal_v_t *pal_v_decoder;
    uint16_t row_mask[512];    /* selected sum-term rows, indexed by array */
    uint8_t gated_clock[512];  /* AND the product clock with the global pin */
    jpin_t *pins;              /* by pin number */
    column_t columns[MAX_COLUMNS];
    int ncolumns;
    int16_t unknown_sym;        /* the input of unknown columns, -1 none */
    char *pld_name;             /* the .pld file pin names were taken from, NULL none */
    int binary;                 /* POF or XEPLD image: no JEDEC text to append to */
    int v5000;
    const devdecode_v5000_t *vdecoder; /* immutable, used only while loading */
    int16_t valias[MAX_PINS + 1], varray[1024];
    struct { uint32_t first[13]; uint8_t width[13], quadrant, clock_pin; } vrows[1024];
} g_jed;

/* The GAL signature is stored MSB first. Require the matching family
 * and full image before reading it. Missing bits are not zero padding. */
void jed_signature(const char *device, eq_metadata_t *meta)
{
    unsigned start, count = 64;
    if (!strncmp(device, "g22v10", 6)) start = 5828;
    else if (!strncmp(device, "g16v8", 5) && g_jed.nfuses <= 2195) start = 2056;
    else if (!strncmp(device, "g20v8", 5) && g_jed.nfuses <= 2707) start = 2568;
    else if (!strncmp(device, "g6001", 5)) {
        start = 8222;
        count = 72;
    } else return;
    if (start + count > g_jed.nfuses) return;
    const unsigned char *bits = g_jed.fuses + start;
    for (unsigned i = 0; i < count; i += 4) {
        unsigned nibble = (bits[i]<<3) | (bits[i+1]<<2) | (bits[i+2]<<1) | bits[i+3];
        meta->signature[i/4] = "0123456789abcdef"[nibble];
    }
    meta->signature[count/4] = 0;
    meta->printable = pld_signature_text(bits, (int)count, meta->partno, sizeof(meta->partno));
}

/* What was read from <design>.pld (see "Pin names from the design file") */
#define PLD_MAX_TEXT 0x100000       /* characters of the text that are looked at */
#define PLD_MAX_LIST 64             /* entries of a pin or name list */
#define PLD_MAX_PINS 512            /* pin declarations */
#define PLD_MAX_DEFINES 256         /* names defined with $DEFINE */
#define PLD_MAX_DEFINE_NAME 63      /* characters of such a name */
#define PLD_MAX_NESTING 16          /* $IFDEF levels, $INCLUDE files inside each other */

typedef struct {
    char name[NAME_SIZE];
    uint8_t low;                /* !name */
} pld_name_t;

typedef struct {
    int number;
    pld_name_t name;
} pld_pin_t;

typedef struct pld_field {
    char name[NAME_SIZE];
    int count;
    pld_name_t *members;
    struct pld_field *next;
} pld_field_t;

typedef struct {
    char *name;
    char *value;
    int length;                 /* of the name */
    uint8_t defined;            /* 0 after $UNDEF */
} pld_define_t;

/* The text of the .pld file with the directives carried out */
static struct {
    char *text;
    size_t length;
    pld_define_t defines[PLD_MAX_DEFINES];
    int ndefines;
    int longest;                /* length of the longest defined name */
    char pending[PLD_MAX_DEFINE_NAME + 1]; /* characters not yet written: a name may start here */
    int npending;
    int nesting;                /* $IFDEF levels */
    uint8_t outer[PLD_MAX_NESTING + 1]; /* per level: the text around it is read, */
    uint8_t taken[PLD_MAX_NESTING + 1]; /* its condition holds */
    int reading;                /* the text is read (no level skips it) */
} g_pp;

static struct {
    char *file;                 /* name of the file, NULL if there is none */
    char device[DL_ENTRY_NAME_SIZE + 1]; /* its DEVICE in lower case, "" if none */
    pld_pin_t *pins;            /* pin declarations in the order of the file */
    int npins;
    pld_field_t *fields;        /* FIELD statements, sorted by name */
    int use_names;              /* the simulated device has these pin numbers */
    int interactive;            /* csim: report unusable names */
    int pin_keep_off;           /* PROPERTY ATMEL { pin_keep = off } */
} g_pld;

/* -------------------------------------------------------------------------
 * Fuses and device records
 * ------------------------------------------------------------------------- */
static int fuse(uint32_t n)
{
    return n < g_jed.nfuses ? g_jed.fuses[n] : 0;
}

/* The value of `count` fuses from `first` on, lowest fuse in bit 0 */
static unsigned fuse_bits(uint32_t first, int count)
{
    unsigned value = 0;
    for (int i = 0; i < count && i < 16; i++) {
        value |= (unsigned)fuse(first + (uint32_t)i) << i;
    }
    return value;
}

static const devdecode_pal_v_t *pal_v_named(const char *name)
{
    for (size_t i = 0; i < fusecraft_pal_v_decoder_count; i++)
        if (!strcasecmp(name, fusecraft_pal_v_decoders[i].name))
            return &fusecraft_pal_v_decoders[i];
    return NULL;
}

/* The generated gated-latch model of the named interface. */
static const devdecode_latch_t *latch_named(const char *name)
{
    for (size_t i = 0; i < fusecraft_latch_decoder_count; i++)
        if (!strcasecmp(name, fusecraft_latch_decoders[i].name))
            return &fusecraft_latch_decoders[i];
    return NULL;
}

static const devdecode_m16_t *m16_named(const char *name)
{
    for (size_t i = 0; i < fusecraft_m16_decoder_count; i++)
        if (!strcasecmp(name, fusecraft_m16_decoders[i].name))
            return &fusecraft_m16_decoders[i];
    return NULL;
}

static unsigned m16_choice(const devdecode_m16_select_t *s)
{
    unsigned value = 0;
    for (unsigned i = 0; i < s->bits; i++)
        value |= fuse(s->positions[i]) << i;
    return value;
}

static int m16_selected(const devdecode_m16_select_t *s)
{
    return s->bits && m16_choice(s) == s->value;
}

static const devdecode_m16_cell_t *m16_cell(unsigned pin)
{
    const devdecode_m16_t *d = g_jed.m16_decoder;
    for (unsigned i = 0; d && i < d->cell_count; i++)
        if (d->cells[i].pin == pin) return &d->cells[i];
    fatal_error(ERR_JEDEC_DEVICE, "missing generated M16V8 cell");
}

static const devdecode_m16_bank_t *m16_bank(unsigned pin, unsigned array)
{
    const devdecode_m16_cell_t *c = m16_cell(pin);
    const devdecode_m16_bank_t *banks[] = { &c->combinational, &c->registered, &c->enable };
    for (unsigned i = 0; i < 3; i++)
        if (banks[i]->products.rows && banks[i]->array == array) return banks[i];
    fatal_error(ERR_JEDEC_DEVICE, "missing generated M16V8 product bank");
}

static int m16_mode_matches(const devdecode_m16_t *d)
{
    for (unsigned i = 0; i < d->fixed_count; i++)
        for (uint32_t f = d->fixed[i].first; f <= d->fixed[i].last; f++)
            if (fuse(f) != d->fixed[i].value) return 0;
    for (unsigned i = 0; i < d->cell_count; i++) {
        const devdecode_m16_cell_t *c = &d->cells[i];
        if (c->allowed_output_choices &&
            !(c->allowed_output_choices & (1u << m16_choice(&c->output_active)))) return 0;
    }
    return 1;
}

/* ATV5000 product terms occupy separate regional and universal banks.
 * Keep physical row addresses while using the ordinary cell evaluator. */
enum {
    V5_NODE_CAPACITY = 1600, V5_LINK_CAPACITY = 1800,
    V5_ARRAY_CAPACITY = 1024
};

static int model_choice(devdecode_select_t selector);

static const devdecode_v5_io_t *v5000_io(unsigned pin, unsigned *role)
{
    const devdecode_v5000_t *d = g_jed.vdecoder;
    if (!d) return NULL;
    for (unsigned i = 0; i < d->io_count; i++) {
        const devdecode_v5_io_t *c = &d->io[i];
        const unsigned pins[] = {c->pin, c->primary, c->secondary, c->bus};
        for (unsigned r = 0; r < 4; r++) if (pins[r] == pin) {
            if (role) *role = r;
            return c;
        }
    }
    return NULL;
}

static const devdecode_v5_buried_t *v5000_buried(unsigned pin)
{
    const devdecode_v5000_t *d = g_jed.vdecoder;
    if (!d) return NULL;
    for (unsigned i = 0; i < d->buried_count; i++)
        if (d->buried[i].pin == pin) return &d->buried[i];
    return NULL;
}

static int v5000_quadrant(unsigned pin)
{
    const devdecode_v5_io_t *io = v5000_io(pin, NULL);
    if (io) return io->quadrant;
    const devdecode_v5_buried_t *buried = v5000_buried(pin);
    return buried ? buried->quadrant : 5;
}

static unsigned v5000_route(const devdecode_v5_io_t *cell)
{
    unsigned raw = 0;
    for (unsigned i = 0; i < 3; i++)
        raw |= fuse_bits(cell->routes[i].first, cell->routes[i].bits) << i;
    return raw;
}

static int v5000_bus_selected(const devdecode_v5_io_t *cell)
{
    return (cell->bus_modes >> v5000_route(cell)) & 1;
}

static void admit_v5000_model(void)
{
    uint64_t signature = devdecode_binding_profile(dev_header(), dev_section(DEV_SEC_PINS),
            dev_section_count(DEV_SEC_PINS), dev_section(DEV_SEC_NODES),
            dev_section_count(DEV_SEC_NODES), dev_section(SEC_CONNECTIONS),
            dev_section_count(SEC_CONNECTIONS), DEVDECODE_BINDING_COMMON);
    int named = 0;
    for (size_t i = 0; i < fusecraft_v5000_decoder_count; i++)
        if (!strcasecmp(fusecraft_v5000_decoders[i].name, g_device_name)) named = 1;
    for (size_t i = 0; i < fusecraft_v5000_decoder_count; i++) {
        const devdecode_v5000_t *d = &fusecraft_v5000_decoders[i];
        if (named && strcasecmp(d->name, g_device_name)) continue;
        if (d->fuses == g_jed.nfuses &&
            d->pins == dev_header()[HDR_PINS] &&
            (signature == d->binding || signature == d->archive_binding)) {
            g_jed.vdecoder = d;
            return;
        }
    }
    fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated ATV5000 model");
}

static const devdecode_plane_bank_t *plane_bank(const uint8_t *a);

/* The most product terms of an array: ra13p8, a PROM with 13 address
 * inputs, has the largest arrays of the libraries. */
#define MAX_ARRAY_TERMS 8192

/* Number of product terms (rows) of the array record `a` */
static int array_terms(const uint8_t *a)
{
    unsigned terms = rd16(a + NODE_MAX_TERMS);
    if (terms > MAX_ARRAY_TERMS) {
        fatal_error(ERR_BAD_LIBRARY, g_args[2]);
    }
    return (int)terms;
}

/* The ATV5000 cell view (prepare_v5000) numbers its arrays below
 * V5_ARRAY_CAPACITY; this is the index of record `a` in g_jed.vrows. */
static int v5000_array(const uint8_t *a)
{
    unsigned array = rd16(a + NODE_ARRAY);
    if (array >= V5_ARRAY_CAPACITY) {
        fatal_error(ERR_JEDEC_DEVICE, "ATV5000 array outside the cell view");
    }
    return (int)array;
}

static uint32_t array_row(const uint8_t *a, int row, int *width)
{
    *width = a[NODE_ROW_WIDTH];
    if (g_jed.v5000) {
        int array = v5000_array(a);
        if (row < 0 || row >= DEVV5_DATA_TERMS) {
            fatal_error(ERR_JEDEC_DEVICE, "ATV5000 row outside the cell view");
        }
        *width = g_jed.vrows[array].width[row];
        return g_jed.vrows[array].first[row];
    }
    const devdecode_plane_bank_t *bank = plane_bank(a);
    if (bank) {
        *width = bank->products.columns;
        return bank->products.first + (uint32_t)row * bank->stride;
    }
    if (g_jed.m16) *width = g_jed.m16_decoder->literal_columns;
    int stride = g_jed.m16 ? g_jed.m16_decoder->row_stride : a[NODE_ROW_WIDTH];
    return rd32(a + NODE_ROW_FUSE) + (uint32_t)(row * stride);
}

static int array_column(const uint8_t *a, const column_t *c, int width)
{
    if (c->true_col >= width || c->comp_col >= width) return 0;
    return !g_jed.v5000 || c->quadrant == 5 ||
           c->quadrant == g_jed.vrows[v5000_array(a)].quadrant;
}

/* Construct the selected cell view from model-derived products and routes.
 * Source library allocation limits do not limit the physical device. */
static int row_is_false(uint32_t first, int width);

static void prepare_v5000(void)
{
    admit_v5000_model();
    const devdecode_v5000_t *d = g_jed.vdecoder;
    int old_nc = dev_section_count(SEC_CONNECTIONS);
    const uint8_t *old_conn = dev_section(SEC_CONNECTIONS);
    size_t old_size = device_image_size();
    size_t size = old_size + V5_NODE_CAPACITY * DEV_NODE_REC_SIZE + V5_LINK_CAPACITY * CONN_SIZE;
    uint8_t *image = alloc_tracked(size, "ATV5000 cell view");
    memcpy(image, g_dev_rec, old_size);
    uint8_t *nodes = image + old_size;
    uint8_t *connections = nodes + V5_NODE_CAPACITY * DEV_NODE_REC_SIZE;
    wr32(image + DEV_SEC_NODES * DL_SECTION_HEADER_SIZE + 8, (uint32_t)old_size);
    wr32(image + SEC_CONNECTIONS * DL_SECTION_HEADER_SIZE + 8,
         (uint32_t)(connections - image));
    int nn = 0, nc = 0, array = 1;
    unsigned group = 1;
    /* Retain only input-latch connections from the catalog. The generated
     * control groups below use distinct group numbers. */
    for (int i = 0; i < old_nc; i++) {
        const uint8_t *c = old_conn + i * CONN_SIZE;
        int latch = c[5] == 24 || c[5] == 52;
        if (!latch && c[10]) {
            for (int j = 0; j < old_nc; j++) {
                const uint8_t *r = old_conn + j * CONN_SIZE;
                if ((r[5] == 24 || r[5] == 52) && rd16(r + 7) == rd16(c + 7)) latch = 1;
            }
        }
        if (latch) {
            if (nc >= V5_LINK_CAPACITY) fatal_error(ERR_JEDEC_DEVICE, "too many ATV5000 latch connections");
            memcpy(connections + nc++ * CONN_SIZE, c, CONN_SIZE);
            if (rd16(c + 7) >= group) group = rd16(c + 7) + 1;
        }
    }
    /* Each role's selected product set is derived from its expression. */
    for (unsigned p = 1; p <= d->signals; p++) {
        unsigned role = DEVV5_PHYSICAL;
        const devdecode_v5_io_t *io = v5000_io(p, &role);
        const devdecode_v5_buried_t *buried = v5000_buried(p);
        if (!io && !buried) continue;
        int physical = io && role == DEVV5_PHYSICAL;
        int primary = io && role == DEVV5_PRIMARY;
        int bus = io && role == DEVV5_BUS;
        unsigned quadrant = io ? io->quadrant : buried->quadrant;
        const devdecode_v5_register_t *reg = buried ? &buried->state :
                                             &io->registers[role == DEVV5_SECONDARY];
        int disabled = io && row_is_false(io->enable.first, io->enable.columns);
        if (physical && disabled) continue;
        int combinational = io && model_choice(io->routes[0]);
        int comb = buried ? model_choice(buried->mode) : bus || (physical && combinational);
        int type = comb ? NT_COMBINATORIAL : model_choice(reg->type) ? NT_REGISTER : NT_TOGGLE;
        int negative = physical && !model_choice(io->polarity);
        if (primary && !combinational && !disabled) {
            g_jed.valias[p] = (int16_t)io->pin;
            continue;
        }
        int own_array = array;
        for (int control = 0; control < (comb ? physical ? 2 : 1 : physical ? 5 : 4); control++) {
            int nt = control == 0 ? type : control == 1 && physical ? NT_ENABLE :
                     control == (physical ? 2 : 1) ? NT_CLOCK :
                     control == (physical ? 3 : 2) ? NT_RESET : NT_ASYNC_PRESET;
            if (nn + 2 > V5_NODE_CAPACITY || nc + 2 > V5_LINK_CAPACITY ||
                array >= V5_ARRAY_CAPACITY)
                fatal_error(ERR_JEDEC_DEVICE, "ATV5000 cell view exceeds its bounds");
            uint8_t *n = nodes + nn++ * DEV_NODE_REC_SIZE;
            wr16(n + NODE_ARRAY, (uint16_t)array);
            wr16(n + NODE_NUMBER, (uint16_t)p);
            n[NODE_TYPE] = (uint8_t)nt;
            n[5] = control ? 4 : negative ? 6 : 7;
            n[37] = 1;
            uint8_t *a = nodes + nn++ * DEV_NODE_REC_SIZE;
            wr16(a + NODE_ARRAY, (uint16_t)array);
            wr16(a + NODE_NUMBER, (uint16_t)p);
            a[NODE_TYPE] = NT_ARRAY;
            g_jed.varray[array] = (int16_t)(nn - 1);
            a[NODE_ROW_WIDTH] = d->row_width;
            a[26] = d->row_width;
            a[37] = 1;
            g_jed.vrows[array].quadrant = (uint8_t)quadrant;
            unsigned first[DEVV5_DATA_TERMS], width[DEVV5_DATA_TERMS], nr = 0;
            if (!control) {
                const devdecode_products_t *data = io ? io->data : buried->data;
                unsigned count = io ? io->data_count : buried->data_count;
                unsigned mask = io ? io->masks[v5000_route(io)][role] : (1u << count) - 1;
                for (unsigned k = 0; k < count; k++) if (mask & (1u << k)) {
                    if (nr == DEVV5_DATA_TERMS || data[k].rows != 1)
                        fatal_error(ERR_JEDEC_DEVICE, "invalid ATV5000 data products");
                    first[nr] = data[k].first;
                    width[nr++] = data[k].columns;
                }
                if (!nr) fatal_error(ERR_JEDEC_DEVICE, "empty ATV5000 data path");
            } else {
                const devdecode_products_t *terms = nt == NT_ENABLE ? &io->enable :
                    nt == NT_CLOCK ? &reg->clock_terms : nt == NT_RESET ? &reg->reset : &reg->preset;
                if (terms->rows != 1)
                    fatal_error(ERR_JEDEC_DEVICE, "invalid ATV5000 control products");
                first[0] = terms->first;
                width[0] = terms->columns;
                nr = 1;
                if (nt == NT_CLOCK && model_choice(reg->clock))
                    g_jed.vrows[array].clock_pin = reg->clock_pin;
                uint8_t *c = connections + nc++ * CONN_SIZE;
                wr16(c, (uint16_t)own_array); wr16(c + 2, (uint16_t)p);
                c[5] = (uint8_t)type; wr16(c + 7, (uint16_t)group);
                c += CONN_SIZE; nc++;
                wr16(c, (uint16_t)array); wr16(c + 2, (uint16_t)p);
                c[5] = (uint8_t)nt; wr16(c + 7, (uint16_t)group++); c[9] = 1;
            }
            wr16(a + NODE_MAX_TERMS, (uint16_t)nr);
            wr32(a + NODE_ROW_FUSE, first[0]);
            for (unsigned k = 0; k < nr; k++) {
                g_jed.vrows[array].first[k] = first[k];
                g_jed.vrows[array].width[k] = (uint8_t)width[k];
            }
            array++;
        }
    }
    wr16(image + DEV_SEC_NODES * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nn);
    wr16(image + SEC_CONNECTIONS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nc);
    uint8_t *h = image + (dev_header() - g_dev_rec);
    wr16(h + HDR_ARRAYS, (uint16_t)array);
    h[0x2e] = 4; h[0x2f] = 0; h[0x30] = 0; h[0x31] = 1;
    use_device_image(image, size);
}

/* The PLC V8 cells have four modes. PLC18V8Z adds shared register
 * controls and feeds back Q rather than the Q-bar of PLC16V8/PLC20V8.
 * Build the hardware view independently of the selected compiler mode. */
enum {
    PLC_GLOBAL_OE_ROLE = 0x11, /* active-low physical enable */
    CELL_NODE_CAPACITY = 50, CELL_LINK_CAPACITY = 64
};

static uint8_t *cell_node(uint8_t *nodes, int *count, unsigned array,
                        unsigned pin, unsigned type)
{
    if (*count >= CELL_NODE_CAPACITY)
        fatal_error(ERR_JEDEC_DEVICE, "too many macrocell nodes");
    uint8_t *n = nodes + (*count)++ * DEV_NODE_REC_SIZE;
    wr16(n, (uint16_t)array);
    wr16(n + NODE_NUMBER, (uint16_t)pin);
    n[NODE_TYPE] = (uint8_t)type;
    n[5] = 4;
    return n;
}

static void cell_array(uint8_t *nodes, int *count, unsigned array,
                      unsigned pin, unsigned first, unsigned rows, unsigned width)
{
    uint8_t *n = cell_node(nodes, count, array, pin, NT_ARRAY);
    wr32(n + NODE_ROW_FUSE, first);
    n[NODE_ROW_WIDTH] = n[26] = (uint8_t)width;
    wr16(n + NODE_MAX_TERMS, (uint16_t)rows);
}

static void cell_link(uint8_t *links, int *count, unsigned array,
                     unsigned pin, unsigned type, unsigned target,
                     unsigned other, unsigned role, int physical)
{
    if (*count + 2 > CELL_LINK_CAPACITY)
        fatal_error(ERR_JEDEC_DEVICE, "too many macrocell connections");
    unsigned group = (unsigned)*count / 2 + 1;
    uint8_t *c = links + *count * CONN_SIZE;
    wr16(c, (uint16_t)array); wr16(c + 2, (uint16_t)pin);
    c[5] = (uint8_t)type; wr16(c + 7, (uint16_t)group);
    c += CONN_SIZE;
    wr16(c, (uint16_t)target); wr16(c + 2, (uint16_t)other);
    c[5] = (uint8_t)role; wr16(c + 7, (uint16_t)group);
    c[9] = 1; c[10] = (uint8_t)physical;
    *count += 2;
}

static int model_choice(devdecode_select_t selector);

static const devdecode_plc_cell_t *plc_cell(unsigned pin)
{
    if (g_jed.plc)
        for (unsigned i = 0; i < g_jed.plc->cell_count; i++)
            if (g_jed.plc->cells[i].pin == pin) return &g_jed.plc->cells[i];
    return NULL;
}

static unsigned plc_mode(const devdecode_plc_cell_t *cell)
{
    unsigned value = fuse_bits(cell->mode.first, cell->mode.bits);
    for (unsigned i = 0; i < 4; i++)
        if (cell->modes[i] == value) return i;
    fatal_error(ERR_JEDEC_FILE, "PLC cell mode is absent from the device model");
}

static void prepare_plc(void)
{
    const devdecode_plc_t *d = g_jed.plc;
    unsigned npins = d->pins, preset_array = 2 * d->cell_count + 1;
    unsigned reset_array = preset_array + 1;
    size_t old_size = device_image_size();
    size_t size = old_size + npins * DEV_PIN_REC_SIZE +
                  CELL_NODE_CAPACITY * DEV_NODE_REC_SIZE + CELL_LINK_CAPACITY * CONN_SIZE;
    uint8_t *image = alloc_tracked(size, "PLC V8 cell view");
    memcpy(image, g_dev_rec, old_size);
    uint8_t *pins = image + old_size;
    uint8_t *nodes = pins + npins * DEV_PIN_REC_SIZE;
    uint8_t *links = nodes + CELL_NODE_CAPACITY * DEV_NODE_REC_SIZE;
    const int sections[] = {DEV_SEC_PINS, DEV_SEC_NODES, SEC_CONNECTIONS};
    uint8_t *records[] = {pins, nodes, links};
    for (int i = 0; i < 3; i++)
        wr32(image + sections[i] * DL_SECTION_HEADER_SIZE + 8, (uint32_t)(records[i] - image));
    int global = model_choice(d->controls), nn = 0, nc = 0, registered = 0;
    for (unsigned p = 1; p <= npins; p++) {
        uint8_t *r = pins + (p - 1) * DEV_PIN_REC_SIZE;
        wr16(r, (uint16_t)p); wr16(r + PIN_NUMBER, (uint16_t)p);
        for (unsigned i = 0; i < d->route_count; i++)
            if (d->routes[i].pin == p) {
                r[PIN_TRUE_COL] = d->routes[i].high;
                r[PIN_COMP_COL] = d->routes[i].low;
            }
        if (p == d->clock && global) r[PIN_KIND] = PIN_KIND_CLOCK;
        if (p == d->enable && global) r[PIN_KIND] = PIN_KIND_ENABLE;
        if (p == d->ground || p == d->supply) r[PIN_KIND] = p == d->ground ? 2 : 3;
        const devdecode_plc_cell_t *cell = plc_cell(p);
        if (cell) {
            unsigned mode = plc_mode(cell);
            r[PIN_KIND] = mode == DEVDECODE_PLC_REGISTERED ? PIN_KIND_REGISTER_FEEDBACK :
                          mode == DEVDECODE_PLC_INPUT ? 0 : 7;
            r[6] = mode == DEVDECODE_PLC_REGISTERED ? NT_REGISTER : NT_COMBINATORIAL;
        }
    }
    for (unsigned mc = 0; mc < d->cell_count; mc++) {
        const devdecode_plc_cell_t *c = &d->cells[mc];
        unsigned pin = c->pin, array = 2 + 2 * mc, mode = plc_mode(c);
        if (mode == DEVDECODE_PLC_INPUT) continue;
        if (mode == DEVDECODE_PLC_REGISTERED && !global)
            fatal_error(ERR_JEDEC_FILE, "PLC V8 registered mode requires the clock/enable configuration");
        unsigned type = mode == DEVDECODE_PLC_REGISTERED ? NT_REGISTER : NT_COMBINATORIAL;
        cell_array(nodes, &nn, array, pin, c->sum.first, c->sum.rows, c->sum.columns);
        uint8_t *n = cell_node(nodes, &nn, array, pin, type);
        n[5] = model_choice(c->polarity) ? 7 : 6;
        n[6] = mode == DEVDECODE_PLC_REGISTERED && (c->feedback_inverted ^ c->output_inverted);
        n[37] = 1;
        wr16(n + NODE_SEL_VALUE, (uint16_t)fuse_bits(c->polarity.first, c->polarity.bits));
        wr32(n + NODE_ROW_FUSE, c->polarity.first);
        n[NODE_ROW_WIDTH] = c->polarity.bits;
        if (mode == DEVDECODE_PLC_BIDIRECTIONAL) {
            cell_array(nodes, &nn, array - 1, pin, c->enable.first, c->enable.rows, c->enable.columns);
            cell_node(nodes, &nn, array - 1, pin, NT_ENABLE);
            cell_link(links, &nc, array, pin, type, array - 1, pin, NT_ENABLE, 0);
        } else if (mode == DEVDECODE_PLC_REGISTERED) {
            registered = 1;
            cell_link(links, &nc, array, pin, type, d->clock, d->clock, NT_CLOCK, 1);
            cell_link(links, &nc, array, pin, type, d->enable, d->enable, PLC_GLOBAL_OE_ROLE, 1);
            if (d->preset.rows) {
                cell_node(nodes, &nn, preset_array, pin, NT_PRESET);
                cell_link(links, &nc, array, pin, type, preset_array, pin, NT_PRESET, 0);
            }
            if (d->reset.rows) {
                cell_node(nodes, &nn, reset_array, pin, NT_RESET);
                cell_link(links, &nc, array, pin, type, reset_array, pin, NT_RESET, 0);
            }
        }
    }
    if (registered && d->preset.rows)
        cell_array(nodes, &nn, preset_array, 0, d->preset.first, d->preset.rows, d->preset.columns);
    if (registered && d->reset.rows)
        cell_array(nodes, &nn, reset_array, 0, d->reset.first, d->reset.rows, d->reset.columns);
    wr16(image + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)npins);
    wr16(image + DEV_SEC_NODES * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nn);
    wr16(image + SEC_CONNECTIONS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nc);
    uint8_t *h = image + (dev_header() - g_dev_rec);
    wr16(h + HDR_ARRAYS, (uint16_t)(reset_array + 1));
    h[0x2e] = d->enable_active ? 4 : 0;
    h[0x2f] = 2; h[0x30] = 0; h[0x31] = 1;
    use_device_image(image, size);
}

static int atf_family(void)
{
    uint32_t count = rd32(dev_header() + HDR_FUSES);
    for (size_t i = 0; i < fusecraft_decoder_count; i++)
        if (fusecraft_decoders[i].fuses == count)
            return fusecraft_decoders[i].family;
    return 0;
}

static int atf_option_fuse(uint32_t count, uint32_t first)
{
    for (size_t i = 0; i < fusecraft_decoder_count; i++) {
        const devdecode_device_t *d = &fusecraft_decoders[i];
        if (d->fuses == count &&
            ((d->power_down.bits && first == d->power_down.first) ||
             (d->keeper.bits && first == d->keeper.first)))
            return 1;
    }
    return 0;
}

static void admit_atf_model(void)
{
    int family = atf_family();
    if (!family) return;
    uint64_t binding = devdecode_binding(dev_header(), dev_section(DEV_SEC_PINS),
            dev_section_count(DEV_SEC_PINS), dev_section(DEV_SEC_NODES),
            dev_section_count(DEV_SEC_NODES), dev_section(SEC_CONNECTIONS),
            dev_section_count(SEC_CONNECTIONS));
    int named = 0;
    for (size_t i = 0; i < fusecraft_decoder_count; i++)
        if (!strcasecmp(fusecraft_decoders[i].name, g_device_name)) named = 1;
    for (size_t i = 0; i < fusecraft_decoder_count; i++) {
        const devdecode_device_t *d = &fusecraft_decoders[i];
        if (d->family != family) continue;
        if (named && strcasecmp(d->name, g_device_name)) continue;
        if (d->power_down.first != UINT32_MAX &&
            fuse_bits(d->power_down.first, d->power_down.bits) != d->power_option) continue;
        if (d->keeper.first != UINT32_MAX &&
            fuse_bits(d->keeper.first, d->keeper.bits) != d->keeper_option) continue;
        if (d->fuses == rd32(dev_header() + HDR_FUSES) && d->pins == dev_header()[HDR_PINS] &&
            d->binding == binding) {
            g_jed.decoder = d;
            return;
        }
    }
    fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated ATF model");
}

static void admit_feedback_model(void)
{
    uint32_t count = rd32(dev_header() + HDR_FUSES);
    int family = 0, named = 0;
    for (size_t i = 0; i < fusecraft_feedback_decoder_count; i++) {
        const devdecode_feedback_device_t *d = &fusecraft_feedback_decoders[i];
        if (d->fuses == count) family = 1;
        if (!strcasecmp(d->name, g_device_name)) named = 1;
    }
    if (!family || g_jed.steering) return;
    uint64_t binding = devdecode_binding_profile(dev_header(),
            dev_section(DEV_SEC_PINS), dev_section_count(DEV_SEC_PINS),
            dev_section(DEV_SEC_NODES), dev_section_count(DEV_SEC_NODES),
            dev_section(SEC_CONNECTIONS), dev_section_count(SEC_CONNECTIONS),
            DEVDECODE_BINDING_COMMON);
    for (size_t i = 0; i < fusecraft_feedback_decoder_count; i++) {
        const devdecode_feedback_device_t *d = &fusecraft_feedback_decoders[i];
        if (named && strcasecmp(d->name, g_device_name)) continue;
        if (d->fuses == count && d->pins == dev_header()[HDR_PINS] &&
            d->binding == binding) {
            g_jed.feedback_decoder = d;
            return;
        }
    }
    fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated feedback model");
}

static int model_choice(devdecode_select_t selector)
{
    return selector.first != UINT32_MAX &&
           fuse_bits(selector.first, selector.bits) == selector.value;
}

static const devdecode_generic_t *generic_named(const char *name)
{
    for (size_t i = 0; i < fusecraft_generic_decoder_count; i++)
        if (!strcasecmp(fusecraft_generic_decoders[i].name, name))
            return &fusecraft_generic_decoders[i];
    return NULL;
}

static const devdecode_power_t *generic_power(uint32_t fuses, unsigned pins)
{
    for (size_t i = 0; i < fusecraft_generic_decoder_count; i++) {
        const devdecode_generic_t *d = &fusecraft_generic_decoders[i];
        if (d->fuses == fuses && d->pins == pins && d->power.option.first != UINT32_MAX)
            return &d->power;
    }
    return NULL;
}

static int family_fuses_match(size_t index, uint32_t fuses, int map)
{
    if (k_families[index].fuses) return k_families[index].fuses == fuses;
    const devdecode_generic_t *d = generic_named(k_families[index].device);
    if (!d) return 0;
    if (fuses == d->fuses || (d->signature_first && fuses == d->signature_first)) return 1;
    const devdecode_power_t *power = map ? generic_power(fuses, d->pins) : NULL;
    return power && power->option.first == d->fuses && fuses == d->fuses + 1 &&
           !model_choice(power->option);
}

static const devdecode_v8_t *v8_named(const char *name)
{
    for (size_t i = 0; i < fusecraft_v8_decoder_count; i++)
        if (!strcasecmp(fusecraft_v8_decoders[i].name, name))
            return &fusecraft_v8_decoders[i];
    return NULL;
}

static const devdecode_v8_route_t *v8_route(const devdecode_v8_t *d, unsigned pin)
{
    for (unsigned i = 0; i < d->route_count; i++)
        if (d->routes[i].pin == pin) return &d->routes[i];
    return NULL;
}

static int v8_buffered(void)
{
    return g_jed.v8 && g_jed.v8->cell_count &&
           g_jed.v8->cells[0].buffer.first != UINT32_MAX;
}

static int v8_latched(void)
{
    return g_jed.v8 && g_jed.v8->route_count &&
           g_jed.v8->routes[0].latch_bypass.first != UINT32_MAX;
}

/* Can product row `row` of a V8 array ever be true? Not if its product
 * term disable fuse turns it off, or if it connects both the true and the
 * complement column of one of the array inputs of the mode. */
static int v8_row_live(const devdecode_v8_t *d, devdecode_products_t terms, unsigned row)
{
    uint32_t first = terms.first + row * (uint32_t)terms.columns;
    if (d->product_enable.first != UINT32_MAX && terms.columns &&
        fuse(d->product_enable.first + first / terms.columns) != d->product_enable.value)
        return 0;
    for (unsigned i = 0; i < d->route_count; i++) {
        const devdecode_v8_route_t *r = &d->routes[i];
        if (r->high < terms.columns && r->low < terms.columns &&
            !fuse(first + r->high) && !fuse(first + r->low))
            return 0;
    }
    return 1;
}

/* The documented simple-mode center outputs use AC1=0. With AC1=1 the
 * output is off and the pin has no array column, so a cell whose product
 * rows are all false is an undriven pin; what such a cell does with live
 * product rows has not been established. */
static int v8_unresolved_input(void)
{
    const devdecode_v8_t *d = g_jed.v8;
    if (!d || d->mode != DEVDECODE_V8_SIMPLE) return 0;
    for (unsigned i = 0; i < d->cell_count; i++) {
        const devdecode_v8_cell_t *c = &d->cells[i];
        if (!c->unresolved_input || model_choice(c->simple_output)) continue;
        for (unsigned r = 0; r < c->registered_terms.rows; r++)
            if (v8_row_live(d, c->registered_terms, r)) return 1;
    }
    return 0;
}

static unsigned v8_interface_pins(const devdecode_v8_t *d, uint8_t *pins)
{
    unsigned count = dev_section_count(DEV_SEC_PINS);
    memcpy(pins, dev_section(DEV_SEC_PINS), count * DEV_PIN_REC_SIZE);
    /* These two DIP interfaces misplaced the reserved control. Match
     * both complete input roles before applying the established repair. */
    unsigned misplaced = !strcmp(d->name, "g20v8cpms") ? 3 :
                         !strcmp(d->name, "g20v8cps") ? 23 : 0;
    if (misplaced && d->power.pin) {
        const devdecode_v8_route_t *route = v8_route(d, misplaced);
        uint8_t *old = NULL, *control = NULL;
        for (unsigned i = 0; i < count; i++) {
            uint8_t *p = pins + i * DEV_PIN_REC_SIZE;
            if (rd16(p + PIN_NUMBER) == misplaced) old = p;
            if (rd16(p + PIN_NUMBER) == d->power.pin) control = p;
        }
        if (route && old && control && old[4] == 40 && old[5] == PIN_KIND_POWER_DOWN &&
            !old[6] && !old[7] && !old[8] && !control[4] && !control[5] && !control[6] &&
            control[7] == d->power.high && control[8] == d->power.low) {
            old[4] = old[5] = 0; old[7] = route->high; old[8] = route->low;
            control[4] = 40; control[5] = PIN_KIND_POWER_DOWN; control[7] = control[8] = 0;
        }
    }
    unsigned emitted = 0;
    for (unsigned i = 0; i < count; i++) {
        uint8_t p[DEV_PIN_REC_SIZE];
        memcpy(p, pins + i * DEV_PIN_REC_SIZE, sizeof(p));
        unsigned number = rd16(p + PIN_NUMBER);
        int simple_feedback = 0;
        if (d->mode == DEVDECODE_V8_SIMPLE && v8_route(d, number))
            for (unsigned c = 0; c < d->cell_count; c++)
                if (d->cells[c].pin == number) simple_feedback = 1;
        if (!p[4] && p[5] == 19) p[0] = p[1] = 0;
        if (simple_feedback && !p[4] && !p[5]) {
            for (unsigned c = 0; c < d->cell_count; c++) {
                if (d->cells[c].pin != number || !v8_route(d, number)) continue;
                /* The input write belongs to the compiler. Simple-mode
                 * outputs always drive the pad, so both views read it. */
                if (p[10] == 1 && p[11] == 1 &&
                    rd32(p + 12) == d->cells[c].simple_output.first) {
                    p[5] = 7;
                    memset(p + 10, 0, 6);
                } else if (!p[11]) {
                    uint8_t feedback[DEV_PIN_REC_SIZE];
                    memcpy(feedback, p, sizeof(feedback)); feedback[5] = 7;
                    for (unsigned j = 0; j < count; j++) {
                        if (!memcmp(feedback, pins + j * DEV_PIN_REC_SIZE, sizeof(feedback))) {
                            p[5] = 7;
                            break;
                        }
                    }
                }
            }
        }
        int duplicate = 0;
        if (simple_feedback && !p[4] && p[5] == 7) {
            for (unsigned j = 0; j < emitted; j++)
                if (!memcmp(p, pins + j * DEV_PIN_REC_SIZE, sizeof(p))) duplicate = 1;
        }
        if (!duplicate) memcpy(pins + emitted++ * DEV_PIN_REC_SIZE, p, sizeof(p));
    }
    return emitted;
}

static void admit_v8_model(void)
{
    unsigned fuses = rd32(dev_header() + HDR_FUSES);
    int known = 0;
    for (size_t i = 0; i < fusecraft_v8_decoder_count; i++)
        if (fusecraft_v8_decoders[i].fuses == fuses) known = 1;
    if (!known && !g_jed.v8) return;
    const devdecode_v8_t *named = v8_named(g_device_name);
    uint8_t *pins = alloc_tracked(dev_section_count(DEV_SEC_PINS) * DEV_PIN_REC_SIZE,
                                 "V8 interface admission");
    unsigned nlinks = dev_section_count(SEC_CONNECTIONS);
    size_t link_size = nlinks * CONN_SIZE;
    uint8_t *links = alloc_tracked(link_size, "V8 interface connections");
    memcpy(links, dev_section(SEC_CONNECTIONS), link_size);
    /* This registered view numbered the same ordered groups from one.
     * Binding compares group equality, never its absolute identifier. */
    if (!strcasecmp(g_device_name, "g20vp8ms") && nlinks == 34) {
        int shifted = 1;
        for (unsigned i = 0; i < nlinks; i++) {
            unsigned expected = i < 9 ? 1 : i < 18 ? 2 : 3 + (i - 18) / 2;
            if (rd16(links + i * CONN_SIZE + 7) != expected) shifted = 0;
        }
        if (shifted)
            for (unsigned i = 0; i < nlinks; i++) {
                uint8_t *group = links + i * CONN_SIZE + 7;
                wr16(group, (uint16_t)(rd16(group) - 1));
            }
    }
    for (size_t i = 0; i < fusecraft_v8_decoder_count; i++) {
        const devdecode_v8_t *d = &fusecraft_v8_decoders[i];
        if ((named && named != d) || d->fuses != fuses || d->pins != dev_header()[HDR_PINS] ||
            (d->power.option.first != UINT32_MAX && !model_choice(d->power.option)))
            continue;
        unsigned count = v8_interface_pins(d, pins);
        uint64_t binding = devdecode_binding_profile(dev_header(), pins, count,
            dev_section(DEV_SEC_NODES), dev_section_count(DEV_SEC_NODES),
            links, nlinks, DEVDECODE_BINDING_COMMON);
        if (d->binding != binding) continue;
        if (!model_choice(d->mode_select)) fatal_error(ERR_JEDEC_MODE, g_device_name);
        size_t old_size = device_image_size(), pin_size = count * DEV_PIN_REC_SIZE;
        uint8_t *image = alloc_tracked(old_size + pin_size + link_size, "V8 interface view");
        memcpy(image, g_dev_rec, old_size);
        memcpy(image + old_size, pins, pin_size);
        memcpy(image + old_size + pin_size, links, link_size);
        wr32(image + SEC_CONNECTIONS * DL_SECTION_HEADER_SIZE + 8, (uint32_t)(old_size + pin_size));
        wr32(image + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 8, (uint32_t)old_size);
        wr16(image + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)count);
        use_device_image(image, old_size + pin_size + link_size);
        free_tracked(pins);
        free_tracked(links);
        g_jed.v8 = d;
        if (v8_unresolved_input())
            fatal_error(ERR_JEDEC_DEVICE, "VP8 simple-mode center AC1=1 with product terms is not supported");
        g_jed.vp = v8_buffered() && !v8_latched();
        g_jed.ptd_fuse = d->product_enable.first;
        g_jed.power = d->power.option.first == UINT32_MAX ? NULL : &d->power;
        return;
    }
    fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated V8 model");
}

static int pal_n8_pin_order(const void *left, const void *right)
{
    const uint8_t *a = left, *b = right;
    int pin = (int)rd16(a + PIN_NUMBER) - (int)rd16(b + PIN_NUMBER);
    return pin ? pin : (int)a[PIN_EXTENSION] - (int)b[PIN_EXTENSION];
}

static void admit_pal_controls(void)
{
    unsigned family = g_jed.palg ? DEVDECODE_PAL_G :
                      g_jed.pal18n8 ? DEVDECODE_PAL_N8 :
                      g_jed.pal18u8 || (rd32(dev_header() + HDR_FUSES) == 2600 &&
                          !strcasecmp(g_device_name, "p18p8")) ? DEVDECODE_PAL_PU :
                      rd32(dev_header() + HDR_FUSES) == 7848 ? DEVDECODE_PAL26 : 0;
    if (!family) return;
    const uint8_t *pins = dev_section(DEV_SEC_PINS);
    unsigned count = (unsigned)dev_section_count(DEV_SEC_PINS);
    if (family == DEVDECODE_PAL_N8) {
        /* N8 has no connection groups. Its line IDs are compiler storage,
         * while physical pin and extension identify the signal view. */
        uint8_t *ordered = alloc_tracked((size_t)count * DEV_PIN_REC_SIZE, "PAL N8 pin binding");
        memcpy(ordered, pins, (size_t)count * DEV_PIN_REC_SIZE);
        for (unsigned i = 0; i < count; i++) {
            uint8_t *r = ordered + i * DEV_PIN_REC_SIZE;
            wr16(r, rd16(r + PIN_NUMBER));
        }
        qsort(ordered, count, DEV_PIN_REC_SIZE, pal_n8_pin_order);
        pins = ordered;
    }
    uint8_t header[152];
    memcpy(header, dev_header(), sizeof(header));
    if (family == DEVDECODE_PAL_PU) header[9] = 0;
    uint64_t binding = devdecode_binding_profile(header, pins,
            dev_section_count(DEV_SEC_PINS), dev_section(DEV_SEC_NODES),
            dev_section_count(DEV_SEC_NODES), dev_section(SEC_CONNECTIONS),
            dev_section_count(SEC_CONNECTIONS), DEVDECODE_BINDING_COMMON);
    int named = 0;
    for (size_t i = 0; i < fusecraft_pal_control_count; i++)
        if (!strcasecmp(fusecraft_pal_controls[i].name, g_device_name)) named = 1;
    for (size_t i = 0; i < fusecraft_pal_control_count; i++) {
        const devdecode_pal_controls_t *d = &fusecraft_pal_controls[i];
        if (d->family != family || (named && strcasecmp(d->name, g_device_name))) continue;
        if (d->fuses == rd32(dev_header() + HDR_FUSES) && d->pins == dev_header()[HDR_PINS] &&
            d->binding == binding) {
            g_jed.pal_controls = d;
            return;
        }
    }
    fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated PAL control model");
}

static void admit_pal_sequence(void)
{
    if (!g_jed.pal23) return;
    uint64_t binding = devdecode_binding_profile(dev_header(), dev_section(DEV_SEC_PINS),
            dev_section_count(DEV_SEC_PINS), dev_section(DEV_SEC_NODES),
            dev_section_count(DEV_SEC_NODES), dev_section(SEC_CONNECTIONS),
            dev_section_count(SEC_CONNECTIONS), DEVDECODE_BINDING_COMMON);
    for (size_t i = 0; i < fusecraft_pal_sequence_count; i++) {
        const devdecode_pal_sequence_t *d = &fusecraft_pal_sequences[i];
        if (!strcasecmp(d->name, g_device_name) && d->binding == binding &&
            d->fuses == rd32(dev_header() + HDR_FUSES) && d->pins == dev_header()[HDR_PINS]) {
            g_jed.pal_sequence = d;
            return;
        }
    }
    fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated PAL storage model");
}

static void admit_latch_model(void)
{
    const devdecode_latch_t *d = g_jed.latch;
    if (!d) return;
    uint64_t binding = devdecode_binding_profile(dev_header(), dev_section(DEV_SEC_PINS),
            dev_section_count(DEV_SEC_PINS), dev_section(DEV_SEC_NODES),
            dev_section_count(DEV_SEC_NODES), dev_section(SEC_CONNECTIONS),
            dev_section_count(SEC_CONNECTIONS), DEVDECODE_BINDING_COMMON);
    if (d->binding != binding)
        fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated latch model");
}

static void admit_pal_v_model(void)
{
    const devdecode_pal_v_t *d = g_jed.pal_v_decoder;
    if (!d) return;
    uint64_t binding = devdecode_binding_profile(dev_header(), dev_section(DEV_SEC_PINS),
            dev_section_count(DEV_SEC_PINS), dev_section(DEV_SEC_NODES),
            dev_section_count(DEV_SEC_NODES), dev_section(SEC_CONNECTIONS),
            dev_section_count(SEC_CONNECTIONS), DEVDECODE_BINDING_COMMON);
    if (d->binding != binding || d->fuses != rd32(dev_header() + HDR_FUSES) ||
        d->pins != dev_header()[HDR_PINS])
        fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated PAL V model");
}

static void admit_m16_model(void)
{
    if (!g_jed.m16) return;
    const devdecode_m16_t *d = m16_named(g_device_name);
    uint64_t binding = devdecode_binding_profile(dev_header(), dev_section(DEV_SEC_PINS),
            dev_section_count(DEV_SEC_PINS), dev_section(DEV_SEC_NODES),
            dev_section_count(DEV_SEC_NODES), dev_section(SEC_CONNECTIONS),
            dev_section_count(SEC_CONNECTIONS), DEVDECODE_BINDING_COMMON);
    if (!d || d->binding != binding || d->fuses != rd32(dev_header() + HDR_FUSES) ||
        d->pins != dev_header()[HDR_PINS])
        fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated M16V8 model");
    g_jed.m16_decoder = d;
}

static void admit_pal_async(void)
{
    if (!g_jed.pal32 && !g_jed.ra10) return;
    unsigned count = (unsigned)dev_section_count(DEV_SEC_PINS);
    uint8_t *pins = alloc_tracked((size_t)count * DEV_PIN_REC_SIZE, "PAL storage pin binding");
    memcpy(pins, dev_section(DEV_SEC_PINS), (size_t)count * DEV_PIN_REC_SIZE);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *r = pins + i * DEV_PIN_REC_SIZE;
        if (!r[PIN_EXTENSION] && r[PIN_KIND] == 19) wr16(r, 0);
        /* This package's old dedicated inputs use the clock-input class.
         * Its registers instead receive their own product-term clocks.
         * The full signature still checks every other field in the row. */
        if (!strcasecmp(g_device_name, "p20ra10slcc") && !r[PIN_EXTENSION] && r[PIN_KIND] == 12)
            r[PIN_KIND] = 22;
    }
    uint8_t header[152];
    memcpy(header, dev_header(), sizeof(header));
    header[9] = 0; /* Inactive PROM address width, not part of the pin count. */
    uint64_t binding = devdecode_binding_profile(header, pins, count,
            dev_section(DEV_SEC_NODES), dev_section_count(DEV_SEC_NODES),
            dev_section(SEC_CONNECTIONS), dev_section_count(SEC_CONNECTIONS), DEVDECODE_BINDING_COMMON);
    for (size_t i = 0; i < fusecraft_pal_async_count; i++) {
        const devdecode_pal_async_t *d = &fusecraft_pal_async[i];
        if (!strcasecmp(d->name, g_device_name) && d->binding == binding &&
            d->fuses == rd32(dev_header() + HDR_FUSES) && d->pins == dev_header()[HDR_PINS]) {
            g_jed.pal_async = d;
            free_tracked(pins);
            return;
        }
    }
    fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated PAL asynchronous model");
}

static const devdecode_pal_async_cell_t *pal_async_cell(unsigned pin)
{
    const devdecode_pal_async_t *d = g_jed.pal_async;
    if (d)
        for (unsigned i = 0; i < d->cell_count; i++)
            if (d->cells[i].pin == pin) return &d->cells[i];
    return NULL;
}

static const devdecode_pal_sequence_cell_t *pal_sequence_cell(unsigned pin)
{
    const devdecode_pal_sequence_t *d = g_jed.pal_sequence;
    if (d)
        for (unsigned i = 0; i < d->cell_count; i++)
            if (d->cells[i].pin == pin) return &d->cells[i];
    return NULL;
}

static const devdecode_pal_cell_t *pal_control(unsigned pin)
{
    const devdecode_pal_controls_t *d = g_jed.pal_controls;
    if (!d) return NULL;
    for (unsigned i = 0; i < d->cell_count; i++)
        if (pin == d->cells[i].pin || pin == d->pins + 1u + i) return &d->cells[i];
    return NULL;
}

static unsigned pal_feedback(const devdecode_pal_cell_t *cell)
{
    if (!cell) fatal_error(ERR_JEDEC_DEVICE, "missing generated PAL control cell");
    unsigned index = 2u * (unsigned)model_choice(cell->registered) +
                     (unsigned)model_choice(cell->feedback);
    return cell->feedback_paths[index];
}

static unsigned pal_clock(const devdecode_pal_cell_t *cell)
{
    if (!cell) fatal_error(ERR_JEDEC_DEVICE, "missing generated PAL clock cell");
    return cell->clock_pins[model_choice(cell->clock)];
}

static void admit_plc_model(void)
{
    unsigned fuses = rd32(dev_header() + HDR_FUSES), nnodes = dev_section_count(DEV_SEC_NODES);
    const devdecode_plc_t *named = NULL;
    int known = 0;
    for (size_t i = 0; i < fusecraft_plc_decoder_count; i++) {
        const devdecode_plc_t *d = &fusecraft_plc_decoders[i];
        if (!strcasecmp(d->name, g_device_name)) named = d;
        if (d->fuses == fuses) known = 1;
    }
    if (!known && !named) return;
    uint8_t *nodes = alloc_tracked(nnodes * DEV_NODE_REC_SIZE, "PLC interface admission");
    for (size_t i = 0; i < fusecraft_plc_decoder_count; i++) {
        const devdecode_plc_t *d = &fusecraft_plc_decoders[i];
        if ((named && named != d) || d->fuses != fuses || d->pins != dev_header()[HDR_PINS]) continue;
        uint8_t header[152];
        memcpy(header, dev_header(), sizeof(header));
        memcpy(nodes, dev_section(DEV_SEC_NODES), nnodes * DEV_NODE_REC_SIZE);
        if (d->reset.rows && d->combinational_view) {
            /* The reconstructed hardware initializes all output registers.
             * Older combinational views omitted these attributes. */
            if (!header[47] && !header[49]) { header[47] = 2; header[49] = 1; }
        }
        if (d->reset.rows && d->combinational_view)
            for (unsigned n = 0; n < nnodes; n++) {
                uint8_t *record = nodes + n * DEV_NODE_REC_SIZE;
                if (record[NODE_TYPE] != NT_ENABLE || record[NODE_ROW_WIDTH] != 1) continue;
                for (unsigned c = 0; c < d->cell_count; c++) {
                    const devdecode_plc_cell_t *cell = &d->cells[c];
                    unsigned first = cell->mode.first + (c == 1);
                    if (rd16(record + NODE_NUMBER) == cell->pin &&
                        rd32(record + NODE_ROW_FUSE) == first) {
                        /* Redundant combinational-mode compiler writes;
                         * OE is evaluated from its own product array. */
                        wr32(record + NODE_ROW_FUSE, 0);
                        record[NODE_ROW_WIDTH] = 0;
                    }
                }
            }
        uint64_t actual = devdecode_binding_profile(header,
            dev_section(DEV_SEC_PINS), dev_section_count(DEV_SEC_PINS), nodes, nnodes,
            dev_section(SEC_CONNECTIONS), dev_section_count(SEC_CONNECTIONS), DEVDECODE_BINDING_COMMON);
        if (actual != d->binding) continue;
        free_tracked(nodes);
        g_jed.plc = d;
        return;
    }
    fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated PLC model");
}

static const devdecode_xv_t *xv_candidate(const char *name)
{
    const devdecode_xv_t *shape = NULL;
    for (size_t i = 0; i < fusecraft_xv_decoder_count; i++) {
        const devdecode_xv_t *d = &fusecraft_xv_decoders[i];
        if (!strcasecmp(d->name, name)) return d;
        if (d->fuses == rd32(dev_header() + HDR_FUSES) && d->pins == dev_header()[HDR_PINS] &&
            model_choice(d->routing)) shape = d;
    }
    return shape;
}

static void admit_xv_model(void)
{
    if (!g_jed.gal20x) return;
    uint64_t actual = devdecode_binding_profile(dev_header(),
        dev_section(DEV_SEC_PINS), dev_section_count(DEV_SEC_PINS),
        dev_section(DEV_SEC_NODES), dev_section_count(DEV_SEC_NODES),
        dev_section(SEC_CONNECTIONS), dev_section_count(SEC_CONNECTIONS), DEVDECODE_BINDING_COMMON);
    const devdecode_xv_t *d = g_jed.gal20x;
    if (d->fuses != rd32(dev_header() + HDR_FUSES) || d->pins != dev_header()[HDR_PINS] || d->binding != actual)
        fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated XV model");
    if (!model_choice(d->routing)) fatal_error(ERR_JEDEC_MODE, g_device_name);
}

static const devdecode_plane_t *plane_candidate(const char *name)
{
    const devdecode_plane_t *shape = NULL;
    for (size_t i = 0; i < fusecraft_plane_decoder_count; i++) {
        const devdecode_plane_t *d = &fusecraft_plane_decoders[i];
        if (!strcasecmp(d->name, name)) return d;
        if (d->fuses == rd32(dev_header() + HDR_FUSES) && d->pins == dev_header()[HDR_PINS] &&
            dev_header()[HDR_TYPE] == d->family) shape = d;
    }
    return shape;
}

static void admit_plane_model(void)
{
    if (!g_jed.plane) return;
    unsigned npins = dev_section_count(DEV_SEC_PINS), nnodes = dev_section_count(DEV_SEC_NODES);
    uint8_t *pins = alloc_tracked((size_t)npins * DEV_PIN_REC_SIZE, "initialization");
    uint8_t *nodes = alloc_tracked((size_t)nnodes * DEV_NODE_REC_SIZE, "initialization");
    memcpy(nodes, dev_section(DEV_SEC_NODES), (size_t)nnodes * DEV_NODE_REC_SIZE);
    /* Zero-polarity sharing=2 records forbid compiler assignments. They
     * have no selectable function, geometry or simulation consumer. */
    for (unsigned i = 0; i < nnodes; i++) {
        uint8_t *n = nodes + i * DEV_NODE_REC_SIZE;
        int empty = n[36] == 2;
        for (unsigned j = 4; j < DEV_NODE_REC_SIZE; j++)
            if (j != 36 && n[j]) empty = 0;
        if (empty) memset(n, 0, 4);
    }
    for (size_t i = 0; i < fusecraft_plane_decoder_count; i++) {
        const devdecode_plane_t *d = &fusecraft_plane_decoders[i];
        if (!strcasecmp(g_jed.plane->name, g_device_name) && d != g_jed.plane) continue;
        if (d->fuses != rd32(dev_header() + HDR_FUSES) || d->pins != dev_header()[HDR_PINS]) continue;
        memcpy(pins, dev_section(DEV_SEC_PINS), (size_t)npins * DEV_PIN_REC_SIZE);
        /* Both gate labels are sampled through the same physical input
         * and explicit LE connection. Older packages call them clocks. */
        for (unsigned p = 0; d->gated && p < npins; p++) {
            uint8_t *r = pins + p * DEV_PIN_REC_SIZE;
            if (r[4] || r[5] != 12 || r[6] || r[9] || r[10] || r[11] || rd32(r + 12)) continue;
            for (unsigned c = 0; c < d->cell_count; c++)
                if (rd16(r + PIN_NUMBER) == d->cells[c].gate)
                    for (unsigned k = 0; k < d->route_count; k++)
                        if (d->routes[k].pin == d->cells[c].gate && r[7] == d->routes[k].high && r[8] == d->routes[k].low)
                            r[5] = 21;
        }
        uint64_t actual = devdecode_binding_profile(dev_header(), pins, npins, nodes, nnodes,
            dev_section(SEC_CONNECTIONS), dev_section_count(SEC_CONNECTIONS), DEVDECODE_BINDING_COMMON);
        if (d->binding == actual) {
            free_tracked(pins);
            free_tracked(nodes);
            g_jed.plane = d;
            return;
        }
    }
    fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated routed-plane model");
}

static const devdecode_plane_cell_t *plane_cell(unsigned pin)
{
    if (g_jed.plane)
        for (unsigned i = 0; i < g_jed.plane->cell_count; i++)
            if (g_jed.plane->cells[i].pin == pin) return &g_jed.plane->cells[i];
    return NULL;
}

static const devdecode_plane_bank_t *plane_bank(const uint8_t *a)
{
    if (g_jed.plane)
        for (unsigned i = 0; i < g_jed.plane->bank_count; i++) {
            const devdecode_plane_bank_t *b = &g_jed.plane->banks[i];
            if (b->products.first == rd32(a + NODE_ROW_FUSE) &&
                b->products.rows == rd16(a + NODE_MAX_TERMS) &&
                (b->products.columns == a[NODE_ROW_WIDTH] || b->stride == a[NODE_ROW_WIDTH]))
                return b;
        }
    return NULL;
}

/* The shared fault-address reader expects each native row width to be
 * its physical stride. Literal evaluation still uses the AND width. */
static void prepare_plane_rows(void)
{
    if (!g_jed.plane) return;
    for (int i = 0; i < dev_section_count(DEV_SEC_NODES); i++) {
        uint8_t *a = (uint8_t *)dev_node(i);
        if (a[NODE_TYPE] != NT_ARRAY) continue;
        const devdecode_plane_bank_t *bank = plane_bank(a);
        if (bank) a[NODE_ROW_WIDTH] = bank->stride;
    }
}

static const devdecode_ecl_t *ecl_candidate(const char *name)
{
    const devdecode_ecl_t *shape = NULL;
    for (size_t i = 0; i < fusecraft_ecl_decoder_count; i++) {
        const devdecode_ecl_t *d = &fusecraft_ecl_decoders[i];
        if (!strcasecmp(d->name, name)) return d;
        if (d->fuses == rd32(dev_header() + HDR_FUSES) && d->pins == dev_header()[HDR_PINS]) shape = d;
    }
    return shape;
}

static void admit_ecl_model(void)
{
    if (!g_jed.ecl) return;
    unsigned npins = dev_section_count(DEV_SEC_PINS), nnodes = dev_section_count(DEV_SEC_NODES);
    unsigned nlinks = dev_section_count(SEC_CONNECTIONS);
    uint8_t *pins = alloc_tracked((size_t)npins * DEV_PIN_REC_SIZE, "initialization");
    uint8_t *nodes = alloc_tracked((size_t)nnodes * DEV_NODE_REC_SIZE, "initialization");
    uint8_t *links = alloc_tracked((size_t)nlinks * CONN_SIZE + 1, "initialization");
    /* Preserve every function's priority. Unique ARRAY records are found
     * by resource ID, independently of their position among functions. */
    unsigned count = 0;
    for (unsigned arrays = 0; arrays < 2; arrays++)
        for (unsigned i = 0; i < nnodes; i++) {
            const uint8_t *n = dev_node(i);
            if ((n[NODE_TYPE] == NT_ARRAY) == (int)arrays)
                memcpy(nodes + count++ * DEV_NODE_REC_SIZE, n, DEV_NODE_REC_SIZE);
        }
    for (size_t i = 0; i < fusecraft_ecl_decoder_count; i++) {
        const devdecode_ecl_t *d = &fusecraft_ecl_decoders[i];
        if (!strcasecmp(g_jed.ecl->name, g_device_name) && d != g_jed.ecl) continue;
        if (d->fuses != rd32(dev_header() + HDR_FUSES) || d->pins != dev_header()[HDR_PINS]) continue;
        memcpy(pins, dev_section(DEV_SEC_PINS), (size_t)npins * DEV_PIN_REC_SIZE);
        memcpy(links, dev_section(SEC_CONNECTIONS), (size_t)nlinks * CONN_SIZE);
        for (unsigned c = 0; c < d->cell_count; c++) {
            const devdecode_ecl_cell_t *cell = &d->cells[c];
            if (cell->latch_low) {
                for (unsigned p = 0; p < npins; p++) {
                    uint8_t *r = pins + p * DEV_PIN_REC_SIZE;
                    unsigned pin = rd16(r + PIN_NUMBER);
                    if (pin != cell->clock && (!cell->common || pin != cell->common)) continue;
                    int plain = !r[4] && (r[5] == 5 || r[5] == 20);
                    for (unsigned j = 6; j < DEV_PIN_REC_SIZE; j++) if (r[j]) plain = 0;
                    if (plain) r[5] = 20;
                }
                for (unsigned j = 0; j < nlinks; j++) {
                    uint8_t *r = links + j * CONN_SIZE;
                    unsigned pin = rd16(r + 2);
                    if ((pin == cell->clock || (cell->common && pin == cell->common)) &&
                        (r[5] == 15 || r[5] == 29) && r[9] == 1 && r[10] == 1) r[5] = 29;
                }
            }
            if (cell->function != NT_REGISTER || !cell->common) continue;
            /* Each common-clock target has one unique storage endpoint.
             * Only these targets commute; other connection order stays. */
            for (unsigned j = 0; j < nlinks; j++) {
                const uint8_t *source = links + j * CONN_SIZE;
                if (rd16(source + 2) != cell->common || source[5] != 15 || source[9] != 1 || source[10] != 1) continue;
                unsigned group = rd16(source + 7);
                for (unsigned a = 0; a < nlinks; a++) {
                    uint8_t *left = links + a * CONN_SIZE;
                    if (rd16(left + 7) != group || left[5] != NT_REGISTER || left[9] || left[10]) continue;
                    for (unsigned b = a + 1; b < nlinks; b++) {
                        uint8_t *right = links + b * CONN_SIZE;
                        if (rd16(right + 7) != group || right[5] != NT_REGISTER || right[9] || right[10]) continue;
                        unsigned l = rd16(left), r = rd16(right);
                        if (l > r || (l == r && rd16(left + 2) > rd16(right + 2))) {
                            uint8_t swap[CONN_SIZE];
                            memcpy(swap, left, CONN_SIZE);
                            memcpy(left, right, CONN_SIZE);
                            memcpy(right, swap, CONN_SIZE);
                        }
                    }
                }
            }
        }
        uint64_t actual = devdecode_binding_profile(dev_header(), pins, npins, nodes, nnodes,
            links, nlinks, DEVDECODE_BINDING_COMMON);
        if (d->binding == actual) {
            free_tracked(pins);
            free_tracked(nodes);
            free_tracked(links);
            g_jed.ecl = d;
            g_jed.ecl_latch = d->latches;
            return;
        }
    }
    fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated ECL model");
}

/* The generated ECL description of the device an absolute file names:
 * the exact interface, with the fuse count and package of its entry. */
static const devdecode_ecl_t *ecl_named(void)
{
    for (size_t i = 0; i < fusecraft_ecl_decoder_count; i++) {
        const devdecode_ecl_t *d = &fusecraft_ecl_decoders[i];
        if (!strcasecmp(d->name, g_device_name))
            return d->fuses == rd32(dev_header() + HDR_FUSES) &&
                   d->pins == dev_header()[HDR_PINS] ? d : NULL;
    }
    return NULL;
}

void jed_bind_cell_model(cell_t *cell)
{
    cell->model_clock = cell->model_common = 0;
    cell->model_latch_low = cell->model_mask_low = 0;
    if (g_vsima || !cell->bound) return;
    if (!(g_options & OPT_FUSEMAP)) {
        /* An absolute file has the same storage gates and output masks
         * as the generated description of its ECL device. */
        const devdecode_ecl_t *d = ecl_named();
        for (unsigned i = 0; d && i < d->cell_count; i++) {
            const devdecode_ecl_cell_t *c = &d->cells[i];
            if (c->pin != cell->number || c->function != cell->node_type) continue;
            cell->model_clock = c->clock;
            cell->model_common = c->common;
            cell->model_latch_low = c->latch_low;
            cell->model_mask_low = c->mask_low;
        }
        return;
    }
    const devdecode_plane_cell_t *plane = plane_cell(cell->number);
    if (plane && plane->gate && cell->node_type == NT_LATCH) {
        cell->model_clock = plane->gate;
        cell->model_latch_low = 1;
    }
    if (g_jed.ecl)
        for (unsigned i = 0; i < g_jed.ecl->cell_count; i++) {
            const devdecode_ecl_cell_t *c = &g_jed.ecl->cells[i];
            if (c->pin != cell->number || c->function != cell->node_type) continue;
            cell->model_clock = c->clock;
            cell->model_common = c->common;
            cell->model_latch_low = c->latch_low;
            cell->model_mask_low = c->mask_low;
        }
    /* A high gate binds through the library's latch-enable connection. */
    if (g_jed.latch && g_jed.latch->gate_low && cell->node_type == NT_LATCH) {
        cell->model_clock = g_jed.latch->gate;
        cell->model_latch_low = 1;
    }
}

/* A dedicated storage control without an array column: ECL clocks,
 * gates, resets and enables, and the gate of fixed latches. */
static int ecl_control_pin(unsigned pin)
{
    if (g_jed.latch && pin == g_jed.latch->gate) return 1;
    /* The MegaPAL bank resets; preload stays inactive (see
     * jedec_apply_bank_controls) and is reached through storage preloads. */
    for (unsigned i = 0; g_jed.plane && i < g_jed.plane->cell_count; i++)
        if (g_jed.plane->cells[i].reset == pin) return 1;
    if (g_jed.ecl)
        for (unsigned i = 0; i < g_jed.ecl->cell_count; i++) {
            const devdecode_ecl_cell_t *c = &g_jed.ecl->cells[i];
            if (pin == c->clock || pin == c->common || pin == c->reset || pin == c->enable) return 1;
        }
    return 0;
}

static const devdecode_register_t *model_register(unsigned pin)
{
    if (!g_jed.decoder) return NULL;
    for (unsigned i = 0; i < g_jed.decoder->cell_count; i++) {
        const devdecode_cell_t *c = &g_jed.decoder->cells[i];
        if (pin == c->pin || pin == c->reg[0].pin) return &c->reg[0];
        if (pin == c->reg[1].pin) return &c->reg[1];
    }
    return NULL;
}

/* The option removes the logic input from the compiler contract. Add a
 * reserved simulator input, retaining its physical columns for validation.
 * Its asserted behavior is assumed from the ATF16V8C/22V10C power-down
 * (core.c); the ATF750C data sheet does not describe it. */
static void prepare_atf_power(void)
{
    const devdecode_device_t *d = g_jed.decoder;
    if (!d || !model_choice(d->power_down)) return;
    size_t old_size = device_image_size();
    unsigned count = dev_section_count(DEV_SEC_PINS);
    size_t size = old_size + (count + 1) * 16;
    uint8_t *image = alloc_tracked(size, "ATF power-down input");
    memcpy(image, g_dev_rec, old_size);
    uint8_t *pins = image + old_size;
    memcpy(pins, dev_section(DEV_SEC_PINS), count * 16);
    uint8_t *p = pins + count * 16;
    memset(p, 0, 16);
    wr16(p + PIN_NUMBER, d->power_pin);
    p[PIN_KIND] = PIN_KIND_POWER_DOWN;
    wr32(image + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 8, (uint32_t)old_size);
    wr16(image + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)(count + 1));
    use_device_image(image, size);
    g_jed.power_pin = d->power_pin;
}

static int registered_node(int node)
{
    return node >= 0 && (dev_node(node)[NODE_TYPE] == NT_REGISTER ||
                         dev_node(node)[NODE_TYPE] == NT_TOGGLE ||
                         dev_node(node)[NODE_TYPE] == NT_ASYNC_REGISTER ||
                         (g_jed.ecl_latch && dev_node(node)[NODE_TYPE] == NT_LATCH));
}

/* U8's third configuration bank selects the active-low global OE pin
 * instead of the local product term. Resolve that choice before building
 * symbols; compiler-only OEMUX selector rows are not logic-array rows. */
static void prepare_pal18u8(void)
{
    size_t size = device_image_size();
    uint8_t *image = alloc_tracked(size, "PAL18U8 enable view");
    memcpy(image, g_dev_rec, size);
    uint8_t *nodes = image + (dev_section(DEV_SEC_NODES) - g_dev_rec);
    uint8_t *links = image + (dev_section(SEC_CONNECTIONS) - g_dev_rec);
    int nn = 0, nc = 0;
    for (int i = 0; i < dev_section_count(DEV_SEC_NODES); i++) {
        const uint8_t *n = dev_node(i);
        if (n[NODE_TYPE] == NT_ENABLE_SELECT ||
            (n[NODE_TYPE] == NT_ARRAY && n[NODE_ROW_WIDTH] == 1))
            continue;
        memcpy(nodes + nn++ * DEV_NODE_REC_SIZE, n, DEV_NODE_REC_SIZE);
    }
    for (int i = 0; i < dev_section_count(SEC_CONNECTIONS); i++) {
        const uint8_t *c = dev_section(SEC_CONNECTIONS) + i * CONN_SIZE;
        if (c[5] == NT_ENABLE || c[5] == PLC_GLOBAL_OE_ROLE) {
            unsigned pin = 0;
            for (int j = 0; j < dev_section_count(SEC_CONNECTIONS); j++) {
                const uint8_t *own = dev_section(SEC_CONNECTIONS) + j * CONN_SIZE;
                if (rd16(own + 7) == rd16(c + 7) && rd16(own + 9) != rd16(c + 9) &&
                    (own[5] == NT_COMBINATORIAL || own[5] == NT_REGISTER)) {
                    pin = rd16(own + 2);
                    break;
                }
            }
            const devdecode_pal_cell_t *cell = pal_control(pin);
            if (!cell || cell->global_enable.first == UINT32_MAX || cell->enable_active != 0)
                fatal_error(ERR_JEDEC_DEVICE, "missing PAL universal enable owner");
            int pin_enable = model_choice(cell->global_enable);
            if ((c[5] == NT_ENABLE) == pin_enable) continue;
            if (pin_enable) g_jed.global_enable = cell->enable_pin;
        }
        uint8_t *target = links + nc++ * CONN_SIZE;
        memcpy(target, c, CONN_SIZE);
    }
    wr16(image + DEV_SEC_NODES * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nn);
    wr16(image + SEC_CONNECTIONS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nc);
    use_device_image(image, size);
}

/* G cells independently select polarity, registered/combinational output
 * and pin/product-term OE. G8 has an independent feedback selector. */
static void prepare_palg(void)
{
    const devdecode_pal_controls_t *d = g_jed.pal_controls;
    size_t old_size = device_image_size();
    size_t size = old_size + CELL_NODE_CAPACITY * DEV_NODE_REC_SIZE + CELL_LINK_CAPACITY * CONN_SIZE;
    uint8_t *image = alloc_tracked(size, "PAL G macrocell view");
    memcpy(image, g_dev_rec, old_size);
    uint8_t *nodes = image + old_size;
    uint8_t *links = nodes + CELL_NODE_CAPACITY * DEV_NODE_REC_SIZE;
    wr32(image + DEV_SEC_NODES * DL_SECTION_HEADER_SIZE + 8, (uint32_t)(nodes - image));
    wr32(image + SEC_CONNECTIONS * DL_SECTION_HEADER_SIZE + 8, (uint32_t)(links - image));
    int nn = 0, nc = 0;
    for (unsigned mc = 0; mc < d->cell_count; mc++) {
        const devdecode_pal_cell_t *c = &d->cells[mc];
        unsigned pin = c->pin, array = 2 * mc + 1, clock = pal_clock(c);
        int positive = model_choice(c->polarity), registered = model_choice(c->registered);
        int pin_enable = model_choice(c->global_enable);
        unsigned type = registered ? NT_REGISTER : NT_COMBINATORIAL;
        cell_array(nodes, &nn, array, pin, c->data.first, c->data.rows, c->data.columns);
        uint8_t *n = cell_node(nodes, &nn, array, pin, type);
        n[NODE_POLARITY] = positive ? 7 : 6;
        n[6] = (uint8_t)(registered && positive); /* fixed Q-bar feedback */
        n[37] = 1;
        wr16(n + NODE_SEL_VALUE, (uint16_t)positive);
        wr32(n + NODE_ROW_FUSE, c->polarity.first);
        n[NODE_ROW_WIDTH] = c->polarity.bits;
        if (registered)
            cell_link(links, &nc, array, pin, type, clock, clock, NT_CLOCK, 1);
        if (pin_enable) {
            if (c->enable_active != 0)
                fatal_error(ERR_JEDEC_DEVICE, "unsupported PAL global-enable polarity");
            g_jed.global_enable = c->enable_pin;
            cell_link(links, &nc, array, pin, type, c->enable_pin, c->enable_pin, PLC_GLOBAL_OE_ROLE, 1);
        } else {
            cell_array(nodes, &nn, array - 1, pin, c->enable.first, c->enable.rows, c->enable.columns);
            cell_node(nodes, &nn, array - 1, pin, NT_ENABLE);
            cell_link(links, &nc, array, pin, type, array - 1, pin, NT_ENABLE, 0);
        }
    }
    wr16(image + DEV_SEC_NODES * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nn);
    wr16(image + SEC_CONNECTIONS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nc);
    uint8_t *h = image + (dev_header() - g_dev_rec);
    wr16(h + HDR_ARRAYS, (uint16_t)(2 * d->cell_count));
    h[0x2e] = 0; h[0x2f] = 0; h[0x30] = 0; h[0x31] = 1;
    use_device_image(image, size);
}

static int row_selected(int array, int row)
{
    return !g_jed.atf || (array < 512 && row < 16 &&
                          (g_jed.row_mask[array] & (1u << row)));
}

static int node_count(void)
{
    return dev_section_count(DEV_SEC_NODES);
}

static const devdecode_xv_cell_t *xv_cell(unsigned pin)
{
    if (g_jed.gal20x)
        for (unsigned i = 0; i < g_jed.gal20x->cell_count; i++)
            if (g_jed.gal20x->cells[i].pin == pin) return &g_jed.gal20x->cells[i];
    return NULL;
}

static const devdecode_xv_cell_t *xv_array_cell(const uint8_t *array)
{
    for (int i = 0; i < node_count(); i++) {
        const uint8_t *node = dev_node(i);
        if (node[NODE_TYPE] != NT_ARRAY && rd16(node + NODE_ARRAY) == rd16(array + NODE_ARRAY)) {
            const devdecode_xv_cell_t *cell = xv_cell(rd16(node + NODE_NUMBER));
            if (cell) return cell;
        }
    }
    fatal_error(ERR_JEDEC_DEVICE, "array has no generated XV macrocell");
}

static int gal20x_xor(unsigned pin)
{
    const devdecode_xv_cell_t *cell = xv_cell(pin);
    if (!cell) fatal_error(ERR_JEDEC_DEVICE, "missing generated XV macrocell selector");
    return model_choice(cell->split);
}

static int product_matches(const uint8_t *array, devdecode_products_t products)
{
    return rd32(array + NODE_ROW_FUSE) == products.first &&
           rd16(array + NODE_MAX_TERMS) == products.rows && array[NODE_ROW_WIDTH] == products.columns;
}

static int selected_array(const uint8_t *a)
{
    if (g_jed.m16) {
        unsigned pin = rd16(a + NODE_NUMBER), array = rd16(a + NODE_ARRAY);
        const devdecode_m16_cell_t *c = m16_cell(pin);
        if (c->registered.products.rows && array == c->registered.array)
            return m16_selected(&c->registered_active);
        return m16_selected(&c->output_active);
    }
    if (!g_jed.gal20x) return 1;
    const devdecode_xv_cell_t *cell = xv_array_cell(a);
    if (model_choice(cell->split))
        return a[NODE_ROW_WIDTH] == 1 ||
               (product_matches(a, cell->xor_terms) && a[NODE_SPLIT_TERMS] == cell->split_after);
    return !a[NODE_SPLIT_TERMS] &&
           (product_matches(a, cell->sum) || product_matches(a, cell->enable));
}

/* Node record of type NT_ARRAY for array `array`, NULL if there is none */
static const uint8_t *array_record(int array)
{
    if (g_jed.v5000)
        return array > 0 && array < dev_array_count() && array < V5_ARRAY_CAPACITY ?
               dev_node(g_jed.varray[array]) : NULL;
    for (int i = 0; i < node_count(); i++) {
        const uint8_t *n = dev_node(i);
        if (n[NODE_TYPE] == NT_ARRAY && (int)rd16(n + NODE_ARRAY) == array && selected_array(n)) {
            return n;
        }
    }
    return NULL;
}

/* Is the row starting at `first` always false?  It is if its product term
 * disable fuse is intact, or if both fuses of an input are intact (the
 * input and its complement are both in the product). */
static int row_is_false(uint32_t first, int width)
{
    /* a product term row has at most MAX_COLUMNS column pairs */
    if (width < 0 || width > 2 * MAX_COLUMNS) {
        fatal_error(ERR_BAD_LIBRARY, g_args[2]);
    }
    if (g_jed.atf || g_jed.v5000) {
        for (int c = 0; c + 1 < width; c += 2) {
            if (!fuse(first + c) && !fuse(first + c + 1))
                return 1;
        }
    }
    if (g_jed.ptd_fuse != 0 && width > 0 &&
        fuse(g_jed.ptd_fuse + first / (uint32_t)width) !=
        (g_jed.v8 ? g_jed.v8->product_enable.value : 1)) {
        return 1;
    }
    for (int i = 0; i < g_jed.ncolumns; i++) {
        const column_t *c = &g_jed.columns[i];
        if (c->true_col < width && c->comp_col < width && fuse(first + c->true_col) == 0 &&
            fuse(first + c->comp_col) == 0) {
            return 1;
        }
    }
    return 0;
}

/* Number of rows of `array` up to its last row that is not always false */
static int array_rows(int array)
{
    const uint8_t *a = array_record(array);
    int rows = 0;
    if (a != NULL) {
        int terms = array_terms(a);
        for (int r = 0; r < terms; r++) {
            int width;
            uint32_t first = array_row(a, r, &width);
            if (row_selected(array, r) && !row_is_false(first, width)) {
                rows = r + 1;
            }
        }
    }
    return rows;
}

/* A programmed steering fuse disconnects this term from its output.
 * Arrays without OR fuses have their usual fixed sum connections. */
static int node_row_connected(const uint8_t *a, int node, int row)
{
    if (g_jed.m16 && a[NODE_OR_WIDTH]) {
        int width;
        uint32_t first = array_row(a, row, &width);
        uint32_t column = rd32(dev_node(node) + NODE_OR_FUSE);
        const devdecode_m16_cell_t *c = m16_cell(rd16(a + NODE_NUMBER));
        if (column != c->combinational_column && column != c->registered_column)
            fatal_error(ERR_JEDEC_DEVICE, "invalid M16V8 OR column");
        return !fuse(first + column);
    }
    if (!g_jed.plane || !a[NODE_OR_WIDTH]) return 1;
    const devdecode_plane_bank_t *b = plane_bank(a);
    const devdecode_plane_cell_t *c = plane_cell(rd16(dev_node(node) + NODE_NUMBER));
    if (!b || !c || &g_jed.plane->banks[c->bank] != b || c->column >= b->routing.columns)
        fatal_error(ERR_JEDEC_DEVICE, "invalid generated sum connection");
    return fuse(b->routing.first + (uint32_t)row * b->routing_stride + c->column) == b->connected;
}

/* A shared sum can be empty for one output while its neighbour is used. */
static int node_has_terms(int node)
{
    const uint8_t *a = array_record(rd16(dev_node(node) + NODE_ARRAY));
    if (!a) return 0;
    for (int r = 0, terms = array_terms(a); r < terms; r++) {
        int width;
        uint32_t first = array_row(a, r, &width);
        if (node_row_connected(a, node, r) && !row_is_false(first, width)) return 1;
    }
    return 0;
}

/* The node record of type `type` that the connection table relates to the
 * output node `node` (same pin, same group, other member), -1 if none. */
static int related_node(int node, int type)
{
    const uint8_t *own = dev_node(node);
    const uint8_t *conn = dev_section(SEC_CONNECTIONS);
    int count = dev_section_count(SEC_CONNECTIONS);
    unsigned number = rd16(own + NODE_NUMBER);
    for (int i = 0; i < count; i++) {
        const uint8_t *c = conn + (size_t)i * CONN_SIZE;
        if (rd16(c + 2) != number || c[5] != own[NODE_TYPE] || rd16(c) != rd16(own + NODE_ARRAY)) {
            continue;
        }
        for (int j = 0; j < count; j++) {
            const uint8_t *r = conn + (size_t)j * CONN_SIZE;
            if (rd16(r + 7) != rd16(c + 7) || rd16(r + 9) == rd16(c + 9) || r[5] != type || r[10] == 1 ||
                rd16(r + 2) != number) {
                continue;
            }
            for (int k = 0; k < node_count(); k++) {
                const uint8_t *n = dev_node(k);
                if (n[NODE_TYPE] == type && rd16(n + NODE_NUMBER) == number && rd16(n + NODE_ARRAY) == rd16(r)) {
                    return k;
                }
            }
        }
    }
    return -1;
}

/* -------------------------------------------------------------------------
 * The device
 * ------------------------------------------------------------------------- */

/* Do the fuses agree with the single fuses the library entry fixes?  These
 * are the mode fuses (SYN and AC0 of the GAL16V8 and GAL20V8): the entry
 * of each mode gives them the values that select it. */
static int mode_fuses_match(void)
{
    if (g_jed.gal20x) return model_choice(g_jed.gal20x->routing);
    if (g_jed.v8)
        return model_choice(g_jed.v8->mode_select) &&
               (g_jed.v8->power.option.first == UINT32_MAX || model_choice(g_jed.v8->power.option));
    const uint8_t *init = dev_section(SEC_INIT);
    int count = dev_section_count(SEC_INIT);
    int atf = atf_family();
    unsigned fuses = rd32(dev_header() + HDR_FUSES);
    const devdecode_m16_t *m16 = g_jed.m16_decoder;
    if (m16) return m16_mode_matches(m16);
    const devdecode_pal_v_t *pal_v = g_jed.pal_v_decoder;
    if (pal_v) {
        for (unsigned i = 0; i < pal_v->mode_count; i++)
            for (uint32_t f = pal_v->mode[i].first; f <= pal_v->mode[i].last; f++)
                if (fuse(f) != pal_v->mode[i].value) return 0;
        return 1;
    }
    /* These initializers choose writable feedback defaults, not a
     * different device interface. All feedback modes share one view. */
    if (fuses == 2617 || fuses == 3193 || fuses == 2689 || fuses == 2696 ||
        fuses == 4088 || fuses == 5838 || fuses == 5873)
        return 1;
    if (fuses == 163164 || g_jed.pls) return 1;
    /* The 22V10 CP interface reserves PD even in catalogs that omit its
     * initializer. A cleared option must select the ordinary input view. */
    const devdecode_power_t *power = generic_power(fuses, dev_header()[HDR_PINS]);
    if (power && !model_choice(power->option))
        return 0;
    for (int i = 0; i < count; i++, init += INIT_SIZE) {
        uint32_t first = rd32(init);
        /* ATF2500 initializers also contain writable macrocell defaults.
         * Only the C revisions' feedback and pin-keeper options select
         * library variants. Signature and reserved bits do not. */
        if (atf && !atf_option_fuse(fuses, first))
            continue;
        if (first == rd32(init + 4) && first < g_jed.nfuses && fuse(first) != init[8]) {
            return 0;
        }
    }
    return 1;
}

/* A cleared CP option leaves pin 4 available for ordinary logic. Decode
 * that extended map with the corresponding non-CP library entry. */
static int extra_power_down_disabled(uint32_t fuses)
{
    for (size_t i = 0; i < fusecraft_v8_decoder_count; i++) {
        const devdecode_power_t *power = &fusecraft_v8_decoders[i].power;
        if (power->option.first == fuses && g_jed.nfuses == fuses + 1 &&
            !model_choice(power->option)) return 1;
    }
    const devdecode_power_t *power = generic_power(g_jed.nfuses, dev_header()[HDR_PINS]);
    return power && power->option.first == fuses && g_jed.nfuses == fuses + 1 &&
           !model_choice(power->option);
}

/* L/H variants have identical fuse geometry and no polarity selector.
 * Accept named maps, but never infer their output polarity from QF. */
static int generic_fuse_capability(uint32_t fuses, unsigned flag)
{
    for (size_t i = 0; i < fusecraft_generic_decoder_count; i++)
        if ((fusecraft_generic_decoders[i].flags & flag) &&
            fusecraft_generic_decoders[i].fuses == fuses) return 1;
    return 0;
}

static int simple_pal_fuses(uint32_t fuses)
{
    return generic_fuse_capability(fuses, DEVDECODE_GENERIC_SIMPLE);
}

/* The P catalog interfaces add independent output-polarity fuses.
 * The V views have fixed mode bits. The same generated table admits the
 * GAL18V10 by name: it binds the library records that decode its cells.
 * PAL22P10A has ten eight-term sums, each with its own enable row. */
static uint32_t polarity_pal_fuses(const char *device)
{
    const devdecode_pal_v_t *pal_v = pal_v_named(device);
    if (pal_v) return pal_v->fuses;
    if (strcasecmp(device, "f151") == 0 && dev_header()[HDR_PINS] == 20)
        return 564;
    const devdecode_generic_t *d = generic_named(device);
    if (d && (d->flags & DEVDECODE_GENERIC_POLARITY)) return d->fuses;
    return 0;
}

static uint32_t fixed_pal_fuses(const char *device)
{
    const devdecode_generic_t *d = generic_named(device);
    return d && (d->flags & DEVDECODE_GENERIC_FIXED) ? d->fuses : 0;
}

/* RA8 and several RA10 packages share QF/QP with other devices; the name selects
 * the package. GAL parts add a nonfunctional electronic signature. */
static uint32_t ra10_fuses(const char *device)
{
    if (strcasecmp(device, "p16ra8") == 0) return 2056;
    static const char *const pal[] = {
        "p20ra10", "p20ra10lcc", "p20ra10slcc", "p20ra10mlcc"
    };
    for (size_t i = 0; i < sizeof(pal) / sizeof(pal[0]); i++)
        if (strcasecmp(device, pal[i]) == 0) return 3210;
    return strcasecmp(device, "g20ra10") == 0 ||
           strcasecmp(device, "g20ra10lcc") == 0 ? 3274 : 0;
}

static int palg_family(const char *device)
{
    if (strcasecmp(device, "p18g8") == 0) return 18;
    if (strncasecmp(device, "p20g10", 6) != 0) return 0;
    const char *package = device + 6;
    return package[0] == '\0' || strcasecmp(package, "lcc") == 0 ||
           strcasecmp(package, "slcc") == 0 || strcasecmp(package, "mlcc") == 0 ? 20 : 0;
}

/* Can the loaded library entry be decoded here, and is the fuse map one of
 * this device? A map may leave out a signature at its end. Returns 0 and
 * the error if not. */
static int check_device(const char *device, const char *jed_name, int *code, char *text, size_t text_size)
{
    const uint8_t *hdr = dev_header();
    uint32_t fuses = rd32(hdr + HDR_FUSES);
    const devdecode_generic_t *generic = generic_named(device);
    if (generic && (generic->fuses != fuses || generic->pins != hdr[HDR_PINS])) {
        *code = ERR_JEDEC_DEVICE;
        snprintf(text, text_size, "%s", device);
        return 0;
    }
    /* A rejected source-file candidate must not retain its enable pin. */
    g_jed.global_enable = generic ? generic->enable : 0;
    g_jed.vp = v8_buffered() && !v8_latched();
    g_jed.fixed_pal = fuses != 0 &&
                      fuses == fixed_pal_fuses(device);
    g_jed.pal22xp10 = generic && (generic->flags & DEVDECODE_GENERIC_XP);
    if (g_jed.ecl) g_jed.fixed_pal = 1;
    /* The structural candidate may be a different storage view. The
     * exact interface and its capabilities are checked before decoding. */
    g_jed.ecl_latch = g_jed.ecl != NULL;
    if (g_jed.latch) {
        if (g_jed.latch->fuses != fuses || g_jed.latch->pins != hdr[HDR_PINS]) {
            *code = ERR_JEDEC_DEVICE;
            snprintf(text, text_size, "%s", device);
            return 0;
        }
        /* Fixed latches: the generic cell walk accepts their nodes. */
        g_jed.fixed_pal = 1;
        g_jed.ecl_latch = 1;
    }
    g_jed.pal19 = generic && (generic->flags & DEVDECODE_GENERIC_INPUT_STORAGE);
    g_jed.pal20x = generic && (generic->flags & DEVDECODE_GENERIC_XOR);
    g_jed.pal20xrp = generic && (generic->flags & DEVDECODE_GENERIC_XRP);
    /* Preserve library-driven compatible XOR interfaces with other names. */
    g_jed.pal22rx8 = generic_fuse_capability(fuses, DEVDECODE_GENERIC_RX);
    g_jed.ra10 = fuses != 0 && fuses == ra10_fuses(device);
    if (strcasecmp(device, "p16ra8") == 0 &&
        (fuses != 2056 || hdr[HDR_PINS] != 20)) {
        *code = ERR_JEDEC_DEVICE;
        snprintf(text, text_size, "%s", device);
        return 0;
    }
    g_jed.steering = g_jed.plane && (g_jed.plane->family == 1 || g_jed.plane->family == 2) ?
                     g_jed.plane->family : 0;
    g_jed.ecl_g8 = g_jed.plane && g_jed.plane->gated;
    if (g_jed.ecl_g8) g_jed.ecl_latch = 1;
    const devdecode_m16_t *m16 = m16_named(device);
    g_jed.m16 = m16 && fuses == m16->fuses && hdr[HDR_PINS] == m16->pins &&
                hdr[HDR_TYPE] == 7 ? m16->mode : 0;
    g_jed.palg = palg_family(device);
    if (fuses != (g_jed.palg == 18 ? 2624 : 3990)) g_jed.palg = 0;
    g_jed.pal18u8 = fuses == 2688 && strcasecmp(device, "p18u8") == 0;
    int polarity_pal = fuses && fuses == polarity_pal_fuses(device);
    g_jed.pal23 = fuses == 6234 && hdr[HDR_PINS] == 20 &&
        strcasecmp(device, "p23s8") == 0;
    g_jed.pal32 = fuses == 9738 &&
        ((strcasecmp(device, "p32vx10") == 0 && hdr[HDR_PINS] == 24) ||
         (strcasecmp(device, "p32vx10lcc") == 0 && hdr[HDR_PINS] == 28));
    g_jed.pal18n8 = fuses == 304 && strcasecmp(device, "p18n8") == 0;
    g_jed.pls = 0;
    if (hdr[HDR_TYPE] == 3 && fuses == 2108 && hdr[HDR_PINS] == 20) {
        if (strcasecmp(device, "f155") == 0) g_jed.pls = 155;
        if (strcasecmp(device, "f157") == 0) g_jed.pls = 157;
        if (strcasecmp(device, "f159") == 0) g_jed.pls = 159;
    }
    g_jed.pla = g_jed.plane && g_jed.plane->family == 3;
    if (g_jed.plane) g_jed.global_enable = g_jed.plane->enable;
    int known = generic || g_jed.plane || g_jed.pal23 || g_jed.pls || g_jed.pal32 || g_jed.pla || simple_pal_fuses(fuses) || g_jed.fixed_pal || g_jed.pal18n8 ||
                g_jed.steering || polarity_pal || g_jed.ra10 || g_jed.palg || g_jed.pal18u8 || g_jed.pal22xp10;
    int ok = g_jed.pls || hdr[HDR_TYPE] == (g_jed.plane ? g_jed.plane->family : g_jed.steering) || g_jed.m16;
    if ((g_jed.m16 || polarity_pal || g_jed.vp) && !mode_fuses_match()) {
        *code = ERR_JEDEC_MODE;
        snprintf(text, text_size, "%s", device);
        return 0;
    }
    /* See v8_unresolved_input(): only center AC1=1 with live products. */
    if (v8_unresolved_input()) {
        *code = ERR_JEDEC_DEVICE;
        snprintf(text, text_size, "VP8 simple-mode center AC1=1 with product terms is not supported");
        return 0;
    }
    g_jed.ptd_fuse = 0;
    for (size_t i = 0; i < sizeof(k_families) / sizeof(k_families[0]); i++) {
        if (family_fuses_match(i, fuses, 0)) {
            known = 1;
            g_jed.ptd_fuse = k_families[i].ptd_fuse;
        }
    }
    for (int i = 0; ok && !g_jed.pls && fuses != 163164 && i < node_count(); i++) {
        switch (dev_node(i)[NODE_TYPE]) {
        case NT_COMBINATORIAL: case NT_REGISTER: case NT_ENABLE: case NT_PRESET: case NT_RESET: case NT_ARRAY:
            break;
        case NT_OBSERVE:
            ok = g_jed.pal23;
            break;
        case NT_LATCH:
            ok = g_jed.ecl_latch;
            break;
        case NT_ASYNC_REGISTER:
            ok = g_jed.ra10;
            break;
        case NT_ASYNC_PRESET:
            ok = g_jed.pal22rx8 || g_jed.ra10 || g_jed.pal32;
            break;
        case NT_SYNC_RESET: case NT_BYPASS:
            ok = g_jed.pal32;
            break;
        case NT_TOGGLE:
            ok = atf_family() != 0 || v8_latched();
            break;
        case NT_ENABLE_SELECT:
            ok = g_jed.gal20x != NULL || g_jed.palg || g_jed.pal18u8;
            break;
        case NT_BUFFER:
            ok = v8_buffered();
            break;
        case NT_CLOCK: case NT_CLOCK_ENABLE: case NT_CLOCK_SELECT:
            ok = atf_family() != 0 ||
                 (g_jed.ra10 && dev_node(i)[NODE_TYPE] == NT_CLOCK) ||
                 (fuses == 7848 && dev_node(i)[NODE_TYPE] == NT_CLOCK_SELECT);
            break;
        default:
            ok = 0;
            break;
        }
    }
    if (!ok || !known) {
        *code = ERR_JEDEC_DEVICE;
        snprintf(text, text_size, "%s", device);
        return 0;
    }
    if (g_jed.nfuses != fuses && !(g_jed.plane && g_jed.nfuses == g_jed.plane->active_fuses) &&
        /* Some programmers include 16 trailing GAL20RA10 padding bits. */
        !(g_jed.ra10 && fuses == 3274 && g_jed.nfuses == 3290) &&
        !extra_power_down_disabled(fuses) &&
        !(hdr[HDR_UES_BITS] != 0 && g_jed.nfuses == rd32(hdr + HDR_UES_FUSE) &&
          g_jed.nfuses + hdr[HDR_UES_BITS] == fuses)) {
        *code = ERR_JEDEC_FILE;
        snprintf(text, text_size, "%s has %lu fuses, device %s has %lu", jed_name, (unsigned long)g_jed.nfuses,
                 device, (unsigned long)fuses);
        return 0;
    }
    return 1;
}

static void load_jed_device(const char *name)
{
    load_device_entry(name);
    g_jed.m16_decoder = m16_named(name);
    g_jed.pal_v_decoder = pal_v_named(name);
    g_jed.v8 = v8_named(name);
    g_jed.gal20x = xv_candidate(name);
    g_jed.plane = plane_candidate(name);
    g_jed.ecl = ecl_candidate(name);
    g_jed.latch = latch_named(name);
    /* A renamed standalone interface can use the same hardware. This
     * candidate supplies capabilities only; admission still checks its
     * complete live structure before any design is built. */
    if (!g_jed.v8)
        for (size_t i = 0; i < fusecraft_v8_decoder_count; i++) {
            const devdecode_v8_t *d = &fusecraft_v8_decoders[i];
            if (d->fuses == rd32(dev_header() + HDR_FUSES) && d->pins == dev_header()[HDR_PINS] &&
                model_choice(d->mode_select) &&
                (d->power.option.first == UINT32_MAX || model_choice(d->power.option))) {
                g_jed.v8 = d;
                break;
            }
        }
}

/* Load the library entry `device` into g_dev_rec, or, if it lists entries
 * for its modes (g16v8: g16v8ms, g16v8ma and g16v8s), the one of them whose
 * mode fuses the map has.  Returns 1 and the name of the loaded entry in
 * `entry`, or 0 and the error if the map cannot be simulated with it. */
static int try_device(const char *device, const char *jed_name, char *entry, int *code, char *text, size_t text_size)
{
    int alternatives;
    if (strlen(device) > DL_ENTRY_NAME_SIZE || !device_in_library(device)) {
        *code = ERR_NO_DEVICE;
        snprintf(text, text_size, "%s", device);
        return 0;
    }
    snprintf(entry, DL_ENTRY_NAME_SIZE + 1, "%s", device);
    load_jed_device(device);
    alternatives = dev_section_count(DEV_SEC_ALIASES);
    if (alternatives > 0) {
        char (*names)[0x17] = alloc_tracked((size_t)alternatives * sizeof(*names), "device library processing");
        int found = 0;
        for (int i = 0; i < alternatives; i++) {
            memcpy(names[i], dev_section(DEV_SEC_ALIASES) + (size_t)i * 0x16, 0x16);
            names[i][0x16] = '\0';
        }
        for (int i = 0; i < alternatives && !found; i++) {
            if (names[i][0] == '\0' || strlen(names[i]) > DL_ENTRY_NAME_SIZE || !device_in_library(names[i])) {
                continue;
            }
            load_jed_device(names[i]);
            uint32_t fuses = rd32(dev_header() + HDR_FUSES);
            if ((g_jed.nfuses <= fuses || extra_power_down_disabled(fuses)) && mode_fuses_match()) {
                snprintf(entry, DL_ENTRY_NAME_SIZE + 1, "%s", names[i]);
                found = 1;
            }
        }
        free_tracked(names);
        if (!found) {
            *code = ERR_JEDEC_FILE;
            snprintf(text, text_size, "the mode fuses of %s select no mode of device %s", jed_name, device);
            return 0;
        }
    }
    return check_device(entry, jed_name, code, text, text_size);
}

/* Choose the device the fuse map is simulated as and load its library
 * entry: the device given to csim; else the device of the .pld file, if
 * there is one and the map can be a map of it; else the device the JEDEC
 * file names, on the same condition; else the device that has this number
 * of fuses and, if the file says how many, of pins.  The names of the .pld
 * file are for the pin numbers of its device (a PLCC package counts them
 * differently), so they are used only with a device that has as many
 * pins. */
static void choose_device(const char *jed_name, int strict, int pld_choice)
{
    char entry[DL_ENTRY_NAME_SIZE + 1] = "";
    char text[200] = "";
    int code = 0;
    int pld_pins = 0;           /* pins of the .pld file's device, 0 if the map is not for it */
    if (g_pld.device[0] != '\0' && try_device(g_pld.device, jed_name, entry, &code, text, sizeof(text)) &&
        mode_fuses_match()) {
        pld_pins = dev_header()[HDR_PINS];
    }
    if (g_args[4][0] != '&' && g_args[4][0] != '\0') {
        if (!try_device(g_args[4], jed_name, entry, &code, text, sizeof(text))) {
            fatal_error(code, text);
        }
        g_pld.use_names = g_pld.device[0] == '\0' || pld_pins == dev_header()[HDR_PINS];
    } else if (pld_pins != 0 && pld_choice) {
        g_pld.use_names = 1;    /* its entry is the one loaded */
    } else {
        char first_text[200] = "";
        int first_code = -1;
        int found = g_jed.device[0] != '\0' &&
                    try_device(g_jed.device, jed_name, entry, &code, text, sizeof(text)) && mode_fuses_match();
        for (size_t i = 0; i < sizeof(k_families) / sizeof(k_families[0]) && !found; i++) {
            if (!family_fuses_match(i, g_jed.nfuses, 1) ||
                (k_families[i].pins != 0 && k_families[i].pins != g_jed.qp)) {
                continue;
            }
            found = try_device(k_families[i].device, jed_name, entry, &code, text, sizeof(text)) &&
                    mode_fuses_match();
            if (!found && first_code < 0) {
                first_code = code;
                snprintf(first_text, sizeof(first_text), "%s", text);
            }
        }
        if (!found && first_code < 0) {
            if (simple_pal_fuses(g_jed.nfuses))
                fatal_error(ERR_JEDEC_NO_DEVICE,
                            "simple PAL maps require a device name; L/H polarity is not encoded in the fuses");
            if (g_jed.nfuses == 2048 || g_jed.nfuses == 2560 || g_jed.nfuses == 3840) {
                snprintf(text, sizeof(text), "%lu fuses: PAL maps require a device name; "
                         "register allocation and polarity are not encoded in the fuses",
                         (unsigned long)g_jed.nfuses);
                fatal_error(ERR_JEDEC_NO_DEVICE, text);
            }
            if (g_jed.nfuses == 3990)
                fatal_error(ERR_JEDEC_NO_DEVICE, "PAL20G10 maps require a device name for package routing");
            if (g_jed.nfuses == 2696)
                fatal_error(ERR_JEDEC_NO_DEVICE,
                            "2696-fuse maps require a device name, or QP20 to select PEEL18CV8");
            if (g_jed.nfuses == 2568 || g_jed.nfuses == 3210 || g_jed.nfuses == 3290 ||
                g_jed.nfuses == 3370 || g_jed.nfuses == 3450)
                fatal_error(ERR_JEDEC_NO_DEVICE,
                            "RP PAL maps require a device name for register allocation and package routing");
            if (g_jed.nfuses == 3322 || g_jed.nfuses == 3330 || g_jed.nfuses == 3338 ||
                g_jed.nfuses == 2168 || g_jed.nfuses == 2176 || g_jed.nfuses == 2180 ||
                g_jed.nfuses == 2184 || g_jed.nfuses == 2680 || g_jed.nfuses == 2688 ||
                g_jed.nfuses == 2692)
                fatal_error(ERR_JEDEC_NO_DEVICE,
                            "steering PAL maps require a device name for register allocation and package routing");
            snprintf(text, sizeof(text), "%s has %lu fuses; no supported device matches this map",
                     jed_name, (unsigned long)g_jed.nfuses);
            fatal_error(ERR_JEDEC_NO_DEVICE, text);
        }
        if (!found) {
            fatal_error(first_code, first_text);
        }
        /* Without pld_choice, names of a .pld for a device with the same
         * pin count still apply to the automatically detected device. */
        g_pld.use_names = g_pld.device[0] == '\0' || pld_pins == dev_header()[HDR_PINS];
    }
    if (!mode_fuses_match()) {
        if (strict) {
            fatal_error(ERR_JEDEC_MODE, entry);
        }
        print_warning_now(ERR_JEDEC_MODE, entry);
    }
    if (strict && g_jed.qp && g_jed.qp != dev_header()[HDR_PINS]) {
        snprintf(text, sizeof(text), "%s has QP%u, device %s has %u pins",
                 jed_name, g_jed.qp, entry, dev_header()[HDR_PINS]);
        fatal_error(ERR_JEDEC_FILE, text);
    }
    snprintf(g_device_name, sizeof(g_device_name), "%s", entry);
}

/* -------------------------------------------------------------------------
 * Pins and macrocells
 * ------------------------------------------------------------------------- */

static void configure_model_power(const devdecode_power_t *power)
{
    if (!power || !model_choice(power->option)) return;
    for (int i = 0; i < dev_section_count(DEV_SEC_PINS); i++) {
        const uint8_t *rec = dev_pin(i);
        if (rd16(rec + PIN_NUMBER) == power->pin && rec[PIN_KIND] == PIN_KIND_POWER_DOWN) {
            g_jed.power = power;
            g_jed.power_pin = power->pin;
            return;
        }
    }
    fatal_error(ERR_JEDEC_DEVICE, "generated power-down control differs from library");
}

/* Older CP libraries may retain the ordinary input role. Check its live
 * columns before reserving the generated control pin. */
static void configure_power_down(void)
{
    if (g_jed.power || g_jed.v8) {
        configure_model_power(g_jed.power);
        return;
    }
    const devdecode_power_t *power = generic_power(g_jed.nfuses, dev_header()[HDR_PINS]);
    if (!power || !model_choice(power->option)) return;
    g_jed.power_pin = power->pin;
    int found = 0;
    for (int i = 0; i < dev_section_count(DEV_SEC_PINS); i++) {
        uint8_t *rec = (uint8_t *)dev_pin(i);
        unsigned pin = rd16(rec + PIN_NUMBER);
        if (rec[PIN_KIND] == PIN_KIND_POWER_DOWN && pin != (unsigned)g_jed.power_pin) {
            fatal_error(ERR_JEDEC_DEVICE, "invalid power-down pin");
        }
        if (pin == (unsigned)g_jed.power_pin) {
            if (rec[PIN_KIND] != PIN_KIND_POWER_DOWN &&
                (rec[PIN_TRUE_COL] != power->high || rec[PIN_COMP_COL] != power->low))
                fatal_error(ERR_JEDEC_DEVICE, "generated power-down columns differ from library");
            rec[4] = 40;
            rec[PIN_KIND] = PIN_KIND_POWER_DOWN;
            rec[PIN_TRUE_COL] = rec[PIN_COMP_COL] = 0;
            found = 1;
        }
    }
    if (!found) fatal_error(ERR_JEDEC_DEVICE, "missing power-down pin");
    configure_model_power(power);
}

/* Retain the physical row stride for fault addresses while exposing only
 * the model's literal columns to product evaluation. */
static void prepare_m16(void)
{
    const devdecode_m16_t *d = g_jed.m16_decoder;
    for (int i = 0; i < node_count(); i++) {
        uint8_t *a = (uint8_t *)dev_node(i);
        if (a[NODE_TYPE] != NT_ARRAY) continue;
        const devdecode_m16_bank_t *b = m16_bank(rd16(a + NODE_NUMBER), rd16(a + NODE_ARRAY));
        if (rd32(a + NODE_ROW_FUSE) != b->products.first ||
            rd16(a + NODE_MAX_TERMS) != b->products.rows ||
            a[NODE_ROW_WIDTH] != b->literal_columns || a[NODE_OR_WIDTH] != b->or_columns)
            fatal_error(ERR_JEDEC_DEVICE, "invalid M16V8 row geometry");
        a[NODE_ROW_WIDTH] = d->row_stride;
    }
    /* An active row may connect either sum of its own cell. OE terms
     * consume the complete physical row and require disconnected sums. */
    for (unsigned i = 0; i < d->cell_count; i++) {
        const devdecode_m16_cell_t *c = &d->cells[i];
        for (unsigned r = 0; r < c->rows; r++) {
            uint32_t first = c->first_fuse + r * d->row_stride;
            int dead = 0;
            for (unsigned j = 0; j < d->input_count; j++)
                if (!fuse(first + d->inputs[j].high) && !fuse(first + d->inputs[j].low)) dead = 1;
            if (dead) continue;
            const devdecode_products_t *enable = &c->enable.products;
            int oe = m16_selected(&c->output_active) && enable->rows &&
                     first >= enable->first && first - enable->first < enable->rows * d->row_stride;
            for (unsigned column = d->literal_columns; column < d->row_stride; column++)
                if ((oe || (column != c->combinational_column && column != c->registered_column)) &&
                    !fuse(first + column))
                    fatal_error(ERR_JEDEC_FILE, "M16V8 routing outside the catalog row group");
        }
    }
}

/* Shared AND/OR rows use their complete physical stride for fault IDs.
 * Keep the OR width so array_row can expose only the AND literals. */
/* Pin records and column pairs of every pin; default names */
static void collect_pins(void)
{
    int count = dev_section_count(DEV_SEC_PINS);
    /* Only the synthesized device views have one record per position.
     * Real libraries also carry separate feedback records and aliases. */
    g_jed.npins = (matrix_active() || jed95_active()) ? count : dev_header()[HDR_PINS];
    int limit = g_jed.npins > MAX_PINS ? g_jed.npins : MAX_PINS;
    g_jed.pins = alloc_tracked((limit + 1) * sizeof(*g_jed.pins), "JEDEC pin records");
    g_jed.nsignals = g_jed.npins;
    g_jed.atf = atf_family();
    g_jed.hd = v8_latched();
    g_jed.pal26 = g_jed.nfuses == 7848;
    g_jed.peel = g_jed.feedback_decoder != NULL;
    memset(g_jed.row_mask, 0xff, sizeof(g_jed.row_mask));
    g_jed.ncolumns = 0;
    for (int p = 0; p <= limit; p++) {
        jpin_t *pin = &g_jed.pins[p];
        memset(pin, 0, sizeof(*pin));
        pin->in_rec = pin->reg_rec = pin->column = pin->node = pin->array = pin->off_enable = -1;
        pin->enable = pin->reset = pin->preset = -1;
        pin->bypass = pin->bypass_sym = -1;
        pin->observe = pin->observe_sym = -1;
        pin->sym = pin->out_sym = pin->enable_sym = pin->reset_sym = pin->preset_sym = -1;
        pin->clock = pin->clock_sym = pin->clock_select = pin->clock_select_sym = -1;
        pin->io_rec = pin->io_sym = pin->alias = pin->feedback = -1;
        pin->stored_rec = pin->latch_sym = pin->buffer = pin->buffer_sym = -1;
        snprintf(pin->name, sizeof(pin->name), "P%d", p);
    }
    for (int i = 0; i < count; i++) {
        const uint8_t *rec = dev_pin(i);
        int number = (int)rd16(rec + PIN_NUMBER);
        jpin_t *pin;
        if (number < 1 || number > ((g_jed.pal23 || g_jed.pls || g_jed.pal32 || g_jed.atf || g_jed.v5000) ? MAX_PINS : g_jed.npins)) {
            continue;
        }
        if (number > g_jed.nsignals)
            g_jed.nsignals = number;
        pin = &g_jed.pins[number];
        if (g_jed.v5000) {
            if (rec[4] == 24) pin->stored_rec = (int16_t)i;
            if (rec[4] == 37 && fuse(rd32(rec + PIN_SELECT_FUSE))) pin->io_rec = (int16_t)i;
            if (rec[4] == 52 && !fuse(rd32(rec + PIN_SELECT_FUSE))) pin->io_rec = (int16_t)i;
            if (rec[4] != 0) continue;
            /* Prefer the bidirectional pad view, so disabled outputs can
             * accept external levels even when latch feedback is selected. */
            if (rec[PIN_KIND] == 16) pin->in_rec = (int16_t)i;
        }
        if (g_jed.pal19 && (rec[PIN_EXTENSION] == 0x17 || rec[PIN_EXTENSION] == 0x18))
            pin->stored_rec = (int16_t)i;
        if (g_jed.pal19 && rec[PIN_EXTENSION] != 0) continue;
        if (g_jed.hd && rec[PIN_EXTENSION] == 0x18) pin->stored_rec = (int16_t)i;
        if (g_jed.hd && rec[PIN_EXTENSION] == 0x34) pin->io_rec = (int16_t)i;
        if (g_jed.hd && rec[PIN_EXTENSION] != 0) continue;
        if ((g_jed.pal23 || g_jed.pls || g_jed.pal32 || g_jed.pal26 || g_jed.peel || g_jed.ra10 || g_jed.palg == 18) && rec[PIN_EXTENSION] == 37) pin->io_rec = (int16_t)i;
        if ((g_jed.pal23 || g_jed.pls || g_jed.pal32 || g_jed.pal26 || g_jed.peel || g_jed.ra10 || g_jed.palg == 18) && rec[PIN_EXTENSION] != 0) continue;
        if (g_jed.atf && rec[4] == 37)
            pin->io_rec = (int16_t)i;
        if (g_jed.atf && rec[4] != 0)
            continue;
        if (rec[PIN_KIND] == PIN_KIND_REGISTER_FEEDBACK || ((g_jed.atf || g_jed.pal26 || g_jed.v5000) && rec[PIN_KIND] == 23)) {
            if (pin->reg_rec < 0) {
                pin->reg_rec = (int16_t)i;
            }
        } else if (pin->in_rec < 0) {
            pin->in_rec = (int16_t)i;
        }
        if (g_jed.v5000) {
            unsigned role = DEVV5_PHYSICAL;
            if (v5000_io((unsigned)number, &role) && (role == DEVV5_PRIMARY || role == DEVV5_BUS)) continue;
        }
        if (rec[PIN_TRUE_COL] != rec[PIN_COMP_COL] && (g_jed.pal32 || g_jed.atf || g_jed.v5000 || pin->column < 0)) {
            column_t *c;
            int found = -1;
            for (int k = 0; k < g_jed.ncolumns; k++) {
                if ((g_jed.columns[k].true_col == rec[PIN_TRUE_COL] &&
                     g_jed.columns[k].comp_col == rec[PIN_COMP_COL]) ||
                    (g_jed.columns[k].true_col == rec[PIN_COMP_COL] &&
                     g_jed.columns[k].comp_col == rec[PIN_TRUE_COL])) {
                    found = k;
                    break;
                }
            }
            if (g_jed.v5000) {
                found = -1;
                for (int k = 0; k < g_jed.ncolumns; k++) {
                    const column_t *col = &g_jed.columns[k];
                    int quadrant = rec[PIN_TRUE_COL] >= g_jed.vdecoder->input_column ? 5 : v5000_quadrant(number);
                    if (col->true_col == rec[PIN_TRUE_COL] && col->quadrant == quadrant) found = k;
                }
            }
            if ((g_jed.pal32 || g_jed.atf || g_jed.v5000) && found >= 0) {
                pin->column = (int16_t)found;
                continue;
            }
            if (g_jed.ncolumns >= MAX_COLUMNS) {
                fatal_error(ERR_JEDEC_DEVICE, g_device_name);
            }
            c = &g_jed.columns[g_jed.ncolumns];
            c->true_col = rec[PIN_TRUE_COL];
            c->comp_col = rec[PIN_COMP_COL];
            c->pin = (uint16_t)number;
            c->used = 0;
            c->sym = -1;
            c->quadrant = !g_jed.v5000 || rec[PIN_TRUE_COL] >= g_jed.vdecoder->input_column ?
                          5 : (uint8_t)v5000_quadrant(number);
            pin->column = (int16_t)g_jed.ncolumns++;
        }
    }
    if (g_jed.nsignals < 0 || g_jed.nsignals > limit) {
        fatal_error(ERR_BAD_LIBRARY, g_args[2]);
    }
    if (g_jed.v8) {
        /* The model owns the mode-specific physical column routing. */
        g_jed.ncolumns = 0;
        for (int p = 1; p <= g_jed.nsignals; p++) g_jed.pins[p].column = -1;
        for (unsigned i = 0; i < g_jed.v8->route_count; i++) {
            const devdecode_v8_route_t *r = &g_jed.v8->routes[i];
            if (r->pin == g_jed.power_pin) continue;
            column_t *c = &g_jed.columns[g_jed.ncolumns];
            *c = (column_t){ .true_col = r->high, .comp_col = r->low,
                            .pin = r->pin, .sym = -1 };
            g_jed.pins[r->pin].column = (int16_t)g_jed.ncolumns++;
            if (r->latch_bypass.first != UINT32_MAX) {
                int gate = g_jed.pins[r->latch_gate].in_rec;
                int source = g_jed.pins[r->pin].stored_rec;
                if (gate < 0 || source < 0 || dev_pin(gate)[PIN_KIND] != 21 ||
                    !r->transparent || dev_pin(source)[11] != r->latch_bypass.bits ||
                    rd32(dev_pin(source) + PIN_SELECT_FUSE) != r->latch_bypass.first ||
                    dev_pin(source)[10] == r->latch_bypass.value)
                    fatal_error(ERR_JEDEC_DEVICE, "generated V8 latch controls differ from library");
            }
        }
    }
    if (g_jed.gal20x) {
        g_jed.ncolumns = 0;
        for (int p = 1; p <= g_jed.nsignals; p++) g_jed.pins[p].column = -1;
        for (unsigned i = 0; i < g_jed.gal20x->route_count; i++) {
            const devdecode_xv_route_t *r = &g_jed.gal20x->routes[i];
            column_t *c = &g_jed.columns[g_jed.ncolumns];
            *c = (column_t){ .true_col = r->high, .comp_col = r->low, .pin = r->pin, .sym = -1 };
            g_jed.pins[r->pin].column = (int16_t)g_jed.ncolumns++;
        }
    }
    if (g_jed.plane) {
        g_jed.ncolumns = 0;
        for (int p = 1; p <= g_jed.nsignals; p++) g_jed.pins[p].column = -1;
        for (unsigned i = 0; i < g_jed.plane->route_count; i++) {
            const devdecode_plane_route_t *r = &g_jed.plane->routes[i];
            column_t *c = &g_jed.columns[g_jed.ncolumns];
            *c = (column_t){ .true_col = r->high, .comp_col = r->low, .pin = r->pin, .sym = -1 };
            /* A column without a pin (see megapal_column) */
            if (r->pin) g_jed.pins[r->pin].column = (int16_t)g_jed.ncolumns;
            g_jed.ncolumns++;
        }
    }
    if (g_jed.ecl) {
        g_jed.ncolumns = 0;
        for (int p = 1; p <= g_jed.nsignals; p++) g_jed.pins[p].column = -1;
        for (unsigned i = 0; i < g_jed.ecl->route_count; i++) {
            const devdecode_ecl_route_t *r = &g_jed.ecl->routes[i];
            column_t *c = &g_jed.columns[g_jed.ncolumns];
            *c = (column_t){ .true_col = r->high, .comp_col = r->low, .pin = r->pin, .sym = -1 };
            g_jed.pins[r->pin].column = (int16_t)g_jed.ncolumns++;
        }
    }
    if (g_jed.latch) {
        g_jed.ncolumns = 0;
        for (int p = 1; p <= g_jed.nsignals; p++) g_jed.pins[p].column = -1;
        for (unsigned i = 0; i < g_jed.latch->route_count; i++) {
            const devdecode_latch_route_t *r = &g_jed.latch->routes[i];
            column_t *c = &g_jed.columns[g_jed.ncolumns];
            *c = (column_t){ .true_col = r->high, .comp_col = r->low, .pin = r->pin, .sym = -1 };
            g_jed.pins[r->pin].column = (int16_t)g_jed.ncolumns++;
        }
    }
    if (g_jed.power_pin) {
        /* Keep the disconnected PD columns in the row geometry. They
         * still make a row false when both literals are connected. */
        if (g_jed.ncolumns >= MAX_COLUMNS)
            fatal_error(ERR_JEDEC_DEVICE, g_device_name);
        column_t *c = &g_jed.columns[g_jed.ncolumns];
        if (!g_jed.power && !g_jed.decoder)
            fatal_error(ERR_JEDEC_DEVICE, "missing generated power-down model");
        unsigned column = g_jed.power ? g_jed.power->high : g_jed.decoder->power_high;
        unsigned complement = g_jed.power ? g_jed.power->low :
                              g_jed.decoder->power_low;
        *c = (column_t){ .true_col = column, .comp_col = complement,
                        .pin = (uint16_t)g_jed.power_pin, .sym = -1 };
        g_jed.pins[g_jed.power_pin].column = (int16_t)g_jed.ncolumns++;
    }
}

/* A MegaPAL column that a live term reads, but that has no level:
 * returns 1 for the feedback of a bypassed output, which the data sheet
 * says does not exist (MMI 1986 PAL/PLE Handbook, p. 2-4: "Bypassing a bank
 * of registers eliminates the feedback lines for those outputs"); such a
 * term is unknown unless another literal makes it false. A column without
 * a pin is refused: the catalog gives p64r32pga inputs 29-32 the PGA pins
 * of inputs 25-28, and no source documents the real ones. */
static int megapal_column(const column_t *c)
{
    if (!g_jed.plane) return 0;
    if (!c->pin)
        fatal_error(ERR_JEDEC_FILE, "product terms read array inputs 29-32 (columns 112-126), "
                    "whose p64r32pga pins are not documented");
    const devdecode_plane_cell_t *cell = plane_cell(c->pin);
    return cell && cell->bypass.first != UINT32_MAX && model_choice(cell->bypass);
}

/* Every fuse of a row must be the input of a pin; and mark the inputs that
 * some product term uses. */
static void scan_arrays(void)
{
    uint8_t covered[256] = { 0 };
    for (int c = 0; c < g_jed.ncolumns; c++) {
        covered[g_jed.columns[c].true_col] = 1;
        covered[g_jed.columns[c].comp_col] = 1;
    }
    for (int i = 0; i < node_count(); i++) {
        const uint8_t *a = dev_node(i);
        int width, terms;
        if (a[NODE_TYPE] != NT_ARRAY || !selected_array(a)) {
            continue;
        }
        array_row(a, 0, &width);
        terms = array_terms(a);
        const devdecode_plane_bank_t *bank = plane_bank(a);
        if (g_jed.plane && a[NODE_OR_WIDTH] &&
            (!bank || bank->routing.columns != a[NODE_OR_WIDTH] ||
             (bank->stride == bank->products.columns && bank->routing.first != rd32(a + NODE_OR_FUSE)) || bank->routing.rows != (unsigned)terms))
            fatal_error(ERR_JEDEC_DEVICE, "invalid generated routing geometry");
        if (g_jed.atf && (rd16(a + NODE_ARRAY) >= 512 || terms > 16))
            fatal_error(ERR_JEDEC_DEVICE, "invalid ATF array geometry");
        /* Clock and output-buffer selectors have no AND-plane columns. */
        if ((g_jed.atf || g_jed.hd || g_jed.vp || g_jed.gal20x || g_jed.pal26) && width == 1)
            continue;
        if (!g_jed.atf && !g_jed.v5000 && width != 2 * g_jed.ncolumns) {
            fatal_error(ERR_JEDEC_DEVICE, g_device_name);
        }
        for (int c = 0; !g_jed.v5000 && c < g_jed.ncolumns; c++) {
            if (g_jed.columns[c].true_col >= width || g_jed.columns[c].comp_col >= width) {
                fatal_error(ERR_JEDEC_DEVICE, g_device_name);
            }
        }
        for (int r = 0; r < terms; r++) {
            uint32_t row = array_row(a, r, &width);
            if (row_is_false(row, width)) {
                continue;
            }
            if (g_jed.m16 && a[NODE_OR_WIDTH]) {
                const devdecode_m16_cell_t *c = m16_cell(rd16(a + NODE_NUMBER));
                unsigned column = m16_selected(&c->registered_active) ?
                                  c->registered_column : c->combinational_column;
                if (fuse(row + column)) continue;
            }
            if (bank && bank->routing.columns) {
                unsigned connected = 0;
                for (unsigned c = 0; c < bank->routing.columns; c++)
                    connected += fuse(bank->routing.first + (unsigned)r * bank->routing_stride + c) == bank->connected;
                if (connected > 1 && g_jed.plane->exclusive)
                    fatal_error(ERR_JEDEC_FILE, "PAL product term steered to both outputs");
                if (!connected) continue;
            }
            if (g_jed.v5000 && g_jed.vrows[v5000_array(a)].clock_pin) {
                int clock = g_jed.vrows[v5000_array(a)].clock_pin;
                for (int c = 0; c < g_jed.ncolumns; c++)
                    if (g_jed.columns[c].pin == clock) g_jed.columns[c].used = 1;
            }
            for (int c = 0; g_jed.atf && c < width; c++) {
                if (!covered[c] && !fuse(row + (uint32_t)c))
                    fatal_error(ERR_JEDEC_DEVICE, "device library lacks a used array input");
            }
            for (int c = 0; c < g_jed.ncolumns; c++) {
                if (array_column(a, &g_jed.columns[c], width) &&
                    (fuse(row + g_jed.columns[c].true_col) == 0 || fuse(row + g_jed.columns[c].comp_col) == 0)) {
                    if (g_jed.plc && model_choice(g_jed.plc->controls) &&
                        (g_jed.columns[c].pin == g_jed.plc->clock ||
                         g_jed.columns[c].pin == g_jed.plc->enable))
                        fatal_error(ERR_JEDEC_FILE, "PLC V8 clock or enable pin used as a logic input");
                    if (g_jed.power_pin && g_jed.columns[c].pin == g_jed.power_pin)
                        fatal_error(ERR_JEDEC_FILE, "power-down pin is also used as a logic input");
                    if (megapal_column(&g_jed.columns[c]))
                        g_jed.columns[c].unknown = 1;
                    else
                        g_jed.columns[c].used = 1;
                }
            }
        }
    }
}

enum { PEEL_PAD = DEVDECODE_FEEDBACK_PAD,
       PEEL_SUM = DEVDECODE_FEEDBACK_SUM,
       PEEL_QBAR = DEVDECODE_FEEDBACK_QBAR };

static const devdecode_feedback_cell_t *feedback_cell(int node)
{
    const devdecode_feedback_device_t *d = g_jed.feedback_decoder;
    unsigned pin = rd16(dev_node(node) + NODE_NUMBER);
    uint32_t first = rd32(dev_node(node) + NODE_ROW_FUSE);
    for (unsigned i = 0; i < d->cell_count; i++)
        if (d->cells[i].pin == pin && d->cells[i].output_first == first)
            return &d->cells[i];
    fatal_error(ERR_JEDEC_DEVICE, "invalid internal feedback macrocell");
    return NULL;
}

static int peel_feedback(int node)
{
    const devdecode_feedback_cell_t *cell = feedback_cell(node);
    unsigned output = fuse_bits(cell->output_first, 2);
    unsigned feedback = fuse_bits(cell->feedback_first, cell->feedback_bits);
    unsigned source = cell->sources[output][feedback];
    if (source == DEVDECODE_FEEDBACK_INVALID)
        fatal_error(ERR_JEDEC_FILE, "reserved PEEL feedback selection");
    return (int)source;
}

/* Both asynchronous terms tied high bypass the asynchronous register permanently.
 * Dynamic control terms retain the register and are evaluated by its cell. */
static int ra10_bypass(int node)
{
    const devdecode_pal_async_cell_t *cell = pal_async_cell(rd16(dev_node(node) + NODE_NUMBER));
    if (!cell) fatal_error(ERR_JEDEC_DEVICE, "missing generated asynchronous PAL cell");
    const devdecode_products_t controls[] = {cell->reset, cell->preset};
    for (unsigned i = 0; i < sizeof(controls) / sizeof(controls[0]); i++) {
        if (controls[i].rows != 1)
            fatal_error(ERR_JEDEC_DEVICE, "invalid asynchronous PAL control product");
        for (unsigned col = 0; col < controls[i].columns; col++)
            if (!fuse(controls[i].first + col)) return 0;
    }
    return 1;
}

/* What the fuses make of every macrocell.  A pin is an output if the
 * select and configuration fuses of one of its node records have the
 * values of that record.  A macrocell without a product term whose output
 * enable term is always false is an input (it is an unused macrocell, or
 * one that a compiler turned off for a pin used as an input), unless it is
 * a register that product terms read back. */
static int model_node(unsigned pin, int type, int polarity);
static void model_array(int array, devdecode_products_t products);

static void configure_v8_macrocells(void)
{
    const devdecode_v8_t *d = g_jed.v8;
    if (d->mode == DEVDECODE_V8_REGISTERED) {
        int clock = g_jed.pins[d->clock_pin].in_rec;
        int enable = g_jed.pins[d->enable_pin].in_rec;
        if (clock < 0 || enable < 0 || dev_pin(clock)[PIN_KIND] != PIN_KIND_CLOCK ||
            dev_pin(enable)[PIN_KIND] != PIN_KIND_ENABLE ||
            (dev_header()[0x2e] == 4) != d->enable_active)
            fatal_error(ERR_JEDEC_DEVICE, "generated V8 global controls differ from library");
    }
    for (unsigned i = 0; i < d->cell_count; i++) {
        const devdecode_v8_cell_t *c = &d->cells[i];
        jpin_t *pin = &g_jed.pins[c->pin];
        int registered = d->mode == DEVDECODE_V8_REGISTERED && model_choice(c->registered);
        int d_type = c->register_d.first == UINT32_MAX ? c->register_d.value :
                     model_choice(c->register_d);
        int type = d_type ? NT_REGISTER : NT_TOGGLE;
        int node = model_node(c->pin, registered ? type : NT_COMBINATORIAL,
                              model_choice(c->polarity) ? 7 : 6);
        pin->array = (int16_t)rd16(dev_node(node) + NODE_ARRAY);
        model_array(pin->array, registered || d->mode == DEVDECODE_V8_SIMPLE ?
                    c->registered_terms : c->combinational_terms);
        if ((d->mode == DEVDECODE_V8_SIMPLE && !model_choice(c->simple_output)) ||
            (d->mode == DEVDECODE_V8_COMPLEX && !d->complex_always && model_choice(c->registered)))
            continue;
        pin->node = (int16_t)node;
        if (!registered && d->mode != DEVDECODE_V8_SIMPLE) {
            int enable = related_node(node, NT_ENABLE);
            if (enable < 0) fatal_error(ERR_JEDEC_DEVICE, "missing V8 output enable");
            model_array(rd16(dev_node(enable) + NODE_ARRAY), c->enable_terms);
        }
    }
}

static void configure_xv_macrocells(void)
{
    for (unsigned i = 0; i < g_jed.gal20x->cell_count; i++) {
        const devdecode_xv_cell_t *c = &g_jed.gal20x->cells[i];
        int split = model_choice(c->split);
        int inverse = c->output_inverted ^ !model_choice(c->polarity);
        int polarity = split ? (c->output_inverted ? 1 : 2) : (inverse ? 6 : 7);
        int node = model_node(c->pin, model_choice(c->registered) ? NT_REGISTER : NT_COMBINATORIAL, polarity);
        jpin_t *pin = &g_jed.pins[c->pin];
        pin->node = (int16_t)node;
        pin->array = (int16_t)rd16(dev_node(node) + NODE_ARRAY);
        model_array(pin->array, split ? c->xor_terms : c->sum);
        if (!split) {
            int enable = related_node(node, NT_ENABLE);
            if (enable < 0) fatal_error(ERR_JEDEC_DEVICE, "missing generated XV output enable");
            model_array(rd16(dev_node(enable) + NODE_ARRAY), c->enable);
        }
    }
}

static void configure_plane_macrocells(void)
{
    for (unsigned i = 0; i < g_jed.plane->cell_count; i++) {
        const devdecode_plane_cell_t *c = &g_jed.plane->cells[i];
        int function = c->gate ? (model_choice(c->latch) ? NT_LATCH : NT_COMBINATORIAL) :
                       c->bypass.first != UINT32_MAX ?
                       (model_choice(c->bypass) ? NT_COMBINATORIAL : NT_REGISTER) : c->function;
        int polarity = c->gate ? 2 : model_choice(c->polarity) ? 7 : 6;
        int node = model_node(c->pin, function, polarity);
        jpin_t *pin = &g_jed.pins[c->pin];
        pin->array = (int16_t)rd16(dev_node(node) + NODE_ARRAY);
        model_array(pin->array, g_jed.plane->banks[c->bank].products);
        if (model_choice(c->input)) continue;
        pin->node = (int16_t)node;
        if (c->enable.rows) {
            int enable = related_node(node, NT_ENABLE);
            if (enable < 0) fatal_error(ERR_JEDEC_DEVICE, "missing generated bank output enable");
            model_array(rd16(dev_node(enable) + NODE_ARRAY), c->enable);
        }
    }
}

static void configure_ecl_macrocells(void)
{
    for (unsigned i = 0; i < g_jed.ecl->cell_count; i++) {
        const devdecode_ecl_cell_t *c = &g_jed.ecl->cells[i];
        int polarity = c->fixed_polarity ? c->fixed_polarity : model_choice(c->polarity) ? 7 : 6;
        int node = model_node(c->pin, c->function, polarity);
        jpin_t *pin = &g_jed.pins[c->pin];
        pin->node = (int16_t)node;
        pin->array = (int16_t)rd16(dev_node(node) + NODE_ARRAY);
        model_array(pin->array, c->products);
    }
}

static void configure_latch_macrocells(void)
{
    for (unsigned i = 0; i < g_jed.latch->cell_count; i++) {
        const devdecode_latch_cell_t *c = &g_jed.latch->cells[i];
        int node = model_node(c->pin, NT_LATCH, c->polarity);
        jpin_t *pin = &g_jed.pins[c->pin];
        pin->node = (int16_t)node;
        pin->array = (int16_t)rd16(dev_node(node) + NODE_ARRAY);
        model_array(pin->array, c->products);
    }
}

static void configure_macrocells(void)
{
    if (g_jed.v8) configure_v8_macrocells();
    if (g_jed.gal20x) configure_xv_macrocells();
    if (g_jed.plane) configure_plane_macrocells();
    if (g_jed.ecl) configure_ecl_macrocells();
    if (g_jed.latch) configure_latch_macrocells();
    for (int i = 0; !g_jed.v8 && !g_jed.gal20x && !g_jed.plane && !g_jed.ecl && !g_jed.latch &&
                    i < node_count(); i++) {
        const uint8_t *n = dev_node(i);
        int number = (int)rd16(n + NODE_NUMBER);
        jpin_t *pin;
        if ((n[NODE_TYPE] != NT_COMBINATORIAL && n[NODE_TYPE] != NT_REGISTER &&
             !(g_jed.hd && n[NODE_TYPE] == NT_TOGGLE) &&
             !(g_jed.ecl_latch && n[NODE_TYPE] == NT_LATCH) &&
             !(g_jed.ra10 && n[NODE_TYPE] == NT_ASYNC_REGISTER)) || number < 1 ||
            number > g_jed.npins || (n[NODE_ROW_WIDTH] == 0 && n[NODE_CFG_BITS] == 0 &&
                                    !simple_pal_fuses(g_jed.nfuses) && !g_jed.fixed_pal)) {
            continue;
        }
        /* Fixed registered cells also have an inactive combinational
         * compiler record. Only the real cell has a defined polarity. */
        if (g_jed.pal32 && n[NODE_TYPE] != NT_REGISTER)
            continue;
        if (g_jed.fixed_pal && n[NODE_POLARITY] == 0)
            continue;
        if (g_jed.ra10 && (n[NODE_TYPE] == NT_COMBINATORIAL) != ra10_bypass(i))
            continue;
        pin = &g_jed.pins[number];
        if (pin->array < 0) {
            pin->array = (int16_t)rd16(n + NODE_ARRAY);
        }
        if (pin->node >= 0) {
            continue;
        }
        if (g_jed.pal_controls && g_jed.pal_controls->family == DEVDECODE_PAL_PU) {
            const devdecode_pal_cell_t *cell = pal_control((unsigned)number);
            if (!cell) fatal_error(ERR_JEDEC_DEVICE, "missing generated PAL universal cell");
            if ((n[NODE_TYPE] == NT_REGISTER) == model_choice(cell->registered) &&
                n[NODE_POLARITY] == (model_choice(cell->polarity) ? 7 : 6))
                pin->node = (int16_t)i;
            continue;
        }
        const devdecode_pal_async_cell_t *storage = pal_async_cell((unsigned)number);
        if (storage) {
            if (n[NODE_POLARITY] == (model_choice(storage->polarity) ? 7 : 6))
                pin->node = (int16_t)i;
            continue;
        }
        unsigned selection = rd16(n + NODE_SEL_VALUE);
        uint32_t first = rd32(n + NODE_ROW_FUSE);
        unsigned select_width = g_jed.peel ? 2 : n[NODE_ROW_WIDTH];
        if (g_jed.peel) selection &= 3;
        unsigned actual = selection >> 8 ?
            fuse(first) | (fuse_bits(first + 1 + (selection >> 8), select_width - 1) << 1) :
            fuse_bits(first, select_width);
        if (n[NODE_ROW_WIDTH] != 0 && actual != (selection & 255)) {
            continue;
        }
        if (n[NODE_CFG_BITS] != 0 &&
            fuse_bits(rd32(n + NODE_CFG_FUSE), n[NODE_CFG_BITS]) != n[NODE_CFG_VALUE]) {
            continue;
        }
        pin->node = (int16_t)i;
    }
    for (int p = 1; p <= g_jed.npins; p++) {
        jpin_t *pin = &g_jed.pins[p];
        const uint8_t *n;
        int registered;
        if (pin->node < 0) {
            continue;
        }
        n = dev_node(pin->node);
        registered = registered_node(pin->node);
        /* The PAL16R4 ALCC catalog classifies pin 10 as register feedback,
         * but its fixed combinational cell reads the pad. Retain that pin
         * record even when its data and enable terms leave it an input. */
        if (g_jed.fixed_pal && !registered && pin->in_rec < 0)
            pin->in_rec = pin->reg_rec;
        pin->enable = (int16_t)related_node(pin->node, NT_ENABLE);
        if (g_jed.pal32) {
            /* The compiler's bypass link targets its combinational alias;
             * physically the product controls the registered pad too. */
            for (int i = 0; i < node_count(); i++) {
                const uint8_t *control = dev_node(i);
                if (control[NODE_TYPE] == NT_BYPASS && rd16(control + NODE_NUMBER) == (unsigned)p)
                    pin->bypass = (int16_t)i;
            }
        }
        int feedback_register = registered && !g_jed.ra10;
        if (g_jed.pal26)
            feedback_register = pal_feedback(pal_control((unsigned)p)) == DEVDECODE_PAL_QBAR;
        if (g_jed.peel)
            feedback_register = peel_feedback(pin->node) != PEEL_PAD;
        if (g_jed.palg == 18)
            feedback_register = pal_feedback(pal_control((unsigned)p)) == DEVDECODE_PAL_QBAR;
        if (g_jed.gal20x && gal20x_xor(p)) {
            g_jed.global_enable = g_jed.gal20x->disable;
            pin->enable = -1;
            for (int i = 0; i < node_count(); i++) {
                const uint8_t *e = dev_node(i);
                if (e[NODE_TYPE] == NT_ENABLE_SELECT && rd16(e + NODE_NUMBER) == (unsigned)p)
                    pin->enable = (int16_t)i;
            }
        }
        if (!g_jed.pal32 && (!g_jed.gal20x || !gal20x_xor(p)) &&
            (g_jed.steering || g_jed.m16 || g_jed.pla ? !node_has_terms(pin->node) :
             array_rows((int)rd16(n + NODE_ARRAY)) == 0) && pin->enable >= 0 &&
            array_rows((int)rd16(dev_node(pin->enable) + NODE_ARRAY)) == 0 &&
            !(feedback_register && pin->column >= 0 && g_jed.columns[pin->column].used)) {
            pin->off_enable = pin->enable;
            pin->node = pin->enable = -1;
            continue;
        }
        const devdecode_plane_cell_t *plane = plane_cell(p);
        if (plane && plane->gate && registered) {
            int column = g_jed.pins[plane->gate].column;
            if (column < 0)
                fatal_error(ERR_JEDEC_DEVICE, "missing generated latch gate");
            g_jed.columns[column].used = 1;
        }
        if (registered) {
            /* a reset or preset term that is always false is left out, as
             * in a design that has none */
            pin->reset = (int16_t)related_node(pin->node, g_jed.pal32 ? NT_SYNC_RESET : NT_RESET);
            if (pin->reset >= 0 && array_rows((int)rd16(dev_node(pin->reset) + NODE_ARRAY)) == 0) {
                pin->reset = -1;
            }
            pin->preset = (int16_t)related_node(pin->node, NT_PRESET);
            if (pin->preset < 0) pin->preset = (int16_t)related_node(pin->node, NT_ASYNC_PRESET);
            if (g_jed.ra10)
                pin->clock = (int16_t)related_node(pin->node, NT_CLOCK);
            if (pin->preset >= 0 && array_rows((int)rd16(dev_node(pin->preset) + NODE_ARRAY)) == 0) {
                pin->preset = -1;
            }
        }
    }
}

/* PAL23S8 uses independent output and feedback selectors. The four
 * configurable cells retain Q even when their pads use combinational D.
 * Keep that Q in a separate numbered register when feedback selects it. */
static void sequence_array(int node, devdecode_products_t span)
{
    const uint8_t *a = node < 0 ? NULL : array_record(rd16(dev_node(node) + NODE_ARRAY));
    if (!a || rd32(a + NODE_ROW_FUSE) != span.first ||
        rd16(a + NODE_MAX_TERMS) != span.rows || a[NODE_ROW_WIDTH] != span.columns)
        fatal_error(ERR_JEDEC_DEVICE, "generated PAL product binding differs from library");
}

static void configure_pal23s8(void)
{
    const devdecode_pal_sequence_t *d = g_jed.pal_sequence;
    if (!d) fatal_error(ERR_JEDEC_DEVICE, "missing generated PAL storage model");
    unsigned retained = 0;
    for (unsigned i = 0; i < d->cell_count; i++) {
        const devdecode_pal_sequence_cell_t *c = &d->cells[i];
        unsigned p = c->pin;
        jpin_t *pin = &g_jed.pins[p];
        int type = model_choice(c->combinational) ? NT_COMBINATORIAL : NT_REGISTER;
        int polarity = p <= d->pins ? (model_choice(c->polarity) ? 7 : 6) : 4;
        if (c->combinational.first != UINT32_MAX) retained++;
        pin->observe_target = c->observe_node;
        for (int n = 0; n < node_count(); n++) {
            const uint8_t *r = dev_node(n);
            if (rd16(r + NODE_NUMBER) != p) continue;
            if (r[NODE_TYPE] == type && r[NODE_POLARITY] == polarity) {
                pin->node = (int16_t)n;
                pin->array = (int16_t)rd16(r + NODE_ARRAY);
            }
            if (r[NODE_TYPE] == NT_ENABLE && c->enable.rows &&
                r[NODE_POLARITY] == (model_choice(c->enable_low) ? 6 : 7))
                pin->enable = (int16_t)n;
            if (r[NODE_TYPE] == NT_RESET) pin->reset = (int16_t)n;
            if (r[NODE_TYPE] == NT_PRESET) pin->preset = (int16_t)n;
            if (r[NODE_TYPE] == NT_OBSERVE && i == 0) pin->observe = (int16_t)n;
        }
        sequence_array(pin->node, c->data);
        sequence_array(pin->reset, c->reset);
        sequence_array(pin->preset, c->preset);
        if (c->enable.rows) sequence_array(pin->enable, c->enable);
        if (i == 0) sequence_array(pin->observe, d->observation);
    }
    int np = dev_section_count(DEV_SEC_PINS), nn = node_count();
    int nc = dev_section_count(SEC_CONNECTIONS);
    unsigned next_group = 1, last_signal = (unsigned)g_jed.nsignals;
    for (int i = 0; i < nc; i++) {
        unsigned group = rd16(dev_section(SEC_CONNECTIONS) + i * CONN_SIZE + 7);
        if (group >= next_group) next_group = group + 1;
    }
    size_t old_size = device_image_size(), at = old_size;
    size_t size = old_size + (np + retained) * DEV_PIN_REC_SIZE +
                  (nn + retained) * DEV_NODE_REC_SIZE + (nc + 6 * retained) * CONN_SIZE;
    uint8_t *image = alloc_tracked(size, "PAL retained feedback");
    memcpy(image, g_dev_rec, old_size);
    const int sections[] = {DEV_SEC_PINS, DEV_SEC_NODES, SEC_CONNECTIONS};
    const int counts[] = {np, nn, nc};
    const int capacities[] = {np + (int)retained, nn + (int)retained, nc + 6 * (int)retained};
    const int widths[] = {DEV_PIN_REC_SIZE, DEV_NODE_REC_SIZE, CONN_SIZE};
    for (int k = 0; k < 3; k++) {
        memcpy(image + at, dev_section(sections[k]), (size_t)counts[k] * widths[k]);
        wr32(image + sections[k] * DL_SECTION_HEADER_SIZE + 8, (uint32_t)at);
        wr16(image + sections[k] * DL_SECTION_HEADER_SIZE + 2, (uint16_t)capacities[k]);
        at += (size_t)capacities[k] * widths[k];
    }
    use_device_image(image, size);
    for (unsigned p = 1; p <= d->pins; p++) {
        const devdecode_pal_sequence_cell_t *c = NULL;
        for (unsigned i = 0; i < d->outputs; i++)
            if (d->cells[i].pin == p) c = &d->cells[i];
        if (!c || c->combinational.first == UINT32_MAX) continue;
        unsigned buried = ++last_signal;
        if (!model_choice(c->combinational) || model_choice(c->pad_feedback)) continue;
        if (buried > MAX_PINS) fatal_error(ERR_JEDEC_DEVICE, "too many retained PAL registers");
        jpin_t *pin = &g_jed.pins[p], *tap = &g_jed.pins[buried];
        pin->feedback = (int16_t)buried;
        g_jed.nsignals = (int)buried;
        if (pin->reg_rec < 0) fatal_error(ERR_JEDEC_DEVICE, "missing PAL register feedback");
        uint8_t *pr = (uint8_t *)dev_section(DEV_SEC_PINS) + np * DEV_PIN_REC_SIZE;
        memcpy(pr, dev_pin(pin->reg_rec), DEV_PIN_REC_SIZE);
        wr16(pr + PIN_NUMBER, (uint16_t)buried);
        tap->in_rec = tap->reg_rec = (int16_t)np++;
        tap->array = pin->array;
        tap->node = (int16_t)nn;
        tap->reset = pin->reset;
        tap->preset = pin->preset;
        uint8_t *n = (uint8_t *)dev_section(DEV_SEC_NODES) + nn++ * DEV_NODE_REC_SIZE;
        memset(n, 0, DEV_NODE_REC_SIZE);
        wr16(n + NODE_ARRAY, (uint16_t)tap->array);
        wr16(n + NODE_NUMBER, (uint16_t)buried);
        n[NODE_TYPE] = NT_REGISTER;
        n[NODE_POLARITY] = 7; /* raw Q */
        n[37] = 1;
        int clock = g_jed.pins[c->clock_pin].in_rec;
        if (clock < 0) fatal_error(ERR_JEDEC_DEVICE, "missing PAL clock pin");
        const unsigned array[] = {rd16(dev_pin(clock)),
            rd16(dev_node(pin->reset) + NODE_ARRAY), rd16(dev_node(pin->preset) + NODE_ARRAY)};
        const unsigned role[] = {NT_CLOCK, NT_RESET, NT_PRESET};
        for (unsigned k = 0; k < 3; k++) {
            uint8_t *links = (uint8_t *)dev_section(SEC_CONNECTIONS) + nc * CONN_SIZE;
            memset(links, 0, 2 * CONN_SIZE);
            unsigned group = next_group++;
            wr16(links, (uint16_t)tap->array);
            wr16(links+2, (uint16_t)buried);
            links[5] = NT_REGISTER;
            wr16(links+7, (uint16_t)group);
            links += CONN_SIZE;
            wr16(links, (uint16_t)array[k]);
            wr16(links+2, (uint16_t)(k ? p : c->clock_pin));
            links[5] = (uint8_t)role[k];
            wr16(links+7, (uint16_t)group);
            links[9] = 1;
            links[10] = k == 0;
            nc += 2;
        }
    }
    wr16(image + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)np);
    wr16(image + DEV_SEC_NODES * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nn);
    wr16(image + SEC_CONNECTIONS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nc);
}

/* The model names each register alias and its physical output. Runtime
 * state retains the ordinary symbols, never generated-model pointers. */
static void configure_pal_async(void)
{
    const devdecode_pal_async_t *d = g_jed.pal_async;
    if (!d) fatal_error(ERR_JEDEC_DEVICE, "missing generated PAL asynchronous model");
    for (unsigned i = 0; i < d->cell_count; i++) {
        const devdecode_pal_async_cell_t *c = &d->cells[i];
        jpin_t *pin = &g_jed.pins[c->pin];
        if (pin->node < 0) continue;
        int control_node = pin->node;
        if (g_jed.ra10)
            for (int n = 0; n < node_count(); n++)
                if (rd16(dev_node(n) + NODE_NUMBER) == c->pin &&
                    dev_node(n)[NODE_TYPE] == NT_ASYNC_REGISTER) { control_node = n; break; }
        devdecode_products_t data = c->data;
        if (c->xor_term.rows) {
            data.first = c->xor_term.first;
            data.rows += c->xor_term.rows;
        }
        sequence_array(pin->node, data);
        sequence_array(related_node(pin->node, NT_ENABLE), c->enable);
        sequence_array(related_node(pin->node, g_jed.pal32 ? NT_SYNC_RESET : NT_RESET), c->reset);
        sequence_array(related_node(pin->node, NT_ASYNC_PRESET), c->preset);
        if (c->clock.rows) sequence_array(related_node(control_node, NT_CLOCK), c->clock);
        if (c->bypass.rows) sequence_array(pin->bypass, c->bypass);
        if (c->alias) {
            jpin_t *alias = &g_jed.pins[c->alias];
            if (alias->reg_rec < 0 || !registered_node(pin->node))
                fatal_error(ERR_JEDEC_DEVICE, "PAL alias has no physical register");
            alias->alias = (int16_t)c->pin;
        }
    }
}

/* ATF macrocells have a pin input, two register feedback inputs and two
 * overlapping sums. The numbered alias of the first register must share
 * its state with the registered pin. Keep the library's cell models and
 * connection records, and select the physical rows feeding each sum.
 * Routing follows the Logic Options in Microchip DS20006641 (ATF750C)
 * and the output logic diagrams in Atmel 0777 (ATF2500C). */
static int atf_node(int number, int type)
{
    for (int i = 0; i < node_count(); i++) {
        const uint8_t *n = dev_node(i);
        if ((int)rd16(n + NODE_NUMBER) == number && n[NODE_TYPE] == type)
            return i;
    }
    return -1;
}

static int model_node(unsigned pin, int type, int polarity)
{
    for (int i = 0; i < node_count(); i++) {
        const uint8_t *n = dev_node(i);
        if (rd16(n + NODE_NUMBER) == pin && n[NODE_TYPE] == type &&
            (polarity < 0 || n[NODE_POLARITY] == polarity)) return i;
    }
    fatal_error(ERR_JEDEC_DEVICE, "generated device model lacks a library function");
    return -1;
}

static void model_array(int array, devdecode_products_t products)
{
    const uint8_t *a = array_record(array);
    const devdecode_plane_bank_t *bank = a ? plane_bank(a) : NULL;
    if (!a || rd32(a + NODE_ROW_FUSE) != products.first ||
        rd16(a + NODE_MAX_TERMS) != products.rows ||
        (bank ? bank->products.columns : a[NODE_ROW_WIDTH]) != products.columns)
        fatal_error(ERR_JEDEC_DEVICE, "generated product binding differs from library");
}

static void configure_atf(void)
{
    const devdecode_device_t *d = g_jed.decoder;
    for (unsigned i = 0; i < d->cell_count; i++) {
        const devdecode_cell_t *c = &d->cells[i];
        int combinational = model_choice(c->output);
        int primary_type = model_choice(c->reg[0].type) ? NT_TOGGLE : NT_REGISTER;
        int secondary_type = model_choice(c->reg[1].type) ? NT_TOGGLE : NT_REGISTER;
        int numbers[3] = {c->pin, c->reg[0].pin, c->reg[1].pin};
        int types[3] = {combinational ? NT_COMBINATORIAL : primary_type, primary_type, secondary_type};
        for (int role = 0; role < 3; role++) {
            jpin_t *pin = &g_jed.pins[numbers[role]];
            pin->node = (int16_t)model_node(numbers[role], types[role],
                                          role ? -1 : model_choice(c->polarity) ? 7 : 6);
            pin->array = (int16_t)rd16(dev_node(pin->node) + NODE_ARRAY);
        }
        jpin_t *pin = &g_jed.pins[c->pin], *alias = &g_jed.pins[c->reg[0].pin];
        model_array(pin->array, c->products);
        model_array(alias->array, c->reg[0].data);
        model_array(g_jed.pins[c->reg[1].pin].array, c->reg[1].data);
        unsigned route = fuse_bits(c->routing.first, c->routing.bits);
        unsigned index = ((unsigned)(secondary_type == NT_TOGGLE) * 2 + combinational);
        index = (index << c->routing.bits) | route;
        if (c->row_masks[index] == UINT32_MAX)
            fatal_error(ERR_JEDEC_FILE, "ATF routing encoding is not defined by the device model");
        g_jed.row_mask[pin->array] = c->row_masks[index];
        if (c->bypass_modes & (1u << route)) {
            jpin_t *secondary = &g_jed.pins[c->reg[1].pin];
            ((uint8_t *)dev_node(secondary->node))[NODE_TYPE] = NT_COMBINATORIAL;
        }
        pin->enable = (int16_t)related_node(pin->node, NT_ENABLE);
        if (pin->enable < 0) fatal_error(ERR_JEDEC_DEVICE, "missing ATF output enable");
        model_array(rd16(dev_node(pin->enable) + NODE_ARRAY), c->enable);
        if (!combinational) {
            if (!array_rows(rd16(dev_node(pin->enable) + NODE_ARRAY))) {
                alias->array = pin->array;
                pin->node = pin->enable = -1;
            } else {
                alias->alias = c->pin;
                alias->node = -1;
            }
        }
        for (unsigned role = 0; role < 3; role++) {
            jpin_t *state = &g_jed.pins[numbers[role]];
            const devdecode_register_t *r = &c->reg[role == 2];
            if (!registered_node(state->node)) continue;
            state->reset = (int16_t)related_node(state->node, NT_RESET);
            state->preset = (int16_t)related_node(state->node, NT_PRESET);
            state->clock = (int16_t)model_node(numbers[role], NT_CLOCK, -1);
            if (state->reset < 0 || state->preset < 0)
                fatal_error(ERR_JEDEC_DEVICE, "missing ATF register control");
            model_array(rd16(dev_node(state->reset) + NODE_ARRAY), r->reset);
            model_array(rd16(dev_node(state->preset) + NODE_ARRAY), r->preset);
            model_array(rd16(dev_node(state->clock) + NODE_ARRAY), r->clock_terms);
            if (model_choice(r->clock)) {
                unsigned array;
                if (r->clock_gated) {
                    array = rd16(dev_node(state->clock) + NODE_ARRAY);
                } else {
                    state->clock_select = (int16_t)model_node(numbers[role], NT_CLOCK_SELECT, -1);
                    array = rd16(dev_node(state->clock_select) + NODE_ARRAY);
                }
                if (array >= sizeof(g_jed.gated_clock))
                    fatal_error(ERR_JEDEC_DEVICE, "ATF clock array out of range");
                g_jed.gated_clock[array] = r->clock_pin;
            }
        }
        if (pin->node >= 0 && combinational && !array_rows(rd16(dev_node(pin->enable))))
            pin->node = pin->enable = -1;
    }
}

static void configure_v5000(void)
{
    for (int p = 1; p <= g_jed.nsignals; p++) {
        jpin_t *pin = &g_jed.pins[p];
        if (g_jed.valias[p] >= 0) {
            pin->alias = g_jed.valias[p];
            continue;
        }
        if (p > g_jed.npins && pin->in_rec < 0) pin->in_rec = pin->reg_rec;
        for (int i = 0; i < node_count(); i++) {
            const uint8_t *n = dev_node(i);
            if (rd16(n + NODE_NUMBER) != (unsigned)p) continue;
            switch (n[NODE_TYPE]) {
            case NT_COMBINATORIAL: case NT_REGISTER: case NT_TOGGLE:
                pin->node = (int16_t)i;
                pin->array = (int16_t)rd16(n + NODE_ARRAY);
                break;
            case NT_ENABLE: pin->enable = (int16_t)i; break;
            case NT_CLOCK: pin->clock = (int16_t)i; break;
            case NT_RESET: pin->reset = (int16_t)i; break;
            case NT_ASYNC_PRESET: pin->preset = (int16_t)i; break;
            }
        }
    }
}

/* Only retained circuitry contributes inputs or storage to a proof. This
 * also keeps unused flip-flops from making a combinational map stateful. */
static void retain_v5000(void)
{
    uint8_t used[MAX_PINS + 1] = {0};
    for (int p = 1; p <= g_jed.nsignals; p++)
        used[p] = g_jed.pins[p].node >= 0 && (p <= g_jed.npins || g_jed.pins[p].named);
    for (int c = 0; c < g_jed.ncolumns; c++) g_jed.columns[c].used = 0;
    int changed;
    do {
        changed = 0;
        for (int p = 1; p <= g_jed.nsignals; p++) {
            if (!used[p]) continue;
            const jpin_t *pin = &g_jed.pins[p];
            if (pin->alias >= 0 && !used[pin->alias]) {
                used[pin->alias] = 1;
                changed = 1;
            }
            const int nodes[] = {pin->node, pin->enable, pin->clock, pin->reset, pin->preset};
            for (unsigned k = 0; k < sizeof(nodes) / sizeof(nodes[0]); k++) {
                if (nodes[k] < 0) continue;
                int array = rd16(dev_node(nodes[k]) + NODE_ARRAY);
                const uint8_t *a = array_record(array);
                if (!a) fatal_error(ERR_JEDEC_DEVICE, "ATV5000 node without its array");
                array = v5000_array(a);
                for (int r = 0, terms = array_terms(a); r < terms; r++) {
                    int width;
                    uint32_t row = array_row(a, r, &width);
                    if (row_is_false(row, width)) continue;
                    int clock = g_jed.vrows[array].clock_pin;
                    for (int c = 0; c < g_jed.ncolumns; c++) {
                        column_t *col = &g_jed.columns[c];
                        if (col->pin != clock && (!array_column(a, col, width) ||
                            (fuse(row + col->true_col) && fuse(row + col->comp_col)))) continue;
                        col->used = 1;
                        int source = col->pin;
                        if (source <= g_jed.npins && g_jed.pins[source].reg_rec >= 0) {
                            const devdecode_v5_io_t *cell = v5000_io((unsigned)source, NULL);
                            if (!cell) fatal_error(ERR_JEDEC_DEVICE, "missing ATV5000 feedback cell");
                            if (col->true_col < g_jed.vdecoder->input_column) source = cell->primary;
                            else if (v5000_bus_selected(cell)) source = cell->bus;
                            else if (model_choice(cell->latch)) {
                                unsigned latch_clock = cell->latch_clock;
                                for (int j = 0; j < g_jed.ncolumns; j++)
                                    if (g_jed.columns[j].pin == latch_clock) g_jed.columns[j].used = 1;
                            }
                        }
                        if (!used[source]) { used[source] = 1; changed = 1; }
                    }
                }
            }
        }
    } while (changed);
    for (int p = g_jed.npins + 1; p <= g_jed.nsignals; p++) {
        jpin_t *pin = &g_jed.pins[p];
        if (used[p]) continue;
        pin->node = pin->alias = pin->array = -1;
        pin->reset = pin->preset = pin->clock = -1;
    }
}

/* A combinational PAL26V12 output may feed back its independent D
 * register. Give that storage a buried node in the private simulation
 * image. The installed library and its compiler records remain unchanged. */
static void configure_pal26(void)
{
    const devdecode_pal_controls_t *d = g_jed.pal_controls;
    int np = dev_section_count(DEV_SEC_PINS), nn = node_count();
    int nc = dev_section_count(SEC_CONNECTIONS);
    unsigned next_group = 0;
    for (int i = 0; i < nc; i++) {
        unsigned group = rd16(dev_section(SEC_CONNECTIONS) + i * CONN_SIZE + 7);
        if (group >= next_group) next_group = group + 1;
    }
    size_t old_size = device_image_size(), at = old_size;
    size_t size = old_size + (np + d->cell_count) * DEV_PIN_REC_SIZE +
                  (nn + 4 * d->cell_count) * DEV_NODE_REC_SIZE + (nc + 6 * d->cell_count) * CONN_SIZE;
    uint8_t *image = alloc_tracked(size, "PAL26V12 feedback registers");
    memcpy(image, g_dev_rec, old_size);
    const int sections[] = {DEV_SEC_PINS, DEV_SEC_NODES, SEC_CONNECTIONS};
    const int counts[] = {np, nn, nc};
    const int extra[] = {d->cell_count, 4 * d->cell_count, 6 * d->cell_count};
    const int widths[] = {DEV_PIN_REC_SIZE, DEV_NODE_REC_SIZE, CONN_SIZE};
    for (int k = 0; k < 3; k++) {
        memcpy(image + at, dev_section(sections[k]), (size_t)counts[k] * widths[k]);
        wr32(image + sections[k] * DL_SECTION_HEADER_SIZE + 8, (uint32_t)at);
        at += (size_t)(counts[k] + extra[k]) * widths[k];
    }
    use_device_image(image, size);
    for (unsigned mc = 0; mc < d->cell_count; mc++) {
        const devdecode_pal_cell_t *cell = &d->cells[mc];
        int p = cell->pin;
        jpin_t *pin = &g_jed.pins[p];
        if (pin->node < 0) continue;
        int ck = atf_node(p, NT_CLOCK_SELECT);
        if (registered_node(pin->node)) {
            pin->clock_select = (int16_t)ck;
            continue;
        }
        if (pal_feedback(cell) != DEVDECODE_PAL_QBAR || pin->column < 0 || !g_jed.columns[pin->column].used)
            continue;
        int buried = d->pins + 1 + (int)mc;
        jpin_t *reg = &g_jed.pins[buried];
        pin->feedback = (int16_t)buried;
        if (buried > g_jed.nsignals) g_jed.nsignals = buried;
        uint8_t *pr = (uint8_t *)dev_section(DEV_SEC_PINS) + np * DEV_PIN_REC_SIZE;
        memcpy(pr, dev_pin(pin->reg_rec), DEV_PIN_REC_SIZE);
        wr16(pr + PIN_NUMBER, (uint16_t)buried);
        reg->in_rec = reg->reg_rec = (int16_t)np++;
        reg->array = pin->array;
        const int types[] = {NT_REGISTER, NT_RESET, NT_PRESET, NT_CLOCK_SELECT};
        int16_t *targets[] = {&reg->node, &reg->reset, &reg->preset, &reg->clock_select};
        for (int k = 0; k < 4; k++) {
            int source = atf_node(p, types[k]);
            if (source < 0) fatal_error(ERR_JEDEC_DEVICE, "missing PAL26V12 register control");
            uint8_t *n = (uint8_t *)dev_section(DEV_SEC_NODES) + nn * DEV_NODE_REC_SIZE;
            memcpy(n, dev_node(source), DEV_NODE_REC_SIZE);
            wr16(n + NODE_NUMBER, (uint16_t)buried);
            if (k == 0) {
                n[5] = 7; /* raw Q, independent of the physical output XOR */
                n[6] = 0;
            }
            *targets[k] = (int16_t)nn++;
            if (k > 0) {
                uint8_t *c = (uint8_t *)dev_section(SEC_CONNECTIONS) + nc * CONN_SIZE;
                unsigned group = next_group++;
                wr16(c, (uint16_t)reg->array);
                wr16(c + 2, (uint16_t)buried);
                c[5] = NT_REGISTER;
                wr16(c + 7, (uint16_t)group);
                nc++;
                c += CONN_SIZE;
                wr16(c, rd16(n + NODE_ARRAY));
                wr16(c + 2, (uint16_t)buried);
                c[5] = (uint8_t)types[k];
                if (k == 3) {
                    unsigned clock = pal_clock(cell);
                    wr16(c, (uint16_t)clock);
                    wr16(c + 2, (uint16_t)clock);
                    c[5] = NT_CLOCK;
                }
                wr16(c + 7, (uint16_t)group);
                wr16(c + 9, 1);
                if (k == 3) c[10] = 1;
                nc++;
            }
        }
    }
    wr16(image + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)np);
    wr16(image + DEV_SEC_NODES * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nn);
    wr16(image + SEC_CONNECTIONS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nc);
}

/* A G8 combinational output can still feed back its clocked register.
 * Materialize that independent state only when the array observes it. */
static void configure_palg(void)
{
    const devdecode_pal_controls_t *d = g_jed.pal_controls;
    int np = dev_section_count(DEV_SEC_PINS), nn = node_count();
    int nc = dev_section_count(SEC_CONNECTIONS);
    size_t old_size = device_image_size(), at = old_size;
    size_t size = old_size + (np + d->cell_count) * DEV_PIN_REC_SIZE +
                  CELL_NODE_CAPACITY * DEV_NODE_REC_SIZE + CELL_LINK_CAPACITY * CONN_SIZE;
    uint8_t *image = alloc_tracked(size, "PAL G internal feedback");
    memcpy(image, g_dev_rec, old_size);
    const int sections[] = {DEV_SEC_PINS, DEV_SEC_NODES, SEC_CONNECTIONS};
    const int counts[] = {np, nn, nc};
    const int capacities[] = {np + d->cell_count, CELL_NODE_CAPACITY, CELL_LINK_CAPACITY};
    const int widths[] = {DEV_PIN_REC_SIZE, DEV_NODE_REC_SIZE, CONN_SIZE};
    for (int k = 0; k < 3; k++) {
        memcpy(image + at, dev_section(sections[k]), (size_t)counts[k] * widths[k]);
        wr32(image + sections[k] * DL_SECTION_HEADER_SIZE + 8, (uint32_t)at);
        at += (size_t)capacities[k] * widths[k];
    }
    use_device_image(image, size);
    for (unsigned mc = 0; mc < d->cell_count; mc++) {
        const devdecode_pal_cell_t *cell = &d->cells[mc];
        jpin_t *pin = &g_jed.pins[cell->pin];
        if (pal_feedback(cell) != DEVDECODE_PAL_QBAR || pin->node < 0 || registered_node(pin->node) ||
            pin->column < 0 || !g_jed.columns[pin->column].used)
            continue;
        int buried = d->pins + 1 + (int)mc;
        jpin_t *tap = &g_jed.pins[buried];
        pin->feedback = (int16_t)buried;
        if (buried > g_jed.nsignals) g_jed.nsignals = buried;
        if (pin->reg_rec < 0) fatal_error(ERR_JEDEC_DEVICE, "missing PAL G register feedback");
        uint8_t *pr = (uint8_t *)dev_section(DEV_SEC_PINS) + np * DEV_PIN_REC_SIZE;
        memcpy(pr, dev_pin(pin->reg_rec), DEV_PIN_REC_SIZE);
        wr16(pr + PIN_NUMBER, (uint16_t)buried);
        tap->in_rec = tap->reg_rec = (int16_t)np++;
        tap->array = pin->array;
        tap->node = (int16_t)nn;
        uint8_t *n = cell_node((uint8_t *)dev_section(DEV_SEC_NODES), &nn,
                               (unsigned)tap->array, (unsigned)buried, NT_REGISTER);
        n[NODE_POLARITY] = 7; /* raw Q, before the output polarity mux */
        n[37] = 1;
        unsigned clock = pal_clock(cell);
        cell_link((uint8_t *)dev_section(SEC_CONNECTIONS), &nc,
                  (unsigned)tap->array, (unsigned)buried, NT_REGISTER, clock, clock, NT_CLOCK, 1);
    }
    wr16(image + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)np);
    wr16(image + DEV_SEC_NODES * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nn);
    wr16(image + SEC_CONNECTIONS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nc);
}

/* The selected raw product remains observable independently of the pad's
 * inverter and output enable. Materialize only the internal paths in use. */
static void configure_pal18n8(void)
{
    const devdecode_pal_controls_t *d = g_jed.pal_controls;
    int np = dev_section_count(DEV_SEC_PINS), nn = node_count();
    size_t old_size = device_image_size();
    size_t size = old_size + (size_t)(np + d->cell_count) * DEV_PIN_REC_SIZE +
                  (size_t)(nn + d->cell_count) * DEV_NODE_REC_SIZE;
    uint8_t *image = alloc_tracked(size, "PAL18N8 internal feedback");
    memcpy(image, g_dev_rec, old_size);
    size_t nodes = old_size + (size_t)(np + d->cell_count) * DEV_PIN_REC_SIZE;
    memcpy(image + old_size, dev_section(DEV_SEC_PINS), (size_t)np * DEV_PIN_REC_SIZE);
    memcpy(image + nodes, dev_section(DEV_SEC_NODES), (size_t)nn * DEV_NODE_REC_SIZE);
    wr32(image + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 8, (uint32_t)old_size);
    wr32(image + DEV_SEC_NODES * DL_SECTION_HEADER_SIZE + 8, (uint32_t)nodes);
    use_device_image(image, size);
    for (unsigned mc = 0; mc < d->cell_count; mc++) {
        const devdecode_pal_cell_t *cell = &d->cells[mc];
        int p = cell->pin;
        jpin_t *pin = &g_jed.pins[p];
        if (pal_feedback(cell) != DEVDECODE_PAL_SUM || pin->column < 0 || !g_jed.columns[pin->column].used)
            continue;
        int source = atf_node(p, NT_COMBINATORIAL);
        if (source < 0 || pin->reg_rec < 0)
            fatal_error(ERR_JEDEC_DEVICE, "missing PAL18N8 product feedback");
        int buried = d->pins + 1 + (int)mc;
        jpin_t *tap = &g_jed.pins[buried];
        pin->feedback = (int16_t)buried;
        if (buried > g_jed.nsignals) g_jed.nsignals = buried;
        uint8_t *pr = (uint8_t *)dev_section(DEV_SEC_PINS) + np * DEV_PIN_REC_SIZE;
        memcpy(pr, dev_pin(pin->reg_rec), DEV_PIN_REC_SIZE);
        wr16(pr + PIN_NUMBER, (uint16_t)buried);
        pr[PIN_EXTENSION] = 0;
        tap->in_rec = tap->reg_rec = (int16_t)np++;
        uint8_t *n = (uint8_t *)dev_section(DEV_SEC_NODES) + nn * DEV_NODE_REC_SIZE;
        memcpy(n, dev_node(source), DEV_NODE_REC_SIZE);
        wr16(n + NODE_NUMBER, (uint16_t)buried);
        n[NODE_POLARITY] = 7; /* raw product, before output inversion */
        n[6] = 0;
        tap->array = (int16_t)rd16(n + NODE_ARRAY);
        tap->node = (int16_t)nn++;
    }
    wr16(image + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)np);
    wr16(image + DEV_SEC_NODES * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nn);
}

/* Internal PEEL feedback bypasses the pad's polarity and enable. Give a
 * sum-term tap or a hidden register its own signal in the private image. */
static void configure_peel(void)
{
    int np = dev_section_count(DEV_SEC_PINS), nn = node_count();
    int nc = dev_section_count(SEC_CONNECTIONS), clock_record = -1;
    unsigned next_group = 0;
    for (int i = 0; i < nc; i++) {
        const uint8_t *c = dev_section(SEC_CONNECTIONS) + i * CONN_SIZE;
        unsigned group = rd16(c + 7);
        if (group >= next_group) next_group = group + 1;
        if (c[5] == NT_CLOCK && c[10] == 1) clock_record = i;
    }
    if (clock_record < 0) fatal_error(ERR_JEDEC_DEVICE, "missing PEEL clock");
    int cells = g_jed.feedback_decoder->cell_count;
    size_t old_size = device_image_size(), at = old_size;
    size_t size = old_size + (np + cells) * DEV_PIN_REC_SIZE +
                  (nn + cells * 3) * DEV_NODE_REC_SIZE + (nc + cells * 6) * CONN_SIZE;
    uint8_t *image = alloc_tracked(size, "PEEL internal feedback");
    memcpy(image, g_dev_rec, old_size);
    const int sections[] = {DEV_SEC_PINS, DEV_SEC_NODES, SEC_CONNECTIONS};
    const int counts[] = {np, nn, nc};
    const int extra[] = {cells, cells * 3, cells * 6};
    const int widths[] = {DEV_PIN_REC_SIZE, DEV_NODE_REC_SIZE, CONN_SIZE};
    for (int k = 0; k < 3; k++) {
        memcpy(image + at, dev_section(sections[k]), (size_t)counts[k] * widths[k]);
        wr32(image + sections[k] * DL_SECTION_HEADER_SIZE + 8, (uint32_t)at);
        at += (size_t)(counts[k] + extra[k]) * widths[k];
    }
    use_device_image(image, size);
    for (int p = 1; p <= g_jed.npins; p++) {
        jpin_t *pin = &g_jed.pins[p];
        if (pin->node < 0 || pin->column < 0 || !g_jed.columns[pin->column].used)
            continue;
        int path = peel_feedback(pin->node);
        if (path == PEEL_PAD || (path == PEEL_QBAR && registered_node(pin->node)))
            continue;
        int buried = feedback_cell(pin->node)->state_pin;
        jpin_t *tap = &g_jed.pins[buried];
        pin->feedback = (int16_t)buried;
        if (buried > g_jed.nsignals) g_jed.nsignals = buried;
        if (pin->reg_rec < 0) fatal_error(ERR_JEDEC_DEVICE, "missing PEEL feedback pin");
        uint8_t *pr = (uint8_t *)dev_section(DEV_SEC_PINS) + np * DEV_PIN_REC_SIZE;
        memcpy(pr, dev_pin(pin->reg_rec), DEV_PIN_REC_SIZE);
        wr16(pr + PIN_NUMBER, (uint16_t)buried);
        tap->in_rec = tap->reg_rec = (int16_t)np++;
        tap->array = pin->array;
        const int types[] = {path == PEEL_SUM ? NT_COMBINATORIAL : NT_REGISTER, NT_RESET, NT_PRESET};
        int16_t *targets[] = {&tap->node, &tap->reset, &tap->preset};
        int count = path == PEEL_SUM ? 1 : 3;
        for (int k = 0; k < count; k++) {
            int source = atf_node(p, types[k]);
            if (source < 0) fatal_error(ERR_JEDEC_DEVICE, "missing PEEL feedback control");
            uint8_t *n = (uint8_t *)dev_section(DEV_SEC_NODES) + nn * DEV_NODE_REC_SIZE;
            memcpy(n, dev_node(source), DEV_NODE_REC_SIZE);
            wr16(n + NODE_NUMBER, (uint16_t)buried);
            if (k == 0) {
                n[5] = 7; /* raw sum or Q, before the output multiplexer */
                n[6] = 0;
            }
            *targets[k] = (int16_t)nn++;
        }
        if (path == PEEL_SUM) continue;
        for (int k = 0; k < 3; k++) {
            uint8_t *c = (uint8_t *)dev_section(SEC_CONNECTIONS) + nc * CONN_SIZE;
            unsigned group = next_group++;
            wr16(c, (uint16_t)tap->array);
            wr16(c + 2, (uint16_t)buried);
            c[5] = NT_REGISTER;
            wr16(c + 7, (uint16_t)group);
            nc++;
            c += CONN_SIZE;
            if (k == 0) {
                memcpy(c, dev_section(SEC_CONNECTIONS) + clock_record * CONN_SIZE, CONN_SIZE);
            } else {
                const uint8_t *n = dev_node(*targets[k]);
                wr16(c, rd16(n + NODE_ARRAY));
                wr16(c + 2, (uint16_t)buried);
                c[5] = (uint8_t)types[k];
                wr16(c + 9, 1);
            }
            wr16(c + 7, (uint16_t)group);
            nc++;
        }
    }
    wr16(image + DEV_SEC_PINS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)np);
    wr16(image + DEV_SEC_NODES * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nn);
    wr16(image + SEC_CONNECTIONS * DL_SECTION_HEADER_SIZE + 4, (uint16_t)nc);
}

/* -------------------------------------------------------------------------
 * Symbols and product terms
 * ------------------------------------------------------------------------- */
static int compare_names(const char *a, const char *b);

static int add_symbol(const char *name, const char *type, int pin, int kind, int flags, int pin_rec, int node_rec)
{
    sym_t *s = &g_syms[g_nsyms];
    snprintf(s->name, sizeof(s->name), "%s", name);
    snprintf(s->type, sizeof(s->type), "%s", type);
    s->pin = (uint16_t)pin;
    s->kind = (uint8_t)kind;
    s->flags = (uint8_t)flags;
    s->pin_rec = (int16_t)pin_rec;
    s->node_rec = (int16_t)node_rec;
    s->file_3c = 0;
    s->frame = NULL;
    return g_nsyms++;
}

/* The symbol table as cupl writes it for such a design: the two constants,
 * then for every pin
 *   - an input: the pin; on a pin with a macrocell that the .pld file
 *     declares, also the output enable term of the macrocell, which is
 *     always false (cupl writes it for a declared pin: $TRACE lists it);
 *   - a combinatorial output: the pin, bound to its node record as well,
 *     and its output enable term (extension oe);
 *   - a registered output: the pin with the pin record of the register
 *     feedback, the register (extension d) and its reset (ar), output
 *     enable (oe) and preset (sp) terms.
 * A pin is flagged as an input if a product term uses it.  The pins come
 * in the order of their names, as cupl sorts its symbols: $TRACE lists
 * the outputs of a term (the registers of a common reset) in this order. */
static void build_symbols(void)
{
    int *order = alloc_tracked((g_jed.nsignals + 1) * sizeof(*order), "pin order");
    g_syms = alloc_tracked(((size_t)g_jed.nsignals * 9 + 3) * sizeof(sym_t), "symbol table");
    g_nsyms = 0;
    add_symbol("", "", 0, KIND_CONST0, 0, -1, -1);
    add_symbol("", "", 0, KIND_CONST1, 0, -1, -1);
    for (int i = 0; i < g_jed.nsignals; i++) {
        int k = i;
        for (; k > 0 && compare_names(g_jed.pins[order[k - 1]].name, g_jed.pins[i + 1].name) > 0; k--) {
            order[k] = order[k - 1];
        }
        order[k] = i + 1;
    }
    for (int i = 0; i < g_jed.nsignals; i++) {
        int p = order[i];
        jpin_t *pin = &g_jed.pins[p];
        int low = pin->low ? SYMF_LOW : 0;
        int kind = p > g_jed.npins ? KIND_NODE : KIND_PIN;
        int ext_kind = p > g_jed.npins ? KIND_NODE_EXT : KIND_PIN_EXT;
        int used = (pin->column >= 0 && g_jed.columns[pin->column].used) ? SYMF_INPUT : 0;
        if (p == g_jed.power_pin || p == g_jed.global_enable) used = SYMF_INPUT;
        if (pin->alias >= 0)
            continue;
        if ((g_jed.pal23 || g_jed.pls || g_jed.pal32 || g_jed.atf || g_jed.pal26 || g_jed.peel || g_jed.palg == 18 || g_jed.v5000) && registered_node(pin->node))
            used = SYMF_INPUT;
        const devdecode_v8_route_t *route = g_jed.v8 ? v8_route(g_jed.v8, p) : NULL;
        int latched = used && pin->stored_rec >= 0 &&
            (route && route->latch_bypass.first != UINT32_MAX ?
             !model_choice(route->latch_bypass) :
             (g_jed.v5000 || g_jed.pal19) &&
             !fuse(rd32(dev_pin(pin->stored_rec) + PIN_SELECT_FUSE)));
        if (latched) g_jed.input_storage = 1;
        if (pin->node < 0) {
            pin->sym = (int16_t)add_symbol(pin->name, "", p, kind, used | low,
                                           latched ? pin->stored_rec : pin->in_rec, -1);
            if (pin->named && pin->off_enable >= 0) {
                pin->enable = pin->off_enable;
                pin->enable_sym = (int16_t)add_symbol(pin->name, "oe", p, ext_kind, SYMF_OUTPUT, -1, pin->enable);
            }
            continue;
        }
        if (g_jed.hd || g_jed.vp) {
            for (int j = 0; j < node_count(); j++) {
                if (dev_node(j)[NODE_TYPE] == NT_BUFFER && (int)rd16(dev_node(j) + NODE_NUMBER) == p) {
                    pin->buffer = (int16_t)j;
                    pin->buffer_sym = (int16_t)add_symbol(pin->name, "tec", p, ext_kind,
                                                         SYMF_OUTPUT, -1, j);
                    break;
                }
            }
        }
        if (registered_node(pin->node)) {
            pin->sym = (int16_t)add_symbol(pin->name, "", p, kind, used | low,
                                           pin->reg_rec >= 0 ? pin->reg_rec : pin->in_rec, pin->node);
            pin->out_sym = (int16_t)add_symbol(pin->name,
                dev_node(pin->node)[NODE_TYPE] == NT_TOGGLE ? "t" :
                dev_node(pin->node)[NODE_TYPE] == NT_LATCH ? "l" : "d",
                p, ext_kind, SYMF_OUTPUT | low, -1, pin->node);
            if ((g_jed.pal23 || g_jed.pls || g_jed.pal32 || g_jed.atf || g_jed.pal26 || g_jed.peel || g_jed.ra10 || g_jed.palg == 18 || (g_jed.v5000 && !latched)) && p <= g_jed.npins && pin->io_rec >= 0)
                pin->io_sym = (int16_t)add_symbol(pin->name, "io", p, ext_kind,
                    SYMF_INPUT, pin->io_rec, pin->node);
        } else {
            pin->sym = (int16_t)add_symbol(pin->name, "", p, kind, SYMF_OUTPUT | used | low, pin->in_rec,
                                           pin->node);
            pin->out_sym = pin->sym;
        }
        if (pin->reset >= 0) {
            pin->reset_sym = (int16_t)add_symbol(pin->name, g_jed.pal32 ? "sr" : "ar", p, ext_kind, SYMF_OUTPUT, -1, pin->reset);
        }
        if (pin->enable >= 0) {
            pin->enable_sym = (int16_t)add_symbol(pin->name,
                dev_node(pin->enable)[NODE_TYPE] == NT_ENABLE_SELECT ? "oemux" : "oe",
                p, ext_kind, SYMF_OUTPUT, -1, pin->enable);
        }
        if (pin->preset >= 0) {
            pin->preset_sym = (int16_t)add_symbol(pin->name, dev_node(pin->preset)[NODE_TYPE] == NT_ASYNC_PRESET ? "ap" : "sp", p, ext_kind, SYMF_OUTPUT, -1, pin->preset);
        }
        if (pin->observe >= 0)
            pin->observe_sym = (int16_t)add_symbol(pin->name, "obs", p, ext_kind,
                                                  SYMF_OUTPUT, -1, pin->observe);
        if (pin->bypass >= 0)
            pin->bypass_sym = (int16_t)add_symbol(pin->name, "byp", p, ext_kind, SYMF_OUTPUT, -1, pin->bypass);
        if (pin->clock >= 0) {
            pin->clock_sym = (int16_t)add_symbol(pin->name,
                dev_node(pin->clock)[NODE_TYPE] == NT_CLOCK_ENABLE ? "ce" : "ck",
                p, ext_kind, SYMF_OUTPUT, -1, pin->clock);
        }
        if (pin->clock_select >= 0) {
            pin->clock_select_sym = (int16_t)add_symbol(pin->name, "ckmux", p,
                ext_kind, SYMF_OUTPUT, -1, pin->clock_select);
        }
        if (latched) {
            if (pin->io_rec < 0) fatal_error(ERR_JEDEC_DEVICE, "missing feedback latch");
            pin->latch_sym = (int16_t)add_symbol(pin->name, "iol", p, ext_kind,
                                                SYMF_INPUT, pin->io_rec, pin->node);
        }
    }
    for (int p = 1; p <= g_jed.nsignals; p++)
        if (g_jed.pins[p].alias >= 0) g_jed.pins[p].sym = g_jed.pins[g_jed.pins[p].alias].sym;
    /* Columns without a level read one input that nothing drives. */
    g_jed.unknown_sym = -1;
    for (int c = 0; c < g_jed.ncolumns; c++)
        if (g_jed.columns[c].unknown && g_jed.unknown_sym < 0)
            g_jed.unknown_sym = (int16_t)add_symbol("", "x", 0, KIND_NODE, SYMF_INPUT, -1, -1);
    for (int p = 1; p <= g_jed.nsignals; p++) {
        jpin_t *pin = &g_jed.pins[p];
        for (int c = 0; c < g_jed.ncolumns; c++) {
            column_t *col = &g_jed.columns[c];
            if (g_jed.v5000) {
                if (col->pin != p) continue;
                if (col->true_col >= g_jed.vdecoder->universal_column) {
                    const devdecode_v5_io_t *cell = v5000_io((unsigned)p, NULL);
                    if (!cell) fatal_error(ERR_JEDEC_DEVICE, "missing ATV5000 universal feedback");
                    if (v5000_bus_selected(cell)) col->sym = g_jed.pins[cell->bus].sym;
                    else col->sym = pin->latch_sym >= 0 ? pin->latch_sym : pin->io_sym >= 0 ? pin->io_sym : pin->sym;
                } else if (p <= g_jed.npins && pin->reg_rec >= 0) {
                    const devdecode_v5_io_t *cell = v5000_io((unsigned)p, NULL);
                    if (!cell) fatal_error(ERR_JEDEC_DEVICE, "missing ATV5000 regional feedback");
                    col->sym = g_jed.pins[cell->primary].sym;
                    if (g_jed.pins[cell->primary].alias >= 0 && pin->node >= 0)
                        col->inverted = dev_node(pin->node)[5] == 6;
                } else col->sym = pin->sym;
            } else if (g_jed.atf || g_jed.pal32) {
                const devdecode_register_t *reg = model_register(p);
                const devdecode_pal_async_cell_t *storage = pal_async_cell((unsigned)p);
                if (p == g_jed.power_pin && col->pin == p) {
                    col->sym = pin->sym;
                    continue;
                }
                if (pin->alias >= 0)
                    continue;
                int pad_high = storage ? storage->pad_high : pin->in_rec >= 0 ? dev_pin(pin->in_rec)[PIN_TRUE_COL] : -1;
                int pad_low = storage ? storage->pad_low : pin->in_rec >= 0 ? dev_pin(pin->in_rec)[PIN_COMP_COL] : -1;
                if (pin->in_rec >= 0 && (!g_jed.pal32 || pad_high != pad_low) &&
                    (pad_high == col->true_col || pad_high == col->comp_col)) {
                    col->sym = pin->io_sym >= 0 ? pin->io_sym : pin->sym;
                    col->inverted = pad_high != col->true_col;
                }
                int high = reg ? reg->high : storage ? storage->feedback_high :
                           pin->reg_rec >= 0 ? dev_pin(pin->reg_rec)[PIN_TRUE_COL] : -1;
                if (pin->reg_rec >= 0 &&
                    (high == col->true_col || high == col->comp_col) &&
                    (p > g_jed.npins || registered_node(pin->node))) {
                    if (reg && !((col->true_col == reg->high && col->comp_col == reg->low) ||
                                 (col->comp_col == reg->high && col->true_col == reg->low)))
                        fatal_error(ERR_JEDEC_DEVICE, "generated ATF feedback columns differ from library");
                    col->sym = pin->sym;
                    col->inverted = high != col->true_col;
                    /* The model feeds back raw Q. Undo output polarity
                     * and the library's feedback inversion applied by the
                     * shared register model, including original revisions. */
                    if (reg && p <= g_jed.npins) {
                        const uint8_t *node = dev_node(pin->node);
                        col->inverted ^= (node[5] == 6) != (node[6] != 0);
                    }
                }
            } else if (col->pin == p) {
                col->sym = pin->latch_sym >= 0 ? pin->latch_sym : pin->sym;
                if (g_jed.v8 && registered_node(pin->node)) {
                    for (unsigned i = 0; i < g_jed.v8->cell_count; i++) {
                        const devdecode_v8_cell_t *cell = &g_jed.v8->cells[i];
                        if (cell->pin == p)
                            col->inverted = cell->feedback_inverted ^ cell->output_inverted;
                    }
                }
                const devdecode_plane_cell_t *plane = plane_cell(p);
                if (plane && plane->function == NT_REGISTER)
                    col->inverted = plane->feedback_inverted ^ plane->output_inverted;
                const devdecode_xv_cell_t *xv = xv_cell(p);
                if (xv && registered_node(pin->node))
                    col->inverted = xv->feedback_inverted ^ xv->output_inverted;
                const devdecode_plc_cell_t *plc = plc_cell(p);
                if (plc && plc_mode(plc) == DEVDECODE_PLC_OUTPUT)
                    col->sym = plc->disabled_feedback;
                const devdecode_pal_cell_t *control = pal_control((unsigned)p);
                if (control && !((col->true_col == control->feedback_high && col->comp_col == control->feedback_low) ||
                                 (col->comp_col == control->feedback_high && col->true_col == control->feedback_low)))
                    fatal_error(ERR_JEDEC_DEVICE, "generated PAL feedback columns differ from library");
                if (g_jed.pal26 && pin->node >= 0) {
                    if (pin->feedback >= 0) {
                        col->sym = g_jed.pins[pin->feedback].sym;
                        col->inverted = pal_feedback(control) == DEVDECODE_PAL_QBAR;
                    } else if (pal_feedback(control) == DEVDECODE_PAL_PAD && pin->io_sym >= 0) {
                        col->sym = pin->io_sym;
                    }
                }
                if (g_jed.pal23 && pin->node >= 0) {
                    const devdecode_pal_sequence_cell_t *cell = pal_sequence_cell((unsigned)p);
                    if (cell && !((col->true_col == cell->feedback_high && col->comp_col == cell->feedback_low) ||
                                  (col->comp_col == cell->feedback_high && col->true_col == cell->feedback_low)))
                        fatal_error(ERR_JEDEC_DEVICE, "generated PAL storage feedback differs from library");
                    if (pin->feedback >= 0) {
                        col->sym = g_jed.pins[pin->feedback].sym;
                        col->inverted = 1; /* retained Q-bar */
                    } else if (cell && model_choice(cell->pad_feedback) && pin->io_sym >= 0) {
                        col->sym = pin->io_sym;
                    }
                }
                if (g_jed.ra10 && pin->io_sym >= 0) {
                    const devdecode_pal_async_cell_t *cell = pal_async_cell((unsigned)p);
                    if (!cell || !((col->true_col == cell->pad_high && col->comp_col == cell->pad_low) ||
                                   (col->comp_col == cell->pad_high && col->true_col == cell->pad_low)))
                        fatal_error(ERR_JEDEC_DEVICE, "generated PAL pad feedback differs from library");
                    col->sym = pin->io_sym;
                }
                if (g_jed.palg == 18 && pin->node >= 0) {
                    if (pin->feedback >= 0) {
                        col->sym = g_jed.pins[pin->feedback].sym;
                        col->inverted = 1;
                    } else if (pal_feedback(control) == DEVDECODE_PAL_PAD && pin->io_sym >= 0) {
                        col->sym = pin->io_sym;
                    }
                }
                if (g_jed.pal18n8 && pin->feedback >= 0) {
                    col->sym = g_jed.pins[pin->feedback].sym;
                    col->inverted = 0; /* raw product uses the even column */
                }
                if (g_jed.peel && pin->node >= 0) {
                    int path = peel_feedback(pin->node);
                    if (pin->feedback >= 0) {
                        col->sym = g_jed.pins[pin->feedback].sym;
                        col->inverted = path == PEEL_QBAR;
                    } else if (path == PEEL_PAD && pin->io_sym >= 0) {
                        col->sym = pin->io_sym;
                    } else if (path == PEEL_QBAR) {
                        const uint8_t *n = dev_node(pin->node);
                        col->inverted = 1 ^ (n[5] == 6) ^ (n[6] != 0);
                    }
                }
            }
        }
    }
    for (int c = 0; c < g_jed.ncolumns; c++)
        if (g_jed.columns[c].unknown) g_jed.columns[c].sym = g_jed.unknown_sym;
    g_nsyms_file = g_nsyms;
    g_plane_words = (uint16_t)cf_plane_words(g_nsyms);
    g_row_words = g_plane_words * 3;
}

/* Mark in `outputs` (a bit plane) the symbols that this array row drives.
 * A negative row includes every output. Returns their number. */
static int array_outputs(int array, int row, uint16_t *outputs)
{
    int n = 0;
    const uint8_t *a = array_record(array);
    for (int p = 1; p <= g_jed.nsignals; p++) {
        const jpin_t *pin = &g_jed.pins[p];
        const int16_t node[9] = { pin->node, pin->enable, pin->reset, pin->preset, pin->clock, pin->clock_select, pin->buffer, pin->bypass, pin->observe };
        const int16_t sym[9] = { pin->out_sym, pin->enable_sym, pin->reset_sym, pin->preset_sym,
                                 pin->clock_sym, pin->clock_select_sym, pin->buffer_sym, pin->bypass_sym, pin->observe_sym };
        for (int k = 0; k < 9; k++) {
            int target = k == 0 && g_jed.atf ? pin->array : (int)rd16(dev_node(node[k]) + NODE_ARRAY);
            if (node[k] >= 0 && sym[k] >= 0 && target == array) {
                if (row >= 0 && !node_row_connected(a, node[k], row)) continue;
                if (outputs != NULL) {
                    bit_set(outputs + 1, sym[k]);
                }
                n++;
            }
        }
    }
    return n;
}

static int global_clock_symbol(void)
{
    if (g_jed.gal20x) return g_jed.pins[g_jed.gal20x->clock].sym;
    for (int p = 1; p <= g_jed.npins; p++) {
        int rec = g_jed.pins[p].in_rec;
        if (rec >= 0 && (dev_pin(rec)[PIN_KIND] == 5 || dev_pin(rec)[PIN_KIND] == 12))
            return g_jed.pins[p].sym;
    }
    fatal_error(ERR_JEDEC_DEVICE, "device library lacks a global clock pin");
}

/* The rows of one array as a frame.  Rows are kept in their place up to the
 * last one that is not always false, so that a row is found from its first
 * fuse (STUCKH / STUCKL); an array without such a row is one false row.
 * In a row, a symbol is used if one of the two fuses of its pin is intact,
 * and true if that is the fuse of the true input.  A row that is always
 * false uses the constant 0 and a row without an input (always true) the
 * constant 1, as in the rows cupl writes. */
static frame_t *build_frame(int array)
{
    const uint8_t *a = array_record(array);
    frame_t *f = alloc_tracked(sizeof(*f), "initialization");
    uint32_t first = rd32(a + NODE_ROW_FUSE);
    int width;
    array_row(a, 0, &width);
    int clock_select = (g_jed.atf || g_jed.pal26) && width == 1;
    int buffer_select = (g_jed.hd || g_jed.vp) && width == 1;
    int enable_select = g_jed.gal20x && width == 1;
    const devdecode_xv_cell_t *xv = g_jed.gal20x ? xv_array_cell(a) : NULL;
    int split = xv ? (model_choice(xv->split) ? xv->split_after : 0) :
                g_jed.pal22rx8 || g_jed.pal20x || g_jed.pal20xrp || g_jed.pal22xp10 || g_jed.pal32 ? a[NODE_SPLIT_TERMS] : 0;
    int steered = (g_jed.steering || g_jed.m16 || g_jed.pla) && a[NODE_OR_WIDTH];
    int rows = clock_select || buffer_select || enable_select ? 1 :
               split || steered ? array_terms(a) : array_rows(array);
    f->w8 = split != 0;
    f->index = (uint16_t)array;
    f->nsyms = g_nsyms;
    f->nrows = (uint16_t)(rows > 0 ? rows : 1);
    /* Keep a false term for every output, including an empty routed sum.
     * It follows the physical rows so their fault addresses stay intact. */
    if (steered) f->nrows++;
    f->wa = (uint16_t)rd16(a + NODE_MAX_TERMS);
    f->row_words = g_row_words;
    f->total_words = f->nrows * f->row_words;
    f->rows = alloc_tracked((size_t)f->total_words * 2 + 2, "frame allocation");
    f->byte_size = f->total_words * 2 + CF_FRAME_SIZE;
    f->plane0 = f->rows;
    f->plane1 = f->plane0 + g_plane_words;
    f->plane2 = f->plane1 + g_plane_words;
    for (int r = 0; r < f->nrows; r++) {
        uint16_t *out = f->rows + (size_t)r * (size_t)g_row_words;
        uint16_t *used = out + g_plane_words;
        uint16_t *high = used + g_plane_words;
        if (steered && r + 1 == f->nrows) {
            array_outputs(array, -1, out);
            bit_set(used + 1, 0);
            bit_set(high + 1, 0);
            continue;
        }
        uint32_t row = array_row(a, r, &width);
        int inputs;
        int connected = array_outputs(array, steered ? r : -1, out);
        if (enable_select) {
            int oe = g_jed.pins[g_jed.gal20x->disable].sym;
            bit_set(used + 1, oe);
            bit_set(high + 1, oe);
            continue;
        }
        if (split && r + 1 == split) used[0] |= 2;
        if (buffer_select) {
            int value = -1;
            for (unsigned i = 0; i < g_jed.v8->cell_count; i++) {
                const devdecode_v8_cell_t *c = &g_jed.v8->cells[i];
                if (c->buffer.first == first) value = model_choice(c->buffer);
            }
            if (value < 0)
                fatal_error(ERR_JEDEC_DEVICE, "output buffer is absent from generated V8 model");
            bit_set(used + 1, value);
            bit_set(high + 1, value);
            continue;
        }
        if (clock_select) {
            int clock = g_jed.decoder ? g_jed.pins[g_jed.gated_clock[array]].sym : global_clock_symbol();
            if (g_jed.pal26) {
                for (int p = 1; p <= g_jed.nsignals; p++) {
                    int n = g_jed.pins[p].clock_select;
                    if (n >= 0 && rd16(dev_node(n) + NODE_ARRAY) == (unsigned)array) {
                        unsigned pin = pal_clock(pal_control((unsigned)p));
                        clock = g_jed.pins[pin].sym;
                        break;
                    }
                }
            }
            bit_set(used + 1, clock);
            bit_set(high + 1, clock);
            continue;
        }
        if (r + 1 < f->nrows) {
            used[0] |= 1;           /* another term follows */
        }
        if (!connected || rows == 0 || !row_selected(array, r) || row_is_false(row, width)) {
            bit_set(used + 1, 0);
            bit_set(high + 1, 0);
            continue;
        }
        inputs = 0;
        for (int c = 0; c < g_jed.ncolumns; c++) {
            const column_t *col = &g_jed.columns[c];
            if (!array_column(a, col, width)) continue;
            int sym = col->sym;
            if (sym < 0 && !col->pin && fuse(row + col->true_col) && fuse(row + col->comp_col))
                continue;
            if (sym < 0)
                fatal_error(ERR_JEDEC_DEVICE, "unbound array input");
            if (fuse(row + col->true_col) == 0) {
                bit_set(used + 1, sym);
                if (!col->inverted)
                    bit_set(high + 1, sym);
                inputs++;
            } else if (fuse(row + col->comp_col) == 0) {
                bit_set(used + 1, sym);
                if (col->inverted)
                    bit_set(high + 1, sym);
                inputs++;
            }
        }
        if ((g_jed.atf && g_jed.gated_clock[array]) ||
            (g_jed.v5000 && g_jed.vrows[array].clock_pin)) {
            int clock = g_jed.v5000 ? g_jed.pins[g_jed.vrows[array].clock_pin].sym :
                        g_jed.decoder ? g_jed.pins[g_jed.gated_clock[array]].sym : global_clock_symbol();
            if (bit_test(used + 1, clock) && !bit_test(high + 1, clock)) {
                /* The row contains !CLK as well as the clock gate. */
                bit_set(used + 1, 0);
                bit_set(high + 1, 0);
            } else {
                bit_set(used + 1, clock);
                bit_set(high + 1, clock);
                inputs++;
            }
        }
        /* Include the implicit clock input before choosing the constant
         * representation: a constant-true product gated by CLK is CLK.
         * The frame evaluator short-circuits a constant-1 symbol. */
        if (inputs == 0) {
            bit_set(used + 1, 1);
            bit_set(high + 1, 1);
        }
    }
    return f;
}

/* The term table: a frame for every array that drives a symbol */
static void build_frames(void)
{
    g_nterms = dev_array_count();
    g_terms = alloc_tracked(((size_t)g_nterms + 1) * sizeof(term_entry_t), "initialization");
    g_total_rows = 0;
    for (int array = 0; array < g_nterms; array++) {
        if (array_record(array) != NULL && array_outputs(array, -1, NULL) > 0) {
            frame_t *f = build_frame(array);
            g_terms[array].frame = f;
            g_terms[array].nrows = f->nrows;
            g_terms[array].first_row = g_total_rows;
            g_total_rows += f->nrows;
        }
    }
}

/* PLS155/157/159 have a shared logic plane, complement-array feedback and
 * four, six or eight JK registers. Expand their wired-OR and fold-back
 * inputs into product frames. D = J.!Q + !K.Q preserves raw Q and lets
 * simulation and sequential comparison share the existing register model. */
enum { PLS_GATES = 192, PLS_ROWS = 34, PLS_INPUTS = 35, PLS_PAD = 512 };
typedef struct {
    unsigned pin, function, negative, feedback_inverted, first, width;
    int rows, count[PLS_ROWS], literal[PLS_ROWS][PLS_INPUTS];
} pls_gate_t;

static pls_gate_t *pls_gates;
static unsigned pls_count, pls_number;

static unsigned pls_gate(unsigned pin, unsigned function, unsigned negative)
{
    if (pls_count == PLS_GATES || pls_number >= MAX_PINS)
        fatal_error(ERR_JEDEC_DEVICE, "PLS sequencer graph exceeds its bounds");
    unsigned i = pls_count++;
    pls_gate_t *g = &pls_gates[i];
    g->pin = pin ? pin : ++pls_number;
    g->function = function;
    g->negative = negative;
    g->first = UINT32_MAX;
    return i;
}

/* A signed literal is pin+1, with its sign selecting the complement.
 * PLS_PAD distinguishes a register's physical F pad from internal Q. */
static void pls_row(unsigned gate, const int *literal, unsigned count)
{
    pls_gate_t *g = &pls_gates[gate];
    if (g->rows == PLS_ROWS || count > PLS_INPUTS)
        fatal_error(ERR_JEDEC_DEVICE, "PLS sequencer product exceeds its bounds");
    g->count[g->rows] = (int)count;
    if (count) memcpy(g->literal[g->rows], literal, count * sizeof(*literal));
    g->rows++;
}

static int pls_signal(unsigned gate)
{
    return (int)pls_gates[gate].pin + 1;
}

/* Resolve model selectors while loading. The resulting gates and frames
 * contain all runtime state; expression pointers never escape this scope. */
typedef struct {
    const devdecode_pls_t *model;
    int *resolved;
} pls_lower_t;

static int pls_reference(pls_lower_t *lower, int reference);

static void pls_product_into(pls_lower_t *lower, unsigned gate,
                             const devdecode_pls_expr_t *e)
{
    const devdecode_pls_t *d = lower->model;
    int literals[PLS_INPUTS];
    unsigned count = 0;
    pls_gates[gate].first = e->first;
    pls_gates[gate].width = e->width;
    for (unsigned c = 0; c < d->column_count; c++) {
        const devdecode_pls_column_t *column = &d->columns[c];
        int high = fuse(e->first + column->high) == e->value;
        int low = fuse(e->first + column->low) == e->value;
        if (high && low) return;
        if (count == PLS_INPUTS)
            fatal_error(ERR_JEDEC_DEVICE, "too many sequencer product inputs");
        if (high) literals[count++] = column->pin + 1;
        else if (low) literals[count++] = -(int)column->pin - 1;
    }
    if (fuse(e->first + d->complement_column) == e->value) {
        if (count == PLS_INPUTS)
            fatal_error(ERR_JEDEC_DEVICE, "too many sequencer product inputs");
        literals[count++] = pls_reference(lower, d->complement);
    }
    pls_row(gate, literals, count);
}

static int pls_reference(pls_lower_t *lower, int reference)
{
    const devdecode_pls_t *d = lower->model;
    int sign = reference < 0 ? -1 : 1;
    unsigned ref = (unsigned)abs(reference);
    if (ref >= DEVPLS_PIN) {
        unsigned pin = ref >= DEVPLS_PAD ? ref - DEVPLS_PAD : ref - DEVPLS_PIN;
        if (!pin || pin > d->pins)
            fatal_error(ERR_JEDEC_DEVICE, "invalid sequencer pin reference");
        return sign * (int)((pin + 1) | (ref >= DEVPLS_PAD ? PLS_PAD : 0));
    }
    if (!ref || ref > d->expression_count)
        fatal_error(ERR_JEDEC_DEVICE, "undefined sequencer expression");
    unsigned index = ref - 1;
    if (lower->resolved[index]) return sign * lower->resolved[index];
    const devdecode_pls_expr_t *e = &d->expressions[index];
    if ((unsigned)e->references + e->count > d->reference_count)
        fatal_error(ERR_JEDEC_DEVICE, "invalid sequencer expression operands");
    const int16_t *args = d->references + e->references;
    if (e->operation == DEVPLS_MUX) {
        unsigned choice = fuse_bits(e->first, e->width);
        if (choice >= e->count || !args[choice])
            fatal_error(ERR_JEDEC_FILE, "undefined sequencer selector encoding");
        lower->resolved[index] = pls_reference(lower, args[choice]);
        return sign * lower->resolved[index];
    }
    unsigned gate = pls_gate(0, NT_COMBINATORIAL, 0);
    lower->resolved[index] = pls_signal(gate);
    switch (e->operation) {
    case DEVPLS_CONSTANT:
        if (e->value) pls_row(gate, NULL, 0);
        break;
    case DEVPLS_PRODUCT:
        pls_product_into(lower, gate, e);
        break;
    case DEVPLS_ROUTED_SUM:
        for (unsigned row = 0; row < e->count; row++) {
            if (fuse(e->first + row * e->width) == e->value) {
                int signal = pls_reference(lower, args[row]);
                pls_row(gate, &signal, 1);
            }
        }
        break;
    case DEVPLS_OR:
        for (unsigned i = 0; i < e->count; i++) {
            int signal = pls_reference(lower, args[i]);
            pls_row(gate, &signal, 1);
        }
        break;
    case DEVPLS_AND: {
        int literals[PLS_INPUTS];
        if (e->count > PLS_INPUTS)
            fatal_error(ERR_JEDEC_DEVICE, "too many sequencer conjunction operands");
        for (unsigned i = 0; i < e->count; i++)
            literals[i] = pls_reference(lower, args[i]);
        pls_row(gate, literals, e->count);
        break;
    }
    default:
        fatal_error(ERR_JEDEC_DEVICE, "unknown sequencer expression operation");
    }
    return sign * lower->resolved[index];
}

static const devdecode_pls_t *pls_model(void)
{
    /* PROM address metadata is independent of this sequencer's package
     * and is not read by the decoder or the reconstructed runtime view. */
    uint8_t header[152];
    memcpy(header, dev_header(), sizeof(header));
    header[9] = 0;
    uint64_t binding = devdecode_binding_profile(header, dev_section(DEV_SEC_PINS),
            dev_section_count(DEV_SEC_PINS), dev_section(DEV_SEC_NODES),
            dev_section_count(DEV_SEC_NODES), dev_section(SEC_CONNECTIONS),
            dev_section_count(SEC_CONNECTIONS), DEVDECODE_BINDING_COMMON);
    for (size_t i = 0; i < fusecraft_pls_decoder_count; i++) {
        const devdecode_pls_t *d = &fusecraft_pls_decoders[i];
        if (!strcasecmp(d->name, g_device_name) && d->fuses == g_jed.nfuses &&
            d->pins == dev_header()[HDR_PINS] && d->binding == binding)
            return d;
    }
    fatal_error(ERR_JEDEC_DEVICE, "device library does not match generated sequencer model");
    return NULL;
}

static void prepare_pls(void)
{
    const devdecode_pls_t *d = pls_model();
    pls_lower_t lower = {d, alloc_tracked(d->expression_count * sizeof(int), "sequencer expressions")};
    unsigned register_count = 0;
    unsigned clocks[MAX_PINS + 1] = {0};
    static const unsigned functions[] = {NT_COMBINATORIAL, NT_REGISTER,
                                        NT_ENABLE, NT_RESET, NT_ASYNC_PRESET};
    pls_gates = alloc_tracked(sizeof(*pls_gates) * PLS_GATES, "PLS sequencer graph");
    pls_count = 0;
    pls_number = d->pins;
    int *sources = alloc_tracked(d->endpoint_count * sizeof(int), "sequencer endpoints");
    for (unsigned i = 0; i < d->endpoint_count; i++)
        sources[i] = pls_reference(&lower, d->endpoints[i].source);
    /* Preserve disconnected physical rows for fault injection as well. */
    for (unsigned i = 0; i < d->expression_count; i++)
        if (d->expressions[i].operation == DEVPLS_PRODUCT)
            pls_reference(&lower, (int)i + 1);
    unsigned first_endpoint = pls_count;
    for (unsigned i = 0; i < d->endpoint_count; i++) {
        const devdecode_pls_endpoint_t *e = &d->endpoints[i];
        if (e->function >= sizeof(functions) / sizeof(functions[0]) ||
            !e->pin || e->pin > d->pins)
            fatal_error(ERR_JEDEC_DEVICE, "invalid sequencer endpoint");
        unsigned gate = pls_gate(e->pin, functions[e->function], e->negative);
        pls_gates[gate].feedback_inverted = e->feedback_inverted;
        pls_row(gate, &sources[i], 1);
        if (e->function == DEVPLS_REGISTER) {
            clocks[e->pin] = e->clock;
            register_count++;
        }
    }
    /* Coalesce a private expression root with its physical endpoint.
     * In particular, an output-enable product must sample the pad in
     * the endpoint phase, without an extra internal signal delay. */
    for (unsigned i = first_endpoint; i < pls_count; i++) {
        pls_gate_t *end = &pls_gates[i];
        int literal = end->literal[0][0];
        unsigned pin = (unsigned)abs(literal) - 1;
        if (pin <= d->pins || pin > pls_number) continue;
        unsigned uses = 0, source = pls_count;
        for (unsigned j = 0; j < pls_count; j++) {
            pls_gate_t *g = &pls_gates[j];
            if (!g->pin) continue;
            if (g->pin == pin) source = j;
            for (int row = 0; row < g->rows; row++)
                for (int k = 0; k < g->count[row]; k++)
                    uses += (unsigned)abs(g->literal[row][k]) == pin + 1;
        }
        if (uses != 1 || source >= first_endpoint) continue;
        pls_gate_t *g = &pls_gates[source];
        end->rows = g->rows;
        end->first = g->first; end->width = g->width;
        end->negative ^= (literal < 0) ^ g->negative;
        memcpy(end->count, g->count, sizeof(end->count));
        memcpy(end->literal, g->literal, sizeof(end->literal));
        g->pin = 0;
    }
    unsigned kept = 0;
    for (unsigned i = 0; i < pls_count; i++)
        if (pls_gates[i].pin) pls_gates[kept++] = pls_gates[i];
    pls_count = kept;
    size_t old_size = device_image_size(), at = old_size;
    unsigned np = pls_number + register_count, nn = 2*pls_count, nc = 0;
    size_t size = old_size + np*DEV_PIN_REC_SIZE + nn*DEV_NODE_REC_SIZE + 128*CONN_SIZE;
    uint8_t *image = alloc_tracked(size, "PLS sequencer cell view");
    memcpy(image, g_dev_rec, old_size);
    uint8_t *pins = image + at;
    wr32(image + DEV_SEC_PINS*DL_SECTION_HEADER_SIZE + 8, (uint32_t)at);
    wr16(image + DEV_SEC_PINS*DL_SECTION_HEADER_SIZE + 4, (uint16_t)np);
    at += np*DEV_PIN_REC_SIZE;
    uint8_t *nodes = image + at;
    wr32(image + DEV_SEC_NODES*DL_SECTION_HEADER_SIZE + 8, (uint32_t)at);
    wr16(image + DEV_SEC_NODES*DL_SECTION_HEADER_SIZE + 4, (uint16_t)nn);
    at += nn*DEV_NODE_REC_SIZE;
    uint8_t *links = image + at;
    wr32(image + SEC_CONNECTIONS*DL_SECTION_HEADER_SIZE + 8, (uint32_t)at);
    static const uint8_t kinds[] = {0, 7, 11, 5, 9, 2, 3};
    for (unsigned p = 1; p <= pls_number; p++) {
        uint8_t *r = pins + (p-1)*DEV_PIN_REC_SIZE;
        wr16(r, (uint16_t)p); wr16(r+2, (uint16_t)p);
        if (p <= d->pins) {
            unsigned kind = d->pin_kinds[p - 1];
            if (kind >= sizeof(kinds))
                fatal_error(ERR_JEDEC_DEVICE, "invalid sequencer pin role");
            r[5] = kinds[kind];
            /* These columns identify runtime signals, not physical fuses.
             * Internal gates use direct graph references and need none. */
            r[7] = (uint8_t)(2*(p-1)); r[8] = (uint8_t)(2*(p-1)+1);
        } else r[5] = 7;
    }
    unsigned extra = pls_number;
    for (unsigned p = 1; p <= d->pins; p++) {
        if (d->pin_kinds[p - 1] != DEVPLS_REGISTER_PIN) continue;
        uint8_t *r = pins + extra*DEV_PIN_REC_SIZE;
        wr16(r, (uint16_t)(++extra)); wr16(r+2, (uint16_t)p);
        r[4] = 37; r[5] = 7;
    }
    for (unsigned i = 0; i < pls_count; i++) {
        const pls_gate_t *g = &pls_gates[i];
        uint8_t *n = nodes + 2*i*DEV_NODE_REC_SIZE, *a = n + DEV_NODE_REC_SIZE;
        wr16(n, (uint16_t)(i+1)); wr16(n+2, (uint16_t)g->pin);
        n[4] = (uint8_t)g->function; n[5] = g->negative ? 6 : 7;
        n[6] = (uint8_t)g->feedback_inverted; n[37] = 1;
        wr16(a, (uint16_t)(i+1)); wr16(a+2, (uint16_t)g->pin); a[4] = NT_ARRAY;
        wr32(a+10, g->first); a[27] = (uint8_t)g->width;
        wr16(a+31, (uint16_t)(g->rows ? g->rows : 1));
        if (g->function != NT_REGISTER && g->function != NT_COMBINATORIAL) continue;
        for (unsigned k = 0; k < pls_count; k++) {
            const pls_gate_t *c = &pls_gates[k];
            if (c->pin != g->pin || (c->function != NT_ENABLE &&
                c->function != NT_RESET && c->function != NT_ASYNC_PRESET)) continue;
            if (nc+2 > 128) fatal_error(ERR_JEDEC_DEVICE, "too many PLS sequencer controls");
            uint8_t *r = links + nc*CONN_SIZE;
            wr16(r, (uint16_t)(i+1)); wr16(r+2, (uint16_t)g->pin);
            r[5] = (uint8_t)g->function; wr16(r+7, (uint16_t)(nc/2+1));
            r += CONN_SIZE;
            wr16(r, (uint16_t)(k+1)); wr16(r+2, (uint16_t)g->pin);
            r[5] = (uint8_t)c->function; wr16(r+7, (uint16_t)(nc/2+1)); r[9] = 1;
            nc += 2;
        }
        if (g->function == NT_REGISTER) {
            uint8_t *r = links + nc*CONN_SIZE;
            wr16(r, (uint16_t)(i+1)); wr16(r+2, (uint16_t)g->pin);
            r[5] = NT_REGISTER; wr16(r+7, (uint16_t)(nc/2+1));
            r += CONN_SIZE;
            wr16(r, (uint16_t)clocks[g->pin]); wr16(r+2, (uint16_t)clocks[g->pin]); r[5] = NT_CLOCK;
            wr16(r+7, (uint16_t)(nc/2+1)); r[10] = 1;
            nc += 2;
        }
    }
    wr16(image + SEC_CONNECTIONS*DL_SECTION_HEADER_SIZE + 4, (uint16_t)nc);
    uint8_t *header = image + (dev_header()-g_dev_rec);
    wr16(header+HDR_ARRAYS, (uint16_t)(pls_count+1));
    header[0x2e] = header[0x2f] = header[0x30] = 0;
    use_device_image(image, size);
}

static void configure_pls(void)
{
    for (unsigned i = 0; i < pls_count; i++) {
        const pls_gate_t *g = &pls_gates[i];
        jpin_t *p = &g_jed.pins[g->pin];
        int n = (int)(2*i);
        if (g->function == NT_COMBINATORIAL || g->function == NT_REGISTER) {
            p->node = (int16_t)n; p->array = (int16_t)(i+1);
        } else if (g->function == NT_ENABLE) p->enable = (int16_t)n;
        else if (g->function == NT_RESET) p->reset = (int16_t)n;
        else if (g->function == NT_ASYNC_PRESET) p->preset = (int16_t)n;
        for (int row = 0; row < g->rows; row++) for (int l = 0; l < g->count[row]; l++) {
            unsigned source = (unsigned)abs(g->literal[row][l]);
            source = (source & ~PLS_PAD)-1;
            int column = g_jed.pins[source].column;
            if (column >= 0) g_jed.columns[column].used = 1;
        }
    }
}

static void build_pls_frames(void)
{
    g_nterms = (int)pls_count+1;
    g_terms = alloc_tracked((size_t)g_nterms * sizeof(*g_terms), "PLS sequencer terms");
    g_total_rows = 0;
    for (unsigned i = 0; i < pls_count; i++) {
        const pls_gate_t *g = &pls_gates[i];
        jpin_t *pin = &g_jed.pins[g->pin];
        int output = g->function == NT_ENABLE ? pin->enable_sym :
                     g->function == NT_RESET ? pin->reset_sym :
                     g->function == NT_ASYNC_PRESET ? pin->preset_sym : pin->out_sym;
        frame_t *f = alloc_tracked(sizeof(*f), "PLS sequencer frame");
        f->index = (uint16_t)(i+1); f->nsyms = g_nsyms;
        f->nrows = (uint16_t)(g->rows ? g->rows : 1); f->wa = f->nrows;
        f->row_words = g_row_words; f->total_words = f->nrows*g_row_words;
        f->rows = alloc_tracked((size_t)f->total_words*2+2, "PLS sequencer rows");
        f->byte_size = f->total_words*2+CF_FRAME_SIZE;
        f->plane0 = f->rows; f->plane1 = f->rows+g_plane_words;
        f->plane2 = f->plane1+g_plane_words;
        for (unsigned row = 0; row < f->nrows; row++) {
            uint16_t *out = f->rows + row*g_row_words;
            uint16_t *used = out+g_plane_words, *high = used+g_plane_words;
            bit_set(out+1, output);
            if (row+1 < f->nrows) used[0] |= 1;
            if (!g->rows || !g->count[row]) {
                int constant = g->rows != 0;
                bit_set(used+1, constant); bit_set(high+1, constant);
            }
            for (int l = 0; l < g->count[row]; l++) {
                int literal = g->literal[row][l];
                unsigned p = ((unsigned)abs(literal) & ~PLS_PAD)-1;
                int sym = abs(literal)&PLS_PAD ? g_jed.pins[p].io_sym : g_jed.pins[p].sym;
                if (sym < 0) fatal_error(ERR_JEDEC_DEVICE, "unbound PLS sequencer input");
                bit_set(used+1, sym);
                if (literal > 0) bit_set(high+1, sym);
            }
        }
        g_terms[i+1].frame = f; g_terms[i+1].nrows = f->nrows;
        g_terms[i+1].first_row = g_total_rows; g_total_rows += f->nrows;
    }
}

/* -------------------------------------------------------------------------
 * Header items
 * ------------------------------------------------------------------------- */

/* The header items of the design (NAME, PARTNO, ...) as csim compares them
 * with those of the .si file.  cupl writes them into the design
 * specification of the JEDEC file, one "Keyword   text" line each; items
 * that are not there are not compared. */
static void read_header_items(const char *design)
{
    jed_header_item_t items[JED_HEADER_ITEMS];
    size_t size = 8;
    char *out;
    g_header_items = (uint8_t)jed_header_items(design, items);
    for (int i = 0; i < JED_HEADER_ITEMS; i++) {
        size += items[i].value_length;
    }
    out = g_abs_extra = alloc_tracked(size + 1, "symbol table");
    for (int i = 0; i < JED_HEADER_ITEMS; i++) {
        if (items[i].value != NULL) {
            memcpy(out, items[i].value, items[i].value_length);
        }
        out += items[i].value_length + 1;
    }
}

/* A character of a device name: letters, digits, '_' and '-' (the
 * ispMACH 4000 entries are named by part and package, "lc4064ze-tq100") */
static int is_device_char(int c)
{
    return is_alnum(c) || c == '_' || c == '-';
}

/* The device a JEDEC file names in its design specification, as cupl
 * writes it there ("Device   g22v10lcc  Library DLIB-h-40-2"), in lower
 * case; "" if it names none. */
static void read_header_device(const char *design)
{
    g_jed.device[0] = '\0';
    for (const char *line = design; line != NULL && *line != '\0'; ) {
        const char *end = strchr(line, '\n');
        const char *s = line;
        size_t len = 0;
        while (*s == ' ' || *s == '\t') {
            s++;
        }
        if (strncasecmp(s, "device", 6) == 0 && (s[6] == ' ' || s[6] == '\t' || s[6] == ':')) {
            for (s += 6; *s == ' ' || *s == '\t' || *s == ':'; s++) {
            }
            /* "DEVICE NAME: LC4032B": the part with its package, for the
             * decoder that reads the design text */
            if (strncasecmp(s, "name", 4) == 0 && !is_alnum(s[4]) && s[4] != '_') {
                line = end != NULL ? end + 1 : NULL;
                continue;
            }
            while (is_device_char(s[len])) {
                len++;
            }
            if (len > 0 && len <= DL_ENTRY_NAME_SIZE) {
                char word[DL_ENTRY_NAME_SIZE + 1];
                memcpy(word, s, len);
                word[len] = '\0';
                copy_lowercase(g_jed.device, word);
                return;
            }
        }
        line = end != NULL ? end + 1 : NULL;
    }
}

/* -------------------------------------------------------------------------
 * Pin names from the design file
 *
 * A fuse map has no names.  If <design>.pld is there, the pins take the
 * names of its simple pin declarations
 *     PIN <number> = [!]<name>;
 *     PIN [<number>, <number>..<number>] = [!][<name>, <name><n>..<m>];
 * with the polarity csim gives a compiled design: a vector value of 1 for
 * a pin declared as !name is a low level.  FIELD <name> = [<names>];
 * statements over such pins define the fields, and DEVICE names the device
 * whose pin numbers these are.  Everything else in the file is skipped.
 *
 * The declarations are read from the text as the define pass of cupl's
 * preprocessor leaves it (src/cupl/preprocess.c): $INCLUDE files are read
 * in place, names defined with $DEFINE are replaced by their text, and
 * $IFDEF / $IFNDEF / $ELSE / $ENDIF choose what is read.  The macro pass
 * is not carried out: declarations that $REPEAT or $MACRO make are not
 * found.
 * ------------------------------------------------------------------------- */
static void skip_blanks(const char **s)
{
    while (is_space(**s)) {
        (*s)++;
    }
}

static int take(const char **s, int c)
{
    skip_blanks(s);
    if (**s != c) {
        return 0;
    }
    (*s)++;
    return 1;
}

static int take_dots(const char **s)
{
    skip_blanks(s);
    if ((*s)[0] != '.' || (*s)[1] != '.') {
        return 0;
    }
    *s += 2;
    return 1;
}

/* A name or keyword: letters, digits and '_', not digits only */
static int read_word(const char **s, char *out)
{
    size_t len = 0;
    int letters = 0;
    skip_blanks(s);
    while (is_alnum((*s)[len]) || (*s)[len] == '_') {
        letters |= !is_digit((*s)[len]);
        len++;
    }
    if (len == 0 || len >= NAME_SIZE || !letters) {
        return 0;
    }
    memcpy(out, *s, len);
    out[len] = '\0';
    *s += len;
    return 1;
}

static int read_decimal(const char **s, int *value)
{
    int v = 0, digits = 0;
    skip_blanks(s);
    for (; is_digit(**s) && digits < 6; (*s)++, digits++) {
        v = v * 10 + (**s - '0');
    }
    *value = v;
    return digits > 0 && !is_alnum(**s) && **s != '_';
}

/* "<n>" or "[<n>, <n>..<m>, ...]"; returns the number of pins, -1 if it
 * is something else */
static int read_pin_list(const char **s, int *pins)
{
    int n = 0;
    if (!take(s, '[')) {
        return read_decimal(s, &pins[0]) ? 1 : -1;
    }
    do {
        int a, b;
        if (!read_decimal(s, &a)) {
            return -1;
        }
        b = a;
        if (take_dots(s) && !read_decimal(s, &b)) {
            return -1;
        }
        for (int v = a;; v += (b >= a ? 1 : -1)) {
            if (n >= PLD_MAX_LIST) {
                return -1;
            }
            pins[n++] = v;
            if (v == b) {
                break;
            }
        }
    } while (take(s, ','));
    return take(s, ']') ? n : -1;
}

/* "[!]<name>" or "[!][<name>, <name><n>..<m>, ...]", where <name><n>..<m>
 * (or ..<name><m>) stands for the names numbered n to m; returns the
 * number of names, -1 if it is something else */
static int read_name_list(const char **s, pld_name_t *names)
{
    int all_low = take(s, '!');
    int n = 0;
    if (!take(s, '[')) {
        names[0].low = (uint8_t)all_low;
        return read_word(s, names[0].name) ? 1 : -1;
    }
    do {
        int low = take(s, '!') ^ all_low;
        char word[NAME_SIZE], last[NAME_SIZE];
        size_t len, stem;
        int a, b;
        if (!read_word(s, word)) {
            return -1;
        }
        if (!take_dots(s)) {
            if (n >= PLD_MAX_LIST) {
                return -1;
            }
            snprintf(names[n].name, NAME_SIZE, "%s", word);
            names[n++].low = (uint8_t)low;
            continue;
        }
        len = strlen(word);
        for (stem = len; stem > 0 && is_digit(word[stem - 1]); stem--) {
        }
        if (stem == len || len - stem > 5 || (word[stem] == '0' && len - stem > 1)) {
            return -1;      /* no number, or one written with leading zeroes */
        }
        a = atoi(word + stem);
        skip_blanks(s);
        if (is_digit(**s)) {
            if (!read_decimal(s, &b)) {
                return -1;
            }
        } else {
            size_t i;
            if (!read_word(s, last) || strncmp(last, word, stem) != 0 || last[stem] == '\0' ||
                strlen(last) - stem > 5) {
                return -1;
            }
            for (i = stem; is_digit(last[i]); i++) {
            }
            if (last[i] != '\0') {
                return -1;
            }
            b = atoi(last + stem);
        }
        for (int v = a;; v += (b >= a ? 1 : -1)) {
            if (n >= PLD_MAX_LIST || snprintf(names[n].name, NAME_SIZE, "%.*s%d", (int)stem, word, v) >= NAME_SIZE) {
                return -1;
            }
            names[n++].low = (uint8_t)low;
            if (v == b) {
                break;
            }
        }
    } while (take(s, ','));
    return take(s, ']') ? n : -1;
}

/* The order cupl sorts names in: by the text in front of a trailing
 * number, then by the number ("q2" < "q10") */
static int compare_names(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b), sa = la, sb = lb;
    int order;
    while (sa > 0 && is_digit(a[sa - 1])) {
        sa--;
    }
    while (sb > 0 && is_digit(b[sb - 1])) {
        sb--;
    }
    if (sa == la || sb == lb) {
        return strcmp(a, b);
    }
    order = strncmp(a, b, sa < sb ? sa : sb);
    if (order == 0 && sa != sb) {
        order = sa < sb ? -1 : 1;
    }
    if (order == 0 && atol(a + sa) != atol(b + sb)) {
        order = atol(a + sa) < atol(b + sb) ? -1 : 1;
    }
    if (order == 0 && la != lb) {
        order = la < lb ? -1 : 1;
    }
    return order;
}

/* One statement (the text in front of a ';') that starts with PIN, FIELD
 * or DEVICE; anything that is not of the forms above is left alone. */
static void read_pld_statement(const char *s)
{
    char word[NAME_SIZE];
    pld_name_t names[PLD_MAX_LIST];
    int pins[PLD_MAX_LIST];
    int npins, nnames;
    if (!read_word(&s, word)) {
        return;
    }
    if (strcasecmp(word, "pin") == 0 || strcasecmp(word, "pinnode") == 0) {
        npins = read_pin_list(&s, pins);
        if (npins < 1 || !take(&s, '=')) {
            return;
        }
        nnames = read_name_list(&s, names);
        skip_blanks(&s);
        if (nnames != npins || *s != '\0') {
            return;
        }
        for (int i = 0; i < npins && g_pld.npins < PLD_MAX_PINS; i++) {
            g_pld.pins[g_pld.npins].number = pins[i];
            g_pld.pins[g_pld.npins++].name = names[i];
        }
    } else if (strcasecmp(word, "field") == 0 || strcasecmp(word, "fld") == 0) {
        pld_field_t *field, **link;
        if (!read_word(&s, word) || !take(&s, '=')) {
            return;
        }
        nnames = read_name_list(&s, names);
        skip_blanks(&s);
        if (nnames < 1 || *s != '\0') {
            return;
        }
        field = alloc_tracked(sizeof(*field), "field initialization");
        snprintf(field->name, sizeof(field->name), "%s", word);
        field->count = nnames;
        field->members = alloc_tracked((size_t)nnames * sizeof(pld_name_t), "field initialization");
        memcpy(field->members, names, (size_t)nnames * sizeof(pld_name_t));
        for (link = &g_pld.fields; *link != NULL && compare_names((*link)->name, word) <= 0; link = &(*link)->next) {
        }
        field->next = *link;
        *link = field;
    } else if (strcasecmp(word, "device") == 0 && g_pld.device[0] == '\0') {
        /* the whole name, hyphens included ("lc4064ze-tq100") */
        size_t len = 0;
        skip_blanks(&s);
        while (is_device_char(s[len])) {
            len++;
        }
        if (len > 0 && len <= DL_ENTRY_NAME_SIZE && len < NAME_SIZE) {
            memcpy(word, s, len);
            word[len] = '\0';
            copy_lowercase(g_pld.device, word);
        }
    }
}

/* Does a PIN, FIELD or DEVICE statement start at s (the start of a line)? */
static int is_declaration(const char *s)
{
    static const char *const k_words[5] = { "pin", "pinnode", "field", "fld", "device" };
    skip_blanks(&s);
    for (int i = 0; i < 5; i++) {
        size_t len = strlen(k_words[i]);
        if (strncasecmp(s, k_words[i], len) == 0 && !is_alnum(s[len]) && s[len] != '_') {
            return 1;
        }
    }
    return 0;
}

/* -- the define pass ------------------------------------------------------
 * As in cupl, character by character and with its comments in the text: a
 * defined name is replaced wherever it stands and no letter follows it,
 * the longest name first; its text is not looked at again.  Characters
 * wait in `pending` as long as a name could start with them.  So a name of
 * the greatest length is replaced whatever follows it, and what is pending
 * in front of a directive line is written as it is: a name that stands
 * there, closer to the end of its line than the longest name is long, is
 * not replaced. */
static void pp_write(int c)
{
    if (g_pp.length < PLD_MAX_TEXT) {
        g_pp.text[g_pp.length++] = (char)c;
    }
}

/* The defined name at the front of the pending characters, NULL if none */
static const pld_define_t *pp_match(void)
{
    const pld_define_t *best = NULL;
    for (int i = 0; i < g_pp.ndefines; i++) {
        const pld_define_t *d = &g_pp.defines[i];
        if (!d->defined || d->length > g_pp.npending || (best != NULL && d->length <= best->length) ||
            memcmp(g_pp.pending, d->name, (size_t)d->length) != 0) {
            continue;
        }
        if (d->length == g_pp.npending || !is_alpha((unsigned char)g_pp.pending[d->length])) {
            best = d;
        }
    }
    return best;
}

static void pp_drop(int count)
{
    memmove(g_pp.pending, g_pp.pending + count, (size_t)(g_pp.npending - count));
    g_pp.npending -= count;
}

static void pp_replace(const pld_define_t *d)
{
    pp_drop(d->length);
    for (const char *v = d->value; *v != '\0'; v++) {
        pp_write(*v);
    }
}

/* One character of the text */
static void pp_put(int c)
{
    const pld_define_t *d;
    g_pp.pending[g_pp.npending++] = (char)c;
    if (g_pp.npending > g_pp.longest) {
        pp_write(g_pp.pending[0]);
        pp_drop(1);
    }
    if (g_pp.npending >= g_pp.longest && (d = pp_match()) != NULL) {
        pp_replace(d);
    }
}

/* Write what is pending: at the end of a file names are still replaced,
 * in front of a directive line they are not. */
static void pp_flush(int replacing)
{
    while (g_pp.npending > 0) {
        const pld_define_t *d = replacing ? pp_match() : NULL;
        if (d != NULL) {
            pp_replace(d);
        } else {
            pp_write(g_pp.pending[0]);
            pp_drop(1);
        }
    }
}

static pld_define_t *pp_find(const char *name)
{
    for (int i = 0; i < g_pp.ndefines; i++) {
        if (strcmp(g_pp.defines[i].name, name) == 0) {
            return &g_pp.defines[i];
        }
    }
    return NULL;
}

/* The next word of a directive line (anything up to a blank), "" at its end */
static void pp_word(const char **s, char *out, size_t size)
{
    size_t len = 0;
    while (**s == ' ' || **s == '\t') {
        (*s)++;
    }
    for (; **s != '\0' && **s != ' ' && **s != '\t'; (*s)++) {
        if (len + 1 < size) {
            out[len++] = **s;
        }
    }
    out[len] = '\0';
}

/* $DEFINE name text: the text is the rest of the line without a comment
 * and the blanks in front of it.  A name that is defined keeps its text. */
static void pp_define(const char *s)
{
    char name[PLD_MAX_DEFINE_NAME + 2];
    pld_define_t *d;
    size_t len;
    pp_word(&s, name, sizeof(name));
    if (name[0] == '\0' || strlen(name) > PLD_MAX_DEFINE_NAME) {
        return;
    }
    d = pp_find(name);
    if (d != NULL && d->defined) {
        return;
    }
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    len = strstr(s, "/*") != NULL ? (size_t)(strstr(s, "/*") - s) : strlen(s);
    for (; len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t'); len--) {
    }
    if (d == NULL) {
        if (g_pp.ndefines >= PLD_MAX_DEFINES) {
            return;
        }
        d = &g_pp.defines[g_pp.ndefines++];
        d->name = dup_string(name, "initialization");
        d->length = (int)strlen(name);
        d->defined = 1;
        /* as in cupl, only a new name changes how far ahead is looked */
        g_pp.longest = 0;
        for (int i = 0; i < g_pp.ndefines; i++) {
            if (g_pp.defines[i].defined && g_pp.defines[i].length > g_pp.longest) {
                g_pp.longest = g_pp.defines[i].length;
            }
        }
    }
    d->defined = 1;
    d->value = alloc_tracked(len + 1, "initialization");
    memcpy(d->value, s, len);
    d->value[len] = '\0';
}

static void pp_read_file(FILE *fp, int depth);

/* $INCLUDE file: the file is looked for as cupl does, next to the design
 * and in the directory of the device library and its Macro directory. */
static void pp_include(const char *s, int depth)
{
    static const char *const k_sub[3] = { "", "", "Macro/" };
    char name[260];
    const char *dirs[3];
    char *lib_dir = dup_string(g_args[2] != NULL ? g_args[2] : "", "initialization");
    char *slash = strrchr(lib_dir, '/');
    FILE *fp;
    pp_word(&s, name, sizeof(name));
    if (name[0] == '\0' || depth >= PLD_MAX_NESTING) {
        return;
    }
    if (slash != NULL) {
        slash[1] = '\0';
    } else {
        lib_dir[0] = '\0';
    }
    dirs[0] = g_dir_prefix;
    dirs[1] = dirs[2] = lib_dir;
    fp = open_file(name, "rt");
    for (int i = 0; fp == NULL && i < 3 && strchr(name, '/') == NULL && strchr(name, '\\') == NULL; i++) {
        size_t size = strlen(dirs[i]) + strlen(k_sub[i]) + strlen(name) + 1;
        char *path = alloc_tracked(size, "initialization");
        snprintf(path, size, "%s%s%s", dirs[i], k_sub[i], name);
        if (dirs[i][0] != '\0') {
            fp = open_file(path, "rt");
        }
        free_tracked(path);
    }
    free_tracked(lib_dir);
    if (fp != NULL) {
        pp_read_file(fp, depth + 1);
    }
}

/* A line that starts with '$'; s is what follows the '$'.  The directives
 * of the macro pass are left out; for the define pass an $INCLUDE file is
 * already part of the text. */
static void pp_directive(const char *s, int depth)
{
    static const char *const k_define_pass[6] = { "ifdef", "ifndef", "else", "endif", "define", "undef" };
    char word[16], name[PLD_MAX_DEFINE_NAME + 2];
    pld_define_t *d;
    pp_word(&s, word, sizeof(word));
    copy_lowercase(word, word);
    for (int i = 0; i < 6; i++) {
        if (strcmp(word, k_define_pass[i]) == 0) {
            pp_flush(0);
        }
    }
    if (strcmp(word, "ifdef") == 0 || strcmp(word, "ifndef") == 0) {
        pp_word(&s, name, sizeof(name));
        d = pp_find(name);
        if (g_pp.nesting < PLD_MAX_NESTING) {
            g_pp.nesting++;
            g_pp.outer[g_pp.nesting] = (uint8_t)g_pp.reading;
            g_pp.taken[g_pp.nesting] = (uint8_t)((d != NULL && d->defined) == (word[2] == 'd'));
            g_pp.reading = g_pp.reading && g_pp.taken[g_pp.nesting];
        }
    } else if (strcmp(word, "else") == 0) {
        if (g_pp.nesting > 0) {
            g_pp.reading = g_pp.outer[g_pp.nesting] && !g_pp.taken[g_pp.nesting];
        }
    } else if (strcmp(word, "endif") == 0) {
        if (g_pp.nesting > 0) {
            g_pp.reading = g_pp.outer[g_pp.nesting--];
        }
    } else if (!g_pp.reading) {
        return;
    } else if (strcmp(word, "define") == 0) {
        pp_define(s);
    } else if (strcmp(word, "undef") == 0) {
        pp_word(&s, name, sizeof(name));
        d = pp_find(name);
        if (d != NULL) {
            d->defined = 0;
        }
    } else if (strcmp(word, "include") == 0) {
        pp_include(s, depth);
    }
}

/* One file: a line that starts with '$' is a directive, the other lines
 * are text. */
static void pp_read_file(FILE *fp, int depth)
{
    size_t size = 256, len = 0;
    char *line = alloc_tracked(size, "initialization");
    const char *start;
    int c;
    do {
        c = read_char(fp);
        if (c != '\n' && c != EOF) {
            if (len + 2 > size) {
                char *grown = alloc_tracked(size * 2, "initialization");
                memcpy(grown, line, len);
                free_tracked(line);
                line = grown;
                size *= 2;
            }
            line[len++] = (char)(c == '\0' || c == '\r' ? ' ' : c);
            continue;
        }
        line[len] = '\0';
        for (start = line; *start == ' ' || *start == '\t'; start++) {
        }
        if (*start == '$') {
            pp_directive(start + 1, depth);
        } else if (g_pp.reading) {
            for (size_t i = 0; i < len; i++) {
                pp_put(line[i]);
            }
            pp_put('\n');
        }
        len = 0;
    } while (c != EOF);
    free_tracked(line);
    close_file(fp);
}

/* Blank out the comments of the text */
static void blank_comments(char *text)
{
    int in_comment = 0;
    for (char *s = text; *s != '\0'; s++) {
        if (!in_comment && s[0] == '/' && s[1] == '*') {
            in_comment = 1;
            *s++ = ' ';
            *s = ' ';
        } else if (in_comment && s[0] == '*' && s[1] == '/') {
            in_comment = 0;
            *s++ = ' ';
            *s = ' ';
        } else if (in_comment && *s != '\n') {
            *s = ' ';
        }
    }
}

/* PROPERTY ATMEL { name = value; ... } statements: the fitter of the
 * ATF150x keeps its pin keeper on unless pin_keep is off. */
static void read_pld_properties(const char *text)
{
    for (const char *s = text; *s != '\0'; s++) {
        char word[NAME_SIZE];
        const char *p = s;
        if (!is_alpha(*s) || (s > text && (is_alnum(s[-1]) || s[-1] == '_')) ||
            !read_word(&p, word) || strcasecmp(word, "property") != 0 ||
            !read_word(&p, word) || strcasecmp(word, "atmel") != 0 || !take(&p, '{')) {
            continue;
        }
        while (*p != '\0' && *p != '}') {
            char name[NAME_SIZE], value[NAME_SIZE];
            if (read_word(&p, name)) {
                take(&p, '=');
                if (read_word(&p, value) && strcasecmp(name, "pin_keep") == 0 &&
                    strcasecmp(value, "off") == 0) {
                    g_pld.pin_keep_off = 1;
                }
            }
            while (*p != '\0' && *p != ';' && *p != '}') {
                p++;
            }
            if (*p == ';') {
                p++;
            }
        }
        s = *p == '\0' ? p - 1 : p;
    }
}

/* Read the declarations of <design>.pld, if the file is there. */
static void read_pld(void)
{
    char *name = make_file_name(g_dir_prefix, g_base_name, ".pld");
    FILE *fp = open_file(name, "rt");
    char *text;
    memset(&g_pld, 0, sizeof(g_pld));
    if (fp == NULL) {
        return;
    }
    g_pld.file = name;
    g_pld.pins = alloc_tracked(PLD_MAX_PINS * sizeof(pld_pin_t), "initialization");
    memset(&g_pp, 0, sizeof(g_pp));
    g_pp.reading = 1;
    text = g_pp.text = alloc_tracked(PLD_MAX_TEXT + 2, "initialization");
    pp_read_file(fp, 0);
    pp_flush(1);
    text[g_pp.length] = '\0';
    blank_comments(text);
    read_pld_properties(text);
    /* statements end with ';'; a declaration also starts at the start of
     * a line, whatever stands in front of it */
    for (char *s = text; *s != '\0'; ) {
        char *end = strchr(s, ';');
        char *start = s;
        if (end == NULL) {
            break;
        }
        *end = '\0';
        for (char *p = s; p != NULL && *p != '\0'; ) {
            if (is_declaration(p)) {
                start = p;
            }
            p = strchr(p, '\n');
            if (p != NULL) {
                p++;
            }
        }
        if (is_declaration(start)) {
            read_pld_statement(start);
        }
        s = end + 1;
    }
    free_tracked(text);
}

int pld_pin_keep_off(void)
{
    memset(&g_pld, 0, sizeof(g_pld));
    read_pld();
    return g_pld.pin_keep_off;
}

static int pin_by_name(const char *name)
{
    for (int p = 1; p <= g_jed.nsignals; p++) {
        if (strcmp(g_jed.pins[p].name, name) == 0) {
            return p;
        }
    }
    return 0;
}

/* Give the pins the names of the .pld file.  The first declaration of a
 * pin counts, and a name another pin has is not taken.  A pin without a
 * declaration keeps its default name P<n>, unless the file gives that name
 * to another pin: then it is PIN<n>. */
static void name_pins(void)
{
    if (!g_pld.use_names) {
        if (g_pld.npins > 0 && g_pld.interactive) {
            stream_printf(stdout, "pin names of %s are not used: they are for device %s\n", g_pld.file, g_pld.device);
        }
        return;
    }
    for (int i = 0; i < g_pld.npins; i++) {
        const pld_pin_t *decl = &g_pld.pins[i];
        int taken = 0;
        jpin_t *pin;
        if (decl->number < 1 || decl->number > g_jed.nsignals || g_jed.pins[decl->number].named) {
            continue;
        }
        for (int p = 1; p <= g_jed.nsignals; p++) {
            taken |= g_jed.pins[p].named && strcmp(g_jed.pins[p].name, decl->name.name) == 0;
        }
        if (taken) {
            continue;
        }
        pin = &g_jed.pins[decl->number];
        snprintf(pin->name, sizeof(pin->name), "%s", decl->name.name);
        pin->low = decl->name.low;
        pin->named = 1;
        g_jed.pld_name = g_pld.file;
    }
    for (int p = 1; p <= g_jed.nsignals; p++) {
        jpin_t *pin = &g_jed.pins[p];
        for (int q = 1; q <= g_jed.nsignals && !pin->named; q++) {
            if (g_jed.pins[q].named && strcmp(g_jed.pins[q].name, pin->name) == 0) {
                snprintf(pin->name, sizeof(pin->name), "PIN%d", p);
                break;
            }
        }
    }
}

/* A macrocell whose fuses make it an input does not drive its pin: product
 * terms it has are without effect. Decode the programmed pin mode even
 * when the source design declares that pin as an output. */
static void warn_dead_terms(void)
{
    for (int p = 1; p <= g_jed.npins; p++) {
        const jpin_t *pin = &g_jed.pins[p];
        char text[NAME_SIZE + 16];
        if (pin->node >= 0 || pin->array < 0 || array_rows(pin->array) == 0 ||
            (g_jed.steering && pin->off_enable >= 0)) {
            continue;
        }
        if (pin->named) {
            snprintf(text, sizeof(text), "%d (%s)", p, pin->name);
        } else {
            snprintf(text, sizeof(text), "%d", p);
        }
        print_warning_now(ERR_JEDEC_DEAD_TERMS, text);
    }
}

/* Define the fields of the .pld file whose members are all named pins. */
static void define_pld_fields(void)
{
    for (const pld_field_t *f = g_pld.use_names ? g_pld.fields : NULL; f != NULL; f = f->next) {
        field_t *field;
        int ok = pin_by_name(f->name) == 0 && find_field(f->name) == NULL;
        for (int i = 0; ok && i < f->count; i++) {
            int p = pin_by_name(f->members[i].name);
            ok = p != 0 && g_jed.pins[p].named && !f->members[i].low;
        }
        if (!ok) {
            continue;
        }
        field = define_field(dup_string(f->name, "field initialization"));
        field->members = list_new();
        for (int i = 0; i < f->count; i++) {
            list_node_t *node = node_new();
            node->u.sym = &g_syms[g_jed.pins[pin_by_name(f->members[i].name)].sym];
            node->kind = 0xd;
            node->flags |= 1;
            list_append(node, field->members);
        }
    }
}

/* -------------------------------------------------------------------------
 * Entry points
 * ------------------------------------------------------------------------- */

/* Tell on the console what the fuse map was taken for: the device, and
 * which pins are inputs and outputs as the macrocells are programmed. */
static void print_summary(const char *jed_name)
{
    static const char *const k_title[3] = { "inputs:", "combinatorial outputs:", "registered outputs:" };
    stream_printf(stdout, "fuse map %s: %lu fuses, simulated as device %s\n", jed_name, (unsigned long)g_jed.nfuses,
                  g_device_name);
    if (g_jed.pld_name != NULL) {
        stream_printf(stdout, "pin names from %s\n", g_jed.pld_name);
    }
    for (int what = 0; what < 3; what++) {
        int any = 0;
        for (int p = 1; p <= g_jed.npins; p++) {
            const jpin_t *pin = &g_jed.pins[p];
            int is = pin->node < 0 ? 0 : (registered_node(pin->node) ? 2 : 1);
            if (is != what) {
                continue;
            }
            if (what == 0) {
                /* not the supply pins and pins without a way into the array */
                int kind = dev_pin(pin->in_rec)[PIN_KIND];
                if (pin->in_rec < 0 || kind == 2 || kind == 3 || (pin->column < 0 && kind == 0)) {
                    continue;
                }
            }
            if (!any) {
                stream_printf(stdout, "  %-23s", k_title[what]);
                any = 1;
            }
            if (pin->named) {
                stream_printf(stdout, " %d=%s%s", p, pin->low ? "!" : "", pin->name);
            } else {
                stream_printf(stdout, " %d", p);
            }
        }
        if (any) {
            stream_printf(stdout, "\n");
        }
    }
}

/* An output enable pin enables the outputs unless a vector drives it:
 * a design that does not declare the pin has its outputs enabled, and so
 * has a fuse map simulated without the pin in the ORDER list.  A pin that
 * the design declares is one of its inputs, unknown until a vector drives
 * it, as in the simulation of the compiled design. */
int jedec_text_container(void)
{
    return !g_jed.binary;
}

void jedec_design_bound(void)
{
    if (jed150x_active() || jed95_active() || jed4k_active() || matrix_active()) return;
    if (g_jed.pal23) {
        int control = -1;
        for (int i = 0; i < g_nsyms; i++)
            if (g_cells[i].is_node && g_cells[i].node_type == NT_OBSERVE) control = i;
        for (int i = 0; i < g_nsyms && control >= 0; i++) {
            cell_t *c = &g_cells[i];
            if (!c->is_node || c->number > MAX_PINS ||
                (c->node_type != NT_REGISTER && c->node_type != NT_COMBINATORIAL)) continue;
            unsigned observed = g_jed.pins[c->number].observe_target;
            if (!observed) continue;
            c->observe_control = control;
            for (int j = 0; j < g_nsyms; j++) {
                const cell_t *r = &g_cells[j];
                if (r->is_node && r->node_type == NT_REGISTER && r->number == observed) {
                    c->observe_register = r->node_state->s[1];
                    break;
                }
            }
        }
    }
    int active = dev_header()[0x2e] == 4 ? LV_HIGH : LV_LOW;
    for (unsigned i = 0; jedec_bank_controls() && i < g_jed.plane->cell_count; i++) {
        const devdecode_plane_cell_t *c = &g_jed.plane->cells[i];
        if (c->preload && g_jed.pins[c->preload].sym >= 0) g_vec_level[g_jed.pins[c->preload].sym] = LV_HIGH;
        if (c->reset && g_jed.pins[c->reset].sym >= 0) g_vec_level[g_jed.pins[c->reset].sym] = LV_HIGH;
    }
    for (int i = 0; i < g_nsyms; i++) {
        unsigned pin = g_syms[i].pin;
        if (g_syms[i].pin_rec >= 0 && (dev_pin(g_syms[i].pin_rec)[PIN_KIND] == PIN_KIND_ENABLE ||
                 (g_jed.global_enable && (int)pin == g_jed.global_enable)) &&
            !(pin >= 1 && pin <= (unsigned)g_jed.npins && g_jed.pins[pin].named)) {
            g_vec_level[i] = (uint8_t)active;
        }
    }
}

/* The PLS155/157/159 register banks are enabled through a control term
 * that reads /OE (pin 11) like any array input, not through the level
 * set above. An input that no vector drives is unknown to the array, so
 * a design without pin 11 showed its registered outputs as X, while ABS
 * simulation of the same design leaves them enabled. Give an undriven
 * enable pin the enabling level in the input vector as well. A pin that
 * the .pld file declares stays unknown until driven, as in ABS
 * simulation, where it is a symbol of the design. */
void jedec_hold_undriven_enables(void)
{
    if (!g_jed.pls) return;
    for (int i = 0; i < g_nsyms; i++) {
        unsigned pin = g_syms[i].pin;
        if (g_syms[i].pin_rec < 0 || dev_pin(g_syms[i].pin_rec)[PIN_KIND] != PIN_KIND_ENABLE ||
            pin < 1 || pin > (unsigned)g_jed.npins || g_jed.pins[pin].named ||
            (g_vec_level[i] != LV_LOW && g_vec_level[i] != LV_HIGH))
            continue;
        int driven = 0;
        for (int k = 0; k < g_value_count && !driven; k++)
            driven = g_order[k].sym_index == i;
        if (!driven) set_input_value(g_vec_level[i], i);
    }
}

sym_t *jedec_pin_symbol(const char *name, int *inverted, int *node_level)
{
    int ball = matrix_active() ? matrix_ball_pin(name) :
               jed95_active() ? jed95_ball_pin(name) :
               jed4k_active() ? jed4k_ball_pin(name) : jed150x_ball_pin(name);
    if (ball) {
        *inverted = g_jed.pins[ball].low;
        return &g_syms[g_jed.pins[ball].sym];
    }
    int number = 0;
    int numbered = (name[0] == 'P' || name[0] == 'p') && name[1] >= '1' && name[1] <= '9';
    if (numbered) {
        for (const char *p = name + 1; *p != '\0'; p++) {
            if (*p < '0' || *p > '9' || number > g_jed.nsignals)
                return NULL;
            number = number * 10 + (*p - '0');
        }
    } else {
        number = pin_by_name(name);
    }
    if (number < 1 || number > g_jed.nsignals)
        return NULL;
    if (g_jed.pins[number].alias >= 0) {
        const jpin_t *pin = &g_jed.pins[g_jed.pins[number].alias];
        /* Read the shared FF before polarity and OE. Inverting the pin's
         * result is insufficient: a disabled pin reports Z, not Q. */
        *node_level = 1;
        *inverted = pin->low ^ (!numbered && g_jed.pins[number].low);
        return &g_syms[pin->out_sym];
    }
    if (!numbered)
        return NULL;
    *inverted = g_jed.pins[number].low;
    return find_symbol(g_jed.pins[number].name);
}

/* JEDEC programmers also put a bare part number in the design field.
 * Only translate complete names. In particular, a QF shared by PAL
 * layouts is never enough evidence for polarity or register allocation. */
static const char *programmer_part(const char *name)
{
    static const struct { const char *part, *entry; } names[] = {
        {"GAL16V8", "g16v8"}, {"GAL16V8A", "g16v8"}, {"GAL16V8QS", "g16v8"},
        {"GAL20V8", "g20v8"}, {"GAL20V8A", "g20v8"}, {"GAL20V8QS", "g20v8"},
        {"GAL20V8V", "g20v8lcc"}, {"GAL20V8AV", "g20v8lcc"}, {"GAL20V8QSV", "g20v8lcc"},
        {"EC16P8", "p1016p8"}, {"GAL20RA10", "g20ra10"},
        {"PAL22V10", "p22v10"}, {"GAL22V10", "g22v10"},
        {"GAL22V10V", "g22v10lcc"}, {"GAL22CV10", "p22v10"},
        {"GAL22CV10V", "p22v10lcc"}, {"GAL6001", "g6001"},
        {"GAL6001V", "g6001lcc"}, {"MAPL128", "mapl128"}, {"MAPL144", "mapl144"},
        {"PAL16C4", "p1016c4"}, {"PAL16P4", "p1016p4"},
        {"PAL16PE8", "p1016pe8"}, {"PAL16RD8", "p1016rd8"}, {"PAL16RM4", "p1016rm4"}
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
        const char *entry = names[i].entry;
        if (!strcasecmp(name, names[i].part))
            return entry;
        if (!strncmp(entry, "p1016", 5) && !strncasecmp(names[i].part, "PAL", 3) &&
            (*name == 'P' || *name == 'p') && !strcasecmp(name + 1, entry + 3))
            return entry;
    }
    if (strncasecmp(name, "PAL", 3) || strlen(name) > 12) return NULL;
    if (!pal_supports_device(name)) return NULL;
    char *entry = dup_string(name + 2, "PAL name");
    copy_lowercase(entry, name + 2);
    entry[0] = 'p';
    return entry;
}

/* Only the interactive simulator lets adjacent source files choose the
 * device and prints the pin summary. Library callers may read names. */
void load_jedec_file(const char *jed_name, int flags)
{
    load_jed_logic(jed_name, flags, NULL, NULL);
}

void load_jed_logic(const char *jed_name, int flags, sim_equations_t *extra, char ***notes)
{
    int source_names = (flags & JLOAD_NAMES) != 0;
    int interactive = (flags & JLOAD_INTERACTIVE) != 0;
    char reason[200];
    char text[400];
    jed_map_t map;
    char *design;
    char *part;
    FILE *fp;

    memset(&g_jed, 0, sizeof(g_jed));
    fp = open_file(jed_name, "rb");
    if (fp == NULL) {
        fatal_error(ERR_OPEN, jed_name);
    }
    unsigned char magic[12];
    size_t got = extra ? fread(magic, 1, sizeof(magic), fp) : 0;
    int pof = got >= 4 && !memcmp(magic, "POF\0", 4);
    /* The single-stream POF has six packets. Classic and MAX 5000
     * have separate matrix packets and always use at least seven. */
    int stream = pof && got == sizeof(magic) && rd32(magic+8) == 6;
    if (extra) rewind(fp);
    const char *xepld = extra && !pof ? xc73_target(fp, g_args[4]) : NULL;
    int *words = xepld ? alloc_tracked(65536 * sizeof(*words), "XEPLD image") : NULL;
    pof_info_t info;
    int loaded = stream ? pof_read_stream(fp, &map, &info, reason, sizeof(reason)) :
                 xepld ? jed_xepld_words(fp, xepld, &map, words, reason, sizeof(reason)) :
                 pof ? classic_pof(fp, &map, reason, sizeof(reason)) :
                 jed_read_ex(fp, &map, (jed_read_policy_t)((flags & JLOAD_STRICT ? JED_READ_STRICT : 0) |
                                                       (extra ? JED_READ_WARP : 0)),
                             reason, sizeof(reason));
    if (stream && loaded && info.security) {
        snprintf(reason, sizeof(reason), "%s: unsupported POF security field", map.design);
        jed_free(&map);
        loaded = 0;
    }
    if (!loaded) {
        close_file(fp);
        snprintf(text, sizeof(text), "%s: %s", jed_name, reason);
        fatal_error(ERR_JEDEC_FILE, text);
    }
    close_file(fp);
    g_jed.binary = pof || xepld;
    /* into tracked memory, so that an error from here on releases it */
    g_jed.nfuses = (uint32_t)map.nfuses;
    g_jed.qp = map.pins;
    g_jed.fuses = alloc_tracked(map.nfuses + 1, "initialization");
    memcpy(g_jed.fuses, map.fuses, map.nfuses);
    design = dup_string(map.design != NULL ? map.design : "", "initialization");
    /* The part a fuse map of the Xilinx tools names: "N DEVICE XC95144XL-10-TQ100" */
    const char *note = "";
    for (size_t i = 0; i < map.nfields && !*note; i++)
        if (!strncmp(map.fields[i], "N DEVICE ", 9)) note = map.fields[i] + 9;
        else if (!strncmp(map.fields[i], "NOTE DEVICE NAME", 16) && strchr(map.fields[i], ':'))
            /* "NOTE DEVICE NAME :LC4032V-75T44I" */
            note = strchr(map.fields[i], ':') + 1 + strspn(strchr(map.fields[i], ':') + 1, " \t");
        else if (extra && !strncasecmp(map.fields[i], "ND EP", 5)) note = map.fields[i] + 3;
    part = dup_string(note, "initialization");
    int lsi_restricted = 0;
    const char *package_note = "";
    for (size_t i = 0; extra && i < map.nfields; i++) {
        const char *s = map.fields[i];
        if (((*s == 'G' || *s == 'g') && s[1 + strspn(s + 1, " \t")] != '0') ||
            *s == 'U' || *s == 'u' || !strncasecmp(s, "N User Electronic", 17))
            lsi_restricted = 1;
        if (strncasecmp(map.fields[i], "NOTE PACKAGE ", 13)) continue;
        const char *value = map.fields[i] + 13;
        value += strspn(value, " \t");
        if (*package_note && strcasecmp(value, package_note)) {
            jed_free(&map);
            fatal_error(ERR_JEDEC_DEVICE, "conflicting package notes");
        }
        package_note = dup_string(value, "initialization");
    }
    if (notes) {
        /* Retain only pin declarations from this validated image. */
        size_t n = 0;
        *notes = alloc_tracked((map.nfields + 1) * sizeof(char *), "pin notes");
        for (size_t i = 0; i < map.nfields; i++) {
            const char *field = map.fields[i];
            if (strncasecmp(field, "NOTE", 4) || !isspace((unsigned char)field[4])) continue;
            field += 4;
            field += strspn(field, " \t\r\n");
            size_t len = strcspn(field, " \t\r\n");
            if ((len == 3 && !strncasecmp(field, "PIN", 3)) ||
                (len == 4 && !strncasecmp(field, "PINS", 4)))
                (*notes)[n++] = dup_string(field + len, "pin notes");
        }
        (*notes)[n] = NULL;
    }
    jed_free(&map);

    read_header_device(design);
    if (flags & JLOAD_PART) {
        int forced = *g_args[4] && *g_args[4] != '&';
        const char *header = *g_jed.device ? g_jed.device : *part ? part : design;
        const char *alias = programmer_part(forced ? g_args[4] : header);
        if (alias) g_args[4] = alias;
    }
    memset(&g_pld, 0, sizeof(g_pld));
    if (source_names) {
        read_pld();
    }
    g_pld.interactive = interactive;
    const char *device = g_args[4][0] != '&' && g_args[4][0] != '\0' ? g_args[4] :
                         interactive && (jed150x_name_matches(g_pld.device, g_jed.nfuses, g_jed.qp) ||
                                         jed95_name_matches(g_pld.device, g_jed.nfuses, g_jed.qp) ||
                                         jed4k_name_matches(g_pld.device, g_jed.nfuses, g_jed.qp)) ?
                         g_pld.device : g_jed.device;
    if (extra) {
        const char *hint = *part ? part : !strncasecmp(design, "EP", 2) ? design : "";
        int matrix;
        if (stream) {
            const char *forced = *g_args[4] == '&' ? "" : g_args[4];
            matrix = !strncmp(design, "EPM7", 4) ?
                     max7_decode(extra, forced, design, g_jed.fuses, g_jed.nfuses) :
                     max9_decode(extra, forced, design, g_jed.fuses, g_jed.nfuses);
        } else if (pof && got == sizeof(magic) && rd32(magic+8) >= 80) {
            const char *forced = *g_args[4] == '&' ? "" : g_args[4];
            matrix = max5lab_decode(extra, forced, design, g_jed.fuses, g_jed.nfuses);
        } else if (xepld) {
            matrix = xc73_decode(extra, xepld, words);
        } else {
            matrix = lsi_decode(extra, device, design, g_jed.fuses, g_jed.nfuses,
                                g_jed.qp, lsi_restricted);
        }
        if (!matrix)
            matrix = flash370_decode(extra, device, *part ? part : design, package_note,
                                     g_jed.fuses, g_jed.nfuses, g_jed.qp);
        if (!matrix)
            matrix = ultra37k_decode(extra, device, *part ? part : design, package_note,
                                     g_jed.fuses, g_jed.nfuses, g_jed.qp);
        if (!matrix)
            matrix = cr2_decode(extra, device, *part ? part : design,
                                g_jed.fuses, g_jed.nfuses, g_jed.qp);
        if (!matrix)
            matrix = max5_decode(extra, device, hint, g_jed.fuses, g_jed.nfuses, g_jed.qp);
        if (!matrix)
            matrix = classic_decode(extra, device, hint, g_jed.fuses, g_jed.nfuses, g_jed.qp);
        if (!matrix)
            matrix = pld_equations(extra, device, g_jed.qp, g_jed.fuses, g_jed.nfuses);
        if (matrix < 0) fatal_error(ERR_JEDEC_DEVICE, "invalid GAL6001 or MAPL geometry or mode");
        if (matrix && !interactive) {
            if (!(flags & JLOAD_COUNTED) && extra->npins >= SIM_TRUTH_PINS)
                fatal_error(ERR_JEDEC_DEVICE, "package requires the counted simulator interface");
            return;
        }
        if (matrix) matrix_open();
    }
    int graph = matrix_active() ||
                jed150x_load(g_jed.fuses, g_jed.nfuses, g_jed.qp, device, design);
    if (!graph && jed95_load(g_jed.fuses, g_jed.nfuses, g_jed.qp, device, part,
                             interactive || (flags & JLOAD_COUNTED))) {
        graph = 1;
        g_pld.use_names = jed95_same_package(g_pld.device);
        /* The legacy .dl image has a one-byte package size. The counted
         * interface uses the family package directly instead. */
        if (jed95_wide() && !interactive) return;
    } else if (!graph && jed4k_load(g_jed.fuses, g_jed.nfuses, g_jed.qp, device, part, design,
                                    flags & JLOAD_COUNTED)) {
        graph = 1;
        g_pld.use_names = jed4k_same_package(g_pld.device);
        if (jed4k_wide()) return;
    } else if (matrix_active()) {
        g_pld.use_names = !strcasecmp(g_pld.device, extra->device);
    } else if (graph) {
        g_pld.use_names = jed150x_same_package(g_pld.device);
    } else {
        choose_device(jed_name, !interactive, interactive);
    }
    if (!graph) {
        admit_atf_model();
        admit_feedback_model();
        admit_v8_model();
        admit_plc_model();
        admit_xv_model();
        admit_plane_model();
        admit_ecl_model();
        admit_pal_controls();
        admit_pal_sequence();
        admit_pal_async();
        admit_m16_model();
        admit_pal_v_model();
        admit_latch_model();
    }
    prepare_plane_rows();
    /* RM4 ORs a common clock with each register bank's local clock. */
    g_dev_is_isp1016 = g_jed.ecl && g_jed.ecl->combined_clock;
    /* option j adds the vectors to the file that was read */
    fusecraft_strcpy_trunc(g_abs_jedec_name, sizeof(g_abs_jedec_name), g_base_name);
    g_options |= OPT_N;
    read_header_items(design);
    g_jed.v5000 = g_jed.nfuses == 163164;
    memset(g_jed.valias, -1, sizeof(g_jed.valias));
    if (g_jed.v5000) prepare_v5000();
    if (g_jed.plc) prepare_plc();
    if (g_jed.palg) prepare_palg();
    if (g_jed.pal18u8) prepare_pal18u8();
    if (g_jed.m16) prepare_m16();
    if (g_jed.pls) prepare_pls();
    /* RS flip-flops reset raw Q to zero; the output inverter makes the
     * initial pin high regardless of the polarity XOR before D. */
    if (g_jed.plane && g_jed.plane->startup_low)
        ((uint8_t *)dev_header())[0x31] = 1;
    if (!graph) configure_power_down();
    prepare_atf_power();
    collect_pins();
    if (graph) {
        name_pins();
        build_symbols();
        build_frames();
        if (matrix_active()) matrix_symbols();
        else if (jed95_active()) jed95_symbols();
        else if (jed4k_active()) jed4k_symbols();
        else jed150x_symbols();
        define_pld_fields();
        if (interactive)
            stream_printf(stdout, "JEDEC simulation: %s (%d pins)\n", g_device_name, g_jed.npins);
        return;
    }
    if (g_jed.pls) {
        configure_pls();
        name_pins();
        build_symbols();
        build_pls_frames();
        define_pld_fields();
        if (interactive) print_summary(jed_name);
        return;
    }
    if (!g_jed.v5000) scan_arrays();
    if (g_jed.v5000)
        configure_v5000();
    else if (g_jed.atf)
        configure_atf();
    else if (g_jed.pal23)
        configure_pal23s8();
    else
        configure_macrocells();
    if (g_jed.pal32 || g_jed.ra10) configure_pal_async();
    if (g_jed.pal26) configure_pal26();
    if (g_jed.peel) configure_peel();
    if (g_jed.pal18n8) configure_pal18n8();
    if (g_jed.palg == 18) configure_palg();
    name_pins();
    if (g_jed.v5000) retain_v5000();
    if (!g_jed.atf && !g_jed.v5000)
        warn_dead_terms();
    build_symbols();
    build_frames();
    g_jed.pal_controls = NULL;
    g_jed.pal_sequence = NULL;
    g_jed.pal_async = NULL;
    g_jed.m16_decoder = NULL;
    g_jed.pal_v_decoder = NULL;
    g_jed.vdecoder = NULL;
    define_pld_fields();
    if (interactive) {
        print_summary(jed_name);
    }
}

const char *jedec_pin_name(unsigned pin, int *active_low)
{
    if ((jed95_wide() || jed4k_wide()) && g_pld.use_names) {
        for (int i = 0; i < g_pld.npins; i++) {
            if ((unsigned)g_pld.pins[i].number != pin) continue;
            *active_low = g_pld.pins[i].name.low;
            return g_pld.pins[i].name.name;
        }
        return NULL;
    }
    if (!pin || pin > (unsigned)g_jed.nsignals || pin >= SIM_TRUTH_PINS ||
        !g_jed.pins[pin].named) return NULL;
    *active_low = g_jed.pins[pin].low;
    return g_jed.pins[pin].name;
}

/* Build the design from <design>.jed: the counterpart of load_design(). */
void load_design_jedec(void)
{
    load_jed_logic(make_file_name(g_dir_prefix, g_base_name, ".jed"),
                   JLOAD_NAMES | JLOAD_INTERACTIVE, matrix_equations(), NULL);
}

/* Describe the physical pins of the map already decoded above. */
void jedec_truth_pins(sim_truth_t *table)
{
    if (jed150x_active()) { jed150x_truth_pins(table); return; }
    if (jed95_active()) { jed95_truth_pins(table); return; }
    if (jed4k_active()) { jed4k_truth_pins(table); return; }
    table->npins = (unsigned)g_jed.npins;
    snprintf(table->device, sizeof(table->device), "%s", g_device_name);
    const devdecode_generic_t *generic = generic_named(g_device_name);
    int input_control = generic && generic->input_control ? generic->input_control :
                                    (g_jed.npins == 28 ? 5 : 4);
    for (int p = 1; p <= g_jed.npins; p++) {
        const jpin_t *pin = &g_jed.pins[p];
        int latch_control = g_jed.input_storage && p == input_control;
        if (g_jed.hd) {
            latch_control = 0;
            for (unsigned i = 0; i < g_jed.v8->route_count; i++)
                if (g_jed.input_storage && g_jed.v8->routes[i].latch_gate == p)
                    latch_control = 1;
        }
        if (pin->node >= 0) {
            table->role[p] = registered_node(pin->node) ?
                             SIM_PIN_REGISTER : SIM_PIN_OUTPUT;
            table->outputs[table->noutputs++] = (unsigned)p;
        } else if (pin->in_rec >= 0) {
            int kind = dev_pin(pin->in_rec)[PIN_KIND];
            if (kind == 2 || kind == 3 || (pin->column < 0 && kind == 0)) {
                continue;
            }
            table->role[p] = SIM_PIN_INPUT;
            /* Dedicated resets and storage gates have no array column. */
            if ((pin->column >= 0 && g_jed.columns[pin->column].used) || kind == PIN_KIND_ENABLE ||
                p == g_jed.global_enable || kind == PIN_KIND_POWER_DOWN ||
                ecl_control_pin(p) ||
                latch_control) {
                table->inputs[table->ninputs++] = (unsigned)p;
            }
        }
    }
}

/* MegaPAL bank controls (MMI 1986 PAL/PLE Handbook, pp. 2-4, 2-119 and
 * 2-120). Assumptions where the data sheet is silent are marked; see
 * doc/device-implementation.md.
 *   - /PL low loads each register of a bank whose outputs are disabled
 *     (OE high) from the level driven onto its pin; the inverting output
 *     buffer then shows that level again. A bank whose outputs are enabled
 *     keeps its registers (assumption). Preload is asynchronous and wins
 *     over the clock; the registers hold the value after /PL rises.
 *   - /PS low (64R32) holds the registers of its bank low, before /PL
 *     (assumption: the data sheet does not say which control wins).
 *   - A control that the vectors do not drive is inactive (high), as an
 *     output enable that no vector drives enables. Unknown levels give
 *     unknown registers unless every choice gives the same level.
 * Registers of a bypassed bank are not observable and are left alone. */
int jedec_bank_controls(void)
{
    if (jed150x_active() || jed95_active() || jed4k_active() || !g_jed.plane) return 0;
    for (unsigned i = 0; i < g_jed.plane->cell_count; i++)
        if (g_jed.plane->cells[i].preload) return 1;
    return 0;
}

/* Is sym the pin of a MegaPAL output (ORDER names its register or
 * output symbol)? Its pad feeds only the preload input of its register:
 * the array reads Q-bar, not the pad. */
int jedec_bank_pad(int sym)
{
    if (!jedec_bank_controls() || sym < 0 || sym >= g_nsyms ||
        (g_syms[sym].kind != KIND_PIN && g_syms[sym].kind != KIND_PIN_EXT)) return 0;
    const devdecode_plane_cell_t *c = plane_cell(g_syms[sym].pin);
    return c && c->preload && (g_jed.pins[c->pin].sym == sym || g_jed.pins[c->pin].out_sym == sym);
}

static const order_t *order_entry(int sym)
{
    for (int i = 0; sym >= 0 && i < g_value_count; i++)
        if (g_order[i].sym_index == sym) return &g_order[i];
    return NULL;
}

/* The level a vector puts on a control pin: inactive (high) when no
 * vector names it. A C or K pulse passes through low, so it is active. */
static int control_level(unsigned pin)
{
    int sym = pin ? g_jed.pins[pin].sym : -1;
    if (sym < 0) return LV_HIGH;
    const order_t *o = order_entry(sym);
    if (o && (o->value == T_VAL_C || o->value == T_VAL_K)) return LV_LOW;
    return g_vec_level[sym];
}

/* The level driven onto an output pin from outside: only 0 and 1 drive. */
static int driven_level(const jpin_t *pin)
{
    const order_t *o = order_entry(pin->out_sym);
    if (!o) o = order_entry(pin->sym);
    if (!o || (o->value != T_VAL_0 && o->value != T_VAL_1)) return LV_UNKNOWN;
    return (o->value == T_VAL_1) != (o->positive != 1) ? LV_HIGH : LV_LOW;
}

int jedec_apply_bank_controls(void)
{
    int changed = 0;
    if (!jedec_bank_controls()) return 0;
    for (unsigned i = 0; i < g_jed.plane->cell_count; i++) {
        const devdecode_plane_cell_t *c = &g_jed.plane->cells[i];
        const jpin_t *pin = &g_jed.pins[c->pin];
        if (!c->preload || pin->node < 0 || !registered_node(pin->node) || pin->out_sym < 0) continue;
        /* The register state is kept with its D symbol. */
        int sym = pin->out_sym;
        int state = g_reg_state[sym];
        /* The pad drives P through an inverter: Q is the complement. */
        int next = bank_register_next(state, control_level(c->output_enable),
                                      control_level(c->preload), control_level(c->reset),
                                      driven_level(pin));
        if (next != state) {
            g_reg_state[sym] = g_reg_prev[sym] = g_reg_before[sym] = (uint8_t)next;
            changed = 1;
        }
    }
    return changed;
}

/* For the equations of a decoded map (equations.c). */
int jedec_clock_symbol(int sym)
{
    if (jed150x_active() || jed95_active() || jed4k_active() || sym < 0 || sym >= g_nsyms) return -1;
    unsigned p = g_syms[sym].pin;
    if (!p || p > (unsigned)g_jed.nsignals) return -1;
    const jpin_t *pin = &g_jed.pins[p];
    if (g_jed.gal20x) return g_jed.pins[g_jed.gal20x->clock].sym;
    if (g_jed.v5000 && pin->array >= 0 && g_jed.vrows[pin->array].clock_pin)
        return g_jed.pins[g_jed.vrows[pin->array].clock_pin].sym;
    if (g_jed.decoder && pin->array >= 0 && pin->array < 512 && g_jed.gated_clock[pin->array])
        return g_jed.pins[g_jed.gated_clock[pin->array]].sym;
    const devdecode_plane_cell_t *bank = plane_cell(p);
    if (bank && bank->clock) return g_jed.pins[bank->clock].sym;
    for (int q = 1; q <= g_jed.npins; q++) {
        int rec = g_jed.pins[q].in_rec;
        if (rec >= 0 && (dev_pin(rec)[PIN_KIND] == 5 || dev_pin(rec)[PIN_KIND] == 12))
            return g_jed.pins[q].sym;
    }
    return -1;
}

/* PLS sequencers store JK flip-flops lowered to D terms. */
int jedec_lowered_jk(void)
{
    return g_jed.pls != 0;
}
