#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Generate the jed2pld PAL layouts from the compiled device library.

The compatibility decoder in src/sim/pld/pal.c reads the same library
entries as jedsim's JEDEC loader: the AND array of each output, its row
width and term count, the pin of every input column pair, the register,
enable and asynchronous control rows, the polarity fuse and the user
signature of the GAL20RA10. Only the historical presentation stays here:
the default labels of fixed pins, the pin that carries the equation of a
complementary pair, and the pins that own the unused rows of three ECL
parts.

usage: pld_layouts.py fusecraft.dl output.h
"""
from pathlib import Path
import sys

from devlang import catalog
from devlang.compare import records

# Part name, library entry. The order is the lookup order of pal.c.
PARTS = [
    ('GAL20RA10', 'g20ra10'), ('PAL1016P8', 'p1016p8'), ('PAL16C4', 'p1016c4'),
    ('PAL16P4', 'p1016p4'), ('PAL16PE8', 'p1016pe8'), ('PAL16RD8', 'p1016rd8'),
    ('PAL16RM4', 'p1016rm4'),
] + [('PAL' + name.upper(), 'p' + name) for name in '''
    10h8 10l8 10p8 12h10 12h6 12l10 12l6 12p10 12p6 14h4 14h8 14l4 14l8 14p4
    14p8 16c1 16h2 16h6 16h8 16l2 16l6 16l8 16p2 16p6 16p8 16r4 16r6 16r8
    16ra8 16rp4 16rp6 16rp8 18h4 18l4 18p4 20c1 20h10 20h2 20h8 20l10 20l2
    20l8 20p10 20p2 20p8 20r4 20r6 20r8 20ra10 20rp4 20rp6 20rp8 20x10 20x4
    20x8'''.split()]

# Macrocell modes of pal.c. Even modes are active low; one more is high.
REGISTERED, FIXED, FIXED_IO, COMPLEMENT, ASYNC, XOR, TRISTATE = 4, 6, 8, 10, 12, 16, 30

# Historical presentation, not hardware. The first pin of a complementary
# pair carries the equation. Rows that no library array uses belong to
# these pins in the standalone converter, or to none.
PRIMARY = {'PAL16C4': [25, 5, 22, 8], 'PAL16C1': [16], 'PAL20C1': [19]}
UNUSED_ROWS = {'PAL16RM4': [21, 4, 17, 8]}
PIN_LABELS = {
    'PAL16RD8': {1: 'MR', 9: 'CLK1', 16: 'CLK2'},
    'PAL16RM4': {1: 'MR', 9: 'CLK1', 16: 'CLK2', 13: 'CLK3'},
}
TYPE_LABELS = {'ground': 'GND', 'supply': 'VCC', 'negative_supply': 'VEE',
               'output_enable': '/OE', 'clock': 'CLK', 17: '/PL', 24: 'MR'}
LIMITS = dict(outputs=16, inputs=32, special=16)


def require(condition, message):
    if not condition:
        raise SystemExit(f'pld_layouts: {message}')


def fields(section, record):
    result = {}
    for f in catalog.FIELDS[section]:
        raw = bytes(record[f.offset:f.offset + f.width])
        if f.text:
            result[f.name] = raw.split(b'\0')[0].decode('latin1')
        else:
            value = int.from_bytes(raw, 'little')
            result[f.name] = f.names.get(value, value) if f.names else value
    return result


def entry(images, mnemonic):
    require(mnemonic in images, f'{mnemonic} is missing from the library')
    r = records(images[mnemonic])
    return (fields(3, r[3][0]), [fields(6, x) for x in r[6]], [fields(7, x) for x in r[7]])


def polarity(nodes, base, name):
    """The base mode, and the fuse and value that make the output active high."""
    fixed = [n['polarity'] for n in nodes if n['polarity'] in ('negative', 'positive')]
    programmable = [n for n in nodes if n['polarity'] == 'programmable_positive']
    if programmable:
        fuses = {n['first_row_fuse'] for n in programmable}
        require(len(fuses) == 1 and programmable[0]['row_width'] == 1,
                f'{name}: one polarity fuse per output')
        return base, fuses.pop(), programmable[0]['select_value']
    require(fixed, f'{name}: output without polarity')
    return base + (fixed[0] == 'positive'), -1, 0


def layout(part, images):
    attributes, pins, nodes = entry(images, part[1])
    name = part[0]
    arrays = {}
    for n in nodes:
        arrays.setdefault(n['array'], []).append(n)
    groups = []
    for number, members in arrays.items():
        heads = [n for n in members if n['function'] == 'array']
        require(len(heads) == 1, f'{name}: array {number} needs one array record')
        groups.append((heads[0], [n for n in members if n['function'] != 'array']))
    groups.sort(key=lambda g: g[0]['first_row_fuse'])
    width = groups[0][0]['row_width']
    require(all(g[0]['row_width'] == width for g in groups) and width % 2 == 0,
            f'{name}: unequal row widths')
    columns = []
    for pair in range(width // 2):
        found = sorted({p['pin'] for p in pins
                        if (p['true_column'], p['complement_column']) == (2 * pair, 2 * pair + 1)})
        require(len(found) == 1, f'{name}: column pair {pair} has pins {found}')
        columns.append(found[0])
    oe_pins = [p['pin'] for p in pins if p['compiler_type'] == 'output_enable']
    oe_pin = oe_pins[0] if oe_pins else 0

    outputs, row, owners = [], 0, list(UNUSED_ROWS.get(name, []))
    primary = list(PRIMARY.get(name, []))

    def unused_rows(count):
        nonlocal row
        while count > 0:
            pin = owners.pop(0) if owners else 0
            outputs.append(dict(pin=pin, terms=8, mode=COMPLEMENT, oe=0, fuse=-1, high=0))
            row, count = row + 8, count - 8

    i = 0
    while i < len(groups):
        head, members = groups[i]
        first = head['first_row_fuse'] // width
        require(head['first_row_fuse'] % width == 0 and first >= row, f'{name}: rows overlap')
        unused_rows(first - row)
        pin = head['pin']
        if not pin:
            # A sum shared by the pins of its nodes: complementary outputs.
            cells = [n for n in members if n['pin']]
            pinned = sorted({n['pin'] for n in cells})
            if len(pinned) == 1:
                base = FIXED_IO if pinned[0] in columns else FIXED
                mode, fuse, high = polarity(cells, base, name)
                outputs.append(dict(pin=pinned[0], terms=head['max_terms'], mode=mode, oe=0,
                                    fuse=fuse, high=high))
            else:
                require(len(pinned) == 2 and primary and primary[0] in pinned,
                        f'{name}: complementary pair {pinned} needs a primary pin')
                first_pin = primary.pop(0)
                for k, p in enumerate([first_pin] + [q for q in pinned if q != first_pin]):
                    mode, fuse, high = polarity([n for n in cells if n['pin'] == p], FIXED, name)
                    outputs.append(dict(pin=p, terms=head['max_terms'] if k == 0 else 0,
                                        mode=mode, oe=0, fuse=fuse, high=high))
            row += head['max_terms']
            i += 1
            continue
        # One output: its control rows, then the rows of its sum.
        cell = []
        while i < len(groups) and groups[i][0]['pin'] == pin:
            cell.append(groups[i])
            i += 1
        terms = sum(h['max_terms'] for h, _ in cell)
        functions = {n['function'] for _, ms in cell for n in ms}
        sums = [(h, ms) for h, ms in cell if h['polarity'] != 'control']
        require(len(sums) == 1, f'{name}: pin {pin} needs one sum')
        head, members = sums[0]
        if functions & {'ck', 'ar', 'ap'}:
            base, oe = ASYNC, 0
        elif 'oe' in functions:
            base, oe = TRISTATE, 0
        elif 'd' in functions:
            base, oe = (XOR if head['split_terms'] else REGISTERED), oe_pin
        else:
            base, oe = (FIXED_IO if pin in columns else FIXED), 0
        mode, fuse, high = polarity(members, base, name)
        outputs.append(dict(pin=pin, terms=terms, mode=mode, oe=oe, fuse=fuse, high=high))
        row += terms
    # Unprogrammed rows that complete the array, in whole groups of eight.
    unused_rows((attributes['count'] // width - row) // 8 * 8)
    require(not primary and not owners, f'{name}: unused presentation overrides')
    require(len(outputs) <= LIMITS['outputs'] and len(columns) <= LIMITS['inputs'],
            f'{name}: layout exceeds pal.c limits')

    labels = PIN_LABELS.get(name, {})
    supplies = [p['pin'] for p in pins if p['compiler_type'] == 'supply']
    ecl = any(p['compiler_type'] == 'negative_supply' for p in pins)
    special = []
    for p in sorted(pins, key=lambda p: p['pin']):
        kind = p['compiler_type']
        if p['pin'] in labels:
            label = labels[p['pin']]
        elif kind == 'supply' and ecl and p['pin'] != max(supplies):
            label = 'VCCO'
        elif kind in TYPE_LABELS:
            label = TYPE_LABELS[kind]
        else:
            continue
        if all(s[0] != p['pin'] for s in special):
            special.append((p['pin'], label))
    require(len(special) <= LIMITS['special'], f'{name}: too many fixed pins')
    ues = (attributes['first_fuse'], attributes['bits']) if attributes['bits'] else None
    require(not ues or ues[0] + ues[1] == attributes['count'], f'{name}: signature')
    return dict(name=name, pins=attributes['pins'], width=width, columns=columns,
                outputs=outputs, special=special, ues=ues)


def c_list(values):
    return '{' + ', '.join(str(v) for v in values) + '}'


def generate(library, out):
    images = {}
    for item in catalog.entries(library):
        images.setdefault(item['name'], item['image'])
    out.write('/* Generated by pld_layouts.py from fusecraft.dl. Do not edit. */\n')
    out.write('/* clang-format off */\nstatic const struct pal_device devices[] = {\n')
    for part in PARTS:
        d = layout(part, images)
        o = d['outputs']
        out.write('    {\n')
        out.write(f'        .name = "{d["name"]}", .pins = {d["pins"]}, .outputs = {len(o)}, '
                  f'.width = {d["width"]},\n')
        for key in ('pin', 'terms', 'mode', 'oe', 'fuse', 'high'):
            out.write(f'        .{key} = {c_list(x[key] for x in o)},\n')
        out.write(f'        .input = {c_list(d["columns"])},\n')
        if d['ues']:
            out.write(f'        .ues = {d["ues"][0]}, .ues_bits = {d["ues"][1]},\n')
        out.write(f'        .nspecial = {len(d["special"])},\n')
        out.write(f'        .special = {c_list(s[0] for s in d["special"])},\n')
        out.write('        .special_name = {' +
                  ', '.join(f'"{s[1]}"' for s in d['special']) + '},\n')
        out.write('    },\n')
    out.write('};\n/* clang-format on */\n')


if __name__ == '__main__':
    target = Path(sys.argv[2])
    temporary = target.with_suffix('.tmp')
    with temporary.open('w', encoding='ascii') as stream:
        generate(Path(sys.argv[1]).read_bytes(), stream)
    temporary.replace(target)
