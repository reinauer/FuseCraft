/*
 * tt_tt2net.c - tt2_read, names with extensions: after the PLA has been
 * turned into functions, the signals called <node>.<ext> are grouped per
 * node and become netlist
 * instances (registers, latches, tri-states), XOR functions (.X1/.X2) or
 * plain signals; then the "+"/"-" and PINS/NODES declarations are applied.
 *
 * Extensions (case-insensitive, tt2_extension_code):
 *   .AP .PR      preset        .AR .RE      reset       .CE  clock enable
 *   .CLK .C .CP  clock         .D .REG  D input         .T   T input
 *   .J .K        JK inputs     .R .S    RS inputs       .L .G  latch input
 *   .LE .LH      latch enable  .OE  output enable       .PIN pad
 *   .Q .FB       feedback      .FC .LD  unknown (warning)
 *   .SP .SR      synchronous preset and reset: an error, the macrocell has
 *                neither; so are .P, .PR and .RE from CUPL (its .sp, .iosp
 *                and .iosr)
 */
#include "tt_priv.h"
#include "env.h"

static void tt2_dots_to_underscores(char *s)
{
    for (; *s != '\0'; s++)
        if (*s == '.')
            *s = '_';
}

static int tt2_name_has_dot(const char *s)
{
    return strchr(s, '.') != NULL;
}

/* *ext = the last '.' of the name (NULL if none), *base = new
 * string with what precedes it ("" if there is no dot).  Most callers
 * never release *base. */
static void tt2_split_extension(char *name, char **ext, char **base)
{
    size_t len = strlen(name);
    size_t i;

    *ext = NULL;
    *base = util_calloc(1, len + 1);
    for (i = 0; i < len; i++) {
        if (name[i] == '.') {
            *ext = name + i;
            memcpy(*base, name, i);
            (*base)[i] = '\0';
        }
    }
}

/* strcmp for an extension; the NULL extension of a name without a dot is
 * an internal error */
static int ext_is(const char *ext, const char *wanted)
{
    if (ext == NULL)
        tt_unreachable("ext_is: extension of a name without a dot");
    return strcmp(ext, wanted) == 0;
}

/* code of the extension of a name (after its last dot); an
 * unknown one gives 0 and "Warning - <.EXT> extension unknown" */
static int tt2_extension_code(const char *name)
{
    static const struct { const char *ext; int code; } table[] = {
        { ".AP", 1 },  { ".AR", 2 },   { ".CE", 3 },    { ".CLK", 4 }, { ".C", 4 },
        { ".CP", 5 },  { ".D", 6 },    { ".FB", 7 },    { ".FC", 8 },  { ".J", 9 },
        { ".K", 10 },  { ".LD", 11 },  { ".LE", 12 },   { ".L", 0x19 }, { ".G", 0x19 },
        { ".LH", 13 }, { ".OE", 14 },  { ".PIN", 15 },  { ".PR", 16 }, { ".Q", 17 },
        { ".R", 18 },  { ".RE", 19 },  { ".REG", 20 },  { ".S", 21 },  { ".SP", 22 },
        { ".SR", 23 }, { ".T", 24 }
    };
    const char *dot = strrchr(name, '.');
    char *ext;
    size_t i;
    int code = 0;

    if (dot == NULL)
        return 0;
    ext = util_strdup(dot);
    fusecraft_strupr(ext);
    for (i = 0; i < sizeof table / sizeof table[0]; i++) {
        if (strcmp(ext, table[i].ext) == 0) {
            code = table[i].code;
            break;
        }
    }
    if (i == sizeof table / sizeof table[0] && g_opt.cupl != 0 && strcmp(ext, ".P") == 0)
        code = 0x1a;    /* CUPL's name for .sp (aliases of the device library) */
    else if (i == sizeof table / sizeof table[0])
        fprintf(g_msg, "Warning - %s extension unknown\n", ext);
    free(ext);
    return code;
}

/* the variables of `list` that have the base name `base`
 * (case-sensitive) and an extension other than `ext` */
static FitList *tt2_collect_siblings(FitList *list, const char *base, const char *ext)
{
    FitList *siblings = list_create();
    int n = tt_count(list);
    int i;

    for (i = 0; i < n; i++) {
        FitVariable *v = list->items[i];
        char *v_ext, *v_base;

        tt2_split_extension(v->name, &v_ext, &v_base);
        if (strcmp(v_base, base) == 0 && !ext_is(v_ext, ext))
            list_add(siblings, v);
        free(v_base);
    }
    return siblings;
}

/* double the last '_' of the name (shifting what follows it) */
static void tt2_insert_underscore(char *s)
{
    int len = (int)strlen(s);
    int i;

    if (len + 1 >= FIT_NAME_MAX)
        return;         /* no room */
    s[len + 1] = '\0';
    for (i = len - 1; i >= 0; i--) {
        s[i + 1] = s[i];
        if (s[i] == '_')
            break;
    }
}

/* appends item (creating the list if needed) and counts it */
static FitList *tt2_list_add_counted(FitList *list, void *item, int *count)
{
    if (list == NULL)
        list = list_create();
    list_add(list, item);
    (*count)++;
    return list;
}

/* removes the variable of v's name (if present) and uncounts it */
static FitList *tt2_list_del_counted(FitList *list, FitVariable *v, int *count)
{
    if (list != NULL) {
        int pos = list_find(list, v, var_same_name);

        if (pos != 0) {
            list_del_shift(list, pos);
            (*count)--;
        }
    }
    return list;
}

/* FitListEq of a FitVariable against a name */
static int tt2_var_has_name_i(void *var, void *name)
{
    if (var == NULL || name == NULL)
        return 0;
    return util_str_icmp(((FitVariable *)var)->name, name) == 0;
}

/* new plain variable with the next free id */
static FitVariable *tt2_new_named_var(const char *name)
{
    FitVariable *v = var_new(0);

    v->id = g_tt2_next_id++;
    util_str_copy_n(v->name, name, FIT_NAME_MAX, 0);
    return v;
}

static int net_has_alias(FitEntity *entity, const char *name)
{
    return list_find(entity->net->aliases, (void *)name, alias_name_eq) != 0;
}

/* connect a pin of the instance to a signal that the design
 * computes; if the signal is an output it gets an alias entry */
static void tt2_set_pin_out(char *name, char **slot, FitEntity *entity)
{
    *slot = util_strdup(name);
    if (var_list_id_of_name(entity->outputs, name) != 0 && !net_has_alias(entity, name))
        lib_alias_add(entity->net, name, NULL);
}

