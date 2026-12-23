#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent numbered ECL PAL1016P4/P8 rows, selectors and feedback."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

# National 1990 Programmable Logic Databook, pp. 2-230 and 2-250.
NAMES = {'p1016p4': 4, 'p16p4c': 4, 'p1016p8': 8, 'p16p8c': 8, 'p16p4clcc': 4, 'p16p8clcc': 8}
# The LCC28 views place the DIP24 pins around four unconnected pads.
LCC = [0, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
       16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
COLUMNS = {pin: 2 * i for i, pin in enumerate(
    [1, 23, 2, 22, 3, 21, 4, 17, 8, 16, 9, 15, 10, 14, 11, 13])}
OUTPUTS = {4: [20, 5, 18, 7], 8: [21, 4, 20, 5, 18, 7, 17, 8]}


def physical(name, pin):
    return LCC[pin] if name.endswith('lcc') else pin


def row(bits, index, *literals):
    first = 32 * index
    bits[first:first + 32] = [1] * 32
    for column in literals:
        bits[first + column] = 0


def jed(bits, name=None, pins=24):
    return ('\x02' + (f'Device {name}\n' if name else 'raw\n') +
            f'*QF{len(bits)}*QP{pins}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='ecl16p-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, count in NAMES.items():
            work = root / name
            work.mkdir()
            pins = 28 if name.endswith('lcc') else 24
            outputs = OUTPUTS[count]
            first_row = 16 if count == 4 else 0
            first_selector = 2050 if count == 4 else 2048
            inputs = sorted(set(COLUMNS) - set(outputs))

            def simulate(bits, source, output, vectors):
                nonlocal maps
                (work / 'test.jed').write_text(jed(bits, name, pins))
                header = f'ORDER:P{physical(name, source)},P{physical(name, output)};\nVECTORS:\n'
                (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                run('csim', ['-fl', '-u', library, name, 'test'], work)
                wrong = vectors.copy()
                wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
                (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
                maps += 1

            cases = [(mc, term, inputs[(8 * mc + term) % len(inputs)])
                     for mc in range(count) for term in range(8)]
            cases += [(mc, 0, pin) for mc in range(count) for pin in inputs]
            for (mc, term, source), phase, polarity in itertools.product(cases, (0, 1), (0, 1)):
                bits = [0] * 2056
                bits[first_selector + mc] = polarity
                row(bits, first_row + 8 * mc + term, COLUMNS[source] + phase)
                simulate(bits, source, outputs[mc],
                         [str(a) + 'LH'[a ^ phase ^ polarity] for a in (0, 1, 0)])
            if count == 8:
                # Four always-driven output pads feed back after polarity.
                for source, phase, source_polarity, polarity in itertools.product(
                        (0, 1, 6, 7), (0, 1), (0, 1), (0, 1)):
                    dest = 2 + source % 4
                    bits = [0] * 2056
                    bits[2048 + source], bits[2048 + dest] = source_polarity, polarity
                    row(bits, 8 * source, COLUMNS[1])
                    row(bits, 8 * dest, COLUMNS[outputs[source]] + phase)
                    simulate(bits, 1, outputs[dest],
                             [str(a) + 'LH'[a ^ source_polarity ^ phase ^ polarity] for a in (0, 1, 0)])
            left = [0] * 2056
            row(left, first_row, 0)
            right = left.copy()
            right[(first_row + 1) * 32] = 1
            (work / 'left.jed').write_text(jed(left, name, pins))
            (work / 'right.jed').write_text(jed(right, name, pins))
            run('jedcompare', ['left.jed', 'right.jed'], work)
            right[first_selector] ^= 1
            (work / 'right.jed').write_text(jed(right, name, pins))
            run('jedcompare', ['left.jed', 'right.jed'], work, 1)
            wrong = 52 - pins
            (work / 'test.jed').write_text(jed(left, name, pins=wrong))
            assert f'QP{wrong}' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            (work / 'test.jed').write_text(jed(left[:-1], name, pins))
            run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
            (work / 'test.jed').write_text(jed(left))
            run('csim', ['-fl', 'test'], work, 1)
    print(f'PASS: {maps} raw ECL16P maps and {checks} checks')


if __name__ == '__main__':
    main()
