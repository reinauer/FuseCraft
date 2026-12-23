#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent PLS151 input direction and shared control regression."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from defects import fuses

PADS = [7, 8, 9, 11, 12, 13, 14, 15, 16, 17, 18, 19]
COLUMNS = {pin: 2 * i for i, pin in enumerate(list(range(1, 7)) + list(reversed(PADS)))}


def row(bits, index, *literals):
    bits[index * 36:index * 36 + 36] = [1] * 36
    for literal in literals:
        bits[index * 36 + literal] = 0


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='pls151-input-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for src, dest, low, inverse in itertools.product(range(12), range(12), (0, 1), (0, 1)):
            if src == dest:
                continue
            # S(src)=1 disconnects only that pad, even in the same OE bank.
            expected = [0] * 564
            expected[552 + src] = 1
            expected[540 + dest] = 1 - low
            row(expected, dest, COLUMNS[PADS[src]] + inverse)
            row(expected, 14 - dest // 4, COLUMNS[1])
            device = 'F151' if src % 2 else 'f151'
            body = (f'Name test;Device {device};pin 1=en;pin {PADS[src]}=a;'
                    f'pin {PADS[dest]}={"!" if low else ""}q;'
                    f'q={"!" if inverse else ""}a;q.oe=en;')
            (work / 'test.pld').write_text(body)
            run('cupl', ['-jafm0', '-u', library, 'test.pld'])
            assert fuses(work / 'test.jed') == expected, (src, dest, low, inverse)
            vectors = ['00Z', '10Z', '01' + 'LH'[inverse], '11' + 'LH'[1 ^ inverse]]
            (work / 'test.si').write_text('ORDER:a,en,q;\nVECTORS:\n' + '\n'.join(vectors) + '\n')
            run('csim', ['-l', '-u', library, 'test'])
            maps += 1
        # Independent input disable must not relax the shared row capacity.
        (work / 'test.pld').write_text('Name test;Device f151;pin 1=a;pin 2=b;'
                                      'pin 7=q;pin 8=r;q=a;r=b;q.oe=a;r.oe=b;')
        assert 'excessive number of product terms' in run(
            'cupl', ['-jm0', '-u', library, 'test.pld'], 1)
    print(f'PASS: {maps} complete input-direction maps, {checks} checks')


if __name__ == '__main__':
    main()
