#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL16RA8 active-low parallel preload and exact library corrections."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog
from devlang.compare import u16
from defects import fuses


def correct_ra8_preload_records(rows):
    pins = [r for r in rows[6] if u16(r, 2) == 1]
    links = [r for r in rows[10] if u16(r, 2) == 1 and u16(r, 7) == 33]
    assert len(pins) == len(links) == 1
    assert pins[0][5] == 10 and u16(links[0], 5) == 18
    pins[0][5] = 17
    links[0][5] = 25


def check_ra8_preload(actual, original, name):
    rows = catalog.records(original)
    correct_ra8_preload_records(rows)
    assert actual == binary.image(rows), (name, 'unexpected preload correction')


def check_ra8_records(actual, original, name):
    from csim_ra8_startup import check_ra8_startup
    rows = catalog.records(original)
    correct_ra8_preload_records(rows)
    check_ra8_startup(actual, binary.image(rows), name)


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    installed = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    original = catalog.entries(devcompile.compile_text(
        (ROOT / 'devices/cupl/p16ra8.dev').read_text()))[0]
    checks = designs = vectors_checked = 0
    with tempfile.TemporaryDirectory(prefix='ra8-preload-') as temp:
        work = Path(temp)
        archive = work / 'archive.dl'
        archive.write_bytes(catalog.pack_library([original]))

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        maps = []
        for source in (archive, library):
            image = work / 'loaded.image'
            run('devlib_read_test', [source, 'p16ra8', image])
            if source == archive:
                check_ra8_records(image.read_bytes(), original['image'], 'p16ra8')
            else:
                assert image.read_bytes() == installed['p16ra8']
            for phase, inverted in itertools.product((0, 1), repeat=2):
                low = [(i + phase) % 2 for i in range(8)]
                text = ('Name test;Device p16ra8;pin 1=pl;pin 2=a;'
                        'pin 3=clk;pin 11=disable;')
                for i in range(8):
                    text += (f'pin {19-i}={"!" if low[i] else ""}q{i};'
                             f'q{i}.d={"!" if inverted else ""}a;q{i}.ck=clk;')
                (work / 'test.pld').write_text(text.replace(';', ';\n'))
                run('cupl', ['-jaxm0', '-u', source, 'test.pld'])
                maps.append(fuses(work / 'test.jed'))
                vectors = []
                for pattern in range(256):
                    pads = [(pattern >> i) & 1 for i in range(8)]
                    loaded = ''.join('LH'[pads[i] ^ low[i]] for i in range(8))
                    vectors += ['1C00' + 'LH'[inverted] * 8,
                                '0001' + ''.join(map(str, pads)),
                                '1000' + loaded, '1010' + loaded,
                                '1C10' + 'LH'[1 ^ inverted] * 8]
                header = 'ORDER:pl,clk,a,disable,' + ','.join(f'q{i}' for i in range(8)) + ';\nVECTORS:\n'
                si = work / 'test.si'
                si.write_text(header + '\n'.join(vectors) + '\n')
                run('csim', ['-l', '-u', source, 'test'])
                wrong = vectors.copy()
                wrong[2] = wrong[2][:-1] + 'LH'[1 ^ low[-1]]
                si.write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', ['-l', '-u', source, 'test'], 1)
                designs += 1
                vectors_checked += len(vectors)
        assert maps[:4] == maps[4:], 'preload correction changed programmed fuses'

        # Isolate preload guards from the separately tested startup repair.
        startup = catalog.records(original['image'])
        assert startup[3][0][49] == 0
        startup[3][0][49] = 1
        original = dict(original, image=binary.image(startup))

        def probe(rows, label, unchanged=True, name='p16ra8'):
            mutant = binary.image(rows)
            path = work / (label + '.dl')
            path.write_bytes(catalog.pack_library([dict(original, name=name, image=mutant)]))
            output = work / 'guard.image'
            run('devlib_read_test', [path, name, output])
            if unchanged:
                assert output.read_bytes() == mutant, label
            else:
                check_ra8_preload(output.read_bytes(), mutant, name)

        for offset, value in ((8, 24), (2, 12), (3, 24), (17, 9), (21, 9),
                              (25, 7), (27, 7), (29, 63), (46, 1), (47, 0)):
            rows = catalog.records(original['image'])
            rows[3][0][offset] = value
            probe(rows, f'header-{offset}')
        for offset, value in ((0, 2), (4, 1), (5, 9), (6, 1), (7, 2),
                              (8, 3), (10, 1), (11, 1), (12, 1)):
            rows = catalog.records(original['image'])
            rows[6][0][offset] = value
            probe(rows, f'pin-{offset}')
        for index, offset, value in ((88, 0, 2), (88, 5, 7), (88, 7, 32),
                (88, 9, 0), (88, 10, 0), (88, 11, 1), (88, 12, 1),
                (89, 0, 10), (89, 2, 18), (89, 5, 1), (89, 7, 32),
                (89, 9, 1), (89, 10, 1), (89, 11, 1), (89, 12, 1)):
            rows = catalog.records(original['image'])
            rows[10][index][offset] = value
            probe(rows, f'link-{index}-{offset}')
        for section, index in ((6, 0), (10, 88), (10, 89)):
            rows = catalog.records(original['image'])
            rows[section].append(rows[section][index].copy())
            probe(rows, f'duplicate-{section}-{index}')
        rows = catalog.records(original['image'])
        rows[3][0][9] = 7
        rows[6][0][9] = 123
        rows[10][88][4] = 234
        probe(rows, 'metadata', False)
        probe(catalog.records(original['image']), 'unrelated', name='other_ra')
    print(f'PASS: {designs} RA8 preload designs, {vectors_checked} vectors, {checks} checks')


if __name__ == '__main__':
    main()