/* connect a pin of the instance to a signal the instance drives */
static void tt2_set_pin(char *name, char **slot, FitEntity *entity)
{
    *slot = util_strdup(name);
    if (!net_has_alias(entity, name))
        lib_alias_add(entity->net, name, NULL);
}

/* checks that the data and pad signals of an instance are inputs, moves a
 * pad without output enable to d and gives a tri-state without register its
 * data input; 0 after an error message */
static int tt2_check_instance_pins(int kind, FitInstance *inst, FitEntity *entity)
{
    if (inst->d != NULL && var_list_find_name(entity->inputs, inst->d) == NULL) {
        fprintf(g_msg, "Error -  Dot extension %s can not be output\n", inst->d);
        return 0;
    }
    if (inst->pin != NULL) {
        if (var_list_find_name(entity->inputs, inst->pin) == NULL) {
            fprintf(g_msg, "Error -  Dot extension %s can not be output\n", inst->pin);
            return 0;
        }
        if (inst->oe == NULL && inst->d == NULL) {
            inst->d = util_strdup(inst->pin);
            flatten_free_ref((void **)&inst->pin);
        }
    }
    if (kind == 0 && inst->oe != NULL && inst->q == NULL) {
        /* a tri-state without register: the node's own function becomes
         * the data input */
        FitVariable *out = var_list_find_name(entity->outputs, inst->inst_name);
        FitVariable *v;
        FitFct *fct;

        if (out == NULL) {
            fprintf(g_msg, "Error -  no output assciated with the node or pin %s\n", inst->inst_name);
            return 0;
        }
        fct = entity_find_fct(entity, out->id);
        if (fct == NULL)
            tt_unreachable("tt2_check_instance_pins: output without function");
        v = lib_new_variable(entity, 1, 0);
        fct->var_id = v->id;
        g_tt2_next_id++;
        inst->q = util_strdup(v->name);
        lib_alias_add(entity->net, v->name, NULL);
    }
    return 1;
}

/* complete an instance: make sure the node has an output
 * variable driven by the instance, set the polarity fields, and merge a
 * .PIN input into the feedback when there is no output enable.  Returns
 * the kind of the netlist item (0xc: a plain buffer, 8: tri-state without
 * register), -1 after an error. */
static int tt2_finish_instance(int kind, FitInstance *inst, FitEntity *entity)
{
    FitVariable *out, *src;
    int pos;

    if (!tt2_check_instance_pins(kind, inst, entity))
        return -1;
    if (tt2_find_node_decl(inst->inst_name) == 0) {
        fprintf(g_msg, "Syntax error ...\n");
        return -1;
    }
    if (inst->d == NULL && inst->pin == NULL) {
        FitVariable *v = lib_new_variable(entity, 0, 0);

        g_tt2_next_id++;
        if (inst->oe == NULL)
            inst->d = util_strdup(v->name);
        else
            inst->pin = util_strdup(v->name);
        lib_alias_add(entity->net, v->name, NULL);
    }

    pos = list_find(entity->inputs, inst->inst_name, var_has_name);
    if (pos == 0) {
        out = var_list_find_name(entity->outputs, inst->inst_name);
        if (out == NULL) {
            out = tt2_new_named_var(inst->inst_name);
            entity->outputs = tt2_list_add_counted(entity->outputs, out, &entity->n_out);
        }
    } else {
        out = entity->inputs->items[pos - 1];
        list_del_shift(entity->inputs, pos);
        pos = list_find(entity->outputs, inst->inst_name, var_has_name);
        if (pos == 0) {
            entity->outputs = tt2_list_add_counted(entity->outputs, out, &entity->n_out);
        } else if (pos <= tt_count(entity->inputs)) {
            /* The position found in the output list indexes the *input*
             * list.  Deliberate: the netlist generated from such a design
             * depends on it. */
            ((FitVariable *)entity->inputs->items[pos - 1])->id = out->id;
        }
    }

    src = var_list_find_name(entity->inputs, inst->pin != NULL ? inst->pin : inst->d);
    if (src == NULL)
        tt_unreachable("tt2_finish_instance: feedback signal of a node is not an input");
    techmap_add_wire_fct(entity, out, src);
    lib_alias_set_target(entity->net, src->name, out->name);

    if (inst->clk_kind == 0 && inst->clk != NULL)
        inst->clk_kind = 1;
    if (inst->ar != NULL)
        inst->ar_pol = 1;
    if (inst->ap != NULL)
        inst->ap_pol = 1;
    if (inst->ce != NULL)
        inst->ce_pol = 1;
    if (inst->q2 != NULL)
        inst->q2_pol = 1;
    if (inst->q3 != NULL)
        inst->q3_pol = 1;
    if (inst->oe != NULL)
        inst->oe_pol = 1;

    if (kind == 0) {
        kind = inst->oe != NULL ? 8 : 0xc;
        if (inst->q == NULL) {
            FitVariable *v = lib_new_variable(entity, 0, 1);

            g_tt2_next_id++;
            inst->q = util_strdup(v->name);
        }
        if (inst->d == NULL && inst->pin != NULL) {
            inst->d = util_strdup(inst->pin);
            flatten_free_ref((void **)&inst->pin);
        }
    }
    if (inst->d == NULL)
        return kind;

    if (inst->pin != NULL && inst->oe == NULL) {
        /* x.PIN and x.Q are the same signal when the pin cannot be
         * tri-stated: keep the feedback, drop the pin input */
        FitVariable *pin_var, *d_var;
        FitAlias *alias;
        int apos, dpos;

        pos = list_find(entity->inputs, inst->pin, var_has_name);
        if (pos == 0)
            tt_unreachable("tt2_finish_instance: .PIN signal is not an input");
        pin_var = entity->inputs->items[pos - 1];
        list_del_shift(entity->inputs, pos);
        d_var = var_list_find_name(entity->inputs, inst->d);
        if (d_var == NULL)
            tt_unreachable("tt2_finish_instance: feedback signal is not an input");
        flatten_replace_id(pin_var->id, d_var->id, entity);
        flatten_free_ref((void **)&inst->pin);
        apos = list_find(entity->net->aliases, pin_var->name, alias_name_eq);
        if (apos == 0)
            tt_unreachable("tt2_finish_instance: .PIN signal without alias entry");
        alias = entity->net->aliases->items[apos - 1];
        list_del_shift(entity->net->aliases, apos);
        dpos = list_find(entity->net->aliases, d_var->name, alias_name_eq);
        if (alias->target != NULL) {
            if (dpos == 0)
                tt_unreachable("tt2_finish_instance: feedback signal without alias entry");
            ((FitAlias *)entity->net->aliases->items[dpos - 1])->target = alias->target;
        }
    }
    return kind;
}

