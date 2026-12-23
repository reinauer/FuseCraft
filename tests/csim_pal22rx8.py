#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL22RX8 XOR macrocells, global controls and physical feedback."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC

# AMD PAL Device Data Book (1988), pp. 5-87 through 5-94.
# Every cell has OE, one XOR term, eight OR terms and a register bypass.
COLUMNS = [2, 23, 3, 22, 4, 21, 5, 20, 6, 19, 7, 18, 8, 17,
           9, 16, 10, 15, 11, 14, 1, 13]
OUTPUTS = list(range(22, 14, -1))


def row(bits, index, *literals):
    bits[index*44:(index+1)*44] = [1]*44
    for literal in literals:
        bits[index*44+literal] = 0


def blank(registered):
    bits = [0]*3608 + [int(i not in registered) for i in range(8)]
    for mc in range(8):
        row(bits, mc*10)
    return bits


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal22rx8-') as tmp:
        root = Path(tmp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(work, order, vectors, flags='-fl', directives=''):
            header = directives + 'ORDER:' + ','.join(map(str, order)) + ';\nVECTORS:\n'
            si = work / 'test.si'
            si.write_text(header + '\n'.join(vectors) + '\n')
            args = [flags, '-u', library, 'test']
            text = run('csim', args, work)
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
            wrong = vectors.copy()
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
            si.write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', args, work, 1)

        for lcc in (False, True):
            physical = lambda p: DIP24_TO_LCC[p] if lcc else p
            pins = 28 if lcc else 24
            name = 'p22rx8' + ('lcc' if lcc else '')
            work = root / name
            work.mkdir()

            def write_map(bits, file='test.jed'):
                (work / file).write_text(f'\x02raw*QF{len(bits)}*QP{pins}*L0 ' +
                                        ''.join(map(str, bits)) + '*\x030000\n')

            def order(*numbers):
                return ['P'+str(physical(p)) for p in numbers]

            for registered in (set(), set(range(8))):
                # All eighty cell rows and both literals. Exercise OE as a
                # control, and the XOR term separately from the OR terms.
                for index, inverse in itertools.product(range(80), (0, 1)):
                    mc, term = divmod(index, 10)
                    bits = blank(registered)
                    row(bits, index, inverse)
                    write_map(bits)
                    vectors = []
                    for a in (0, 1, 0):
                        values = ''.join('Z' if i == mc and term == 0 and not (a ^ inverse)
                                         else 'LH'[1 ^ ((a ^ inverse) if i == mc and term else 0)]
                                         for i in range(8))
                        vectors.append(('C' if registered else '') + str(a) + values)
                    simulate(work, order(*([1] if registered else []), 2, *OUTPUTS), vectors)

                # XOR and OR operands both true must cancel. Each dedicated
                # input reaches every output, including the clock as data.
                for pin, inverse in itertools.product([p for p in COLUMNS if p not in OUTPUTS], (0, 1)):
                    bits = blank(registered)
                    for mc in range(8):
                        row(bits, mc*10+1, 2*COLUMNS.index(pin)+inverse)
                        row(bits, mc*10+2, 4)  # pin 3
                    write_map(bits)
                    if pin == 1 and registered:
                        # C settles the array with the clock low before its edge.
                        simulate(work, order(1, 3, *OUTPUTS),
                                 ['C'+str(b)+'LH'[1 ^ inverse ^ b]*8 for b in (0, 1, 0)])
                    elif pin == 3:
                        simulate(work, order(*([1] if registered else []), 3, *OUTPUTS),
                                 [('C' if registered else '')+str(a)+'LH'[1 ^ inverse]*8 for a in (0, 1, 0)])
                    else:
                        simulate(work, order(*([1] if registered else []), pin, 3, *OUTPUTS),
                                 [('C' if registered else '')+f'{a}{b}'+'LH'[1 ^ a ^ inverse ^ b]*8
                                  for a, b in itertools.product((0, 1, 0), repeat=2)])

            # XOR groups preserve the last physical OR row even when all
            # its fuses make it false, so fault addresses remain meaningful.
            bits = blank(set())
            write_map(bits)
            for mc, term in itertools.product(range(8), (1, 9)):
                simulate(work, order(OUTPUTS[mc]), ['L'],
                         directives=f'STUCKH {44*(mc*10+term)};\n')

            # Combinational comparison shares the XOR interpretation.
            for mc in range(8):
                row(bits, mc*10+1, 0)
                row(bits, mc*10+2, 4)
            write_map(bits)
            moved = bits.copy()
            for mc in range(8):
                a, b = (mc*10+2)*44, (mc*10+9)*44
                moved[b:b+44], moved[a:a+44] = moved[a:a+44], moved[b:b+44]
            write_map(moved, 'moved.jed')
            assert 'Equivalent:' in run('jedcompare', ['test.jed', 'moved.jed'], work)
            row(moved, 1)
            write_map(moved, 'changed.jed')
            assert 'Not equivalent' in run('jedcompare', ['test.jed', 'changed.jed'], work, 1)

            # Every combination of bypass bits is decoded independently.
            for mask in range(256):
                registered = {mc for mc in range(8) if mask & (1 << mc)}
                bits = blank(registered)
                for mc in range(8):
                    row(bits, mc*10+2, 0)
                write_map(bits)
                vectors = ['00'+'H'*8, '01'+''.join('H' if i in registered else 'L' for i in range(8)),
                           'C1'+'L'*8, '00'+''.join('L' if i in registered else 'H' for i in range(8))]
                simulate(work, order(1, 2, *OUTPUTS), vectors)

            # Global AP/AR act asynchronously on raw Q, regardless of the
            # XOR term or OE. Bypassed outputs ignore the register controls.
            for registered, invert in itertools.product((set(range(8)), {0, 2, 4, 6}), (0, 1)):
                bits = blank(registered)
                for mc in range(8):
                    row(bits, mc*10, 8)  # OE=pin4
                    row(bits, mc*10+2, 0)
                    if invert:
                        row(bits, mc*10+1)
                row(bits, 80, 16)  # AP=pin6
                row(bits, 81, 12)  # AR=pin5
                write_map(bits)
                states = [0]*8
                vectors = []
                events = [('0',0,1,0,0), ('C',1,1,0,0), ('0',0,1,0,1),
                          ('0',1,0,1,0), ('0',0,1,0,0), ('C',1,1,0,0),
                          ('0',0,1,1,0), ('0',1,1,0,1)]
                for clk, a, en, ar, ap in events:
                    for mc in registered:
                        if ar: states[mc] = 0
                        elif ap: states[mc] = 1
                        elif clk == 'C': states[mc] = a ^ invert
                    values = ''.join('Z' if not en else 'LH'[1 ^ (states[i] if i in registered else a ^ invert)]
                                     for i in range(8))
                    vectors.append(f'{clk}{a}{en}{ar}{ap}'+values)
                simulate(work, order(1, 2, 4, 5, 6, *OUTPUTS), vectors)

            # Dedicated output feedback and disabled external pad feedback
            # both enter the XOR operand. Mixed-mode cells settle correctly.
            for source, source_reg, dest_reg in itertools.product(range(8), (False, True), (False, True)):
                dest = (source+1) % 8
                registered = ({source} if source_reg else set()) | ({dest} if dest_reg else set())
                bits = blank(registered)
                row(bits, source*10, 8)  # OE=pin4
                row(bits, source*10+2, 0)
                row(bits, dest*10+1, 2*COLUMNS.index(OUTPUTS[source]))
                row(bits, dest*10+2, 4)  # XOR with pin3
                write_map(bits)
                states = [0]*8
                vectors = []
                for a, b, en, external in itertools.product((0, 1), repeat=4):
                    for clk in ('0', 'C', '0'):
                        feedback = 1 ^ states[source] if source_reg else (1 ^ a if en else external)
                        data = feedback ^ b
                        if clk == 'C':
                            if dest_reg: states[dest] = data
                            if source_reg: states[source] = a
                        feedback = 1 ^ states[source] if source_reg else (1 ^ a if en else external)
                        source_pad = 'Z' if source_reg and not en else str(external) if not en else 'LH'[1 ^ (states[source] if source_reg else a)]
                        dest_pad = 'LH'[1 ^ (states[dest] if dest_reg else feedback ^ b)]
                        vectors.append(f'{clk}{a}{b}{en}{source_pad}{dest_pad}')
                simulate(work, order(1, 2, 3, 4, OUTPUTS[source], OUTPUTS[dest]), vectors)

            # A single XOR feedback term implements a T flip-flop, while
            # J/K is synthesized with two OR terms. No special FF encoding.
            for kind in ('t', 'jk'):
                bits = blank(set(range(8)))
                for mc, pin in enumerate(OUTPUTS):
                    feedback = 2*COLUMNS.index(pin)
                    if kind == 't':
                        row(bits, mc*10+1, feedback)
                        row(bits, mc*10+2, 1)  # Q-bar XOR !T = Q XOR T
                    else:
                        row(bits, mc*10+2, 0, feedback)
                        row(bits, mc*10+3, 5, feedback+1)
                write_map(bits)
                state = 0
                vectors = []
                for a, b in [(0,0),(1,0),(1,1),(1,1),(0,1),(0,0),(1,0)]:
                    state = state ^ a if kind == 't' else (a if not state else 1-b)
                    vectors.append(f'C{a}{b}'+'LH'[1 ^ state]*8)
                simulate(work, order(1, 2, 3, *OUTPUTS), vectors)
                listing = run('jedcompare', ['--list-state', 'test.jed'], work)
                states = re.findall(r'^(R\d+)=0$', listing, re.M)
                assert len(states) == 8, listing
                seed = ','.join(s+'='+s for s in states)
                args = ['--sequential', '--max-states', '100000', '--preload-left', seed, '--preload-right', seed]
                assert 'Equivalent:' in run('jedcompare', [*args, 'test.jed', 'test.jed'], work)
                moved = bits.copy()
                for mc in range(8):
                    a, b = (mc*10+2)*44, (mc*10+9)*44
                    moved[b:b+44], moved[a:a+44] = moved[a:a+44], moved[b:b+44]
                write_map(moved, 'moved.jed')
                assert 'Equivalent:' in run('jedcompare', [*args, 'test.jed', 'moved.jed'], work)
                row(moved, 1)  # replace the first XOR operand with true
                write_map(moved, 'changed.jed')
                assert 'Not equivalent' in run('jedcompare', ['--sequential', 'test.jed', 'changed.jed'], work, 1)

            # Compiled equations preserve both logical output polarities,
            # asynchronous controls and all eight package outputs.
            for mc, registered, low in itertools.product(range(8), (False, True), (False, True)):
                text = (f'Name test; Device {name}; pin {physical(1)}=clk; pin {physical(2)}=a; '
                        f'pin {physical(3)}=b; pin {physical(4)}=en; pin {physical(5)}=ar; '
                        f'pin {physical(6)}=ap; pin {physical(OUTPUTS[mc])}={"!" if low else ""}q; '
                        f'q{".d" if registered else ""}=a $ b; q.oe=en;')
                if registered:
                    text += 'q.ar=ar; q.ap=ap;'
                (work / 'test.pld').write_text(text)
                run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                vectors = []
                state = 0
                for clk, a, b, en, ar, ap in [('0',0,0,1,0,0), ('C',1,0,1,0,0), ('0',0,1,1,0,0),
                                               ('C',1,1,1,0,0), ('0',0,0,1,1,0), ('0',1,1,1,0,1),
                                               ('C',1,0,0,0,0), ('0',0,0,1,0,0)]:
                    if ar: state = 0
                    elif ap: state = 1
                    elif clk == 'C': state = a ^ b ^ (1-low)
                    q = 'Z' if not en else 'LH'[(1 ^ low ^ state) if registered else (a ^ b)]
                    vectors.append(f'{clk}{a}{b}{en}{ar}{ap}{q}')
                for flags in ('-l', '-fl'):
                    simulate(work, ['clk','a','b','en','ar','ap','q'], vectors, flags)
                (work / 'test.pld').unlink()
    print(f'PASS: {checks} PAL22RX8 array, control, feedback and equivalence checks')


if __name__ == '__main__':
    main()
