# SPDX-License-Identifier: BSD-2-Clause
"""Lower fixed sums, ECL storage triggers and output masks."""
import struct

from . import binary
from .decoder import binding, initializer, products, selector
from .hardware import Array, FixedClock, Selector
from .model import atom, call, require
from .syntax import symbol


def interface_binding(model, cells):
    sections = [[bytearray(r) for r in part] for part in binary.sections(model, ())]
    arrays = [r for r in sections[7] if r[4] == 14]
    require(len({struct.unpack_from('<H', r)[0] for r in arrays}) == len(arrays),
            'ECL arrays require unique resource identities')
    # ARRAY lookup is by resource; function choice order stays unchanged.
    sections[7] = [r for r in sections[7] if r[4] != 14] + arrays
    gates = {p for c in cells if c[9] for p in c[5:7] if p}
    for r in sections[6]:
        if struct.unpack_from('<H', r, 2)[0] in gates and r[5] in (5, 20) and not any(r[4:5] + r[6:]):
            r[5] = 20
    for r in sections[10]:
        if struct.unpack_from('<H', r, 2)[0] in gates and r[5] in (15, 29) and r[9:11] == bytes([1, 1]):
            r[5] = 29
    common = {c[6] for c in cells if c[1] == 1 and c[6]}
    for r in sections[10]:
        if struct.unpack_from('<H', r, 2)[0] not in common or r[5] != 15 or r[9:11] != bytes([1, 1]):
            continue
        group = r[7:9]
        indices = [i for i, c in enumerate(sections[10]) if c[7:9] == group and c[5] == 1 and c[9:11] == bytes(2)]
        targets = [sections[10][i] for i in indices]
        require(len({bytes(t[:4]) for t in targets}) == len(targets), 'duplicate common clock target')
        targets.sort(key=lambda t: struct.unpack_from('<HH', t))
        for i, target in zip(indices, targets):
            sections[10][i] = target
    return binding(sections, profile='common')


# Native ECL-input translators: TIEPAL10H16ET6 latches drive TTL outputs.
NATIVE = {'p1016et6', 'p1016et6lcc'}


def native_translator(model):
    """Cells and routes of the ET6 native graph.

    TI 1990 Programmable Logic Data Book, pp. 2-445 and 2-446: six latches
    of eight products each, transparent while /LE is low; a polarity XNOR
    after each latch (blown fuse 1 = active high); /OE releases the TTL
    outputs; the latch feeds the array independently of the output.
    """
    declarations = model['declarations']
    signals = [b for b in declarations if b.kind == 'signal']
    paths = {atom(s.fields['path']): s.fields['pin'] for s in signals if 'path' in s.fields}
    gate, enable = paths['clock'], paths['output_enable']
    columns = {}
    for s in signals:
        if 'complement_column' in s.fields:
            low = s.fields['complement_column']
            columns[s.fields['pin']] = (s.fields.get('true_column', low - 1), low)
    geometry = next(iter(model['graph'].arrays.values()))
    array = Array('plane1', geometry['rows'], geometry['columns'], geometry['first_fuse'])
    cells = []
    for block in (b for b in declarations if b.kind == 'cell'):
        terms = block.one('products')
        latches = block.all('register')
        require(len(latches) == 2 and all(atom(v.fields['type']) == 'l' for v in latches),
                'ET6 cells have one latch with two output polarities')
        choice = {atom(v.fields['polarity']): v.one('selector').fields for v in latches}
        high, low = choice['programmable_positive'], choice['programmable_negative']
        require(high['first_fuse'] == low['first_fuse'] and high['bits'] == low['bits'] == 1 and
                high.get('value', 0) != low.get('value', 0), 'ET6 polarity needs one selector bit')
        polarity = Selector((high['first_fuse'],), dict(active_high=high.get('value', 0),
                                                       active_low=low.get('value', 0)))
        cells.append((terms.fields['pin'], 28, 0, selector(polarity, 'active_high'),
                      products(array.product(terms.fields['first_row'], terms.fields['count'])),
                      gate, 0, 0, enable, 1, 0))
    routes = tuple((pin, high, low) for pin, (high, low) in sorted(columns.items(), key=lambda c: c[1]))
    return tuple(cells), routes


