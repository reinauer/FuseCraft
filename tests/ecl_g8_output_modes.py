#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL10H20G8 selector 0 is latched; selector 1 is direct sum.

Usage: ecl_g8_output_modes.py <bindir> [p1020g8|p1020g8lcc ...]
Both packages by default; ctest runs each package as a test of its own,
so that the two halves run side by side.
"""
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
from defects import fuses

OUTPUTS = [4, 5, 7, 8, 17, 18, 20, 21]
SOURCES = [2, 1, 3, 4, 9, 5, 10, 7, 11, 8, 13, 17, 14, 18, 15, 20, 16, 21, 22, 23]
MAP = [0, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
       16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]


def corrected_modes(rows):
    modes = [r for r in rows[7] if r[4] == 28]
    assert len(modes) == 16
    for r in modes:
        assert r[5] in (6, 7) and struct.unpack_from('<H', r, 7)[0] == (r[5] == 6)
        if r[5] == 6:
            r[4] = 0
        r[5] = 2
    return rows


def check_ecl_g8_mode_records(actual, original, name):
    rows = catalog.records(original)
    if name.endswith('lcc'):
        from ecl_g8_plcc_gate import corrected
        rows = corrected(rows)
    assert actual == binary.image(corrected_modes(rows)), name


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    names = tuple(sys.argv[2:]) or ('p1020g8', 'p1020g8lcc')
    assert set(names) <= {'p1020g8', 'p1020g8lcc'}, names
    archive_data = devcompile.compile_directory(ROOT / 'devices', names, hardware=False)
    originals = {e['name']: e['image'] for e in catalog.entries(archive_data)}
    defaults = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='ecl-g8-modes-') as temp:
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

        def read(image, name):
            lib = work / 'case.dl'
            lib.write_bytes(catalog.pack_library([dict(name=name, image=image)]))
            output = work / 'loaded.image'
            run('devlib_read_test', [lib, name, output])
            return output.read_bytes()

        for name in names:
            from devecl_g8 import compare_records
            compare_records(defaults[name], originals[name], name, metadata=True)
            check_ecl_g8_mode_records(read(originals[name], name), originals[name], name)
            assert read(defaults[name], name) == defaults[name]
            original = catalog.records(originals[name])
            if name.endswith('lcc'):
                from ecl_g8_plcc_gate import corrected
                original = corrected(original)
            image = binary.image(original)
            for alias in ('customg8', 'p1020p8', 'p1020g8other'):
                assert read(image, alias) == image
            assert read(image, name.upper()) == binary.image(corrected_modes(catalog.records(image)))
            for offset in (0, 2, 3, 8, 9, 17, 21, 25, 27, 29, 39):
                rows = catalog.records(image)
                rows[3][0][offset] ^= 1
                altered = binary.image(rows)
                assert read(altered, name) == altered, (name, 'header', offset)
            # All functional/reserved node bytes identify this exact graph.
            for index, offset in itertools.product(range(20), range(39)):
                if offset == 26:
                    continue
                rows = catalog.records(image)
                rows[7][index][offset] ^= 1
                altered = binary.image(rows)
                assert read(altered, name) == altered, (name, index, offset)
            for index in range(20):
                for remove in (False, True):
                    rows = catalog.records(image)
                    if remove:
                        rows[7].pop(index)
                    else:
                        rows[7].append(rows[7][index].copy())
                    altered = binary.image(rows)
                    assert read(altered, name) == altered
            rows = catalog.records(image)
            for index, row in enumerate(rows[7]):
                row[26] = 97 + index
            expected = binary.image(corrected_modes(catalog.records(binary.image(rows))))
            assert read(binary.image(rows), name) == expected
            rows[7].reverse()
            expected = binary.image(corrected_modes(catalog.records(binary.image(rows))))
            assert read(binary.image(rows), name) == expected

        # AMD 1988 p.5-384 defines true outputs: latch when the selector is
        # intact, direct sum when programmed. Data I/O 1990 pp.40/41 supply
        # coordinates; their reversed mux labels are not used as an oracle.
        inputs = [p for p in SOURCES if p not in OUTPUTS and p not in (1, 13)]
        for name, cell, source, bypass, phase, low, lib in itertools.product(
                names, range(8), inputs, (0, 1), (0, 1), (0, 1), (archive, library)):
            mapping = MAP if name.endswith('lcc') else list(range(25))
            body = (f'Name test; Device {name}; pin {mapping[1]}=left; '
                    f'pin {mapping[13]}=right; pin {mapping[source]}=a; '
                    f'pin {mapping[OUTPUTS[cell]]}={"!" if low else ""}q; '
                    f'q{"" if bypass else ".l"}={"!" if phase else ""}a;')
            (work / 'test.pld').write_text(body.replace(';', ';\n'))
            run('cupl', ['-jam0', '-u', lib, 'test.pld'])
            expected = [0] * 1352
            row = (cell // 2) * 8
            expected[40*row:40*(row+1)] = [1] * 40
            expected[40*row + 2*SOURCES.index(source) + (phase ^ low)] = 0
            expected[1280 + cell] = bypass
            expected[1288 + 2*row + 1 - cell % 2] = 1
            bits = fuses(work / 'test.jed')
            assert bits == expected, (name, cell, source, bypass, phase, low,
                                      [i for i, (a, b) in enumerate(zip(bits, expected)) if a != b])
            state, rows = None, []
            for local, remote, data in [(0, 1, 0), (0, 1, 1), (1, 1, 0),
                    (1, 0, 1), (1, 0, 0), (0, 0, 0), (0, 0, 1)]:
                left, right = (local, remote) if cell < 4 else (remote, local)
                if bypass or not local:
                    state = data ^ phase
                rows.append(f'{left}{right}{data}' + 'LH'[state])
            header = 'ORDER:left,right,a,q;\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            run('csim', ['-l', '-u', lib, 'test'])
            rows[-1] = rows[-1][:-1] + ('L' if rows[-1][-1] == 'H' else 'H')
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            assert 'user expected' in run('csim', ['-l', '-u', lib, 'test'], 1)
            designs += 1
    print(f'PASS: {designs} complete ECL G8 maps and ABS designs, {checks} checks')


if __name__ == '__main__':
    main()
