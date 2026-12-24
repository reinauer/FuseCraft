#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Write the XC9500 and XC9500XL device tables (src/xc95fit/xc95_tables.c).

The inputs are the XC9500XL and XC9500 databases of Project Combine in
their text form, third_party/prjcombine/xc9500xl.txt and xc9500.txt (see
third_party/prjcombine/README.fusecraft.md):

    python3 tools/xc95_tables.py third_party/prjcombine/xc9500xl.txt \\
        third_party/prjcombine/xc9500.txt -o src/xc95fit/xc95_tables.c

The layout of the C tables is described in src/xc95fit/xc95_dev.h. The
script only reads the databases; it fails on any item it does not know, so
that a changed database is not turned into wrong tables silently.

The fields of the XC9500 are written so that the value 0 of every field
and block input selector stands for its erased fuses (which read 1 on that
family), as on the XC9500XL: each multiplexer field gets an inversion mask
of all its fuses, and the fuse combinations of its values are stored
inverted.
"""
import argparse
import re
import sys

PRJCOMBINE_COMMIT = '57daaa0e381de7b306f54be8458adb44eab7394b'

VALUES = ['NONE', 'PT', 'PT2', 'PT3', 'FCLK0', 'FCLK1', 'FCLK2',
          'FOE0', 'FOE1', 'FOE2', 'FOE3', 'FSR', 'SUM', 'EXPORT', 'SPECIAL',
          'UP', 'DOWN', 'COMB', 'FF', 'DFF', 'TFF', 'FAST', 'SLOW', 'FLOAT', 'KEEPER',
          'GND', 'VCC', 'OE_MUX', 'GCLK0', 'GCLK1', 'GCLK2', 'GOE0', 'GOE1', 'GOE2', 'GOE3']
# value names of the databases for the names above
VALUE_ALIASES = {
    'GCLKCLKPAD0': 'GCLK0', 'GCLKCLKPAD1': 'GCLK1', 'GCLKCLKPAD2': 'GCLK2',
    'GOEOEPAD0': 'GOE0', 'GOEOEPAD1': 'GOE1', 'GOEOEPAD2': 'GOE2', 'GOEOEPAD3': 'GOE3',
}

# database item -> C member of the layout structures, per family
MC_FIELDS = {
    'xc9500xl': {
        'SUM_HP': 'sum_hp', 'INV': 'inv',
        'IMPORT_UP_ALLOC': 'import_up_alloc', 'IMPORT_DOWN_ALLOC': 'import_down_alloc',
        'EXPORT_CHAIN_DIR': 'export_chain_dir', 'CLK_MUX': 'clk_mux', 'CLK_INV': 'clk_inv',
        'CE_MUX': 'ce_mux', 'RST_MUX': 'rst_mux', 'SET_MUX': 'set_mux',
        'REG_MODE': 'reg_mode', 'REG_INIT': 'reg_init', 'OUT_MUX': 'out_mux',
        'OE_MUX': 'oe_mux', 'OE_INV': 'oe_inv', 'IOB_GND': 'iob_gnd', 'IOB_SLEW': 'iob_slew',
    },
    'xc9500': {
        'SUM_HP': 'sum_hp', 'INV': 'inv',
        'IMPORT_UP_ALLOC': 'import_up_alloc', 'IMPORT_DOWN_ALLOC': 'import_down_alloc',
        'EXPORT_CHAIN_DIR': 'export_chain_dir', 'CLK_MUX': 'clk_mux',
        'RST_MUX': 'rst_mux', 'SET_MUX': 'set_mux',
        'REG_MODE': 'reg_mode', 'REG_INIT': 'reg_init', 'OUT_MUX': 'out_mux',
        'OE_MUX': 'oe_mux', 'IOB_OE_MUX': 'iob_oe_mux', 'UIM_OE_MUX': 'uim_oe_mux',
        'UIM_OUT_INV': 'uim_out_inv', 'IOB_GND': 'iob_gnd', 'IOB_SLEW': 'iob_slew',
    },
}
for _fields in MC_FIELDS.values():
    for _k in range(5):
        _fields[f'PT[{_k}].ALLOC'] = f'pt_alloc[{_k}]'
        _fields[f'PT[{_k}].HP'] = f'pt_hp[{_k}]'
BLOCK_FIELDS = {
    'xc9500xl': {'ENABLE': 'enable', 'EXPORT_ENABLE': 'export_enable',
                 'PULLUP_DISABLE': 'pullup_disable', 'READ_PROT': 'read_prot',
                 'WRITE_PROT': 'write_prot'},
    'xc9500': {'ENABLE': 'enable', 'EXPORT_ENABLE': 'export_enable',
               'PULLUP_DISABLE': 'pullup_disable', 'READ_PROT_A': 'read_prot',
               'READ_PROT_B': 'read_prot_b', 'WRITE_PROT': 'write_prot'},
}
GLOBAL_FIELDS = {
    'xc9500xl': {
        'FSR_INV': 'fsr_inv', 'TERM_MODE': 'term_mode', 'USERCODE': 'usercode',
        'FCLK0_ENABLE': 'fclk_enable[0]', 'FCLK1_ENABLE': 'fclk_enable[1]',
        'FCLK2_ENABLE': 'fclk_enable[2]', 'FOE0_ENABLE': 'foe_enable[0]',
        'FOE1_ENABLE': 'foe_enable[1]', 'FOE2_ENABLE': 'foe_enable[2]',
        'FOE3_ENABLE': 'foe_enable[3]',
    },
    'xc9500': {
        'FSR_INV': 'fsr_inv', 'USERCODE': 'usercode',
        'FCLK0_MUX': 'fclk_mux[0]', 'FCLK1_MUX': 'fclk_mux[1]', 'FCLK2_MUX': 'fclk_mux[2]',
        'FCLK0_INV': 'fclk_inv[0]', 'FCLK1_INV': 'fclk_inv[1]', 'FCLK2_INV': 'fclk_inv[2]',
        'FOE0_INV': 'foe_inv[0]', 'FOE1_INV': 'foe_inv[1]', 'FOE2_INV': 'foe_inv[2]',
        'FOE3_INV': 'foe_inv[3]',
        # the output enable multiplexers of the devices with two and with
        # four GOE pins (one family table each)
        'FOE0_MUX.SMALL': ('small', 'foe_mux[0]'), 'FOE1_MUX.SMALL': ('small', 'foe_mux[1]'),
        'FOE0_MUX.LARGE': ('large', 'foe_mux[0]'), 'FOE1_MUX.LARGE': ('large', 'foe_mux[1]'),
        'FOE2_MUX.LARGE': ('large', 'foe_mux[2]'), 'FOE3_MUX.LARGE': ('large', 'foe_mux[3]'),
    },
}
# speed data: database item -> C enum names of its values (in that order)
DELAYS = {
    'DEL_CLK_Q': ('delay', ['CLK_Q']),
    'DEL_D_Q_COMB': ('delay', ['D_Q_COMB']),
    'DEL_EXP_D': ('delay', ['EXP_D']),
    'DEL_EXP_EXP': ('delay', ['EXP_EXP']),
    'DEL_IBUF_FCLK': ('delay', ['IBUF_FCLK']),
    'DEL_IBUF_FOE': ('delay', ['IBUF_FOE']),
    'DEL_IBUF_FSR': ('delay', ['IBUF_FSR']),
    'DEL_IBUF_IMUX': ('delay', ['IBUF_IMUX']),
    'DEL_IMUX_D_HP': ('delay', ['IMUX_D_HP']),
    'DEL_IMUX_D_LP': ('delay', ['IMUX_D_LP']),
    'DEL_IMUX_PT_CE': ('delay', ['IMUX_PT_CE']),
    'DEL_IMUX_PT_CLK': ('delay', ['IMUX_PT_CLK']),
    'DEL_IMUX_PT_OE': ('delay', ['IMUX_PT_OE']),
    'DEL_IMUX_PT_SR': ('delay', ['IMUX_PT_SR']),
    'DEL_OBUF_FAST': ('delay', ['OBUF_FAST']),
    'DEL_OBUF_SLOW': ('delay', ['OBUF_SLOW']),
    'DEL_SR_Q': ('delay', ['SR_Q']),
    'DEL_UIM_IMUX': ('delay', ['UIM_IMUX']),
    'RECREM_SR_CLK': ('recovery removal', ['RECOVERY_SR_CLK', 'REMOVAL_SR_CLK']),
    'SETUPHOLD_CE_CLK': ('setup hold', ['SETUP_CE_CLK', 'HOLD_CE_CLK']),
    'SETUPHOLD_D_CLK': ('setup hold', ['SETUP_D_CLK', 'HOLD_D_CLK']),
    'WIDTH_CLK': ('pulsewidth', ['WIDTH_CLK']),
    'WIDTH_CLK_PT': ('pulsewidth', ['WIDTH_CLK_PT']),
    'WIDTH_SR': ('pulsewidth', ['WIDTH_SR']),
    'DEL_FBK_IMUX': ('delay', ['FBK_IMUX']),
}
DELAY_ORDER = [n for _, (_, names) in DELAYS.items() for n in names]
# delays a family does not have (written as -1); the XC9536 has no local
# feedback either
NO_DELAY = {
    'xc9500xl': {'FBK_IMUX'},
    'xc9500': {'IMUX_PT_CE', 'IMUX_PT_SR', 'SETUP_CE_CLK', 'HOLD_CE_CLK', 'FBK_IMUX'},
}

PADS = {'NC': 'NC', 'GND': 'GND', 'VCCINT': 'VCCINT', 'TDI': 'TDI', 'TMS': 'TMS',
        'TCK': 'TCK', 'TDO': 'TDO'}

# per family: C name of the table, rows per block, block inputs
FAMILIES = {
    'xc9500xl': {'n_rows': 108, 'n_imux': 54},
    'xc9500': {'n_rows': 72, 'n_imux': 36},
}


class DbError(Exception):
    pass


def fail(message):
    raise DbError(message)


def mc_index(name):
    """C0B3MC12 -> 3 * 18 + 12"""
    m = re.fullmatch(r'C0B(\d+)MC(\d+)', name)
    if not m or int(m.group(2)) >= 18:
        fail(f'bad macrocell name {name}')
    return int(m.group(1)) * 18 + int(m.group(2))


def parse_bit(text, block=False):
    """R0.F12.B3 -> (12, 3); with block, R5.F12.B3 -> (5, 12, 3)"""
    m = re.fullmatch(r'R(\d+)\.F(\d+)\.B(\d+)', text)
    if not m or (not block and m.group(1) != '0'):
        fail(f'bad bit {text}')
    if block:
        return int(m.group(1)), int(m.group(2)), int(m.group(3))
    return int(m.group(2)), int(m.group(3))


def parse_tile(lines, i, block=False):
    """Items of a bstile block from line i (after the opening line) up to
    its closing brace. Returns (items, next line)."""
    items = {}
    item = None
    while True:
        line = lines[i]
        i += 1
        stripped = line.strip()
        if stripped == '}':
            return items, i
        m = re.fullmatch(r'(\S+): (.*)', stripped)
        if m and not re.fullmatch(r'[01]+', m.group(1)):
            name, rest = m.groups()
            words = rest.split()
            invert = None
            if 'inv' in words:
                k = words.index('inv')
                invert = words[k + 1]
                words = words[:k]
            item = {'bits': [parse_bit(w, block) for w in words], 'invert': invert, 'values': []}
            if name in items:
                fail(f'duplicate item {name}')
            items[name] = item
            continue
        m = re.fullmatch(r'([01]+): (\S+)', stripped)
        if m and item is not None:
            if len(m.group(1)) != len(item['bits']):
                fail(f'value width differs from field width: {stripped}')
            item['values'].append((int(m.group(1), 2), m.group(2)))
            continue
        fail(f'unexpected line in tile: {line!r}')


def parse(text):
    lines = text.split('\n')
    db = {'chips': {}, 'bonds': {}, 'devices': {}, 'tiles': {}, 'speeds': {}}
    i = 0
    comment = ''
    while i < len(lines):
        line = lines[i]
        i += 1
        if line.startswith('//'):
            comment = line[2:].strip()
            continue
        if not line.strip():
            continue
        above, comment = comment, ''
        m = re.fullmatch(r'chip (\S+) \{', line)
        if m:
            chip = {'io': {}, 'special': {}}
            while True:
                line = lines[i]
                i += 1
                s = line.strip().rstrip(';')
                if s == '}':
                    break
                if not s:
                    continue
                if s == 'bstile IMUX_BITS {':
                    chip['imux'], i = parse_tile(lines, i)
                    continue
                if s == 'bstile UIM_IBUF_BITS {':
                    chip['ibuf'], i = parse_tile(lines, i, block=True)
                    continue
                if s.startswith('bstile '):
                    fail(f'unknown chip tile {s}')
                words = s.split()
                if words[0] in ('kind', 'idcode', 'blocks', 'banks', 'tdo_bank',
                                'program_time', 'erase_time'):
                    chip[words[0]] = words[1]
                elif words[0] == 'io' and words[2] == '=':
                    chip['io'][mc_index(words[1])] = int(words[3].replace('BANK', ''))
                elif words[0] == 'io_special' and words[2] == '=':
                    chip['special'][words[1]] = mc_index(words[3])
                else:
                    fail(f'unknown chip line {line!r}')
            db['chips'][m.group(1)] = chip
            continue
        m = re.fullmatch(r'bond (\S+) \{', line)
        if m:
            bond = {'pins': [], 'override': {}}
            while True:
                s = lines[i].strip().rstrip(';')
                i += 1
                if s == '}':
                    break
                words = s.split()
                if words[0] == 'pin' and words[2] == '=':
                    bond['pins'].append((words[1], words[3]))
                elif words[0] == 'io_special_override' and words[2] == '=':
                    bond['override'][words[1]] = mc_index(words[3])
                else:
                    fail(f'unknown bond line {s!r}')
            db['bonds'][m.group(1)] = bond
            continue
        m = re.fullmatch(r'speed (\S+) \{', line)
        if m:
            # the comment above names the parts and grades: "xc9536xl--5 ..."
            grades = {}
            for word in above.split():
                g = re.fullmatch(r'(x[ac]\w+)--(\d+)', word)
                if not g:
                    fail(f'speed {m.group(1)}: bad part {word!r}')
                grades[g.group(1)] = int(g.group(2))
            values = {}
            while lines[i].strip() != '}':
                words = lines[i].split()
                i += 1
                if not words:
                    continue
                if len(words) < 4 or words[1] != ':' or words[0] not in DELAYS:
                    fail(f'unknown speed line {lines[i - 1]!r}')
                kinds, names = DELAYS[words[0]]
                kinds = kinds.split()
                if words[2::2] != kinds or len(words) != 2 + 2 * len(kinds):
                    fail(f'speed {m.group(1)}: {words[0]} is not {" ".join(kinds)}')
                for name, v in zip(names, words[3::2]):
                    ps = re.fullmatch(r'(\d+)ps', v)
                    if not ps:
                        fail(f'speed {m.group(1)}: {words[0]} value {v}')
                    values[name] = int(ps.group(1))
            i += 1
            db['speeds'][m.group(1)] = {'grades': grades, 'values': values}
            continue
        m = re.fullmatch(r'device (\S+) \{', line)
        if m:
            device = {'bonds': {}, 'speeds': []}
            while True:
                s = lines[i].strip().rstrip(';')
                i += 1
                if s == '}':
                    break
                words = s.split()
                if words[0] == 'chip':
                    device['chip'] = words[1]
                elif words[0] == 'bond' and words[2] == '=':
                    device['bonds'][words[1]] = words[3]
                elif words[0] == 'speed':
                    device['speeds'].append(words[1])
                else:
                    fail(f'unknown device line {s!r}')
            db['devices'][m.group(1)] = device
            continue
        m = re.fullmatch(r'bstile (\S+) \{', line)
        if m:
            db['tiles'][m.group(1)], i = parse_tile(lines, i)
            continue
        fail(f'unknown line {line!r}')
    kinds = {chip.get('kind') for chip in db['chips'].values()}
    if len(kinds) != 1 or not kinds <= set(FAMILIES):
        fail(f'chip kinds {sorted(k or "?" for k in kinds)}')
    db['kind'] = kinds.pop()
    return db


def pin_key(name):
    """Pin order of a package: P<n> by number, balls by row letters, then
    column number."""
    m = re.fullmatch(r'([A-Z]+)(\d+)', name)
    if not m:
        fail(f'bad pin name {name}')
    return (len(m.group(1)), m.group(1), int(m.group(2)))


def value_name(meaning):
    return VALUE_ALIASES.get(meaning, meaning)


def c_field(item, mc_tile, name, erased_ones):
    bits = item['bits']
    if len(bits) > 32:
        fail(f'{name}: too many bits')
    rows = ', '.join(str(r) for r, _ in bits)
    tbits = ', '.join(str(b) for _, b in bits)
    if mc_tile and any(b for _, b in bits):
        fail(f'{name}: macrocell field with a tile bit')
    full = (1 << len(bits)) - 1
    invert = 0
    if item['invert'] is not None:
        if len(item['invert']) != len(bits):
            fail(f'{name}: invert mask width')
        invert = int(item['invert'], 2)
    if erased_ones:
        # value 0 = the erased fuses, which read 1
        if item['values']:
            if invert:
                fail(f'{name}: multiplexer field with an inversion')
            invert = full
        elif invert != full:
            fail(f'{name}: a field whose erased fuses are not its value 0')
    choices = []
    for value, meaning in item['values']:
        meaning = value_name(meaning)
        if meaning not in VALUES:
            fail(f'{name}: unknown value {meaning}')
        choices.append(f'{{{value ^ (full if erased_ones else 0)}, XC95_V_{meaning}}}')
    if len(choices) > 8:
        fail(f'{name}: too many choices')
    return (f'{{{len(bits)}, {{{rows}}}, {{{tbits}}}, 0x{invert:x}u, {len(choices)}, '
            f'{{{", ".join(choices) or "{0, 0}"}}}}}')


def layout(db, tile, fields, mc_tile, variant=None):
    items = db['tiles'][tile]
    unknown = set(items) - set(fields)
    if unknown:
        fail(f'{tile}: unknown items {", ".join(sorted(unknown))}')
    out = []
    erased_ones = db['kind'] == 'xc9500'
    for key, member in fields.items():
        if isinstance(member, tuple):
            if member[0] != variant:
                continue
            member = member[1]
        if key not in items:
            fail(f'{tile}: missing item {key}')
        out.append(f'        .{member} = {c_field(items[key], mc_tile, key, erased_ones)},')
    return out


def family_tables(db):
    """[(C name, variant, line list)] of the family descriptions"""
    kind = db['kind']
    if set(db['tiles']) != {'MC_BITS', 'BLOCK_BITS', 'GLOBAL_BITS'}:
        fail(f'unknown tiles {sorted(db["tiles"])}')
    variants = [('xc95_family_xl', None)] if kind == 'xc9500xl' else \
        [('xc95_family_xc9500', 'large'), ('xc95_family_xc9500_goe2', 'small')]
    tables = []
    for cname, variant in variants:
        out = []
        w = out.append
        w(f'const Xc95FamilyDesc {cname} = {{')
        w(f'    .id = XC95_FAMILY_{kind.upper()},')
        w(f'    .name = "{kind}",')
        w(f'    .n_rows = {FAMILIES[kind]["n_rows"]},')
        w(f'    .n_imux = {FAMILIES[kind]["n_imux"]},')
        w('    .mc = {')
        out.extend(layout(db, 'MC_BITS', MC_FIELDS[kind], True))
        w('    },')
        w('    .block = {')
        out.extend(layout(db, 'BLOCK_BITS', BLOCK_FIELDS[kind], False))
        w('    },')
        w('    .global = {')
        out.extend(layout(db, 'GLOBAL_BITS', GLOBAL_FIELDS[kind], False, variant))
        w('    },')
        w('};')
        w('')
        tables.append((cname, variant, out))
    return tables


def imux_choice(name, chip, n_mcs, value, source):
    if source == 'NONE':
        return f'{{{value}, XC95_SRC_NONE, 0}}'
    if source == 'UIM':
        return f'{{{value}, XC95_SRC_UIM, 0}}'
    m = re.fullmatch(r'FBK_MC(\d+)', source)
    if m:
        if int(m.group(1)) >= 18:
            fail(f'{name}: block input source {source}')
        return f'{{{value}, XC95_SRC_FBK, {int(m.group(1))}}}'
    m = re.fullmatch(r'(IOB|MC)_(C0B\d+MC\d+)', source)
    if not m:
        fail(f'{name}: block input source {source}')
    mc = mc_index(m.group(2))
    if mc >= n_mcs or (m.group(1) == 'IOB' and mc not in chip['io']):
        fail(f'{name}: block input source {source} does not exist')
    return f'{{{value}, XC95_SRC_{m.group(1)}, {mc}}}'


def device_tables(db, w, devices):
    kind = db['kind']
    n_imux = FAMILIES[kind]['n_imux']
    erased_ones = kind == 'xc9500'
    for name, device in db['devices'].items():
        if not name.startswith('xc'):
            continue        # the automotive parts are the same chips
        devices.append((db, name, device))
        chip = db['chips'][device['chip']]
        n_fbs = int(chip['blocks'])
        n_mcs = n_fbs * 18
        w(f'/* {name}: {n_fbs} function blocks */')
        w(f'static const int8_t iob_bank_{name}[{n_mcs}] = {{')
        banks = [str(chip['io'].get(mc, -1)) for mc in range(n_mcs)]
        for k in range(0, n_mcs, 18):
            w('    ' + ', '.join(banks[k:k + 18]) + ',')
        w('};')
        w('')
        imux = chip['imux']
        if set(imux) != {f'IM[{j}].MUX' for j in range(n_imux)}:
            fail(f'{name}: block inputs are not IM[0..{n_imux - 1}]')
        for j in range(n_imux):
            item = imux[f'IM[{j}].MUX']
            full = (1 << len(item['bits'])) - 1 if erased_ones else 0
            choices = [imux_choice(name, chip, n_mcs, value ^ full, source)
                       for value, source in sorted(item['values'], key=lambda v: v[0] ^ full)]
            if erased_ones and dict((v, s) for v, s in item['values']).get(full) != 'NONE':
                fail(f'{name}: IM[{j}] erased is not NONE')
            w(f'static const Xc95ImuxChoice imux_{name}_{j}[{len(choices)}] = {{')
            for k in range(0, len(choices), 6):
                w('    ' + ', '.join(choices[k:k + 6]) + ',')
            w('};')
        w(f'static const Xc95Imux imux_{name}[{n_imux}] = {{')
        for j in range(n_imux):
            item = imux[f'IM[{j}].MUX']
            rows = {r for r, _ in item['bits']}
            if len(rows) != 1 or len(item['bits']) > 9:
                fail(f'{name}: IM[{j}] fuses')
            bits = ', '.join(str(b) for _, b in item['bits'])
            full = (1 << len(item['bits'])) - 1 if erased_ones else 0
            w(f'    {{{rows.pop()}, {len(item["bits"])}, {{{bits}}}, 0x{full:x}u, '
              f'{len(item["values"])}, imux_{name}_{j}}},')
        w('};')
        w('')
        if 'ibuf' in chip:
            entries = []
            for key, item in sorted(chip['ibuf'].items()):
                m = re.fullmatch(r'FB\[B(\d+)\]\.MC\[MC(\d+)\]\.IBUF_UIM_ENABLE\.([01])', key)
                if not m or len(item['bits']) != 1 or item['invert'] != '1' or item['values']:
                    fail(f'{name}: input buffer item {key}')
                mc = int(m.group(1)) * 18 + int(m.group(2))
                if mc not in chip['io']:
                    fail(f'{name}: input buffer item {key} of a macrocell without a pad')
                fb, row, bit = item['bits'][0]
                if fb >= n_fbs:
                    fail(f'{name}: input buffer item {key} outside the device')
                entries.append((mc, int(m.group(3)), fb, row, bit))
            entries.sort()
            if [(mc, c) for mc, c, _, _, _ in entries] != \
                    [(mc, c) for mc in sorted(chip['io']) for c in (0, 1)]:
                fail(f'{name}: input buffer fuses are not two per pad')
            w(f'/* {name}: two input buffer fuses per pad (macrocell, copy, block, row, tile bit) */')
            w(f'static const Xc95IbufFuse ibuf_{name}[{len(entries)}] = {{')
            for k in range(0, len(entries), 5):
                w('    ' + ', '.join('{%d, %d, %d, %d, %d}' % e for e in entries[k:k + 5]) + ',')
            w('};')
            w('')
        packages = []
        for pkg, bond_id in sorted(device['bonds'].items()):
            bond = db['bonds'][bond_id]
            pins = sorted(bond['pins'], key=lambda p: pin_key(p[0]))
            balls = not all(re.fullmatch(r'P\d+', p) for p, _ in pins)
            if not balls and [p for p, _ in pins] != [f'P{n}' for n in range(1, len(pins) + 1)]:
                fail(f'{name}-{pkg}: pin numbers are not 1..{len(pins)}')
            special = dict(chip['special'])
            special.update(bond['override'])
            pin_of_mc = {}
            jtag = {}
            rows = []
            for k, (pin, pad) in enumerate(pins, 1):
                if pad.startswith('IOB_'):
                    mc = mc_index(pad[4:])
                    if mc not in chip['io']:
                        fail(f'{name}-{pkg}: {pin} bonds a macrocell without a pad')
                    if mc in pin_of_mc:
                        fail(f'{name}-{pkg}: macrocell bonded twice')
                    pin_of_mc[mc] = k
                    rows.append(f'{{"{pin}", XC95_PAD_IOB, {chip["io"][mc]}, {mc}}}')
                elif pad.startswith('VCCIO'):
                    rows.append(f'{{"{pin}", XC95_PAD_VCCIO, {int(pad[5:])}, -1}}')
                elif pad in PADS:
                    if pad in ('TDI', 'TMS', 'TCK', 'TDO'):
                        jtag[pad] = k
                    rows.append(f'{{"{pin}", XC95_PAD_{PADS[pad]}, 0, -1}}')
                else:
                    fail(f'{name}-{pkg}: pad {pad}')
            if set(jtag) != {'TDI', 'TMS', 'TCK', 'TDO'}:
                fail(f'{name}-{pkg}: JTAG pins')
            cname = f'{name}_{pkg}'
            w(f'static const Xc95Pin pins_{cname}[{len(pins)}] = {{')
            for k in range(0, len(rows), 4):
                w('    ' + ', '.join(rows[k:k + 4]) + ',')
            w('};')

            def pin(key):
                return pin_of_mc.get(special[key], 0) if key in special else 0
            gclk = ', '.join(str(pin(f'GCLK{k}')) for k in range(3))
            goe = ', '.join(str(pin(f'GOE{k}')) for k in range(4))
            packages.append(
                f'    {{"{pkg}", {len(pins)}, {int(balls)}, pins_{cname}, {{{gclk}}}, '
                f'{{{goe}}}, {pin("GSR")}, '
                f'{{{jtag["TDI"]}, {jtag["TMS"]}, {jtag["TCK"]}, {jtag["TDO"]}}}}},')
        w(f'static const Xc95Package packages_{name}[{len(packages)}] = {{')
        for p in packages:
            w(p)
        w('};')
        w('')
        speeds = []
        for speed in device['speeds']:
            block = db['speeds'].get(speed)
            if not block or name not in block['grades']:
                fail(f'{name}: speed {speed} has no grade for it')
            missing = set(DELAY_ORDER) - set(block['values'])
            # the XC9536 has no local feedback
            expected = NO_DELAY[kind] if kind == 'xc9500xl' or name == 'xc9536' else \
                NO_DELAY[kind] - {'FBK_IMUX'}
            if missing != expected:
                fail(f'speed {speed}: missing {sorted(missing)}, not {sorted(expected)}')
            values = dict(block['values'])
            if 'IMUX_PT_SR' not in values:
                # The XC9500 has no delay of its own for a set or reset
                # term, and needs none: such a term is an ordinary product
                # term led to the register and has the delay of a term into
                # the sum, IMUX_D_HP or IMUX_D_LP by its power setting, in
                # every part and grade (xc95_timing_sr_term reads it so).
                # The high-performance delay stands here, which is also what
                # the set/reset term of the XC9500XL takes.
                values['IMUX_PT_SR'] = values['IMUX_D_HP']
            speeds.append((block['grades'][name], speed, values))
        speeds.sort()
        w(f'/* {name}: speed grades {", ".join("-%d" % g for g, _, _ in speeds)}, in ps: '
          f'{", ".join(DELAY_ORDER)}; -1: none */')
        w(f'static const Xc95Speed speeds_{name}[{len(speeds)}] = {{')
        for grade, speed, values in speeds:
            v = [str(values.get(n, -1)) for n in DELAY_ORDER]
            w(f'    {{{grade}, {{')
            for k in range(0, len(v), 9):
                w('        ' + ', '.join(v[k:k + 9]) + ',')
            w('    }},')
        w('};')
        w('')


def device_entry(db, name, device):
    kind = db['kind']
    chip = db['chips'][device['chip']]
    n_fbs = int(chip['blocks'])
    sp = chip['special']
    unknown = set(sp) - {'GCLK0', 'GCLK1', 'GCLK2', 'GOE0', 'GOE1', 'GOE2', 'GOE3', 'GSR'}
    if unknown:
        fail(f'{name}: special pads {unknown}')
    n_goe = sum(1 for k in range(4) if f'GOE{k}' in sp)
    if kind == 'xc9500xl':
        family, n_fuses = 'xc95_family_xl', 108 * 108 * n_fbs
    else:
        if n_goe not in (2, 4):
            fail(f'{name}: {n_goe} GOE pins')
        family = 'xc95_family_xc9500' if n_goe == 4 else 'xc95_family_xc9500_goe2'
        # per block 72 rows of 108 fuses and a wired-AND area of 18 rows
        # of 36 fuses for each block
        n_fuses = n_fbs * (72 * 108 + n_fbs * 18 * 36)
    gclk = ', '.join(str(sp[f'GCLK{k}']) for k in range(3))
    goe = ', '.join(str(sp.get(f'GOE{k}', -1)) for k in range(4))
    ibuf = (f'ibuf_{name}, {2 * len(chip["io"])}') if 'ibuf' in chip else 'NULL, 0'
    return (f'    {{"{name}", &{family}, {chip["idcode"]}u, {n_fbs}, {n_fuses}, '
            f'{n_goe}, {{{gclk}}}, {{{goe}}}, {sp["GSR"]}, iob_bank_{name}, imux_{name}, '
            f'packages_{name}, {len(device["bonds"])}, speeds_{name}, {len(device["speeds"])}, '
            f'{ibuf}}},')


def generate(dbs, source_names):
    out = []
    w = out.append
    w('/* SPDX-License-Identifier: BSD-2-Clause AND 0BSD')
    w(' *')
    w(' * xc95_tables.c - XC9500XL and XC9500 device tables. Generated by')
    w(' * tools/xc95_tables.py from')
    w(f' * {" and ".join(source_names)};')
    w(' * do not edit.')
    w(' *')
    w(' * The data are taken from the XC9500XL and XC9500 databases of Project')
    w(' * Combine (https://codeberg.org/prjunnamed/prjcombine), commit')
    w(f' * {PRJCOMBINE_COMMIT},')
    w(' * Copyright (C) Project Combine contributors, distributed under the')
    w(' * 0-clause BSD license (third_party/prjcombine/LICENSE-0BSD.txt).')
    w(' * See src/xc95fit/xc95_dev.h for the meaning of the tables.')
    w(' */')
    w('#include "xc95_dev.h"')
    w('')
    kinds = [db['kind'] for db in dbs]
    if sorted(kinds) != sorted(set(kinds)):
        fail('a family is given twice')
    for db in dbs:
        for _, _, lines in family_tables(db):
            out.extend(lines)
    devices = []
    for db in dbs:
        device_tables(db, w, devices)
    w(f'const Xc95Device xc95_devices[{len(devices)}] = {{')
    for db, name, device in devices:
        w(device_entry(db, name, device))
    w('};')
    w('')
    w(f'const int xc95_n_devices = {len(devices)};')
    return '\n'.join(out) + '\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('database', nargs='+')
    parser.add_argument('-o', '--output', required=True)
    args = parser.parse_args()
    dbs, sources = [], []
    for path in args.database:
        with open(path, encoding='utf-8') as f:
            text = f.read()
        try:
            dbs.append(parse(text))
        except DbError as e:
            sys.exit(f'{path}: {e}')
        sources.append('third_party/prjcombine/' + path.replace('\\', '/').split('/')[-1])
    try:
        result = generate(dbs, sources)
    except DbError as e:
        sys.exit(f'{e}')
    with open(args.output, 'w', encoding='utf-8', newline='\n') as f:
        f.write(result)


if __name__ == '__main__':
    main()
