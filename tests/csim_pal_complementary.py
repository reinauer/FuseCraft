#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent shared-sum PAL maps with both physical output polarities."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC, DIP24_TO_MLCC

# AMD PAL Device Data Book (1988), pp. 5-65 and 5-157: one 16-term
# sum feeds two opposite-polarity pads. Number only populated rows.
PARTS = {
    'p16c1': ([2, 1, 3, 19, 4, 18, 5, 17, 6, 14, 7, 13, 8, 12, 9, 11], 16, 15),
    'p20c1': ([2, 1, 3, 23, 4, 22, 5, 21, 6, 20, 7, 17, 8, 16, 9, 15, 10, 14, 11, 13], 19, 18),
}
NAMES = {'p16c1', 'p20c1', 'p20c1lcc', 'p20c1mlcc'}


def geometry(name):
    base = 'p16c1' if name == 'p16c1' else 'p20c1'
    columns, positive, negative = PARTS[base]
    mapping = DIP24_TO_MLCC if name.endswith('mlcc') else DIP24_TO_LCC if name.endswith('lcc') else tuple(range(25))
    return ([mapping[p] for p in columns], mapping[positive], mapping[negative],
            28 if name.endswith('lcc') else 20 if base == 'p16c1' else 24)


def row(bits, width, index, *literals):
    first = index * width
    bits[first:first + width] = [1] * width
    for literal in literals:
        bits[first + literal] = 0


def jed(bits, name, pins):
    heading = f'Device {name}\n' if name else 'raw\n'
    return f'\x02{heading}*QF{len(bits)}*QP{pins}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = raw_maps = 0
    with tempfile.TemporaryDirectory(prefix='pal-complementary-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name in sorted(NAMES):
            columns, positive, negative, pins = geometry(name)
            width, qf = 2 * len(columns), 32 * len(columns)
            work = root / name
            work.mkdir()

            def simulate(bits, pin, phase, heading=True):
                nonlocal raw_maps
                (work / 'test.jed').write_text(jed(bits, name if heading else '', pins))
                rows = [str(a) + 'LH'[a ^ phase] + 'HL'[a ^ phase] for a in (0, 1, 0)]
                header = f'ORDER:P{pin},P{positive},P{negative};\nVECTORS:\n'
                (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
                text = run('csim', ['-fl', '-u', library, name, 'test'], work)
                assert len(re.findall(r'^\d{4}:', text, re.M)) == 3
                for output in (1, 2):
                    wrong = rows.copy()
                    wrong[-1] = wrong[-1][:output] + ('H' if wrong[-1][output] == 'L' else 'L') + wrong[-1][output + 1:]
                    (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
                    assert 'user expected' in run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
                (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
                raw_maps += 1

            # Every row drives both pads, including rows on each side of
            # the physical OR gate; every column pair has both polarities.
            for index, phase in itertools.product(range(16), (0, 1)):
                bits = [0] * qf
                row(bits, width, index, phase)
                simulate(bits, columns[0], phase)
            for pair, pin in enumerate(columns):
                for phase in (0, 1):
                    bits = [0] * qf
                    row(bits, width, 15, 2 * pair + phase)
                    simulate(bits, pin, phase)
            for literals, value in [((), 1), ((0, 1), 0)]:
                bits = [0] * qf
                row(bits, width, 7, *literals)
                (work / 'test.jed').write_text(jed(bits, name, pins))
                (work / 'test.si').write_text(f'ORDER:P{positive},P{negative};\nVECTORS:\n' +
                                              'LH'[value] + 'HL'[value] + '\n')
                run('csim', ['-fl', 'test'], work)
                raw_maps += 1
            # Relocated sums must be equivalent on both physical outputs.
            left, right = [0] * qf, [0] * qf
            row(left, width, 0, 0)
            row(right, width, 15, 0)
            (work / 'left.jed').write_text(jed(left, name, pins))
            (work / 'right.jed').write_text(jed(right, name, pins))
            run('jedcompare', ['left.jed', 'right.jed'], work)
            row(right, width, 15, 1)
            (work / 'right.jed').write_text(jed(right, name, pins))
            run('jedcompare', ['left.jed', 'right.jed'], work, 1)
            simulate(left, columns[0], 0, heading=False)
            run('csim', ['-fl', 'test'], work, 1)
            (work / 'test.jed').write_text(jed(left, name, pins + 1))
            assert f'QP{pins + 1}' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            (work / 'test.jed').write_text(jed(left[:-1], name, pins))
            assert f'has {qf - 1} fuses' in run('csim', ['-fl', name, 'test'], work, 1)
    print(f'PASS: {raw_maps} raw complementary PAL maps, {checks} simulation/equivalence checks')


if __name__ == '__main__':
    main()
