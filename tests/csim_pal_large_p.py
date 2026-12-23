#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Large polarity PAL row maps, package routing and equivalence.

Usage: csim_pal_large_p.py <bindir> [dip|lcc]
Both packages by default; ctest runs each package as a test of its own,
so that the two halves run side by side.
"""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from devpal_large_p import geometry, NAMES
from defects import fuses


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    packages = sys.argv[2:] or ['dip', 'lcc']
    assert set(packages) <= {'dip', 'lcc'}, packages
    names = sorted(n for n in NAMES if ('lcc' if n.endswith('lcc') else 'dip') in packages)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal-large-p-') as temp:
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

        for name in names:
            size = int(name[1:3])
            inputs, cells = geometry(name)
            pins = 28 if name.endswith('lcc') else 24
            work = root / name
            work.mkdir()
            width, nrows = size*2, sum(c[2] for c in cells)
            first_mode = nrows*width
            selectors = [first_mode + mc for mc in range(len(cells))]

            def blank(polarities=None):
                if polarities is None:
                    polarities = [mc % 2 for mc in range(len(cells))]
                bits = [0]*(first_mode + len(cells))
                for mc, polarity in enumerate(polarities):
                    bits[selectors[mc]] = polarity
                return bits

            def row(bits, index, *literals):
                bits[index*width:(index+1)*width] = [1]*width
                for literal in literals:
                    bits[index*width+literal] = 0

            def write(bits, filename='test.jed', heading=name, qp=None):
                title = f'Device {heading}\n' if heading else 'raw\n'
                (work / filename).write_text(f'\x02{title}*QF{len(bits)}*QP{pins if qp is None else qp}*L0 ' +
                                             ''.join(map(str, bits)) + '*\x030000\n')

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

            write(base, qp=pins+1)
            assert f'QP{pins+1}' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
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
    print(f'PASS: {checks} large polarity PAL decoder checks')


if __name__ == '__main__':
    main()
