#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent PAL16N8 NAND products, enables and physical feedback."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

# TI Programmable Logic Data Book (1988), p. 2-29. Even rows enable
# each pad; the following row supplies its inverting data buffer.
COLUMNS = [2, 1, 3, 18, 4, 17, 5, 16, 6, 15, 7, 14, 8, 13, 9, 11]
OUTPUTS = list(range(19, 11, -1))


def row(bits, index, *literals):
    start = 32 * index
    bits[start:start + 32] = [1] * 32
    for column in literals:
        bits[start + column] = 0


def jed(bits, named=True, pins=20):
    title = 'Device p16n8\n' if named else 'raw\n'
    return f'\x02{title}*QF{len(bits)}*QP{pins}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = designs = 0
    with tempfile.TemporaryDirectory(prefix='pal16n8-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def vectors(order, rows, flags='-fl'):
            header = 'ORDER:' + ','.join(order) + ';\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            run('csim', [flags, '-u', library, 'p16n8', 'test'])
            wrong = rows.copy()
            wrong[-1] = wrong[-1][:-1] + ('L' if wrong[-1][-1] != 'L' else 'H')
            (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', [flags, '-u', library, 'p16n8', 'test'], 1)
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')

        def simulate(bits, pins, rows):
            nonlocal maps
            (work / 'test.jed').write_text(jed(bits))
            vectors([f'P{p}' for p in pins], rows)
            maps += 1

        # Exercise every data/enable row with every usable input column.
        # The source pad is disabled and externally driven when it is I/O.
        for mc, output in enumerate(OUTPUTS):
            for pair, pin in enumerate(COLUMNS):
                if pin == output:
                    continue  # Avoid a combinational self-feedback loop.
                for enable, phase in itertools.product((0, 1), repeat=2):
                    bits = [0] * 512
                    row(bits, 2 * mc)
                    row(bits, 2 * mc + 1)
                    row(bits, 2 * mc + (0 if enable else 1), 2 * pair + phase)
                    rows = [str(a) + ('ZL'[a ^ phase] if enable else 'HL'[a ^ phase]) for a in (0, 1, 0)]
                    simulate(bits, [pin, output], rows)
        # Pad feedback changes from driven output to externally driven
        # input when its enable term is false. It is not an internal sum.
        for source in range(1, 7):
            dest = (source + 1) % 8
            pair = COLUMNS.index(OUTPUTS[source])
            for phase in (0, 1):
                bits = [0] * 512
                row(bits, 2 * source, 4)
                row(bits, 2 * source + 1, 0)
                row(bits, 2 * dest)
                row(bits, 2 * dest + 1, 2 * pair + phase)
                rows = []
                for a, en, external in itertools.product((0, 1), repeat=3):
                    pad = 1 - a if en else external
                    rows.append(f'{a}{en}' + ('HL'[a] if en else str(external)) + 'HL'[pad ^ phase])
                simulate(bits, [2, 3, OUTPUTS[source], OUTPUTS[dest]], rows)
        for literals, value in [((), 1), ((0, 1), 0)]:
            bits = [0] * 512
            for mc in range(8):
                row(bits, 2 * mc)
                row(bits, 2 * mc + 1, *literals)
            simulate(bits, OUTPUTS, ['HL'[value] * 8])
        # Data polarity and enable changes have distinct observable
        # effects, including high impedance at a disabled output.
        left = [0] * 512
        row(left, 0)
        row(left, 1, 0)
        right = left.copy()
        row(right, 1, 1)
        (work / 'left.jed').write_text(jed(left))
        (work / 'right.jed').write_text(jed(right))
        run('jedcompare', ['left.jed', 'right.jed'], 1)
        right = left.copy()
        row(right, 0, 0)
        (work / 'right.jed').write_text(jed(right))
        assert 'Z' in run('jedcompare', ['left.jed', 'right.jed'], 1)
        # Add an always-false term to an unused cell: same observable map.
        right = left.copy()
        row(right, 3, 0, 1)
        (work / 'right.jed').write_text(jed(right))
        run('jedcompare', ['left.jed', 'right.jed'])
        (work / 'test.jed').write_text(jed(left, named=False))
        vectors(['P2', 'P19'], ['0H', '1L', '0H'])
        run('csim', ['-fl', 'test'], 1)
        (work / 'test.jed').write_text(jed(left, pins=21))
        assert 'QP21' in run('jedcompare', ['test.jed', 'test.jed'], 2)
        (work / 'test.jed').write_text(jed(left[:-1]))
        assert 'has 511 fuses' in run('csim', ['-fl', 'p16n8', 'test'], 1)
        # Both declaration polarities, every output, dynamic enables and
        # ABS/JEDEC paths must agree with the source-level logic.
        for output, low, phase in itertools.product(OUTPUTS, (0, 1), (0, 1)):
            (work / 'test.pld').write_text(f'Name test;Device p16n8;pin 2=a;pin 3=en;'
                f'pin {output}={"!" if low else ""}q;q={"!" if phase else ""}a;q.oe=en;')
            run('cupl', ['-jam0', '-u', library, 'test.pld'])
            rows = [f'{a}{en}' + ('LH'[a ^ phase] if en else 'Z')
                    for a, en in itertools.product((0, 1), repeat=2)]
            for flags in ('-l', '-fl'):
                vectors(['a', 'en', 'q'], rows, flags)
            designs += 1
        (work / 'test.pld').unlink()
        (work / 'test.abs').unlink()
    print(f'PASS: {maps} raw PAL16N8 maps, {designs} compiled designs, {checks} checks')


if __name__ == '__main__':
    main()
