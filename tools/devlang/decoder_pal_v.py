# SPDX-License-Identifier: BSD-2-Clause
"""Generate fixed mode controls and bindings of named native interfaces.

The P-series V views fix their mode bits. GAL18V10 has no mode fuses: its
entry only binds the live library records that drive its decoding.
"""
from . import binary, catalog
from .decoder import binding, initializer
from .hardware import Array, Selector, require
from .syntax import symbol

MODED = {'p10p8v', 'p12p6v', 'p14p4v', 'p16p2v',
         'p16p8v', 'p16rp4v', 'p16rp6v', 'p16rp8v'}
# Every fuse is a product, a cell selector or the electronic signature.
UNMODED = {'g18v10'}
NAMES = MODED | UNMODED
CONTROLS = {'oe', 'ar', 'sp'}


def describe(model):
    graph, declarations = model['graph'], model['declarations']
    fields = {b.kind: b.fields for b in declarations if b.kind in ('package', 'fuses')}
    count = fields['fuses']['count']
    writable = set()
    for name, geometry in graph.arrays.items():
        require(geometry.get('or_columns', 0) == 0, 'P-series V arrays have fixed sum routing')
        array = Array(name, geometry['rows'], geometry['columns'], geometry['first_fuse'])
        writable.update(range(array.first_fuse, array.first_fuse + array.fuse_count))
    for block in declarations:
        if block.kind == 'signature':
            first = block.fields['first_fuse']
            writable.update(range(first, first + block.fields['bits']))
        if block.kind != 'cell':
            continue
        for view in block.children:
            if view.kind == 'products':
                continue
            if view.kind == 'control':
                # Enables, reset and preset are product terms with no
                # fuse of their own.
                require(view.fields.get('function') in {symbol(c) for c in CONTROLS} and
                        not view.all('selector'), 'P-series V controls are product terms')
                continue
            # Register and pad cells select only their polarity; the
            # library-driven decoder reads the storage they declare.
            require(view.kind in ('combinational', 'register'),
                    'P-series V cells must be combinational or registered')
            require(not view.all('configuration'), 'P-series V cells have only polarity selection')
            for control in view.all('selector'):
                f = control.fields
                bits, first, gap = f.get('bits', 0), f.get('first_fuse', 0), f.get('gap', 0)
                require(bits > 0, 'P-series V polarity needs an encoded choice')
                selector = Selector(tuple(first + i + (gap if i else 0) for i in range(bits)),
                                    {'selected': f.get('value', 0)})
                writable.update(selector.positions)
    fixed = {}
    for block in declarations:
        if block.kind != 'initialize':
            continue
        for position in range(block.fields.get('first_fuse', 0), block.fields.get('last_fuse', 0) + 1):
            if position in writable:
                continue
            value = block.fields.get('value', 0)
            require(position not in fixed or fixed[position] == value, 'conflicting P-series V mode defaults')
            fixed[position] = value
    require(bool(fixed) == (model['mnemonic'] in MODED) and
            writable | fixed.keys() == set(range(count)),
            'P-series V mode, polarity and products must cover the fuse map')
    modes = []
    for position, value in sorted(fixed.items()):
        if modes and modes[-1][1] + 1 == position and modes[-1][2] == value:
            modes[-1] = modes[-1][0], position, value
        else:
            modes.append((position, position, value))
    return count, fields['package']['pins'], modes


def generate(models):
    out, entries = ['#include "devdecode_pal_v.h"', ''], []
    selected = [m for m in models if m['architecture'] == 'native_graph' and
                m['mnemonic'] in NAMES and m['variants']]
    for i, model in enumerate(selected):
        fuses, pins, modes = describe(model)
        table = 'NULL'
        if modes:
            table = f'pal_v_mode_{i}'
            out.append(f'static const devdecode_pal_v_mode_t {table}[] = {{')
            out.extend('    ' + initializer(value) + ',' for value in modes)
            out.append('};\n')
        signature = binding(binary.sections(model, ()), profile='common')
        entries.append(f'    {{"{model["mnemonic"]}", {fuses}, UINT64_C({signature}), '
                       f'{pins}, {len(modes)}, {table}}},')
    out.append('const devdecode_pal_v_t fusecraft_pal_v_decoders[] = {')
    out.extend(entries or ['    {0},'])
    out.extend(['};', f'const size_t fusecraft_pal_v_decoder_count = {len(entries)};', ''])
    return '\n'.join(out)
