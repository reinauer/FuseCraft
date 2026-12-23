#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL10H20G8 PLCC first latch gate uses pin 2 and leaves pin 1 NC."""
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

# AMD 1988 PAL data book pp. 5-382/5-384: package map and gate banks.
DIP_TO_LCC = [0, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
              16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
OUTPUTS = (4, 5, 7, 8, 17, 18, 20, 21)
INPUTS = (2, 3, 9, 10, 11, 14, 15, 16, 22, 23)


def corrected(rows):
    pins = [p for p in rows[6] if struct.unpack_from('<H', p)[0] == 2]
    links = [p for p in rows[10] if p[5] == 29 and
             struct.unpack_from('<H', p, 7)[0] == 1]
    assert len(pins) == len(links) == 1
    assert pins[0][2:9] == bytes([1, 0, 0, 12, 0, 2, 3])
    assert links[0] == bytes([2, 0, 1, 0, 0, 29, 0, 1, 0, 1, 1, 0, 0])
    for row in (pins[0], links[0]):
        struct.pack_into('<H', row, 2, 2)
    return rows


def check_ecl_g8_gate_records(actual, original):
    assert actual == binary.image(corrected(catalog.records(original)))


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    names = ('p1020g8', 'p1020g8lcc')
    archive_data = devcompile.compile_directory(ROOT / 'devices', names, hardware=False)
    # Isolate this pin repair from the separately audited output-mode repair.
    from ecl_g8_output_modes import corrected_modes
    entries = catalog.entries(archive_data)
    for entry in entries:
        entry['image'] = binary.image(corrected_modes(catalog.records(entry['image'])))
    archive_data = catalog.pack_library(entries)
    originals = {e['name']: e['image'] for e in entries}
    defaults = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    from devecl_g8 import compare_records
    raw = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_directory(
        ROOT / 'devices', names, hardware=False))}
    for name in names:
        compare_records(defaults[name], raw[name], name, metadata=True)
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='ecl-g8-gate-') as temp:
        root = Path(temp)
        archive = root / 'archive.dl'
        archive.write_bytes(archive_data)

        def run(tool, args, work=root, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def read(image, name='p1020g8lcc'):
            lib = root / 'case.dl'
            lib.write_bytes(catalog.pack_library([dict(name=name, image=image)]))
            output = root / 'loaded.image'
            run('devlib_read_test', [lib, name, output])
            return output.read_bytes()

        for name in names:
            for source in (archive, library):
                expected = (defaults[name] if source == library else
                            binary.image(corrected(catalog.records(originals[name])))
                            if name.endswith('lcc') else originals[name])
                output = root / 'loaded.image'
                run('devlib_read_test', [source, name, output])
                assert output.read_bytes() == expected
                assert read(expected, name) == expected
        original = originals['p1020g8lcc']
        for alias in ('p1020g8', 'p1020g8custom', 'p1020p8lcc'):
            assert read(original, alias) == original
        assert read(original, 'P1020G8LCC') == binary.image(corrected(catalog.records(original)))
        # Exact header, pin, no-connect and connection identity guards.
        mutations = [(3, 0, n) for n in (0, 2, 3, 8, 9, 10, 11, 17, 21, 25, 27, 28, 29, 39)]
        mutations += [(6, 1, n) for n in range(16) if n != 9]
        mutations += [(6, 24, n) for n in range(16) if n != 9]
        mutations += [(10, 0, n) for n in range(13)]
        for section, index, offset in mutations:
            rows = catalog.records(original)
            rows[section][index][offset] ^= 1
            altered = binary.image(rows)
            assert read(altered) == altered, (section, index, offset)
        for section, index in ((6, 1), (10, 0)):
            rows = catalog.records(original)
            struct.pack_into('<H', rows[section][index], 2, 2)
            altered = binary.image(rows)
            assert read(altered) == altered
        for section, index in ((6, 1), (6, 24), (10, 0)):
            for remove in (False, True):
                rows = catalog.records(original)
                if remove:
                    rows[section].pop(index)
                else:
                    rows[section].append(rows[section][index].copy())
                altered = binary.image(rows)
                assert read(altered) == altered
        rows = catalog.records(original)
        struct.pack_into('<H', rows[6][2], 2, 2)
        altered = binary.image(rows)
        assert read(altered) == altered
        # Compatibility metadata and physical row order are not identities.
        rows = catalog.records(original)
        rows[6][1][9] = 117
        rows[6][24][9] = 93
        expected = binary.image(corrected(rows))
        rows = catalog.records(original)
        rows[6][1][9] = 117
        rows[6][24][9] = 93
        assert read(binary.image(rows)) == expected
        rows = catalog.records(original)
        expected = corrected(catalog.records(original))
        for section in (6, 10):
            rows[section].reverse()
            expected[section].reverse()
        assert read(binary.image(rows)) == binary.image(expected)

        # Both packages must compile identical maps for each input and output.
        # This checks the package mapping, without assuming bypass-bit polarity.
        for input_pin, output_pin, inverse in itertools.product(INPUTS, OUTPUTS, (0, 1)):
            maps = []
            for name, source in itertools.product(names, (archive, library)):
                work = root / f'{input_pin}-{output_pin}-{inverse}-{name}-{source.stem}'
                work.mkdir()
                pin = lambda n: DIP_TO_LCC[n] if name.endswith('lcc') else n
                text = (f'Name test; Device {name}; pin {pin(1)}=ga; pin {pin(13)}=gb; '
                        f'pin {pin(input_pin)}=a; pin {pin(output_pin)}=q; '
                        f'q.l={"!" if inverse else ""}a;')
                (work / 'test.pld').write_text(text.replace(';', ';\n'))
                run('cupl', ['-jam0', '-u', source, 'test.pld'], work)
                maps.append(fuses(work / 'test.jed'))
                assert len(maps[-1]) == 1352
                designs += 1
            assert all(bits == maps[0] for bits in maps)
        for gate, output_pin, inverse in itertools.product((1, 13), OUTPUTS, (0, 1)):
            maps = []
            for name, source in itertools.product(names, (archive, library)):
                work = root / f'literal-{gate}-{output_pin}-{inverse}-{name}-{source.stem}'
                work.mkdir()
                pin = lambda n: DIP_TO_LCC[n] if name.endswith('lcc') else n
                (work / 'test.pld').write_text(
                    f'Name test; Device {name}; pin {pin(gate)}=a; '
                    f'pin {pin(output_pin)}=q; q.l={"!" if inverse else ""}a;')
                run('cupl', ['-jam0', '-u', source, 'test.pld'], work)
                maps.append(fuses(work / 'test.jed'))
                assert len(maps[-1]) == 1352
                designs += 1
            assert all(bits == maps[0] for bits in maps)
        for nc in (1, 8, 15, 22):
            for source in (archive, library):
                (root / 'test.pld').write_text(
                    f'Name test; Device p1020g8lcc; pin {nc}=a; pin 5=q; q.l=a;')
                assert 'invalid' in run('cupl', ['-j', '-u', source, 'test.pld'], expected=1).lower()
    print(f'PASS: {designs} ECL G8 package maps, {checks} checks')


if __name__ == '__main__':
    main()
