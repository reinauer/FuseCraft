#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL18N8 raw products, output buffers and independent feedback paths."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

# TI D3086, revised August 1988, in the 1990 Programmable Logic Data
# Book pp. 2-108/109. These coordinates are independent of DL records.
COLUMNS = [2, 1, 3, 19, 4, 18, 5, 17, 6, 16, 7, 15, 8, 14, 9, 13, 11, 12]
OUTPUTS = list(range(19, 11, -1))


def row(bits, index, *literals):
    first = 36 * index
    bits[first:first + 36] = [1] * 36
    for column in literals:
        bits[first + column] = 0


def jed(bits, named=True, pins=20):
    title = 'Device p18n8\n' if named else 'raw\n'
    return f'\x02{title}*QF{len(bits)}*QP{pins}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = designs = 0
    with tempfile.TemporaryDirectory(prefix='pal18n8-') as temp:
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
            run('csim', [flags, '-u', library, 'p18n8', 'test'])
            columns = [i for i, value in enumerate(rows[-1]) if value in 'HL']
            if not columns:
                return
            wrong = rows.copy()
            column = columns[-1]
            wrong[-1] = (wrong[-1][:column] + ('H' if wrong[-1][column] == 'L' else 'L')
                         + wrong[-1][column + 1:])
            (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', [flags, '-u', library, 'p18n8', 'test'], 1)
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')

        def simulate(bits, pins, rows):
            nonlocal maps
            (work / 'test.jed').write_text(jed(bits))
            vectors([f'P{p}' for p in pins], rows)
            maps += 1

        for mc, output in enumerate(OUTPUTS):
            for pair, pin in enumerate(COLUMNS):
                if pin == output:
                    continue
                for phase in (0, 1):
                    bits = [0] * 304
                    bits[296 + mc] = 1
                    row(bits, mc, 2 * pair + phase)
                    simulate(bits, [pin, output], [str(a) + 'HL'[a ^ phase] for a in (0, 1, 0)])
            for drive, phase in itertools.product((0, 1), repeat=2):
                bits = [0] * 304
                bits[296 + mc] = drive
                row(bits, mc, phase)
                simulate(bits, [2, output], [str(a) + ('HL'[a ^ phase] if drive else 'Z') for a in (0, 1, 0)])
        # All four feedback/buffer choices for every cell. High-speed
        # feedback is the raw AND product, even with the pad disabled and
        # externally driven opposite to the product's value.
        for source in range(8):
            dest = (source + 1) % 8
            pair = COLUMNS.index(OUTPUTS[source])
            for feedback, drive, phase in itertools.product((0, 1), repeat=3):
                bits = [0] * 304
                bits[288 + source] = feedback
                bits[296 + source] = drive
                bits[296 + dest] = 1
                row(bits, source, 0)
                row(bits, dest, 2 * pair + phase)
                rows = []
                for a, external in itertools.product((0, 1), repeat=2):
                    pad = 1 - a if drive else external
                    value = a if feedback else pad
                    rows.append(str(a) + ('HL'[a] if drive else str(external)) + 'HL'[value ^ phase])
                simulate(bits, [2, OUTPUTS[source], OUTPUTS[dest]], rows)
            for value, drive in itertools.product((0, 1), repeat=2):
                bits = [0] * 304
                bits[288 + source] = 1
                bits[296 + source] = drive
                bits[296 + dest] = 1
                row(bits, source, *((0, 1) if not value else ()))
                row(bits, dest, 2 * pair)
                rows = [('HL'[value] if drive else str(external)) + 'HL'[value] for external in (0, 1)]
                simulate(bits, [OUTPUTS[source], OUTPUTS[dest]], rows)
        # All eight products form a chain. Internal feedback bypasses
        # every output inverter and buffer; pad feedback retains inversion.
        for feedback, mixed in itertools.product((0, 1), repeat=2):
            if not feedback and mixed:
                continue
            bits = [0] * 304
            for mc in range(8):
                bits[288 + mc] = feedback
                bits[296 + mc] = int(not mixed or mc % 2 == 0)
                row(bits, mc, 0 if mc == 0 else 2 * COLUMNS.index(OUTPUTS[mc - 1]))
            rows = []
            for a in (0, 1, 0):
                values = []
                value = a
                for mc in range(8):
                    values.append('HL'[value] if bits[296 + mc] else 'Z')
                    if not feedback:
                        value = 1 - value
                rows.append(str(a) + ''.join(values))
            simulate(bits, [2, *OUTPUTS], rows)
        # Pad inversion can be compensated by the opposite column. The
        # resulting maps are nonidentical but equivalent on both outputs.
        left = [0] * 304
        left[288] = left[296] = left[297] = 1
        row(left, 0, 0)
        row(left, 1, 6)
        right = left.copy()
        right[288] = 0
        row(right, 1, 7)
        (work / 'left.jed').write_text(jed(left))
        (work / 'right.jed').write_text(jed(right))
        run('jedcompare', ['--sequential', 'left.jed', 'right.jed'])
        row(right, 1, 6)
        (work / 'right.jed').write_text(jed(right))
        run('jedcompare', ['--sequential', 'left.jed', 'right.jed'], 1)
        right = left.copy()
        right[296] = 0
        (work / 'right.jed').write_text(jed(right))
        run('jedcompare', ['--sequential', 'left.jed', 'right.jed'], 1)
        (work / 'test.jed').write_text(jed(left, named=False))
        vectors(['P2', 'P19', 'P18'], ['0HH', '1LL', '0HH'])
        run('csim', ['-fl', 'test'], 1)
        (work / 'test.jed').write_text(jed(left, pins=21))
        assert 'QP21' in run('jedcompare', ['test.jed', 'test.jed'], 2)
        (work / 'test.jed').write_text(jed(left[:-1]))
        assert 'has 303 fuses' in run('csim', ['-fl', 'p18n8', 'test'], 1)
        for output, low, phase in itertools.product(OUTPUTS, (0, 1), (0, 1)):
            (work / 'test.pld').write_text(f'Name test;Device p18n8;pin 2=a;'
                f'pin {output}={"!" if low else ""}q;q={"!" if phase else ""}a;')
            run('cupl', ['-jam0', '-u', library, 'test.pld'])
            rows = [str(a) + 'LH'[a ^ phase] for a in (0, 1, 0)]
            for flags in ('-l', '-fl'):
                vectors(['a', 'q'], rows, flags)
            designs += 1
    print(f'PASS: {maps} raw PAL18N8 maps, {designs} compiled designs, {checks} checks')


if __name__ == '__main__':
    main()
