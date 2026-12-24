/* SPDX-License-Identifier: BSD-2-Clause */
/* Lower synthesized gates to the compiler's ordinary Boolean equations.
 * Intermediate assignments expand without allocating physical macrocells;
 * only registers and package outputs claim device resources. */
#include "rtl_edif.h"
#include "rtl_devices.h"
#include "devdecode.h"
#include "devlib.h"
#include "edif.h"
#include "locate.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

enum { D_NONE, D_PORT, D_GATE, D_REG, D_TBUF };

typedef struct {
    const char *model, *inputs[5], *output;
} Gate;

typedef struct {
    int latch, clk_neg;
    const char *reset_pin, *set_pin, *enable_pin;
    int reset_neg, set_neg, enable_neg, reset_value, sync, sync_ce;
} Reg;

typedef struct {
    int driver, visit, pin, internal, readers, negated;
    EdFrame *frame;
    EdTop *input, *output, *bound;
    const Gate *gate;
    Reg reg;
    const char *symbol, *expression, *enable, *reset, *preset, *clock;
    EdWire *folded;
    /* The level of an always-enabled bidirectional pin that this gate
     * drives through a buffer or inverter: what its other readers read. */
    const char *alias;
    EdFrame *alias_frame;
    EdWire *alias_port;
} Wire;

typedef struct {
    EdRead reader;
    FILE *input, *library, *pins, *equations, *map;
    const rtl_device_t *device;
    Wire *wires;
    unsigned char occupied[256];
    int registers, explicit_enable;
} Lower;

static const Gate gates[] = {
    { "$_BUF_", { "A" }, "Y" }, { "$_NOT_", { "A" }, "Y" },
    { "$_AND_", { "A", "B" }, "Y" }, { "$_NAND_", { "A", "B" }, "Y" },
    { "$_OR_", { "A", "B" }, "Y" }, { "$_NOR_", { "A", "B" }, "Y" },
    { "$_XOR_", { "A", "B" }, "Y" }, { "$_XNOR_", { "A", "B" }, "Y" },
    { "$_ANDNOT_", { "A", "B" }, "Y" }, { "$_ORNOT_", { "A", "B" }, "Y" },
    { "$_MUX_", { "A", "B", "S" }, "Y" },
    { "$_NMUX_", { "A", "B", "S" }, "Y" },
    { "$_AOI3_", { "A", "B", "C" }, "Y" },
    { "$_OAI3_", { "A", "B", "C" }, "Y" },
    { "$_AOI4_", { "A", "B", "C", "D" }, "Y" },
    { "$_OAI4_", { "A", "B", "C", "D" }, "Y" },
    { "GND", { NULL }, NULL }, { "VCC", { NULL }, NULL },
    { "$_TBUF_", { "A", "E" }, "Y" },
};

static const Gate *gate_type(const char *name)
{
    for (size_t i = 0; i < sizeof(gates) / sizeof(gates[0]); i++)
        if (ed_ieq(name, gates[i].model)) return &gates[i];
    return NULL;
}

static int pn(int c)
{
    return c == 'P' || c == 'N';
}

/* Internal Yosys flip-flop names encode control polarity and priority. */
static int reg_type(const char *name, Reg *reg)
{
    static const struct { const char *name; int latch, format; } types[] = {
        { "$_DFF_", 0, 0 }, { "$_DFFE_", 0, 1 },
        { "$_DFFSR_", 0, 2 }, { "$_DFFSRE_", 0, 3 },
        { "$_DLATCH_", 1, 0 }, { "$_DLATCHSR_", 1, 2 },
        { "$_SDFF_", 0, 4 }, { "$_SDFFE_", 0, 5 },
        { "$_SDFFCE_", 0, 6 },
    };
    memset(reg, 0, sizeof(*reg));
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        size_t length = strlen(types[i].name);
        if (strncmp(name, types[i].name, length)) continue;
        const char *s = name + length;
        size_t n = strlen(s);
        if (!n || s[n - 1] != '_') return 0;
        n--;
        int format = types[i].format, enable = 0, reset = 0, separate = 0;
        if (format == 0 && n == 3) reset = 1;
        else if (format == 1) { enable = 1; reset = n == 4; }
        else if (format == 2 || format == 3) {
            separate = 1;
            enable = format == 3;
        } else if (format >= 4) { reset = 1; enable = format != 4; }
        if (n != (size_t)(1 + 2 * (reset || separate) + enable) ||
            !pn(s[0]) || (reset && (!pn(s[1]) ||
            (s[2] != '0' && s[2] != '1'))) ||
            (separate && (!pn(s[1]) || !pn(s[2]))) ||
            (enable && !pn(s[n - 1]))) return 0;
        reg->latch = types[i].latch;
        reg->clk_neg = s[0] == 'N';
        if (reset) {
            reg->reset_pin = "R";
            reg->reset_neg = s[1] == 'N';
            reg->reset_value = s[2] == '1';
            reg->sync = format >= 4;
            reg->sync_ce = format == 6;
        }
        if (separate) {
            reg->set_pin = "S";
            reg->reset_pin = "R";
            reg->set_neg = s[1] == 'N';
            reg->reset_neg = s[2] == 'N';
        }
        if (enable) {
            reg->enable_pin = "E";
            reg->enable_neg = s[n - 1] == 'N';
        }
        return 1;
    }
    return 0;
}