/* 1 when the pin or node `name` is declared active low ("name-") */
static int tt2_node_is_active_low(const char *name)
{
    int pos = tt2_find_node_decl(name);

    return pos != 0 && ((TtNodeDecl *)g_tt2_node_decls->items[pos - 1])->active == 2;
}

/* a register or latch with an output enable on a pin declared active low.
 * The pin shows the complement of the register.  As for such a register
 * without output enable (its output, the feedback inverted, becomes a
 * function of its own), the register keeps its feedback (.Q) and the pin
 * gets a tri-state of its own: its data input is the feedback, which
 * tt2_apply_active_low inverts, and it takes the output enable and the pad
 * (.PIN).  Users of .Q read the register, users of .PIN the pin.  Returns 0
 * after an error. */
static int tt2_make_active_low_tristate(FitNetItem *item, FitEntity *entity)
{
    FitInstance *reg = item->cell;
    FitInstance *ts = instance_new();
    FitNetItem *ts_item;
    int kind;

    ts->inst_name = util_strdup(reg->inst_name);
    ts->oe = reg->oe;
    ts->pin = reg->pin;
    reg->oe = NULL;
    reg->pin = NULL;
    kind = tt2_finish_instance(item->kind, reg, entity);
    if (kind == -1)
        return 0;
    item->kind = kind;
    list_add(entity->net->items, item);
    kind = tt2_finish_instance(0, ts, entity);
    if (kind == -1)
        return 0;
    ts_item = netitem_new();
    ts_item->cell = ts;
    ts_item->kind = kind;
    list_add(entity->net->items, ts_item);
    return 1;
}

/* an "instance" that turned out to be a wire: q drives d */
static void tt2_instance_to_buffer(FitInstance *inst, FitEntity *entity)
{
    FitVariable *d_var = entity_find_var(entity, inst->d);
    FitVariable *q_var = entity_find_var(entity, inst->q);

    if (d_var == NULL || q_var == NULL)
        tt_unreachable("tt2_instance_to_buffer: buffer between unknown signals");
    if (list_find(entity->inputs, inst->d, tt2_var_has_name_i) != 0) {
        if (!tt2_net_uses_signal(entity, inst->d))
            entity->locals = tt2_list_add_counted(entity->locals, d_var, &entity->n_local);
        else
            entity->outputs = tt2_list_add_counted(entity->outputs, d_var, &entity->n_out);
        entity->inputs = tt2_list_del_counted(entity->inputs, d_var, &entity->n_in);
    }
    tt2_add_buffer_fct(entity, d_var, q_var);
    if (!tt2_net_uses_signal(entity, inst->q)
        && list_find(entity->outputs, q_var->name, tt2_var_has_name_i) != 0) {
        lib_alias_remove(entity->net, inst->q);
        entity->locals = tt2_list_add_counted(entity->locals, q_var, &entity->n_local);
        entity->outputs = tt2_list_del_counted(entity->outputs, q_var, &entity->n_out);
    }
    if (!tt2_net_uses_signal(entity, inst->d))
        lib_alias_remove(entity->net, inst->d);
}

static void ensure_netlist(FitEntity *entity)
{
    if (entity->net == NULL) {
        entity->net = netlist_new();
        entity->net->items = list_create();
    }
}

/* "Error - ..." for a synchronous preset or reset of node `base`,
 * given in CUPL as the extension `cupl_ext`; returns 0 */
static int tt2_reject_sync_control(const char *base, const char *cupl_ext, int preset)
{
    fprintf(g_msg, "Error - Node %s uses a synchronous %s (%s), which the macrocell does not have;"
                   " use %s or put the %s into the .d equation\n",
            base, preset ? "preset" : "reset", cupl_ext, preset ? ".ap" : ".ar",
            preset ? "preset" : "reset");
    return 0;
}

/* build the instance of node `base` from its signals `signals`
 * (all the dotted names with that base).  Each signal loses its dot
 * (a.b -> a_b, made unique) and is removed from `dotted`. */
