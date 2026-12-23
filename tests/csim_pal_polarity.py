#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent arrays and polarity selectors for the small P-series PALs."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from devpal_simple import GEOMETRY, jed
from defects import fuses


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal-polarity-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(work, order, vectors, flags='-fl', device=None):
            si = work / 'test.si'
            header = 'ORDER:' + ','.join(order) + ';\nVECTORS:\n'
            si.write_text(header + '\n'.join(vectors) + '\n')
            args = [flags, '-u', library, *([device] if device else []), 'test']
            text = run('csim', args, work)
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
            wrong = vectors.copy()
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
            si.write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', args, work, 1)

        for size, extended in itertools.product((10, 12, 14, 16), (False, True)):
            inputs, standard = GEOMETRY[size]
            name = f'p{size}p{len(standard)}' + ('v' if extended else '')
            work = root / name
            work.mkdir()
            scale = 2 if extended else 1
            cells = [(pin, row*scale, count*scale) for pin, row, count in standard]
            width, nrows = size*2, 16*scale
            first_mode = nrows*width
            selectors = [first_mode + (3*mc+2 if extended else mc) for mc in range(len(cells))]

            def blank(polarities=None):
                if polarities is None:
                    polarities = [mc % 2 for mc in range(len(cells))]
                bits = [0]*(first_mode + len(cells)*(3 if extended else 1))
                for mc, polarity in enumerate(polarities):
                    bits[selectors[mc]] = polarity
                    if extended:
                        bits[selectors[mc]-2] = 1
                return bits

            def row(bits, index, *literals):
                bits[index*width:(index+1)*width] = [1]*width
                for literal in literals:
                    bits[index*width+literal] = 0

            def write(bits, filename='test.jed', heading=name):
                (work / filename).write_text(jed(bits, heading))

            # Every product/literal pair, with physical pin numbering and
            # alternating output polarities. A connected true/complement
            # pair is a contradiction; a disconnected row is true.
            for index, column, inverse in itertools.product(range(nrows), range(size), (0, 1)):
                bits = blank()
                row(bits, index, 2*column+inverse)
                write(bits)
                vectors = [str(a) + ''.join('LH'[(a ^ inverse if first <= index < first+count else 0)
                                                  ^ (1-bits[selectors[mc]])]
                                           for mc, (pin, first, count) in enumerate(cells))
                           for a in (0, 1, 0)]
                simulate(work, [f'P{inputs[column]}', *(f'P{p}' for p, r, c in cells)], vectors)

            # Exercise every independent combination of polarity bits.
            for polarities in itertools.product((0, 1), repeat=len(cells)):
                bits = blank(polarities)
                for pin, first, count in cells:
                    row(bits, first, 0)
                write(bits)
                vectors = [str(a) + ''.join('LH'[a ^ (1-pol)] for pol in polarities) for a in (0, 1)]
                simulate(work, [f'P{inputs[0]}', *(f'P{p}' for p, r, c in cells)], vectors)

            for literals, value in (((), 1), ((0, 1), 0)):
                bits = blank()
                for pin, first, count in cells:
                    row(bits, first, *literals)
                write(bits)
                simulate(work, [f'P{p}' for p, r, c in cells],
                         [''.join('LH'[value ^ (1-bits[s])] for s in selectors)])

            # Algebraically equal different covers, and a changed output
            # polarity, test both proof and counterexample paths.
            base, split, opposite = blank(), blank(), blank()
            for mc, (pin, first, count) in enumerate(cells):
                row(base, first, 0)
                row(split, first, 0, 2)
                row(split, first+1, 0, 3)
                row(opposite, first, 0)
            opposite[selectors[-1]] ^= 1
            for filename, bits in (('base.jed', base), ('split.jed', split), ('opposite.jed', opposite)):
                write(bits, filename)
            assert 'Equivalent:' in run('jedcompare', ['base.jed', 'split.jed'], work)
            assert 'Not equivalent:' in run('jedcompare', ['base.jed', 'opposite.jed'], work, 1)

            # Unknown V encodings must not silently be treated as the
            # catalog's combinational mode, even in permissive simulation.
            if extended:
                for selector in selectors:
                    for config in (0, 2, 3):
                        bits = base.copy()
                        bits[selector-2] = config & 1
                        bits[selector-1] = config >> 1
                        write(bits)
                        text = run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
                        assert 'mode' in text.lower(), text
                        run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            write(base[:-1])
            run('csim', ['-fl', '-u', library, name, 'test'], work, 1)
            write(base, heading='')
            run('csim', ['-fl', '-u', library, 'test'], work, 1)
            # A positional name is sufficient when no heading is present.
            vectors = [str(a) + ''.join('LH'[a ^ (1-base[s])] for s in selectors) for a in (0, 1)]
            simulate(work, [f'P{inputs[0]}', *(f'P{p}' for p, r, c in cells)], vectors, device=name.upper())

            # The compiler and both simulator input paths must agree with
            # the independently encoded polarity convention and pin map.
            for pin, inverse in itertools.product(inputs, (0, 1)):
                source = f'Name test; Device {name}; pin {pin}=a;'
                for mc, (output, first, count) in enumerate(cells):
                    source += f'pin {output}={"!" if mc % 2 else ""}q{mc};q{mc}={"!" if inverse else ""}a;'
                (work / 'test.pld').write_text(source)
                run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                bits = fuses(work / 'test.jed')
                assert len(bits) == len(base)
                for mc, selector in enumerate(selectors):
                    assert bits[selector] == 1-mc % 2, (name, pin, inverse, mc)
                for flags in ('-l', '-fl'):
                    simulate(work, ['a', *(f'q{mc}' for mc in range(len(cells)))],
                             [str(a)+'LH'[a ^ inverse]*len(cells) for a in (0, 1, 0)], flags)
                (work / 'test.pld').unlink()
    print(f'PASS: {checks} programmable-polarity PAL checks')


if __name__ == '__main__':
    main()
