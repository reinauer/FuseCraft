#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PLC16V8/PLC20V8 raw maps, pin muxes, Q-bar feedback and preloads."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='plc-v8-') as tmp:
        root = Path(tmp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(work, order, vectors, flags='-fl', device=None):
            header = 'ORDER:' + ','.join(map(str, order)) + ';\nVECTORS:\n'
            si = work / 'test.si'
            si.write_text(header + '\n'.join(vectors) + '\n')
            args = [flags, '-u', library, *([device] if device else []), 'test']
            text = run('csim', args, work)
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
            wrong = vectors.copy()
            assert wrong[-1][-1] in 'LH'
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
            si.write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', args, work, 1)

        for family in (16, 20):
            width, pins, last = (36, 20, 19) if family == 16 else (44, 24, 22)
            polarity, modes, global_bit = width * 72, width * 72 + 8, width * 72 + 24
            oe = pins // 2 + 1
            inputs = {p: (p - 2) * 4 for p in range(2, pins // 2)}
            inputs.update({1: 32, 11: 34} if family == 16 else {1: 2, 13: 38, 14: 40, 23: 42})
            names = [f'f{family}v8' + suffix for suffix in ('', 'd', 's')]

            def feedback_column(mc):
                return 4 * mc + (2 if family == 16 else 6)

            def row(bits, term, *columns):
                bits[term * width:(term + 1) * width] = [1] * width
                for column in columns:
                    bits[term * width + column] = 0

            def mode(bits, mc, value, xor=1):
                bits[polarity + mc] = xor
                bits[modes + 2*mc:modes + 2*mc + 2] = [value & 1, value >> 1]

            def blank():
                bits = [0] * (global_bit + 1)
                for mc in range(8):
                    mode(bits, mc, 2)
                return bits

            def write_map(work, bits, file='test.jed', qp=None):
                (work / file).write_text(f'\x02raw*QF{len(bits)}*QP{pins if qp is None else qp}*L0 ' +
                                        ''.join(map(str, bits)) + '*\x030000\n')

            # Observe every feedback mux in both global pin configurations,
            # including an external level applied to a disabled I/O pad.
            for mc, cell_mode, xor, global_mode in itertools.product(range(8), range(4), (0, 1), (0, 1)):
                if cell_mode == 3 and not global_mode:
                    continue
                work = root / f'{family}-raw-{mc}-{cell_mode}-{xor}-{global_mode}'
                work.mkdir()
                other = (mc + 1) % 8
                bits = blank()
                bits[global_bit] = global_mode
                mode(bits, mc, cell_mode, xor)
                mode(bits, other, 1)
                row(bits, mc*9 + 1, 0)
                row(bits, mc*9 + 2, 4, 9)  # P2 OR (P3 AND !P4)
                row(bits, mc*9, 12)  # P5 controls the bidirectional output
                row(bits, other*9 + 1, feedback_column(mc))
                write_map(work, bits)
                state = previous = 0
                vectors = []
                for a, b, c, enable, disable in itertools.product((0, 1), repeat=5):
                    for clock in (0, 1, 0):
                        data = a | (b & (1-c))
                        if clock and not previous:
                            state = data ^ xor
                        previous = clock
                        external = a ^ b ^ c
                        level = 1-state if cell_mode == 3 else data ^ (1-xor)
                        enabled = not disable if cell_mode == 3 else enable if cell_mode == 0 else cell_mode == 1
                        shown = 'LH'[level] if enabled else 'Z' if cell_mode == 3 else str(external)
                        feedback = 1-state if cell_mode == 3 else 0 if cell_mode == 1 else level if enabled else external
                        vectors.append(''.join(map(str, (clock, a, b, c, enable, disable))) + shown + 'LH'[feedback])
                order = ['P' + str(p) for p in (1, 2, 3, 4, 5, oe, last-mc, last-other)]
                simulate(work, order, vectors)
                if mc == 0:
                    for name in names:
                        simulate(work, order, vectors, device=name)

            # Exercise every product row and dedicated input column, both
            # literal senses and contradictions. Unused rows stay false.
            work = root / f'{family}-rows'
            work.mkdir()
            for mc, term in itertools.product(range(8), range(1, 9)):
                for column, pin in enumerate(inputs):
                    inverse = (mc + term + column) % 2
                    bits = blank()
                    mode(bits, mc, 1)
                    row(bits, mc*9 + term, inputs[pin] + inverse)
                    write_map(work, bits)
                    simulate(work, [f'P{pin}', f'P{last-mc}'], [str(a) + 'LH'[a ^ inverse] for a in (0, 1, 0)])
            for literals, value in (((), 1), ((0, 1), 0)):
                bits = blank()
                mode(bits, 0, 1)
                row(bits, 1, *literals)
                write_map(work, bits)
                simulate(work, [f'P{last}'], ['LH'[value]])

            for pin in (1, oe):
                bits = blank()
                mode(bits, 0, 1)
                row(bits, 1, inputs[pin])
                bits[global_bit] = 1
                write_map(work, bits)
                assert 'clock or enable pin used' in run('csim', ['-f', 'test'], work, 1)
                # An input-only cell's unused terms do not consume pins.
                mode(bits, 0, 2)
                mode(bits, 1, 1)
                row(bits, 10, 0)
                write_map(work, bits)
                simulate(work, ['P2', f'P{last-1}'], ['0L', '1H'])

            # Compile both polarities in every cell and compiler view;
            # after the first clock, ABS and JEDEC must agree.
            for name, mc, low, inverse, registered in itertools.product(names, range(8), (0, 1), (0, 1), (False, True)):
                if registered and name.endswith('s'):
                    continue
                work = root / f'{name}-{mc}-{low}-{inverse}-{registered}'
                work.mkdir()
                source = (f'Name test;Device {name};pin 1=clk;pin 2=a;pin 3=en;'
                          f'pin {oe}=disable;pin {last-mc}={"!" if low else ""}q;')
                source += f'q.d={"!" if inverse else ""}a;' if registered else f'q={"!" if inverse else ""}a;q.oe=en;'
                (work / 'test.pld').write_text(source)
                run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
                state, vectors = 0, []
                for clock, a, en, disable in [('C', 0, 1, 0), ('0', 1, 0, 0), ('C', 1, 1, 1),
                                              ('0', 0, 0, 0), ('C', 0, 0, 1), ('0', 1, 1, 0)]:
                    if clock == 'C':
                        state = a ^ inverse
                    shown = 'Z' if disable else 'LH'[state]
                    if not registered:
                        clock = '0'
                        shown = 'LH'[a ^ inverse] if en else 'Z'
                    vectors.append(f'{clock}{a}{en}{disable}' + shown)
                for flags in ('-l', '-fl'):
                    simulate(work, ['clk', 'a', 'en', 'disable', 'q'], vectors, flags)

            # Row permutations must preserve both combinational and
            # sequential behavior, including independent raw-Q preloads.
            work = root / f'{family}-proof'
            work.mkdir()
            for registered in (False, True):
                bits = blank()
                bits[global_bit] = int(registered)
                for mc in range(8):
                    mode(bits, mc, 3 if registered else 1, mc % 2)
                    row(bits, mc*9 + 1, 0)
                write_map(work, bits, 'left.jed')
                for mc in range(8):
                    bits[(mc*9 + 1)*width:(mc*9 + 2)*width] = [0] * width
                    row(bits, mc*9 + 8, 0)
                write_map(work, bits, 'right.jed')
                args = ['--sequential'] if registered else []
                assert 'Equivalent:' in run('jedcompare', [*args, 'left.jed', 'right.jed'], work)
                if registered:
                    listing = run('jedcompare', ['--list-state', 'left.jed'], work)
                    states = re.findall(r'^(R\d+)=0$', listing, re.M)
                    assert set(states) == {f'R{last-mc}' for mc in range(8)}, listing
                    preload = ','.join(s + '=init_' + s for s in states)
                    proof = run('jedcompare', [*args, '--preload-left', preload, '--preload-right', preload,
                                               'left.jed', 'right.jed'], work)
                    assert '256 initial assignments' in proof, proof
                    run('jedcompare', [*args, '--preload-left', f'R{last}=0', '--preload-right', f'R{last}=1',
                                       'left.jed', 'left.jed'], work, 1)
                bits[polarity] ^= 1
                write_map(work, bits, 'right.jed')
                assert 'Not equivalent' in run('jedcompare', [*args, 'left.jed', 'right.jed'], work, 1)
            bits[global_bit] = 0
            write_map(work, bits)
            assert 'requires the clock/enable configuration' in run('csim', ['-f', 'test'], work, 1)
            bits[global_bit] = 1
            write_map(work, bits, qp=pins + 1)
            assert f'QP{pins + 1}' in run('jedcompare', ['-d', names[0], 'test.jed', 'test.jed'], work, 2)
            write_map(work, bits[:-1])
            assert 'fuses' in run('csim', ['-f', names[0], 'test'], work, 1)
    print(f'PASS: {checks} PLC16V8/PLC20V8 simulation and equivalence checks')


if __name__ == '__main__':
    main()
