#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL18G8 output modes, independent feedback and hidden registers."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


# Cypress 1990 BiCMOS/CMOS Data Book, PLDC18G8, pp. 4-26 through 4-31.
PACKAGES = {'p18g8': tuple(range(21))}
INPUTS = {p: (p - 1) * 4 for p in range(1, 10)} | {11: 34}


def mode(bits, cell, value):
    bits[2592 + 4*cell:2596 + 4*cell] = [(value >> i) & 1 for i in range(4)]


def row(bits, term, *columns):
    bits[term*36:(term + 1)*36] = [1] * 36
    for column in columns:
        bits[term*36 + column] = 0


def blank():
    bits = [0] * 2624
    for cell in range(8):
        mode(bits, cell, 15)  # combinational, positive, false OE term
    return bits


def write_map(path, bits, pins=20):
    path.write_text(f'\x02raw*QF{len(bits)}*QP{pins}*L0 ' +
                    ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal18g8-') as tmp:
        root = Path(tmp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=120)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(work, device, order, vectors, flags='-fl'):
            header = 'ORDER:' + ','.join(map(str, order)) + ';\nVECTORS:\n'
            si = work / 'test.si'
            si.write_text(header + '\n'.join(vectors) + '\n')
            args = [flags, '-u', library, device, 'test']
            text = run('csim', args, work)
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
            wrong = vectors.copy()
            assert wrong[-1][-1] in 'LH'
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
            si.write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', args, work, 1)

        # All sixteen modes in every cell. The observer reads Q-bar or
        # the pad independently of output mode, polarity and OE.
        for (device, pins), cell, config in itertools.product(PACKAGES.items(), range(8), range(16)):
            work = root / f'{device}-{cell}-{config}'
            work.mkdir()
            observer = (cell + 1) % 8
            bits = blank()
            mode(bits, cell, config)
            row(bits, cell*9 + 1, 4)
            row(bits, cell*9 + 2, 8, 13)  # P2 OR (P3 AND !P4)
            row(bits, cell*9, 16)  # P5 output enable
            row(bits, observer*9)  # observer always enabled
            row(bits, observer*9 + 1, cell*4 + 2)
            write_map(work / 'test.jed', bits, pins[-1])
            state = previous = 0
            positive, registered, pin_oe = config & 1, not (config & 2), not (config & 4)
            vectors = []
            for a, b, c, enable, disable in itertools.product((0, 1), repeat=5):
                for clock in (0, 1, 0):
                    data = a | (b & (1-c))
                    if clock and not previous:
                        state = data
                    previous = clock
                    value = (state if registered else data) ^ (1-positive)
                    enabled = not disable if pin_oe else enable
                    external = a ^ b ^ c
                    shown = 'LH'[value] if enabled else str(external)
                    feedback = (value if enabled else external) if config & 8 else 1-state
                    vectors.append(''.join(map(str, (clock, a, b, c, enable, disable))) + shown + 'LH'[feedback])
            order = ['P' + str(pins[p]) for p in (1, 2, 3, 4, 5, 11, 19-cell, 19-observer)]
            simulate(work, device, order, vectors)

        # Every data row and dedicated input, in both literal senses.
        # Contradictory rows stay false and disconnected rows are true.
        work = root / 'rows'
        work.mkdir()
        for cell, term, (pin, column), inverse in itertools.product(range(8), range(1, 9), INPUTS.items(), (0, 1)):
            bits = blank()
            row(bits, cell*9)
            row(bits, cell*9 + term, column + inverse)
            write_map(work / 'test.jed', bits)
            simulate(work, 'p18g8', [f'P{pin}', f'P{19-cell}'],
                     [str(a) + 'LH'[a ^ inverse] for a in (0, 1, 0)])
        for literals, value in (((), 1), ((4, 5), 0)):
            bits = blank()
            row(bits, 0)
            row(bits, 1, *literals)
            write_map(work / 'test.jed', bits)
            simulate(work, 'p18g8', ['P19'], ['LH'[value]])

        # Compile every physical macrocell with both output polarities.
        # Include the startup vector before any edge and both OE values.
        for (device, pins), cell, low, registered in itertools.product(PACKAGES.items(), range(8), (0, 1), (False, True)):
            work = root / f'compiled-{device}-{cell}-{low}-{registered}'
            work.mkdir()
            source = (f'Name test;Device {device};pin {pins[1]}=clk;pin {pins[2]}=a;'
                      f'pin {pins[3]}=en;pin {pins[11]}=disable;pin {pins[19-cell]}={"!" if low else ""}q;')
            source += ('q.d=a;' if registered else 'q=a;') + 'q.oe=en;'
            (work / 'test.pld').write_text(source)
            run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
            state, vectors = 0, []
            for clock, a, enable, disable in [('0',0,1,0),('C',1,1,0),('0',0,0,0),
                                              ('C',0,1,1),('0',1,0,0),('C',1,1,0)]:
                if clock == 'C':
                    state = a
                value = 'LH'[state if registered else a] if enable else 'Z'
                vectors.append(f'{clock}{a}{enable}{disable}' + value)
            for flags in ('-l', '-fl'):
                simulate(work, device, ['clk','a','en','disable','q'], vectors, flags)

        # A hidden register remains observable through array feedback
        # while its output bypasses the register. Every initial bit is
        # independent; permutations of data rows preserve the machine.
        work = root / 'proof'
        work.mkdir()
        for registered in (False, True):
            bits = blank()
            for cell in range(8):
                mode(bits, cell, 5 if registered else 7)
                row(bits, cell*9)
                row(bits, cell*9 + 1, ((cell + 1) % 8)*4 + 2)
            write_map(work / 'left.jed', bits)
            for cell in range(8):
                bits[(cell*9 + 1)*36:(cell*9 + 2)*36] = [0] * 36
                row(bits, cell*9 + 8, ((cell + 1) % 8)*4 + 2)
            write_map(work / 'right.jed', bits)
            args = ['-d','p18g8','-u',library,'--sequential']
            assert 'Equivalent:' in run('jedcompare', [*args,'left.jed','right.jed'], work)
            listing = run('jedcompare', ['-d','p18g8','-u',library,'--list-state','left.jed'], work)
            states = re.findall(r'^(R\d+)=0$', listing, re.M)
            expected = {f'R{19-cell}' if registered else f'R{21+cell}' for cell in range(8)}
            assert set(states) == expected, listing
            preload = ','.join(s + '=init_' + s for s in states)
            proof = run('jedcompare', [*args,'--max-states','32768','--preload-left',preload,
                                       '--preload-right',preload,'left.jed','right.jed'], work)
            assert '256 initial assignments' in proof, proof
            first = 'R19' if registered else 'R21'
            assert 'Step 0:' in run('jedcompare', [*args,'--preload-left',first+'=0',
                       '--preload-right',first+'=1','left.jed','left.jed'], work, 1)
            bits[2592] ^= 1
            write_map(work / 'right.jed', bits)
            assert 'Not equivalent' in run('jedcompare', [*args,'left.jed','right.jed'], work, 1)
        # A combinational design with pad feedback needs no state model.
        bits = blank()
        row(bits, 0)
        row(bits, 1, 4)
        write_map(work / 'left.jed', bits)
        bits[36:72] = [0] * 36
        row(bits, 8, 4)
        write_map(work / 'right.jed', bits)
        assert 'Equivalent:' in run('jedcompare', ['left.jed','right.jed'], work)
        bits[2592] ^= 1
        write_map(work / 'right.jed', bits)
        assert 'Not equivalent' in run('jedcompare', ['left.jed','right.jed'], work, 1)
        # Automatic QF selection, malformed sizes and a known wrong output.
        bits = blank()
        row(bits, 0)
        row(bits, 1, 4)
        write_map(work / 'test.jed', bits)
        (work / 'test.si').write_text('ORDER:P2,P19;\nVECTORS:\n0L\n1H\n')
        run('csim', ['-f','-u',library,'test'], work)
        write_map(work / 'test.jed', bits, 24)
        assert 'QP24' in run('jedcompare', ['-d','p18g8','-u',library,'test.jed','test.jed'], work, 2)
        write_map(work / 'test.jed', bits[:-1])
        assert 'fuses' in run('csim', ['-f','-u',library,'p18g8','test'], work, 1)
    print(f'PASS: {checks} PAL18G8 simulation and equivalence checks')


if __name__ == '__main__':
    main()
