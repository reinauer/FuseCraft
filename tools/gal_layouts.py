#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Generate the jed2pld GAL16V8, GAL20V8, 22V10 and GAL6001 layouts from fusecraft.dl.

The compatibility decoders in src/sim/pld/gal.c and v10.c read the same
library entries as jedsim's JEDEC loader. For the GAL16V8 and GAL20V8
each operating mode has its own entry: the pin of every input column pair
differs between the registered, simple and complex modes. For the 22V10
the arrays give the first row and the number of rows of each output,
its enable row included, after the asynchronous reset row. For the
GAL6001 the g6001 entry gives the pin or node of every input column pair,
the shared array, the output enable and reset terms, the configuration
fuses of the macrocells, the input mode fuses and the signature; the
g6001lcc entry must be its PLCC projection.

usage: gal_layouts.py fusecraft.dl v8.h v10.h g6001.h
"""
from pathlib import Path
import sys

from devlang import catalog
from devlang.compare import records

# The V8 modes of gal.c (V8_REGISTERED, V8_SMALL, V8_MEDIUM), by the
# library entry of the mode: the registered mode shares its columns with
# the root entry, the simple mode has eight plain sums and the complex
# mode an enable row in every output.
V8_MODES = ['ms', 'as', 'ma']
V10 = 'g22v10'
G6001 = 'g6001'
# The macrocells of gal.c: ten outputs on pins 14-23 (nodes 33-42 when they
# have no output enable term), then eight buried nodes 25-32. CUPL numbers
# the buried nodes in the opposite order (see cupl.c): its node N is node
# 57 - N here.
G6001_OUTPUTS, G6001_BURIED, G6001_SHARED = list(range(14, 24)), list(range(25, 33)), 64


def require(condition, message):
    if not condition:
        raise SystemExit(f'gal_layouts: {message}')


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


class Library:
    def __init__(self, data):
        self.images = {}
        for item in catalog.entries(data):
            self.images.setdefault(item['name'], item['image'])

    def entry(self, mnemonic):
        require(mnemonic in self.images, f'{mnemonic} is missing from the library')
        r = records(self.images[mnemonic])
        return [fields(6, x) for x in r[6]], [fields(7, x) for x in r[7]]

    def attributes(self, mnemonic):
        return fields(3, records(self.images[mnemonic])[3][0])


def columns(pins, count, name):
    result = []
    for pair in range(count):
        found = sorted({p['pin'] for p in pins
                        if (p['true_column'], p['complement_column']) == (2 * pair, 2 * pair + 1)})
        require(len(found) == 1, f'{name}: column pair {pair} has pins {found}')
        result.append(found[0])
    return result


def arrays(nodes):
    return sorted((n for n in nodes if n['function'] == 'array'),
                  key=lambda n: (n['first_row_fuse'], -n['max_terms']))


def v8(library, base, width, out):
    pins_per_mode = []
    for mode in V8_MODES:
        pins, nodes = library.entry(base + mode)
        cells = arrays(nodes)
        require(all(n['row_width'] == width for n in cells), f'{base}{mode}: row width')
        pins_per_mode.append(columns(pins, width // 2, base + mode))
        outputs = list(dict.fromkeys(n['pin'] for n in cells))
        require(len(outputs) == 8, f'{base}{mode}: eight outputs')
    pins, _ = library.entry(base)
    require(columns(pins, width // 2, base) == pins_per_mode[0],
            f'{base}: registered mode columns differ from the root entry')
    n = width // 2
    out.write(f'static const int columns{base[1:3]}[3][{n}] = {{\n')
    for row in pins_per_mode:
        out.write('    {' + ', '.join(map(str, row)) + '},\n')
    out.write('};\n')


def v10(library, out):
    pins, nodes = library.entry(V10)
    cells = arrays(nodes)
    width = cells[0]['row_width']
    require(all(n['row_width'] == width for n in cells) and width == 44, f'{V10}: row width')
    require(cells[0]['pin'] == 0 and cells[0]['max_terms'] == 1 and cells[0]['first_row_fuse'] == 0,
            f'{V10}: the first row is the asynchronous reset')
    first, count, outputs, row = [], [], [], 1
    for n in cells[1:]:
        if not n['pin']:
            require(n['max_terms'] == 1, f'{V10}: the last row is the synchronous preset')
            continue
        start = n['first_row_fuse'] // width
        if not outputs or outputs[-1] != n['pin']:
            require(start == row, f'{V10}: rows of pin {n["pin"]} are not contiguous')
            outputs.append(n['pin'])
            first.append(start)
            count.append(0)
        count[-1] += n['max_terms']
        row = start + n['max_terms']
    require(len(outputs) == 10 and row == 131, f'{V10}: ten outputs between reset and preset')
    out.write('static const int v10_columns[22] = {' +
              ', '.join(map(str, columns(pins, 22, V10))) + '};\n')
    out.write('static const int v10_outputs[10] = {' + ', '.join(map(str, outputs)) + '};\n')
    out.write('static const int first_term[10] = {' + ', '.join(map(str, first)) + '};\n')
    out.write('static const int term_count[10] = {' + ', '.join(map(str, count)) + '};\n')


def g6001_columns(pins, package):
    """The pin or node of each column pair; an output column read from its
    pin or its node is the node's."""
    result = []
    for pair in range(39):
        found = sorted({p['pin'] for p in pins
                        if (p['true_column'], p['complement_column']) == (2 * pair, 2 * pair + 1)})
        require(found and len(found) <= 2 and (len(found) == 1 or found[1] > package),
                f'{G6001}: column pair {pair} has pins {found}')
        result.append(found[-1])
    return result


