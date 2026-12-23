#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Generate the jed2pld MAPL128 and MAPL144 layouts from fusecraft.dl.

The compatibility decoder in src/sim/pld/mapl.c reads the same library
entries as jedsim's JEDEC loader: the package pin count, the number of
buried nodes, the pin of every input column pair, the pin or node of
each macrocell in the order of its J fuse, the power, clock and
output enable pins that keep their default labels, the page and control
terms, and the D/J polarity, clock enable/K polarity and JK mode planes.

The library does not describe the rest of the configuration: its oemux
records give sixteen two-fuse selects from fuse 14649 on both parts (the
MAPL144 has 24 outputs), and the MAPL128 entry has no signature. mapl.c
keeps those planes; the generator checks that they and the planes above
fill each map exactly.

usage: mapl_layouts.py fusecraft.dl mapl_layouts.h
"""
from pathlib import Path
import sys

from devlang import catalog
from devlang.compare import records

ENTRIES = ['mapl128', 'mapl144']
COLUMNS, NODES, POWER = 29, 27, 4
PAGE_NODES, UES_BITS = 3, {'mapl128': 128, 'mapl144': 0}
OUTPUT_ENABLE = 13  # the compiler pin type of the MAPL output enable pin


def require(condition, message):
    if not condition:
        raise SystemExit(f'mapl_layouts: {message}')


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


def layout(image, name):
    r = records(image)
    attributes = fields(3, r[3][0])
    pins = [fields(6, x) for x in r[6]]
    nodes = [fields(7, x) for x in r[7]]
    package = attributes['pins']
    columns = []
    for pair in range(COLUMNS):
        found = sorted({p['pin'] for p in pins
                        if (p['true_column'], p['complement_column']) == (2 * pair, 2 * pair + 1)})
        require(len(found) == 1, f'{name}: column pair {pair} has pins {found}')
        columns.append(found[0])
    j, k, jk = {}, {}, {}
    for n in nodes:
        if n['function'] == 'j':
            j.setdefault(n['pin'], n['first_row_fuse'])
            jk.setdefault(n['pin'], n['config_first_fuse'])
        if n['function'] == 'k':
            k.setdefault(n['pin'], n['first_row_fuse'])
    order = sorted(j, key=j.get)
    require(len(order) == NODES and len(set(j.values())) == NODES, f'{name}: {len(order)} J fuses')
    # One fuse per macrocell in each plane, in the order of the J fuses.
    planes = [min(j.values()), min(k.values()), min(jk.values())]
    require(all(plane[p] == first + i for plane, first in zip((j, k, jk), planes)
                for i, p in enumerate(order)), f'{name}: configuration planes')
    # The page terms with their OR fuses, then the control terms: reset and
    # the three output enable terms.
    heads = [n for n in nodes if n['function'] == 'array']
    pages = [n for n in heads if n['or_width']]
    require(len(pages) == 1 and pages[0]['first_row_fuse'] == 0 and
            pages[0]['or_width'] == 2 * NODES, f'{name}: page array')
    width, terms = pages[0]['row_width'], pages[0]['max_terms']
    row = width + pages[0]['or_width']
    control = sorted(n['first_row_fuse'] for n in heads
                     if n['row_width'] == width and not n['or_width'])
    require(width == 2 * COLUMNS and control == [terms * row + i * width for i in range(4)],
            f'{name}: control terms')
    require(planes[0] == control[-1] + width and planes[1] == planes[0] + NODES and
            planes[2] == planes[1] + NODES, f'{name}: planes follow the control terms')
    buried = attributes['internal_nodes']
    require(all(n > package for n in order[:buried]) and all(n <= package for n in order[buried:]),
            f'{name}: the first {buried} macrocells are not the buried ones')

    def typed(kind):
        return sorted({p['pin'] for p in pins if p['compiler_type'] == kind and 0 < p['pin'] <= package})
    ground, supply, clock = typed('ground'), typed('supply'), typed('clock')
    enable = typed(OUTPUT_ENABLE)
    unconnected = [p for p in typed('not_connected') if p not in order]
    require(0 < len(ground) <= POWER and 0 < len(supply) <= POWER, f'{name}: power pins')
    require(clock == [1] and len(enable) == 1 and len(unconnected) <= 1, f'{name}: control pins')
    # Then the planes mapl.c keeps: the output enable plane of the nodes
    # after the page nodes, two select planes of the outputs and, on the
    # MAPL128, the signature.
    outputs = NODES - buried
    require(planes[2] + NODES + (NODES - PAGE_NODES) + 2 * outputs + UES_BITS[name] ==
            attributes['count'], f'{name}: the planes do not fill the map')
    return dict(count=attributes['count'], pins=package, buried=buried, enable=enable[0],
                terms=terms, row=row, width=width, control=control[0], planes=planes,
                columns=columns, nodes=order, ground=ground, supply=supply,
                unconnected=unconnected[0] if unconnected else 0)


def array(values, size):
    return '{' + ', '.join(map(str, values + [0] * (size - len(values)))) + '}'


def main():
    images = {}
    for item in catalog.entries(Path(sys.argv[1]).read_bytes()):
        images.setdefault(item['name'], item['image'])
    target = Path(sys.argv[2])
    temporary = target.with_suffix('.tmp')
    layouts = []
    for name in ENTRIES:
        require(name in images, f'{name} is missing from the library')
        layouts.append(layout(images[name], name))
    shared = ('terms', 'row', 'width', 'control', 'planes')
    require(all(m[key] == layouts[0][key] for m in layouts for key in shared),
            'the parts differ in their arrays or planes')
    m = layouts[0]
    with temporary.open('w', encoding='ascii') as out:
        out.write('/* Generated by mapl_layouts.py from fusecraft.dl. Do not edit. */\n'
                  'enum\n{\n'
                  f'    PAGE_TERMS    = {m["terms"]},\n'
                  f'    ROW           = {m["row"]},\n'
                  f'    AND           = {m["width"]},\n'
                  f'    CONTROL_TERMS = {m["control"]},\n'
                  f'    PLANE_0       = {m["planes"][0]},\n'
                  f'    PLANE_1       = {m["planes"][1]},\n'
                  f'    PLANE_2       = {m["planes"][2]},\n'
                  '};\n'
                  'static const struct mapl_layout {\n'
                  '    unsigned count;\n'
                  '    int pins, first_output, oe_pin, nc;\n'
                  f'    int columns[{COLUMNS}], nodes[{NODES}], gnd[{POWER}], vcc[{POWER}];\n'
                  '} mapl_layouts[2] = {\n')
        for m in layouts:
            out.write(f'    {{{m["count"]}, {m["pins"]}, {m["buried"]}, {m["enable"]}, {m["unconnected"]},\n'
                      f'     {array(m["columns"], COLUMNS)},\n'
                      f'     {array(m["nodes"], NODES)},\n'
                      f'     {array(m["ground"], POWER)}, {array(m["supply"], POWER)}}},\n')
        out.write('};\n')
    temporary.replace(target)


if __name__ == '__main__':
    main()
