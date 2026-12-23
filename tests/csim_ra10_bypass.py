#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""RA10 bypass output and unspecified register state after AR/AP release."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC

PACKAGES = {
    'p20ra10': tuple(range(25)),
    'p20ra10lcc': DIP24_TO_LCC,
    'p20ra10mlcc': (0, 1, 2, 3, 5, 6, 7, 8, 9, 10, 12, 13,
                   14, 15, 16, 17, 19, 20, 21, 22, 23, 24, 26, 27, 28),
    'p20ra10slcc': (0, 1, 2, 3, 4, 6, 7, 9, 10, 12, 13, 14,
                   15, 16, 17, 18, 20, 21, 22, 23, 24, 25, 26, 27, 28),
    'g20ra10': tuple(range(25)),
    'g20ra10lcc': DIP24_TO_LCC,
}


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='ra10-bypass-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, phase, inverse in itertools.product(PACKAGES, (0, 1), (0, 1)):
            pin = lambda p: PACKAGES[name][p]
            text = (f'Name test;Device {name};pin {pin(2)}=a;'
                    f'pin {pin(3)}=clk;pin {pin(4)}=reset;pin {pin(5)}=preset;')
            low = [(i+phase) % 2 for i in range(10)]
            for mc in range(10):
                text += (f'pin {pin(23-mc)}={"!" if low[mc] else ""}q{mc};'
                         f'q{mc}.d={"!" if inverse else ""}a;'
                         f'q{mc}.ck=clk;q{mc}.ar=reset;q{mc}.ap=preset;')
            (work / 'test.pld').write_text(text.replace(';', ';\n'))
            run('cupl', ['-jaxm0', '-u', library, 'test.pld'])
            # The bypass mux selects D while AR and AP both assert. The
            # manufacturer specifies no stored Q for that combination.
            steps = [('0010', 'reset'), ('0011', 0), ('0111', 1),
                     ('0000', None), ('C100', 1), ('0011', 0),
                     ('0000', None), ('0010', 'reset'), ('0000', 'reset'),
                     ('0101', 'preset'), ('0000', 'preset'), ('C000', 0)]
            vectors = []
            for inputs, result in steps:
                if result is None:
                    outputs = 'X'*10
                elif result in ('reset', 'preset'):
                    outputs = ''.join('LH'[v ^ (result == 'reset')] for v in low)
                else:
                    outputs = 'LH'[result ^ inverse]*10
                vectors.append(inputs + outputs)
            header = 'ORDER:clk,a,reset,preset,' + ','.join(f'q{i}' for i in range(10)) + ';\nVECTORS:\n'
            si = work / 'test.si'
            si.write_text(header + '\n'.join(vectors) + '\n')
            output = run('csim', ['-l', '-u', library, 'test'])
            rows = re.findall(r'^\d{4}:\s*(.*?)\s*$', output, re.M)
            assert len(rows) == len(vectors), output
            for i in (3, 6):
                assert re.sub(r'\s+', '', rows[i]).endswith('X'*10), (name, rows[i])
            for value in ('L', 'H'):
                wrong = vectors.copy()
                wrong[3] = wrong[3][:-1] + value
                si.write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', ['-l', '-u', library, 'test'], 1)
    print(f'PASS: {checks} RA10 bypass state checks')


if __name__ == '__main__':
    main()