static Wire *info(Lower *l, EdWire *wire)
{
    return &l->wires[ed_root(wire)->number];
}

static char *format(Lower *l, const char *fmt, ...)
{
    va_list args, copy;
    va_start(args, fmt);
    va_copy(copy, args);
    int length = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (length < 0) ed_error(&l->reader, NULL, "cannot format equation");
    char *s = ed_alloc(&l->reader, (size_t)length + 1);
    vsnprintf(s, (size_t)length + 1, fmt, args);
    va_end(args);
    return s;
}

static const rtl_pin_t *resource(Lower *l, int pin)
{
    for (unsigned i = 0; i < l->device->pin_count; i++)
        if (l->device->pin[i].pin == pin) return &l->device->pin[i];
    return NULL;
}

static EdWire *cell_pin(Lower *l, EdFrame *f, const char *name, int direction)
{
    for (EdPort *p = f->view->ports; p; p = p->next) {
        if (!ed_ieq(p->name, name)) continue;
        if (p->width != 1 || p->direction != direction)
            ed_error(&l->reader, p->node,
                     "cell '%s' pin '%s' has the wrong width or direction",
                     f->name, name);
        f->used[p->offset] = 1;
        EdWire *wire = ed_root(f->wires[p->offset]);
        if (!wire->connected && direction == ED_OUTPUT) return NULL;
        if (!wire->connected)
            ed_error(&l->reader, f->node, "unconnected pin '%s' on '%s'",
                     name, f->name);
        return wire;
    }
    ed_error(&l->reader, f->node, "cell '%s' has no pin '%s'", f->name, name);
    return NULL;
}

static const char *constant_pin(EdFrame *f)
{
    for (EdPort *p = f->view->ports; p; p = p->next)
        if (p->direction == ED_OUTPUT) return p->name;
    return "Y";
}

static void reject_initial(Lower *l, EdNode *node)
{
    for (; node; node = node->next) {
        if (ed_is(node, "property")) {
            const char *name = ed_name(&l->reader, ed_arg(node, 1), 1);
            if (ed_ieq(name, "INIT") || ed_ieq(name, "INITVAL"))
                ed_error(&l->reader, node,
                         "initial-state property '%s' is not supported by native RTL mapping",
                         name);
        }
        if (node->child) reject_initial(l, node->child);
    }
}

static void symbol(char *out, const char *name, char kind, int index)
{
    char clean[19];
    size_t n = 0;
    for (; *name && n < sizeof(clean) - 1; name++) {
        unsigned char c = (unsigned char)*name;
        clean[n++] = (char)((c < 128 && isalnum(c)) ? c : '_');
    }
    clean[n] = 0;
    snprintf(out, 32, "rtl_%s_%c%d", clean, kind, index);
}

static void library(Lower *l, const char *path, const char *device)
{
    uint8_t header[DL_HEADER_SIZE], entry[DL_ENTRY_SIZE];
    l->library = fopen(path, "rb");
    if (!l->library || dl_read_header(l->library, header) != DL_OK ||
        !dl_find_device(l->library, device, DL_IGNORE_CASE, entry))
        ed_error(&l->reader, NULL, "cannot find device '%s' in library '%s'",
                 device, path);
    uint32_t size = dl_image_size(entry);
    if (size < DL_SECTIONS * DL_SECTION_HEADER_SIZE || size >= DL_MAX_IMAGE_SIZE)
        ed_error(&l->reader, NULL, "invalid device library image");
    uint8_t *image = ed_alloc(&l->reader, size);
    if (!dl_seek_image(l->library, entry) ||
        dl_read_device_image(l->library, entry, image, size) != size)
        ed_error(&l->reader, NULL, "cannot read device library image");
    const uint8_t *section[DL_SECTIONS];
    unsigned count[DL_SECTIONS];
    /* The first two directory rows describe the enclosing library. */
    for (unsigned i = 3; i < DL_SECTIONS; i++) {
        const uint8_t *s = image + i * DL_SECTION_HEADER_SIZE;
        uint32_t offset = rd32(s + 8);
        count[i] = rd16(s + 4);
        unsigned stride = rd16(s + 6);
        if (offset > size || (count[i] &&
            (!stride || (uint64_t)count[i] * stride > size - offset)))
            ed_error(&l->reader, NULL, "invalid device library section");
        section[i] = image + offset;
    }
    if (count[3] != 1 || rd16(image + 3 * 20 + 6) < 67 ||
        rd16(image + 6 * 20 + 6) != 16 ||
        rd16(image + 7 * 20 + 6) != 39 ||
        (count[10] && rd16(image + 10 * 20 + 6) != 13))
        ed_error(&l->reader, NULL, "unsupported device library layout");
    uint64_t binding = devdecode_binding_profile(section[3], section[6], count[6],
        section[7], count[7], section[10], count[10], DEVDECODE_BINDING_COMMON);
    uint64_t fitter_binding = binding;
    if (rd16(image + 3 * 20 + 6) >= 152 &&
        (!count[4] || rd16(image + 4 * 20 + 6) == 21) &&
        (!count[5] || rd16(image + 5 * 20 + 6) == 40)) {
        for (unsigned i = 12; i < 152; i++) {
            if (i == 14) i = 67;
            fitter_binding = (fitter_binding ^ section[3][i]) * UINT64_C(1099511628211);
        }
        for (unsigned s = 4; s <= 5; s++) {
            for (unsigned b = 0; b < 4; b++)
                fitter_binding = (fitter_binding ^ ((count[s] >> (8 * b)) & 255)) *
                                 UINT64_C(1099511628211);
            unsigned length = count[s] * (s == 4 ? 21 : 40);
            for (unsigned i = 0; i < length; i++)
                fitter_binding = (fitter_binding ^ section[s][i]) * UINT64_C(1099511628211);
        }
    } else fitter_binding = 0;
    int known = 0;
    for (size_t i = 0; i < fusecraft_rtl_device_count; i++) {
        const rtl_device_t *d = &fusecraft_rtl_devices[i];
        if (!ed_ieq(d->name, device)) continue;
        known = 1;
        if (d->binding == (d->flags & RTL_FITTER ? fitter_binding : binding)) {
            l->device = d;
            break;
        }
    }
    if (!l->device)
        ed_error(&l->reader, NULL, known ?
                 "device library does not match the generated RTL model for '%s'" :
                 "device '%s' has no supported native RTL model", device);
    fclose(l->library);
    l->library = NULL;
}

