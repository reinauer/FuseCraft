#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20G10 package register clocks and archival endpoint repairs."""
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

G10_PACKAGES = {
    'p20g10lcc': (2, 3, 16, (27,26,25,24,23,21,20,19,18,17)),
    'p20g10slcc': (1, 2, 16, (27,26,25,24,23,22,21,20,18,17)),
    'p20g10mlcc': (1, 2, 15, (27,26,24,23,22,21,20,19,17,16)),
}


def check_g10_clock_records(actual, original, name):
    rows = catalog.records(original)
    endpoints = [r for r in rows[10] if r[5] == 1 and struct.unpack_from('<H', r, 7)[0] == 1]
    assert len(endpoints) == 10
    for i, row in enumerate(endpoints):
        assert struct.unpack_from('<HH', row) == (3*i + 2, G10_PACKAGES[name][3][i])
        assert row[9:12] == bytes(3)
        struct.pack_into('<H', row, 0, 3*i + 1)
    assert actual == binary.image(rows), (name, 'unexpected catalog change')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    from devpal_g import compare_records
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal20g10-clocks-') as tmp:
        work = Path(tmp)
        entries = []
        for name in G10_PACKAGES:
            entries.extend(catalog.entries(devcompile.compile_text((ROOT / f'devices/cupl/{name}.dev').read_text())))
        archive = work / 'archive.dl'
        archive.write_bytes(catalog.pack_library(entries))

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, (clock_pin, input_pin, oe_pin, outputs) in G10_PACKAGES.items():
            loaded = []
            for source in (archive, library):
                image = work / (source.stem + '.image')
                run('devlib_read_test', [source, name, image])
                loaded.append(image.read_bytes())
            original = next(e['image'] for e in entries if e['name'] == name)
            check_g10_clock_records(loaded[0], original, name)
            compare_records(loaded[1], original, name)
            for phase, inverse, source in itertools.product((0, 1), (0, 1), (archive, library)):
                text = f'Name test;Device {name};pin {clock_pin}=clk;pin {input_pin}=a;pin {oe_pin}=disable;'
                for cell, pin in enumerate(outputs):
                    text += f'pin {pin}={"!" if (cell+phase)%2 else ""}q{cell};'
                    text += f'q{cell}.d={"!" if (cell+inverse)%2 else ""}a;'
                (work / 'test.pld').write_text(text)
                run('cupl', ['-jaxm0','-u',source,'test.pld'])
                bits = fuses(work / 'test.jed')
                assert len(bits) == 3990
                for cell in range(10):
                    assert bits[3960+3*cell:3963+3*cell] == [1-(cell+phase)%2, 0, 1]
                state, previous, vectors = [0]*10, 0, []
                for clk, a, disable in [(0,0,0),(0,1,0),(1,1,0),(1,0,0),
                                         (0,0,1),(1,0,1),(0,1,0),(1,1,0),(0,0,0)]:
                    if clk and not previous:
                        state = [a ^ ((cell+inverse)%2) for cell in range(10)]
                    previous = clk
                    vectors.append(f'{clk}{a}{disable}' + ('Z'*10 if disable else ''.join('LH'[v] for v in state)))
                header = 'ORDER:clk,a,disable,' + ','.join(f'q{i}' for i in range(10)) + ';\nVECTORS:\n'
                (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                run('csim', ['-l','-u',source,'test'])
                for cell in range(10):
                    wrong = vectors.copy()
                    row = list(wrong[2])
                    row[3+cell] = 'H' if row[3+cell] == 'L' else 'L'
                    wrong[2] = ''.join(row)
                    (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
                    assert 'user expected' in run('csim', ['-l','-u',source,'test'], 1)
    print(f'PASS: {checks} PAL20G10 package clock checks')


if __name__ == '__main__':
    main()
