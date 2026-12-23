#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL16RA8 raw-Q startup and polarity before the first clock edge."""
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
from defects import fuses

PAL_RA8 = ('p16ra8',)


def check_ra8_startup(actual, original, name):
    rows = catalog.records(original)
    assert rows[3][0][0x31] == 0, name
    rows[3][0][0x31] = 1
    assert actual == binary.image(rows), (name, 'unexpected catalog change')


def main():
    from csim_ra8_preload import correct_ra8_preload_records
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    installed = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    checks = 0
    with tempfile.TemporaryDirectory(prefix='ra8-startup-') as temp:
        work = Path(temp)
        entries = []
        for name in PAL_RA8:
            entries.extend(catalog.entries(devcompile.compile_text(
                (ROOT / f'devices/cupl/{name}.dev').read_text())))
        archive = work / 'archive.dl'
        archive.write_bytes(catalog.pack_library(entries))

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name in PAL_RA8:
            images, maps = [], []
            for source in (archive, library):
                image = work / (source.stem + '.image')
                run('devlib_read_test', [source, name, image])
                images.append(image.read_bytes())
                for phase, inverted in itertools.product((0, 1), repeat=2):
                    low = [(mc+phase) % 2 for mc in range(8)]
                    text = (f'Name test;Device {name};pin 2=a;'
                            'pin 3=clk;pin 4=en;pin 11=oe;')
                    for mc in range(8):
                        text += (f'pin {19-mc}={"!" if low[mc] else ""}q{mc};'
                                 f'q{mc}.d={"!" if inverted else ""}a;'
                                 f'q{mc}.ck=clk;q{mc}.oe=en;')
                    (work / 'test.pld').write_text(text.replace(';', ';\n'))
                    run('cupl', ['-jaxm0', '-u', source, 'test.pld'])
                    maps.append(fuses(work / 'test.jed'))
                    # The polarity XOR precedes D. Reset raw Q is zero,
                    # so all physical pads initially drive high.
                    state = [1-v for v in low]
                    vectors = []
                    for clock, a, enable, disable in [('0',0,1,0), ('0',1,1,0),
                            ('0',0,0,0), ('0',1,1,1), ('0',0,1,0),
                            ('C',0,1,0), ('0',1,1,0), ('C',1,1,0)]:
                        if clock == 'C':
                            state = [a ^ inverted]*8
                        shown = 'Z'*8 if disable or not enable else ''.join('LH'[v] for v in state)
                        vectors.append(f'{clock}{a}{enable}{disable}'+shown)
                    header = 'ORDER:clk,a,en,oe,' + ','.join(f'q{i}' for i in range(8)) + ';\nVECTORS:\n'
                    si = work / 'test.si'
                    si.write_text(header + '\n'.join(vectors) + '\n')
                    run('csim', ['-l', '-u', source, 'test'])
                    wrong = vectors.copy()
                    wrong[0] = wrong[0][:-1] + 'LH'[low[-1]]
                    si.write_text(header + '\n'.join(wrong) + '\n')
                    assert 'user expected' in run('csim', ['-l', '-u', source, 'test'], 1)
            assert maps[:4] == maps[4:], 'startup repair changed the fuse map'
            original = next(e['image'] for e in entries if e['name'] == name)
            repaired = catalog.records(original)
            repaired[3][0][49] = 1
            correct_ra8_preload_records(repaired)
            assert images[0] == binary.image(repaired), name
            assert images[1] == installed[name], name
        # Isolate startup guards from the separately tested preload repair.
        rows = catalog.records(entries[0]['image'])
        correct_ra8_preload_records(rows)
        original = binary.image(rows)
        for offset, value in ((8, 24), (17, 9), (21, 9), (25, 7), (27, 7),
                              (29, 63), (46, 1), (47, 0), (49, 2)):
            rows = catalog.records(original)
            rows[3][0][offset] = value
            mutant = binary.image(rows)
            path = work / f'guard-{offset}.dl'
            path.write_bytes(catalog.pack_library([dict(entries[0], image=mutant)]))
            output = work / 'guard.image'
            run('devlib_read_test', [path, 'p16ra8', output])
            assert output.read_bytes() == mutant, offset
        rows = catalog.records(original)
        rows[3][0][9] = 7  # Adjacent inactive PROM metadata is not package width.
        mutant = binary.image(rows)
        path = work / 'metadata.dl'
        path.write_bytes(catalog.pack_library([dict(entries[0], image=mutant)]))
        output = work / 'metadata.image'
        run('devlib_read_test', [path, 'p16ra8', output])
        check_ra8_startup(output.read_bytes(), mutant, 'p16ra8')
        path = work / 'unrelated.dl'
        path.write_bytes(catalog.pack_library([dict(entries[0], name='other_ra', image=original)]))
        output = work / 'unrelated.image'
        run('devlib_read_test', [path, 'other_ra', output])
        assert output.read_bytes() == original
    print(f'PASS: {checks} PAL16RA8 startup checks')


if __name__ == '__main__':
    main()
