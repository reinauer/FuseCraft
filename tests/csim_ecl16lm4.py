#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Independent LM4 fuse coordinates and NOR-combined latch gates."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

# Data I/O Logic Diagram Package, September 1990, EC16LM4N, p. 28.
OUTPUTS = [20, 5, 18, 7]
INPUTS = [2, 3, 4, 8, 10, 11, 14, 15, 17, 21, 22, 23]
COLUMNS = {5: 0, 23: 2, 2: 4, 22: 6, 3: 8, 21: 10, 4: 12, 17: 14,
           8: 16, 20: 18, 7: 20, 15: 22, 10: 24, 14: 26, 11: 28, 18: 30}
UNUSED = [*range(512), *range(1536, 2050), 2054, 2055]


def row(bits, index, *columns):
    first = 512 + 32 * index
    bits[first:first + 32] = [1] * 32
    for column in columns:
        bits[first + column] = 0


def jed(bits, name='p1016lm4', pins=24):
    return ('\x02' + (f'Device {name}\n' if name else 'raw\n') +
            f'*QF{len(bits)}*QP{pins}*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def step(reset=0, left=0, right=0, common=0, data=0):
    return ''.join(map(str, (reset, left, right, common, data)))


def vectors(events, cells, source, observed, inverted=()):
    """Settle transparent physical latches, independent of library records."""
    assert events[0][0] == '1'
    state, result = [0] * 4, []
    for event in events:
        phases = (0, 1, 0) if 'C' in event else (0,)
        for pulse in phases:
            reset, left, right, common, data = [pulse if v == 'C' else int(v) for v in event]
            gates = [not (right or common), not (left or common)] * 2
            for iteration in range(16):
                old = state.copy()
                for index in range(4):
                    if reset:
                        state[index] = 0
                    elif gates[index]:
                        pin, complement, polarity = cells.get(index, (None, 0, 0))
                        value = (old[OUTPUTS.index(pin)] if pin in OUTPUTS else
                                 data if pin == source else 0)
                        state[index] = value ^ complement ^ polarity
                if state == old:
                    break
            else:
                raise AssertionError('nonconvergent reference latch circuit')
            levels = event.replace('C', str(pulse))
            result.append(levels + ''.join('LH'[state[OUTPUTS.index(pin)] ^ (pin in inverted)]
                                           for pin in observed))
    return result


def gate_events(index):
    own, other = ('right', 'left') if index % 2 == 0 else ('left', 'right')
    return [step(reset=1), step(), step(**{own: 'C'}),
            step(**{other: 'C'}, data=1), step(common='C', data=1),
            step(**{own: 1}, data=1), step(**{own: 1}, common='C'),
            step(), step(common=1), step(**{own: 'C'}, common=1, data=1),
            step(common=1), step(data=1), step(**{own: 'C'}, data=1),
            step(reset=1, common='C', **{own: 'C'}, data=1)]


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='ecl16lm4-') as temporary:
        work = Path(temporary)

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=90)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(bits, cells, source, observed, events, fault=''):
            nonlocal maps
            (work / 'test.jed').write_text(jed(bits))
            header = 'ORDER:P1,P9,P16,P13,' + f'P{source},' + ','.join(f'P{p}' for p in observed) + ';\nVECTORS:\n'
            expected = vectors(events, cells, source, observed)
            (work / 'test.si').write_text(fault + header + '\n'.join(expected) + '\n')
            run('csim', ['-fl', '-u', library, 'p1016lm4', 'test'])
            expected[-1] = expected[-1][:-1] + ('H' if expected[-1][-1] == 'L' else 'L')
            (work / 'test.si').write_text(fault + header + '\n'.join(expected) + '\n')
            assert 'user expected' in run('csim', ['-fl', '-u', library, 'p1016lm4', 'test'], 1)
            maps += 1

        for cell, term, source, phase, polarity in itertools.product(
                range(4), range(8), INPUTS, (0, 1), (0, 1)):
            bits = [0] * 2056
            row(bits, 8 * cell + term, COLUMNS[source] + phase)
            bits[2050 + cell] = polarity
            simulate(bits, {cell: (source, phase, polarity)}, source,
                     [OUTPUTS[cell]], gate_events(cell))
        for source, dest, source_polarity, phase, polarity in itertools.product(
                range(4), range(4), (0, 1), (0, 1), (0, 1)):
            if source == dest:
                continue
            bits = [0] * 2056
            row(bits, 8 * source, COLUMNS[2])
            row(bits, 8 * dest, COLUMNS[OUTPUTS[source]] + phase)
            bits[2050 + source], bits[2050 + dest] = source_polarity, polarity
            cells = {source: (2, 0, source_polarity), dest: (OUTPUTS[source], phase, polarity)}
            events = [step(reset=1), step(common='C', data=1), step(common='C', data=1),
                      step(left='C'), step(right='C'), step(left=1, data=1),
                      step(left=1, common='C', data=1), step(), step(right=1),
                      step(right=1, common='C'), step(reset=1)]
            simulate(bits, cells, 2, [OUTPUTS[source], OUTPUTS[dest]], events)
        for cell, constant, polarity in itertools.product(range(4), (0, 1), (0, 1)):
            bits = [0] * 2056
            if constant:
                row(bits, 8 * cell)
            bits[2050 + cell] = polarity
            simulate(bits, {cell: (None, constant, polarity)}, 2,
                     [OUTPUTS[cell]], gate_events(cell))

        # Fault addresses include the array's nonzero JEDEC origin.
        for cell, term, forced in itertools.product(range(4), range(8), (0, 1)):
            bits = [0] * 2056
            if forced:
                # A live last row retains preceding false rows for faults.
                # The data pin is low throughout this sequence.
                row(bits, 8 * cell + 7, COLUMNS[2])
            else:
                row(bits, 8 * cell + term)
            fault = f'STUCK{"H" if forced else "L"} {512 + 32 * (8 * cell + term)};\n'
            simulate(bits, {cell: (None, forced, 0)}, 2, [OUTPUTS[cell]],
                     [step(reset=1), step(common='C'), step(reset=1)], fault)

        left = [0] * 2056
        right = left.copy()
        for cell in range(4):
            row(left, 8 * cell, COLUMNS[2])
            row(right, 8 * cell + 7, COLUMNS[2])
            left[2050 + cell] = right[2050 + cell] = cell % 2
        for position in UNUSED:
            right[position] = 1
        (work / 'left.jed').write_text(jed(left))
        (work / 'right.jed').write_text(jed(right))
        args = ['-u', library, '-d', 'p1016lm4']
        unknown = run('jedcompare', [*args, '--sequential', 'left.jed', 'right.jed'], 2)
        assert 'inconclusive:' in unknown and '5 used inputs' in unknown, unknown
        listing = run('jedcompare', [*args, '--list-state', 'left.jed'])
        assert set(re.findall(r'^(L\d+)=X$', listing, re.M)) == {f'L{pin}' for pin in OUTPUTS}
        known = ','.join(f'L{pin}=0' for pin in OUTPUTS)
        proof = run('jedcompare', [*args, '--sequential', '--preload-left', known,
                                   '--preload-right', known, 'left.jed', 'right.jed'])
        assert 'Equivalent:' in proof and '5 used inputs' in proof, proof
        seeds = ','.join(f'L{pin}=init_L{pin}' for pin in OUTPUTS)
        proof = run('jedcompare', [*args, '--sequential', '--preload-left', seeds,
                                   '--preload-right', seeds, 'left.jed', 'right.jed'])
        assert 'Equivalent:' in proof and '16 initial assignments' in proof, proof
        right[2050] ^= 1
        (work / 'right.jed').write_text(jed(right))
        assert 'Not equivalent' in run('jedcompare', [*args, '--sequential',
            '--preload-left', known, '--preload-right', known, 'left.jed', 'right.jed'], 1)
        for name, pins, bits in [('p1016lm4', 28, left), ('p1016lm4', 24, left[:-1]),
                                  (None, 24, left), ('p1016lm4lcc', 28, left),
                                  ('p1016rm4lcc', 24, left), ('p1016et6', 24, left)]:
            (work / 'test.jed').write_text(jed(bits, name, pins))
            run('jedcompare', ['test.jed', 'test.jed'], 2)
    print(f'PASS: {maps} raw ECL16LM4 map cases and {checks} checks')


if __name__ == '__main__':
    main()