static void constraints(Lower *l, const char *path)
{
    if (!path || !*path)
        ed_error(&l->reader, NULL, "native RTL input requires a pin constraint file");
    l->pins = fopen(path, "r");
    if (!l->pins) ed_error(&l->reader, NULL, "cannot open pin constraints '%s'", path);
    char line[4096];
    unsigned number = 0;
    while (fgets(line, sizeof(line), l->pins)) {
        number++;
        if (!strchr(line, '\n') && !feof(l->pins))
            ed_error(&l->reader, NULL, "pin constraint line %u is too long", number);
        char *comment = strchr(line, '#');
        if (comment) *comment = 0;
        char *start = line;
        while (isspace((unsigned char)*start)) start++;
        if (!*start) continue;
        char *colon = strrchr(start, ':');
        if (!colon) ed_error(&l->reader, NULL,
                             "pin constraint line %u needs signal : pin", number);
        *colon++ = 0;
        char *end = start + strlen(start);
        while (end > start && isspace((unsigned char)end[-1])) *--end = 0;
        errno = 0;
        char *tail;
        long pin = strtol(colon, &tail, 10);
        while (isspace((unsigned char)*tail)) tail++;
        if (errno || colon == tail || *tail || pin < 1 || pin > l->device->pins)
            ed_error(&l->reader, NULL, "invalid pin on constraint line %u", number);
        EdTop *port;
        for (port = l->reader.ports; port; port = port->next)
            if (!strcmp(port->name, start)) break;
        if (!port) ed_error(&l->reader, NULL, "unknown constrained signal '%s'", start);
        if (port->pin || l->occupied[pin])
            ed_error(&l->reader, port->node,
                     "duplicate pin or signal assignment for '%s'", start);
        const rtl_pin_t *p = resource(l, (int)pin);
        if (!p || (port->direction != ED_INPUT && !(p->flags & RTL_PIN_OUTPUT)) ||
            (port->direction == ED_INPUT && !(p->flags & RTL_PIN_INPUT) &&
             pin != l->device->clock_pin && pin != l->device->enable_pin))
            ed_error(&l->reader, port->node, "pin %ld cannot carry signal '%s'", pin, start);
        port->pin = (int)pin;
        l->occupied[pin] = 1;
    }
    if (ferror(l->pins)) ed_error(&l->reader, NULL, "cannot read pin constraints");
    fclose(l->pins);
    l->pins = NULL;
    int index = 0;
    for (EdTop *p = l->reader.ports; p; p = p->next) {
        if (!p->pin) ed_error(&l->reader, p->node,
                             "top-level signal '%s' needs a pin constraint", p->name);
        symbol(p->mapped, p->name, 'p', ++index);
    }
}

