#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Wide combinational PAL rows, package pins and physical feedback."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC, DIP24_TO_MLCC


# AMD PAL Device Data Book (1988), pages 5-118, 5-145/146 and 5-152/156.
# Remove unused columns/rows from the numbered drawings to obtain the
# dense JEDEC array. Package maps include both LCC conventions.
PARTS = {
    'p6l16': (list(range(4, 10)),
              [1, 23, 2, 3, 22, 21, 20, 19, 18, 17, 16, 10, 15, 14, 11, 13],
              [1] * 16, False),
    'p8l14': (list(range(3, 11)),
              [1, 23, 2, 22, 21, 20, 19, 18, 17, 16, 15, 14, 11, 13],
              [1] * 14, False),
    'p12l10': ([2, 1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13],
               list(range(23, 13, -1)), [2] * 10, False),
    'p14l8': ([2, 1, 3, 23, 4, 5, 6, 7, 8, 9, 10, 14, 11, 13],
              list(range(22, 14, -1)), [4, 2, 2, 2, 2, 2, 2, 4], False),
    'p16l6': ([2, 1, 3, 23, 4, 22, 5, 6, 7, 8, 9, 15, 10, 14, 11, 13],
              list(range(21, 15, -1)), [4, 4, 2, 2, 4, 4], False),
    'p18l4': ([2, 1, 3, 23, 4, 22, 5, 21, 6, 7, 8, 16, 9, 15, 10, 14, 11, 13],
              [20, 19, 18, 17], [6, 4, 4, 6], False),
    'p20l2': ([2, 1, 3, 23, 4, 22, 5, 21, 6, 20, 7, 17, 8, 16, 9, 15, 10, 14, 11, 13],
              [19, 18], [8, 8], False),
    'p20l10': ([2, 1, 3, 22, 4, 21, 5, 20, 6, 19, 7, 18, 8, 17, 9, 16, 10, 15, 11, 13],
               list(range(23, 13, -1)), [4] * 10, True),
}

