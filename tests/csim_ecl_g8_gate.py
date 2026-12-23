#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL10H20G8 ABS latches open with the physical gate low."""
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

# AMD 1988 PAL data book pp. 5-384/5-385: two transparent-low banks.
OUTPUTS = (4, 5, 7, 8, 17, 18, 20, 21)
MAP = [0, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
       16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='ecl-g8-gates-') as temp:
        work = Path(temp)
        entries = catalog.entries(devcompile.compile_directory(
            ROOT / 'devices', ['p1020g8', 'p1020g8lcc'], hardware=False))
        # Correct only the independently documented PLCC pin mapping in
        # this control fixture; selectors and output records are unchanged.
        rows = catalog.records(entries[1]['image'])
        struct.pack_into('<H', rows[6][1], 2, 2)
        struct.pack_into('<H', rows[10][0], 2, 2)
        entries[1]['image'] = binary.image(rows)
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

        # ABS equations are independent of the separately audited JEDEC
        # bypass encoding. No JEDEC decoding claim is made by this suite.
        for name, cell, phase, q_low, gate_low in itertools.product(
                ('p1020g8', 'p1020g8lcc'), range(8), (0, 1), (0, 1), range(4)):
            mapping = MAP if name.endswith('lcc') else list(range(25))
            body = (f'Name test; Device {name}; '
                    f'pin {mapping[1]}={"!" if gate_low & 1 else ""}left; '
                    f'pin {mapping[13]}={"!" if gate_low & 2 else ""}right; '
                    f'pin {mapping[2]}=a; '
                    f'pin {mapping[OUTPUTS[cell]]}={"!" if q_low else ""}q; '
                    f'q.l={"!" if phase else ""}a;')
            (work / 'test.pld').write_text(body.replace(';', ';\n'))
            run('cupl', ['-am0', '-u', archive, 'test.pld'])
            state, rows = None, []
            for local, remote, data in [(0, 1, 0), (0, 1, 1), (1, 1, 0),
                    (1, 0, 1), (1, 0, 0), (0, 0, 1), (0, 0, 0),
                    (1, 1, 1), (0, 1, 1)]:
                left, right = (local, remote) if cell < 4 else (remote, local)
                if not local:
                    state = data ^ phase
                rows.append(f'{left ^ (gate_low & 1)}{right ^ ((gate_low >> 1) & 1)}{data}' + 'LH'[state])
            header = 'ORDER:left,right,a,q;\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            run('csim', ['-l', '-u', archive, 'test'])
            rows[2] = rows[2][:-1] + ('L' if rows[2][-1] == 'H' else 'H')
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            assert 'user expected' in run('csim', ['-l', '-u', archive, 'test'], 1)
            designs += 1

        for name, cell, phase, q_low, feedback_low in itertools.product(
                ('p1020g8', 'p1020g8lcc'), range(8), (0, 1), (0, 1), (0, 1)):
            mapping = MAP if name.endswith('lcc') else list(range(25))
            target = OUTPUTS[(cell + 4) % 8]
            body = (f'Name test; Device {name}; pin {mapping[1]}=left; '
                    f'pin {mapping[13]}=right; pin {mapping[2]}=a; '
                    f'pin {mapping[OUTPUTS[cell]]}={"!" if q_low else ""}q; '
                    f'pin {mapping[target]}=r; q.l={"!" if phase else ""}a; '
                    f'r.l={"!" if feedback_low else ""}q;')
            (work / 'test.pld').write_text(body.replace(';', ';\n'))
            run('cupl', ['-am0', '-u', archive, 'test.pld'])
            q = r = None
            rows = []
            for local, remote, data in [(0, 0, 0), (0, 0, 1), (1, 0, 0),
                    (1, 0, 1), (0, 1, 0), (0, 1, 1), (0, 1, 0),
                    (0, 0, 0), (0, 0, 1), (1, 1, 0)]:
                if not local:
                    q = data ^ phase
                if not remote:
                    r = q ^ feedback_low
                left, right = (local, remote) if cell < 4 else (remote, local)
                rows.append(f'{left}{right}{data}' + 'LH'[q] + 'LH'[r])
            header = 'ORDER:left,right,a,q,r;\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            run('csim', ['-l', '-u', archive, 'test'])
            rows[-1] = rows[-1][:-1] + ('L' if rows[-1][-1] == 'H' else 'H')
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            assert 'user expected' in run('csim', ['-l', '-u', archive, 'test'], 1)
            designs += 1

        for name, cell in itertools.product(('p1020g8', 'p1020g8lcc'), range(8)):
            mapping = MAP if name.endswith('lcc') else list(range(25))
            gate = 1 if cell < 4 else 13
            other = 13 if cell < 4 else 1
            body = (f'Name test; Device {name}; pin {mapping[other]}=other; '
                    f'pin {mapping[2]}=a; pin {mapping[OUTPUTS[cell]]}=q; q.l=a;')
            (work / 'test.pld').write_text(body.replace(';', ';\n'))
            run('cupl', ['-am0', '-u', archive, 'test.pld'])
            absolute = (work / 'test.abs').read_bytes()
            count = struct.unpack_from('<H', absolute, 4)[0]
            first = 131 + struct.unpack_from('<H', absolute, 129)[0]
            assert mapping[gate] not in [struct.unpack_from('<H', absolute, first + 64*i + 42)[0]
                                         for i in range(count)]
            header = 'ORDER:other,a,q;\nVECTORS:\n'
            (work / 'test.si').write_text(header + '00X\n01X\n11X\n10X\n')
            run('csim', ['-l', '-u', archive, 'test'])
            (work / 'test.si').write_text(header + '00L\n')
            assert 'user expected' in run('csim', ['-l', '-u', archive, 'test'], 1)
        for name, cell in itertools.product(('p1020g8', 'p1020g8lcc'), range(8)):
            mapping = MAP if name.endswith('lcc') else list(range(25))
            gate = 1 if cell < 4 else 13
            body = (f'Name test; Device {name}; pin {mapping[gate]}=gate; '
                    f'pin {mapping[2]}=a; pin {mapping[OUTPUTS[cell]]}=q; q.l=a;')
            (work / 'test.pld').write_text(body.replace(';', ';\n'))
            run('cupl', ['-am0', '-u', archive, 'test.pld'])
            header = 'ORDER:gate,a,q;\nVECTORS:\n'
            # A present unknown gate merges the held and loaded values.
            (work / 'test.si').write_text(header + 'X0X\n00L\nX1X\n01H\nX0X\n10X\n00L\n')
            run('csim', ['-l', '-u', archive, 'test'])
            (work / 'test.si').write_text(header + '00L\n01L\n')
            assert 'user expected' in run('csim', ['-l', '-u', archive, 'test'], 1)
    print(f'PASS: {designs} ECL G8 latch designs, 32 missing/unknown gate cases, {checks} checks')


if __name__ == '__main__':
    main()