def plcc(p):
    return p + 1 + (p > 6) + (p > 12) + (p > 18) if p <= 24 else p + 4


def g6001(library, out):
    pins, nodes = library.entry(G6001)
    a = library.attributes(G6001)
    columns = [57 - p if p in G6001_BURIED else p for p in g6001_columns(pins, a['pins'])]
    lcc_pins, _ = library.entry(G6001 + 'lcc')
    require(g6001_columns(lcc_pins, library.attributes(G6001 + 'lcc')['pins']) ==
            [plcc(57 - p if p in G6001_BURIED else p) for p in columns],
            f'{G6001}lcc: columns are not the PLCC projection of {G6001}')
    heads = {n['array']: n for n in nodes if n['function'] == 'array'}
    shared = heads[1]
    width = shared['row_width']
    require(all(h['row_width'] == width for h in heads.values()) and width == 2 * len(columns),
            f'{G6001}: row width')
    require(shared['first_row_fuse'] == 0 and shared['max_terms'] == G6001_SHARED,
            f'{G6001}: the shared array')
    row = width + shared['or_width']
    require(shared['or_width'] == 2 * (len(G6001_OUTPUTS) + len(G6001_BURIED)),
            f'{G6001}: two OR fuses per macrocell')
    # The output enable terms, last output first, then the reset term.
    oe = sorted((n['array'], n['pin']) for n in nodes if n['function'] == 'oe')
    require([p for _, p in oe] == G6001_OUTPUTS[::-1], f'{G6001}: output enable terms')
    oe_terms = heads[oe[0][0]]['first_row_fuse']
    require(oe_terms == G6001_SHARED * row and
            all(heads[k]['first_row_fuse'] == oe_terms + i * width for i, (k, _) in enumerate(oe)),
            f'{G6001}: output enable rows')
    reset = {n['array'] for n in nodes if n['function'] == 'ar'}
    require(len(reset) == 1, f'{G6001}: one reset term')
    ar_term = heads[reset.pop()]['first_row_fuse']
    require(ar_term == oe_terms + len(oe) * width, f'{G6001}: the reset row')
    # Configuration fuses: four per output, three per buried node, the
    # buried nodes in CUPL order first; the OR fuses follow the same order.
    config, ors = {}, {}
    for n in nodes:
        if n['array'] == 1 and n['function'] == 'none' and n['pin']:
            config.setdefault(n['pin'], n['first_row_fuse'])
        if n['array'] == 1 and n['function'] == 'd_enabled':
            ors.setdefault(n['pin'], n['first_or_fuse'])
    buried_cfg, output_cfg = config[G6001_BURIED[0]], config[G6001_OUTPUTS[0]]
    require(all(config[p] == buried_cfg + 3 * i for i, p in enumerate(G6001_BURIED)) and
            all(config[p] == output_cfg + 4 * i for i, p in enumerate(G6001_OUTPUTS)) and
            output_cfg == buried_cfg + 3 * len(G6001_BURIED), f'{G6001}: configuration fuses')
    require(all(ors[p] == width + 2 * i for i, p in enumerate(G6001_OUTPUTS)) and
            all(ors[57 - p] == width + 2 * (len(G6001_OUTPUTS) + i)
                for i, p in enumerate(G6001_BURIED)), f'{G6001}: OR fuses')
    # Two input mode fuses for the inputs on pins 2-11 and two for 14-23.
    modes = sorted({(p['pin'], p['config_first_fuse']) for p in pins if p['config_bits']})
    input_mode = min(f for _, f in modes)
    require(all(p['config_bits'] == 2 for p in pins if p['config_bits']) and
            modes == [(p, input_mode) for p in range(2, 12)] +
            [(p, input_mode + 2) for p in G6001_OUTPUTS] and
            input_mode == output_cfg + 4 * len(G6001_OUTPUTS), f'{G6001}: input mode fuses')
    require(a['first_fuse'] == input_mode + 4 and a['first_fuse'] + a['bits'] == a['count'],
            f'{G6001}: the signature ends the map')
    out.write('enum\n{\n'
              f'    G6001_AND        = {width},\n'
              f'    G6001_ROW        = {row},\n'
              f'    G6001_OE_TERMS   = {oe_terms},\n'
              f'    G6001_AR_TERM    = {ar_term},\n'
              f'    G6001_BURIED_CFG = {buried_cfg}, /* three fuses per buried macrocell, last first */\n'
              f'    G6001_OUTPUT_CFG = {output_cfg}, /* four fuses per output macrocell */\n'
              f'    G6001_INPUT_MODE = {input_mode}, /* two fuses per input group */\n'
              f'    G6001_UES        = {a["first_fuse"]},\n'
              f'    G6001_UES_BITS   = {a["bits"]},\n'
              f'    G6001_FUSES      = {a["count"]},\n'
              '};\n')
    out.write(f'static const int g6001_columns[{len(columns)}] = {{' +
              ', '.join(map(str, columns)) + '};\n')


def write(path, body):
    temporary = path.with_suffix('.tmp')
    with temporary.open('w', encoding='ascii') as out:
        out.write('/* Generated by gal_layouts.py from fusecraft.dl. Do not edit. */\n')
        body(out)
    temporary.replace(path)


if __name__ == '__main__':
    library = Library(Path(sys.argv[1]).read_bytes())
    write(Path(sys.argv[2]), lambda out: (v8(library, 'g16v8', 32, out),
                                          v8(library, 'g20v8', 40, out)))
    write(Path(sys.argv[3]), lambda out: v10(library, out))
    write(Path(sys.argv[4]), lambda out: g6001(library, out))
