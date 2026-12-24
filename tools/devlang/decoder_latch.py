# SPDX-License-Identifier: BSD-2-Clause
"""Generate gated-latch decoders of named native interfaces.

The Intel 85C508 (Intel 1989 Microcomputer Programmable Logic Handbook,
pp. 3-38 to 3-44) feeds each of its eight latches from a single NAND
product term. All latches follow their data while ALE is high and hold
it after ALE falls; the outputs are always driven and do not feed the
array back. The JEDEC row and column order is the catalog's, which
WinCUPL also writes.
"""
from . import binary
from .decoder import binding, initializer, products
from .hardware import Array, require
from .model import atom

NAMES = {'pc508'}
POLARITY = {'negative': binary.NEGATIVE, 'positive': binary.POSITIVE}


def describe(model):
    declarations = model['declarations']
    fields = {b.kind: b.fields for b in declarations if b.kind in ('package', 'fuses')}
    signals = [b for b in declarations if b.kind == 'signal']
    gates = [s.fields['pin'] for s in signals if 'path' in s.fields and atom(s.fields['path']) == 'clock']
    require(len(gates) == 1, 'a gated-latch device has one latch gate')
    geometry = next(iter(model['graph'].arrays.values()))
    require(geometry.get('or_columns', 0) == 0, 'latch arrays have fixed sum routing')
    array = Array('plane1', geometry['rows'], geometry['columns'], geometry['first_fuse'])
    cells = []
    for block in (b for b in declarations if b.kind == 'cell'):
        terms = block.one('products')
        latches = block.all('register')
        require(len(latches) == 1, 'gated-latch cells have one latch')
        latch = latches[0]
        require(atom(latch.fields['type']) == 'l' and not latch.all('selector') and
                not block.all('combinational') and not block.all('control'),
                'gated-latch cells have one fixed latch')
        polarity = atom(latch.fields['polarity'])
        require(polarity in POLARITY and latch.fields['pin'] == terms.fields['pin'],
                'gated-latch cells have a fixed polarity')
        cells.append((terms.fields['pin'], POLARITY[polarity],
                      products(array.product(terms.fields['first_row'], terms.fields['count']))))
    # The latch-enable connection makes the gate transparent high.
    links = [link for net in declarations if net.kind == 'net' for link in net.all('link')]
    roles = {str(link.fields['endpoint'].args[1]) for link in links
             if 'source_pin' in link.fields}
    require(roles == {'le'}, 'the latch gate must be a high latch enable')
    routes = []
    for s in signals:
        if 'complement_column' in s.fields:
            low = s.fields['complement_column']
            routes.append((s.fields['pin'], s.fields.get('true_column', low - 1), low))
    routes.sort(key=lambda r: r[1])
    require([c for r in routes for c in r[1:]] == list(range(array.columns)),
            'latch inputs must cover the array columns once')
    return (fields['fuses']['count'], fields['package']['pins'], gates[0], 0,
            tuple(cells), tuple(routes))


def generate(models):
    out, entries = ['#include "devdecode_latch.h"', ''], []
    selected = [m for m in models if m['architecture'] == 'native_graph' and
                m['mnemonic'] in NAMES and m['variants']]
    for i, model in enumerate(selected):
        fuses, pins, gate, gate_low, cells, routes = describe(model)
        out.append(f'static const devdecode_latch_cell_t latch_cell_{i}[] = {{')
        out.extend('    ' + initializer(c) + ',' for c in cells)
        out.append('};\n')
        out.append(f'static const devdecode_latch_route_t latch_route_{i}[] = {{')
        out.extend('    ' + initializer(r) + ',' for r in routes)
        out.append('};\n')
        signature = binding(binary.sections(model, ()), profile='common')
        entries.append(f'    {{"{model["mnemonic"]}", {fuses}, UINT64_C({signature}), {pins}, '
                       f'{gate}, {gate_low}, {len(cells)}, {len(routes)}, '
                       f'latch_cell_{i}, latch_route_{i}}},')
    out.append('const devdecode_latch_t fusecraft_latch_decoders[] = {')
    out.extend(entries or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_latch_decoder_count = {len(entries)};', ''])
    return '\n'.join(out)
