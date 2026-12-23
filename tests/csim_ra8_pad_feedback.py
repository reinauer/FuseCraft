#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL16RA8 registered feedback observes the physical output pad."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from defects import fuses


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='ra8-feedback-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for cell, low, inverse, explicit in itertools.product(range(8), (0, 1), (0, 1), (0, 1)):
            observer = (cell + 1) % 8
            source = 'q.io' if explicit else 'q'
            text = ('Name test;Device p16ra8;pin 2=a;pin 3=clk;pin 4=en;pin 11=disable;'
                    f'pin {19-cell}={"!" if low else ""}q;pin {19-observer}=observe;'
                    f'q.d=a;q.ck=clk;q.oe=en;observe={"!" if inverse else ""}{source};')
            (work / 'test.pld').write_text(text.replace(';', ';\n'))
            run('cupl', ['-jaxm0', '-u', library, 'test.pld'])
            bits = fuses(work / 'test.jed')
            expected = [0] * 2056
            def row(index, *columns):
                expected[index*32:(index+1)*32] = [int(c not in columns) for c in range(32)]
            for offset, col in ((0, 8), (1, 4), (4, 0)):
                row(cell*8+offset, col)
            for offset in (0, 2, 3):
                row(observer*8+offset)
            row(observer*8+4, cell*4+2+(low ^ inverse))
            expected[2048+cell] = 1-low
            expected[2048+observer] = 1
            assert bits == expected, (cell, low, inverse, explicit, 'feedback fuse map')
            vectors = []
            for value, enable in itertools.product((0, 1, 0), (1, 0, 1)):
                shown = 'LH'[value] if enable else str(1-value)
                feedback = value if enable else 1-value
                vectors.append(f'C{value}{enable}0{shown}' + 'LH'[feedback ^ inverse])
            # An undriven disabled pad cannot supply the retained register Q.
            vectors += ['0000ZX', '0010LL' if not inverse else '0010LH']
            header = 'ORDER:clk,a,en,disable,q,observe;\nVECTORS:\n'
            si = work / 'test.si'
            si.write_text(header + '\n'.join(vectors) + '\n')
            out = run('csim', ['-l', '-u', library, 'test'])
            actual = re.findall(r'^\d{4}:\s*([01CXLHZ]+)\s*$', out, re.M)
            assert len(actual) == len(vectors), out
            assert actual[-2].endswith('ZX'), ('undriven feedback must be unknown', out)
            wrong = vectors.copy()
            wrong[1] = wrong[1][:-1] + 'LH'[inverse]
            si.write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', ['-l', '-u', library, 'test'], 1)
            designs += 1
    print(f'PASS: {designs} RA8 pad-feedback maps and traces, {checks} checks')


if __name__ == '__main__':
    main()
