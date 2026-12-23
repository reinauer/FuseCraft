#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""GAL18V10 rows, cell modes, controls and feedback from raw fuse maps."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from devlang import binary, catalog

# Lattice GAL18V10 data sheet: a 96-row, 36-column array. Row 0 is the
# shared asynchronous reset and row 95 the shared synchronous preset.
# Each output has an enable row followed by its sum rows, eight or (pins
# 15 and 14) ten. Its S0 (polarity, 1 = active high) and S1 (1 =
# combinational) bits follow at 3456 + 2i; registered cells feed Q-bar
# back, combinational ones their pin. A 64-bit signature ends the map.
FUSES, SIGNATURE, COLUMNS = 3540, 3476, 36
OUTPUTS = [19, 18, 17, 16, 15, 14, 13, 12, 11, 9]
TERMS = [8, 8, 8, 8, 10, 10, 8, 8, 8, 8]
FIRST = [2 + sum(t + 1 for t in TERMS[:i]) for i in range(10)]
TRUE = {1: 0, **{p: 4 * p - 4 for p in range(2, 9)},
        **{p: c for p, c in zip(OUTPUTS, (2, 6, 10, 14, 18, 22, 26, 30, 32, 34))}}
INPUTS = list(range(2, 9))
RESET, PRESET = 0, 95


def row(bits, index, *literals):
    first = COLUMNS * index
    bits[first:first + COLUMNS] = [1] * COLUMNS
    for column in literals:
        bits[first + column] = 0


def blank():
    """All rows false (every literal pair connected), registered active low."""
    return [0] * FUSES


def mode(bits, mc, combinational, high):
    bits[3456 + 2 * mc], bits[3457 + 2 * mc] = int(high), int(combinational)


