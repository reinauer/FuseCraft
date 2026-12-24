# SPDX-License-Identifier: BSD-2-Clause
"""Lower M16 mode and row routing from validated native fabric declarations."""
from dataclasses import dataclass
from . import binary, catalog
from .decoder import binding, initializer
from .hardware import Array, Products, Selector, require
from .syntax import symbol

NAMES = {'m16v8a', 'm16v8as', 'm16v8ac', 'm16v8ar'}
ABSENT = ((0, 0), 0, 0)
EMPTY_BANK = (0, (0, 0, 0), 0, 0)


@dataclass
class Bank:
    number: int
    products: Products
    literal_columns: int
    or_columns: int
    views: list

    def descriptor(self):
        p = self.products
        return self.number, (p.first_fuse, p.count, p.array.columns), self.literal_columns, self.or_columns


def control(block, kind):
    choices = block.all(kind)
    require(len(choices) == 1, f'M16 output needs one {kind}')
    fields = choices[0].fields
    bits, first = fields.get('bits', 0), fields.get('first_fuse', 0)
    require(1 <= bits <= 2, 'M16 control must have one or two bits')
    gap = fields.get('gap', 0)
    positions = tuple(first + i + (gap if i else 0) for i in range(bits))
    return Selector(positions, {'selected': fields.get('value', 0)})


def selected(value):
    return (*value.positions, *([0] * (2 - len(value.positions)))), len(value.positions), value.encode('selected')


def parse(model):
    graph, blocks = model['graph'], model['declarations']
    inputs, banks = [], {}
    attributes = {b.kind: b.fields for b in blocks if b.kind in ('package', 'fuses', 'signature')}
    for block in blocks:
        if block.kind == 'signal':
            fields = block.fields
            high, low = fields.get('true_column', 0), fields.get('complement_column', 0)
            if high != low:
                inputs.append((fields['pin'], high, low))
        if block.kind != 'cell':
            continue
        for product in block.all('products'):
            fields = product.fields
            require('array' in fields, 'M16 products require a named physical array')
            name = catalog.bare_name(fields['array'], 'array')
            geometry = graph.arrays[name]
            require(geometry.get('or_layout', symbol('interleaved')) == symbol('interleaved'),
                    'M16 products require interleaved AND/OR rows')
            array = Array(name, geometry['rows'], geometry['stride'], geometry['first_fuse'])
            views = [v for v in block.children if v.kind != 'products']
            require(views, 'M16 product bank needs its output or control')
            pin = fields['pin']
            require(all(v.fields.get('pin') == pin for v in views), 'M16 bank spans different output pins')
            all_literals = fields.get('view') == symbol('all_literals')
            bank = Bank(graph.cells[block.name].number, array.product(fields.get('first_row', 0), fields['count']),
                        geometry['stride'] if all_literals else geometry['columns'],
                        0 if all_literals else geometry.get('or_columns', 0), views)
            banks.setdefault(pin, []).append(bank)
    require(banks and inputs, 'M16 model requires products and physical inputs')
    return attributes, inputs, banks


