#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20L2 MLCC output endpoints in default and archival libraries."""
import itertools
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog
from devpal_fixed import audit as audit_fixed_pal


def check_pal20l2_records(actual, original):
    rows = catalog.records(original)
    matches = [r for r in rows[7] if struct.unpack_from('<HH', r) == (2, 21)]
    assert sorted(r[4] for r in matches) == [0, 14]
    for r in matches:
        struct.pack_into('<H', r, 2, 22)
    assert actual == binary.image(rows), 'unexpected PAL20L2 MLCC catalog change'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal20l2-package-') as tmp:
        work = Path(tmp)
        names = ('p20l2', 'p20l2lcc', 'p20l2mlcc')
        entries = []
        for name in names:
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
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        # AMD PAL Device Data Book (1988), page 5-156: MLCC outputs23/22
        # and input21. The other package conventions must stay unchanged.
        for name, a, b, outputs in [('p20l2', 2, 17, (19, 18)),
                                    ('p20l2lcc', 3, 20, (23, 21)),
                                    ('p20l2mlcc', 2, 21, (23, 22))]:
            loaded = []
            for source in (archive, library):
                image = work / (source.stem + '.image')
                run('devlib_read_test', [source, name, image])
                loaded.append(image.read_bytes())
                for low, inverse in itertools.product((0, 1), repeat=2):
                    (work / 'test.pld').write_text(
                        f'Name test;Device {name};pin {a}=a;pin {b}=b;'
                        f'pin {outputs[0]}={"!" if low else ""}q;'
                        f'pin {outputs[1]}={"!" if low else ""}r;'
                        f'q={"!" if inverse else ""}a;r={"!" if inverse else ""}b;')
                    run('cupl', ['-jaxm0', '-u', source, 'test.pld'])
                    heading = 'ORDER:a,b,q,r;\nVECTORS:\n'
                    vectors = [f'{av}{bv}' + 'LH'[av ^ inverse] + 'LH'[bv ^ inverse]
                               for av, bv in itertools.product((0, 1), repeat=2)]
                    (work / 'test.si').write_text(heading + '\n'.join(vectors) + '\n')
                    run('csim', ['-l', '-u', source, 'test'])
                    wrong = vectors.copy()
                    wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
                    (work / 'test.si').write_text(heading + '\n'.join(wrong) + '\n')
                    assert 'user expected' in run('csim', ['-l', '-u', source, 'test'], 1)
                    # Both 320-fuse arrays are independently populated.
                    text = (work / 'test.jed').read_text()
                    bits = [0] * 640
                    for start, data in re.findall(r'L(\d+)\s+([01\s]+)\*', text):
                        values = [int(c) for c in data if c in '01']
                        bits[int(start):int(start) + len(values)] = values
                    assert any(bits[:320]) and any(bits[320:]), name
            original = next(e['image'] for e in entries if e['name'] == name)
            audit_fixed_pal(loaded[1], original, name)
    print(f'PASS: {checks} PAL20L2 package checks')


if __name__ == '__main__':
    main()
