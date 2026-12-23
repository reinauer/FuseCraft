#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Fixed PAL arrays and cells, independently encoded from hardware diagrams."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


# TI Programmable Logic Data Book (1988), pages 2-3 through 2-22.
# AMD PAL Device Handbook (1993), pages 2-6 and 2-168, supplies the
# alternate package maps. AMD's 1984 handbook, page 2-14, specifies H8.
# Columns and pin maps are independent of the library and its compiler.
DIP24_TO_LCC = (0, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13,
                14, 16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28)
DIP20_TO_ALCC = (0, 24, 25, 26, 27, 28, 2, 3, 4, 5, 15,
                 7, 8, 10, 12, 14, 16, 18, 20, 22, 1)
DIP24_TO_MLCC = (0, 1, 2, 3, 4, 6, 7, 9, 10, 12, 13, 14,
                 15, 16, 17, 18, 20, 21, 22, 23, 24, 25, 26, 27, 28)


def geometry(size, registers, package):
    if size == 16:
        columns = [p for pair in zip(range(2, 10), range(19, 11, -1)) for p in pair]
        outputs, clock, enable, pins = list(range(19, 11, -1)), 1, 11, 20
        if not registers:
            columns[1], columns[-1] = 1, 11
    else:
        columns = [p for pair in zip(range(2, 12), range(23, 13, -1)) for p in pair]
        outputs, clock, enable, pins = list(range(22, 14, -1)), 1, 13, 24
        if not registers:
            columns[1], columns[3], columns[-3], columns[-1] = 1, 23, 14, 13
    if package:
        mapping = {'lcc': DIP24_TO_LCC, 'alcc': DIP20_TO_ALCC, 'mlcc': DIP24_TO_MLCC}[package]
        columns = [mapping[p] for p in columns]
        outputs = [mapping[p] for p in outputs]
        clock, enable, pins = mapping[clock], mapping[enable], 28
    registered = set(range((8 - registers) // 2, (8 + registers) // 2))
    return columns, outputs, clock, enable, pins, registered


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fixed-pal-') as tmp:
        root = Path(tmp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(work, device, order, vectors, flags='-fl', negative=True):
            header = 'ORDER:' + ','.join(map(str, order)) + ';\nVECTORS:\n'
            si = work / 'test.si'
            si.write_text(header + '\n'.join(vectors) + '\n')
            text = run('csim', [flags, '-u', library, device, 'test'], work)
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
            if negative:
                wrong = vectors.copy()
                assert wrong[-1][-1] in 'LH'
                wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
                si.write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', [flags, '-u', library, device, 'test'], work, 1)
            return text

        variants = [(size, registers, False) for size, registers in itertools.product((16, 20), (0, 4, 6, 8))]
        variants.append((16, 0, True))
        for size, registers, positive in variants:
            packages = ('',) if positive else ('', 'alcc') if size == 16 else ('', 'lcc', 'mlcc')
            for package in packages:
                name = f'p{size}' + (f'r{registers}' if registers else 'h8' if positive else 'l8') + package
                columns, outputs, clock, enable, pins, registered = geometry(size, registers, package)
                output_invert = int(not positive)
                width = size * 2
                work = root / name
                work.mkdir()

                def row(bits, index, *literals):
                    first = index * width
                    bits[first:first + width] = [1] * width
                    for literal in literals:
                        bits[first + literal] = 0

                def blank():
                    bits = [0] * (width * 64)
                    for mc in range(8):
                        if mc not in registered:
                            row(bits, 8 * mc)  # all combinational drivers enabled
                    return bits

                def write_map(bits, file='test.jed', heading=True, qp=None):
                    title = f'Device {name}\n' if heading else 'raw\n'
                    (work / file).write_text(f'\x02{title}*QF{len(bits)}*QP{pins if qp is None else qp}*L0 ' +
                                             ''.join(map(str, bits)) + '*\x030000\n')

                def data_row(mc):
                    return 8 * mc + int(mc not in registered)

                # Every physical row, including the eighth data term of
                # registered cells and the OE term of combinational cells.
                for index in range(64):
                    mc, term = divmod(index, 8)
                    inverse = index % 2
                    bits = blank()
                    row(bits, index, inverse)  # first input pair, either polarity
                    write_map(bits)
                    vectors = []
                    state = [0] * 8
                    steps = [('C', a, oe) for oe in (0, 1, 0) for a in (0, 1, 0)]
                    for clk, a, oe in steps:
                        values = [0] * 8
                        is_enable = mc not in registered and term == 0
                        if not is_enable:
                            values[mc] = a ^ inverse
                        if registers and clk == 'C':
                            state = values.copy()
                        shown = ''.join('Z' if (i in registered and oe) or
                                        (i == mc and is_enable and not (a ^ inverse)) else
                                        'LH'[output_invert ^ (state[i] if i in registered else values[i])]
                                        for i in range(8))
                        prefix = f'{clk}{oe}' if registers else ''
                        vectors.append(prefix + str(a) + shown)
                    order = ([clock, enable] if registers else []) + [columns[0], *outputs]
                    # The last output can be disabled for its OE-row test.
                    simulate(work, name, ['P' + str(p) for p in order], vectors,
                             negative=vectors[-1][-1] in 'LH')

                # Every dedicated input and literal polarity, driving all
                # cells at once. Clock/enable pins become array inputs on L8.
                for pair, pin in enumerate(columns):
                    if pin in outputs:
                        continue
                    for inverse in (0, 1):
                        bits = blank()
                        for mc in range(8):
                            row(bits, data_row(mc), 2 * pair + inverse)
                        write_map(bits)
                        vectors = [(('C0' if registers else '') + str(a) +
                                    'LH'[output_invert ^ a ^ inverse] * 8) for a in (0, 1, 0)]
                        order = ([clock, enable] if registers else []) + [pin, *outputs]
                        simulate(work, name, ['P' + str(p) for p in order], vectors)

                # Every feedback tap, before and after disabling its pin.
                # Registered feedback remains Q-bar; combinational feedback
                # sees the pad and therefore follows an external driver.
                for source in range(8):
                    if outputs[source] not in columns:
                        continue
                    dest = (source + 1) % 8
                    for inverse in (0, 1):
                        bits = blank()
                        row(bits, data_row(source), 0)
                        row(bits, data_row(dest), 2 * columns.index(outputs[source]) + inverse)
                        if source not in registered:
                            row(bits, 8 * source, 4)  # second dedicated input enables pad
                        write_map(bits)
                        state = [0] * 8
                        vectors = []
                        # Two captures settle the pipeline, then exercise
                        # held state, disabled captures and re-enabling.
                        steps = [('C', 0, 1, 0, 0), ('C', 0, 1, 0, 0)]
                        steps += [(clk, a, en, oe, external)
                                  for a, en, oe, external in itertools.product((0, 1), repeat=4)
                                  for clk in ('0', 'C', '0')]
                        for step, (clk, a, en, oe, external) in enumerate(steps):
                            def values():
                                v = [0] * 8
                                v[source] = a
                                feedback = (output_invert ^ state[source] if source in registered else
                                            output_invert ^ a if en else external)
                                v[dest] = feedback ^ inverse
                                return v
                            v = values()
                            if clk == 'C':
                                for mc in registered:
                                    state[mc] = v[mc]
                            v = values()
                            shown = []
                            for mc in range(8):
                                if mc in registered and oe:
                                    shown.append('Z')
                                elif mc == source and mc not in registered and not en:
                                    shown.append(str(external))
                                elif step == 0 and mc == dest and source in registered and dest in registered:
                                    shown.append('X')  # capture can still depend on unknown Q
                                else:
                                    shown.append('LH'[output_invert ^ (state[mc] if mc in registered else v[mc])])
                            prefix = f'{clk}{oe}' if registers else ''
                            vectors.append(prefix + f'{a}{en}' + ''.join(shown))
                        order = ([clock, enable] if registers else []) + [columns[0], columns[2], *outputs]
                        simulate(work, name, ['P' + str(p) for p in order], vectors,
                                 negative=vectors[-1][-1] in 'LH')

                # A released combinational pad also works as a pure input,
                # with no data or OE terms of its own. This includes PAL16R4
                # ALCC pin 10, whose compiler pin kind says register feedback.
                for source in range(8):
                    if source in registered or outputs[source] not in columns:
                        continue
                    dest = (source + 1) % 8
                    bits = blank()
                    bits[8 * source * width:(8 * source + 8) * width] = [0] * (8 * width)
                    row(bits, data_row(dest), 2 * columns.index(outputs[source]))
                    write_map(bits)
                    order = ([clock, enable] if registers else []) + [outputs[source], outputs[dest]]
                    vectors = [(('C0' if registers else '') + str(a) + 'LH'[a ^ output_invert])
                               for a in (0, 1, 0)]
                    simulate(work, name, ['P' + str(p) for p in order], vectors)
                    if name == 'p16r4alcc' and outputs[source] == 10:
                        # The comparator must enumerate this pad as an input,
                        # including a counterexample that changes its level.
                        write_map(bits, 'input.jed')
                        row(bits, data_row(dest), 0)
                        write_map(bits, 'other.jed')
                        preload = ','.join(f'R{outputs[mc]}=0' for mc in sorted(registered))
                        args = ['--sequential', '--preload-left', preload, '--preload-right', preload]
                        run('jedcompare', [*args, 'input.jed', 'input.jed'], work)
                        text = run('jedcompare', [*args, 'input.jed', 'other.jed'], work, 1)
                        assert 'P10=' in text, text

                # Empty products are true; contradictory products are false.
                for literals, value in (((), 1), ((0, 1), 0)):
                    bits = blank()
                    for mc in range(8):
                        row(bits, data_row(mc), *literals)
                    write_map(bits)
                    order = ([clock, enable] if registers else []) + outputs
                    vectors = [('C0' if registers else '') + 'LH'[value ^ output_invert] * 8]
                    simulate(work, name, ['P' + str(p) for p in order], vectors)

                # Named maps work independently of source files. Fuse counts
                # shared by L8/R4/R6/R8 never select a device automatically.
                bits = blank()
                row(bits, data_row(3), 0)
                write_map(bits, heading=False)
                order = ([clock, enable] if registers else []) + [columns[0], outputs[3]]
                vectors = [(('C0' if registers else '') + str(a) + 'LH'[a ^ output_invert]) for a in (0, 1, 0)]
                simulate(work, name, ['P' + str(p) for p in order], vectors, negative=False)
                assert 'require a device name' in run('csim', ['-fl', 'test'], work, 1)
                write_map(bits)
                run('csim', ['-fl', 'test'], work)
                write_map(bits, qp=pins + 1)
                text = run('jedcompare', ['-d', name, 'test.jed', 'test.jed'], work, 2)
                assert f'QP{pins + 1}' in text, text
                write_map(bits[:-1])
                text = run('csim', ['-fl', name, 'test'], work, 1)
                assert f'has {len(bits) - 1} fuses' in text, text

                # Term permutations preserve behavior; a changed literal
                # must yield a reproducible pin-level counterexample.
                bits = blank()
                for mc in range(8):
                    row(bits, data_row(mc), 0)
                write_map(bits, 'left.jed')
                right = blank()
                for mc in range(8):
                    row(right, 8 * mc + 7, 0)
                write_map(right, 'right.jed')
                args = []
                if registers:
                    listing = run('jedcompare', ['--list-state', 'left.jed'], work)
                    states = re.findall(r'^(R\d+)=X$', listing, re.M)
                    assert set(states) == {f'R{outputs[mc]}' for mc in registered}, listing
                    run('jedcompare', ['--sequential', 'left.jed', 'right.jed'], work, 2)
                    preload = ','.join(s + '=s' for s in states)
                    args = ['--sequential', '--preload-left', preload, '--preload-right', preload]
                    zero = ','.join(s + '=0' for s in states)
                    one = ','.join(s + '=1' for s in states)
                    text = run('jedcompare', ['--sequential', '--preload-left', zero,
                               '--preload-right', one, 'left.jed', 'left.jed'], work, 1)
                    assert 'Step 0:' in text, text
                run('jedcompare', [*args, 'left.jed', 'right.jed'], work)
                row(right, 8 * 3 + 7, 1)
                write_map(right, 'right.jed')
                run('jedcompare', [*args, 'left.jed', 'right.jed'], work, 1)

                # Compiler-generated ABS and JEDEC must agree for every
                # cell and both declaration/equation polarities.
                for mc, low, inverse in itertools.product(range(8), (0, 1), (0, 1)):
                    source = (f'Name test;Device {name};pin {columns[0]}=a;'
                              f'pin {outputs[mc]}={"!" if low else ""}q;')
                    if registers:
                        source += f'pin {clock}=clk;pin {enable}=oe;'
                    source += f'q{".d" if mc in registered else ""}={"!" if inverse else ""}a;'
                    (work / 'test.pld').write_text(source)
                    run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                    state = 0
                    vectors = []
                    for clk, a, oe in [('C', 0, 0), ('0', 1, 0), ('C', 1, 0),
                                       ('0', 0, 1), ('C', 0, 1), ('0', 1, 0), ('C', 0, 0)]:
                        value = a ^ inverse
                        if clk == 'C':
                            state = value
                        value = state if mc in registered else value
                        shown = 'Z' if mc in registered and oe else 'LH'[value]
                        vectors.append((f'{clk}{oe}' if registers else '') + str(a) + shown)
                    order = (['clk', 'oe'] if registers else []) + ['a', 'q']
                    for flags in ('-l', '-fl'):
                        simulate(work, name, order, vectors, flags)
                    (work / 'test.pld').unlink()
                    (work / 'test.abs').unlink()
    print(f'PASS: {checks} fixed PAL simulation and equivalence checks')


if __name__ == '__main__':
    main()