static int tt2_make_instance(FitList *signals, char *base, FitEntity *entity, FitList *dotted)
{
    FitNetItem *item = netitem_new();
    FitInstance *inst = instance_new();
    int n, k, kind;

    inst->inst_name = base;
    item->cell = inst;
    item->kind = 0;
    if (entity->net == NULL)
        ensure_netlist(entity);
    else if (entity->net->items == NULL)
        entity->net->items = list_create();

    n = tt_count(signals);
    for (k = 0; k < n; k++) {
        FitVariable *v = signals->items[k];
        char *name = v->name;
        int code = tt2_extension_code(name);
        FitVariable *copy = var_copy(v);

        tt2_dots_to_underscores(copy->name);
        while (list_find(entity->inputs, copy, var_same_name) != 0
               || list_find(entity->outputs, copy, var_same_name) != 0
               || list_find(entity->locals, copy, var_same_name) != 0)
            tt2_insert_underscore(copy->name);
        strcpy(name, copy->name);
        var_free(&copy);

        switch (code) {
        case 1:                 /* .AP */
            tt2_set_pin_out(name, &inst->ap, entity);
            break;
        case 2:                 /* .AR */
            tt2_set_pin_out(name, &inst->ar, entity);
            break;
        case 3:                 /* .CE */
            tt2_set_pin_out(name, &inst->ce, entity);
            break;
        case 4:                 /* .CLK .C */
        case 5:                 /* .CP */
            tt2_set_pin_out(name, &inst->clk, entity);
            break;
        case 6:                 /* .D */
        case 0x14:              /* .REG */
            tt2_set_pin_out(name, &inst->q, entity);
            if (item->kind == 0)
                item->kind = FIT_GATE_DFF;
            break;
        case 7:                 /* .FB */
            tt2_set_pin(name, &inst->d, entity);
            break;
        case 9:                 /* .J */
            tt2_set_pin_out(name, &inst->q2, entity);
            item->kind = FIT_GATE_JK;
            break;
        case 10:                /* .K */
            tt2_set_pin_out(name, &inst->q3, entity);
            item->kind = FIT_GATE_JK;
            break;
        case 0xc:               /* .LE */
            tt2_set_pin_out(name, &inst->clk, entity);
            inst->clk_kind = g_opt.cupl == 0 ? 3 : 4;
            item->kind = FIT_GATE_LATCH;
            break;
        case 0xd:               /* .LH */
            tt2_set_pin_out(name, &inst->clk, entity);
            inst->clk_kind = 4;
            item->kind = FIT_GATE_LATCH;
            break;
        case 0xe:               /* .OE */
            tt2_set_pin_out(name, &inst->oe, entity);
            break;
        case 0xf:               /* .PIN */
            tt2_set_pin(name, &inst->pin, entity);
            break;
        case 0x10:              /* .PR */
            if (g_opt.cupl != 0)
                return tt2_reject_sync_control(base, ".iosp", 1);
            fprintf(g_msg, "Warning -  PRESET %s will be used as asynchronous PRESET\n", name);
            tt2_set_pin_out(name, &inst->ap, entity);
            break;
        case 0x16:              /* .SP */
        case 0x1a:              /* .P from CUPL */
            return tt2_reject_sync_control(base, ".sp", 1);
        case 0x11:              /* .Q */
            tt2_set_pin(name, &inst->d, entity);
            item->kind = FIT_GATE_DFF;
            break;
        case 0x12:              /* .R */
            tt2_set_pin_out(name, &inst->q2, entity);
            item->kind = FIT_GATE_RS;
            break;
        case 0x13:              /* .RE */
            if (g_opt.cupl != 0)
                return tt2_reject_sync_control(base, ".iosr", 0);
            fprintf(g_msg, "Warning -  RESET %s will be used as asynchronous RESET\n", name);
            tt2_set_pin_out(name, &inst->ar, entity);
            break;
        case 0x17:              /* .SR */
            return tt2_reject_sync_control(base, ".sr", 0);
        case 0x15:              /* .S */
            tt2_set_pin_out(name, &inst->q3, entity);
            item->kind = FIT_GATE_RS;
            break;
        case 0x18:              /* .T */
            tt2_set_pin_out(name, &inst->q, entity);
            item->kind = FIT_GATE_TFF;
            break;
        case 0x19:              /* .L .G */
            tt2_set_pin_out(name, &inst->q, entity);
            if (item->kind == 0)
                item->kind = FIT_GATE_LATCH;
            break;
        default:                /* .FC .LD */
            fprintf(g_msg, "Warning - %s extension unknown\n", name);
            break;
        }
        list_del_shift(dotted, list_find(dotted, v, var_same_name));
    }

    if (item->kind == 0
        && (inst->clk != NULL || inst->ar != NULL || inst->ap != NULL || inst->ce != NULL))
        item->kind = FIT_GATE_DFF;
    switch (item->kind) {
    case FIT_GATE_TFF:
    case FIT_GATE_DFF:
        if (inst->clk == NULL) {
            fprintf(g_msg, "Error - Node %s is registered and there is no .CLK in .olb\n",
                    inst->inst_name);
            return 0;
        }
        if (inst->q == NULL) {
            fprintf(g_msg, "Error - Node %s is registered and there is no .D or .T in .olb\n",
                    inst->inst_name);
            return 0;
        }
        break;
    case FIT_GATE_LATCH:
        if (inst->clk == NULL) {
            fprintf(g_msg, "Error - Node %s is latched and there is no .LE or .LH in .olb\n",
                    inst->inst_name);
            return 0;
        }
        break;
    case FIT_GATE_JK:
        if (inst->q3 == NULL) {
            fprintf(g_msg, FIT_EXT ? " Error - Node %s is on a JK flip flop and there is no .K in .olb\n"
                                     : "Error - Node %s is on a JK flip flop and there is no .K in .olb\n",
                    inst->inst_name);
            return 0;
        }
        if (inst->q2 == NULL) {
            fprintf(g_msg, "Error - Node %s is on a JK flip flop and there is no .J in .olb\n",
                    inst->inst_name);
            return 0;
        }
        break;
    case FIT_GATE_RS:
        if (inst->q3 == NULL) {
            fprintf(g_msg, "Error - Node %s is on a RS flip flop and there is no .S in .olb\n",
                    inst->inst_name);
            return 0;
        }
        if (inst->q2 == NULL) {
            fprintf(g_msg, "Error - Node %s is on a RS flip flop and there is no .R in .olb\n",
                    inst->inst_name);
            return 0;
        }
        break;
    default:
        break;
    }

    if (item->kind != 0 && inst->oe != NULL && tt2_node_is_active_low(base))
        return tt2_make_active_low_tristate(item, entity);
    kind = tt2_finish_instance(item->kind, inst, entity);
    item->kind = kind;
    if (kind != 0) {
        if (kind == -1)
            return 0;
        if (kind == FIT_GATE_WIRE) {
            tt2_instance_to_buffer(inst, entity);
            free(item);
            free(inst);
            return 1;
        }
        list_add(entity->net->items, item);
    }
    return 1;
}

/* deal with one dotted name and all its siblings */
static int tt2_build_instance(FitVariable *v, FitList *dotted, FitEntity *entity)
{
    char *ext, *base;
    FitList *signals;

    tt2_split_extension(v->name, &ext, &base);
    if (tt2_extension_code(v->name) == 0) {
        tt2_dots_to_underscores(v->name);
        list_del_shift(dotted, list_find(dotted, v, var_same_name));
        return 1;
    }
    signals = tt2_collect_siblings(dotted, base, ext);
    list_add(signals, v);
    if (!tt2_make_instance(signals, base, entity, dotted))
        return 0;
    list_destroy(&signals);
    return 1;
}

int tt2_build_instances(FitEntity *entity, FitList *dotted)
{
    while (dotted != NULL && dotted->count != 0) {
        if (!tt2_build_instance(dotted->items[dotted->count - 1], dotted, entity))
            return 0;
    }
    return 1;
}

/* 1 if none of the signals is a clock, latch enable or output
 * enable (exact, upper-case extensions) */
static int tt2_only_pin_feedback(FitList *signals)
{
    int i;

    for (i = 0; i < tt_count(signals); i++) {
        FitVariable *v = signals->items[i];
        char *ext, *base;
        int control;

        tt2_split_extension(v->name, &ext, &base);
        free(base);
        control = ext_is(ext, ".C") || ext_is(ext, ".CLK") || ext_is(ext, ".LE")
                  || ext_is(ext, ".LH") || ext_is(ext, ".OE");
        if (control)
            return 0;
    }
    return 1;
}