def hardware_cells(m):
    package = m['package']
    cells = []
    for c in m['cells']:
        if 'outputs' in c:
            for output in c['outputs']:
                cells.append((output['pin'], 0, 2 if output['polarity'] == 'active_high' else 1,
                              (0xffffffff, 0, 0), products(c['products']), 0, 0, 0, 0, 0, 0))
            continue
        storage = c.get('register')
        clock = common = reset = enable = function = low = mask = 0
        polarity = c['polarity']
        if storage:
            low = atom(storage.kind) == 'latch'
            function = 28 if low else 1
            polarity = storage.data.selector
            require(storage.data.sources == dict(active_high=symbol('sum'), active_low=symbol('inverted(sum)')),
                    'unsupported ECL register data routing')
            trigger = storage.clock.source if isinstance(storage.clock, FixedClock) else storage.clock
            if type(trigger) is int:
                clock = trigger
            else:
                operation = atom(trigger.args[0])
                if operation in ('any', 'all'):
                    local, shared = call(trigger, 'all' if low else 'any', 2)
                    common = call(shared, 'pin_low' if low else 'pin_level', 1)[0]
                else:
                    local = trigger
                clock = call(local, 'pin_low' if low else 'pin_level', 1)[0]
            reset = call(storage.asynchronous_reset, 'pin_level', 1)[0]
            if c['output']['enable'] != symbol('always'):
                enable = call(c['output']['enable'], 'pin_low', 1)[0]
                mask = c['output']['disabled'] == symbol('low')
        cells.append((package.number(c['pin']), function, 0, selector(polarity, 'active_high'),
                      products(c['products']), *(package.number(p) if p else 0 for p in
                      (clock, common, reset, enable)), int(low), int(mask)))
    routes = tuple((package.number(pin), high, low) for pin, (high, low) in m['columns'].items())
    return cells, routes


def generate(models):
    natives = [m for m in models if m['variants'] and m['architecture'] == 'native_graph' and
               m['mnemonic'] in NATIVE]
    selected = [m for m in models if m['variants'] and m['architecture'] in
                ('pal_ecl_sum', 'pal_ecl_register', 'pal_ecl_complementary')] + natives
    out = ['#include "devdecode_ecl.h"', '']
    sets = {kind: {} for kind in ('cell', 'route')}
    devices = []
    for m in selected:
        if m['architecture'] == 'native_graph':
            cells, routes = native_translator(m)
            pins = next(b for b in m['declarations'] if b.kind == 'package').fields['pins']
            fuses = next(b for b in m['declarations'] if b.kind == 'fuses').fields['count']
        else:
            cells, routes = hardware_cells(m)
            pins, fuses = m['package'].pins, m['fuses']
        values = dict(cell=tuple(cells), route=routes)
        for kind, rows in values.items():
            if rows not in sets[kind]:
                index = len(sets[kind]); sets[kind][rows] = index
                out.append(f'static const devdecode_ecl_{kind}_t ecl_{kind}_{index}[] = {{')
                out.extend('    ' + initializer(row) + ',' for row in rows)
                out.append('};\n')
        signature = interface_binding(m, cells)
        fields = (pins, int(any(c[1] == 28 for c in cells)),
                  int(any(c[1] == 1 and c[6] for c in cells)), len(cells), len(routes))
        devices.append(f'    {{"{m["mnemonic"]}", {fuses}, UINT64_C({signature}), '
                       + ', '.join(initializer(v) for v in fields) + ', '
                       + ', '.join(f'ecl_{kind}_{sets[kind][values[kind]]}' for kind in ('cell', 'route')) + '},')
    out.append('const devdecode_ecl_t fusecraft_ecl_decoders[] = {')
    out.extend(devices or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_ecl_decoder_count = {len(devices)};', ''])
    return '\n'.join(out)
