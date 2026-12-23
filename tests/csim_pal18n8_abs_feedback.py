#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL18N8 ABS internal aliases agree with physical NAND fuse equations."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from defects import fuses

# TI D3086 numbered map, 1990 Programmable Logic Data Book pp.2-108/109.
COLUMNS = [2, 1, 3, 19, 4, 18, 5, 17, 6, 16, 7, 15, 8, 14, 9, 13, 11, 12]
OUTPUTS = list(range(19, 11, -1))


def product(bits, index, literal):
    first = 36 * index
    if literal is False:
        return
    bits[first:first + 36] = [1] * 36
    if literal is not True:
        bits[first + literal] = 0


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='pal18n8-abs-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for mc, low, qlow, phase, inverse in itertools.product(range(8), (0, 1), (0, 1), (0, 1), (0, 1)):
            dest = (mc + 1) % 8
            text = (f'Name test;Device p18n8;pin 2=a;pin {OUTPUTS[mc]}={"!" if low else ""}s;'
                    f'pin {OUTPUTS[dest]}={"!" if qlow else ""}q;'
                    f's={"!" if phase else ""}a;q={"!" if inverse else ""}s.int;')
            if (mc, low, qlow, phase, inverse) == (0, 0, 0, 0, 0):
                text = text.replace('Device p18n8', 'Device P18N8')
            (work / 'test.pld').write_text(text.replace(';', ';\n'))
            run('cupl', ['-jam0', '-u', library, 'test.pld'])
            # The source AND product is the inverse of its physical pad.
            # Internal feedback selects that product before the inverter;
            # the destination's NAND inverter restores the logical alias.
            expected = [0] * 304
            product(expected, mc, 1 ^ low ^ phase)
            product(expected, dest, 2 * COLUMNS.index(OUTPUTS[mc]) + (low ^ inverse ^ qlow))
            expected[288 + mc] = expected[296 + mc] = expected[296 + dest] = 1
            assert fuses(work / 'test.jed') == expected, (mc, low, qlow, phase, inverse)
            rows = [str(a) + 'LH'[a ^ phase] + 'LH'[a ^ phase ^ inverse] for a in (0, 1, 0)]
            rows.insert(2, 'XXX')
            header = 'ORDER:a,s,q;\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            run('csim', ['-l', '-u', library, 'test'])
            rows[-1] = rows[-1][:-1] + ('H' if rows[-1][-1] == 'L' else 'L')
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            assert 'user expected' in run('csim', ['-l', '-u', library, 'test'], 1)
            designs += 1
        for mc, value, low in itertools.product(range(8), (0, 1), (0, 1)):
            dest = (mc + 1) % 8
            text = (f'Name test;Device p18n8;pin {OUTPUTS[mc]}={"!" if low else ""}s;'
                    f"pin {OUTPUTS[dest]}=q;s='b'{value};q=s.int;")
            (work / 'test.pld').write_text(text.replace(';', ';\n'))
            run('cupl', ['-jam0', '-u', library, 'test.pld'])
            expected = [0] * 304
            product(expected, mc, bool(1 ^ value ^ low))
            product(expected, dest, 2 * COLUMNS.index(OUTPUTS[mc]) + low)
            expected[288 + mc] = expected[296 + mc] = expected[296 + dest] = 1
            assert fuses(work / 'test.jed') == expected, (mc, value, low)
            (work / 'test.si').write_text('ORDER:s,q;\nVECTORS:\n' + 'LH'[value] * 2 + '\n')
            run('csim', ['-l', '-u', library, 'test'])
            designs += 1
    print(f'PASS: {designs} PAL18N8 internal-feedback designs, {checks} checks')


if __name__ == '__main__':
    main()
