#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""GAL20XV10 resets Q before its fixed output inverter, in every mode."""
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
    suffix = '.exe' if os.name == 'nt' else ''
    mapping = (2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
               16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28)
    count = 0
    with tempfile.TemporaryDirectory(prefix='gal20x-powerup-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            p = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)],
                               cwd=work, env=env, capture_output=True, text=True, timeout=20)
            assert p.returncode == expected, (device, pin, low, xor, tool, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for base, lcc, pin, low, xor in itertools.product(
                ('g20xv10', 'g20xv10i', 'g20xv10f'), (False, True),
                range(14, 24), (False, True), (False, True)):
            device = base + ('lcc' if lcc else '')
            number = lambda p: mapping[p - 1] if lcc else p
            (work / 'probe.pld').write_text(
                f'Name probe;Device {device};pin {number(1)}=clk;pin {number(2)}=a;'
                f'pin {number(3)}=b;pin {number(5)}=en;pin {number(13)}=disable;'
                f'pin {number(pin)}={"!" if low else ""}q;q.d={"a$b" if xor else "a"};'
                f'{"" if xor else "q.oe=en;"}\n')
            vectors = ['00010' + ('L' if low else 'H'), 'C1010H', '00010H',
                       'C0010L', '00010L', '00001Z', 'C1001Z', '00010H']
            (work / 'probe.si').write_text('ORDER:clk,a,b,en,disable,q;\nVECTORS:\n' +
                                          '\n'.join(vectors) + '\n')
            run('cupl', ['-jaxm1', '-u', library, 'probe.pld'])
            output = run('csim', ['-l', '-u', library, 'probe'])
            assert len(re.findall(r'^\d{4}:', output, re.M)) == len(vectors)
            # Wrong power-up must be rejected, not silently left unknown.
            wrong = vectors.copy()
            wrong[0] = wrong[0][:-1] + ('H' if low else 'L')
            (work / 'probe.si').write_text('ORDER:clk,a,b,en,disable,q;\nVECTORS:\n' +
                                          '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', ['-l', '-u', library, 'probe'], 1)
            count += 1
    print(f'PASS: {count} GAL20XV10 register power-up cases and negative controls')


if __name__ == '__main__':
    main()
