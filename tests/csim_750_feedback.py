#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check pre-inverter 750 register feedback in compiled and raw fuse maps."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from atf750c_mapping import CELLS
from defects import fuses


def row(bits, index, column=None):
    bits[index * 84:(index + 1) * 84] = [1] * 84
    if column is not None:
        bits[index * 84 + column] = 0


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    compiled = raw_maps = 0
    with tempfile.TemporaryDirectory(prefix='csim-750-feedback-') as tmp:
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
            routes = ('direct', 'complement', 'alias', 'self', 'dfb')
            if enhanced:
                routes += ('tfb',)
            count = 14394 if not enhanced else 14435 if base == 'v750b' else 14504
            pins = [2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
                    16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
            def number(p):
                return p if not lcc else pins[p - 1] if p <= 24 else p + 4
            for i, (pin, first, terms) in enumerate(CELLS):
                observer, start, nterms = CELLS[(i + 1) % len(CELLS)]
                for kind, low in itertools.product(('d', 't') if enhanced else ('d',), (0, 1)):
                    output = '!q' if low else 'q'
                    for route in routes:
                        work = root / f'{device}-{pin}-{kind}-{low}-{route}'
                        work.mkdir()
                        source = (f'Name test; Device {device}; pin {number(1)}=clk; '
                                  f'pin {number(2)}=a; pin {number(5)}=rst; pin {number(6)}=en; '
                                  f'pin {number(7)}=pre; pin {number(pin)}={output}; '
                                  f'pin {number(observer)}=y; ')
                        data = '(a&!q)#(!a&q)' if route == 'self' else 'a'
                        source += f'q.{kind}={data}; q.ar=rst; q.sp=pre; q.oe=en; '
                        source += 'q.ckmux=clk; ' if enhanced and i % 2 else 'q.ck=clk; '
                        source += (f'pinnode {number(pin + 21)}=b; y=b;' if route == 'alias' else
                                   'y=!q;' if route == 'complement' else
                                   f'y=q.{route};' if route in ('dfb', 'tfb') else 'y=q;')
                        (work / 'test.pld').write_text(source)
                        run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
                        bits = fuses(work / 'test.jed')
                        assert len(bits) == count
                        if route != 'self':
                            # The observer's first product reads the silicon
                            # Q pair, independent of package/output polarity.
                            expected = [1] * 84
                            expected[78 - 8 * i + int(route == 'complement')] = 0
                            assert bits[start * 84:(start + 1) * 84] == expected, work.name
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
                                term = a ^ state if route == 'self' else a
                                state = 1 if preset else state ^ term if kind == 't' else term
                            vectors.append(clock + f'{a}{reset}{enable}{preset}' +
                                           ('LH'[state ^ low] if enable else 'Z') +
                                           'LH'[state ^ (route == 'complement')])
                        si = f'ORDER:clk,a,rst,en,pre,{output},y;\nVECTORS:\n' + '\n'.join(vectors) + '\n'
                        (work / 'test.si').write_text(si)
                        modes = ('-fl',) if route in ('dfb', 'tfb') else ('-l', '-fl')
                        for flags in modes:
                            run('csim', [flags, '-u', library, 'test'], work)
                        if pin == 23 and route == 'complement':
                            (work / 'test.si').write_text(si.replace(vectors[0], vectors[0][:-1] + 'L', 1))
                            for flags in ('-l', '-fl'):
                                assert 'for y' in run('csim', [flags, '-u', library, 'test'], work, 1)
                        compiled += 1

                    # A separate map has no compiler or ABS input: two
                    # observers read Q and !Q while the pad can be inverted.
                    work = root / f'{device}-{pin}-{kind}-{low}-raw'
                    work.mkdir()
                    other, other_start, other_terms = CELLS[(i + 2) % len(CELLS)]
                    bits = [0] * count
                    row(bits, first, 75)  # input 2
                    row(bits, first + terms + 1, 83)  # product clock, input 1
                    row(bits, first + terms + 4)  # output enabled
                    bits[14364 + 3 * i:14367 + 3 * i] = [0, 0, 1 - low]
                    if enhanced:
                        bits[14397 + 4 * i] = int(kind == 't')
                    for p, r, n, col in [(observer, start, nterms, 78 - 8 * i),
                                         (other, other_start, other_terms, 79 - 8 * i)]:
                        row(bits, r, col)
                        row(bits, r + n + 4)
                        cfg = 14364 + 3 * (23 - p)
                        bits[cfg:cfg + 3] = [1, 0, 1]
                    if count == 14504:
                        bits[14499:14501] = [int('ext' in base), int('ppk' in base)]
                    (work / 'test.jed').write_text(f'\x02Device {device}\n*QF{count}*QP{28 if lcc else 24}*L0 '
                                                 + ''.join(map(str, bits)) + '*\x030000')
                    states = [0, 1, 0, 0] if kind == 't' else [0, 1, 1, 0]
                    vectors = [clock + 'LH'[q ^ low] + 'LH'[q] + 'LH'[1 - q] + 'LH'[q]
                               for clock, q in zip(('C0', 'C1', 'C1', 'C0'), states)]
                    order = ','.join(f'P{number(p)}' for p in (1, 2, pin, observer, other, pin + 21))
                    (work / 'test.si').write_text(f'ORDER:{order};\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                    run('csim', ['-fl', '-u', library, 'test'], work)
                    raw_maps += 1
    print(f'PASS: {compiled} compiled feedback designs and {raw_maps} independent fuse maps')


if __name__ == '__main__':
    main()