static void drivers(Lower *l)
{
    EdRead *r = &l->reader;
    l->wires = ed_alloc(r, ((size_t)r->nwires + 1) * sizeof(*l->wires));
    for (EdTop *p = r->ports; p; p = p->next) {
        Wire *w = info(l, p->wire);
        if (p->direction != ED_OUTPUT) {
            if (w->input) ed_error(r, p->node, "joined input ports have multiple drivers");
            w->input = p;
            w->symbol = p->mapped;
            w->driver = D_PORT;
        }
        if (p->direction != ED_INPUT && !w->output) w->output = p;
    }
    for (EdView *v = r->views; v; v = v->next) reject_initial(l, v->node);
    for (EdFrame *f = r->leaves; f; f = f->leaf_next) {
        const Gate *g = gate_type(f->view->model);
        Reg reg;
        int is_reg = !g && reg_type(f->view->model, &reg);
        if (!g && !is_reg) ed_error(r, f->node, "unsupported RTL cell '%s'", f->view->model);
        const char *output = is_reg ? "Q" : g->output ? g->output : constant_pin(f);
        EdWire *output_wire = cell_pin(l, f, output, ED_OUTPUT);
        /* Yosys emits both constant sources, including an unused one. */
        if (!output_wire && g && !g->inputs[0]) continue;
        if (!output_wire)
            ed_error(r, f->node, "unconnected output on cell '%s'", f->name);
        Wire *w = info(l, output_wire);
        if (w->driver && !(w->driver == D_PORT && w->input->direction == ED_INOUT))
            ed_error(r, f->node, "multiple drivers at '%s'", f->name);
        /* A gate other than a tristate buffer drives an always-enabled
         * bidirectional pin, whose readers read the pad (combinational
         * feedback through the pin). */
        if (w->input && (w->input->direction != ED_INOUT || !g))
            ed_error(r, f->node, "bidirectional signal requires a tristate driver");
        w->driver = is_reg ? D_REG : !strcmp(g->model, "$_TBUF_") ? D_TBUF : D_GATE;
        w->frame = f;
        w->gate = g;
        if (is_reg) {
            w->reg = reg;
            l->registers++;
            if (reg.latch || reg.set_pin)
                ed_error(r, f->node, "cell '%s' needs unsupported latch or asynchronous set controls",
                         f->name);
            const char *pins[] = { "D", "C", reg.reset_pin, reg.enable_pin };
            for (unsigned i = 0; i < 4; i++)
                if (pins[i]) info(l, cell_pin(l, f, pins[i], ED_INPUT))->readers++;
        } else {
            for (unsigned i = 0; i < 5 && g->inputs[i]; i++)
                info(l, cell_pin(l, f, g->inputs[i], ED_INPUT))->readers++;
        }
        for (EdPort *p = f->view->ports; p; p = p->next)
            for (int bit = 0; bit < p->width; bit++)
                if (!f->used[p->offset + bit])
                    ed_error(r, p->node, "unsupported extra pin '%s' on '%s'", p->name, f->name);
    }
    for (int i = 1; i <= r->nwires; i++) {
        Wire *w = &l->wires[i];
        if (!w->symbol) {
            char name[32];
            symbol(name, w->frame ? w->frame->name : "net", 'n', i);
            w->symbol = ed_string(r, name);
        }
    }
}

/* Trace only wires/inverters. Other clock or global-OE functions require
 * resources absent from the fixed-control architectures. */
static Wire *source(Lower *l, EdWire *wire, int *negative)
{
    for (int depth = 0; depth <= l->reader.nwires; depth++) {
        Wire *w = info(l, wire);
        if (w->driver != D_GATE ||
            (strcmp(w->gate->model, "$_BUF_") && strcmp(w->gate->model, "$_NOT_")))
            return w;
        if (!strcmp(w->gate->model, "$_NOT_")) *negative ^= 1;
        wire = cell_pin(l, w->frame, "A", ED_INPUT);
    }
    ed_error(&l->reader, NULL, "combinational cycle in control input");
    return NULL;
}

/* The register whose complement w is (an inverter reading its Q), or
 * NULL. */
static Wire *complement_of(Lower *l, Wire *w)
{
    if (w->driver != D_GATE || strcmp(w->gate->model, "$_NOT_")) return NULL;
    Wire *q = info(l, cell_pin(l, w->frame, "A", ED_INPUT));
    return q->driver == D_REG ? q : NULL;
}

/* Whether the tristate buffer w may hold the register it complements:
 * on a device whose registered outputs share the active-low enable pin,
 * only a buffer enabled by that pin does; another output that copies
 * the complement is a combinational output with its own enable. */
static int register_enable(Lower *l, Wire *w)
{
    if (!(l->device->flags & RTL_SHARED_ENABLE)) return 1;
    int negative = 0;
    Wire *en = source(l, cell_pin(l, w->frame, "E", ED_INPUT), &negative);
    return en && en->input && en->driver == D_PORT && negative && en->input->pin == l->device->enable_pin;
}

/* An output that is the complement of a register: the register takes
 * the output's macrocell with an active-low pin (PIN n = !q), as a CUPL
 * design writes it, instead of a buried macrocell of its own. Its reset
 * and power-up levels are those of the register, so the pin shows their
 * complement as the inverter did. */
static void bind_complements(Lower *l)
{
    if (l->device->flags & RTL_FITTER) return;
    /* Outputs with an enable first: where an always-enabled output also
     * reads the complement, the register belongs to the enabled one. */
    for (int pass = 0; pass < 2; pass++)
    for (EdTop *p = l->reader.ports; p; p = p->next) {
        if (p->direction == ED_INPUT) continue;
        Wire *w = info(l, p->wire), *q = NULL;
        if ((w->driver == D_TBUF) != !pass) continue;
        if (w->driver == D_TBUF) {
            if ((w->input && w->readers) || !register_enable(l, w)) continue;
            EdWire *a = cell_pin(l, w->frame, "A", ED_INPUT);
            q = complement_of(l, info(l, a));
            if (!q || q->output || q->bound) continue;
            q->folded = p->wire;
            w->folded = a;
        } else {
            q = complement_of(l, w);
            if (!q || q->output || q->bound || w->input) continue;
        }
        q->bound = p;
        q->negated = 1;
    }
}