/* x.PIN of a node without clock, latch enable or output enable
 * is the signal x itself.  Returns 1 if v was removed from `dotted`. */
static int tt2_merge_pin_input(FitVariable *v, FitList *dotted, FitEntity *entity)
{
    char *ext, *base;
    FitList *signals;
    FitVariable *plain;

    tt2_split_extension(v->name, &ext, &base);
    if (!ext_is(ext, ".PIN")) {
        free(base);
        return 0;
    }
    signals = tt2_collect_siblings(dotted, base, ext);
    list_add(signals, v);
    if (!tt2_only_pin_feedback(signals)) {
        list_destroy(&signals);
        free(base);
        return 0;
    }
    plain = entity_find_var(entity, base);
    if (plain == NULL) {
        list_del_shift(dotted, list_find(dotted, v, var_same_name));
        /* base is a prefix of v->name, so it always fits */
        util_str_copy_n(v->name, base, sizeof v->name, 0);
    } else {
        flatten_replace_id(v->id, plain->id, entity);
        list_del_shift(entity->inputs, list_find(entity->inputs, v, var_same_name));
        list_del_shift(dotted, list_find(dotted, v, var_same_name));
    }
    list_destroy(&signals);
    free(base);
    return 1;
}

void tt2_merge_pin_inputs(FitEntity *entity, FitList *dotted)
{
    int i;

    for (i = 0; i < tt_count(dotted); i++)
        if (tt2_merge_pin_input(dotted->items[i], dotted, entity))
            i--;
    ensure_netlist(entity);
}

/* the first .X1 or .X2 signal of the list */
static FitVariable *tt2_find_xor_sibling(FitList *signals)
{
    int i;

    for (i = 0; i < tt_count(signals); i++) {
        FitVariable *v = signals->items[i];
        char *ext, *base;

        tt2_split_extension(v->name, &ext, &base);
        free(base);
        if (ext_is(ext, ".X1") || ext_is(ext, ".X2"))
            return v;
    }
    return NULL;
}

/* the output `base` (or base.D when the node has further signals) that
 * an XOR of operands .X<n> drives.  A pin or node that the design also
 * reads (in .ilb) gets an output of its own as any other output in .ob,
 * which tt2_apply_node_decls joins with the input as it does for those. */
static FitVariable *tt2_xor_result(const char *base, FitEntity *entity, int with_others)
{
    FitVariable *result = tt2_new_named_var(base);

    if (with_others)
        util_str_cat_n(result->name, ".D", FIT_NAME_MAX);   /* sprintf "%s.D" onto itself */
    entity->outputs = tt2_list_add_counted(entity->outputs, result, &entity->n_out);
    return result;
}

/* x.X1 and x.X2 become locals x_X1 and x_X2, and x (or x.D when
 * the node has further signals) the output x_X1 $ x_X2 */
static FitVariable *tt2_make_xor(FitVariable *a, FitVariable *b, const char *base,
                                 FitEntity *entity, int with_others)
{
    FitVariable *result;
    FitFct *fct;

    tt2_xor_pass_active(a->name, base);
    tt2_xor_pass_active(b->name, base);
    tt2_dots_to_underscores(a->name);
    tt2_dots_to_underscores(b->name);
    if (entity->locals == NULL)
        entity->locals = list_create();
    if (list_find(entity->inputs, a, var_same_name) == 0) {
        lib_move_variable(a->id, entity->outputs, entity->locals);
        lib_move_variable(b->id, entity->outputs, entity->locals);
        entity->n_out -= 2;
    } else {
        lib_move_variable(a->id, entity->inputs, entity->locals);
        lib_move_variable(b->id, entity->inputs, entity->locals);
        entity->n_in -= 2;
    }
    entity->n_local += 2;

    result = tt2_xor_result(base, entity, with_others);
    fct = fct_new();
    fct->var_id = result->id;
    fct->tree[0] = fcttree_new_binary_ids(FIT_SEL_XOR, a->id, b->id);
    list_add(entity->fcts, fct);
    return result;
}

static void xor_warning(FitVariable *v, const char *base)
{
    fprintf(g_msg, "Warning - XOR %s with bad number of entry not created\n", base);
    tt2_dots_to_underscores(v->name);
}

/* n of an extension ".X<n>" (an operand of the XOR form, doc/pla-xor.md),
 * else 0 */
static int tt2_xor_operand_number(const char *ext)
{
    int n = 0;

    if (ext == NULL || ext[0] != '.' || ext[1] != 'X' || ext[2] < '1' || ext[2] > '9')
        return 0;
    for (ext += 2; *ext; ext++) {
        if (*ext < '0' || *ext > '9' || n > 100000)
            return 0;
        n = n * 10 + (*ext - '0');
    }
    return n;
}

/* the .X<n> signals of `base` in `dotted`, by number (index n - 1) in
 * *ops; returns their count, or -1 when the numbers are not 1..count, each
 * once.  *others: the count of the other signals of the base. */
static int tt2_xor_operands(FitList *dotted, const char *base, FitVariable ***ops, int *others)
{
    int n = tt_count(dotted);
    int count = 0, i;
    FitVariable **v = util_calloc((size_t)n + 1, sizeof *v);

    *others = 0;
    for (i = 0; i < n; i++) {
        FitVariable *d = dotted->items[i];
        char *ext, *b;
        int k;

        tt2_split_extension(d->name, &ext, &b);
        if (strcmp(b, base) == 0) {
            k = tt2_xor_operand_number(ext);
            if (k == 0) {
                /* the pin feedback (.PIN) is no signal of the node */
                if (!ext_is(ext, ".PIN"))
                    (*others)++;
            } else if (k > n || v[k - 1] != NULL) {
                count = -1;
            } else if (count >= 0) {
                v[k - 1] = d;
                count++;
            }
        }
        free(b);
    }
    for (i = 0; i < count; i++)
        if (v[i] == NULL)
            count = -1;
    *ops = v;
    return count;
}

/* Product terms of a sum in one macrocell, without expanders: the operands
 * of an XOR form are put together in groups whose XOR, multiplied out, has
 * no more terms, either way round. */
#define TT2_XOR_GROUP_TERMS 5
/* The same with the macrocell's XOR gate: one product term goes to the
 * gate, the sum keeps the other four. */
#define TT2_XOR_GATE_SUM_TERMS 4

/* Functions of the XOR form that use the macrocell's XOR gate, by name,
 * and the sums they read (the same position): the fit driver adds them to
 * the XOR list; and the XORs of the groups, each in a macrocell of its own
 * (tt.h) */
