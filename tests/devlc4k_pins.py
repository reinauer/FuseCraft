#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Hold the ispMACH 4000 catalog entries to the device tables of src/lc4k.

Every part of lc4k_tables.c in a TQFP package has an entry named as
lc4k_short_name() names it (lc4064ze-tq100); ball-grid packages have
none. An entry has the package's pin count, the die's fuse count and its
macrocells as internal nodes, and names machfitr as its fitter (the
fitter PLA with #AMD keywords). Its pins have the views of their pads:
an I/O pin the combinational, registered and buried-register views; an
I/O cell bonded as input only and a dedicated input the input view; a
clock pin the input and clock views; ground, supply and the four JTAG
pins one view of ground or supply; an unconnected pin the not-connected
view. Buried nodes follow the last pin, one per macrocell.
"""
import json
from pathlib import Path
import re
import struct
import sys

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile  # noqa: E402
from devlang import catalog  # noqa: E402

TABLES = ROOT / 'src/lc4k/lc4k_tables.c'
NONE, INT = 0, 38           # pin functions: none and .int
VIEWS = {
    'IO': {(NONE, 'combinational'), (NONE, 'registered'), (INT, 'registered')},
    'INPUT': {(NONE, 'input')},
    'CLK': {(NONE, 'input'), (NONE, 'clock_input')},
    'GND': {(NONE, 'ground')}, 'GNDIO': {(NONE, 'ground')},
    'TCK': {(NONE, 'ground')}, 'TDI': {(NONE, 'ground')},
    'TDO': {(NONE, 'ground')}, 'TMS': {(NONE, 'ground')},
    'VCC': {(NONE, 'supply')}, 'VCCIO': {(NONE, 'supply')},
    'NC': {(NONE, 'not_connected')},
}


def tables():
    """[(short name, pins, fuses, macrocells, [pad kind per pin])] of the
    TQFP parts"""
    text = TABLES.read_text()
    dies = {m.group(1): (int(m.group(2)), int(m.group(3)) * int(m.group(4))) for m in re.finditer(
        r'const Lc4kDie (\w+) = \{\s*"[^"]*", (\d+), (\d+), (\d+),', text)}
    pins = {}
    for m in re.finditer(r'static const Lc4kPin (\w+)\[\] = \{(.*?)\n\};', text, re.S):
        pins[m.group(1)] = [(int(n), kind, int(only)) for n, kind, only in re.findall(
            r'\{"(\w+)", LC4K_PAD_(\w+), \d+, (\d+), \d+\}', m.group(2)) if n.isdigit()]
    packages = {}
    for m in re.finditer(r'static const Lc4kPackage (\w+)\[\] = \{(.*?)\n\};', text, re.S):
        packages[m.group(1)] = re.findall(
            r'\{"(\w+)", "\w*", "\w*", (\d+), (\d+), (\w+)\}', m.group(2))
    parts = []
    for m in re.finditer(r'\{"(L[CA]4\d+\w*)", &(\w+), LC4K_SERIES_\w+, 0x\w+, 0x\w+,\s*(\w+), \d+\}',
                         text):
        glbs, fuses = dies[m.group(2)]
        for package, count, balls, table in packages[m.group(3)]:
            if int(balls):
                continue
            kinds = {n: 'INPUT' if kind == 'IO' and only else 'INPUT' if kind == 'IN' else kind
                     for n, kind, only in pins[table]}
            assert sorted(kinds) == list(range(1, int(count) + 1)), (m.group(1), package)
            parts.append(('%s-%s' % (m.group(1).lower(), package), int(count), fuses,
                          16 * glbs, kinds))
    return parts


def main():
    parts = tables()
    assert len(parts) == 60, len(parts)
    entries = {e['name']: e for e in catalog.entries(devcompile.compile_directory(ROOT / 'devices'))}
    family = {n for n in entries if re.fullmatch(r'l[ca]4\d+\w*-\w+', n)}
    assert family == {p[0] for p in parts}, family ^ {p[0] for p in parts}
    # The catalog lists them in the order of their fitter families.
    catalog_order = [e['name'] for e in json.loads(
        (ROOT / 'devices/cpld/manifest.json').read_text())['entries'] if e['name'] in family]
    registered = [d for f in json.loads((ROOT / 'devices/manifest.json').read_text())['fitters']
                  for d in f['devices'] if d in family]
    assert catalog_order == registered
    for name, count, fuses, macrocells, kinds in parts:
        sections = catalog.records(entries[name]['image'])
        header = sections[3][0]
        assert header[8] == count, name
        assert struct.unpack_from('<H', header, 12)[0] == macrocells, name
        assert header[17] == 9 and header[18] == 10, name
        assert bytes(header[67:80]).split(b'\0')[0] == b'machfitr', name
        assert struct.unpack_from('<I', header, 21)[0] == fuses, name
        views = {}
        for row in sections[6]:
            line, pin = struct.unpack_from('<HH', row)
            assert line == pin, (name, pin)
            views.setdefault(pin, set()).add((row[4], catalog.PIN_TYPES[row[5]]))
        assert views.pop(0) == {(NONE, 'not_connected')}, name
        last = count + macrocells
        for pin in range(count + 1, last + 1):
            assert views.pop(pin) == {(NONE, 'register_feedback')}, (name, pin)
        assert sorted(views) == list(range(1, count + 1)), name
        for pin, kind in kinds.items():
            assert views[pin] == VIEWS[kind], (name, pin, kind, views[pin])
    print(f'PASS: {len(parts)} ispMACH 4000 entries match the pins of their packages')


if __name__ == '__main__':
    main()
