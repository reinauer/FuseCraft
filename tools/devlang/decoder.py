# SPDX-License-Identifier: BSD-2-Clause
"""Generate compact decoder data from validated hardware objects."""
from . import binary
from .hardware import Mux, Products, Selector, require
import struct

FIXED = 0xffffffff


def binding(sections, profile='atf'):
    """Runtime-used DL fields, in reader order; see devdecode_binding()."""
    require(profile in ('common', 'atf'), 'unknown decoder binding profile')
    h = sections[3][0]
    data = bytearray(h[8:10] + h[17:19] + h[21:28] + h[46:51] + h[61:67])
    data.extend(struct.pack('<BI', 6, len(sections[6])))
    unordered = []
    for row in sections[6]:
        p = bytearray(row)
        p[9] = 0
        if profile == 'atf' and p[4] == 36:
            p[11] = 0
        if not p[11]:
            p[10] = 0
            p[12:16] = bytes(4)
        if profile == 'atf' and h[8] == 24 and int.from_bytes(h[21:25], 'little') == 14435 and p[2:9] == bytes([20,0,0,23,27,54,54]):
            p[8] = 55
        if profile == 'atf' and not p[4] and p[5] in (2, 3, 19):
            p[:2] = bytes(2)
            unordered.append(p)
            continue
        data.extend(p)
    data.extend(b''.join(sorted(unordered)))
    data.extend(struct.pack('<BI', 7, len(sections[7])))
    unordered = []
    for row in sections[7]:
        n = bytearray(row)
        n[26] = 0
        if not n[27] and n[4] != 14:
            n[10:14] = bytes(4)
        if not n[29]:
            n[9] = 0
            n[18:22] = bytes(4)
        if not n[30] and n[4] != 42:
            n[22:26] = bytes(4)
        if n[4] == 14:
            n[2] = n[3] = n[5] = 0
        if profile == 'atf' and n[4] == 3:
            unordered.append(n)
            continue
        data.extend(n)
    data.extend(b''.join(sorted(unordered)))
    data.extend(struct.pack('<BI', 10, len(sections[10])))
    for row in sections[10]:
        c = bytearray(row)
        c[6] = 0
        data.extend(c)
    value = 14695981039346656037
    for byte in data:
        value = ((value ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return value


def selector(value, choice):
    if not isinstance(value, Selector):
        return (FIXED, 0, 0)
    require(value.positions == tuple(range(value.positions[0],
                                          value.positions[0] + len(value.positions))),
            'decoder requires adjacent selector bits')
    return value.positions[0], len(value.positions), value.encode(choice)


def products(value):
    return value.first_fuse, value.count, value.array.columns


def row_mask(value, start, state):
    if value is None:
        return FIXED
    if isinstance(value, Products):
        first = value.first_row - start
        require(0 <= first and first + value.count <= 16, 'decoder product mask exceeds sixteen rows')
        return ((1 << value.count) - 1) << first
    if isinstance(value, Mux):
        raw = state[value.selector.positions]
        choices = [name for name, encoding in value.selector.choices.items() if encoding == raw]
        return row_mask(value.sources[choices[0]], start, state) if choices else FIXED
    if isinstance(value, tuple) and value[0] == 'sum':
        result = 0
        for part in value[1:]:
            result |= row_mask(part, start, state)
        return result
    if isinstance(value, tuple) and value[0] == 'selected':
        return row_mask(value[1], start, state) if state[value[2]] else 0
    require(False, 'unsupported decoder routing expression')


def describe(model):
    require(model['architecture'] in ('atf750c', 'atf2500'), 'unsupported generated decoder architecture')
    small = model['architecture'] == 'atf750c'
    package, logic = model['package'], model['array']
    result = []
    for cell in model['cells']:
        settings = cell['selectors']
        start = cell['start'] if small else cell['first_row']
        banks = ([cell['products']['first_half'], cell['products']['second_half']] if small else
                 [cell['products'][name] for name in ('first_sum', 'middle_sum', 'last_sum')])
        bank = logic.product(start, sum(p.count for p in banks))
        regs = []
        for role in ('primary', 'secondary'):
            reg, feedback = cell['registers'][role], cell['feedbacks' if small else 'feedback'][role]
            clock = reg.clock
            selected = isinstance(clock, Mux)
            clock_terms = clock.sources['product_term'] if selected else clock.source
            # The model's global clock source is a pin(...) expression.
            global_source = clock.sources['global_pin' if small else 'gated_global'] if selected else None
            clock_pin = package.number(global_source.args[1] if small else global_source[2][1]) if selected else 0
            data = ((bank if role == 'primary' else cell['products']['second_half']) if small else
                    cell['products']['middle_sum' if role == 'primary' else 'last_sum'])
            regs.append((package.number(feedback.alias), feedback.high_column, feedback.low_column,
                         selector(reg.kind, 't'), selector(clock.selector, 'global_pin' if small else 'gated_global') if selected else (FIXED, 0, 0),
                         products(data), products(reg.asynchronous_reset), products(reg.synchronous_preset),
                         products(clock_terms), clock_pin, int(selected and not small)))
        masks = []
        for toggle in range(2):
            for output in range(2):
                for route in range(1 << len(settings['term_routing'].positions)):
                    expression = cell['routing']['primary'] if small else cell['routing'][
                        'combinational' if output else 'registered']
                    masks.append(row_mask(expression, start,
                        {settings['term_routing'].positions: route, 'secondary.type.t': toggle}))
        masks += [FIXED] * (16 - len(masks))
        result.append((package.number(cell['pin']), selector(settings['output_source'], 'combinational'),
                       selector(settings['output_polarity'], 'normal'),
                       selector(settings['term_routing'], 'separate' if small else 'combined'),
                       products(bank), products(cell['products']['output_enable']),
                       tuple(regs), tuple(masks),
                       sum(1 << value for choice, value in settings['term_routing'].choices.items()
                           if not small and isinstance(cell['feedback']['secondary'].source, Mux) and
                           isinstance(cell['feedback']['secondary'].source.sources[choice], Products))))
    return result


def initializer(value):
    if isinstance(value, (tuple, list)):
        return '{' + ', '.join(initializer(v) for v in value) + '}'
    return str(value) + ('u' if value == FIXED else '')


def generate(models):
    selected = [m for m in models if m['variants'] and
                m['architecture'] in ('atf750c', 'atf2500')]
    out = ['/* Generated from validated device models; do not edit. */',
           '#include "devdecode.h"', '']
    devices = []
    for index, model in enumerate(selected):
        cells = describe(model)
        out.append(f'static const devdecode_cell_t cells_{index}[] = {{')
        out.extend('    ' + initializer(cell) + ',' for cell in cells)
        out.append('};\n')
        package = model['package']
        pd, keeper = model.get('power_down'), model['keeper']
        family = 750 if model['architecture'] == 'atf750c' else 2500
        for name, options in model['variants'].items():
            signature = binding(binary.sections(model, options))
            pd_selector = (pd['fuse'], 1, pd['pin_controlled']) if pd else (FIXED, 0, 0)
            keeper_selector = (keeper['fuse'], 1, keeper['enabled']) if keeper else (FIXED, 0, 0)
            pp = (package.number(pd['control_pin']), *model['columns'][pd['control_pin']]) if pd else (0, 0, 0)
            devices.append(f'    {{"{name}", {model["fuses"]}, UINT64_C({signature}), {family}, '
                           f'{package.pins}, {len(cells)}, cells_{index}, '
                           f'{initializer(pd_selector)}, {initializer(keeper_selector)}, '
                           f'{pp[0]}, {pp[1]}, {pp[2]}, '
                           f'{options[0] if pd else 0}, {options[-1] if keeper else 0}}},')
    out.append('const devdecode_device_t fusecraft_decoders[] = {')
    out.extend(devices or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_decoder_count = {len(devices)};', ''])
    from .decoder_feedback import generate as generate_feedback
    from .decoder_v8 import generate as generate_v8
    from .decoder_generic import generate as generate_generic
    out.append(generate_v8(models))
    out.append(generate_generic(models))
    from . import decoder_pal_controls, decoder_pal_sequence, decoder_pal_async, decoder_m16, decoder_pal_v
    out.append(decoder_pal_controls.generate(models))
    out.append(decoder_pal_sequence.generate(models))
    out.append(decoder_pal_async.generate(models))
    out.append(decoder_m16.generate(models))
    out.append(decoder_pal_v.generate(models))
    from .decoder_pls import generate as generate_pls
    from .decoder_plc import generate as generate_plc
    out.append(generate_plc(models))
    from .decoder_xv import generate as generate_xv
    out.append(generate_xv(models))
    from .decoder_plane import generate as generate_plane
    out.append(generate_plane(models))
    from .decoder_ecl import generate as generate_ecl
    out.append(generate_ecl(models))
    from .decoder_latch import generate as generate_latch
    out.append(generate_latch(models))
    from .decoder_v5000 import generate as generate_v5000
    from .rtl import generate as generate_rtl
    out.append(generate_rtl(models))
    return '\n'.join(out).encode('ascii') + generate_feedback(models) + generate_pls(models) + generate_v5000(models)
