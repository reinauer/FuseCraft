/* SPDX-License-Identifier: BSD-2-Clause */

/* Use private device descriptors to exercise decoder metadata failures. */
#define fatal_error field_error
#include "../src/sim/jed4k.c"
#undef fatal_error

static jmp_buf expected_error;
static int catching;
static xdevice_t fixture;
static Lc4kDie die;
static Lc4kInput inputs[LC4K_MAX_INPUTS];
static xnode_t nodes[4096];
static int vectors[(256 * (4 * sizeof(int) + 9) + sizeof(int) - 1) / sizeof(int)];
static uint8_t *fuses;

void field_error(int code, const char *detail)
{
    if (catching && code == ERR_JEDEC_DEVICE &&
        strstr(detail, "configuration field is missing or out of range"))
        longjmp(expected_error, 1);
    fprintf(stderr, "unexpected decoder error %d: %s\n", code, detail);
    exit(1);
}

static void prepare(const char *name)
{
    const Lc4kPackage *package = NULL;
    const Lc4kDevice *device = lc4k_device_by_name(name, 0, &package);
    if (!device || !package || package->n_pins >= 256) exit(1);
    die = *device->die;
    memcpy(inputs, die.inputs, die.n_inputs * sizeof(*inputs));
    die.inputs = inputs;
    free(fuses);
    fuses = malloc((size_t)lc4k_n_fuses(&die));
    if (!fuses) exit(1);
    memset(fuses, 1, (size_t)lc4k_n_fuses(&die));
    memset(&fixture, 0, sizeof(fixture));
    memset(nodes, 0, sizeof(nodes));
    memset(vectors, 0, sizeof(vectors));
    chip = &fixture;
    chip->die = &die;
    chip->device = device;
    chip->package = package;
    chip->fuses = fuses;
    chip->slots = (size_t)package->n_pins + 1;
    chip->n_cells = die.n_glbs * LC4K_MCS;
    chip->nodes = nodes;
    bind_vectors(chip, vectors);
    node(X_CONST, LV_LOW, 0);
    node(X_CONST, LV_HIGH, 0);
    for (int cell = 0; cell < chip->n_cells; cell++) {
        new_reg(cell, 0);
        chip->mc[cell].sum = node(X_WIRE, 0, 0);
        chip->mc[cell].xor_out = node(X_WIRE, 0, 0);
        chip->mc[cell].out = node(X_WIRE, 0, 0);
    }
}

static void check_allocators(void)
{
    int sum[LC4K_MCS];
    allocators(0, sum);
}

static void check_macrocells(void) { macrocells(0); }

static void reject(const char *name, void (*decode)(void))
{
    catching = 1;
    if (!setjmp(expected_error)) {
        decode();
        fprintf(stderr, "%s: invalid field was accepted\n", name);
        exit(1);
    }
    catching = 0;
}

/* A third set bit turns a two-bit selector into an out-of-range value. */
static void extend(Lc4kField *field)
{
    field->n = 3;
    field->row[2] = field->row[1];
    field->col[2] = field->col[1];
}

int main(void)
{
    prepare("lc4032v-tq48");
    setup_pins();
    check_macrocells();
    io_cells();
    prepare("lc4064ze-tq100");
    setup_pins();
    check_macrocells();
    io_cells();

    prepare("lc4032v-tq48");
    die.mc[LC4K_MF_CLUSTER][0].n = 0;
    reject("missing cluster", check_allocators);
    prepare("lc4032v-tq48");
    extend(&die.mc[LC4K_MF_CLUSTER][0]);
    reject("wide cluster", check_allocators);
    prepare("lc4032v-tq48");
    die.mc[LC4K_MF_CLOCK][0].n = 0;
    reject("missing clock", check_macrocells);
    for (int field = LC4K_IF_ORP; field <= LC4K_IF_OE; field++) {
        prepare("lc4032v-tq48");
        die.io[field][0].n = 0;
        reject("missing I/O selector", io_cells);
    }
    prepare("lc4032v-tq48");
    extend(&die.io[LC4K_IF_ORP_MODE][0]);
    reject("wide output mode", io_cells);
    prepare("lc4032v-tq48");
    die.global[LC4K_XF_PULL].n = 0;
    reject("missing global pull", setup_pins);
    prepare("lc4032v-tq48");
    extend(&die.global[LC4K_XF_PULL]);
    reject("wide global pull", setup_pins);
    prepare("lc4032v-tq48");
    die.pull[3] = 4;
    reject("unknown termination", setup_pins);
    prepare("lc4064ze-tq100");
    die.io[LC4K_IF_PULL][0].n = 0;
    reject("missing I/O pull", setup_pins);
    prepare("lc4064ze-tq100");
    inputs[0].f[LC4K_INF_PULL].n = 0;
    reject("missing input pull", setup_pins);
    free(fuses);
    return 0;
}
