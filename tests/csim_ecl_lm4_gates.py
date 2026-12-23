#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL1016LM4 latches require both local and common gates low."""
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
from defects import fuses

# Data I/O Logic Diagram Package, September 1990, EC16LM4N, p. 28.
OUTPUTS = [20, 5, 18, 7]
INPUTS = [2, 3, 4, 8, 10, 11, 14, 15, 17, 21, 22, 23]
COLUMNS = {5: 0, 23: 2, 2: 4, 22: 6, 3: 8, 21: 10, 4: 12, 17: 14,
           8: 16, 20: 18, 7: 20, 15: 22, 10: 24, 14: 26, 11: 28, 18: 30}


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='lm4-gates-') as temp:
        work = Path(temp)
        archive = work / 'archive.dl'
        archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', ['p1016lm4'], hardware=False))

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for lib, cell, source, phase, polarity in itertools.product(
                (library, archive), range(4), INPUTS, (0, 1), (0, 1)):
            pin = OUTPUTS[cell]
            body = (f'Name test;Device p1016lm4;pin 1=reset;pin 9=left;'
                    f'pin 16=right;pin 13=common;pin {source}=a;'
                    f'pin {pin}={"!" if polarity else ""}q;q.l={"!" if phase else ""}a;')
            (work / 'test.pld').write_text(body.replace(';', ';\n'))
            run('cupl', ['-jam0', '-u', lib, 'test.pld'])
            expected = [0] * 2056
            address = 512 + 256 * cell
            expected[address:address + 32] = [1] * 32
            expected[address + COLUMNS[source] + phase] = 0
            expected[2050 + cell] = polarity
            assert fuses(work / 'test.jed') == expected
            state, rows = 0, []
            # Toggle data at every local/common pair and disturb the other
            # bank independently. Reset must win with gates open or held.
            events = [(1, 1, 1, 1, 0)]
            for common, local, remote in itertools.product((0, 1), repeat=3):
                left, right = (local, remote) if cell % 2 else (remote, local)
                events += [(0, left, right, common, d) for d in (0, 1, 0, 1)]
                events += [(1, left, right, common, 1), (0, left, right, common, 0)]
            for reset, left, right, common, data in events:
                local = left if cell % 2 else right
                if reset:
                    state = 0
                elif not (local or common):
                    state = data ^ phase ^ polarity
                rows.append(''.join(map(str, (reset, left, right, common, data))) +
                            'LH'[state ^ polarity])
            header = 'ORDER:reset,left,right,common,a,q;\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            run('csim', ['-l', '-u', lib, 'test'])
            rows[-1] = rows[-1][:-1] + ('H' if rows[-1][-1] == 'L' else 'L')
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            assert 'user expected' in run('csim', ['-l', '-u', lib, 'test'], 1)
            designs += 1
        for lib, cell, missing in itertools.product((library, archive), range(4), ('common', 'local')):
            local = 9 if cell % 2 else 16
            declarations = 'pin 13=common;' if missing == 'local' else f'pin {local}=local;'
            present = 'common' if missing == 'local' else 'local'
            missing_pin = local if missing == 'local' else 13
            body = (f'Name test;Device p1016lm4;pin 1=reset;{declarations}'
                    f'pin 2=a;pin {OUTPUTS[cell]}=q;q.l=a;')
            (work / 'test.pld').write_text(body.replace(';', ';\n'))
            run('cupl', ['-am0', '-u', lib, 'test.pld'])
            absolute = (work / 'test.abs').read_bytes()
            count = struct.unpack_from('<H', absolute, 4)[0]
            first = 131 + struct.unpack_from('<H', absolute, 129)[0]
            assert missing_pin not in [struct.unpack_from('<H', absolute, first + 64 * i + 42)[0]
                                       for i in range(count)]
            header = f'ORDER:reset,{present},a,q;\nVECTORS:\n'
            rows = ['101L', '001L', '000L', '011L', '001L']
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            run('csim', ['-l', '-u', lib, 'test'])
            rows[-1] = '001H'
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            assert 'user expected' in run('csim', ['-l', '-u', lib, 'test'], 1)

        for lib, cell in itertools.product((library, archive), range(4)):
            local = 9 if cell % 2 else 16
            body = (f'Name test;Device p1016lm4;pin 1=reset;pin {local}=local;'
                    f'pin 13=common;pin 2=a;pin {OUTPUTS[cell]}=q;q.l=a;')
            (work / 'test.pld').write_text(body.replace(';', ';\n'))
            run('cupl', ['-am0', '-u', lib, 'test.pld'])
            header = 'ORDER:reset,local,common,a,q;\nVECTORS:\n'
            rows = ['1001L', '00X1X', '0X01X', '0001H', '00X0X', '0X00X',
                    '0110X', '0000L', '1XX1L']
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            run('csim', ['-l', '-u', lib, 'test'])
            rows[-1] = '1XX1H'
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            assert 'user expected' in run('csim', ['-l', '-u', lib, 'test'], 1)
    print(f'PASS: {designs} LM4 compiled maps, 24 missing/unknown gate cases and {checks} checks')


if __name__ == '__main__':
    main()
