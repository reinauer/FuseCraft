#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Preload physical latches independently of their output registers."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from csim_atv5000 import PINS, CLOCKS, LCLOCKS
from csim_v8h_jed import blank, product, OUTPUTS, PLCC


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='jedcompare-latches-') as tmp:
        root = Path(tmp)
        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str,args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            assert p.returncode == expected, (work.name, args, p.stdout, p.stderr)
            checks += 1
            return p.stdout + p.stderr
        def prove(work, pin, enable, closed, register):
            text = run('jedcompare', ['--list-state','test.jed'], work)
            names = re.findall(r'^([LR]\d+)=[01X]$', text, re.M)
            assert len(names) == len(set(names)), text
            latch = f'L{pin}'
            assert latch in names, text
            if register:
                assert f'R{pin}' in names, text
            def compare(left, right, expected=0):
                return run('jedcompare', ['--sequential', '--preload-left', left,
                    '--preload-right', right, 'test.jed', 'test.jed'], work, expected)
            assert 'Equivalent:' in compare(latch+'=s', latch+'=s')
            text = compare(latch+'=0', latch+'=1', 1)
            assert 'Not equivalent' in text and 'Step 0:' in text
            first = re.search(r'^Step 0:.*$', text, re.M).group()
            assert f'P{enable}={closed}' in first, text
            if register:
                # Both storage elements may occupy the same physical pin.
                assert 'Equivalent:' in compare(f'{latch}=s,R{pin}=t', f'{latch}=s,R{pin}=t')
                text = compare(f'{latch}=0,R{pin}=0', f'{latch}=0,R{pin}=1', 1)
                assert 'Not equivalent' in text and 'Step 0:' in text, text
        for mc, mode in itertools.product(range(52), ('input','comb','reg')):
            q = mc // 13
            work = root / f'atv5000-{mc}-{mode}'
            work.mkdir()
            pin, observer, enable, clock = PINS[mc], PINS[(mc+13)%52], LCLOCKS[q], CLOCKS[q]
            data = next(p for p in (1,2,32,34,35,36,66,68) if p not in (enable,clock))
            source = f'Name test;Device v5000;pin {enable}=le;pin {pin}=p;pin {observer}=y;'
            if mode == 'input':
                source += 'y=p.lq;'
            else:
                source += f'pin {data}=a;y=p.iol;'
                source += f'pin {clock}=clk;p.d=a;' if mode == 'reg' else 'p=a;'
            (work/'test.pld').write_text(source)
            run('cupl', ['-jaxm1','-u',library,'test.pld'], work)
            prove(work, pin, enable, 1, mode == 'reg')
        for lcc, mc, mode in itertools.product((False, True), range(8), ('input','comb','reg')):
            work = root / f'hd-{lcc}-{mc}-{mode}'
            work.mkdir()
            bits = blank('registered')
            pin = 2+mc if mode == 'input' else OUTPUTS[mc]
            observer = (mc+1)%8
            if mode == 'input':
                bits[2194+mc] = 0
            else:
                bits[2202+mc] = 0
                if mode == 'reg':
                    bits[2120+mc] = 0
                    product(bits, mc*8, 'registered', 2)
                else:
                    product(bits, mc*8, 'registered')
                    product(bits, mc*8+1, 'registered', 2)
            product(bits, observer*8, 'registered')
            product(bits, observer*8+1, 'registered', pin)
            (work/'test.jed').write_text(f'\x02raw*QF2226*QP{28 if lcc else 24}*L0 ' +
                                        ''.join(map(str,bits)) + '*\x030000\n')
            physical = lambda p: PLCC[p-1] if lcc else p
            prove(work, physical(pin), physical(4), 0, mode == 'reg')
    print(f'PASS: {checks} latch listings, symbolic preloads and state counterexamples')


if __name__ == '__main__':
    main()