FitList *g_tt2_gate_xors;
FitList *g_tt2_gate_sums;
FitList *g_tt2_xor_nodes;

static void tt2_free_name(void **ref)
{
    free(*ref);
    *ref = NULL;
}

static void tt2_add_name(FitList **list, const char *name)
{
    if (*list == NULL)
        *list = list_create();
    list_add(*list, util_strdup(name));
}

void tt2_reset_xor_gates(void)
{
    list_free_all(&g_tt2_gate_xors, tt2_free_name);
    list_free_all(&g_tt2_gate_sums, tt2_free_name);
    list_free_all(&g_tt2_xor_nodes, tt2_free_name);
}

int tt2_is_xor_node(const char *name)
{
    for (int i = 0; g_tt2_xor_nodes != NULL && i < g_tt2_xor_nodes->count; i++)
        if (util_str_icmp(name, (const char *)g_tt2_xor_nodes->items[i]) == 0)
            return 1;
    return 0;
}

/* `name` uses the XOR gate with the sum of the group `group`
 * (tt2_xor_group_tree) */
static void tt2_add_gate(const char *name, const char *group)
{
    char sum[FIT_NAME_MAX + 24];

    snprintf(sum, sizeof sum, "%s_XS", group);
    tt2_add_name(&g_tt2_gate_xors, name);
    tt2_add_name(&g_tt2_gate_sums, sum);
}

/* product terms of the function of `id` (*p) and of its complement (*q):
 * a literal or a product of literals, else a signal of its own (1 and 1) */
static void tt2_xor_operand_size(FitEntity *entity, int id, int *p, int *q)
{
    FitFct *fct = entity_find_fct(entity, id);
    FitFctTree *t = fct != NULL ? fct->tree[0] : NULL;

    *p = 1;
    *q = 1;
    if (t != NULL && t->sel == FIT_SEL_AND && t->u.children != NULL) {
        int i;

        for (i = 0; i < t->u.children->count; i++) {
            FitFctTree *c = t->u.children->items[i];

            if (c->sel != FIT_SEL_ID && !(c->sel == FIT_SEL_NOT && c->u.children != NULL
                                          && c->u.children->count == 1
                                          && ((FitFctTree *)c->u.children->items[0])->sel == FIT_SEL_ID))
                return;
        }
        *q = t->u.children->count;
    }
}

/* the macrocell's XOR gate is used for the XOR form unless
 * $FUSECRAFT_FIT150X_XOR_GATE is "off" */
static int tt2_use_xor_gate(void)
{
    const char *env = fusecraft_getenv("FUSECRAFT_FIT150X_XOR_GATE");

    return env == NULL || util_str_icmp(env, "off") != 0;
}

/* The operand `id` as the input of an XOR gate: an operand that is a copy
 * or the complement (*neg set) of an input or pin, as that signal; else 0 */
static int tt2_xor_gate_literal(FitEntity *entity, int id, int *neg)
{
    FitFct *fct = entity_find_fct(entity, id);
    FitFctTree *t = fct != NULL ? fct->tree[0] : NULL;

    *neg = 0;
    /* a sum of one product of one literal */
    while (t != NULL && (t->sel == FIT_SEL_OR || t->sel == FIT_SEL_AND)
           && t->u.children != NULL && t->u.children->count == 1)
        t = t->u.children->items[0];
    if (t != NULL && t->sel == FIT_SEL_NOT && t->u.children != NULL && t->u.children->count == 1) {
        *neg = 1;
        t = t->u.children->items[0];
    }
    if (t != NULL && t->sel == FIT_SEL_ID && t->u.id != id && !entity_is_local(entity, t->u.id))
        return t->u.id;
    *neg = 0;
    return 0;
}

/* new local `name` of entity with the function t */
static int tt2_xor_local(FitEntity *entity, const char *name, FitFctTree *t)
{
    FitVariable *node = tt2_new_named_var(name);
    FitFct *fct = fct_new();

    entity->locals = tt2_list_add_counted(entity->locals, node, &entity->n_local);
    fct->var_id = node->id;
    fct->tree[0] = t;
    list_add(entity->fcts, fct);
    return node->id;
}

/* The operands ids[i] ... of a level that go into one macrocell: returns
 * the end of the group.  With the XOR gate (gate set) the sum takes
 * operands whose XOR has at most TT2_XOR_GATE_SUM_TERMS terms and the gate
 * one more operand, the last of the group, which must be one the gate can
 * take (el); *gated tells whether the group uses the gate.  Without, the
 * group's XOR has at most TT2_XOR_GROUP_TERMS terms.  The gate is used
 * only where it puts more operands into the macrocell. */
static int tt2_xor_group_end(const int *pp, const int *qq, const int *el, int i, int n, int gate,
                             int *gated)
{
    int limit = gate ? TT2_XOR_GATE_SUM_TERMS : TT2_XOR_GROUP_TERMS;
    int p = pp[i], q = qq[i], j = i + 1;

    *gated = 0;
    while (j < n) {
        int np = p * qq[j] + q * pp[j], nq = p * pp[j] + q * qq[j];

        if (np > limit || nq > limit)
            break;
        p = np;
        q = nq;
        j++;
    }
    if (gate) {
        /* the gate takes the next operand, or at the end of the level the
         * last one of the sum; only where that holds more operands than a
         * group without the gate */
        int plain = tt2_xor_group_end(pp, qq, el, i, n, 0, gated);
        int end = 0;

        if (j < n && el[j])
            end = j + 1;
        else if (j - i >= 2 && el[j - 1])
            end = j;
        if (end > plain) {
            *gated = 1;
            return end;
        }
        return plain;
    }
    return j;
}

/* The function of a group ids[i] ... ids[end - 1]: the XOR of the
 * operands, or with the gate (gated) the XOR gate form
 * a & !b # !a & b of a local a, the XOR of all operands but the last
 * (named `name`_XS), and b, the last: the input or pin it copies, or the
 * XOR of a group of the level before. */
