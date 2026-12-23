#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20RA10 raw-Q startup and polarity before the first clock edge."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog

PAL_RA10 = ('p20ra10', 'p20ra10lcc', 'p20ra10slcc', 'p20ra10mlcc')


def check_ra10_startup(actual, original, name):
    rows = catalog.records(original)
    assert rows[3][0][0x31] == 0, name
    rows[3][0][0x31] = 1
    assert actual == binary.image(rows), (name, 'unexpected catalog change')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    models = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(
        (ROOT / 'devices/families/ra10.dev').read_text()))}
    checks = 0
    with tempfile.TemporaryDirectory(prefix='ra10-startup-') as temp:
        work = Path(temp)
        entries = []
        for name in PAL_RA10:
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

        for name in PAL_RA10:
            mapping = DIP24_TO_LCC if name.endswith('lcc') else tuple(range(25))
            if name.endswith('mlcc'):
                mapping = (0, 1, 2, 3, 5, 6, 7, 8, 9, 10, 12, 13,
                           14, 15, 16, 17, 19, 20, 21, 22, 23, 24, 26, 27, 28)
            elif name.endswith('slcc'):
                mapping = (0, 1, 2, 3, 4, 6, 7, 9, 10, 12, 13, 14,
                           15, 16, 17, 18, 20, 21, 22, 23, 24, 25, 26, 27, 28)
            physical = lambda p: mapping[p]
            images = []
            for source in (archive, library):
                image = work / (source.stem + '.image')
                run('devlib_read_test', [source, name, image])
                images.append(image.read_bytes())
                for phase, inverted in itertools.product((0, 1), repeat=2):
                    low = [(mc+phase) % 2 for mc in range(10)]
                    text = (f'Name test;Device {name};pin {physical(2)}=a;'
                            f'pin {physical(3)}=clk;pin {physical(4)}=en;pin {physical(13)}=oe;')
                    for mc in range(10):
                        text += (f'pin {physical(23-mc)}={"!" if low[mc] else ""}q{mc};'
                                 f'q{mc}.d={"!" if inverted else ""}a;'
                                 f'q{mc}.ck=clk;q{mc}.oe=en;')
                    (work / 'test.pld').write_text(text.replace(';', ';\n'))
                    run('cupl', ['-jaxm0', '-u', source, 'test.pld'])
                    # The polarity XOR precedes D. Reset raw Q is zero,
                    # so all physical pads initially drive high.
                    state = [1-v for v in low]
                    vectors = []
                    for clock, a, enable, disable in [('0',0,1,0), ('0',1,1,0),
                            ('0',0,0,0), ('0',1,1,1), ('0',0,1,0),
                            ('C',0,1,0), ('0',1,1,0), ('C',1,1,0)]:
                        if clock == 'C':
                            state = [a ^ inverted]*10
                        shown = 'Z'*10 if disable or not enable else ''.join('LH'[v] for v in state)
                        vectors.append(f'{clock}{a}{enable}{disable}'+shown)
                    header = 'ORDER:clk,a,en,oe,' + ','.join(f'q{i}' for i in range(10)) + ';\nVECTORS:\n'
                    si = work / 'test.si'
                    si.write_text(header + '\n'.join(vectors) + '\n')
                    run('csim', ['-l', '-u', source, 'test'])
                    wrong = vectors.copy()
                    wrong[0] = wrong[0][:-1] + 'LH'[low[-1]]
                    si.write_text(header + '\n'.join(wrong) + '\n')
                    assert 'user expected' in run('csim', ['-l', '-u', source, 'test'], 1)
            original = next(e['image'] for e in entries if e['name'] == name)
            repaired = catalog.records(original)
            repaired[3][0][49] = 1
            if name == 'p20ra10slcc':
                repaired[3][0][2] = 15
            assert images[0] == binary.image(repaired), name
            assert images[1] == catalog.preserve_compatibility(models[name], original), name
    print(f'PASS: {checks} PAL20RA10 startup checks')


if __name__ == '__main__':
    main()