def jed(bits, name='g18v10'):
    return ('\x02' + (f'Device {name}\n' if name else 'raw\n') +
            f'*QF{len(bits)}*QP20*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    assert FIRST[-1] + TERMS[-1] == PRESET
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='g18v10-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(bits, order, rows):
            nonlocal maps
            (work / 'test.jed').write_text(jed(bits))
            header = 'ORDER:' + ','.join(f'P{p}' for p in order) + ';\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            run('csim', ['-fl', '-u', library, 'g18v10', 'test'])
            # The last driven expectation flipped must be reported.
            wrong = rows.copy()
            last = max(i for i, r in enumerate(wrong) if r[-1] in 'HL')
            wrong[last] = wrong[last][:-1] + ('H' if wrong[last][-1] == 'L' else 'L')
            (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', ['-fl', '-u', library, 'g18v10', 'test'], 1)
            maps += 1

        for mc, pin in enumerate(OUTPUTS):
            # Every sum row with both literal phases, in both polarities
            # of both cell modes. Registers power up with Q low.
            for term, phase, high in itertools.product(range(TERMS[mc]), (0, 1), (0, 1)):
                source = INPUTS[(mc + term) % len(INPUTS)]
                bits = blank()
                row(bits, FIRST[mc] - 1)
                row(bits, FIRST[mc] + term, TRUE[source] + phase)
                mode(bits, mc, True, high)
                simulate(bits, [source, pin],
                         [str(a) + 'LH'[a ^ phase ^ 1 ^ high] for a in (0, 1, 0)])
                mode(bits, mc, False, high)
                vectors, q = ['00' + 'LH'[1 ^ high]], 0
                for clock, a in [('C', 1), ('0', 0), ('C', 0), ('C', 1)]:
                    if clock == 'C':
                        q = a ^ phase
                    vectors.append(f'{clock}{a}' + 'LH'[q ^ 1 ^ high])
                simulate(bits, [1, source, pin], vectors)
            # The enable row gates the output in both modes.
            for combinational, high in itertools.product((True, False), (0, 1)):
                bits = blank()
                row(bits, FIRST[mc] - 1, TRUE[2])
                row(bits, FIRST[mc])
                mode(bits, mc, combinational, high)
                level = 'LH'[high] if combinational else 'LH'[1 ^ high]
                simulate(bits, [2, pin], [str(a) + (level if a else 'Z') for a in (0, 1, 0, 1)])

        # Asynchronous reset and synchronous preset act on every register.
        bits = blank()
        for mc in range(10):
            row(bits, FIRST[mc] - 1)
            row(bits, FIRST[mc], TRUE[2])
            mode(bits, mc, False, 1)
        row(bits, RESET, TRUE[3])
        row(bits, PRESET, TRUE[4])
        for pin in OUTPUTS:
            simulate(bits, [1, 2, 3, 4, pin],
                     ['C100H', '0110L', 'C100H', '0000H', 'C001H', '0000H', 'C000L', 'C001H'])

        # Registered feedback is Q-bar, also with the output disabled;
        # combinational feedback reads the pin.
        for source, dest in [(0, 1), (4, 9), (9, 5)]:
            for registered in (True, False):
                bits = blank()
                row(bits, FIRST[source] - 1, TRUE[3] + 1)
                row(bits, FIRST[source], TRUE[2])
                mode(bits, source, not registered, 1)
                row(bits, FIRST[dest] - 1)
                row(bits, FIRST[dest], TRUE[OUTPUTS[source]])
                mode(bits, dest, True, 1)
                if registered:
                    # Clock, data, disable, source pin, destination.
                    rows = ['000LH', 'C10HL', '001ZL', 'C01ZH', 'C11ZL', '000HL']
                    order = [1, 2, 3, OUTPUTS[source], OUTPUTS[dest]]
                else:
                    # A disabled source pin takes the vector's level.
                    rows = ['00LL', '10HH', '010L', '011H']
                    order = [2, 3, OUTPUTS[source], OUTPUTS[dest]]
                simulate(bits, order, rows)

        # The signature does not change the logic and may be omitted.
        bits = blank()
        row(bits, FIRST[0] - 1)
        row(bits, FIRST[0], TRUE[2])
        mode(bits, 0, True, 1)
        signed = bits.copy()
        signed[SIGNATURE:] = [1, 0] * 32
        simulate(signed, [2, 19], ['0L', '1H'])
        simulate(bits[:SIGNATURE], [2, 19], ['0L', '1H'])
        (work / 'test.jed').write_text(jed(bits[:-1]))
        run('csim', ['-fl', '-u', library, 'g18v10', 'test'], 1)
        # The fuse count alone does not select this interface.
        (work / 'test.jed').write_text(jed(bits, None))
        run('csim', ['-fl', '-u', library, 'test'], 1)

        # Equivalence over few inputs: registers start low, so sequential
        # comparison is conclusive; a changed polarity is a difference.
        left = blank()
        for mc in range(10):
            row(left, FIRST[mc] - 1)
            row(left, FIRST[mc], TRUE[INPUTS[mc % 2]])
            mode(left, mc, mc % 2 == 0, 1)
        right = left.copy()
        right[SIGNATURE:] = [1] * 64
        row(right, FIRST[0] + 1, TRUE[2], TRUE[2] + 1)
        (work / 'left.jed').write_text(jed(left))
        (work / 'right.jed').write_text(jed(right))
        assert 'Equivalent:' in run('jedcompare', ['--sequential', '-u', library, '-d', 'g18v10',
                                                   'left.jed', 'right.jed'])
        right = left.copy()
        right[3456 + 2 * 1] ^= 1
        (work / 'right.jed').write_text(jed(right))
        assert 'Not equivalent:' in run('jedcompare', ['--sequential', '-u', library, '-d', 'g18v10',
                                                       'left.jed', 'right.jed'], 1)

        # The table binds the library records; another binding is refused.
        entry = next(e for e in catalog.entries(library.read_bytes()) if e['name'] == 'g18v10')
        parts = catalog.records(entry['image'])
        next(n for n in parts[7] if n[4] == 0)[7] ^= 1
        (work / 'bad.dl').write_bytes(catalog.pack_library([dict(entry, image=binary.image(parts))]))
        (work / 'test.jed').write_text(jed(left))
        for tool, args, code in [('csim', ['-fl', '-u', work / 'bad.dl', 'g18v10', 'test'], 1),
                                 ('jedcompare', ['-u', work / 'bad.dl', '-d', 'g18v10',
                                                 'test.jed', 'test.jed'], 2)]:
            assert re.search('generated .* model', run(tool, args, code))
    print(f'PASS: {maps} raw GAL18V10 maps, {checks} checks')


if __name__ == '__main__':
    main()
