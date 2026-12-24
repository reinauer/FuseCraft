# SPDX-License-Identifier: BSD-2-Clause
"""Select ATV5000 product paths from retained hardware expressions."""
from .hardware import FixedClock, Mux, Products, require
from .syntax import Expr
from .decoder import binding, initializer, products, selector


def call(value, name):
    return (isinstance(value, Expr) and value.op == 'call' and
            value.args[0].args == (name,))


def selected(value, state):
    while isinstance(value, Mux) and value.selector.positions in state:
        choices = [name for name, raw in value.selector.choices.items()
                   if raw == state[value.selector.positions]]
        require(len(choices) == 1, 'undefined ATV5000 routing encoding')
        value = value.sources[choices[0]]
    return value


def rows(value, state, names=None):
    value = selected(value, state)
    if value is False:
        return set()
    if isinstance(value, str) and names and value in names:
        return rows(names[value], state, names)
    if isinstance(value, Products):
        return {(value.array.first_fuse + row * value.array.columns, value.array.columns)
                for row in range(value.first_row, value.first_row + value.count)}
    if isinstance(value, tuple) or call(value, 'any'):
        items = value if isinstance(value, tuple) else value.args[1:]
        return set().union(*(rows(item, state, names) for item in items))
    require(False, 'unsupported ATV5000 product path')


def product(value):
    require(isinstance(value, tuple) and len(value) == 1 and value[0].count == 1,
            'ATV5000 control requires one physical product')
    return products(value[0])


def register(reg, preset):
    clock = reg.clock
    require(isinstance(clock, Mux), 'ATV5000 clock requires a selector')
    normal, gated = clock.sources['product'], clock.sources['regional_enable']
    require(isinstance(normal, FixedClock) and normal.edge == 'rising' and call(gated, 'gated_rising') and
            gated.args[2] == normal.source, 'inconsistent ATV5000 clock products')
    require(reg.power_up == 'low', 'unsupported ATV5000 register startup')
    require(reg.synchronous_preset is None and reg.synchronous_reset is None and
            reg.asynchronous_preset is None, 'unsupported ATV5000 register control')
    return (selector(reg.kind, 'd'), selector(clock.selector, 'regional_enable'),
            product(normal.source), product(reg.asynchronous_reset), product(preset), gated.args[1])


def ordered_products(groups):
    # Keep the established frame order: each sum's regional products,
    # followed by its universal products. Every entry retains its fuse ID.
    return tuple((p.first_fuse, p.count, p.array.columns)
                 for group in groups for p in sorted(group, key=lambda p: p.array.name.startswith('universal')))


def io_cell(cell):
    settings, terms = cell['settings'], cell['products']
    controls = [settings[name] for name in ('output_mode', 'share_ab', 'share_c')]
    require(all(len(s.positions) == 1 for s in controls), 'ATV5000 routing selectors must be binary')
    data = ordered_products([terms[name] for name in ('a', 'b', 'c')])
    require(len(data) <= 13 and all(count == 1 for _, count, _ in data), 'invalid ATV5000 data products')
    indices = {(first, width): i for i, (first, _, width) in enumerate(data)}
    require(len(indices) == len(data), 'duplicate ATV5000 data products')
    normal = cell['output'].sources['normal']
    inverse = cell['output'].sources['inverted']
    require(call(inverse, 'not') and inverse.args[1] == normal, 'inconsistent ATV5000 output polarity')
    require(isinstance(normal, Mux) and normal.selector == controls[0], 'invalid ATV5000 output mode')
    require(normal.sources['registered'] == 'primary.q', 'invalid ATV5000 registered output')
    registers = cell['registers']
    names = {'primary.q': registers['primary'].data}
    masks, bus_modes = [], 0
    paths = [normal, cell['primary_alias_data'], registers['secondary'].data, cell['independent_bus']]
    bus = cell['bus_source']
    require(call(bus, 'mux') and bus.args[1:3] == (terms['enable'], cell['internal_bus']) and
            call(bus.args[3], 'pin_level') and bus.args[3].args[1:] == (cell['pin'],),
            'unsupported ATV5000 pad enable path')
    for raw in range(8):
        state = {s.positions: (raw >> index) & 1 for index, s in enumerate(controls)}
        choices = []
        for path in paths:
            selected_rows = rows(path, state, names)
            require(selected_rows <= indices.keys(), 'ATV5000 route leaves its product bank')
            choices.append(sum(1 << indices[row] for row in selected_rows))
        masks.append(tuple(choices))
        if state[controls[0].positions] == controls[0].choices['registered']:
            require(choices[0] == choices[1], 'inconsistent ATV5000 primary alias')
        bus_source = selected(cell['internal_bus'], state)
        require(bus_source == cell['output'] or bus_source == cell['independent_bus'],
                'unsupported ATV5000 internal bus path')
        feedback = selected(cell['feedback']['universal'].source, state)
        if feedback == 'bus.independent':
            require(bus_source == cell['independent_bus'], 'inconsistent ATV5000 independent bus')
            bus_modes |= 1 << raw
        else:
            require(bus_source == cell['output'], 'inconsistent ATV5000 pad bus')
            require(isinstance(feedback, Mux) and feedback.selector == settings['input_latch'] and
                    feedback.sources == dict(latched='latch.q', direct=cell['bus_source']),
                    'unsupported ATV5000 universal feedback path')
    require(cell['latch']['source'] == cell['bus_source'] and cell['latch']['transparent'] == 0 and
            cell['latch']['power_up'] == 'unknown', 'unsupported ATV5000 input latch')
    for role in ('primary', 'secondary'):
        feedback = cell['feedback'][role]
        require(feedback.source == role + '.q' and feedback.alias == cell[role],
                'unsupported ATV5000 register feedback')
    require(cell['feedback']['universal'].alias == cell['bus'], 'invalid ATV5000 bus alias')
    return (cell['pin'], cell['primary'], cell['secondary'], cell['bus'], cell['quadrant'],
            cell['latch']['clock'], len(data), bus_modes,
            tuple(selector(s, choice) for s, choice in zip(controls, ('combinational', 'separate', 'shared'))),
            selector(cell['output'].selector, 'normal'), selector(settings['input_latch'], 'latched'),
            data, product(terms['enable']),
            tuple(register(registers[role], cell['presets'][role]) for role in ('primary', 'secondary')),
            tuple(masks))


