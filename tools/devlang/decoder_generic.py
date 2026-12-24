# SPDX-License-Identifier: BSD-2-Clause
"""Decoder capabilities for families whose live graph comes from DL."""
from .decoder import FIXED, initializer
from .syntax import symbol

ARCHITECTURES = {
    'gal22v10', 'gal26cv12', 'gal24', 'pal18v8', 'pal_simple', 'pal_polarity',
    'pal_fixed', 'pal24', 'pal19', 'pal_complementary', 'pal16rp', 'pal20rp',
    'pal20rp_enhanced', 'pal20x', 'pal20xrp', 'pal22xp10', 'pal22p10', 'pal22rx8',
    'pls103', 'pls162', 'pls163',
}


def generate(models):
    out = ['#include "devdecode_generic.h"', '',
           'const devdecode_generic_t fusecraft_generic_decoders[] = {']
    count = 0
    for m in models:
        arch = m['architecture']
        if arch not in ARCHITECTURES:
            continue
        flags = 0
        if arch == 'pal_simple':
            flags |= 1
        if arch in ('pal_fixed', 'pal24', 'pal19', 'pal16rp', 'pal20rp',
                    'pal20rp_enhanced', 'pal20x', 'pal20xrp') or (
                    arch == 'pal_complementary' and len(m['package'].physical) == 24):
            flags |= 2
        if arch in ('pal_polarity', 'pal22p10', 'pls103', 'pls162', 'pls163'):
            flags |= 4
        if arch == 'pal19':
            flags |= 8
        if arch == 'pal20x':
            flags |= 16
        if arch == 'pal20xrp':
            flags |= 32
        if arch == 'pal22xp10':
            flags |= 64
        if arch == 'pal22rx8':
            flags |= 128
        enable = m['package'].number(m['enable']) if arch in ('pls103', 'pls162', 'pls163') else 0
        pd = m.get('power_down')
        power = (((pd['fuse'], 1, pd['value']), m['package'].number(pd['pin']),
                  *m['columns'][pd['pin']]) if pd else ((FIXED, 0, 0), 0, 0, 0))
        signature = m.get('signature') or {}
        storage = m.get('storage')
        control = m['package'].number(storage['control']) if storage else 0
        tail = signature.get('first_fuse', 0) if (signature.get('bits', 0) and
                signature.get('encoding') != symbol('unresolved') and
                signature['first_fuse'] + signature['bits'] == m['fuses']) else 0
        for name in m['variants']:
            # The one-product NAND profile uses the ordinary sum decoder;
            # its input views are not fixed-PAL placeholder records.
            capabilities = 0 if name == 'p16n8' else flags
            out.append(f'    {{"{name}", {m["fuses"]}, {tail}, {m["package"].pins}, {capabilities}, {control}, {enable}, '
                       + initializer(power) + '},')
            count += 1
    if not count:
        out.append('    {0},')
    out.extend(['};', f'const size_t fusecraft_generic_decoder_count = {count};', ''])
    return '\n'.join(out)
