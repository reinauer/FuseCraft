# SPDX-License-Identifier: BSD-2-Clause
"""Lower PAL feedback, clock and product controls from hardware objects."""
from . import binary
from .decoder import FIXED, binding, initializer, products, selector
from .hardware import FixedClock, Mux, Products, Register, require
from .syntax import Expr, symbol
from .model import call
import copy

PAD, QBAR, SUM = range(3)
ABSENT = (FIXED, 0, 0)


def projection(setting, predicate):
    """Find the physical selector bit implementing a Boolean choice."""
    for bit, position in enumerate(setting.positions):
        for value in (0, 1):
            if all(bool(predicate(choice)) == (((encoding >> bit) & 1) == value)
                   for choice, encoding in setting.choices.items()):
                return position, 1, value
    require(False, 'PAL control does not have an independent selector bit')


def feedback_path(source):
    if isinstance(source, Products):
        return SUM
    if source in ('qbar', 'inverted(state.q)'):
        return QBAR
    if isinstance(source, int) or (isinstance(source, str) and source.startswith('pin_level(')):
        return PAD
    if isinstance(source, Expr) and source.op == 'call' and source.args[0] == symbol('pin_level'):
        return PAD
    require(False, 'unsupported PAL feedback source')


def output_source(source):
    inverted = isinstance(source, Expr) and source.op == 'call' and source.args[0] == symbol('not')
    value = source.args[1] if inverted else source
    require(value == 'state.q' or isinstance(value, Products), 'unsupported PAL output source')
    return value == 'state.q', inverted


def describe(model):
    architecture, package = model['architecture'], model['package']
    result = []
    for cell in model['cells']:
        feedback = cell['feedback']
        enable, registered, polarity, global_enable = (0, 0, 0), ABSENT, ABSENT, ABSENT
        clock, clock_pins, enable_pin, enable_active = ABSENT, (0, 0), 0, 0
        if architecture == 'pal_g':
            source, oe, reg = cell['source'], cell['oe'], cell['register']
            require(isinstance(source, Mux) and isinstance(source.sources['registered'], Register),
                    'PAL G output requires its register source')
            require(isinstance(reg.clock, FixedClock), 'PAL G requires a fixed clock')
            registered, polarity = selector(source.selector, 'registered'), selector(cell['polarity'], 'normal')
            enable = products(oe.sources['product'])
            global_enable = selector(oe.selector, 'global_enable')
            enable_pin = package.number(oe.sources['global_enable'])
            enable_active = cell['enable_active']
            clock_pins = (package.number(reg.clock.source),) * 2
            choice = 'pad' if 'pad' in feedback.source.sources else 'combinational'
            feedback_select = selector(feedback.source.selector, choice)
            other = next(k for k in feedback.source.sources if k != choice)
            paths = (feedback_path(feedback.source.sources[other]), feedback_path(feedback.source.sources[choice])) * 2
        elif architecture == 'pal26v12':
            reg = cell['register']
            registered = projection(cell['output'].selector, lambda choice: output_source(cell['output'].sources[choice])[0])
            polarity = projection(cell['output'].selector, lambda choice: not output_source(cell['output'].sources[choice])[1])
            enable = products(cell['enable'])
            clock_mux = reg.clock
            require(isinstance(clock_mux, Mux) and len(clock_mux.selector.positions) == 1,
                    'PAL clock requires one selector bit')
            clocks = [None, None]
            for choice, source in clock_mux.sources.items():
                require(isinstance(source, FixedClock), 'PAL clock requires physical pins')
                clocks[clock_mux.selector.encode(choice)] = package.number(source.source)
            require(all(pin is not None for pin in clocks), 'incomplete PAL clock choices')
            clock = clock_mux.selector.positions[0], 1, 1
            clock_pins = tuple(clocks)
            paths = []
            for registered_output in (False, True):
                choices = [path for choice, path in feedback.source.sources.items()
                           if output_source(cell['output'].sources[choice])[0] == registered_output]
                require(choices and all(path == choices[0] for path in choices), 'feedback depends on output polarity')
                mux = choices[0]
                feedback_select = selector(mux.selector, 'automatic')
                paths.extend(feedback_path(mux.sources[choice]) for choice in ('opposite', 'automatic'))
            paths = tuple(paths)
        elif architecture in ('pal18p8', 'pal18u8'):
            source = cell['output'].sources['normal']
            polarity = selector(cell['output'].selector, 'normal')
            enable = products(cell['enable'])
            feedback_select = ABSENT
            if isinstance(source, Mux):
                reg = source.sources['registered']
                require(isinstance(reg, Register) and isinstance(reg.clock, FixedClock),
                        'PAL universal output requires its physical-clock register')
                registered = selector(source.selector, 'registered')
                clock_pins = (package.number(reg.clock.source),) * 2
                oe = cell['output_enable']
                global_enable = selector(oe.selector, 'global_pin')
                enable_pin = package.number(call(call(oe.sources['global_pin'], 'inverted', 1)[0], 'pin', 1)[0])
                paths = tuple(feedback_path(feedback.source.sources[choice])
                              for choice in ('combinational', 'combinational', 'registered', 'registered'))
            else:
                require(source == cell['products'], 'PAL combinational output requires its sum')
                paths = (feedback_path(feedback.source),) * 4
        else:
            require(architecture == 'pal18n8', 'unsupported PAL control architecture')
            feedback_select = selector(feedback.source.selector, 'sum')
            paths = (feedback_path(feedback.source.sources['pad']), feedback_path(feedback.source.sources['sum'])) * 2
        result.append((package.number(cell['pin']), products(cell['products']), enable,
                       registered, polarity, global_enable, feedback_select, clock,
                       clock_pins, enable_pin, enable_active,
                       feedback.high_column, feedback.low_column, paths))
    return result


