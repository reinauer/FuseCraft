#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20G10 mode selectors, package routing and register feedback."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


# Cypress 1994 Programmable Logic Data Book, pp. 2-39 through 2-45.
# Map DIP pins to the three distinct 28-pin packages.
PACKAGES = {
    'p20g10': tuple(range(25)),
    'p20g10lcc': (0, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
                  16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28),
    'p20g10slcc': (0, 1, 2, 3, 4, 6, 7, 9, 10, 12, 13, 14, 15,
                   16, 17, 18, 20, 21, 22, 23, 24, 25, 26, 27, 28),
    'p20g10mlcc': (0, 1, 2, 3, 5, 6, 7, 8, 9, 10, 12, 13, 14,
                   15, 16, 17, 19, 20, 21, 22, 23, 24, 26, 27, 28),
}
INPUTS = {p: (p - 1) * 4 for p in range(1, 12)} | {13: 42}


def mode(bits, cell, value):
    bits[3960 + 3*cell:3963 + 3*cell] = [(value >> i) & 1 for i in range(3)]


def row(bits, term, *columns):
    bits[term*44:(term + 1)*44] = [1] * 44
    for column in columns:
        bits[term*44 + column] = 0


def blank():
    bits = [0] * 3990
    for cell in range(10):
        mode(bits, cell, 3)  # combinational, positive, false OE term
    return bits


def write_map(path, bits, pins=24):
    path.write_text(f'\x02raw*QF{len(bits)}*QP{pins}*L0 ' +
                    ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal20g10-') as tmp:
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

        # All eight modes in every cell/package. The observer reads fixed
        # Q-bar in register mode, or the pad in combinational mode. An
        # disabled registered output must still feed back Q-bar.
        for (device, pins), cell, config in itertools.product(PACKAGES.items(), range(10), range(8)):
            work = root / f'{device}-{cell}-{config}'
            work.mkdir()
            observer = (cell + 1) % 10
            bits = blank()
            mode(bits, cell, config)
            row(bits, cell*9 + 1, 4)
            row(bits, cell*9 + 2, 8, 13)  # P2 OR (P3 AND !P4)
            row(bits, cell*9, 16)  # P5 output enable
            row(bits, observer*9)  # observer always enabled
            row(bits, observer*9 + 1, cell*4 + 2)
            write_map(work / 'test.jed', bits, pins[-1])
            state = previous = 0
            positive, registered, pin_oe = config & 1, not (config & 2), bool(config & 4)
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
                    shown = 'LH'[value] if enabled else 'Z' if registered else str(external)
                    feedback = 1-state if registered else value if enabled else external
                    vectors.append(''.join(map(str, (clock, a, b, c, enable, disable))) + shown + 'LH'[feedback])
            order = ['P' + str(pins[p]) for p in (1, 2, 3, 4, 5, 13, 23-cell, 23-observer)]
            simulate(work, device, order, vectors)

        # Every data row and dedicated input, in both literal senses.
        # Contradictory rows stay false and disconnected rows are true.
        work = root / 'rows'
        work.mkdir()
        for cell, term, (pin, column), inverse in itertools.product(range(10), range(1, 9), INPUTS.items(), (0, 1)):
            bits = blank()
            row(bits, cell*9)
            row(bits, cell*9 + term, column + inverse)
            write_map(work / 'test.jed', bits)
            simulate(work, 'p20g10', [f'P{pin}', f'P{23-cell}'],
                     [str(a) + 'LH'[a ^ inverse] for a in (0, 1, 0)])
        for literals, value in (((), 1), ((4, 5), 0)):
            bits = blank()
            row(bits, 0)
            row(bits, 1, *literals)
            write_map(work / 'test.jed', bits)
            simulate(work, 'p20g10', ['P23'], ['LH'[value]])

        # Compile every physical macrocell with both output polarities.
        # Include the startup vector before any edge and both OE values.
        for (device, pins), cell, low, registered in itertools.product(PACKAGES.items(), range(10), (0, 1), (False, True)):
            work = root / f'compiled-{device}-{cell}-{low}-{registered}'
            work.mkdir()
            source = (f'Name test;Device {device};pin {pins[1]}=clk;pin {pins[2]}=a;'
                      f'pin {pins[3]}=en;pin {pins[13]}=disable;pin {pins[23-cell]}={"!" if low else ""}q;')
            source += 'q.d=a;' if registered else 'q=a;q.oe=en;'
            (work / 'test.pld').write_text(source)
            run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
            state, vectors = 0, []
            for clock, a, enable, disable in [('0',0,1,0),('C',1,1,0),('0',0,0,0),
                                              ('C',0,1,1),('0',1,0,0),('C',1,1,0)]:
                if clock == 'C':
                    state = a
                value = ('Z' if disable else 'LH'[state]) if registered else ('LH'[a] if enable else 'Z')
                vectors.append(f'{clock}{a}{enable}{disable}' + value)
            for flags in ('-l', '-fl'):
                simulate(work, device, ['clk','a','en','disable','q'], vectors, flags)

        # Preserve row permutations, startup and arbitrary independent
        # preloads. A changed polarity or initial state is distinguishable.
        work = root / 'proof'
        work.mkdir()
        for registered, pin_oe in itertools.product((False, True), (False, True)):
            bits = blank()
            for cell in range(10):
                mode(bits, cell, cell % 2 + 2 * (not registered) + 4 * pin_oe)
                row(bits, cell*9)
                row(bits, cell*9 + 1, 4)
            write_map(work / 'left.jed', bits)
            for cell in range(10):
                bits[(cell*9 + 1)*44:(cell*9 + 2)*44] = [0] * 44
                row(bits, cell*9 + 8, 4)
            write_map(work / 'right.jed', bits)
            args = ['-d', 'p20g10', '-u', library, *(['--sequential'] if registered else [])]
            assert 'Equivalent:' in run('jedcompare', [*args,'left.jed','right.jed'], work)
            if registered:
                listing = run('jedcompare', ['-d','p20g10','-u',library,'--list-state','left.jed'], work)
                states = re.findall(r'^(R\d+)=0$', listing, re.M)
                assert set(states) == {f'R{23-cell}' for cell in range(10)}, listing
                preload = ','.join(s + '=init_' + s for s in states)
                proof = run('jedcompare', [*args,'--max-states','32768','--preload-left',preload,
                                           '--preload-right',preload,'left.jed','right.jed'], work)
                assert '1024 initial assignments' in proof, proof
                assert 'Step 0:' in run('jedcompare', [*args,'--preload-left','R23=0',
                           '--preload-right','R23=1','left.jed','left.jed'], work, 1)
            bits[3960] ^= 1
            write_map(work / 'right.jed', bits)
            assert 'Not equivalent' in run('jedcompare', [*args,'left.jed','right.jed'], work, 1)
        write_map(work / 'test.jed', bits)
        assert 'require a device name' in run('csim', ['-f','-u',library,'test'], work, 1)
        write_map(work / 'test.jed', bits, 28)
        assert 'QP28' in run('jedcompare', ['-d','p20g10','-u',library,'test.jed','test.jed'], work, 2)
        write_map(work / 'test.jed', bits[:-1])
        assert 'fuses' in run('csim', ['-f','-u',library,'p20g10','test'], work, 1)
    print(f'PASS: {checks} PAL20G10 simulation and equivalence checks')


if __name__ == '__main__':
    main()
