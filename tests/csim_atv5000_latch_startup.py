#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""ATV5000 latch startup stays unknown until a defined sample."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from csim_atv5000 import PINS, CLOCKS, LCLOCKS


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='atv5000-latch-startup-') as tmp:
        root = Path(tmp)
        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str,args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            assert p.returncode == expected, (work.name, args, p.stdout, p.stderr)
            checks += 1
            return p.stdout + p.stderr
        for mc, mode in itertools.product(range(52), ('input','comb','d','t')):
            work = root / f'{mc}-{mode}'
            work.mkdir()
            pin, observer, enable, clock = PINS[mc], PINS[(mc+13)%52], LCLOCKS[mc//13], CLOCKS[mc//13]
            data = next(p for p in (1,2,32,34,35,36,66,68) if p not in (enable,clock))
            registered = mode in ('d','t')
            source = f'Name test;Device v5000;pin {enable}=le;pin {pin}=p;pin {observer}=y;'
            if mode == 'input':
                source += 'y=p.lq;'
                order = 'le,p,y'
            else:
                source += f'pin {data}=a;y=p.iol;'
                source += f'pin {clock}=clk;p.{mode}=a;' if registered else 'p=a;'
                order = 'le,' + ('clk,' if registered else '') + 'a,p,y'
            (work/'test.pld').write_text(source)
            run('cupl', ['-jaxm1','-u',library,'test.pld'], work)
            state, previous, held = 0, 0, 'X'
            vectors = []
            for le, clk, a in [(1,0,0),(1,1,1),(1,0,0),(0,0,0),(1,0,0),
                               (1,1,0),(1,0,1),(0,0,1),(1,0,1),(1,1,1)]:
                if registered and clk and not previous:
                    state = a if mode == 'd' else state ^ a
                previous = clk
                pad = state if registered else a
                if le == 0:
                    held = 'LH'[pad]
                # A rising latch clock captures the current pad, including
                # a data change at that vector's initial settling step.
                if vectors and le and vectors[-1][0] == '0':
                    held = 'LH'[pad]
                inputs = f'{le}' + (f'{clk}' if registered else '') + f'{a}'
                vectors.append(inputs + ('' if mode == 'input' else 'LH'[pad]) + held)
            header = 'ORDER:' + order + ';\nVECTORS:\n'
            si = work/'test.si'
            for flags in ('-l','-fl'):
                si.write_text(header + '\n'.join(vectors) + '\n')
                text = run('csim', [flags,'-u',library,'test'], work)
                lines = re.findall(r'^\d{4}:.*$', text, re.M)
                assert len(lines) == len(vectors), text
                assert all(line.rstrip().endswith('X') for line in lines[:3]), text
                # Neither definite value may satisfy a closed startup latch.
                for value in 'LH':
                    wrong = vectors.copy()
                    wrong[0] = wrong[0][:-1] + value
                    si.write_text(header + '\n'.join(wrong) + '\n')
                    assert 'user expected' in run('csim', [flags,'-u',library,'test'], work, 1)
                wrong = vectors.copy()
                wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
                si.write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', [flags,'-u',library,'test'], work, 1)
            text = run('jedcompare', ['--sequential','test.jed','test.jed'], work, 2)
            assert 'indeterminate' in text, text
    print(f'PASS: {checks} unknown latch startup, capture and register-reset checks')


if __name__ == '__main__':
    main()
