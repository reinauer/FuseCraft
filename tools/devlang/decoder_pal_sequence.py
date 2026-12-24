# SPDX-License-Identifier: BSD-2-Clause
"""Lower PAL storage, observation and feedback paths into decoder data."""
from . import binary
from .decoder import FIXED, binding, initializer, products, selector
from .hardware import FixedClock, Mux, Register, SignalMux, require
from .syntax import Expr, symbol

ABSENT = (FIXED, 0, 0)


def inverted(value):
    require(isinstance(value, Expr) and value.op == 'call' and
            value.args[0] == symbol('not'), 'PAL path requires an inverted source')
    return value.args[1]


def describe(model):
    require(model['architecture'] == 'pal23s8', 'unsupported PAL sequence architecture')
    result = []
    for cell in model['cells'] + model['buried']:
        reg, feedback = cell['register'], cell['feedback']
        require(isinstance(reg, Register) and isinstance(reg.clock, FixedClock) and reg.clock.edge == 'rising',
                'PAL register requires a rising physical clock')
        combinational = polarity = enable_low = pad_feedback = ABSENT
        enable, observed = (0, 0, 0), 0
        if 'pin' in cell:
            normal = cell['normal']
            require(isinstance(normal, Mux), 'PAL output requires a polarity mux')
            polarity = selector(normal.selector, 'positive')
            drive = normal.sources['positive']
            if isinstance(drive, Mux):
                require(drive.sources['registered'] == reg and drive.sources['combinational'] == reg.data,
                        'PAL output requires register and sum alternatives')
                combinational = selector(drive.selector, 'combinational')
                require(isinstance(feedback.source, Mux) and inverted(feedback.source.sources['register']) == reg,
                        'PAL feedback requires the retained register')
                pad_feedback = selector(feedback.source.selector, 'pad')
            else:
                require(drive == reg, 'PAL fixed output requires its register')
            enable = products(cell['enable'].sources['high'])
            enable_low = selector(cell['enable'].selector, 'low')
            output = cell['output']
            if isinstance(output, SignalMux):
                require(output.low == normal and output.control == model['controls']['observation'],
                        'PAL observation requires the common product and normal output')
                source = inverted(output.high)
                matches = [b['node'] for b in model['buried'] if b['register'] == source]
                require(len(matches) == 1, 'PAL observation requires one buried register')
                observed = matches[0]
        else:
            require(inverted(feedback.source) == reg, 'PAL buried feedback requires inverted Q')
        result.append((cell.get('pin', cell.get('node')), reg.clock.source,
                       feedback.high_column, feedback.low_column, products(reg.data), enable,
                       products(reg.asynchronous_reset), products(reg.synchronous_preset),
                       combinational, polarity, enable_low, pad_feedback, observed))
    return result


def generate(models):
    selected = [m for m in models if m['variants'] and m['architecture'] == 'pal23s8']
    out = ['#include "devdecode_pal_sequence.h"', '']
    devices = []
    for index, model in enumerate(selected):
        cells = describe(model)
        out.append(f'static const devdecode_pal_sequence_cell_t pal_sequence_{index}[] = {{')
        out.extend('    ' + initializer(cell) + ',' for cell in cells)
        out.append('};\n')
        signature = binding(binary.sections(model, ()), profile='common')
        devices.append(f'    {{"{model["mnemonic"]}", {model["fuses"]}, UINT64_C({signature}), '
                       f'{model["package"].pins}, {len(model["cells"])}, {len(cells)}, '
                       f'{initializer(products(model["controls"]["observation"]))}, pal_sequence_{index}}},')
    out.append('const devdecode_pal_sequence_t fusecraft_pal_sequences[] = {')
    out.extend(devices or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_pal_sequence_count = {len(devices)};', ''])
    return '\n'.join(out)
