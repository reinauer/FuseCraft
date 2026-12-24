# SPDX-License-Identifier: BSD-2-Clause
"""Lower split data paths and nested feedback routing to decoder tables."""
from . import binary
from .decoder import binding, initializer, products, selector
from .decoder_v8 import inverted
from .hardware import Mux
from .model import atom, call, require
from .syntax import symbol


def generate(models):
    selected = [m for m in models if m['variants'] and m['architecture'] == 'gal20x' and m['mode'] != 'automatic']
    out = ['#include "devdecode_xv.h"', '']
    cell_sets, route_sets, devices = {}, {}, []
    for model in selected:
        package = model['package']
        clock = package.number(call(model['global_clock'], 'pin', 1)[0])
        disable = package.number(call(model['global_disable'], 'pin', 1)[0])
        cells, routes = [], [(package.number(pin), high, low) for pin, (high, low) in model['columns'].items()]
        for cell in model['cells']:
            data = cell['register'].data
            require(isinstance(data, Mux), 'split data requires a declared selector')
            left, right = [cell['products'][atom(name)] for name in call(data.sources['split_xor'], 'xor', 2)]
            sum_terms = cell['products'][atom(call(data.sources['sum_with_enable'], 'polarity', 1)[0])]
            require(left.array == right.array and left.first_row + left.count == right.first_row,
                    'split data operands must be adjacent product slices')
            combined = left.array.product(left.first_row, left.count + right.count)
            feedback = cell['feedback'].sources[model['mode']]
            local = cell['feedback'].sources['feedback']
            require(isinstance(local, Mux), 'cell feedback requires its output selector')
            if isinstance(feedback, Mux):
                source = package.number(call(feedback.sources['combinational'], 'pin_level', 1)[0])
            else:
                require(feedback in (symbol('device.global_clock'), symbol('device.global_disable')),
                        'unsupported external feedback source')
                source = clock if feedback == symbol('device.global_clock') else disable
            routes.append((source, *cell['columns']))
            cells.append((package.number(cell['pin']), selector(cell['polarity'], 'normal'),
                          selector(data.selector, 'split_xor'), selector(local.selector, 'registered'),
                          products(sum_terms), products(combined), products(cell['products']['output_enable']),
                          left.count, inverted(local.sources['registered'], symbol('state.q')),
                          inverted(cell['output']['registered'], symbol('state.q'))))
        cells, routes = tuple(cells), tuple(routes)
        for values, sets, kind in ((cells, cell_sets, 'cell'), (routes, route_sets, 'route')):
            if values not in sets:
                index = len(sets); sets[values] = index
                out.append(f'static const devdecode_xv_{kind}_t xv_{kind}_{index}[] = {{')
                out.extend('    ' + initializer(value) + ',' for value in values)
                out.append('};\n')
        signature = binding(binary.sections(model, ()), profile='common')
        fields = (package.pins, clock, disable, len(cells), len(routes), selector(model['routing'], model['mode']))
        devices.append(f'    {{"{model["mnemonic"]}", {model["fuses"]}, UINT64_C({signature}), '
                       + ', '.join(initializer(v) for v in fields)
                       + f', xv_cell_{cell_sets[cells]}, xv_route_{route_sets[routes]}}},')
    out.append('const devdecode_xv_t fusecraft_xv_decoders[] = {')
    out.extend(devices or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_xv_decoder_count = {len(devices)};', ''])
    return '\n'.join(out)
