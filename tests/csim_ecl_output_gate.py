#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL1016RD8 output masking is a physical AND gate, with Q feedback."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from defects import fuses

# National 1990 Programmable Logic Databook, numbered diagram p. 2-266.
OUTPUTS = [21, 4, 20, 5, 18, 7, 17, 8]
COLUMNS = {5: 0, 23: 2, 2: 4, 22: 6, 3: 8, 21: 10, 4: 12, 17: 14,
           8: 16, 20: 18, 7: 20, 15: 22, 10: 24, 14: 26, 11: 28, 18: 30}


def row(bits, index, literal):
    bits[32 * index:32 * index + 32] = [1] * 32
    bits[32 * index + literal] = 0


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='ecl-output-gate-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        base = ('Name test;Device p1016rd8;pin 1=reset;pin 9=leftclock;'
                'pin 16=rightclock;pin 13=disable;pin 2=a;')
        order = 'ORDER:reset,leftclock,rightclock,disable,a,q;\nVECTORS:\n'
        for mc, low, inverse in itertools.product(range(8), (0, 1), (0, 1)):
            body = base + f'pin {OUTPUTS[mc]}={"!" if low else ""}q;q.d={"!" if inverse else ""}a;'
            (work / 'test.pld').write_text(body.replace(';', ';\n'))
            run('cupl', ['-jam0', '-u', library, 'test.pld'])
            bits = [0] * 2056
            bits[2048 + mc] = low
            row(bits, 8 * mc, COLUMNS[2] + inverse)
            assert fuses(work / 'test.jed') == bits, (mc, low, inverse)
            clocks = '0C' if mc % 2 == 0 else 'C0'
            set_one, set_zero = str(1 ^ low ^ inverse), str(low ^ inverse)
            logical_low, logical_high = 'LH'[low], 'LH'[1 ^ low]
            vectors = ['10000' + logical_low,
                       '0' + clocks + '0' + set_one + logical_high,
                       '0001' + set_one + logical_low,
                       '000X' + set_one + 'X',
                       '0000' + set_one + logical_high,
                       '0' + clocks + '1' + set_zero + logical_low,
                       '000X' + set_zero + logical_low,
                       '10000' + logical_low]
            (work / 'test.si').write_text(order + '\n'.join(vectors) + '\n')
            run('csim', ['-l', '-u', library, 'test'])
            # Neither definite output matches an unknown enable with Q high.
            for wrong in ('L', 'H'):
                bad = vectors.copy()
                bad[3] = bad[3][:-1] + wrong
                (work / 'test.si').write_text(order + '\n'.join(bad) + '\n')
                assert 'user expected' in run('csim', ['-l', '-u', library, 'test'], 1)
            bad = vectors.copy()
            bad[2] = bad[2][:-1] + 'Z'
            (work / 'test.si').write_text(order + '\n'.join(bad) + '\n')
            assert 'user expected' in run('csim', ['-l', '-u', library, 'test'], 1)
            designs += 1
        for src, src_low, dest_low in itertools.product(range(8), (0, 1), (0, 1)):
            dest = src ^ 1
            body = (base + f'pin {OUTPUTS[src]}={"!" if src_low else ""}q;'
                    f'pin {OUTPUTS[dest]}={"!" if dest_low else ""}r;q.d=a;r.d=q;')
            (work / 'test.pld').write_text(body.replace(';', ';\n'))
            run('cupl', ['-jam0', '-u', library, 'test.pld'])
            bits = [0] * 2056
            bits[2048 + src], bits[2048 + dest] = src_low, dest_low
            row(bits, 8 * src, COLUMNS[2])
            row(bits, 8 * dest, COLUMNS[OUTPUTS[src]] + src_low)
            assert fuses(work / 'test.jed') == bits, (src, src_low, dest_low)
            src_clock = '0C' if src % 2 == 0 else 'C0'
            dest_clock = 'C0' if src % 2 == 0 else '0C'
            masked = 'LH'[src_low] + 'LH'[dest_low]
            vectors = ['10000' + masked,
                       '0' + src_clock + '01H' + 'LH'[dest_low],
                       '00011' + masked,
                       '0' + dest_clock + '11' + masked,
                       '00001HH', '10000' + masked]
            header = order.replace(',q;', ',q,r;')
            (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
            run('csim', ['-l', '-u', library, 'test'])
            bad = vectors.copy()
            bad[4] = '00001HL'
            (work / 'test.si').write_text(header + '\n'.join(bad) + '\n')
            assert 'user expected' in run('csim', ['-l', '-u', library, 'test'], 1)
            designs += 1
    print(f'PASS: {designs} PAL1016RD8 maps and {checks} output-gate checks')


if __name__ == '__main__':
    main()
