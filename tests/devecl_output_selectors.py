#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""ECL stored-output polarity fuses follow the manufacturer's numbered map."""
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
from devlang.compare import u16
from defects import fuses

# National 1986 Programmable Logic Design Guide, pp. 465, 469-470, 477, 479.
OUTPUTS = [21, 4, 20, 5, 18, 7, 17, 8]
INPUTS = {2: 4, 3: 8, 10: 24, 11: 28, 14: 26, 15: 22, 22: 6, 23: 2}
MAP = [0, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
       16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
NAMES = ['p1016ld8', 'p1016ld4lcc', 'p1016ld8lcc', 'p1016rd4lcc', 'p1016rd8lcc']


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = 0
    archive_data = devcompile.compile_directory(ROOT / 'devices', NAMES, hardware=False)
    entries = {e['name']: e for e in catalog.entries(archive_data)}
    with tempfile.TemporaryDirectory(prefix='ecl-latch-selectors-') as temp:
        work = Path(temp)
        archive = work / 'archive.dl'
        archive.write_bytes(archive_data)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def load(name, records):
            custom = work / 'custom.dl'
            custom.write_bytes(catalog.pack_library([dict(entries[name], image=binary.image(records))]))
            run('devlib_read_test', [custom, name, work / 'loaded.image'])
            return catalog.records((work / 'loaded.image').read_bytes())

        def normalized_reset(name, records):
            result = copy.deepcopy(records)
            h = result[3][0]
            pins, count = (28 if name.endswith('lcc') else 24), (4 if '4' in name else 8)
            profile = (h[2] == pins // 2 and h[3] == h[8] == pins and
                       int.from_bytes(h[21:25], 'little') == 2056 and
                       u16(h, 25) == h[27] == count and u16(h, 29) == 64)
            if name in ('p1016rd4lcc', 'p1016rd8lcc') or (profile and pins == 28):
                # Independent reset repairs remain separate from selectors.
                for pin in result[6]:
                    if u16(pin, 2) == 2 and pin[5] == 18:
                        pin[5] = 24
                for link in result[10]:
                    if u16(link, 2) == 2 and u16(link, 5) == 26:
                        struct.pack_into('<H', link, 5, 47)
            if profile and h[47] == 0:
                h[47] = 1
            return result

        for name in NAMES:
            before = catalog.records(entries[name]['image'])
            expected = normalized_reset(name, before)
            changed = []
            for i, node in enumerate(expected[7]):
                if node[5] in (6, 7):
                    assert u16(node, 7) == (node[5] == 7)
                    struct.pack_into('<H', node, 7, node[5] == 6)
                    changed.append(i)
            assert len(changed) == 16
            assert load(name, before) == expected
            assert load(name, expected) == expected
            reordered = copy.deepcopy(before)
            reordered[7].reverse()
            wanted = copy.deepcopy(expected)
            wanted[7].reverse()
            assert load(name, reordered) == wanted
            for offset in (2, 3, 8, 21, 25, 27, 29):
                mutated = copy.deepcopy(before)
                mutated[3][0][offset] ^= 1
                assert load(name, mutated) == normalized_reset(name, mutated)
            for offset in (0, 2, 4, 5, 6, 7, 10, 27, 37):
                mutated = copy.deepcopy(before)
                mutated[7][changed[0]][offset] ^= 1
                assert load(name, mutated) == normalized_reset(name, mutated)
            first_array = next(i for i, n in enumerate(before[7]) if n[4] == 14)
            for offset in (0, 2, 5, 10, 27, 31):
                mutated = copy.deepcopy(before)
                mutated[7][first_array][offset] ^= 1
                assert load(name, mutated) == normalized_reset(name, mutated)
            missing = copy.deepcopy(before)
            missing[7].pop(changed[0])
            assert load(name, missing) == normalized_reset(name, missing)

        for name, lib in itertools.product(NAMES, (library, archive)):
            mapping = MAP if name.endswith('lcc') else list(range(25))
            for cell, (source, column), low, inverse in itertools.product(
                    range(8), INPUTS.items(), (0, 1), (0, 1)):
                combinational = '4' in name and cell in (0, 1, 6, 7)
                extension = '' if combinational else '.l' if 'ld' in name else '.d'
                body = (f'Name test;Device {name};pin {mapping[source]}=a;'
                        f'pin {mapping[OUTPUTS[cell]]}={"!" if low else ""}q;'
                        f'q{extension}={"!" if inverse else ""}a;')
                (work / 'test.pld').write_text(body.replace(';', ';\n'))
                run('cupl', ['-jm0', '-u', lib, 'test.pld'])
                bits = [0] * 2056
                bits[256 * cell:256 * cell + 32] = [1] * 32
                bits[256 * cell + column + inverse] = 0
                bits[2048 + cell] = low
                assert fuses(work / 'test.jed') == bits, (name, cell, source, low, inverse)
                designs += 1
    print(f'PASS: {designs} complete ECL maps and {checks} compiler/reader checks')


if __name__ == '__main__':
    main()
