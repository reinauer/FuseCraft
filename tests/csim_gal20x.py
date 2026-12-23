#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""GAL20XV10 muxes and product rows from its manufacturer logic diagrams."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

DIP_OUTPUTS = tuple(range(23, 13, -1))
LCC_OUTPUTS = (27, 26, 25, 24, 23, 21, 20, 19, 18, 17)


def row(bits, index, *columns):
    bits[index * 40:(index + 1) * 40] = [1] * 40
    for column in columns:
        bits[index * 40 + column] = 0


def write_map(path, bits, pins):
    path.write_text(f'\x02raw*QF{len(bits)}*QP{pins}*L0 ' +
                    ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='gal20x-jed-') as temp:
        root = Path(temp)

        def run(tool, args, work, code=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            assert p.returncode == code, (work.name, args, p.stdout, p.stderr)
            checks += 1
            return p.stdout + p.stderr

        def simulate(work, order, vectors):
            (work / 'test.si').write_text(f'ORDER:{order};\nVECTORS:\n' + '\n'.join(vectors) + '\n')
            output = run('csim', ['-fl', '-u', library, 'test'], work)
            assert len(re.findall(r'^\d{4}:', output, re.M)) == len(vectors)

        for package, syn, mc, ac0, ac1, xor in itertools.product(
                (24, 28), (0, 1), range(10), (0, 1), (0, 1), (0, 1)):
            work = root / f'raw-{package}-{syn}-{mc}-{ac0}-{ac1}-{xor}'
            work.mkdir()
            outputs = DIP_OUTPUTS if package == 24 else LCC_OUTPUTS
            clock, disable = (1, 13) if package == 24 else (2, 16)
            data = (2, 3, 4, 5, 6) if package == 24 else (3, 4, 5, 6, 7)
            pin = outputs[mc]
            observer = (mc + 1) % 10
            feedback = not syn or mc not in (0, 9)
            bits = [0] * 1671
            bits[1610:1630] = [1] * 20
            bits[1600 + mc], bits[1610 + mc], bits[1620 + mc] = xor, ac0, ac1
            bits[1630] = syn
            if ac0:
                row(bits, mc * 4, 16)  # term OE = pin 6
                for n, col in enumerate((0, 4, 8), 1):
                    row(bits, mc * 4 + n, col)
            else:
                for n, col in enumerate((0, 4, 8, 12)):
                    row(bits, mc * 4 + n, col)
            row(bits, observer * 4)
            if feedback:
                row(bits, observer * 4 + 1, mc * 4 + 2)
            else:
                # In input mode the two outer feedback columns are CLK/OE.
                row(bits, observer * 4 + 1, 2)
                row(bits, observer * 4 + 2, 38)
            q, previous, vectors = 0, 0, []
            for values in itertools.product((0, 1), repeat=4):
                for enable, off in itertools.product((0, 1), repeat=2):
                    for clk in (0, 1, 0):
                        a, b, c, d = values
                        raw = (a | b | c) ^ (1 - xor) if ac0 else (a | b) ^ (c | d)
                        if clk and not previous:
                            q = raw
                        previous = clk
                        level = 1 - (raw if ac1 else q)
                        enabled = enable if ac0 else not off
                        external = a ^ b
                        observed = 'LH'[level] if enabled else str(external) if ac1 and feedback else 'Z'
                        fb = level if not ac1 or enabled else external
                        other = fb if feedback else clk | off
                        vectors.append(''.join(map(str, (clk, a, b, c, d, enable, off))) + observed + 'LH'[other])
            order = ','.join(f'P{p}' for p in (clock, *data, disable, pin, outputs[observer]))
            for count in (1671, 1631):
                write_map(work / 'test.jed', bits[:count], package)
                simulate(work, order, vectors)
            wrong = vectors.copy()
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
            (work / 'test.si').write_text(f'ORDER:{order};\nVECTORS:\n' + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', ['-fl', '-u', library, 'test'], work, 1)
            if mc == 0 and not xor:
                # AC0=0 ignores the programmable XOR bit. AC0=1 uses it.
                proof = bits.copy()
                proof[observer * 160:(observer + 1) * 160] = [0] * 160
                write_map(work / 'test.jed', proof, package)
                proof[1600] ^= 1
                write_map(work / 'other.jed', proof, package)
                args = [] if ac1 else ['--sequential']
                result = run('jedcompare', [*args, 'test.jed', 'other.jed'], work, ac0)
                assert ('Not equivalent:' if ac0 else 'Equivalent:') in result
                if not ac1:
                    listing = run('jedcompare', ['--list-state', 'test.jed'], work)
                    names = re.findall(r'^(R\d+)=[01X]$', listing, re.M)
                    assert names == [f'R{pin}'], listing
                    result = run('jedcompare', ['--sequential', '--preload-left', f'R{pin}=0',
                        '--preload-right', f'R{pin}=1', 'test.jed', 'test.jed'], work, 1)
                    assert 'Not equivalent:' in result

                if not ac0:
                    # An empty XOR half is false; never trim away the split.
                    for term in range(4):
                        single = bits.copy()
                        single[mc * 160:(mc + 1) * 160] = [0] * 160
                        single[observer * 160:(observer + 1) * 160] = [0] * 160
                        row(single, mc * 4 + term, 0)
                        write_map(work / 'test.jed', single, package)
                        simulate(work, f'P{clock},P{data[0]},P{disable},P{pin}',
                                 ['000H', '010' + ('L' if ac1 else 'H'), '110L',
                                  '000' + ('H' if ac1 else 'L'), '100H', '101Z'])

        mapping = (2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
                   16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28)
        for base, lcc, mc, low, xor, registered in itertools.product(
                ('g20xv10', 'g20xv10i', 'g20xv10f'), (False, True), range(10),
                (False, True), (False, True), (False, True)):
            device = base + ('lcc' if lcc else '')
            number = lambda p: mapping[p - 1] if lcc else p
            pin = number(23 - mc)
            work = root / f'compiled-{device}-{mc}-{low}-{xor}-{registered}'
            work.mkdir()
            (work / 'test.pld').write_text(
                f'Name test;Device {device};pin {number(1)}=clk;pin {number(2)}=a;'
                f'pin {number(3)}=b;pin {number(5)}=en;pin {number(13)}=disable;'
                f'pin {pin}={"!" if low else ""}q;q{".d" if registered else ""}={"a$b" if xor else "a"};'
                f'{"q.oemux=disable;" if xor else "q.oe=en;"}\n')
            vectors = ['00010' + ('L' if low else 'H') if registered else '00010L',
                       'C1010H', '00010' + ('H' if registered else 'L'),
                       'C0010L', '00010L', '00001Z', 'C1001Z',
                       '00010' + ('H' if registered else 'L')]
            run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
            (work / 'test.abs').unlink()
            simulate(work, 'clk,a,b,en,disable,q', vectors)
            if mc == 0 and not low:
                run('jedcompare', [*(['--sequential'] if registered else []),
                                   'test.jed', 'test.jed'], work)
        print(f'PASS: {checks} GAL20XV10 decoder and equivalence checks')



if __name__ == '__main__':
    main()