def describe(model, peers):
    attrs, inputs, banks = parse(model)
    mode = 3 if any(v.kind == 'register' for group in banks.values() for b in group for v in b.views) else (
           2 if any(v.kind == 'control' for group in banks.values() for b in group for v in b.views) else 1)
    literal_widths = {b.literal_columns for group in banks.values() for b in group if b.or_columns}
    strides = {b.products.array.columns for group in banks.values() for b in group}
    require(len(literal_widths) == len(strides) == 1, 'M16 rows must share AND width and physical stride')
    literals, stride = next(iter(literal_widths)), next(iter(strides))
    require(sorted(c for _, hi, lo in inputs for c in (hi, lo)) == list(range(literals)),
            'M16 input pairs must cover the literal plane once')
    require(len({pin for pin, _, _ in inputs}) == len(inputs), 'M16 input pins must be unique')
    peer_columns = {}
    for peer in peers:
        _, _, groups = parse(peer)
        for pin, group in groups.items():
            for bank in group:
                for view in bank.views:
                    if view.kind in ('register', 'combinational'):
                        key = pin, view.kind
                        column = view.fields['or_offset']
                        require(key not in peer_columns or peer_columns[key] == column,
                                'M16 views disagree about an OR-bank column')
                        peer_columns[key] = column
    defaults = {}
    for block in model['declarations']:
        if block.kind == 'initialize':
            for position in range(block.fields.get('first_fuse', 0), block.fields.get('last_fuse', 0) + 1):
                value = block.fields.get('value', 0)
                require(position not in defaults or defaults[position] == value, 'conflicting M16 mode defaults')
                defaults[position] = value
    cells, writable = [], set()
    occupied = set()
    for pin, group in banks.items():
        found = {}
        for bank in group:
            kinds = {v.kind for v in bank.views}
            require(len(kinds) == 1, 'M16 bank mixes storage and output functions')
            kind = next(iter(kinds))
            require(kind not in found, 'M16 output repeats a product role')
            found[kind] = bank
        require('combinational' in found, 'M16 cell needs its combinational sum')
        comb = found['combinational']
        comb_positive = next(v for v in comb.views if v.fields.get('polarity') == symbol('programmable_positive'))
        active = control(comb_positive, 'selector' if mode == 1 else 'configuration')
        polarity = control(comb_positive, 'configuration' if mode == 1 else 'selector')
        writable.update(polarity.positions)
        feedback = any(p == pin for p, _, _ in inputs)
        if mode == 3 or feedback:
            writable.update(active.positions)
        choices = 0
        if mode == 1:
            choices = 1 << active.encode('selected')
            if feedback:
                require(all(position in defaults for position in active.positions),
                        'M16 input view needs a default selector encoding')
                inactive = sum(defaults[position] << i for i, position in enumerate(active.positions))
                choices |= 1 << inactive
        register_active = None
        if 'register' in found:
            positive = next(v for v in found['register'].views if v.fields.get('polarity') == symbol('programmable_positive'))
            register_active = control(positive, 'configuration')
            writable.update(register_active.positions)
            writable.update(control(positive, 'selector').positions)
            require(register_active.positions == active.positions and
                    register_active.encode('selected') != active.encode('selected'),
                    'M16 register and combinational choices must be complementary')
        if 'control' in found:
            require(all(v.fields.get('function') == symbol('oe') for v in found['control'].views),
                    'M16 local control must be output enable')
        first = min(b.products.first_fuse for b in group)
        end = max(b.products.first_fuse + b.products.count * stride for b in group)
        require((end - first) % stride == 0, 'M16 cell rows must be aligned')
        addresses = set(range(first, end, stride))
        require(addresses == {b.products.first_fuse + row * stride for b in group
                              for row in range(b.products.count)}, 'M16 cell rows contain a gap')
        require(not occupied & addresses, 'M16 output row groups overlap')
        occupied.update(addresses)
        cc, rc = peer_columns.get((pin, 'combinational')), peer_columns.get((pin, 'register'))
        require(cc is not None and rc is not None and cc != rc and
                all(literals <= column < stride for column in (cc, rc)),
                'M16 generation needs both routed sum views')
        cells.append((pin, comb.descriptor(), found['register'].descriptor() if 'register' in found else EMPTY_BANK,
                      found['control'].descriptor() if 'control' in found else EMPTY_BANK,
                      selected(active), selected(register_active) if register_active else ABSENT,
                      cc, rc, choices, first, (end - first) // stride))
    require(occupied == set(range(min(occupied), max(occupied) + stride, stride)),
            'M16 cell rows must cover the physical plane')
    fixed_bits = {}
    signature = attrs.get('signature', {})
    signature_bits = set(range(signature.get('first_fuse', 0),
                               signature.get('first_fuse', 0) + signature.get('bits', 0)))
    writable.update(position for first in occupied for position in range(first, first + stride))
    for position, value in defaults.items():
        if position not in writable and position not in signature_bits:
            fixed_bits[position] = value
    fixed = []
    for position, value in sorted(fixed_bits.items()):
        if fixed and fixed[-1][1] + 1 == position and fixed[-1][2] == value:
            fixed[-1] = fixed[-1][0], position, value
        else:
            fixed.append((position, position, value))
    require(fixed, 'M16 mode needs fixed configuration bits')
    return attrs['fuses']['count'], attrs['package']['pins'], mode, literals, stride, cells, inputs, fixed


def generate(models):
    peers = [m for m in models if m['architecture'] == 'native_graph' and m['mnemonic'] in NAMES]
    selected_models = [m for m in peers if m['variants'] and not any(b.kind == 'alternative' for b in m['declarations'])]
    out, devices = ['#include "devdecode_m16.h"', ''], []
    for index, model in enumerate(selected_models):
        fuses, pins, mode, literals, stride, cells, inputs, fixed = describe(model, peers)
        for name, ctype, values in [('cells', 'cell', cells), ('inputs', 'input', inputs), ('fixed', 'fixed', fixed)]:
            out.append(f'static const devdecode_m16_{ctype}_t m16_{name}_{index}[] = {{')
            out.extend('    ' + initializer(v) + ',' for v in values)
            out.append('};\n')
        signature = binding(binary.sections(model, ()), profile='common')
        devices.append(f'    {{"{model["mnemonic"]}", {fuses}, UINT64_C({signature}), '
                       f'{mode}, {pins}, {literals}, {stride}, {len(cells)}, {len(inputs)}, {len(fixed)}, '
                       f'm16_cells_{index}, m16_inputs_{index}, m16_fixed_{index}}},')
    out.append('const devdecode_m16_t fusecraft_m16_decoders[] = {')
    out.extend(devices or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_m16_decoder_count = {len(devices)};', ''])
    return '\n'.join(out)
