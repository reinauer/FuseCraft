#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Intel 85C508 latch rows, columns and gate from raw maps.

Intel 1989 Microcomputer Programmable Logic Handbook, pp. 3-38 to 3-44:
each of the eight output latches is fed by one NAND product term over
the sixteen dedicated inputs; "a true condition on a p-term drives the
output low". The latches follow their data while ALE (pin 15) is high
and hold it after ALE falls. Outputs 18-25 are always driven and do not
feed the array. No power-up state is guaranteed. The JEDEC order is the
catalog's (and WinCUPL's): row k drives pin 18 + k, and the columns
below pair each input's true and complement literal.
"""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

COLUMNS = {2: 0, 3: 2, 6: 4, 7: 6, 10: 8, 11: 10, 16: 12, 17: 14,
           26: 16, 27: 18, 12: 20, 13: 22, 8: 24, 9: 26, 4: 28, 5: 30}
OUTPUTS = list(range(18, 26))
ALE = 15
FUSES = 256


def row(bits, index, *literals):
    first = 32 * index
    bits[first:first + 32] = [1] * 32
    for column in literals:
        bits[first + column] = 0


def jed(bits, name='pc508', pins=28):
    return ('\x02' + (f'Device {name}\n' if name else 'raw\n') +
            f'*QF{len(bits)}*QP{pins}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='pc508-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(bits, order, rows):
            nonlocal maps
            (work / 'test.jed').write_text(jed(bits))
            header = 'ORDER:' + ','.join(f'P{p}' for p in order) + ';\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            run('csim', ['-fl', 'pc508', 'test'])
            wrong = rows.copy()
            pos = max(i for i, c in enumerate(wrong[-1]) if c in 'HL')
            wrong[-1] = wrong[-1][:pos] + 'LH'[wrong[-1][pos] == 'L'] + wrong[-1][pos + 1:]
            (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', ['-fl', 'pc508', 'test'], 1)
            maps += 1

        # Every row, input and literal phase. The other rows connect both
        # literals of every input: their false products drive high.
        for k, (pin, column), phase in itertools.product(range(8), COLUMNS.items(), (0, 1)):
            bits = [0] * FUSES
            row(bits, k, column + phase)
            rows, state = [], None
            for ale, a in [(0, 1), (1, 0), (1, 1), (0, 0), (0, 1), (1, 0), (0, 1)]:
                if ale:
                    state = 1 - (a ^ phase)
                shown = 'X' if state is None else 'LH'[state]
                others = 'X' if state is None else 'H'
                rows.append(f'{ale}{a}' + shown + others)
            other = OUTPUTS[(k + 1) % 8]
            simulate(bits, [ALE, pin, OUTPUTS[k], other], rows)
        # An unprogrammed (erased) row has no connection: its product is
        # true and drives the output low. Two literals form an AND.
        bits = [0] * FUSES
        row(bits, 0)
        row(bits, 1, COLUMNS[2], COLUMNS[3] + 1)
        rows = []
        for a, b in itertools.product((0, 1), repeat=2):
            rows.append(f'1{a}{b}L' + 'LH'[1 - (a & (1 - b))])
        simulate(bits, [ALE, 2, 3, 18, 19], rows)
        # A compiled design, with an active-low pin declaration, through
        # ABS and JEDEC simulation: unknown until ALE first opens the
        # latches. Test values are logical; r is low while pin 19 is high.
        (work / 'design.pld').write_text(
            'Name design;\nDevice pc508;\nPin 2 = a;\nPin 3 = b;\nPin 15 = ale;\n'
            'Pin 18 = q;\nPin 19 = !r;\n!q.l = a & !b;\nr.l = !a & b;\n')
        run('cupl', ['-jax', 'design'])
        rows = []
        for ale, a, b in [(0, 1, 0), (1, 1, 0), (0, 0, 0), (1, 0, 1), (1, 1, 0), (0, 0, 1)]:
            if ale:
                q = 1 - (a & (1 - b))
                r = (1 - a) & b
            rows.append(f'{ale}{a}{b}' + ('XX' if ale == 0 and not rows else 'LH'[q] + 'LH'[r]))
        (work / 'design.si').write_text('Name design;\nDevice pc508;\nORDER: ale, a, b, q, r;\n'
                                        'VECTORS:\n' + '\n'.join(rows) + '\n')
        for flags in ('-l', '-fl'):
            run('csim', [flags, 'pc508', 'design'])
        # No power-up value is assumed: a defined first expectation fails.
        text = (work / 'design.si').read_text().replace('010XX', '010HH')
        (work / 'design.si').write_text(text)
        for flags in ('-l', '-fl'):
            assert 'user expected (H) for q' in run('csim', [flags, 'pc508', 'design'], 1)
        # Equivalence: changing a connection of a contradictory row keeps
        # it false; removing a literal is distinguished.
        left = [0] * FUSES
        row(left, 0, COLUMNS[2])
        right = left.copy()
        right[32 * 3 + 7] = 1
        (work / 'left.jed').write_text(jed(left))
        (work / 'right.jed').write_text(jed(right))
        # No power-up state is guaranteed: the proof needs latch preloads.
        unknown = run('jedcompare', ['--sequential', 'left.jed', 'right.jed'], 2)
        assert 'inconclusive' in unknown, unknown
        states = run('jedcompare', ['--sequential', '--list-state', 'left.jed'])
        assert all(f'L{pin}' in states for pin in OUTPUTS), states
        known = ','.join(f'L{pin}=1' for pin in OUTPUTS)
        preload = ['--sequential', '--preload-left', known, '--preload-right', known]
        assert 'Equivalent' in run('jedcompare', [*preload, 'left.jed', 'right.jed'])
        right = left.copy()
        right[COLUMNS[2]] = 1
        (work / 'right.jed').write_text(jed(right))
        assert 'Not equivalent' in run('jedcompare', [*preload, 'left.jed', 'right.jed'], 1)
        # The exact fuse count and package are required.
        (work / 'test.jed').write_text(jed(left[:-1]))
        run('csim', ['-fl', 'pc508', 'test'], 1)
        (work / 'test.jed').write_text(jed(left, pins=24))
        run('jedcompare', ['test.jed', 'test.jed'], 2)
    print(f'PASS: {maps} raw 85C508 maps, {checks} checks')


if __name__ == '__main__':
    main()
