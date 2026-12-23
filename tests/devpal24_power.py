#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL24 power-pin records and the compiler's user-visible pin diagrams."""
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

PAL24_POWER = ('p24l10', 'p24r10')


def check_pal24_power_records(actual, original):
    rows = catalog.records(original)
    assert rows[3][0][2:4] == bytes((7, 21))
    rows[3][0][2:4] = bytes((21, 7))
    ground = [p for p in rows[6] if p[5] == 2]
    supply = [p for p in rows[6] if p[5] == 3]
    assert len(ground) == len(supply) == 1
    assert struct.unpack_from('<H', ground[0], 2)[0] == 7
    assert struct.unpack_from('<H', supply[0], 2)[0] == 21
    struct.pack_into('<H', ground[0], 2, 21)
    struct.pack_into('<H', supply[0], 2, 7)
    assert actual == binary.image(rows), 'unexpected PAL24 power-pin delta'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal24-power-') as tmp:
        work = Path(tmp)
        names = ('p24l10', 'p24r4', 'p24r8', 'p24r10')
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

        # AMD PAL Device Data Book (1990), page 2-285: the same power
        # pin assignments apply to all four devices and both packages.
        for name in names:
            loaded, maps = [], []
            for source in (archive, library):
                image = work / (source.stem + '.image')
                run('devlib_read_test', [source, name, image])
                loaded.append(image.read_bytes())
                rows = catalog.records(loaded[-1])
                assert rows[3][0][2:4] == bytes((21, 7)), name
                assert [(struct.unpack_from('<H', r, 2)[0], r[5]) for r in rows[6]
                        if r[5] in (2, 3)] in ([(21, 2), (7, 3)], [(7, 3), (21, 2)])
                registered = name == 'p24r10'
                (work / 'test.pld').write_text(
                    f'Name test;Device {name};pin 2=a;pin 26=q;'
                    f'q{".d" if registered else ""}=a;' +
                    ('pin 1=clk;pin 15=oe;' if registered else ''))
                run('cupl', ['-jaxfm0', '-u', source, 'test.pld'])
                maps.append((work / 'test.jed').read_bytes())
                doc = (work / 'test.doc').read_text()
                assert re.search(r'Vcc[^\n]*\|7\s', doc), doc[-1300:]
                assert re.search(r'21\|[^\n]*GND', doc), doc[-1300:]
                order = 'clk,oe,a,q' if registered else 'a,q'
                vectors = ['C00L', 'C01H', 'C00L'] if registered else ['0L', '1H', '0L']
                header = f'ORDER:{order};\nVECTORS:\n'
                (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                run('csim', ['-l', '-u', source, 'test'])
                vectors[-1] = vectors[-1][:-1] + 'H'
                (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                assert 'user expected' in run('csim', ['-l', '-u', source, 'test'], 1)
            original = next(e['image'] for e in entries if e['name'] == name)
            audit_fixed_pal(loaded[1], original, name)
            # Compare only programming data; timestamps/header names vary.
            assert re.findall(rb'L\d+\s+[01\s]+\*', maps[0]) == re.findall(rb'L\d+\s+[01\s]+\*', maps[1])
    print(f'PASS: {checks} PAL24 power-pin checks')


if __name__ == '__main__':
    main()
