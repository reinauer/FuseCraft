#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20RP array, polarity, feedback and initial-state regressions."""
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
    with tempfile.TemporaryDirectory(prefix='pal20rp-jedec-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=120)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(work, order, vectors, name=None, flags='-fl', negative=True):
            header = 'ORDER:' + ','.join(map(str, order)) + ';\nVECTORS:\n'
            si = work / 'test.si'
            si.write_text(header + '\n'.join(vectors) + '\n')
            args = [flags, '-u', library, *([name] if name else []), 'test']
            text = run('csim', args, work)
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
            if negative:
                wrong = vectors.copy()
                assert wrong[-1][-1] in 'LH'
                wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
                si.write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', args, work, 1)

        # AMD Programmable Logic Handbook/Data Book (1988), pp.5-298 and
        # 5-300 through 5-303: enhanced parts have ten outputs, eight data
        # terms per cell, extra OE rows for combinational cells, and a
        # polarity XOR before D. The older eight-output catalog interfaces
        # use eight rows per cell, including OE, and post-register polarity.
        variants = [(n, enhanced, lcc) for enhanced in (False, True)
                    for n in ((4, 6, 8, 10) if enhanced else (4, 6, 8))
                    for lcc in (False, True)]
        for registers, enhanced, lcc in variants:
            name = f'p20rp{registers}' + ('a' if enhanced else '') + ('lcc' if lcc else '')
            work = root / name
            work.mkdir()
            physical = lambda p: DIP24_TO_LCC[p] if lcc else p
            count = 10 if enhanced else 8
            outputs = list(range(23 if enhanced else 22, 13 if enhanced else 14, -1))
            columns = [p for pair in zip(range(2, 12), range(23, 13, -1)) for p in pair]
            registered = set(range((count-registers)//2, (count+registers)//2))
            starts, cursor = [], 0
            for mc in range(count):
                starts.append(cursor)
                cursor += 8 + int(enhanced and mc not in registered)
            array_fuses = cursor*40
            pins = 28 if lcc else 24
            order = ['P'+str(physical(p)) for p in [1, 13, 2, *outputs]]

            def row(bits, index, *literals):
                bits[index*40:(index+1)*40] = [1]*40
                for literal in literals:
                    bits[index*40+literal] = 0

            def blank(phase=0):
                bits = [0]*array_fuses + [(mc+phase)%2 for mc in range(count)]
                for mc in range(count):
                    if mc not in registered:
                        row(bits, starts[mc])
                return bits

            def write_map(bits, file='test.jed', device=name, qp=pins):
                title = f'Device {device}\n' if device else 'raw\n'
                (work / file).write_text(f'\x02{title}*QF{len(bits)}*QP{qp}*L0 ' +
                                        ''.join(map(str, bits)) + '*\x030000\n')

            def data_row(mc):
                return starts[mc] + int(mc not in registered)

            # Every data/OE row in both literal and output polarities.
            for mc, phase, inverse in itertools.product(range(count), (0, 1), (0, 1)):
                end = starts[mc+1] if mc+1 < count else cursor
                for index in range(starts[mc], end):
                    bits = blank(phase)
                    row(bits, index, inverse)
                    write_map(bits)
                    is_enable = mc not in registered and index == starts[mc]
                    vectors = []
                    for oe, a in itertools.product((0, 1, 0), (0, 1, 0)):
                        shown = ''.join('Z' if (cell in registered and oe) or
                                        (cell == mc and is_enable and not (a ^ inverse)) else
                                        'LH'[1 ^ bits[array_fuses+cell] ^
                                             ((a ^ inverse) if cell == mc and not is_enable else 0)]
                                        for cell in range(count))
                        vectors.append(f'C{oe}{a}'+shown)
                    simulate(work, order, vectors, negative=vectors[-1][-1] in 'LH')

            # Every dedicated input literal drives all cells at once.
            for pin in columns:
                if pin in outputs:
                    continue
                for phase, inverse in itertools.product((0, 1), repeat=2):
                    bits = blank(phase)
                    for mc in range(count):
                        row(bits, data_row(mc), 2*columns.index(pin)+inverse)
                    write_map(bits)
                    vectors = ['C0'+str(a)+''.join('LH'[1 ^ bits[array_fuses+mc] ^ a ^ inverse]
                                                  for mc in range(count)) for a in (0, 1, 0)]
                    pins_order = ['P'+str(physical(p)) for p in [1, 13, pin, *outputs]]
                    simulate(work, pins_order, vectors)

            # Registered feedback sees the polarity-adjusted state even
            # with OE disabled. Combinational feedback sees the physical
            # pad, including an external driver while its OE term is false.
            for source, phase, inverse in itertools.product(range(count), (0, 1), (0, 1)):
                dest = (source+1)%count
                bits = blank(phase)
                row(bits, data_row(source), 0)
                row(bits, data_row(dest), 2*columns.index(outputs[source])+inverse)
                if source not in registered:
                    row(bits, starts[source], 4)
                write_map(bits)
                state = [0]*count
                vectors = []
                steps = [('C', 0, 1, 0, 0)]*2
                steps += [(clk, a, en, oe, external)
                          for a, en, oe, external in itertools.product((0, 1), repeat=4)
                          for clk in ('0', 'C', '0')]
                for step, (clk, a, en, oe, external) in enumerate(steps):
                    def output(mc, sums):
                        if mc in registered:
                            return 1 ^ state[mc] ^ (0 if enhanced else bits[array_fuses+mc])
                        return 1 ^ bits[array_fuses+mc] ^ sums[mc]

                    def values():
                        v = [0]*count
                        v[source] = a
                        feedback = (output(source, v) if source in registered or en else external)
                        v[dest] = feedback ^ inverse
                        return v

                    v = values()
                    if clk == 'C':
                        for cell in registered:
                            state[cell] = v[cell] ^ (bits[array_fuses+cell] if enhanced else 0)
                    v = values()
                    shown = []
                    for cell in range(count):
                        if cell in registered and oe:
                            shown.append('Z')
                        elif cell == source and cell not in registered and not en:
                            shown.append(str(external))
                        elif not enhanced and step == 0 and cell == dest and source in registered and dest in registered:
                            shown.append('X')
                        else:
                            shown.append('LH'[output(cell, v)])
                    vectors.append(f'{clk}{oe}{a}{en}'+''.join(shown))
                pins_order = ['P'+str(physical(p)) for p in [1, 13, 2, 3, *outputs]]
                simulate(work, pins_order, vectors, negative=vectors[-1][-1] in 'LH')

            # Startup and preloads use raw physical register state. Moving
            # a product term must preserve behavior for arbitrary seeds;
            # changing polarity or one initial state must be observable.
            bits = blank()
            right = blank()
            for mc in range(count):
                row(bits, data_row(mc), 0)
                row(right, data_row(mc)+1, 0)
            write_map(bits, 'left.jed')
            write_map(right, 'right.jed')
            listing = run('jedcompare', ['--list-state', 'left.jed'], work)
            states = re.findall(r'^(R\d+)=([01X])$', listing, re.M)
            assert set(states) == {(f'R{physical(outputs[mc])}', '0' if enhanced else 'X')
                                   for mc in registered}, listing
            args = ['--sequential', '--max-states', '32768']
            run('jedcompare', [*args, 'left.jed', 'right.jed'], work, 0 if enhanced else 2)
            seed = ','.join(s+'=seed'+s for s, value in states)
            args += ['--preload-left', seed, '--preload-right', seed]
            run('jedcompare', [*args, 'left.jed', 'right.jed'], work)
            right[array_fuses+count//2] ^= 1
            write_map(right, 'right.jed')
            run('jedcompare', [*args, 'left.jed', 'right.jed'], work, 1)
            zero = ','.join(s+'=0' for s, value in states)
            one = ','.join(s+'=1' for s, value in states)
            text = run('jedcompare', ['--sequential', '--preload-left', zero,
                       '--preload-right', one, 'left.jed', 'left.jed'], work, 1)
            assert 'Step 0:' in text, text

            # Exact names are required; array sizes and package counts
            # are not enough to select a fixed register allocation.
            write_map(bits, device=None)
            vectors = ['C00'+''.join('LH'[1 ^ bits[array_fuses+mc]] for mc in range(count))]
            simulate(work, order, vectors, name=name)
            assert 'require a device name' in run('csim', ['-fl', 'test'], work, 1)
            write_map(bits, qp=pins+1)
            assert f'QP{pins+1}' in run('jedcompare', ['test.jed', 'test.jed'], work, 2)
            write_map(bits[:-1])
            assert f'has {len(bits)-1} fuses' in run('csim', ['-fl', name, 'test'], work, 1)

            # Compile every output in both declaration/equation polarities.
            for mc, low, inverse in itertools.product(range(count), (0, 1), (0, 1)):
                source = (f'Name test;Device {name};pin {physical(1)}=clk;'
                          f'pin {physical(13)}=disable;pin {physical(2)}=a;'
                          f'pin {physical(outputs[mc])}={"!" if low else ""}q;'
                          f'q{".d" if mc in registered else ""}={"!" if inverse else ""}a;')
                (work / 'test.pld').write_text(source.replace(';', ';\n'))
                run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                state = 0
                vectors = []
                for clk, a, oe in [('C', 0, 0), ('0', 1, 0), ('C', 1, 0),
                                   ('0', 0, 1), ('C', 0, 1), ('0', 1, 0), ('C', 0, 0)]:
                    if clk == 'C':
                        state = a ^ inverse
                    value = state if mc in registered else a ^ inverse
                    vectors.append(f'{clk}{oe}{a}'+('Z' if mc in registered and oe else 'LH'[value]))
                for flags in ('-l', '-fl'):
                    simulate(work, ['clk', 'disable', 'a', 'q'], vectors, flags=flags)
                (work / 'test.pld').unlink()
                (work / 'test.abs').unlink()
    print(f'PASS: {checks} PAL20RP array, polarity, feedback and state checks')


if __name__ == '__main__':
    main()
