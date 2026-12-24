# SPDX-License-Identifier: BSD-2-Clause
"""Lower validated V8 routing and cell controls to immutable decoder data."""
from . import binary
from .decoder import FIXED, binding, initializer, products, selector
from .model import call, require
from .syntax import symbol
import copy


def inverted(expression, source):
    if expression == source:
        return 0
    require(call(expression, 'inverted', 1)[0] == source,
            'decoder feedback must name the declared source')
    return 1


def interface_binding(model):
    sections = copy.deepcopy(binary.sections(model, ()))
    for index, record in enumerate(sections[6]):
        if not record[4] and record[5] == 19:
            record = bytearray(record)
            record[:2] = bytes(2)  # NC line IDs have no decoder consumer.
            sections[6][index] = record
    return binding(sections, profile='common')


def generate(models):
    selected = [m for m in models if m['variants'] and
                m['architecture'] in ('gal16v8', 'gal20v8', 'gal16vp8',
                                      'gal20vp8', 'palce16v8hd', 'gal16z8')
                and m['mode'] != 'automatic']
    out = ['#include "devdecode_v8.h"', '']
    cell_sets, route_sets, devices = {}, {}, []
    for model in selected:
        package, mode = model['package'], model['mode']
        cells = tuple((package.number(c['pin']), selector(c['polarity'], 'normal'),
                       selector(c['registered'], 'registered'), selector(c['simple'], 'simple_output'),
                       products(c['products']['registered']), products(c['products']['combinational']),
                       products(c['products']['output_enable']),
                       inverted(c['feedback']['registered'], symbol('state.q')),
                       inverted(c['output']['registered'], symbol('state.q')),
                       selector(c['register_type'], 'd') if 'register_type' in c else (FIXED, 0, 1),
                       selector(c['buffer'], 'totem_pole') if 'buffer' in c else (FIXED, 0, 0),
                       int(c['pin'] in model['unresolved_simple_inputs']))
                      for c in model['cells'])
        routes = []
        for pin, (high, low) in model['columns'][mode].items():
            bank = 'inputs' if pin in model['latches'].get('inputs', {}) else 'feedback'
            source = pin if bank == 'inputs' else high
            bypass = model['latches'].get(bank, {}).get(source)
            gate, transparent = 0, 0
            if bypass:
                enable, level = model['latch_controls'][bank]
                gate = package.number(call(enable, 'pin', 1)[0])
                transparent = int(level == symbol('high'))
            routes.append((package.number(pin), high, low,
                           selector(bypass, 'bypass') if bypass else (FIXED, 0, 0),
                           gate, transparent))
        routes = tuple(routes)
        if cells not in cell_sets:
            index = len(cell_sets)
            cell_sets[cells] = index
            out.append(f'static const devdecode_v8_cell_t v8_cells_{index}[] = {{')
            out.extend('    ' + initializer(cell) + ',' for cell in cells)
            out.append('};\n')
        if routes not in route_sets:
            index = len(route_sets)
            route_sets[routes] = index
            out.append(f'static const devdecode_v8_route_t v8_routes_{index}[] = {{')
            out.extend('    ' + initializer(route) + ',' for route in routes)
            out.append('};\n')
        pd, disable = model['power_down'], model['disable']
        power = (((pd['fuse'], 1, pd['value']), package.number(pd['pin']),
                  *model['columns'][mode][pd['pin']]) if pd else ((FIXED, 0, 0), 0, 0, 0))
        clock = package.number(call(model['global_clock'], 'pin', 1)[0])
        enable = call(model['global_enable'], 'inverted', 1)[0]
        enable_pin = package.number(call(enable, 'pin', 1)[0])
        signature = interface_binding(model)
        fields = (package.pins, ('registered', 'complex', 'simple').index(mode),
                  int(model['complex_always']),
                  selector(model['mode_selector'], mode),
                  (disable['first_fuse'], 1, disable['enabled']),
                  clock, enable_pin, 1 - inverted(model['global_enable'], enable),
                  power, len(cells), len(routes))
        devices.append(f'    {{"{model["mnemonic"]}", {model["fuses"]}, UINT64_C({signature}), '
                       + ', '.join(initializer(value) for value in fields)
                       + f', v8_cells_{cell_sets[cells]}, v8_routes_{route_sets[routes]}}},')
    out.append('const devdecode_v8_t fusecraft_v8_decoders[] = {')
    out.extend(devices or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_v8_decoder_count = {len(devices)};', ''])
    return '\n'.join(out)
