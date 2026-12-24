# SPDX-License-Identifier: BSD-2-Clause
"""Lower shared product banks and separate output routing matrices."""
import copy

from . import binary
from . import decoder_megapal as megapal
from .decoder import binding, initializer, products, selector
from .hardware import Array
from .model import call, require
from .syntax import symbol


def inverted(expression, source):
    if expression == source:
        return 0
    require(call(expression, 'not', 1)[0] == source, 'invalid register feedback source')
    return 1


def interface_binding(model):
    sections = copy.deepcopy(binary.sections(model, ()))
    sections[7] = [bytearray(r) for r in sections[7]]
    for record in sections[7]:
        if record[36] == 2 and not any(record[4:36] + record[37:]):
            record[:4] = bytes(4)
    return binding(sections, profile='common')


def emit(out, sets, devices, m, fuses, cells, banks, routes, fields):
    values = dict(cell=tuple(cells), bank=tuple(banks), route=routes)
    for kind, rows in values.items():
        if rows not in sets[kind]:
            index = len(sets[kind]); sets[kind][rows] = index
            out.append(f'static const devdecode_plane_{kind}_t plane_{kind}_{index}[] = {{')
            out.extend('    ' + initializer(row) + ',' for row in rows)
            out.append('};\n')
    signature = interface_binding(m)
    devices.append(f'    {{"{m["mnemonic"]}", {fuses}, UINT64_C({signature}), '
                   + ', '.join(initializer(v) for v in fields) + ', '
                   + ', '.join(f'plane_{kind}_{sets[kind][values[kind]]}' for kind in ('cell', 'bank', 'route')) + '},')


def generate(models):
    selected = [m for m in models if m['variants'] and m['architecture'] in ('pal_shared', 'pal_steering',
                'pls100', 'pls153', 'pls161', 'pls173', 'pls151')]
    selected += [m for m in models if m['variants'] and m['architecture'] == 'native_graph' and
                 m['mnemonic'] in megapal.NAMES]
    out = ['#include "devdecode_plane.h"', '']
    sets = {kind: {} for kind in ('cell', 'bank', 'route')}
    devices = []
    for m in selected:
        if m['architecture'] == 'native_graph':
            fuses, pins, cells, banks, routes = megapal.describe(m)
            family = next(b for b in m['declarations'] if b.kind == 'compiler').fields['family']
            # Non-exclusive steering (both intact fuses feed both sums),
            # registers start low (the record's power_up, which describe
            # requires), no latch gates or PLA enable.
            emit(out, sets, devices, m, fuses, cells, banks, routes,
                 (fuses, pins, family, 0, 1, 0, 0, len(cells), len(banks), len(routes)))
            continue
        package = m['package']
        shared = m['architecture'] == 'pal_shared'
        pla = m['architecture'] in ('pls100', 'pls153', 'pls161', 'pls173')
        gates = m['architecture'] == 'pls151'
        gated = m.get('gated', False)
        absent = (0xffffffff, 0, 0)
        cells, banks = [], []
        if pla or gates:
            if pla:
                array = m['array']
                width = m['input_width']
                banks.append(((array.first_fuse, array.rows, width),
                              (array.first_fuse + width, array.rows, array.columns - width),
                              array.connected, array.columns, array.columns))
            for index, cell in enumerate(m['cells']):
                if gates:
                    terms = cell['products']
                    banks.append((products(terms), (0, 0, 0), 0, terms.array.columns, 0))
                    enable = products(m['controls'][cell['bank']]['product'])
                    direction = selector(cell['enable'].selector, 'input')
                else:
                    enable = products(cell['enable']) if cell['enable'] else (0, 0, 0)
                    direction = absent
                cells.append((package.number(cell['pin']), index if gates else 0,
                              0 if gates else cell['or_column'], 0, 0,
                              selector(cell['polarity'], 'active_high'), absent, direction,
                              enable, 0, 0, absent, 0, 0, 0, 0))
            routes = tuple((package.number(pin), high, low) for pin, (high, low) in m['columns'].items())
        else:
            for index, bank in enumerate(m['banks']):
                route = bank['routing']
                if isinstance(route, Array):
                    route = route.product(0, route.rows)
                banks.append((products(bank['products']), products(route) if route else (0, 0, 0),
                              route.array.connected if route else 0, bank['products'].array.columns,
                              route.array.columns if route else 0))
                for column, cell in enumerate(bank['cells']):
                    registered = shared and cell['registered']
                    gate = package.number(call(cell['register'].clock, 'pin_low', 1)[0]) if gated else 0
                    cells.append((package.number(cell['pin']), index, column, 1 if registered else 0, gate,
                                  selector(cell['polarity'], 'normal') if not gated else absent,
                                  selector(cell['mode'], 'latched') if gated else absent, absent,
                                  products(cell['enable']) if shared and cell['enable'] else (0, 0, 0),
                                  inverted(cell['feedback'], symbol('state.q')) if registered else 0,
                                  inverted(cell['output']['source'], symbol('state.q')) if registered else 0,
                                  absent, 0, 0, 0, 0))
            routes = tuple((package.number(pin), 2 * i, 2 * i + 1) for i, pin in enumerate(m['sources']))
        fields = (m['unused'][0] if m.get('unused') else m['fuses'], package.pins,
                  3 if pla else 0 if gates else 2 if shared and m['routing'] == 'shared' else 1,
                  int(not pla and not gates and (not shared or m['routing'] == 'exclusive')),
                  int(m.get('power_up') == 'low'), int(gated),
                  package.number(m['global_enable']) if pla and m['global_enable'] else 0,
                  len(cells), len(banks), len(routes))
        emit(out, sets, devices, m, m['fuses'], cells, banks, routes, fields)
    out.append('const devdecode_plane_t fusecraft_plane_decoders[] = {')
    out.extend(devices or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_plane_decoder_count = {len(devices)};', ''])
    return '\n'.join(out)
