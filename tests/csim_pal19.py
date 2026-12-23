#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL19 arrays, input selectors and state from independently encoded maps."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal19-jedec-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(work, order, vectors, expected=0):
            header = 'ORDER:' + ','.join('P' + str(p) for p in order) + ';\nVECTORS:\n'
            si = work / 'test.si'
            si.write_text(header + '\n'.join(vectors) + '\n')
            args = ['-fl', '-u', library, 'test']
            text = run('csim', args, work, expected)
            if expected:
                return text
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
            wrong = vectors.copy()
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
            si.write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', args, work, 1)

        # TI Programmable Logic Data Book (1988), pages 2-169 through 2-190.
        # The 64x38 plane is followed by the 11 input-storage bypass fuses.
        inputs = [23, *range(2, 12)]
        for registers, storage, lcc in itertools.product((0, 4, 6, 8), ('r', 't'), (False, True)):
            name = 'p19' + (f'r{registers}' if registers else 'l8') + storage + ('lcc' if lcc else '')
            work = root / name
            work.mkdir()
            physical = lambda p: DIP24_TO_LCC[p] if lcc else p
            outputs = list(range(22, 14, -1))
            columns = [2, 23, 3, 22, 4, 21, 5, 20, 6, 19, 7, 18, 8, 17, 9, 16, 10, 15, 11]
            if not registers:
                columns[3], columns[17] = 1, 13
            registered = set(range((8-registers)//2, (8+registers)//2))
            pins = 28 if lcc else 24

            def row(bits, index, *literals):
                bits[index*38:(index+1)*38] = [1] * 38
                for literal in literals:
                    bits[index*38+literal] = 0

            def blank():
                bits = [0] * 2432 + [1] * 11
                for mc in range(8):
                    if mc not in registered:
                        row(bits, mc*8)
                return bits

            def write_map(bits, file='test.jed', device=name, qp=pins):
                title = f'Device {device}\n' if device else 'raw\n'
                (work / file).write_text(f'\x02{title}*QF{len(bits)}*QP{qp}*L0 ' +
                                        ''.join(map(str, bits)) + '*\x030000\n')

            def data_row(mc):
                return mc*8 + int(mc not in registered)

            # Every physical product row, including combinational OE and
            # the eighth term of each register. Input storage is bypassed.
            for index in range(64):
                mc, term = divmod(index, 8)
                pin = inputs[index % 11]
                inverse = index % 2
                bits = blank()
                row(bits, index, 2*columns.index(pin)+inverse)
                write_map(bits)
                vectors = []
                for oe, a in itertools.product((0, 1, 0), (0, 1, 0)):
                    is_enable = mc not in registered and term == 0
                    shown = ''.join('Z' if (i in registered and oe) or
                                    (i == mc and is_enable and not (a ^ inverse)) else
                                    'LH'[1 ^ ((a ^ inverse) if i == mc and not is_enable else 0)]
                                    for i in range(8))
                    vectors.append((f'C{oe}' if registers else '') + str(a) + shown)
                order = ([1, 13] if registers else []) + [pin, *outputs]
                simulate(work, list(map(physical, order)), vectors)

            # All dedicated inputs and both literals, independently of
            # compiler pin records and their declaration order.
            for pin in columns:
                if pin in outputs:
                    continue
                for inverse in (0, 1):
                    bits = blank()
                    for mc in range(8):
                        row(bits, data_row(mc), 2*columns.index(pin)+inverse)
                    write_map(bits)
                    vectors = [('C0' if registers else '') + str(a) + 'LH'[1 ^ a ^ inverse]*8
                               for a in (0, 1, 0)]
                    order = ([1, 13] if registers else []) + [pin, *outputs]
                    simulate(work, list(map(physical, order)), vectors)

            # Every feedback tap, with output buffers enabled and disabled.
            # Register feedback is Q-bar; a released combinational pad reads
            # the external level instead of its disconnected output sum.
            for source in range(8):
                if outputs[source] not in columns:
                    continue
                dest = (source+1) % 8
                for inverse in (0, 1):
                    bits = blank()
                    row(bits, data_row(source), 0)
                    row(bits, data_row(dest), 2*columns.index(outputs[source])+inverse)
                    if source not in registered:
                        row(bits, source*8, 4)
                    write_map(bits)
                    state = [0]*8
                    vectors = []
                    steps = [('C', 0, 1, 0, 0)]*2
                    steps += [(clk, a, en, oe, external)
                              for a, en, oe, external in itertools.product((0, 1), repeat=4)
                              for clk in ('0', 'C', '0')]
                    for step, (clk, a, en, oe, external) in enumerate(steps):
                        def values():
                            v = [0]*8
                            v[source] = a
                            feedback = (1 ^ state[source] if source in registered else
                                        1 ^ a if en else external)
                            v[dest] = feedback ^ inverse
                            return v
                        v = values()
                        if clk == 'C':
                            for cell in registered:
                                state[cell] = v[cell]
                        v = values()
                        shown = []
                        for cell in range(8):
                            if cell in registered and oe:
                                shown.append('Z')
                            elif cell == source and cell not in registered and not en:
                                shown.append(str(external))
                            elif step == 0 and cell == dest and source in registered and dest in registered:
                                shown.append('X')
                            else:
                                shown.append('LH'[1 ^ (state[cell] if cell in registered else v[cell])])
                        vectors.append((f'{clk}{oe}' if registers else '') + f'{a}{en}' + ''.join(shown))
                    order = ([1, 13] if registers else []) + [2, 3, *outputs]
                    simulate(work, list(map(physical, order)), vectors)

            # Select every input register/latch in turn, while all other
            # inputs remain bypassed. Output registers use a separate clock.
            for i, pin in enumerate(inputs):
                for inverse in (0, 1):
                    mc = 3 if registers else 0
                    bits = blank()
                    bits[2432+i] = 0
                    row(bits, data_row(mc), 2*columns.index(pin)+inverse)
                    write_map(bits)
                    events = ([(0, 'C', 0), (1, '0', 0), (1, 'C', 1), (0, '0', 1), (0, 'C', 0)]
                              if storage == 'r' else
                              [(0, '0', 0), (1, '1', 0), (1, '0', 1), (0, '1', 1), (0, '0', 0)])
                    vectors = []
                    for a, enable, value in events:
                        if registers:
                            if storage == 'r':
                                vectors.append(f'{a}{enable}00*')
                            # Input registers capture on an earlier clock;
                            # transparent latches settle before this pulse.
                            vectors.append(f'{a}{"0" if storage == "r" else enable}C0' + 'LH'[1 ^ value ^ inverse])
                        else:
                            vectors.append(f'{a}{enable}' + 'LH'[1 ^ value ^ inverse])
                    if registers and storage == 'r':
                        # Simultaneous clocks capture the old input register,
                        # independent of the order of the bound symbols.
                        vectors += ['1CC0' + 'LH'[1 ^ inverse],
                                    '10C0' + 'LH'[inverse],
                                    '0CC0' + 'LH'[inverse],
                                    '00C0' + 'LH'[1 ^ inverse]]
                    order = [pin, 14] + ([1, 13] if registers else []) + [outputs[mc]]
                    simulate(work, list(map(physical, order)), vectors)

            # Register/latch storage has a stable physical-pin name and an
            # unknown startup state. Equal symbolic seeds are proved; unequal
            # seeds and a bypassed-input mutant produce counterexamples.
            bits = blank()
            bits[2433] = 0
            mc = 3 if registers else 0
            row(bits, data_row(mc), 0)
            write_map(bits)
            listing = run('jedcompare', ['--list-state', 'test.jed'], work)
            states = re.findall(r'^([LR]\d+)=([01X])$', listing, re.M)
            input_state = ('R' if storage == 'r' else 'L') + str(physical(2))
            assert (input_state, 'X') in states, listing
            assert len(states) == registers+1, listing
            seed = ','.join(s+'=' + ('input' if s == input_state else '0') for s, value in states)
            args = ['--sequential', '--preload-left', seed, '--preload-right', seed]
            assert 'Equivalent:' in run('jedcompare', [*args, 'test.jed', 'test.jed'], work)
            moved = bits.copy()
            first = data_row(mc)*38
            moved[first+38:first+76] = moved[first:first+38]
            moved[first:first+38] = [0]*38
            write_map(moved, 'moved.jed')
            assert 'Equivalent:' in run('jedcompare', [*args, 'test.jed', 'moved.jed'], work)
            left = ','.join(s+'=0' for s, value in states)
            right = ','.join(s+('='+'1' if s == input_state else '=0') for s, value in states)
            text = run('jedcompare', ['--sequential', '--preload-left', left,
                       '--preload-right', right, 'test.jed', 'test.jed'], work, 1)
            assert 'Not equivalent' in text and f'P{physical(14)}=' in text, text
            bits[2433] = 1
            write_map(bits, 'bypass.jed')
            bypass_seed = ','.join(s+'=0' for s, value in states if s != input_state)
            args = ['--sequential', '--preload-left', left]
            if bypass_seed:
                args += ['--preload-right', bypass_seed]
            assert 'Not equivalent' in run('jedcompare', [*args, 'test.jed', 'bypass.jed'], work, 1)
            if not registers:
                assert 'use --sequential' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
                assert 'Equivalent:' in run('jedcompare', ['bypass.jed', 'bypass.jed'], work)

            # QF cannot distinguish input R/T storage, output allocation or
            # pin package. Reject unnamed, truncated and mismatched maps.
            write_map(blank(), device='')
            assert 'device' in simulate(work, [physical(22)], ['H'], 1).lower()
            write_map(blank()[:-1])
            simulate(work, [physical(22)], ['H'], 1)
            write_map(blank(), qp=24 if lcc else 28)
            text = run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            assert 'QP' in text, text
    print(f'PASS: {checks} PAL19 fuse, storage and equivalence checks')


if __name__ == '__main__':
    main()
