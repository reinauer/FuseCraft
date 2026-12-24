# SPDX-License-Identifier: BSD-2-Clause
"""Generate native synthesis capabilities from validated hardware models."""
from . import binary, catalog
from .decoder import binding, initializer
from .model import call

INPUT, OUTPUT, REGISTER, TRISTATE, REGISTERED_INPUT = 1, 2, 4, 8, 16
SHARED_RESET, SHARED_ENABLE, FITTER, SYNC_PRESET = 1, 2, 4, 8


def fitter_models(entries):
    """Expose reviewed local-clock fitter contracts to the common frontend."""
    result = []
    for entry in entries:
        sections = catalog.records(entry['image'])
        tool = bytes(sections[3][0][67:80]).split(b'\0')[0]
        name = entry['name']
        if tool not in (b'find1502', b'find1504', b'find1508', b'xc95fit', b'machfitr'):
            continue
        if tool == b'xc95fit' and not name.startswith(
                ('xc9536xl', 'xc9572xl', 'xc95144xl', 'xc95288xl')):
            continue
        # machfitr also fits the MACH devices; only the ispMACH 4000 parts
        # have reviewed contracts.
        if tool == b'machfitr' and not name.startswith(('lc4', 'la4')):
            continue
        result.append(dict(name=name, architecture='rtl_fitter',
                           variants={name: ()}, sections=sections))
    return result


def fitter_binding(sections):
    """Include clock/control aliases and the selected fitter exchange ABI."""
    value = binding(sections, profile='common')
    data = bytearray(sections[3][0][12:14] + sections[3][0][67:152])
    for section in (4, 5):
        data.extend(len(sections[section]).to_bytes(4, 'little'))
        for record in sections[section]:
            data.extend(record)
    for byte in data:
        value = ((value ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return value


def generate(models):
    selected = [m for m in models if m['variants'] and m['architecture'] in
                ('gal22v10', 'gal16v8', 'gal20v8', 'pal_simple', 'pal_polarity',
                 'rtl_fitter')]
    out = ['#include "rtl_devices.h"', '']
    tables, devices = {}, []
    for model in selected:
        if model['architecture'] == 'rtl_fitter':
            sections = model['sections']
            package_pins = sections[3][0][8]
            pins = {}
            for row in sections[6]:
                pin = int.from_bytes(row[2:4], 'little')
                role = catalog.PIN_TYPES.get(row[5])
                if not 0 < pin <= package_pins or role in (
                        'ground', 'supply', 'negative_supply', 'not_connected'):
                    continue
                flags = INPUT | REGISTERED_INPUT
                if role in ('feedback', 'register_feedback', 'combinational', 'registered'):
                    flags |= OUTPUT | REGISTER | TRISTATE
                pins[pin] = pins.get(pin, 0) | flags
            rows = tuple((pin, flags, 0) for pin, flags in sorted(pins.items()))
            if rows not in tables:
                index = len(tables)
                tables[rows] = index
                out.append(f'static const rtl_pin_t rtl_pins_{index}[] = {{')
                out.extend('    ' + initializer(row) + ',' for row in rows)
                if not rows:
                    out.append('    {0},')
                out.append('};\n')
            nodes = int.from_bytes(sections[3][0][12:14], 'little')
            signature = fitter_binding(sections)
            devices.append(f'    {{"{model["name"]}", UINT64_C({signature}), '
                           f'{package_pins}, 0, 0, {FITTER}, {len(rows)}, '
                           f'rtl_pins_{tables[rows]}, {nodes}}},')
            continue
        package, architecture = model['package'], model['architecture']
        pins, clock, enable, flags = {}, 0, 0, 0
        v8 = architecture in ('gal16v8', 'gal20v8')
        register = architecture == 'gal22v10' or (v8 and model['mode'] in
                                                 ('automatic', 'registered'))
        if v8:
            modes = model['columns'] if model['mode'] == 'automatic' else {
                model['mode']: model['columns'][model['mode']]}
            for routes in modes.values():
                for pin in routes:
                    pins[pin] = [INPUT, 0]
            for pin in model['columns']['registered']:
                if pin in pins:
                    pins[pin][0] |= REGISTERED_INPUT
            if register:
                clock = package.number(call(model['global_clock'], 'pin', 1)[0])
                enable = package.number(model['enable_pin'])
                flags |= SHARED_ENABLE
        else:
            for pin in model['columns']:
                pins[pin] = [INPUT | REGISTERED_INPUT, 0]
        if architecture == 'gal22v10':
            clock = package.number(call(model['cells'][0]['register'].clock.source,
                                        'pin', 1)[0])
            flags |= SHARED_RESET
            if all(cell['register'].synchronous_preset is not None
                   for cell in model['cells']):
                flags |= SYNC_PRESET
        for cell in model['cells']:
            pin = cell['pin']
            value = pins.setdefault(pin, [0, 0])
            value[0] |= OUTPUT | (REGISTER if register else 0)
            if architecture == 'gal22v10':
                # Each macrocell feeds its pad level in combinational mode
                # or its register Q in registered mode back into the array.
                value[0] |= INPUT | REGISTERED_INPUT
            if architecture == 'gal22v10' or (v8 and model['mode'] != 'simple'):
                value[0] |= TRISTATE
            products = cell['products']
            if v8:
                products = products['registered' if register else 'combinational']
            value[1] = products.count
        # An enabled power-down input is not an ordinary array input.
        if model.get('power_down'):
            pins.pop(model['power_down']['pin'], None)
        # Fixed control pins remain assignable even without an array column.
        for physical in (clock, enable):
            if physical:
                reference = package.physical.index(physical) + 1
                pins.setdefault(reference, [0, 0])
        rows = tuple((package.number(pin), *value)
                     for pin, value in sorted(pins.items()))
        if rows not in tables:
            index = len(tables)
            tables[rows] = index
            out.append(f'static const rtl_pin_t rtl_pins_{index}[] = {{')
            out.extend('    ' + initializer(row) + ',' for row in rows)
            if not rows:
                out.append('    {0},')
            out.append('};\n')
        for name, options in model['variants'].items():
            signature = binding(binary.sections(model, options), profile='common')
            devices.append(f'    {{"{name}", UINT64_C({signature}), '
                           f'{package.pins}, {clock}, {enable}, {flags}, '
                           f'{len(rows)}, rtl_pins_{tables[rows]}, 0}},')
    out.append('const rtl_device_t fusecraft_rtl_devices[] = {')
    out.extend(devices or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_rtl_device_count = {len(devices)};', ''])
    return '\n'.join(out)
