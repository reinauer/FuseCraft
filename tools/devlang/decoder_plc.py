# SPDX-License-Identifier: BSD-2-Clause
"""Lower PLC products, cell modes and shared controls to decoder data."""
from . import binary
from .decoder import binding, initializer, products, selector
from .decoder_v8 import inverted
from .model import call, require
from .syntax import symbol


def generate(models):
    selected = [m for m in models if m['variants'] and m['architecture'] in ('plc_v8', 'plc18')
                and m['mode'] != 'automatic']
    out = ['#include "devdecode_plc.h"', '']
    cell_sets, route_sets, devices = {}, {}, []
    for model in selected:
        package = model['package']
        cells = tuple((package.number(c['pin']), selector(c['polarity'], 'normal'),
                       selector(c['cell_mode'], 'registered'),
                       tuple(c['cell_mode'].encode(name) for name in
                             ('bidirectional', 'output', 'input', 'registered')),
                       products(c['products']['sum']), products(c['products']['output_enable']),
                       inverted(c['feedback']['registered'], symbol('state.q')),
                       inverted(c['output']['registered'], symbol('state.q')),
                       c['feedback']['output']) for c in model['cells'])
        routes = tuple((package.number(pin), high, low) for pin, (high, low) in model['columns'].items())
        for values, sets, kind in ((cells, cell_sets, 'cell'), (routes, route_sets, 'route')):
            if values not in sets:
                index = len(sets)
                sets[values] = index
                out.append(f'static const devdecode_plc_{kind}_t plc_{kind}_{index}[] = {{')
                out.extend('    ' + initializer(value) + ',' for value in values)
                out.append('};\n')
        registers = [c['register'] for c in model['cells']]
        presets = [r.synchronous_preset for r in registers]
        resets = [r.asynchronous_reset for r in registers]
        require(all(p == presets[0] for p in presets) and all(r == resets[0] for r in resets),
                'PLC register controls must share one product each')
        absent = (0, 0, 0)
        preset, reset = products(presets[0]) if presets[0] else absent, products(resets[0]) if resets[0] else absent
        clock = package.number(call(model['global_clock'], 'pin', 1)[0])
        enable = call(model['global_enable'], 'inverted', 1)[0]
        fields = (package.pins, package.number(model['power']['ground']),
                  package.number(model['power']['supply']), clock,
                  package.number(call(enable, 'pin', 1)[0]),
                  1 - inverted(model['global_enable'], enable),
                  int(model['mode'] == 'combinational'),
                  len(cells), len(routes), selector(model['global_selector'], 'clock_enable'), preset, reset)
        signature = binding(binary.sections(model, ()), profile='common')
        devices.append(f'    {{"{model["mnemonic"]}", {model["fuses"]}, UINT64_C({signature}), '
                       + ', '.join(initializer(value) for value in fields)
                       + f', plc_cell_{cell_sets[cells]}, plc_route_{route_sets[routes]}}},')
    out.append('const devdecode_plc_t fusecraft_plc_decoders[] = {')
    out.extend(devices or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_plc_decoder_count = {len(devices)};', ''])
    return '\n'.join(out)
