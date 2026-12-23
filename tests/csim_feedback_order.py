#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check floating feedback during initialization and reordered vector input."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    suffix = '.exe' if os.name == 'nt' else ''
    mapping = (2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
               16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28)
    # q is released, driven by its equation, externally driven while
    # disabled, then released again. y observes q through physical feedback.
    rows = ('00ZX', '01LL', '11HH', '10ZX', '001H', '000L', '00ZX')
    count = 0
    with tempfile.TemporaryDirectory(prefix='csim-feedback-order-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            p = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)],
                               cwd=work, env=env, capture_output=True, text=True, timeout=20)
            assert p.returncode == expected, (device, pin, order, tool, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for base, lcc, pin, order in itertools.product(
                ('g20xv10', 'g20xv10i', 'g20xv10f'), (False, True), (15, 21),
                ('a,en,q,y', 'y,q,en,a', 'q,a,y,en')):
            device = base + ('lcc' if lcc else '')
            number = lambda p: mapping[p - 1] if lcc else p
            (work / 'probe.pld').write_text(
                f'Name probe; Device {device}; pin {number(6)}=a; pin {number(7)}=en; '
                f'pin {number(pin)}=q; pin {number(14)}=y; q=a; q.oe=en; y=q;\n')
            names = order.split(',')
            indices = [('a', 'en', 'q', 'y').index(n) for n in names]
            expected = [''.join(row[i] for i in indices) for row in rows]
            vectors = [row.replace('X', '*') for row in expected]
            header = f'ORDER:{order};\nVECTORS:\n'
            (work / 'probe.si').write_text(header + '\n'.join(vectors) + '\n')
            for tool, args in [('cupl', ['-jasn', '-u', library, 'probe.pld']),
                               ('csim', ['-l', '-u', library, 'probe'])]:
                output = run(tool, args)
                # '*' accepts any result, so explicitly require unknown
                # feedback after release instead of masking a stale value.
                actual = re.findall(r'^\d{4}:\s*([01HLZX]+)\s*$', output, re.MULTILINE)
                assert actual == expected, (device, pin, order, actual, expected, output)
            wrong = list(vectors)
            last_driven = list(wrong[-2])
            last_driven[names.index('y')] = 'H'
            wrong[-2] = ''.join(last_driven)
            (work / 'probe.si').write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', ['-l', '-u', library, 'probe'], 1)
            count += 1
    print(f'PASS: {count} feedback initialization/order cases and negative controls')


if __name__ == '__main__':
    main()