/* The register bound to port p with an active-low pin, or NULL. */
static Wire *negated_register(Lower *l, EdTop *p)
{
    for (int i = 1; i <= l->reader.nwires; i++)
        if (l->wires[i].driver == D_REG && l->wires[i].negated && l->wires[i].bound == p) return &l->wires[i];
    return NULL;
}

static void bind_registers(Lower *l)
{
    EdRead *r = &l->reader;
    int internal_count = 0;
    bind_complements(l);
    for (int i = 1; i <= r->nwires; i++) {
        Wire *w = &l->wires[i];
        if (w->driver != D_TBUF) continue;
        if (!w->output) ed_error(r, w->frame->node, "internal tristate nets are unsupported");
        for (EdTop *p = r->ports; p; p = p->next)
            if (p != w->output && p->direction != ED_INPUT &&
                info(l, p->wire) == w)
                ed_error(r, p->node, "a tristate net requires one physical output");
        EdWire *a = cell_pin(l, w->frame, "A", ED_INPUT);
        Wire *data = info(l, a);
        if (data->driver == D_REG && !data->output && !data->bound) {
            if (w->input && w->readers)
                ed_error(r, w->frame->node,
                         "registered bidirectional pad feedback is unsupported on this device");
            data->bound = w->output;
            data->folded = w->output->wire;
            w->folded = a;
        }
    }
    for (int i = 1; i <= r->nwires; i++) {
        Wire *w = &l->wires[i];
        if (w->driver != D_REG) continue;
        if (w->output) w->bound = w->output;
        if (w->bound) {
            w->pin = w->bound->pin;
            w->symbol = w->bound->mapped;
            if (!(resource(l, w->pin)->flags & RTL_PIN_REGISTER))
                ed_error(r, w->frame->node, "pin %d has no available register", w->pin);
        } else if (l->device->flags & RTL_FITTER) {
            if (++internal_count > l->device->nodes)
                ed_error(r, w->frame->node, "device has no remaining buried registers");
            w->internal = 1;
        } else {
            const rtl_pin_t *best = NULL;
            for (unsigned j = 0; j < l->device->pin_count; j++) {
                const rtl_pin_t *p = &l->device->pin[j];
                if ((p->flags & RTL_PIN_REGISTER) && !l->occupied[p->pin] &&
                    (!best || p->products > best->products ||
                    (p->products == best->products && p->pin < best->pin))) best = p;
            }
            if (!best) ed_error(r, w->frame->node,
                                "no free register macrocell for '%s'", w->frame->name);
            w->pin = best->pin;
            w->internal = 1;
            l->occupied[w->pin] = 1;
        }
        if (l->device->flags & RTL_FITTER) continue;
        int negative = w->reg.clk_neg;
        Wire *clock = source(l, cell_pin(l, w->frame, "C", ED_INPUT), &negative);
        if (!clock->input || clock->driver != D_PORT || negative ||
            clock->input->pin != l->device->clock_pin)
            ed_error(r, w->frame->node,
                     "register '%s' requires the rising-edge clock on pin %u",
                     w->frame->name, l->device->clock_pin);
        if (w->reg.reset_pin && !w->reg.sync &&
            (!(l->device->flags & RTL_SHARED_RESET) || w->reg.reset_value))
            ed_error(r, w->frame->node,
                     "register '%s' has an unsupported asynchronous reset", w->frame->name);
    }
}

static void visit(Lower *l, EdWire *wire, unsigned depth)
{
    Wire *w = info(l, wire);
    if (depth > 256) ed_error(&l->reader, NULL, "combinational logic is nested too deeply");
    if (w->driver == D_PORT || (w->input && w->input->direction == ED_INOUT)) {
        const rtl_pin_t *p = resource(l, w->input->pin);
        unsigned flag = l->registers ? RTL_PIN_REGISTERED_INPUT : RTL_PIN_INPUT;
        if (!(p->flags & flag)) ed_error(&l->reader, w->input->node,
            "pin %d cannot be a logic input in the selected device mode", w->input->pin);
        return;
    }
    if (w->driver == D_REG) return;
    if (w->visit == 2) return;
    if (w->visit) ed_error(&l->reader, NULL, "combinational cycle at '%s'", w->symbol);
    if (w->driver == D_NONE)
        ed_error(&l->reader, NULL, "undriven or unresolved net %d", ed_root(wire)->number);
    if (w->driver == D_TBUF)
        ed_error(&l->reader, w->frame->node, "tristate output cannot feed internal logic");
    w->visit = 1;
    for (unsigned i = 0; i < 5 && w->gate->inputs[i]; i++)
        visit(l, cell_pin(l, w->frame, w->gate->inputs[i], ED_INPUT), depth + 1);
    w->visit = 2;
}

