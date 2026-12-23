#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check fusecraft.cat, the device groups generated from fusecraft.dl.

usage: devcategories.py SHARE_DIR

SHARE_DIR holds the built fusecraft.dl and fusecraft.cat. The category file
must parse, name every device of the library exactly once, place each
one through a rule of tools/devcategories.py and match what the rules
give now.
"""
from pathlib import Path
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcategories


def parse(text):
    """Parse a category file the way the GUI does: (group, name, lcc) in order."""
    text = ''.join(line + '\n' for line in text.split('\n')
                   if not line.strip().startswith('#'))
    entries = []
    for block in text.split(';'):
        block = block.strip()
        if not block:
            continue
        group, colon, body = block.partition(':')
        if not colon or not group.strip():
            raise ValueError(f'block without a group name: {block[:40]!r}')
        parts = body.split('|')
        if len(parts) > 2:
            raise ValueError(f'{group}: more than one "|"')
        for lcc, part in enumerate(parts):
            for name in part.split(','):
                name = name.strip().lower()
                if name:
                    entries.append((group.strip(), name, bool(lcc)))
    return entries


def main():
    share = Path(sys.argv[1])
    library = share / 'fusecraft.dl'
    names = devcategories.read_names(library)
    text = (share / 'fusecraft.cat').read_text(encoding='ascii')
    entries = parse(text)
    failures = []

    seen = {}
    for group, name, lcc in entries:
        if name in seen:
            failures.append(f'{name} listed twice ({seen[name]}, {group})')
        seen[name] = group
        if lcc != name.endswith('lcc'):
            failures.append(f'{name}: in the wrong package list')
    missing = [name for name in names if name not in seen]
    extra = [name for name in seen if name not in names]
    if missing:
        failures.append(f'not in fusecraft.cat: {", ".join(missing)}')
    if extra:
        failures.append(f'not in fusecraft.dl: {", ".join(extra)}')

    unplaced = [name for name in names if devcategories.classify(name) is None]
    if unplaced:
        failures.append('no rule in tools/devcategories.py places '
                        f'{", ".join(unplaced)}; add one (or list them under Other)')

    groups = []
    for group, _, _ in entries:
        if group not in groups:
            groups.append(group)
    if any(group not in devcategories.GROUPS for group in groups):
        failures.append(f'unknown groups: {groups}')
    if groups != [group for group in devcategories.GROUPS if group in groups]:
        failures.append(f'groups out of order: {groups}')
    if 'CUPL Extended' in groups:
        failures.append('fusecraft.cat still has a CUPL Extended group')

    # Parts whose group follows from FuseCraft's own family and fitter data
    expected = {
        'g16v8': 'GAL', 'g22v10lcc': 'GAL', 'g6001': 'GAL', 'g16v8hlcc': 'GAL',
        'p22v10': 'PAL', 'p1016rd8': 'PAL', 'plsi1016ld4': 'PAL', 'p64r32pga': 'PAL',
        'v750c': 'Atmel', 'v5000': 'Atmel', 'f1508ispplcc68': 'Atmel', 'f1504atj': 'Atmel',
        'p22cv10z': 'ICT PEEL', 'f7024lcc': 'ICT PEEL',
        'p7c335': 'Cypress', 'c371': 'Cypress',
        'ep600lcc': 'Altera', 'epm7128stqfp100': 'Altera', 'max5032': 'Altera',
        'xc9536xlvq44': 'Xilinx', 'xc73108pq160': 'Xilinx', 'ga3000': 'Xilinx',
        'mach211': 'AMD/Lattice MACH', 'lc4256zc-tq176': 'AMD/Lattice MACH',
        'la4032v-tq44': 'AMD/Lattice MACH',
        'plsi1016_60lj44': 'Lattice ispLSI/GDS', 'ispl3256_70lm160': 'Lattice ispLSI/GDS',
        'gds22': 'Lattice ispLSI/GDS',
        'f506lcc': 'Texas Instruments', 'f507': 'Texas Instruments', 'f839': 'Texas Instruments',
        'xl78c800': 'Exel', 'plx448': 'PLX Technology',
        'f18v8z': 'Philips/Signetics', 'f2552': 'Philips/Signetics',
        'pc508': 'Intel', 'nfx780_84': 'Intel',
        'mapl144': 'National MAPL', 'p8x12': 'QuickLogic',
        '27c256plcc': 'EPROM/PROM', 'ra13p8': 'EPROM/PROM',
        'virtual': 'Virtual', 'atfvirtual': 'Virtual',
    }
    for name, group in expected.items():
        if name in names and seen.get(name) != group:
            failures.append(f'{name}: {seen.get(name)}, expected {group}')

    # The installed file is what the rules give now
    with tempfile.TemporaryDirectory() as tmp:
        regenerated = Path(tmp) / 'fusecraft.cat'
        sys.argv = ['devcategories.py', str(library), '-o', str(regenerated), '--strict']
        if devcategories.main() != 0 or regenerated.read_text(encoding='ascii') != text:
            failures.append('fusecraft.cat differs from what tools/devcategories.py writes')

    for failure in failures:
        print(f'FAIL: {failure}')
    if failures:
        return 1
    counts = {}
    for group, _, _ in entries:
        counts[group] = counts.get(group, 0) + 1
    print(f'{len(names)} devices in {len(groups)} groups: ' +
          ', '.join(f'{group} {count}' for group, count in counts.items()))
    return 0


if __name__ == '__main__':
    sys.exit(main())