def buried_cell(cell):
    feedback = cell['feedback']
    require(isinstance(feedback.source, Mux) and feedback.source.sources ==
            dict(registered='state.q', combinational=cell['register'].data),
            'unsupported ATV5000 buried feedback path')
    data = ordered_products([cell['register'].data])
    require(len(data) <= 5, 'too many ATV5000 buried products')
    return (cell['pin'], cell['quadrant'], len(data),
            selector(feedback.source.selector, 'combinational'), register(cell['register'], cell['preset']), data)


def generate(models):
    from . import binary
    selected_models = [m for m in models if m['variants'] and m['architecture'] == 'atv5000']
    out = ['#include "devdecode_v5000.h"', '']
    devices = []
    for index, model in enumerate(selected_models):
        require(all(a.connected == 0 and a.disconnected == 1 for a in model['arrays'].values()),
                'unsupported ATV5000 crosspoint encoding')
        for kind, typ, lower in [('io', 'devdecode_v5_io_t', io_cell),
                                 ('buried', 'devdecode_v5_buried_t', buried_cell)]:
            out.append(f'static const {typ} v5_{kind}_{index}[] = {{')
            out.extend('    ' + initializer(lower(cell)) + ',' for cell in model[kind])
            out.append('};')
        signals = max([c[key] for c in model['io'] for key in ('pin', 'primary', 'secondary', 'bus')] +
                      [c['pin'] for c in model['buried']])
        for name, options in model['variants'].items():
            sections = binary.sections(model, options)
            signature = binding(sections, 'common')
            # The archived interface ends after node 85's data group;
            # its pins and links already describe all remaining resources.
            tail = min(int.from_bytes(n[:2], 'little') for n in sections[7]
                       if int.from_bytes(n[2:4], 'little') == 85 and n[4] == 15)
            archived = [list(part) for part in sections]
            archived[7] = [n for n in sections[7] if int.from_bytes(n[:2], 'little') < tail]
            old_signature = binding(archived, 'common')
            devices.append(f'    {{"{name}", UINT64_C({signature}), UINT64_C({old_signature}), '
                           f'{model["fuses"]}, {signals}, {model["pins"]}, '
                           f'{min(pair[0] for pair in model["input_columns"].values())}, '
                           f'{model["universal_first"]}, {max(a.columns for a in model["arrays"].values())}, '
                           f'{len(model["io"])}, {len(model["buried"])}, v5_io_{index}, v5_buried_{index}}},')
    out.append('const devdecode_v5000_t fusecraft_v5000_decoders[] = {')
    out.extend(devices or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_v5000_decoder_count = {len(devices)};', ''])
    return '\n'.join(out).encode('ascii')