static FitFctTree *tt2_xor_group_tree(FitEntity *entity, const int *ids, int i, int end,
                                      int gated, const char *name)
{
    FitFctTree *t = fcttree_new_id(ids[i]);
    int last = gated ? end - 1 : end;
    int j, a, b, neg;
    char local[FIT_NAME_MAX + 24];

    for (j = i + 1; j < last; j++)
        t = fcttree_new_binary(FIT_SEL_XOR, t, fcttree_new_id(ids[j]));
    if (!gated)
        return t;
    b = tt2_xor_gate_literal(entity, ids[last], &neg);
    if (b == 0)
        b = ids[last];
    if (neg)
        t = fcttree_new_not(t);
    snprintf(local, sizeof local, "%s_XS", name);
    a = tt2_xor_local(entity, local, t);
    return fcttree_new_binary(FIT_SEL_OR,
                              fcttree_new_binary(FIT_SEL_AND, fcttree_new_id(a),
                                                 fcttree_new_not(fcttree_new_id(b))),
                              fcttree_new_binary(FIT_SEL_AND, fcttree_new_not(fcttree_new_id(a)),
                                                 fcttree_new_id(b)));
}

/* x.X1 ... x.Xk (k > 2), the operands of an XOR form, become locals x_X1 ...
 * and x (or x.D when the node has further signals) their XOR.  The XOR is
 * built level by level: the operands of a level are taken in order into
 * groups that fit in a macrocell (tt2_xor_group_end); the XOR of each
 * group of more than one is a local x_XN1, x_XN2, ..., an operand of the
 * next level as a signal of its own.  The level that is one group is x.
 * A group that uses the macrocell's XOR gate is listed in g_tt2_gate_xors.
 * Removes the operands from `dotted`. */
static void tt2_build_xor_form(FitVariable **ops, int k, const char *base, FitList *dotted,
                               FitEntity *entity, int with_others)
{
    FitVariable *result;
    int *ids = util_calloc((size_t)k, sizeof *ids);
    int *pp = util_calloc((size_t)k, sizeof *pp);
    int *qq = util_calloc((size_t)k, sizeof *qq);
    int *el = util_calloc((size_t)k, sizeof *el);
    int n = k, inner = 0, i;
    int gate = tt2_use_xor_gate();
    char stem[FIT_NAME_MAX];

    util_str_copy_n(stem, base, FIT_NAME_MAX, 0);
    tt2_dots_to_underscores(stem);
    if (entity->locals == NULL)
        entity->locals = list_create();
    for (i = 0; i < k; i++) {
        FitVariable *v = ops[i];

        list_del_shift(dotted, list_find(dotted, v, var_same_name));
        tt2_xor_pass_active(v->name, base);
        tt2_dots_to_underscores(v->name);
        if (list_find(entity->inputs, v, var_same_name) == 0) {
            lib_move_variable(v->id, entity->outputs, entity->locals);
            entity->n_out--;
        } else {
            lib_move_variable(v->id, entity->inputs, entity->locals);
            entity->n_in--;
        }
        entity->n_local++;
        ids[i] = v->id;
        tt2_xor_operand_size(entity, v->id, &pp[i], &qq[i]);
    }
    for (i = 0; i < k; i++) {
        int neg;

        el[i] = tt2_xor_gate_literal(entity, ids[i], &neg) != 0;
    }

    result = tt2_xor_result(base, entity, with_others);

    for (;;) {
        int m = 0, gated, end;

        /* a register's input or a signal with further functions keeps a
         * plain sum: the gate is used in the groups before */
        end = tt2_xor_group_end(pp, qq, el, 0, n, gate && !tt2_name_has_dot(result->name), &gated);
        if (end == n) {
            /* the whole level is one group: the result */
            FitFct *fct = fct_new();
            char name[FIT_NAME_MAX + 16];

            snprintf(name, sizeof name, "%s_XN%d", stem, ++inner);
            fct->var_id = result->id;
            fct->tree[0] = tt2_xor_group_tree(entity, ids, 0, n, gated, name);
            list_add(entity->fcts, fct);
            if (gated)
                tt2_add_gate(result->name, name);
            break;
        }
        for (i = 0; i < n; i = end) {
            end = tt2_xor_group_end(pp, qq, el, i, n, gate, &gated);
            if (end == i + 1) {
                ids[m] = ids[i];
                el[m] = el[i];
            } else {
                char name[FIT_NAME_MAX + 16];

                snprintf(name, sizeof name, "%s_XN%d", stem, ++inner);
                ids[m] = tt2_xor_local(entity, name,
                                       tt2_xor_group_tree(entity, ids, i, end, gated, name));
                if (gated)
                    tt2_add_gate(name, name);
                /* the XOR of a group is a macrocell of its own; the gate
                 * of the next level can take it */
                if (gate)
                    tt2_add_name(&g_tt2_xor_nodes, name);
                el[m] = 1;
            }
            pp[m] = 1;
            qq[m] = 1;
            m++;
        }
        n = m;
    }
    free(ids);
    free(pp);
    free(qq);
    free(el);
    if (tt2_name_has_dot(result->name))
        list_add(dotted, result);
}

/* pairs the .X1 / .X2 signal v with its partner into an XOR; removes both
 * from `dotted` */
static void tt2_build_xor(FitVariable *v, FitList *dotted, FitEntity *entity)
{
    char *ext, *base, *other_ext, *other_base;
    const char *wanted;
    FitList *signals;
    FitVariable *other;
    int with_others = 0;

    tt2_split_extension(v->name, &ext, &base);
    if (tt2_xor_operand_number(ext) != 0) {
        FitVariable **ops;
        int others;
        int k = tt2_xor_operands(dotted, base, &ops, &others);

        if (k > 2) {
            tt2_build_xor_form(ops, k, base, dotted, entity, others > 0);
            free(ops);
            return;
        }
        free(ops);
    }
    if (ext_is(ext, ".X1")) {
        wanted = ".X2";
    } else if (ext_is(ext, ".X2")) {
        wanted = ".X1";
    } else {
        list_del_shift(dotted, list_find(dotted, v, var_same_name));
        return;
    }
    signals = tt2_collect_siblings(dotted, base, ext);
    other = tt2_find_xor_sibling(signals);
    if (other == NULL) {
        xor_warning(v, base);
        list_del_shift(dotted, list_find(dotted, v, var_same_name));
        return;
    }
    for (int i = 0; signals != NULL && i < signals->count; i++) {
        char *s_ext, *s_base;

        tt2_split_extension(((FitVariable *)signals->items[i])->name, &s_ext, &s_base);
        /* other than the partner and the pin feedback (.PIN) */
        if (((FitVariable *)signals->items[i]) != other && !ext_is(s_ext, ".PIN"))
            with_others = 1;
        free(s_base);
    }
    list_destroy(&signals);
    tt2_split_extension(other->name, &other_ext, &other_base);
    if (ext_is(other_ext, wanted)) {
        FitVariable *result = tt2_make_xor(v, other, other_base, entity, with_others);

        if (tt2_name_has_dot(result->name))
            list_add(dotted, result);
    } else {
        xor_warning(v, other_base);
    }
    list_del_shift(dotted, list_find(dotted, v, var_same_name));
    list_del_shift(dotted, list_find(dotted, other, var_same_name));
}

