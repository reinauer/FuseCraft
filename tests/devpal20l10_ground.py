#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20L10 MLCC ground must not hide its pin-14 input."""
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
from devpal_fixed import audit as audit_fixed_pal


def check_pal20l10_ground_records(actual, original):
    rows = catalog.records(original)
    assert rows[3][0][2:4] == bytes((14, 28))
    rows[3][0][2] = 15
    ground = [r for r in rows[6] if r[5] == 2]
    assert len(ground) == 1 and struct.unpack_from('<H', ground[0], 2)[0] == 14
    struct.pack_into('<H', ground[0], 2, 15)
    assert actual == binary.image(rows), 'unexpected PAL20L10 ground delta'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal20l10-ground-') as tmp:
        work = Path(tmp)
        archive = work / 'archive.dl'
        archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', ['p20l10mlcc'], hardware=False))
        original = catalog.entries(archive.read_bytes())[0]['image']
        expected = next(e['image'] for e in catalog.entries(library.read_bytes()) if e['name'] == 'p20l10mlcc')
        audit_fixed_pal(expected, original, 'p20l10mlcc')

        def run(tool, args, expected_status=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected_status, (tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        # AMD PAL Device Data Book (1988), printed page 5-114: PLCC
        # pin 15 is GND, 28 is VCC and pin 14 enters the logic array.
        outputs = (27, 26, 25, 24, 23, 22, 21, 20, 18, 17)
        for source in (archive, library):
            loaded = work / 'loaded.image'
            run('devlib_read_test', [source, 'p20l10mlcc', loaded])
            if source == archive:
                check_pal20l10_ground_records(loaded.read_bytes(), original)
            else:
                assert loaded.read_bytes() == expected
            for inverse in (0, 1):
                body = 'Name test;Device p20l10mlcc;pin 14=a;\n' + ''.join(
                    f'pin {pin}=!q{i};q{i}={"!" if inverse else ""}a;\n' for i, pin in enumerate(outputs))
                (work / 'test.pld').write_text(body)
                run('cupl', ['-jaxcfm0', '-u', source, 'test.pld'])
                ports = (work / 'test.pds').read_text().split('CHIP ', 1)[1].split('\n', 1)[1].split('EQUATIONS', 1)[0].split()
                assert ports[13:15] == ['a', 'GND'] and ports[27] == 'VCC', ports
                bits = [0] * 1600
                for cell in range(10):
                    first = 160 * cell
                    bits[first:first + 80] = [1] * 80
                    bits[first + 40 + 36 + inverse] = 0
                assert fuses(work / 'test.jed') == bits
                rows = [str(a) + 'LH'[a ^ inverse] * 10 for a in (0, 1, 0)]
                header = 'ORDER:a,' + ','.join(f'q{i}' for i in range(10)) + ';\nVECTORS:\n'
                for flags in ('-l', '-fl'):
                    (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
                    run('csim', [flags, '-u', source, 'test'])
                    wrong = rows.copy(); wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
                    (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
                    assert 'user expected' in run('csim', [flags, '-u', source, 'test'], 1)
    print(f'PASS: {checks} PAL20L10 MLCC ground, pin-14 input and fuse-map checks')


if __name__ == '__main__':
    main()
