#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Write the XC9500XL device tables (src/xc95fit/xc95_tables.c).

The input is the XC9500XL database of Project Combine in its text form,
third_party/prjcombine/xc9500xl.txt (see third_party/prjcombine/README.lincupl.md):

    python3 tools/xc95_tables.py third_party/prjcombine/xc9500xl.txt \\
        -o src/xc95fit/xc95_tables.c

The layout of the C tables is described in src/xc95fit/xc95_dev.h. The
script only reads the database; it fails on any item it does not know, so
that a changed database is not turned into wrong tables silently.
"""
import argparse
import re
import sys

PRJCOMBINE_COMMIT = '57daaa0e381de7b306f54be8458adb44eab7394b'

VALUES = ['NONE', 'PT', 'PT2', 'PT3', 'FCLK0', 'FCLK1', 'FCLK2',
          'FOE0', 'FOE1', 'FOE2', 'FOE3', 'FSR', 'SUM', 'EXPORT', 'SPECIAL',
          'UP', 'DOWN', 'COMB', 'FF', 'DFF', 'TFF', 'FAST', 'SLOW', 'FLOAT', 'KEEPER']

# database item -> C member of the layout structures
MC_FIELDS = {
    'SUM_HP': 'sum_hp', 'INV': 'inv',
    'IMPORT_UP_ALLOC': 'import_up_alloc', 'IMPORT_DOWN_ALLOC': 'import_down_alloc',
    'EXPORT_CHAIN_DIR': 'export_chain_dir', 'CLK_MUX': 'clk_mux', 'CLK_INV': 'clk_inv',
    'CE_MUX': 'ce_mux', 'RST_MUX': 'rst_mux', 'SET_MUX': 'set_mux',
    'REG_MODE': 'reg_mode', 'REG_INIT': 'reg_init', 'OUT_MUX': 'out_mux',
    'OE_MUX': 'oe_mux', 'OE_INV': 'oe_inv', 'IOB_GND': 'iob_gnd', 'IOB_SLEW': 'iob_slew',
}
for _k in range(5):
    MC_FIELDS[f'PT[{_k}].ALLOC'] = f'pt_alloc[{_k}]'
    MC_FIELDS[f'PT[{_k}].HP'] = f'pt_hp[{_k}]'
BLOCK_FIELDS = {
    'ENABLE': 'enable', 'EXPORT_ENABLE': 'export_enable',
    'PULLUP_DISABLE': 'pullup_disable', 'READ_PROT': 'read_prot', 'WRITE_PROT': 'write_prot',
}
GLOBAL_FIELDS = {
    'FSR_INV': 'fsr_inv', 'TERM_MODE': 'term_mode', 'USERCODE': 'usercode',
    'FCLK0_ENABLE': 'fclk_enable[0]', 'FCLK1_ENABLE': 'fclk_enable[1]',
    'FCLK2_ENABLE': 'fclk_enable[2]', 'FOE0_ENABLE': 'foe_enable[0]',
    'FOE1_ENABLE': 'foe_enable[1]', 'FOE2_ENABLE': 'foe_enable[2]',
    'FOE3_ENABLE': 'foe_enable[3]',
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
}
DELAY_ORDER = [n for _, (_, names) in DELAYS.items() for n in names]

PADS = {'NC': 'NC', 'GND': 'GND', 'VCCINT': 'VCCINT', 'TDI': 'TDI', 'TMS': 'TMS',
        'TCK': 'TCK', 'TDO': 'TDO'}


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


def parse_bit(text):
    m = re.fullmatch(r'R0\.F(\d+)\.B(\d+)', text)
    if not m:
        fail(f'bad bit {text}')
    return int(m.group(1)), int(m.group(2))


def parse_tile(lines, i):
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
            item = {'bits': [parse_bit(w) for w in words], 'invert': invert, 'values': []}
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
            if set(values) != set(DELAY_ORDER):
                fail(f'speed {m.group(1)}: missing {sorted(set(DELAY_ORDER) - set(values))}')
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
    return db


def pin_key(name):
    """Pin order of a package: P<n> by number, balls by row letters, then
    column number."""
    m = re.fullmatch(r'([A-Z]+)(\d+)', name)
    if not m:
        fail(f'bad pin name {name}')
    return (len(m.group(1)), m.group(1), int(m.group(2)))


def c_field(item, mc_tile, name):
    bits = item['bits']
    if len(bits) > 32:
        fail(f'{name}: too many bits')
    rows = ', '.join(str(r) for r, _ in bits)
    tbits = ', '.join(str(b) for _, b in bits)
    if mc_tile and any(b for _, b in bits):
        fail(f'{name}: macrocell field with a tile bit')
    invert = 0
    if item['invert'] is not None:
        if len(item['invert']) != len(bits):
            fail(f'{name}: invert mask width')
        invert = int(item['invert'], 2)
    choices = []
    for value, meaning in item['values']:
        if meaning not in VALUES:
            fail(f'{name}: unknown value {meaning}')
        choices.append(f'{{{value}, XC95_V_{meaning}}}')
    if len(choices) > 8:
        fail(f'{name}: too many choices')
    return (f'{{{len(bits)}, {{{rows}}}, {{{tbits}}}, 0x{invert:x}u, {len(choices)}, '
            f'{{{", ".join(choices) or "{0, 0}"}}}}}')


def layout(db, tile, fields, mc_tile):
    items = db['tiles'][tile]
    unknown = set(items) - set(fields)
    if unknown:
        fail(f'{tile}: unknown items {", ".join(sorted(unknown))}')
    out = []
    for key, member in fields.items():
        if key not in items:
            fail(f'{tile}: missing item {key}')
        out.append(f'        .{member} = {c_field(items[key], mc_tile, key)},')
    return out


def generate(db, source_name):
    out = []
    w = out.append
    w('/* SPDX-License-Identifier: BSD-2-Clause AND 0BSD')
    w(' *')
    w(' * xc95_tables.c - XC9500XL device tables. Generated by tools/xc95_tables.py')
    w(f' * from {source_name}; do not edit.')
    w(' *')
    w(' * The data are taken from the XC9500XL database of Project Combine')
    w(' * (https://codeberg.org/prjunnamed/prjcombine), commit')
    w(f' * {PRJCOMBINE_COMMIT},')
    w(' * Copyright (C) Project Combine contributors, distributed under the')
    w(' * 0-clause BSD license (third_party/prjcombine/LICENSE-0BSD.txt).')
    w(' * See src/xc95fit/xc95_dev.h for the meaning of the tables.')
    w(' */')
    w('#include "xc95_dev.h"')
    w('')
    if set(db['tiles']) != {'MC_BITS', 'BLOCK_BITS', 'GLOBAL_BITS'}:
        fail(f'unknown tiles {sorted(db["tiles"])}')
    w('const Xc95FamilyDesc xc95_family_xl = {')
    w('    .id = XC95_FAMILY_XC9500XL,')
    w('    .name = "xc9500xl",')
    w('    .n_rows = 108,')
    w('    .n_imux = 54,')
    w('    .mc = {')
    out.extend(layout(db, 'MC_BITS', MC_FIELDS, True))
    w('    },')
    w('    .block = {')
    out.extend(layout(db, 'BLOCK_BITS', BLOCK_FIELDS, False))
    w('    },')
    w('    .global = {')
    out.extend(layout(db, 'GLOBAL_BITS', GLOBAL_FIELDS, False))
    w('    },')
    w('};')
    w('')

    devices = []
    for name, device in db['devices'].items():
        if not name.startswith('xc'):
            continue        # the automotive parts are the same chips
        devices.append((name, device))
    for name, device in devices:
        chip = db['chips'][device['chip']]
        if chip['kind'] != 'xc9500xl':
            fail(f'{name}: kind {chip["kind"]}')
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
        if set(imux) != {f'IM[{j}].MUX' for j in range(54)}:
            fail(f'{name}: block inputs are not IM[0..53]')
        for j in range(54):
            item = imux[f'IM[{j}].MUX']
            choices = []
            for value, source in sorted(item['values']):
                if source == 'NONE':
                    choices.append(f'{{{value}, XC95_SRC_NONE, 0}}')
                    continue
                m = re.fullmatch(r'(IOB|MC)_(C0B\d+MC\d+)', source)
                if not m:
                    fail(f'{name}: block input source {source}')
                mc = mc_index(m.group(2))
                if mc >= n_mcs or (m.group(1) == 'IOB' and mc not in chip['io']):
                    fail(f'{name}: block input source {source} does not exist')
                choices.append(f'{{{value}, XC95_SRC_{m.group(1)}, {mc}}}')
            w(f'static const Xc95ImuxChoice imux_{name}_{j}[{len(choices)}] = {{')
            for k in range(0, len(choices), 6):
                w('    ' + ', '.join(choices[k:k + 6]) + ',')
            w('};')
        w(f'static const Xc95Imux imux_{name}[54] = {{')
        for j in range(54):
            item = imux[f'IM[{j}].MUX']
            rows = {r for r, _ in item['bits']}
            if len(rows) != 1 or len(item['bits']) > 9:
                fail(f'{name}: IM[{j}] fuses')
            bits = ', '.join(str(b) for _, b in item['bits'])
            w(f'    {{{rows.pop()}, {len(item["bits"])}, {{{bits}}}, '
              f'{len(item["values"])}, imux_{name}_{j}}},')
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
        out.extend(packages)
        w('};')
        w('')
        speeds = []
        for speed in device['speeds']:
            block = db['speeds'].get(speed)
            if not block or name not in block['grades']:
                fail(f'{name}: speed {speed} has no grade for it')
            speeds.append((block['grades'][name], speed, block['values']))
        speeds.sort()
        w(f'/* {name}: speed grades {", ".join("-%d" % g for g, _, _ in speeds)}, in ps: '
          f'{", ".join(DELAY_ORDER)} */')
        w(f'static const Xc95Speed speeds_{name}[{len(speeds)}] = {{')
        for grade, speed, values in speeds:
            v = [str(values[n]) for n in DELAY_ORDER]
            w(f'    {{{grade}, {{')
            for k in range(0, len(v), 9):
                w('        ' + ', '.join(v[k:k + 9]) + ',')
            w('    }},')
        w('};')
        w('')
    w(f'const Xc95Device xc95_devices[{len(devices)}] = {{')
    for name, device in devices:
        chip = db['chips'][device['chip']]
        n_fbs = int(chip['blocks'])
        sp = chip['special']
        unknown = set(sp) - {'GCLK0', 'GCLK1', 'GCLK2', 'GOE0', 'GOE1', 'GOE2', 'GOE3', 'GSR'}
        if unknown:
            fail(f'{name}: special pads {unknown}')
        n_goe = sum(1 for k in range(4) if f'GOE{k}' in sp)
        gclk = ', '.join(str(sp[f'GCLK{k}']) for k in range(3))
        goe = ', '.join(str(sp.get(f'GOE{k}', -1)) for k in range(4))
        w(f'    {{"{name}", &xc95_family_xl, {chip["idcode"]}u, {n_fbs}, {108 * 108 * n_fbs}, '
          f'{n_goe}, {{{gclk}}}, {{{goe}}}, {sp["GSR"]}, iob_bank_{name}, imux_{name}, '
          f'packages_{name}, {len(device["bonds"])}, speeds_{name}, {len(device["speeds"])}}},')
    w('};')
    w('')
    w(f'const int xc95_n_devices = {len(devices)};')
    return '\n'.join(out) + '\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('database')
    parser.add_argument('-o', '--output', required=True)
    args = parser.parse_args()
    with open(args.database, encoding='utf-8') as f:
        text = f.read()
    try:
        db = parse(text)
        source = 'third_party/prjcombine/' + args.database.replace('\\', '/').split('/')[-1]
        result = generate(db, source)
    except DbError as e:
        sys.exit(f'{args.database}: {e}')
    with open(args.output, 'w', encoding='utf-8', newline='\n') as f:
        f.write(result)


if __name__ == '__main__':
    main()
