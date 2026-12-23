#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent numbered PAL1016PE8 product rows and output polarity."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

# National 1990 Programmable Logic Databook, pp. 2-242 and 2-246.
COLUMNS = {pin: 2 * i for i, pin in enumerate(
    [1, 27, 2, 26, 3, 20, 4, 19, 10, 18, 11, 17, 12, 16, 13, 15])}
OUTPUTS = [25, 5, 24, 6, 22, 8, 21, 9]


def row(bits, index, *literals):
    first = 32 * index
    bits[first:first + 32] = [1] * 32
    for column in literals:
        bits[first + column] = 0


def jed(bits, name='p1016pe8', pins=28):
    return ('\x02' + (f'Device {name}\n' if name else 'raw\n') +
            f'*QF{len(bits)}*QP{pins}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='ecl16pe8-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for mc, term, source, phase, polarity in itertools.product(
                range(8), range(8), COLUMNS, (0, 1), (0, 1)):
            bits = [0] * 2056
            row(bits, 8 * mc + term, COLUMNS[source] + phase)
            bits[2048 + mc] = polarity
            (work / 'test.jed').write_text(jed(bits))
            header = f'ORDER:P{source},' + ','.join(f'P{p}' for p in OUTPUTS) + ';\nVECTORS:\n'
            vectors = [str(a) + ''.join('LH'[a ^ phase ^ polarity] if i == mc else 'L'
                                        for i in range(8)) for a in (0, 1, 0)]
            (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
            run('csim', ['-fl', '-u', library, 'p1016pe8', 'test'])
            wrong = vectors.copy()
            last = list(wrong[-1])
            last[mc + 1] = 'H' if last[mc + 1] == 'L' else 'L'
            wrong[-1] = ''.join(last)
            (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', ['-fl', '-u', library, 'p1016pe8', 'test'], 1)
            maps += 1
        left = [0] * 2056
        row(left, 0, 0)
        right = left.copy()
        right[32] = 1
        (work / 'left.jed').write_text(jed(left))
        (work / 'right.jed').write_text(jed(right))
        run('jedcompare', ['left.jed', 'right.jed'])
        right[2048] = 1
        (work / 'right.jed').write_text(jed(right))
        run('jedcompare', ['left.jed', 'right.jed'], 1)
        for name, pins, bits in [('p1016pe8', 24, left), ('p1016pe8', 28, left[:-1]),
                                  (None, 28, left), ('p1016pe8lcc', 28, left),
                                  ('p1016pe8x', 28, left)]:
            (work / 'test.jed').write_text(jed(bits, name, pins))
            run('jedcompare', ['test.jed', 'test.jed'], 2)
    print(f'PASS: {maps} raw ECL16PE8 maps and {checks} checks')


if __name__ == '__main__':
    main()
