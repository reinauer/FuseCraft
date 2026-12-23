#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Numbered Q1 aliases observe the physical register before its buffer."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

PINS = [*range(4, 16), 17, 18, 19, *range(21, 32),
        *range(38, 50), 51, 52, 53, *range(55, 66)]
CLOCKS = [2, 32, 36, 66]


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    count = 0
    with tempfile.TemporaryDirectory(prefix='atv5000-register-alias-') as tmp:
        work = Path(tmp)
        def run(tool, args, expected=0):
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            assert p.returncode == expected, (mc, kind, low, alias_low, tool, p.stdout, p.stderr)
            return p.stdout + p.stderr
        for mc, kind, low, alias_low in itertools.product(range(52), ('d', 't'), (0, 1), (0, 1)):
            q, j = divmod(mc, 13)
            alias = 145 + q * 13 + (j if q % 2 else 12 - j)
            observer = PINS[q * 13 + (j + 1) % 13]
            data, enable = [p for p in [1, 2, 32, 34, 35, 36, 66, 68] if p != CLOCKS[q]][:2]
            (work / 'test.pld').write_text(f'Name test;Device v5000;pin {CLOCKS[q]}=clk;'
                f'pin {data}=a;pin {enable}=en;pin {PINS[mc]}={"!" if low else ""}p;'
                f'pinnode {alias}={"!" if alias_low else ""}r;pin {observer}=y;'
                f'p.{kind}=a;p.oe=en;y=r;')
            run('cupl', ['-jaxm1', '-u', library, 'test.pld'])
            state = 0
            vectors = []
            for clock, a, en in [('0',0,1),('C',1,1),('0',0,0),('C',1,0),('C',0,1)]:
                if clock == 'C':
                    state = state ^ a if kind == 't' else a
                vectors.append(f'{clock}{a}{en}' + ('LH'[state] if en else 'Z') + 'LH'[state ^ alias_low])
            header = 'ORDER:clk,a,en,p,y;\nVECTORS:\n'
            si = work / 'test.si'
            si.write_text(header + '\n'.join(vectors) + '\n')
            for flags in ('-l', '-fl'):
                run('csim', [flags, '-u', library, 'test'])
            vectors[-1] = vectors[-1][:-1] + ('H' if vectors[-1][-1] == 'L' else 'L')
            si.write_text(header + '\n'.join(vectors) + '\n')
            for flags in ('-l', '-fl'):
                assert 'user expected' in run('csim', [flags, '-u', library, 'test'], 1)
            count += 1
    print(f'PASS: {count} numbered-register alias configurations in ABS and JEDEC modes')


if __name__ == '__main__':
    main()