static const char *input(Lower *l, EdFrame *f, const char *pin)
{
    EdWire *wire = cell_pin(l, f, pin, ED_INPUT);
    Wire *w = info(l, wire);
    if (w->alias && f != w->alias_frame) {
        visit(l, w->alias_port, 0);
        return w->alias;
    }
    visit(l, wire, 0);
    return w->symbol;
}

/* An always-enabled bidirectional pin driven by a copy or the complement
 * of a gate: the other readers of the gate read the pad instead, as a
 * GAL reads a combinational output through its pin. Synthesis cancels
 * the inversion of such a pin that the source reads (!p of p = !x reads
 * x), which would expand the logic of x where the pin, a single product
 * term, fits. */
static void feedback_aliases(Lower *l)
{
    if (l->device->flags & RTL_FITTER) return;
    for (EdTop *p = l->reader.ports; p; p = p->next) {
        if (p->direction != ED_INOUT) continue;
        Wire *w = info(l, p->wire);
        if (w->input != p || w->driver != D_GATE) continue;
        int negative = !strcmp(w->gate->model, "$_NOT_");
        if (!negative && strcmp(w->gate->model, "$_BUF_")) continue;
        EdWire *a = cell_pin(l, w->frame, "A", ED_INPUT);
        Wire *x = info(l, a);
        if (x->driver != D_GATE || x->alias || x->input) continue;
        x->alias = negative ? format(l, "!(%s)", p->mapped) : p->mapped;
        x->alias_frame = w->frame;
        x->alias_port = p->wire;
    }
}

static const char *inverted(Lower *l, const char *s, int negative)
{
    return negative ? format(l, "!(%s)", s) : s;
}

static const char *mux(Lower *l, const char *s, const char *a, const char *b)
{
    return format(l, "(!(%s) & (%s)) # ((%s) & (%s))", s, a, s, b);
}

static const char *gate_expression(Lower *l, Wire *w)
{
    const char *m = w->gate->model;
    EdFrame *f = w->frame;
    if (ed_ieq(m, "GND")) return "'b'0";
    if (ed_ieq(m, "VCC")) return "'b'1";
    const char *a = input(l, f, "A");
    if (!strcmp(m, "$_BUF_")) return a;
    if (!strcmp(m, "$_NOT_")) return inverted(l, a, 1);
    const char *b = input(l, f, "B");
    if (!strcmp(m, "$_MUX_") || !strcmp(m, "$_NMUX_"))
        return inverted(l, mux(l, input(l, f, "S"), a, b), m[2] == 'N');
    if (!strcmp(m, "$_ANDNOT_") || !strcmp(m, "$_ORNOT_"))
        return format(l, "(%s) %s !(%s)", a, m[2] == 'A' ? "&" : "#", b);
    const char *op = NULL;
    if (strstr(m, "AND_")) op = "&";
    else if (strstr(m, "XOR_") || strstr(m, "XNOR_")) op = "$";
    else if (strstr(m, "OR_")) op = "#";
    if (op) return inverted(l, format(l, "(%s) %s (%s)", a, op, b),
                            m[2] == 'N' || !strcmp(m, "$_XNOR_"));
    const char *c = input(l, f, "C");
    int and_first = m[2] == 'A';
    const char *right = c;
    if (m[5] == '4') right = format(l, "(%s) %s (%s)", c,
                                     and_first ? "&" : "#", input(l, f, "D"));
    return format(l, "!(((%s) %s (%s)) %s (%s))", a,
                  and_first ? "&" : "#", b, and_first ? "#" : "&", right);
}

