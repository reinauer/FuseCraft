#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Keep driven PLS151 feedback pads enabled in independently predicted maps."""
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
    with tempfile.TemporaryDirectory(prefix='pls151-feedback-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (args, p.returncode, p.stdout, p.stderr)

        for src, offset, src_low, dest_low, inverse in itertools.product(
                range(12), (1, 4), (0, 1), (0, 1), (0, 1)):
            dest = (src + offset) % 12
            expected = [0] * 564
            expected[540 + src] = 1 - src_low
            expected[540 + dest] = 1 - dest_low
            row(expected, src, COLUMNS[1])
            row(expected, dest, COLUMNS[PADS[src]] + (src_low ^ inverse))
            row(expected, 14 - src // 4)
            row(expected, 14 - dest // 4)
            device = 'F151' if src % 2 else 'f151'
            body = (f'Name test;Device {device};pin 1=a;'
                    f'pin {PADS[src]}={"!" if src_low else ""}q;'
                    f'pin {PADS[dest]}={"!" if dest_low else ""}r;'
                    f'q=a;r={"!" if inverse else ""}q;')
            (work / 'test.pld').write_text(body)
            run('cupl', ['-jafm0', '-u', library, 'test.pld'])
            assert fuses(work / 'test.jed') == expected, (src, dest, src_low, dest_low, inverse)
            vectors = [str(a) + 'LH'[a] + 'LH'[a ^ inverse] for a in (0, 1, 0)]
            (work / 'test.si').write_text('ORDER:a,q,r;\nVECTORS:\n' + '\n'.join(vectors) + '\n')
            run('csim', ['-l', '-u', library, 'test'])
            maps += 1
        # Input-only pads must still select their independent disconnect.
        (work / 'test.pld').write_text('Name test;Device f151;pin 7=a;pin 12=q;q=a;')
        run('cupl', ['-jm0', '-u', library, 'test.pld'])
        assert fuses(work / 'test.jed')[552:564] == [1] + [0] * 11
    print(f'PASS: {maps} complete output-feedback maps, {checks} checks')


if __name__ == '__main__':
    main()
