#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent numbered ECL RD4/LD8 and LCC product/control maps."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

# National 1986 Programmable Logic Design Guide, pp469-470, 473-479.
OUTPUTS = [21, 4, 20, 5, 18, 7, 17, 8]
COLUMNS = {5: 0, 23: 2, 2: 4, 22: 6, 3: 8, 21: 10, 4: 12, 17: 14,
           8: 16, 20: 18, 7: 20, 15: 22, 10: 24, 14: 26, 11: 28, 18: 30}
INPUTS = [23, 2, 22, 3, 15, 10, 14, 11]
LCC = [0, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
       16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]
NAMES = ['p1016rd4', 'p1016ld8', 'p1016rd8lcc', 'p1016rd4lcc',
         'p1016ld8lcc', 'p1016ld4lcc', 'plsi1016ld4']


def profile(name):
    return (LCC if name.endswith('lcc') else list(range(25)),
            'ld' in name, set(range(2, 6) if '4' in name else range(8)))


def row(bits, index, *literals):
    first = 32 * index
    bits[first:first + 32] = [1] * 32
    for column in literals:
        bits[first + column] = 0


def jed(bits, name, pins):
    return ('\x02' + (f'Device {name}\n' if name else 'raw\n') +
            f'*QF{len(bits)}*QP{pins}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def expected_vectors(name, mc, phase, polarity):
    _, latch, stored = profile(name)
    if mc not in stored:
        return [prefix + 'LH'[int(prefix[-1]) ^ phase ^ polarity]
                for prefix in ('10000', '00001', '00101', '01000', '00011', '10011')]
    zero, one = 'LH'[phase ^ polarity], 'LH'[1 ^ phase ^ polarity]
    local, other = ('01', '10') if mc % 2 == 0 else ('10', '01')
    if latch:
        return ['11100L', '01101L', '0' + other + '01' + one,
                '01100' + one, '0' + local + '00' + one,
                '0' + other + '00' + zero, '01110L',
                '01100' + zero, '10001L']
    clock = '0C' if mc % 2 == 0 else 'C0'
    other_clock = 'C0' if mc % 2 == 0 else '0C'
    return ['10000L', '0' + clock + '00' + zero,
            '0' + other_clock + '01' + zero, '0' + clock + '01' + one,
            '00010L', '0' + other_clock + '10L', '00000' + one, '10001L']


def feedback_case(name, src, dest, source_pol, dest_pol, phase):
    _, latch, stored = profile(name)
    bits = [0] * 2056
    row(bits, 8 * src, COLUMNS[2])
    row(bits, 8 * dest, COLUMNS[OUTPUTS[src]] + phase)
    bits[2048 + src], bits[2048 + dest] = source_pol, dest_pol
    hold = '11' if latch else '00'
    source_event = ('10' if src % 2 == 0 else '01') if latch else ('0C' if src % 2 == 0 else 'C0')
    dest_event = ('10' if dest % 2 == 0 else '01') if latch else ('0C' if dest % 2 == 0 else 'C0')
    source_q = 1 ^ source_pol
    dest_q = source_q ^ phase ^ dest_pol
    rows = []
    for reset, clocks, mask, data, sq, dq in [
            (1, hold, 0, 0, 0, 0), (0, source_event, 0, 1, source_q, 0),
            (0, hold, 1, 1, source_q, 0), (0, dest_event, 1, 1, source_q, dest_q),
            (0, hold, 0, 1, source_q, dest_q), (1, hold, 0, 1, 0, 0)]:
        source_value = sq if src in stored else data ^ source_pol
        dest_value = dq if dest in stored else source_value ^ phase ^ dest_pol
        shown_source = 0 if mask and src in stored else source_value
        shown_dest = 0 if mask and dest in stored else dest_value
        rows.append(f'{reset}{clocks}{mask}{data}' + 'LH'[shown_source] + 'LH'[shown_dest])
    return bits, rows


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='ecl-packages-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            p = subprocess.run([str(bindir / (tool + ('.exe' if os.name == 'nt' else ''))),
                                *map(str, args)], cwd=work, env=env, capture_output=True,
                               text=True, timeout=300 if '--sequential' in args else 30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(name, bits, source, observed, vectors):
            nonlocal maps
            mapping, _, _ = profile(name)
            pins = 28 if name.endswith('lcc') else 24
            (work / 'test.jed').write_text(jed(bits, name, pins))
            order = [mapping[p] for p in (1, 9, 16, 13, source, *observed)]
            header = 'ORDER:' + ','.join(f'P{p}' for p in order) + ';\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
            run('csim', ['-fl', '-u', library, name, 'test'])
            wrong = vectors.copy()
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
            (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', ['-fl', '-u', library, name, 'test'], 1)
            maps += 1

        for name in NAMES:
            mapping, latch, stored = profile(name)
            pins = 28 if name.endswith('lcc') else 24
            # Every numbered row, dedicated input, literal phase and selector.
            for mc, term, source, phase, polarity in itertools.product(
                    range(8), range(8), INPUTS, (0, 1), (0, 1)):
                bits = [0] * 2056
                row(bits, 8 * mc + term, COLUMNS[source] + phase)
                bits[2048 + mc] = polarity
                simulate(name, bits, source, [OUTPUTS[mc]],
                         expected_vectors(name, mc, phase, polarity))
            # Feed every output to the opposite bank. Stored feedback remains
            # raw Q while the external mask forces its pad low; combinational
            # feedback is the physical pad and does not use the mask.
            for src, dest, source_pol, dest_pol, phase in itertools.product(
                    range(8), range(8), (0, 1), (0, 1), (0, 1)):
                if src % 2 == dest % 2:
                    continue
                bits, rows = feedback_case(name, src, dest, source_pol, dest_pol, phase)
                simulate(name, bits, 2, [OUTPUTS[src], OUTPUTS[dest]], rows)
            left = [0] * 2056
            for mc in range(8):
                row(left, 8 * mc, COLUMNS[2])
                left[2048 + mc] = mc % 2
            right = left.copy()
            for mc in range(8):
                right[mc * 256:mc * 256 + 32] = [0] * 32
                row(right, 8 * mc + 7, COLUMNS[2])
            (work / 'left.jed').write_text(jed(left, name, pins))
            (work / 'right.jed').write_text(jed(right, name, pins))
            args = ['-u', library, '-d', name, '--sequential']
            unknown = run('jedcompare', [*args, 'left.jed', 'right.jed'], 2)
            assert 'inconclusive:' in unknown and '5 used inputs' in unknown, unknown
            state_prefix = 'L' if latch else 'R'
            listing = run('jedcompare', ['-u', library, '-d', name, '--list-state', 'left.jed'])
            assert set(re.findall(r'^([RL]\d+)=X$', listing, re.M)) == {f'{state_prefix}{mapping[OUTPUTS[i]]}' for i in stored}
            # Symbolic seeds in both banks; all other states have explicit
            # preloads. No undocumented power-up state is assumed.
            seed = ','.join(f'{state_prefix}{mapping[OUTPUTS[i]]}=' + (f'init_{i}' if i in (2, 3) else '0')
                            for i in sorted(stored))
            proof = run('jedcompare', [*args, '--preload-left', seed, '--preload-right', seed,
                                      'left.jed', 'right.jed'])
            assert 'Equivalent:' in proof and '4 initial assignments' in proof and '5 used inputs' in proof, proof
            right[2050] ^= 1
            (work / 'right.jed').write_text(jed(right, name, pins))
            assert 'Not equivalent' in run('jedcompare', [*args, '--preload-left', seed,
                                          '--preload-right', seed, 'left.jed', 'right.jed'], 1)
            for alias, qp, data in [(name, 24 if pins == 28 else 28, left),
                                    (name, pins, left[:-1]), (None, pins, left),
                                    (name + 'x', pins, left)]:
                (work / 'test.jed').write_text(jed(data, alias, qp))
                (work / 'test.si').write_text('ORDER:P2;\nVECTORS:\n0\n')
                run('jedcompare', ['-u', library, 'test.jed', 'test.jed'], 2)
    print(f'PASS: {maps} independent ECL package maps and {checks} checks')


if __name__ == '__main__':
    main()