static void controls(Lower *l)
{
    Wire *shared_reset = NULL;
    int shared_negative = 0, reset_count = 0;
    for (int i = 1; i <= l->reader.nwires; i++) {
        Wire *w = &l->wires[i];
        if (w->driver != D_REG) continue;
        const char *d = input(l, w->frame, "D"), *e = NULL, *r = NULL;
        if (l->device->flags & RTL_FITTER)
            w->clock = inverted(l, input(l, w->frame, "C"), w->reg.clk_neg);
        if (w->reg.enable_pin)
            e = inverted(l, input(l, w->frame, w->reg.enable_pin), w->reg.enable_neg);
        if (w->reg.reset_pin) {
            r = inverted(l, input(l, w->frame, w->reg.reset_pin), w->reg.reset_neg);
            if (!w->reg.sync) {
                int negative = w->reg.reset_neg;
                Wire *reset = source(l, cell_pin(l, w->frame, "R", ED_INPUT), &negative);
                if ((l->device->flags & RTL_SHARED_RESET) && shared_reset &&
                    (shared_reset != reset || shared_negative != negative))
                    ed_error(&l->reader, w->frame->node,
                             "all registers must share the same asynchronous reset");
                shared_reset = reset;
                shared_negative = negative;
                reset_count++;
                if (w->reg.reset_value) w->preset = r;
                else w->reset = r;
            }
        }
        if (w->reg.sync_ce && r)
            d = mux(l, r, d, w->reg.reset_value ? "'b'1" : "'b'0");
        if (e) d = mux(l, e, w->symbol, d);
        if (w->reg.sync && !w->reg.sync_ce)
            d = mux(l, r, d, w->reg.reset_value ? "'b'1" : "'b'0");
        w->expression = d;
        if (w->folded) {
            Wire *pad = info(l, w->folded);
            EdWire *ew = cell_pin(l, pad->frame, "E", ED_INPUT);
            if (l->device->flags & RTL_SHARED_ENABLE) {
                int negative = 0;
                Wire *en = source(l, ew, &negative);
                if (!en->input || en->driver != D_PORT || !negative ||
                    en->input->pin != l->device->enable_pin)
                    ed_error(&l->reader, pad->frame->node,
                             "registered output enable must be active-low pin %u",
                             l->device->enable_pin);
                l->explicit_enable++;
            } else w->enable = input(l, pad->frame, "E");
        } else if (w->internal &&
                   !(l->device->flags & (RTL_SHARED_ENABLE | RTL_FITTER)))
            w->enable = "'b'0";
    }
    if ((l->device->flags & RTL_SHARED_RESET) && reset_count && reset_count != l->registers)
        ed_error(&l->reader, NULL,
                 "the shared asynchronous reset would also reset registers without a reset");
    if (l->registers && (l->device->flags & RTL_SHARED_ENABLE)) {
        for (int i = 1; i <= l->reader.nwires; i++) {
            Wire *w = &l->wires[i];
            if (w->driver != D_REG) continue;
            if (l->explicit_enable && !w->internal && !w->folded)
                ed_error(&l->reader, w->frame->node,
                         "all registered outputs share pin %u as their output enable",
                         l->device->enable_pin);
            if (w->internal) fprintf(l->reader.msg,
                "RTL: internal register '%s' reserves driven output pin %d\n",
                w->frame->name, w->pin);
        }
        if (!l->explicit_enable) {
            if (l->occupied[l->device->enable_pin]) ed_error(&l->reader, NULL,
                "always-enabled registered outputs require pin %u tied low",
                l->device->enable_pin);
            fprintf(l->reader.msg, "RTL: tie pin %u low to enable registered outputs\n",
                    l->device->enable_pin);
        }
    }
}

static void equations(Lower *l, const char *design)
{
    FILE *out = l->equations;
    fprintf(out, "Name %s;\nPartNo;\nRevision;\nDate;\nDesigner;\n"
                 "Company;\nAssembly;\nLocation;\nDevice %s;\n\n",
            design, l->device->name);
    for (EdTop *p = l->reader.ports; p; p = p->next)
        fprintf(out, "PIN %d = %s%s;\n", p->pin, negated_register(l, p) ? "!" : "", p->mapped);
    for (int i = 1; i <= l->reader.nwires; i++) {
        Wire *w = &l->wires[i];
        if (w->driver == D_REG && w->internal) {
            if (l->device->flags & RTL_FITTER) fprintf(out, "PINNODE = %s;\n", w->symbol);
            else fprintf(out, "PIN %d = %s;\n", w->pin, w->symbol);
        }
    }
    fputc('\n', out);
    for (int i = 1; i <= l->reader.nwires; i++) {
        Wire *w = &l->wires[i];
        if (w->driver == D_GATE && w->visit)
            fprintf(out, "%s = %s;\n", w->symbol, w->expression);
        if (w->driver == D_REG) {
            fprintf(out, "%s.d = %s;\n", w->symbol, w->expression);
            if (w->clock) fprintf(out, "%s.ck = %s;\n", w->symbol, w->clock);
            if (w->reset) fprintf(out, "%s.ar = %s;\n", w->symbol, w->reset);
            else if (l->device->flags & RTL_SHARED_RESET)
                fprintf(out, "%s.ar = 'b'0;\n", w->symbol);
            if (w->preset) fprintf(out, "%s.ap = %s;\n", w->symbol, w->preset);
            if (l->device->flags & RTL_SYNC_PRESET)
                fprintf(out, "%s.sp = 'b'0;\n", w->symbol);
            if (w->enable) fprintf(out, "%s.oe = %s;\n", w->symbol, w->enable);
        }
    }
    for (EdTop *p = l->reader.ports; p; p = p->next) {
        if (p->direction == ED_INPUT) continue;
        Wire *w = info(l, p->wire);
        if (w->driver == D_REG && w->bound == p) continue;
        if (negated_register(l, p)) continue;
        if (w->driver == D_TBUF) {
            Wire *data = info(l, cell_pin(l, w->frame, "A", ED_INPUT));
            if (w->folded && data->bound == p) continue;
            fprintf(out, "%s = %s;\n%s.oe = %s;\n", p->mapped,
                    data->symbol, p->mapped, w->enable);
        } else if (w->input != p)
            fprintf(out, "%s = %s;\n", p->mapped, w->symbol);
    }
}

static void json_string(FILE *out, const char *s)
{
    fputc('"', out);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { fputc('\\', out); fputc(c, out); }
        else if (c < 32) fprintf(out, "\\u%04x", c);
        else fputc(c, out);
    }
    fputc('"', out);
}