PACKAGES = {part: ('',) if part in ('p6l16', 'p8l14') else ('', 'lcc', 'mlcc')
            for part in PARTS}


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='wide-pal-') as tmp:
        root = Path(tmp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for part, (dip_columns, dip_outputs, counts, oe) in PARTS.items():
            for package in PACKAGES[part]:
                name = part + package
                work = root / name
                work.mkdir()
                mapping = {'': tuple(range(25)), 'lcc': DIP24_TO_LCC,
                           'mlcc': DIP24_TO_MLCC}[package]
                columns = [mapping[p] for p in dip_columns]
                outputs = [mapping[p] for p in dip_outputs]
                pins, width = (28 if package else 24), 2 * len(columns)
                starts = [sum(counts[:i]) for i in range(len(counts))]
                qf = sum(counts) * width

                def row(bits, index, *literals):
                    first = index * width
                    bits[first:first + width] = [1] * width
                    for literal in literals:
                        bits[first + literal] = 0

                def blank():
                    bits = [0] * qf
                    if oe:
                        for start in starts:
                            row(bits, start)
                    return bits

                def write(bits, file='test.jed', heading=True, qp=None):
                    title = f'Device {name}\n' if heading else 'raw\n'
                    (work / file).write_text(f'\x02{title}*QF{len(bits)}*QP{pins if qp is None else qp}*L0 ' +
                                             ''.join(map(str, bits)) + '*\x030000\n')

                def simulate(order, vectors, flags='-fl', negative=True):
                    header = 'ORDER:' + ','.join(map(str, order)) + ';\nVECTORS:\n'
                    si = work / 'test.si'
                    si.write_text(header + '\n'.join(vectors) + '\n')
                    text = run('csim', [flags, '-u', library, name, 'test'], work)
                    assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
                    if negative:
                        wrong = vectors.copy()
                        assert wrong[-1][-1] in 'LH'
                        wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
                        si.write_text(header + '\n'.join(wrong) + '\n')
                        assert 'user expected' in run('csim', [flags, '-u', library, name, 'test'], work, 1)
                    return text

                # Every product row and both input polarities; dedicated
                # outputs remain driven even when every data term is false.
                for mc, start in enumerate(starts):
                    for term, inverse in itertools.product(range(counts[mc]), (0, 1)):
                        bits = blank()
                        row(bits, start + term, inverse)
                        write(bits)
                        vectors = []
                        for a in (0, 1, 0):
                            shown = ['H'] * len(outputs)
                            shown[mc] = ('H' if a ^ inverse else 'Z') if oe and not term else 'HL'[a ^ inverse]
                            vectors.append(str(a) + ''.join(shown))
                        simulate(['P' + str(p) for p in [columns[0], *outputs]], vectors,
                                 negative=vectors[-1][-1] in 'LH')

                # All dedicated input columns, including pin 1 and pin 13.
                for pair, pin in enumerate(columns):
                    if pin in outputs:
                        continue
                    for inverse in (0, 1):
                        bits = blank()
                        for start in starts:
                            row(bits, start + int(oe), 2 * pair + inverse)
                        write(bits)
                        vectors = [str(a) + 'HL'[a ^ inverse] * len(outputs) for a in (0, 1, 0)]
                        simulate(['P' + str(p) for p in [pin, *outputs]], vectors)

                # Feedback follows each bidirectional pad through enabled
                # and externally driven states. End cells have no feedback.
                if oe:
                    for source, pin in enumerate(outputs):
                        if pin not in columns:
                            continue
                        dest = (source + 1) % len(outputs)
                        for inverse in (0, 1):
                            bits = blank()
                            row(bits, starts[source], 4)
                            row(bits, starts[source] + 1, 0)
                            row(bits, starts[dest] + 1, 2 * columns.index(pin) + inverse)
                            write(bits)
                            vectors = []
                            for a, en, external in itertools.product((0, 1), repeat=3):
                                pad = 1 - a if en else external
                                vectors.append(f'{a}{en}' + ('HL'[a] if en else str(external)) +
                                               'HL'[pad ^ inverse])
                            simulate(['P' + str(p) for p in [columns[0], columns[2], pin, outputs[dest]]], vectors)

                            # No own data/enable terms: this pad is an input.
                            bits[starts[source] * width:(starts[source] + counts[source]) * width] = [0] * (counts[source] * width)
                            write(bits)
                            simulate(['P' + str(p) for p in [pin, outputs[dest]]],
                                     [str(a) + 'HL'[a ^ inverse] for a in (0, 1, 0)])

                for literals, value in (((), 1), ((0, 1), 0)):
                    bits = blank()
                    for start in starts:
                        row(bits, start + int(oe), *literals)
                    write(bits)
                    simulate(['P' + str(p) for p in outputs], ['HL'[value] * len(outputs)])

                # Term relocation and mutants exercise equivalence without
                # compiler equations supplying the expected truth table.
                bits, other = blank(), blank()
                for mc, start in enumerate(starts):
                    row(bits, start + int(oe), 0)
                    row(other, start + counts[mc] - 1, 0)
                write(bits, 'left.jed')
                write(other, 'right.jed')
                run('jedcompare', ['left.jed', 'right.jed'], work)
                row(other, starts[-1] + counts[-1] - 1, 1)
                write(other, 'right.jed')
                run('jedcompare', ['left.jed', 'right.jed'], work, 1)
                if oe:
                    bits[starts[-1] * width:(starts[-1] + 1) * width] = [0] * width
                    write(bits, 'right.jed')
                    text = run('jedcompare', ['left.jed', 'right.jed'], work, 1)
                    assert 'Z' in text, text

                # Both named and explicit-device operation, plus malformed
                # fuse counts and package sizes. Anonymous maps are rejected.
                write(bits, heading=False)
                order = ['P' + str(p) for p in [columns[0], outputs[0]]]
                simulate(order, ['0H', '1L', '0H'], negative=False)
                run('csim', ['-fl', 'test'], work, 1)
                write(bits, qp=pins + 1)
                text = run('jedcompare', ['-d', name, 'test.jed', 'test.jed'], work, 2)
                assert f'QP{pins + 1}' in text, text
                write(bits[:-1])
                text = run('csim', ['-fl', name, 'test'], work, 1)
                assert f'has {qf - 1} fuses' in text, text

                # Compiled ABS and JEDEC agree for every output and both
                # declaration/equation polarities, with gated enables.
                for pin, low, inverse in itertools.product(outputs, (0, 1), (0, 1)):
                    source = (f'Name test;Device {name};pin {columns[0]}=a;'
                              f'pin {pin}={"!" if low else ""}q;'
                              f'q={"!" if inverse else ""}a;')
                    if oe:
                        source += f'pin {columns[2]}=en;q.oe=en;'
                    (work / 'test.pld').write_text(source)
                    run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                    vectors = [str(a) + (str(en) if oe else '') +
                               ('Z' if oe and not en else 'LH'[a ^ inverse])
                               for en in ((0, 1) if oe else (1,)) for a in (0, 1, 0)]
                    for flags in ('-l', '-fl'):
                        simulate(['a', *(['en'] if oe else []), 'q'], vectors, flags)
                    (work / 'test.pld').unlink()
                    (work / 'test.abs').unlink()
    print(f'PASS: {checks} wide PAL simulation and equivalence checks')


if __name__ == '__main__':
    main()
