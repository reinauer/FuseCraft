#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""DFB and TFB read one 750 register, including cross-type feedback loops."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from atf750c_mapping import CELLS
from defects import fuses


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='csim-750-extensions-') as tmp:
        root = Path(tmp)

        def run(tool, args, work, expected=0):
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            assert p.returncode == expected, (work.name, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for base, lcc in itertools.product(('v750', 'v750b', 'v750c', 'v750cext',
                                            'v750cppk', 'v750cextppk'), (False, True)):
            device = base + ('lcc' if lcc else '')
            enhanced = base != 'v750'
            pins = [2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
                    16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
            def number(p):
                return pins[p - 1] if lcc else p
            for i, cell in enumerate(CELLS):
                pin = cell[0]
                ypin = CELLS[(i + 1) % len(CELLS)][0]
                zpin = CELLS[(i + 2) % len(CELLS)][0]
                for kind, low, loop in itertools.product(('d', 't') if enhanced else ('d',),
                                                         (0, 1), (False, True)):
                    work = root / f'{device}-{pin}-{kind}-{low}-{loop}'
                    work.mkdir()
                    output = '!q' if low else 'q'
                    cross = 'tfb' if enhanced and kind == 'd' else 'dfb'
                    data = f'(a&!q.{cross})#(!a&q.{cross})' if loop else 'a'
                    source = (f'Name test; Device {device}; pin {number(1)}=clk; '
                              f'pin {number(2)}=a; pin {number(5)}=rst; pin {number(6)}=en; '
                              f'pin {number(7)}=pre; pin {number(pin)}={output}; '
                              f'pin {number(ypin)}=y; pin {number(zpin)}=z; '
                              f'q.{kind}={data}; q.ar=rst; q.sp=pre; q.oe=en; ')
                    source += 'q.ckmux=clk; ' if enhanced and i % 2 else 'q.ck=clk; '
                    source += 'y=q.dfb; z=!q.' + ('tfb;' if enhanced else 'dfb;')
                    (work / 'test.pld').write_text(source)
                    run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
                    bits = fuses(work / 'test.jed')
                    if enhanced:
                        # Neither feedback extension may select D/T mode.
                        assert bits[14397 + 4 * i] == int(kind == 't'), work.name
                    events = [('0', 0, 0, 1, 0), ('C', 1, 0, 1, 0),
                              ('C', 1, 0, 1, 0), ('0', 0, 0, 0, 0),
                              ('C', 1, 0, 0, 0), ('0', 0, 1, 0, 0),
                              ('0', 0, 0, 1, 1), ('C', 0, 0, 1, 1),
                              ('C', 0, 0, 1, 0), ('C', 1, 0, 1, 0)]
                    state, vectors = 0, []
                    for clock, a, reset, enable, preset in events:
                        if reset:
                            state = 0
                        elif clock == 'C':
                            term = a ^ state if loop else a
                            state = 1 if preset else state ^ term if kind == 't' else term
                        vectors.append(clock + f'{a}{reset}{enable}{preset}' +
                                       ('LH'[state ^ low] if enable else 'Z') +
                                       'LH'[state] + 'LH'[1 - state])
                    si = f'ORDER:clk,a,rst,en,pre,{output},y,z;\nVECTORS:\n' + '\n'.join(vectors) + '\n'
                    (work / 'test.si').write_text(si)
                    # Check ABS state here; the independent register-feedback
                    # regression verifies JEDEC routing and column polarity.
                    run('csim', ['-l', '-u', library, 'test'], work)
                    if pin == 23:
                        wrong = vectors[1][:-2] + 'LH'[1 - int(vectors[1][-2] == 'H')] + vectors[1][-1]
                        (work / 'test.si').write_text(si.replace(vectors[1], wrong, 1))
                        assert 'for y' in run('csim', ['-l', '-u', library, 'test'], work, 1)
                    checks += 1
    print(f'PASS: {checks} designs with shared DFB/TFB state, controls and feedback loops')


if __name__ == '__main__':
    main()