static void map_signal(FILE *out, const char *name, const char *symbol_name,
                       int pin, const char *direction, int internal, int comma)
{
    fprintf(out, "%s\n    {\"name\":", comma ? "," : "");
    json_string(out, name);
    fputs(",\"symbol\":", out);
    json_string(out, symbol_name);
    fprintf(out, ",\"pin\":%d,\"direction\":\"%s\",\"internal\":%s}",
            pin, direction, internal ? "true" : "false");
}

static void signal_map(Lower *l)
{
    FILE *out = l->map;
    fputs("{\"device\":", out);
    json_string(out, l->device->name);
    fputs(",\"signals\":[", out);
    int comma = 0;
    for (EdTop *p = l->reader.ports; p; p = p->next) {
        map_signal(out, p->name, p->mapped, p->pin,
                   p->direction == ED_INPUT ? "input" :
                   p->direction == ED_OUTPUT ? "output" : "inout", 0, comma);
        comma = 1;
    }
    for (int i = 1; i <= l->reader.nwires; i++) {
        Wire *w = &l->wires[i];
        if (w->driver == D_REG && w->internal) {
            map_signal(out, w->frame->name, w->symbol, w->pin,
                       l->device->flags & RTL_SHARED_ENABLE ? "output" : "internal",
                       1, comma);
            comma = 1;
        }
    }
    fputs("\n  ]}\n", out);
}

int rtl_edif_to_cupl(const char *edif_path, const char *pins_path,
                     const char *library_path, const char *device,
                     const char *design_name, const char *equations_path,
                     const char *map_path, FILE *diagnostics)
{
    Lower *l = calloc(1, sizeof(*l));
    if (!l) return 1;
    l->input = fopen(edif_path, "rb");
    if (!diagnostics) diagnostics = stderr;
    if (!l->input) {
        fprintf(diagnostics, "cannot open EDIF input '%s'\n", edif_path);
        free(l);
        return 1;
    }
    ed_init(&l->reader, l->input, edif_path, diagnostics);
    int failed = setjmp(l->reader.failed);
    if (!failed) {
        if (!design_name || !*design_name)
            ed_error(&l->reader, NULL, "invalid generated design name");
        char safe_design[32];
        symbol(safe_design, design_name, 'd', 0);
        if (!library_path || !device || !*device)
            ed_error(&l->reader, NULL, "native RTL input requires a device and library");
        ed_load(&l->reader);
        library(l, library_path, device);
        constraints(l, pins_path);
        drivers(l);
        feedback_aliases(l);
        bind_registers(l);
        controls(l);
        for (EdTop *p = l->reader.ports; p; p = p->next) {
            if (p->direction == ED_INPUT) continue;
            Wire *w = info(l, p->wire);
            if (w->driver == D_TBUF) {
                if (!(resource(l, p->pin)->flags & RTL_PIN_TRISTATE))
                    ed_error(&l->reader, p->node, "pin %d has no output enable", p->pin);
                visit(l, cell_pin(l, w->frame, "A", ED_INPUT), 0);
                if (!w->folded) w->enable = input(l, w->frame, "E");
            } else if (w->input == p && w->driver == D_GATE) {
                /* The logic of an always-enabled bidirectional pin: its
                 * equation is the pin's, and its readers read the pad. */
                for (unsigned i = 0; i < 5 && w->gate->inputs[i]; i++)
                    visit(l, cell_pin(l, w->frame, w->gate->inputs[i], ED_INPUT), 1);
                w->visit = 2;
            } else visit(l, p->wire, 0);
        }
        /* Evaluate only reachable combinational logic. Control-only clock
         * inverters have already been checked against the fixed clock. */
        for (int i = 1; i <= l->reader.nwires; i++) {
            Wire *w = &l->wires[i];
            if (w->driver == D_GATE && w->visit) w->expression = gate_expression(l, w);
        }
        l->equations = fopen(equations_path, "w");
        if (!l->equations) ed_error(&l->reader, NULL, "cannot write generated equations");
        l->map = fopen(map_path, "w");
        if (!l->map) ed_error(&l->reader, NULL, "cannot write generated signal map");
        equations(l, safe_design);
        signal_map(l);
        if (ferror(l->equations) || ferror(l->map))
            ed_error(&l->reader, NULL, "error writing generated RTL files");
    }
    int wrote_equations = l->equations != NULL, wrote_map = l->map != NULL;
    if (l->equations && fclose(l->equations)) failed = 1;
    if (l->map && fclose(l->map)) failed = 1;
    if (l->input) fclose(l->input);
    if (l->library) fclose(l->library);
    if (l->pins) fclose(l->pins);
    FILE *msg = l->reader.msg ? l->reader.msg : stderr;
    ed_release(&l->reader);
    free(l);
    if (failed) {
        if (wrote_equations) fusecraft_discard_temp(equations_path, msg);
        if (wrote_map) fusecraft_discard_temp(map_path, msg);
    }
    return failed ? 1 : 0;
}
