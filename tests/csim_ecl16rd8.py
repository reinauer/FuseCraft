#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent PAL1016RD8 products, split clocks, reset and gated Q feedback."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

# National 1990 Programmable Logic Databook, pp. 2-262 and 2-266.
OUTPUTS = [21, 4, 20, 5, 18, 7, 17, 8]
COLUMNS = {5: 0, 23: 2, 2: 4, 22: 6, 3: 8, 21: 10, 4: 12, 17: 14,
           8: 16, 20: 18, 7: 20, 15: 22, 10: 24, 14: 26, 11: 28, 18: 30}
INPUTS = [23, 2, 22, 3, 15, 10, 14, 11]


def row(bits, index, *literals):
    first = 32 * index
    bits[first:first + 32] = [1] * 32
    for column in literals:
        bits[first + column] = 0


def jed(bits, name='p1016rd8', pins=24):
    return ('\x02' + (f'Device {name}\n' if name else 'raw\n') +
            f'*QF{len(bits)}*QP{pins}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='ecl16rd8-') as temp:
        work = Path(temp)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True,
                               timeout=300 if '--sequential' in args else 30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(bits, source, observed, vectors):
            nonlocal maps
            (work / 'test.jed').write_text(jed(bits))
            header = 'ORDER:P1,P9,P16,P13,' + f'P{source},' + ','.join(f'P{p}' for p in observed) + ';\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
            run('csim', ['-fl', '-u', library, 'p1016rd8', 'test'])
            wrong = vectors.copy()
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
            (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', ['-fl', '-u', library, 'p1016rd8', 'test'], 1)
            maps += 1

        for mc, term, source, phase, polarity in itertools.product(
                range(8), range(8), INPUTS, (0, 1), (0, 1)):
            bits = [0] * 2056
            row(bits, 8 * mc + term, COLUMNS[source] + phase)
            bits[2048 + mc] = polarity
            clock = '0C' if mc % 2 == 0 else 'C0'
            other = 'C0' if mc % 2 == 0 else '0C'
            zero, one = 'LH'[phase ^ polarity], 'LH'[1 ^ phase ^ polarity]
            vectors = ['10000L', '0' + clock + '00' + zero,
                       '0' + other + '01' + zero, '0' + clock + '01' + one,
                       '00010L', '0' + other + '10L', '00000' + one, '10001L']
            simulate(bits, source, [OUTPUTS[mc]], vectors)
        # Every distinct register pair, including simultaneous-clock banks.
        for src, dest, source_polarity, polarity, phase in itertools.product(
                range(8), range(8), (0, 1), (0, 1), (0, 1)):
            if src == dest:
                continue
            bits = [0] * 2056
            bits[2048 + src], bits[2048 + dest] = source_polarity, polarity
            row(bits, 8 * src, COLUMNS[2])
            row(bits, 8 * dest, COLUMNS[OUTPUTS[src]] + phase)
            clock = '0C' if src % 2 == 0 else 'C0'
            dest_clock = '0C' if dest % 2 == 0 else 'C0'
            source_q = 1 ^ source_polarity
            old_dest = phase ^ polarity if src % 2 == dest % 2 else 0
            final_dest = source_q ^ phase ^ polarity
            vectors = ['10000LL', '0' + clock + '01' + 'LH'[source_q] + 'LH'[old_dest],
                       '00011LL', '0' + dest_clock + '11LL',
                       '00001' + 'LH'[source_q] + 'LH'[final_dest], '10000LL']
            simulate(bits, 2, [OUTPUTS[src], OUTPUTS[dest]], vectors)
        left = [0] * 2056
        for mc in range(8):
            left[2048 + mc] = mc % 2
            row(left, 8 * mc, COLUMNS[2])
        right = left.copy()
        for mc in range(8):
            right[mc * 256:mc * 256 + 32] = [0] * 32
            row(right, 8 * mc + 7, COLUMNS[2])
        (work / 'left.jed').write_text(jed(left))
        (work / 'right.jed').write_text(jed(right))
        args = ['-u', library, '-d', 'p1016rd8', '--sequential']
        unknown = run('jedcompare', [*args, 'left.jed', 'right.jed'], 2)
        assert 'inconclusive:' in unknown and '5 used inputs' in unknown, unknown
        listing = run('jedcompare', ['-u', library, '-d', 'p1016rd8',
                                    '--list-state', 'left.jed'])
        assert set(re.findall(r'^(R\d+)=X$', listing, re.M)) == {
            f'R{pin}' for pin in OUTPUTS}, listing
        known = ','.join(f'R{pin}=0' for pin in OUTPUTS)
        assert 'Equivalent:' in run('jedcompare', [*args, '--preload-left', known,
                                   '--preload-right', known, 'left.jed', 'right.jed'])
        seed = ','.join(f'R{pin}=init_R{pin}' for pin in OUTPUTS)
        proof = run('jedcompare', [*args, '--max-states', '32768',
                                   '--preload-left', seed, '--preload-right', seed,
                                   'left.jed', 'right.jed'])
        assert '256 initial assignments' in proof and '5 used inputs' in proof, proof
        right[2048] ^= 1
        (work / 'right.jed').write_text(jed(right))
        mutant = run('jedcompare', [*args, '--preload-left', known,
                                    '--preload-right', known, 'left.jed', 'right.jed'], 1)
        assert 'Not equivalent' in mutant and 'P1=0' in mutant, mutant
        for name, pins, bits in [('p1016rd8', 28, left), ('p1016rd8', 24, left[:-1]),
                                  (None, 24, left), ('p1016rm4lcc', 28, left),
                                  ('p1016lm4', 24, left), ('p1016et6', 24, left)]:
            (work / 'test.jed').write_text(jed(bits, name, pins))
            run('jedcompare', ['test.jed', 'test.jed'], 2)
    print(f'PASS: {maps} raw ECL16RD8 maps and {checks} checks')


if __name__ == '__main__':
    main()