void tt2_build_xors(FitEntity *entity, FitList *dotted)
{
    while (dotted != NULL && dotted->count != 0)
        tt2_build_xor(dotted->items[dotted->count - 1], dotted, entity);
}

/* the inputs, then the outputs, whose names contain a dot; NULL
 * if there are none */
FitList *tt2_collect_dotted(FitEntity *entity)
{
    FitList *dotted = NULL;
    FitList *lists[2];
    int l, i;

    lists[0] = entity->inputs;
    lists[1] = entity->outputs;
    for (l = 0; l < 2; l++) {
        for (i = 0; i < tt_count(lists[l]); i++) {
            FitVariable *v = lists[l]->items[i];

            if (!tt2_name_has_dot(v->name))
                continue;
            if (dotted == NULL)
                dotted = list_create();
            list_add(dotted, v);
        }
    }
    return dotted;
}

/* the tri-state instance without register (kind FIT_GATE_TH) that
 * tt2_check_instance_pins made for the output `name`, NULL if there is
 * none */
static FitInstance *tt2_tristate_of_output(FitEntity *entity, const char *name)
{
    int i;

    if (entity->net == NULL)
        return NULL;
    for (i = 0; i < tt_count(entity->net->items); i++) {
        FitNetItem *item = entity->net->items->items[i];
        FitInstance *inst = item->cell;

        if (item->kind == FIT_GATE_TH && inst->q != NULL && util_str_ieq(inst->inst_name, name))
            return inst;
    }
    return NULL;
}

/* a signal declared active low ("name-").  An input keeps its
 * pin but every use reads a new variable that is its complement; an
 * output's function is inverted.  For an output with an output enable the
 * function is the data input of its tri-state: the output itself is the
 * level at the pin, which the users of the signal read. */
static void tt2_apply_active_low(FitEntity *entity, char *name)
{
    FitVariable *in, *out;
    FitInstance *ts;

    tt2_dots_to_underscores(name);
    in = var_list_find_name(entity->inputs, name);
    if (in != NULL) {
        FitVariable *inv = var_new_unique(entity);

        inv->id = in->id;
        in->id = g_tt2_next_id++;
        tt2_add_buffer_fct(entity, inv, in);
        tt2_invert_fct(entity, inv->id);
        if (!tt2_net_uses_signal(entity, in->name)) {
            entity->locals = tt2_list_add_counted(entity->locals, inv, &entity->n_local);
            return;
        }
        entity->outputs = tt2_list_add_counted(entity->outputs, inv, &entity->n_out);
        tt2_rename_net_signal(entity, name, inv->name, 0);
        if (!net_has_alias(entity, inv->name))
            lib_alias_add(entity->net, inv->name, NULL);
    }
    ts = tt2_tristate_of_output(entity, name);
    if (ts != NULL) {
        FitVariable *data = var_list_find_name(entity->outputs, ts->q);

        if (data == NULL)
            tt_unreachable("tt2_apply_active_low: tri-state without data function");
        tt2_invert_fct(entity, data->id);
        return;
    }
    out = var_list_find_name(entity->outputs, name);
    if (out != NULL)
        tt2_invert_fct(entity, out->id);
}

/* apply the declarations collected while reading (names with
 * "+"/"-", "#$ PINS", "#$ NODES").  A name that is both input and output
 * and not connected to an instance is one signal: the output takes over
 * the input's id (a node additionally becomes a local).  Returns 0 after
 * an error. */
/* A node that no function reads (it is not in .ilb) becomes a local in a
 * design with registers (lib_output_to_local), and like any local without
 * readers it is then left out.  A design without registers has no netlist
 * for lib_output_to_local; the node becomes a local all the same, so that
 * it does not take a pin as an output of its own. */
static void tt2_unread_node_to_local(FitEntity *entity, const char *name)
{
    FitVariable *v = var_list_find_name(entity->outputs, name);

    if (v == NULL)
        return;
    entity->locals = tt2_list_add_counted(entity->locals, v, &entity->n_local);
    entity->outputs = tt2_list_del_counted(entity->outputs, v, &entity->n_out);
}

int tt2_apply_node_decls(FitEntity *entity)
{
    int ok = 1;
    int n, i;

    if (g_tt2_node_decls == NULL)
        return 1;
    n = g_tt2_node_decls->count;
    for (i = 0; i < n; i++) {
        TtNodeDecl *decl = g_tt2_node_decls->items[i];
        FitVariable *in = var_list_find_name(entity->inputs, decl->name);
        FitVariable *out = in != NULL ? var_list_find_name(entity->outputs, decl->name) : NULL;

        if (in != NULL && out != NULL) {
            FitFct *fct;

            if (tt2_net_uses_signal(entity, decl->name)) {
                fprintf(g_msg, "Error - Variable %s can not be in .ilb and .olb\n", decl->name);
                ok = 0;
                continue;
            }
            list_del_shift(entity->inputs, list_find(entity->inputs, in, var_same_name));
            fct = entity_find_fct(entity, out->id);
            if (fct == NULL)
                tt_unreachable("tt2_apply_node_decls: output without function");
            fct->var_id = in->id;
            out->id = in->id;
            var_free(&in);
            if (decl->declared == 0) {
                list_del_shift(entity->outputs,
                               list_find(entity->outputs, out, var_same_name));
                list_add(entity->locals, out);
                continue;
            }
        }
        if (decl->active == 2)
            tt2_apply_active_low(entity, decl->name);
        if (decl->declared == 0 && ok) {
            if (entity->net != NULL && !net_has_alias(entity, decl->name))
                lib_alias_add(entity->net, decl->name, NULL);
            if (var_list_find_name(entity->inputs, decl->name) != NULL) {
                fprintf(g_msg, "Error : Node %s Has no equation\n", decl->name);
                return 0;
            }
            if (entity->net == NULL)
                tt2_unread_node_to_local(entity, decl->name);
            else
                lib_output_to_local(entity, decl->name);
        }
    }
    if (g_tt2_node_decls != NULL)
        list_destroy(&g_tt2_node_decls);
    return ok;
}
