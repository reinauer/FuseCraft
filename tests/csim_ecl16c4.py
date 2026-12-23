#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent numbered PAL1016C4 shared sums and complementary pads."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

# National 1990 Programmable Logic Databook, pp. 2-257 and 2-261.
COLUMNS = {pin: 2 * i for i, pin in enumerate(
    [1, 27, 2, 26, 3, 20, 4, 19, 10, 18, 11, 17, 12, 16, 13, 15])}
PAIRS = [(24, 25), (6, 5), (22, 21), (8, 9)]


def row(bits, index, *literals):
    first = 512 + 32 * index
    bits[first:first + 32] = [1] * 32
    for column in literals:
        bits[first + column] = 0


def jed(bits, name='p1016c4', pins=28):
    return ('\x02' + (f'Device {name}\n' if name else 'raw\n') +
            f'*QF{len(bits)}*QP{pins}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='ecl16c4-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(bits, source, mc, phase):
            nonlocal maps
            (work / 'test.jed').write_text(jed(bits))
            header = f'ORDER:P{source},' + ','.join(f'P{p}' for pair in PAIRS for p in pair) + ';\nVECTORS:\n'
            vectors = []
            for a in (0, 1, 0):
                vector = str(a)
                for index in range(4):
                    value = (a ^ phase) if index == mc else 0
                    vector += 'LH'[value] + 'HL'[value]
                vectors.append(vector)
            (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
            run('csim', ['-fl', '-u', library, 'p1016c4', 'test'])
            wrong = vectors.copy()
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
            (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', ['-fl', '-u', library, 'p1016c4', 'test'], 1)
            maps += 1

        for mc, term, source, phase in itertools.product(range(4), range(8), COLUMNS, (0, 1)):
            bits = [0] * 2056
            row(bits, 8 * mc + term, COLUMNS[source] + phase)
            simulate(bits, source, mc, phase)
        left = [0] * 2056
        row(left, 0, 0)
        right = left.copy()
        # Unused map positions and incomplete contradictory products have no logic effect.
        right[:512] = [1] * 512
        right[1536:] = [1] * (2056 - 1536)
        right[512 + 32] = 1
        (work / 'left.jed').write_text(jed(left))
        (work / 'right.jed').write_text(jed(right))
        run('jedcompare', ['left.jed', 'right.jed'])
        row(right, 0, 1)
        (work / 'right.jed').write_text(jed(right))
        run('jedcompare', ['left.jed', 'right.jed'], 1)
        for name, pins, bits in [('p1016c4', 24, left), ('p1016c4', 28, left[:-1]),
                                  (None, 28, left), ('p1016c4lcc', 28, left),
                                  ('p1012c4', 24, left)]:
            (work / 'test.jed').write_text(jed(bits, name, pins))
            run('jedcompare', ['test.jed', 'test.jed'], 2)
    print(f'PASS: {maps} raw ECL16C4 maps and {checks} checks')


if __name__ == '__main__':
    main()
