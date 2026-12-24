# SPDX-License-Identifier: BSD-2-Clause
"""Lower PAL XOR registers and asynchronous control paths for JEDEC loading."""
import copy
from . import binary
from .decoder import binding, initializer, products, selector
from .hardware import FixedClock, Products, SignalMux, require
from .syntax import Expr, symbol

EMPTY = (0, 0, 0)


def arguments(value, name):
    require(isinstance(value, Expr) and value.op == 'call' and value.args[0] == symbol(name),
            f'PAL storage requires {name} expression')
    return value.args[1:]


def describe(model):
    result, package = [], model['package']
    for cell in model['cells']:
        reg = cell['register']
        require(isinstance(reg.clock, FixedClock) and reg.clock.edge == 'rising',
                'PAL storage requires a rising clock')
        xor_term, clock, bypass, alias, clock_pin = EMPTY, EMPTY, EMPTY, 0, 0
        if model['architecture'] == 'pal32vx10':
            first, data = arguments(reg.data, 'xor')
            xor_term = products(first)
            require(first.first_fuse + first.count * first.array.columns == data.first_fuse,
                    'PAL XOR and sum products must be adjacent')
            require(isinstance(cell['bypass'], SignalMux) and cell['bypass'].high == reg.data,
                    'PAL output bypass must select register data')
            bypass = products(cell['bypass'].control)
            reset, preset = reg.synchronous_reset, reg.asynchronous_preset
            polarity = selector(cell['polarity'], 'qbar')
            feedback, pad = cell['feedback']['register'], cell['feedback']['pad']
            require(arguments(feedback.source, 'not') == (reg,), 'PAL feedback must use inverted Q')
            alias = package.number(cell['register_alias'].alias)
            clock_pin = package.number(reg.clock.source)
            high, low = feedback.high_column, feedback.low_column
        else:
            require(model['architecture'] in ('ra8', 'ra10'), 'unsupported PAL asynchronous model')
            data, setting = arguments(reg.data, 'xor')
            reset, preset = reg.asynchronous_reset, reg.asynchronous_preset
            require(arguments(cell['bypass'], 'all') == (reset, preset),
                    'PAL asynchronous bypass must combine reset and preset')
            require(isinstance(reg.clock.source, Products), 'PAL asynchronous clock requires products')
            clock = products(reg.clock.source)
            polarity = selector(setting, 'normal')
            pad = cell['feedback']
            require(pad.source == cell['pin'], 'PAL asynchronous feedback must read the pad')
            high = low = 0
        result.append((package.number(cell['pin']), alias, clock_pin, products(data), xor_term,
                       products(cell['products']['enable']), clock, products(reset), products(preset),
                       bypass, polarity, high, low, pad.high_column, pad.low_column))
    return result


def model_binding(model):
    sections = copy.deepcopy(binary.sections(model, ()))
    header = bytearray(sections[3][0])
    header[9] = 0  # PROM address width is inactive for these PAL families.
    sections[3] = [header]
    sections[6] = [bytearray(row) for row in sections[6]]
    for row in sections[6]:
        if not row[4] and row[5] == 19:
            row[:2] = bytes(2)
    return binding(sections, profile='common')


def generate(models):
    selected = [m for m in models if m['variants'] and m['architecture'] in ('pal32vx10', 'ra8', 'ra10')]
    out, devices = ['#include "devdecode_pal_async.h"', ''], []
    for index, model in enumerate(selected):
        cells = describe(model)
        out.append(f'static const devdecode_pal_async_cell_t pal_async_{index}[] = {{')
        out.extend('    ' + initializer(cell) + ',' for cell in cells)
        out.append('};\n')
        family = 1 if model['architecture'] == 'pal32vx10' else 2
        devices.append(f'    {{"{model["mnemonic"]}", {model["fuses"]}, UINT64_C({model_binding(model)}), '
                       f'{family}, {model["package"].pins}, {len(cells)}, pal_async_{index}}},')
    out.append('const devdecode_pal_async_t fusecraft_pal_async[] = {')
    out.extend(devices or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_pal_async_count = {len(devices)};', ''])
    return '\n'.join(out)
