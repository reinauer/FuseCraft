#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Hidden D feedback samples the array before output polarity."""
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
    checks = 0
    with tempfile.TemporaryDirectory(prefix='hidden-d-polarity-') as tmp:
        work = Path(tmp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        # PLDC18G8 has Q-bar feedback independent of the physical output
        # polarity. The data sum feeds D before the output polarity mux.
        for cell, low, inverse in itertools.product(range(8), (0, 1), (0, 1)):
            observer = (cell + 1) % 8
            source = (f'Name test;Device p18g8;pin 1=clk;pin 2=a;pin 3=en;'
                      f'pin {19-cell}={"!" if low else ""}q;pin {19-observer}=obs;'
                      f'q={"!" if inverse else ""}a;q.oe=en;obs=q.dfb;obs.oe=en # !en;')
            (work / 'test.pld').write_text(source)
            run('cupl', ['-jaxm0','-u',library,'test.pld'])
            bits = fuses(work / 'test.jed')
            assert len(bits) == 2624
            assert bits[2592+4*cell:2596+4*cell] == [1-low, 1, 1, 0]
            # Independently inspect the programmed data and feedback rows.
            data = bits[(cell*9+1)*36:(cell*9+2)*36]
            assert [i for i, value in enumerate(data) if not value] == [4+inverse]
            observed = bits[(observer*9+1)*36:(observer*9+2)*36]
            assert [i for i, value in enumerate(observed) if not value] == [4*cell+2]
            state = previous = 0
            vectors = []
            for clock, a, enable in [(0,0,1),(0,1,1),(1,1,1),(1,0,1),(0,0,0),
                                      (1,0,0),(0,1,1),(1,1,0),(0,0,1),(1,0,1)]:
                if clock and not previous:
                    state = a ^ inverse
                previous = clock
                out = 'LH'[a ^ inverse] if enable else 'Z'
                vectors.append(f'{clock}{a}{enable}' + out + 'LH'[1-state])
            header = 'ORDER:clk,a,en,q,obs;\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
            result = run('csim', ['-l','-u',library,'test'])
            assert len(re.findall(r'^\d{4}:', result, re.M)) == len(vectors)
            for step in (0, 2, 5, 9):
                wrong = vectors.copy()
                wrong[step] = wrong[step][:-1] + ('H' if wrong[step][-1] == 'L' else 'L')
                (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', ['-l','-u',library,'test'], 1)
    print(f'PASS: {checks} hidden D feedback polarity checks')


if __name__ == '__main__':
    main()
