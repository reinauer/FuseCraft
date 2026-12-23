#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Explicit register feedback agrees with ordinary feedback at both polarities."""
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
    families = [('p18cv8', range(12,20), (1,2,3)),
                ('p20cg10', range(14,24), (1,2,3)),
                ('p20cg10lcc', (17,18,19,20,21,23,24,25,26,27), (2,3,4)),
                ('p22cv10z', range(14,24), (1,2,3)),
                ('p22cv10lcc', (17,18,19,20,21,23,24,25,26,27), (2,3,4)),
                ('p26v12', (15,16,17,18,19,20,22,23,24,25,26,27), (1,2,3))]
    count = 0
    with tempfile.TemporaryDirectory(prefix='explicit-feedback-') as tmp:
        work = Path(tmp)

        def run(tool, args, expected=0):
            p = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)],
                cwd=work, env=env, capture_output=True, text=True, timeout=30)
            assert p.returncode == expected, (device, pin, low, extension, p.stdout, p.stderr)
            return p.stdout

        for device, pins, (clock, data, enable) in families:
            for pin, low, extension in itertools.product(pins, (0,1), ('', '.dfb')):
                other = pins[0] if pin != pins[0] else pins[1]
                clock_mux = 'q.ckmux=clk;' if device == 'p26v12' else ''
                (work / 'test.pld').write_text(f'Name test;Device {device};pin {clock}=clk;'
                    f'pin {data}=a;pin {enable}=en;pin {pin}={"!" if low else ""}q;'
                    f'pin {other}=y;q.d=a;q.oe=en;y=q{extension};{clock_mux}\n')
                run('cupl', ['-jaxm1', '-u', library, 'test.pld'])
                vectors = ['001LL', 'C11HH', '000ZH', 'C00ZL', '001LL', 'C11HH']
                (work / 'test.si').write_text('ORDER:clk,a,en,q,y;\nVECTORS:\n'+'\n'.join(vectors)+'\n')
                output = run('csim', ['-l', '-u', library, 'test'])
                assert len(re.findall(r'^\d{4}:', output, re.M)) == len(vectors)
                wrong = vectors.copy()
                wrong[-1] = wrong[-1][:-1] + 'L'
                (work / 'test.si').write_text('ORDER:clk,a,en,q,y;\nVECTORS:\n'+'\n'.join(wrong)+'\n')
                assert 'user expected' in run('csim', ['-l', '-u', library, 'test'], 1)
                count += 1
    print(f'PASS: {count} feedback configurations and negative controls')


if __name__ == '__main__':
    main()
