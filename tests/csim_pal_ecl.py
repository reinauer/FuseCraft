#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent PAL10H20P8 arrays, exclusive steering and physical feedback."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC
from defects import fuses


# MMI/AMD PAL Device Data Book (1988), pages 5-386 and 5-388.
# Eight always-driven outputs share four eight-term arrays. A term may
# feed only one of its pair's outputs. A blown polarity fuse inverts.
COLUMNS = (2, 1, 3, 4, 9, 5, 10, 7, 11, 8, 13, 17, 14, 18, 15, 20, 16, 21, 22, 23)
OUTPUTS = (4, 5, 7, 8, 17, 18, 20, 21)


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal-ecl-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for package in ('', 'lcc'):
            name = 'p1020p8' + package
            pins = 28 if package else 24
            columns = [DIP24_TO_LCC[p] if package else p for p in COLUMNS]
            outputs = [DIP24_TO_LCC[p] if package else p for p in OUTPUTS]
            work = root / name
            work.mkdir()

            def blank(polarities=None):
                bits = [0]*1280 + (list(polarities) if polarities is not None else [0]*8) + [1]*64
                return bits

            def row(bits, term, *literals):
                bits[40*term:40*(term+1)] = [1]*40
                for literal in literals:
                    bits[40*term+literal] = 0

            def route(bits, mc, term, *literals):
                assert term//8 == mc//2
                row(bits, term, *literals)
                bits[1288+2*term:1290+2*term] = [1, 1]
                bits[1288+2*term+mc%2] = 0

            def write(bits, filename='test.jed', heading=True, qp=None):
                title = 'Device ' + name if heading else 'raw'
                (work / filename).write_text(f'\x02{title}\n*QF{len(bits)}*QP{pins if qp is None else qp}*L0 ' +
                                             ''.join(map(str, bits)) + '*\x030000\n')

            def simulate(order, vectors, flags='-fl', explicit=True):
                header = 'ORDER:' + ','.join(order) + ';\nVECTORS:\n'
                si = work / 'test.si'
                si.write_text(header + '\n'.join(vectors) + '\n')
                args = [flags, '-u', library, *([name] if explicit else []), 'test']
                text = run('csim', args, work)
                assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
                wrong = vectors.copy()
                wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
                si.write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', args, work, 1)

            # Every dedicated input literal at every physical row and
            # either steering destination, with alternating polarities.
            for term, column, side, inverse in itertools.product(range(32), range(20), (0, 1), (0, 1)):
                if columns[column] in outputs:
                    continue
                mc = term//8*2 + side
                polarities = [(i+term)%2 for i in range(8)]
                bits = blank(polarities)
                route(bits, mc, term, 2*column+inverse)
                write(bits)
                simulate([f'P{columns[column]}', *(f'P{p}' for p in outputs)],
                         [str(a)+''.join('LH'[(a^inverse if i == mc else 0)^polarities[i]]
                                          for i in range(8)) for a in (0, 1, 0)])

            # All polarity combinations must drive even completely
            # disconnected sums; these cells have no output enable.
            for polarity in itertools.product((0, 1), repeat=8):
                bits = blank(polarity)
                write(bits)
                simulate([f'P{p}' for p in outputs], [''.join('LH'[v] for v in polarity)])

            # Every physical feedback pin, both literal and output
            # polarities, in all other sums. Feedback reads the pad.
            for source, dest, inverse, polarity in itertools.product(range(8), range(8), (0, 1), (0, 1)):
                if source == dest:
                    continue
                bits = blank()
                bits[1280+source] = polarity
                route(bits, source, source//2*8, 0)
                route(bits, dest, dest//2*8+1, 2*columns.index(outputs[source])+inverse)
                write(bits)
                simulate([f'P{columns[0]}', f'P{outputs[source]}', f'P{outputs[dest]}'],
                         [str(a)+'LH'[a^polarity]+'LH'[a^polarity^inverse] for a in (0, 1, 0)])

            # Every steering pair is exclusive for a live term. False
            # terms may keep both links intact. Disconnected live terms
            # contribute nothing, including to the proof input set.
            for term in range(32):
                bits = blank()
                row(bits, term, 0)
                bits[1288+2*term:1290+2*term] = [0, 0]
                write(bits)
                assert 'steered to both outputs' in run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
                run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            bits = [0]*1352
            write(bits, 'empty.jed')
            bits = blank()
            for term in range(32):
                row(bits, term, 0)
            write(bits, 'disconnected.jed')
            assert 'Equivalent:' in run('jedcompare', ['empty.jed', 'disconnected.jed'], work)

            for literals, expected in (((), 1), ((0, 1), 0)):
                bits = blank()
                for mc in range(8):
                    route(bits, mc, mc//2*8+mc%2, *literals)
                write(bits)
                simulate([f'P{p}' for p in outputs], ['LH'[expected]*8])

            # Row permutation preserves behavior; changing polarity or
            # a steering destination gives a physical-pin counterexample.
            left, right, changed = blank(), blank(), blank()
            for mc in range(8):
                route(left, mc, mc//2*8+mc%2, 0)
                route(right, mc, mc//2*8+6+mc%2, 0)
                route(changed, mc, mc//2*8+mc%2, 0)
            changed[1280] = 1
            for filename, bits in (('left.jed', left), ('right.jed', right), ('changed.jed', changed)):
                write(bits, filename)
            assert 'Equivalent:' in run('jedcompare', ['left.jed', 'right.jed'], work)
            assert 'Not equivalent:' in run('jedcompare', ['left.jed', 'changed.jed'], work, 1)
            right = left.copy()
            right[1288:1292] = [1, 1, 0, 1]
            write(right, 'right.jed')
            assert 'Not equivalent:' in run('jedcompare', ['left.jed', 'right.jed'], work, 1)

            # Direct and two-stage physical-feedback paths agree after
            # combinational settling, through the sequential proof path.
            direct, feedback = blank(), blank()
            for mc in (0, 1):
                route(direct, mc, mc, 0)
            route(feedback, 0, 0, 0)
            route(feedback, 1, 1, 2*columns.index(outputs[0]))
            write(direct, 'direct.jed')
            write(feedback, 'feedback.jed')
            assert 'Equivalent:' in run('jedcompare', ['--sequential', 'direct.jed', 'feedback.jed'], work)
            feedback[1281] = 1
            write(feedback, 'feedback.jed')
            assert 'Not equivalent:' in run('jedcompare', ['--sequential', 'direct.jed', 'feedback.jed'], work, 1)

            write(left, heading=False)
            run('csim', ['-fl', '-u', library, 'test'], work, 1)
            simulate([f'P{columns[0]}', *(f'P{p}' for p in outputs)],
                     [str(a)+'LH'[a]*8 for a in (0, 1)])
            write(left, qp=24 if package else 28)
            run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
            for malformed in (left[:-1], left+[1]):
                write(malformed)
                run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
                run('jedcompare', ['test.jed', 'test.jed'], work, 2)

            # Compiler outputs must agree with raw-map polarity and both
            # simulation paths, for every dedicated input and output.
            for pin, inverse in itertools.product(columns, (0, 1)):
                if pin in outputs:
                    continue
                source = f'Name test; Device {name}; pin {pin}=a;'
                for mc, output in enumerate(outputs):
                    source += f'pin {output}={"!" if mc%2 else ""}q{mc};q{mc}={"!" if inverse else ""}a;'
                (work / 'test.pld').write_text(source)
                run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                bits = fuses(work / 'test.jed')
                assert len(bits) == 1352
                assert bits[1280:1288] == [mc%2 for mc in range(8)]
                for flags in ('-l', '-fl'):
                    simulate(['a', *(f'q{mc}' for mc in range(8))],
                             [str(a)+'LH'[a^inverse]*8 for a in (0, 1, 0)], flags, explicit=False)
                (work / 'test.pld').unlink()
    print(f'PASS: {checks} PAL10H20P8 checks')


if __name__ == '__main__':
    main()
