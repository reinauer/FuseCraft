# SPDX-License-Identifier: BSD-2-Clause
"""Lower independently selected internal feedback paths for the decoder."""
from . import binary
from .hardware import Mux, require
from .syntax import symbol

PAD, SUM, QBAR, INVALID = 0, 1, 2, 255


def source(value, state, pin):
    if isinstance(value, Mux):
        encoded = state[value.selector.positions]
        choices = [key for key, code in value.selector.choices.items() if code == encoded]
        return source(value.sources[choices[0]], state, pin) if choices else INVALID
    if isinstance(value, str):
        value = symbol(value)
    if value == symbol(f'pin_level({pin})'):
        return PAD
    if value == symbol('sum'):
        return SUM
    if value == symbol('inverted(state.q)'):
        return QBAR
    require(False, 'unsupported internal feedback source')


def describe(model):
    package = model['package']
    result = []
    for index, cell in enumerate(model['cells']):
        if model['architecture'] == 'peel':
            output = tuple(sorted(cell['polarity'].positions + cell['output_type'].positions))
            feedback = cell['feedback']['registered'].selector
        else:
            output = cell['mode'].positions
            feedback = cell['feedback_select']
        require(len(output) == 2 and output[1] == output[0] + 1,
                'feedback decoder requires two adjacent output bits')
        require(len(feedback.positions) <= 2 and feedback.positions ==
                tuple(range(feedback.positions[0], feedback.positions[0] + len(feedback.positions))),
                'feedback decoder requires one or two adjacent feedback bits')
        rows = []
        for mode in range(4):
            if model['architecture'] == 'peel':
                kind = cell['output_type']
                value = (mode >> (kind.positions[0] - output[0])) & 1
                mux = cell['feedback']['registered' if value == kind.encode('registered') else 'combinational']
            else:
                mux = cell['feedback'].source
            rows.append(tuple(source(mux, {output: mode, feedback.positions: value}, cell['pin'])
                              if value < 1 << len(feedback.positions) else INVALID
                              for value in range(4)))
        # Private simulator storage is numbered in physical macrocell order.
        result.append((package.number(cell['pin']), package.pins + index + 1,
                       output[0], feedback.positions[0], len(feedback.positions), tuple(rows)))
    return result


def generate(models):
    from .decoder import binding, initializer
    selected = [model for model in models if model['variants'] and
                model['architecture'] in ('peel', 'pal22vp10')]
    out = ['#include "devdecode_feedback.h"', '']
    devices = []
    for index, model in enumerate(selected):
        cells = describe(model)
        out.append(f'static const devdecode_feedback_cell_t feedback_cells_{index}[] = {{')
        out.extend('    ' + initializer(cell) + ',' for cell in cells)
        out.append('};\n')
        for name, options in model['variants'].items():
            signature = binding(binary.sections(model, options), profile='common')
            devices.append(f'    {{"{name}", {model["fuses"]}, UINT64_C({signature}), '
                           f'{model["package"].pins}, {len(cells)}, feedback_cells_{index}}},')
    out.append('const devdecode_feedback_device_t fusecraft_feedback_decoders[] = {')
    out.extend(devices or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_feedback_decoder_count = {len(devices)};', ''])
    return '\n'.join(out).encode('ascii')
