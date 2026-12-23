#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PLS157 register-enable banks use their numbered hardware fuse pairs."""
import copy
import itertools
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog
from devlang.compare import u16, u32
from defects import fuses

# Data I/O Logic Diagram Package, September 1990, F157, printed page 49.
# EA controls F0..F3 (pins 13..16), EB controls F4/F5 (pins 17/18).
ENABLE_FIRST = {pin: 2106 if pin < 17 else 2104 for pin in range(13, 19)}


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    original = catalog.entries(devcompile.compile_directory(
        ROOT / 'devices', ['f157'], hardware=False))[0]
    before = catalog.records(original['image'])
    expected = copy.deepcopy(before)
    changed = []
    for i, node in enumerate(expected[7]):
        pin = u16(node, 2)
        if node[4] == 2 and pin in ENABLE_FIRST:
            assert u32(node, 10) == (2104 if pin < 17 else 2106)
            struct.pack_into('<I', node, 10, ENABLE_FIRST[pin])
            changed.append(i)
    assert len(changed) == 6
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='pls157-enable-') as temp:
        work = Path(temp)

        def run(tool, args):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            result = subprocess.run([str(exe), *map(str, args)], cwd=work,
                                    env=env, capture_output=True, text=True,
                                    timeout=30)
            checks += 1
            assert result.returncode == 0, (args, result.stdout, result.stderr)

        def load(records, name='f157'):
            custom = work / 'custom.dl'
            data = catalog.pack_library([dict(original, name=name,
                                              image=binary.image(records))])
            custom.write_bytes(data)
            run('devlib_read_test', [custom, name, work / 'loaded.image'])
            assert custom.read_bytes() == data
            return catalog.records((work / 'loaded.image').read_bytes())

        assert load(before) == expected
        assert load(before, 'F157') == expected
        assert load(before, 'f157_other') == before
        assert load(expected) == expected
        reversed_before, reversed_expected = copy.deepcopy(before), copy.deepcopy(expected)
        reversed_before[7].reverse()
        reversed_expected[7].reverse()
        assert load(reversed_before) == reversed_expected
        for offset in (2, 3, 8, 17, 21, 25, 27, 29):
            records = copy.deepcopy(before)
            records[3][0][offset] ^= 1
            assert load(records) == records
        for index in changed:
            for offset in (0, 2, 4, 5, 6, 7, 10, 27):
                records = copy.deepcopy(before)
                records[7][index][offset] ^= 1
                assert load(records) == records
        arrays = [i for i, n in enumerate(before[7])
                  if u16(n, 0) in (11, 12) and n[4] == 14]
        assert len(arrays) == 2
        for index in arrays:
            for offset in (0, 2, 4, 5, 10, 27, 31, 36):
                records = copy.deepcopy(before)
                records[7][index][offset] ^= 1
                assert load(records) == records
        for index in changed + arrays:
            records = copy.deepcopy(before)
            records[7].pop(index)
            assert load(records) == records
        records = copy.deepcopy(before)
        records[7][changed[1]] = records[7][changed[0]][:]
        assert load(records) == records
        records = copy.deepcopy(before)
        records[7][changed[0]] = expected[7][changed[0]][:]
        assert load(records) == records  # Do not rewrite a mixed custom view.

        # Start each selector at one to make its actual compiler write
        # visible. No production input or output records are altered.
        # Explicit OE constants select the native bank's always-enabled
        # configuration, independently of the initialization fixture.
        fixtures = []
        for label, source in [('archive', before), ('corrected', expected)]:
            records = copy.deepcopy(source)
            records[9].append(struct.pack('<IIB', 2104, 2107, 1))
            path = work / (label + '.dl')
            path.write_bytes(catalog.pack_library([dict(original,
                image=binary.image(records))]))
            fixtures.append(path)
        for custom, pin, source, inverse in itertools.product(
                fixtures, range(13, 19), range(2, 6), (0, 1)):
            body = (f'Name test;Device f157;pin 1=clk;pin {source}=a;'
                    f'pin {pin}=q;q.d={"!" if inverse else ""}a;'
                    "q.oe='b'1;")
            (work / 'test.pld').write_text(body.replace(';', ';\n'))
            run('cupl', ['-jm0', '-u', custom, 'test.pld'])
            bits = [0] * 2108
            bits[:54] = [1] * 54
            bits[2 * (source - 2) + 1 - inverse] = 0
            bits[52 - 2 * (pin - 13)] = 0
            bits[2091] = 1
            bits[2104:2108] = [1] * 4
            bits[ENABLE_FIRST[pin]:ENABLE_FIRST[pin] + 2] = [1, 0]
            assert fuses(work / 'test.jed') == bits, (custom.name, pin, source, inverse)
            maps += 1
    print(f'PASS: {maps} PLS157 compiler maps and {checks} bank/reader checks')


if __name__ == '__main__':
    main()
