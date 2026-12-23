#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""GAL26CV12 JEDEC geometry and muxes from the Lattice logic diagram."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

# Output pin, OE row, number of data terms (Lattice data book, 2-85).
CELLS = [(27, 1, 8), (26, 10, 8), (25, 19, 8), (24, 28, 8),
         (23, 37, 10), (22, 48, 12), (20, 61, 12), (19, 74, 10),
         (18, 85, 8), (17, 94, 8), (16, 103, 8), (15, 112, 8)]


def row(bits, number, *columns):
    bits[number * 52:(number + 1) * 52] = [1] * 52
    for column in columns:
        bits[number * 52 + column] = 0


def write_map(path, bits):
    path.write_text(f'\x02raw test*QF{len(bits)}*QP28*L0 ' +
                    ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='gal26-jed-') as tmp:
        root = Path(tmp)

        def run(tool, args, work, code=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            result = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                                    capture_output=True, text=True, timeout=30)
            assert result.returncode == code, (work.name, args, result.stdout, result.stderr)
            checks += 1
            return result.stdout + result.stderr

        def simulate(work, order, vectors):
            (work / 'test.si').write_text(f'ORDER:{order};\nVECTORS:\n' + '\n'.join(vectors) + '\n')
            run('csim', ['-fl', '-u', library, 'test'], work)
            assert len(re.findall(r'^\d{4}:', (work / 'test.so').read_text(), re.M)) == len(vectors)

        events = [('0', 0, 0, 1, 0, 0), ('C', 1, 0, 1, 0, 0),
                  ('0', 0, 0, 1, 0, 0), ('0', 0, 1, 1, 0, 0),
                  ('0', 0, 0, 1, 1, 0), ('C', 0, 0, 1, 1, 0),
                  ('0', 0, 0, 0, 0, 1), ('C', 1, 0, 0, 0, 0),
                  ('0', 0, 0, 1, 0, 0), ('C', 0, 0, 1, 0, 0)]
        for mc, (pin, start, terms) in enumerate(CELLS):
            other, other_row, _ = CELLS[(mc + 1) % 12]
            for combinational, positive in itertools.product((0, 1), repeat=2):
                work = root / f'raw-{pin}-{combinational}-{positive}'
                work.mkdir()
                bits = [0] * 6432
                bits[6345:6368:2] = [1] * 12
                bits[6344 + mc * 2:6346 + mc * 2] = [positive, combinational]
                bits[6344 + ((mc + 1) % 12) * 2] = 1
                row(bits, start, 16)            # OE = pin 5
                row(bits, start + terms, 4)     # last data product = pin 2
                row(bits, 0, 8)                 # AR = pin 3
                row(bits, 121, 20)              # SP = pin 6
                row(bits, other_row)
                row(bits, other_row + 1, 6 + mc * 4)
                state, vectors = 0, []
                for clock, a, reset, enable, preset, external in events:
                    if reset:
                        state = 0
                    elif clock == 'C':
                        state = 1 if preset else a
                    physical = ((a if combinational else state) ^ (1 - positive)) if enable else external
                    feedback = physical if combinational else 1 - state
                    observed = 'LH'[physical] if enable else str(external) if combinational else 'Z'
                    vectors.append(f'{clock}{a}{reset}{enable}{preset}' + observed + 'LH'[feedback])
                for count in (6432, 6368):
                    write_map(work / 'test.jed', bits[:count])
                    simulate(work, f'P1,P2,P3,P5,P6,P{pin},P{other}', vectors)
                bad = vectors.copy()
                bad[-1] = bad[-1][:-1] + ('H' if bad[-1][-1] == 'L' else 'L')
                (work / 'test.si').write_text(f'ORDER:P1,P2,P3,P5,P6,P{pin},P{other};\nVECTORS:\n' + '\n'.join(bad) + '\n')
                assert 'user expected' in run('csim', ['-fl', '-u', library, 'test'], work, 1)
                if not combinational:
                    run('jedcompare', ['--sequential', 'test.jed', 'test.jed'], work)

            for low in (0, 1):
                work = root / f'compiled-{pin}-{low}'
                work.mkdir()
                (work / 'test.pld').write_text(f'Name test;Device g26cv12;pin 1=clk;pin 2=a;'
                    f'pin {pin}={"!" if low else ""}q;pin {other}=y;q.d=a;y=q;\n')
                run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
                (work / 'test.abs').unlink()
                simulate(work, 'clk,a,q,y', ['00LL', 'C1HH', '00HH', 'C0LL'])
                run('jedcompare', ['--sequential', 'test.jed', 'test.jed'], work)
        # A pure combinational map supports exhaustive comparison, with a
        # negative control that changes only the output XOR selection.
        work = root / 'combinational'
        work.mkdir()
        bits = [0] * 6432
        bits[6345:6368:2] = [1] * 12
        bits[6344] = 1
        row(bits, 1)
        row(bits, 2, 4)
        write_map(work / 'test.jed', bits)
        run('jedcompare', ['test.jed', 'test.jed'], work)
        bits[6344] = 0
        write_map(work / 'other.jed', bits)
        assert 'Not equivalent:' in run('jedcompare', ['test.jed', 'other.jed'], work, 1)
    print(f'PASS: {checks} GAL26CV12 decoder and equivalence checks')


if __name__ == '__main__':
    main()
