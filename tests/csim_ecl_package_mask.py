#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""ECL package output masks force low even when retained state is unknown."""
import itertools
import os
from pathlib import Path
import subprocess
import struct
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog

# National 1986 Programmable Logic Design Guide, pp. 469, 470, 473-479.
MAP = [0, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
       16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
NAMES = ['p1016rd4', 'p1016rd4lcc', 'p1016rd8lcc',
         'p1016ld8', 'p1016ld4lcc', 'p1016ld8lcc', 'plsi1016ld4']


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='ecl-package-mask-') as temp:
        work = Path(temp)
        archive = work / 'archive.dl'
        archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', NAMES, hardware=False))

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, lib in itertools.product(NAMES, (library, archive)):
            mapping = MAP if name.endswith('lcc') else list(range(25))
            outputs = [20, 5, 18, 7] if '4' in name else [21, 4, 20, 5, 18, 7, 17, 8]
            extension = 'l' if 'ld' in name else 'd'
            for pin, low in itertools.product(outputs, (0, 1)):
                body = (f'Name test;Device {name};pin {mapping[13]}=mask;'
                        f'pin {mapping[2]}=a;pin {mapping[pin]}={"!" if low else ""}q;'
                        f'q.{extension}=a;')
                (work / 'test.pld').write_text(body.replace(';', ';\n'))
                run('cupl', ['-am0', '-u', lib, 'test.pld'])
                # Unspecified state and clock cannot defeat a forced-low
                # physical mask. Logical pin polarity only changes H/L.
                rows = ['10' + 'LH'[low], '11' + 'LH'[low]]
                header = 'ORDER:mask,a,q;\nVECTORS:\n'
                (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
                run('csim', ['-l', '-u', lib, 'test'])
                rows[-1] = rows[-1][:-1] + 'LH'[1 ^ low]
                (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
                assert 'user expected' in run('csim', ['-l', '-u', lib, 'test'], 1)
            if '4' in name:
                # Global masking leaves all four combinational pads alone.
                for pin in [21, 4, 17, 8]:
                    body = (f'Name test;Device {name};pin {mapping[13]}=mask;'
                            f'pin {mapping[2]}=a;pin {mapping[pin]}=q;q=a;')
                    (work / 'test.pld').write_text(body.replace(';', ';\n'))
                    run('cupl', ['-am0', '-u', lib, 'test.pld'])
                    (work / 'test.si').write_text('ORDER:mask,a,q;\nVECTORS:\n00L\n01H\n10L\n11H\n')
                    run('csim', ['-l', '-u', lib, 'test'])
        # A name alone must not qualify a custom package or fuse map.
        name = 'p1016rd4'
        entries = catalog.entries(archive.read_bytes())
        original = next(e for e in entries if e['name'] == name)
        (work / 'test.pld').write_text('Name test;Device p1016rd4;pin 13=mask;'
                                       'pin 2=a;pin 20=q;q.d=a;'.replace(';', ';\n'))
        run('cupl', ['-am0', '-u', archive, 'test.pld'])
        (work / 'test.si').write_text('ORDER:mask,a,q;\nVECTORS:\n10Z\n11Z\n')
        for offset, code, value in [(8, 'B', 28), (21, 'I', 2057)]:
            records = catalog.records(original['image'])
            struct.pack_into('<' + code, records[3][0], offset, value)
            mutated = dict(original, image=binary.image(records))
            custom = work / 'custom.dl'
            custom.write_bytes(catalog.pack_library([mutated]))
            run('csim', ['-l', '-u', custom, 'test'])
    print(f'PASS: {checks} ECL output-mask checks across six names and both libraries')


if __name__ == '__main__':
    main()
