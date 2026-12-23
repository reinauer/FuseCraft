#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent PLS151 product, control, direction and physical-pad maps."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

# Signetics 1989 PLD Data Manual, pp. 4-3/4-4, and standard-table conversion.
PADS = [7, 8, 9, 11, 12, 13, 14, 15, 16, 17, 18, 19]
COLUMNS = {pin: 2 * i for i, pin in enumerate(list(range(1, 7)) + list(reversed(PADS)))}


def row(bits, index, *literals):
    bits[index * 36:index * 36 + 36] = [1] * 36
    for literal in literals:
        bits[index * 36 + literal] = 0


def blank():
    return [0] * 540 + [1] * 24


def jed(bits, name='f151', pins=20):
    return f'\x02Device {name}\n*QF{len(bits)}*QP{pins}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='pls151-raw-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(bits, order, vectors, directive=''):
            nonlocal maps
            (work / 'test.jed').write_text(jed(bits))
            header = directive + 'ORDER:' + ','.join(f'P{p}' for p in order) + ';\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
            run('csim', ['-fl', '-u', library, 'test'])
            wrong = vectors.copy()
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] != 'H' else 'L')
            (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', ['-fl', '-u', library, 'test'], 1)
            maps += 1

        for dest, source, inverse, low in itertools.product(range(12), COLUMNS, (0, 1), (0, 1)):
            if source == PADS[dest]:
                continue
            bits = blank()
            bits[540 + dest], bits[552 + dest] = 1 - low, 0
            row(bits, dest, COLUMNS[source] + inverse)
            row(bits, 14 - dest // 4)
            simulate(bits, [source, PADS[dest]],
                     [str(a) + 'LH'[a ^ inverse ^ low] for a in (0, 1, 0)])
        # Every control literal in every bank, including externally driven
        # disabled pads. NAND control plus active-low enable gives AND enable.
        for dest, source, inverse, low in itertools.product(range(12), COLUMNS, (0, 1), (0, 1)):
            if source == PADS[dest]:
                continue
            data = 2 if source == 1 else 1
            bits = blank()
            bits[540 + dest], bits[552 + dest] = 1 - low, 0
            row(bits, dest, COLUMNS[data])
            row(bits, 14 - dest // 4, COLUMNS[source] + inverse)
            vectors = [str(en) + str(a) + ('LH'[a ^ low] if en ^ inverse else 'Z')
                       for en, a in itertools.product((0, 1), repeat=2)]
            simulate(bits, [source, data, PADS[dest]], vectors)
        # A driven pad feeds its physical polarity back to any other gate.
        for src, dest, src_low, dest_low, inverse in itertools.product(
                range(12), range(12), (0, 1), (0, 1), (0, 1)):
            if src == dest:
                continue
            bits = blank()
            bits[540 + src], bits[540 + dest] = 1 - src_low, 1 - dest_low
            bits[552 + src] = bits[552 + dest] = 0
            row(bits, src, COLUMNS[1])
            row(bits, dest, COLUMNS[PADS[src]] + inverse)
            row(bits, 14 - src // 4)
            row(bits, 14 - dest // 4)
            simulate(bits, [1, PADS[src], PADS[dest]],
                     [str(a) + 'LH'[a ^ src_low] + 'LH'[a ^ src_low ^ inverse ^ dest_low]
                      for a in (0, 1, 0)])
        # A disabled output remains a physical input even when S=0. The
        # neighboring bank must see external levels, not the masked data sum.
        for src, src_low, dest_low, inverse in itertools.product(
                range(12), (0, 1), (0, 1), (0, 1)):
            dest = (src + 4) % 12
            bits = blank()
            bits[540 + src], bits[540 + dest] = 1 - src_low, 1 - dest_low
            bits[552 + src] = bits[552 + dest] = 0
            row(bits, src, COLUMNS[1])
            row(bits, dest, COLUMNS[PADS[src]] + inverse)
            row(bits, 14 - src // 4, COLUMNS[2])
            row(bits, 14 - dest // 4)
            vectors = ['001' + 'LH'[1 ^ inverse ^ dest_low],
                       '100' + 'LH'[inverse ^ dest_low]]
            vectors += [str(a) + '1' + 'LH'[a ^ src_low] +
                        'LH'[a ^ src_low ^ inverse ^ dest_low] for a in (0, 1)]
            simulate(bits, [1, 2, PADS[src], PADS[dest]], vectors)
            bits[552 + src] = 1
            # The individual disconnect wins even with shared enable high.
            simulate(bits, [1, 2, PADS[src], PADS[dest]],
                     [f'{a}{en}{external}' + 'LH'[external ^ inverse ^ dest_low]
                      for a, en, external in itertools.product((0, 1), repeat=3)])
        for dest in range(12):
            bits = blank()
            bits[552 + dest] = 0
            row(bits, dest)
            row(bits, 14 - dest // 4)
            simulate(bits, [PADS[dest]], ['H'], f'STUCKH {36 * dest};\n')
            simulate(bits, [PADS[dest]], ['Z'], f'STUCKL {36 * (14 - dest // 4)};\n')
        bits = blank()
        for dest in range(12):
            bits[552 + dest] = 0
            bits[540 + dest] = dest % 2
            row(bits, dest, COLUMNS[1])
            row(bits, 14 - dest // 4)
        (work / 'left.jed').write_text(jed(bits))
        (work / 'right.jed').write_text(jed(bits))
        assert 'Equivalent:' in run('jedcompare', ['-u', library, 'left.jed', 'right.jed'])
        for address in (0, 540, 504):
            changed = bits.copy()
            changed[address] ^= 1
            (work / 'right.jed').write_text(jed(changed))
            assert 'Not equivalent:' in run('jedcompare', ['-u', library, 'left.jed', 'right.jed'], 1)
        for name, pins, value in [('f151', 24, bits), ('f151', 20, bits[:-1]),
                                  ('f151', 20, bits + [0]), ('f151lcc', 20, bits), ('', 20, bits)]:
            (work / 'test.jed').write_text(jed(value, name, pins))
            run('jedcompare', ['-u', library, 'test.jed', 'test.jed'], 2)
    print(f'PASS: {maps} independent PLS151 maps, {checks} checks')


if __name__ == '__main__':
    main()