def model_binding(model):
    sections = binary.sections(model, ())
    if model['architecture'] in ('pal18p8', 'pal18u8'):
        sections = copy.deepcopy(sections)
        header = bytearray(sections[3][0])
        header[9] = 0  # Inactive PROM address width.
        sections[3] = [header]
    if model['architecture'] == 'pal18n8':
        # This interface has no connection groups. Compiler line numbers
        # do not bind signals; the pin and extension identify each view.
        sections = copy.deepcopy(sections)
        pins = []
        for row in sections[6]:
            pin = bytearray(row)
            pin[:2] = pin[2:4]
            pins.append(pin)
        sections[6] = sorted(pins, key=lambda p: (int.from_bytes(p[2:4], 'little'), p[4]))
    return binding(sections, profile='common')


def generate(models):
    selected = [m for m in models if m['variants'] and
                m['architecture'] in ('pal_g', 'pal26v12', 'pal18n8', 'pal18p8', 'pal18u8')]
    out = ['#include "devdecode_pal_controls.h"', '']
    devices = []
    families = {'pal_g': 1, 'pal26v12': 2, 'pal18n8': 3, 'pal18p8': 4, 'pal18u8': 4}
    for index, model in enumerate(selected):
        cells = describe(model)
        out.append(f'static const devdecode_pal_cell_t pal_cells_{index}[] = {{')
        out.extend('    ' + initializer(cell) + ',' for cell in cells)
        out.append('};\n')
        signature = model_binding(model)
        devices.append(f'    {{"{model["mnemonic"]}", {model["fuses"]}, UINT64_C({signature}), '
                       f'{families[model["architecture"]]}, {model["package"].pins}, {len(cells)}, pal_cells_{index}}},')
    out.append('const devdecode_pal_controls_t fusecraft_pal_controls[] = {')
    out.extend(devices or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_pal_control_count = {len(devices)};', ''])
    return '\n'.join(out)
