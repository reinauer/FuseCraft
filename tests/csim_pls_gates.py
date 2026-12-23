#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent single-product gate maps from the manufacturer diagrams."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

# Package, input-column order, output-row order, enable, stride, selectors.
GEOMETRY = {
    'f103': (28, list(range(8, 0, -1)) + list(range(27, 19, -1)),
             [18, 17, 16, 15, 13, 12, 11, 10, 9], 19, 33, list(range(32, 297, 33))),
    'f162': (24, list(range(8, 0, -1)) + list(range(23, 15, -1)),
             [14, 13, 11, 10, 9], 15, 32, list(range(160, 165))),
    'f163': (24, list(range(6, 0, -1)) + list(range(23, 17, -1)),
             [16, 15, 14, 13, 11, 10, 9, 8, 7], 17, 24, list(range(216, 225))),
}


def jed(bits, name, pins):
    return f'\x02Device {name}\n*QF{len(bits)}*QP{pins}*F0*L0 ' + ''.join(map(str, bits)) + '*\x03'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks, maps = 0, 0
    with tempfile.TemporaryDirectory(prefix='csim-pls-gates-') as tmp:
        root = Path(tmp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, (pins, inputs, outputs, ce, stride, selectors) in GEOMETRY.items():
            work = root / name
            work.mkdir()
            width, count = len(inputs)*2, len(outputs)
            size = count*(width+1)

            def blank():
                bits = [0]*size
                for p in selectors:
                    bits[p] = 1  # positive output; the unprogrammed product is false
                return bits

            def row(bits, dest, *literals):
                start = dest*stride
                bits[start:start+width] = [1]*width
                for literal in literals:
                    bits[start+literal] = 0

            def write(bits, filename='test.jed', device=None, qp=None):
                nonlocal maps
                maps += 1
                (work/filename).write_text(jed(bits, name if device is None else device,
                                               pins if qp is None else qp))

            def simulate(order, vectors, directives='', explicit=False):
                header = directives+'ORDER:'+','.join(order)+';\nVECTORS:\n'
                si = work/'test.si'
                si.write_text(header+'\n'.join(vectors)+'\n')
                args = ['-fl', '-u', library, *([name] if explicit else []), 'test']
                text = run('csim', args, work)
                assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
                wrong = vectors.copy()
                wrong[-1] = wrong[-1][:-1]+('H' if wrong[-1][-1] == 'L' else 'L')
                si.write_text(header+'\n'.join(wrong)+'\n')
                assert 'user expected' in run('csim', args, work, 1)

            def observe(pin, values, levels, directives=''):
                simulate([f'P{ce}', f'P{pin}']+[f'P{p}' for p in outputs],
                         ['0'+str(a)+v for a, v in zip(values, levels)], directives)

            # Every input literal in every gate, both output polarities.
            for dest, pin, inverse, positive in itertools.product(range(count), inputs, (0, 1), (0, 1)):
                bits = blank()
                row(bits, dest, 2*inputs.index(pin)+inverse)
                bits[selectors[dest]] = positive
                write(bits)
                observe(pin, (0, 1, 0), [''.join('LH'[(a ^ inverse ^ (1-positive)) if i == dest else 0]
                                               for i in range(count)) for a in (0, 1, 0)])
            # True and contradictory products, with and without inversion.
            for dest, positive, truth in itertools.product(range(count), (0, 1), (0, 1)):
                bits = blank()
                row(bits, dest, *((0, 1) if not truth else ()))
                bits[selectors[dest]] = positive
                write(bits)
                levels = ''.join('LH'[(truth ^ (1-positive)) if i == dest else 0] for i in range(count))
                observe(inputs[0], (0, 1), [levels]*2)
            # Multi-literal products and the shared physical enable.
            bits = blank()
            for dest in range(count):
                row(bits, dest, 0, 3)
                bits[selectors[dest]] = dest % 2
            write(bits)
            order = [f'P{ce}', f'P{inputs[0]}', f'P{inputs[1]}']+[f'P{p}' for p in outputs]
            simulate(order, [f'{e}{a}{b}'+''.join('Z' if e else 'LH'[(a & (1-b)) ^ (1-i%2)]
                                                   for i in range(count))
                             for e, a, b in itertools.product((0, 1), repeat=3)])
            simulate(order[1:], [f'{a}{b}'+''.join('LH'[(a & (1-b)) ^ (1-i%2)] for i in range(count))
                                 for a, b in itertools.product((0, 1), repeat=2)])
            for bit in (0, 1):
                write([bit]*size)
                # All-zero gives false NANDs; all-one gives true ANDs.
                observe(inputs[0], (0, 1), ['H'*count]*2)
            # Fault IDs are physical product starts; polarity fuses and
            # interior literals must never be treated as product addresses.
            for dest in range(count):
                bits = blank()
                write(bits)
                levels = ''.join('H' if i == dest else 'L' for i in range(count))
                observe(inputs[0], (0, 1), [levels]*2, f'STUCKH {dest*stride};\n')
                row(bits, dest)
                write(bits)
                observe(inputs[0], (0, 1), ['L'*count]*2, f'STUCKL {dest*stride};\n')
            left = blank()
            for dest in range(count):
                row(left, dest, 0)
            write(left, 'left.jed')
            write(left, 'right.jed')
            assert 'Equivalent:' in run('jedcompare', ['left.jed', 'right.jed'], work)
            for address in (0, selectors[0]):
                right = left.copy()
                right[address] ^= 1
                write(right, 'right.jed')
                assert 'Not equivalent:' in run('jedcompare', ['left.jed', 'right.jed'], work, 1)
            write(left)
            for address in (1, selectors[0]):
                (work/'test.si').write_text(f'STUCKH {address};\nORDER:P{outputs[0]};\nVECTORS:L\n')
                assert 'bad fault id' in run('csim', ['-f', '-u', library, 'test'], work, 1)
            # Use a valid vector for admission failures, so an unrelated
            # bad fault ID cannot make a malformed map appear rejected.
            (work/'test.si').write_text(f'ORDER:P{inputs[0]},P{outputs[0]};\nVECTORS:0L\n')
            for bits in (left[:-1], left+[0]):
                write(bits)
                run('csim', ['-f', '-u', library, name, 'test'], work, 1)
                run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            write(left, qp=20)
            # Interactive csim permits an explicit catalog selection to
            # override QP; strict comparison requires a matching package.
            run('csim', ['-f', '-u', library, name, 'test'], work)
            assert 'has QP20' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            for device in ('unknown', ''):
                write(left, device=device)
                run('csim', ['-f', '-u', library, 'test'], work, 1)
            simulate([f'P{inputs[0]}']+[f'P{p}' for p in outputs],
                     [str(a)+'LH'[a]*count for a in (0, 1)], explicit=True)
            # An adjacent source file may name an incompatible gate array.
            # Reject that candidate and retain the actual map's pin roles.
            (work/'test.pld').write_text(f'Name test; Device {name};')
            (work/'test.jed').write_text(jed([1]*320, 'p10h8', 20))
            (work/'test.si').write_text('ORDER:'+','.join(f'P{p}' for p in range(12,20))+
                                        ';\nVECTORS:HHHHHHHH\n')
            for selected in ([], ['p10h8']):
                assert 'simulated as device p10h8' in run('csim', ['-fl', '-u', library, *selected, 'test'], work)
    print(f'PASS: {maps} independent gate maps, {checks} checks')


if __name__ == '__main__':
    main()
