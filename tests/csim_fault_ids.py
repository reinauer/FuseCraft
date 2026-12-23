#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Fault identifiers must name physical rows without decimal truncation."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from devlang import binary, catalog


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='csim-fault-ids-') as name:
        work = Path(name)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            result = subprocess.run([str(exe), *map(str, args)], cwd=work,
                                    env=env, capture_output=True, text=True,
                                    timeout=30)
            checks += 1
            text = result.stdout + result.stderr
            assert result.returncode == expected, (args, text)
            return text

        (work / 'test.pld').write_text(
            'Name test;\nDevice p16l8;\npin 2=a;\npin 3=en;\n'
            'pin 19=!q;\nq=a;\nq.oe=en;\n')
        run('cupl', ['-jam0', '-u', library, 'test.pld'])
        normal = ['00Z', '10Z', '01L', '11H']

        def simulate(flag, directive, vectors, lib=library, expected=0):
            (work / 'test.si').write_text(
                directive + 'ORDER:a,en,q;\nVECTORS:\n' +
                '\n'.join(vectors) + '\n')
            return run('csim', [flag, '-u', lib, 'test'], expected)

        # Pin 19 owns OE row zero and data rows starting at fuse 32.
        # Leading zeroes remain decimal, irrespective of the vector base.
        for flag in ('-l', '-fl'):
            simulate(flag, '', normal)
            for directive, vectors in [
                    ('STUCKH 0;', ['00L', '10H', '01L', '11H']),
                    ('STUCKL 0;', ['00Z', '10Z', '01Z', '11Z']),
                    ('STUCKH 32;', ['00Z', '10Z', '01H', '11H']),
                    ('STUCKL 32;', ['00Z', '10Z', '01L', '11L']),
                    ('STUCKH 00032;', ['00Z', '10Z', '01H', '11H'])]:
                simulate(flag, directive + '\n', vectors)
            for radix in ('HEX', 'OCTAL', 'BINARY', 'DECIMAL'):
                simulate(flag, f'BASE:{radix};\nSTUCKH 32;\nBASE:BINARY;\n',
                         ['00Z', '10Z', '01H', '11H'])
            wrong = simulate(flag, 'STUCKH 32;\n', normal, expected=1)
            assert 'user expected' in wrong and 'bad fault id' not in wrong
            for fault in ('1', '2048', '2147483648', '4294967295',
                          '4294967296', '4294967328', '8589934624',
                          '18446744073709551615', '18446744073709551616'):
                for level in ('H', 'L'):
                    text = simulate(flag, f'STUCK{level} {fault};\n', normal,
                                    expected=1)
                    assert 'bad fault id' in text, (fault, text)
                    assert 'user expected' not in text, (fault, text)
            for fault in ('-1', '-4294967264'):
                text = simulate(flag, f'STUCKH {fault};\n', normal, expected=1)
                assert 'user expected' not in text, (fault, text)

        # Decoders represent internal gates with no physical row address.
        # Give the compiled design an equivalent synthetic data row: the
        # simulation remains valid, but no fault may target that record.
        entry = next(e for e in catalog.entries(library.read_bytes())
                     if e['name'] == 'p16l8')
        for first, stride in ((0xffffffff, 0), (32, 0)):
            rows = catalog.records(entry['image'])
            array, = [r for r in rows[7] if r[4] == 14 and
                      struct.unpack_from('<I', r, 10)[0] == 32]
            struct.pack_into('<I', array, 10, first)
            array[27] = stride
            synthetic = work / f'synthetic-{first}.dl'
            synthetic.write_bytes(catalog.pack_library([
                dict(entry, image=binary.image(rows))]))
            simulate('-l', '', normal, synthetic)
            for fault in (first, 32, 4294967328):
                text = simulate('-l', f'STUCKH {fault};\n', normal,
                                synthetic, 1)
                assert 'bad fault id' in text and 'user expected' not in text
            simulate('-l', 'STUCKH 0;\n', ['00L', '10H', '01L', '11H'],
                     synthetic)
    print(f'PASS: {checks} physical fault-ID parsing and row checks')


if __name__ == '__main__':
    main()
