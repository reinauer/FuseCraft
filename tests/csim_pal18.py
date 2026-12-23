#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL18V8 macrocell, feedback and register controls from raw and compiled maps."""
import itertools
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def blank():
    bits = [0] * 2752
    for mc in range(8):
        bits[2665 + 2 * mc] = 1  # S1: unused macrocells use pad feedback
    return bits


def row(bits, first, *columns):
    bits[first:first + 36] = [1] * 36
    for column in columns:
        bits[first + column] = 0


def write_map(path, bits):
    path.write_text('\x02raw*QF2752*QP20*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal18-jed-') as tmp:
        root = Path(tmp)
        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            assert p.returncode == expected, (work.name, args, p.stdout, p.stderr)
            checks += 1
            return p.stdout + p.stderr
        def simulate(work, order, vectors, flags='-fl'):
            si = work / 'test.si'
            header = 'ORDER:' + order + ';\nVECTORS:\n'
            si.write_text(header + '\n'.join(vectors) + '\n')
            text = run('csim', [flags, '-u', library, 'test'], work)
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors), text
            wrong = vectors.copy()
            wrong[-1] = wrong[-1][:-1] + ('H' if wrong[-1][-1] == 'L' else 'L')
            si.write_text(header + '\n'.join(wrong) + '\n')
            assert 'user expected' in run('csim', [flags, '-u', library, 'test'], work, 1)

        # Independent maps exercise the TI macrocell modes: S1 selects
        # register/pad feedback and S0 selects output polarity. Registered
        # array feedback is Q-bar for either output polarity.
        for mc, registered, positive in itertools.product(range(8), (0, 1), (0, 1)):
            work = root / f'raw-{mc}-{registered}-{positive}'
            work.mkdir()
            other = (mc + 1) % 8
            bits = blank()
            bits[2664 + 2*mc:2666 + 2*mc] = [positive, 1 - registered]
            row(bits, mc*324, 16)           # enable from pin 5
            row(bits, mc*324 + 36, 4)       # pin 2 OR (pin 3 AND !pin 4)
            row(bits, mc*324 + 72, 8, 13)
            row(bits, 2592, 20)            # reset from pin 6
            row(bits, 2628, 24)            # preset from pin 7
            bits[2664 + 2*other] = 1
            row(bits, other*324)
            row(bits, other*324 + 36, 6 + 4*mc)
            write_map(work / 'test.jed', bits)
            state = previous = 0
            vectors = []
            steps = []
            for a, b, c, en in itertools.product((0, 1), repeat=4):
                steps += [(clk, a, b, c, en, 0, 0) for clk in (0, 1, 0)]
            steps += [(0,0,0,0,1,1,0),(0,0,0,0,1,0,0),(0,0,0,0,1,0,1),
                      (1,0,0,0,1,0,1),(0,0,0,0,1,0,0)]
            for clk, a, b, c, en, rst, pre in steps:
                data = a | (b & (1 - c))
                if rst:
                    state = 0
                elif clk and not previous:
                    state = 1 if pre else data
                previous = clk
                value = (state if registered else data) ^ (1 - positive)
                external = a ^ b ^ c
                shown = 'LH'[value] if en else 'Z' if registered else str(external)
                feedback = 1 - state if registered else value if en else external
                inputs = ''.join(map(str, (clk, a, b, c, en, rst, pre)))
                vectors.append(inputs + shown + 'LH'[feedback])
            order = ','.join('P' + str(p) for p in (1, 2, 3, 4, 5, 6, 7, 19-mc, 19-other))
            simulate(work, order, vectors)

        # Compiled ABS and JEDEC paths must agree for both pin declarations
        # and both data polarities, including power-up and disabled outputs.
        cases = itertools.product(range(8), (0, 1), (0, 1), (0, 1), (0, 1))
        for mc, low, inverse, registered, explicit_oe in cases:
            work = root / f'compiled-{mc}-{low}-{inverse}-{registered}-{explicit_oe}'
            work.mkdir()
            source = (f'Name test;Device p18v8;pin 1=clk;pin 2=a;pin 3=en;pin 4=rst;'
                      f'pin 5=pre;pin {19-mc}={"!" if low else ""}q;')
            source += f'q{".d" if registered else ""}={"!" if inverse else ""}a;'
            if registered:
                source += 'q.ar=rst;q.sp=pre;'
            if explicit_oe:
                source += 'q.oe=en;'
            (work / 'test.pld').write_text(source)
            run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
            state = 0
            vectors = []
            for clk, a, en, rst, pre in [('0',0,1,0,0),('C',1,1,0,0),('0',0,0,0,0),
                                       ('C',0,0,0,0),('0',0,1,1,0),('0',0,1,0,1),
                                       ('C',0,1,0,1),('0',0,1,0,0)]:
                if registered:
                    if rst:
                        state = 0
                    elif clk == 'C':
                        state = 1 if pre else a ^ inverse
                    value = state
                else:
                    clk = '0'
                    value = a ^ inverse
                shown = 'Z' if explicit_oe and not en else 'LH'[value]
                vectors.append(f'{clk}{a}{en}{rst}{pre}' + shown)
            for flags in ('-l', '-fl'):
                simulate(work, 'clk,a,en,rst,pre,q', vectors, flags)
        # Clock and pin 11 remain available as logic-array inputs.
        for pin, column in ((1, 0), (11, 2)):
            work = root / f'input-{pin}'
            work.mkdir()
            bits = blank()
            bits[2664] = 1
            row(bits, 0)
            row(bits, 36, column)
            write_map(work / 'test.jed', bits)
            simulate(work, f'P{pin},P19', ['0L', '1H', '0L'])
        for registered in (0, 1):
            work = root / f'proof-{registered}'
            work.mkdir()
            bits = blank()
            bits[2664:2666] = [1, 1 - registered]
            row(bits, 0)
            row(bits, 36, 4)
            write_map(work / 'test.jed', bits)
            args = ['--sequential'] if registered else []
            assert 'Equivalent:' in run('jedcompare', [*args, 'test.jed', 'test.jed'], work)
            # Trailing metadata is visible to inspection, but has no
            # decoded logic. Do not assume a signature character order.
            for pattern in ([1] * 72, [0, 1] * 36):
                metadata = bits.copy()
                metadata[2680:] = pattern
                write_map(work / 'metadata.jed', metadata)
                report = run('jedinspect', ['--json', '--diff', 'metadata.jed', 'test.jed'], work, 1)
                assert json.loads(report)['comparison']['count'] == sum(pattern), report
                assert 'Equivalent:' in run('jedcompare', [*args, 'test.jed', 'metadata.jed'], work)
            bits[2664] ^= 1
            write_map(work / 'other.jed', bits)
            assert 'Not equivalent' in run('jedcompare', [*args, 'test.jed', 'other.jed'], work, 1)
            if registered:
                text = run('jedcompare', ['--sequential', '--preload-left', 'R19=0',
                           '--preload-right', 'R19=1', 'test.jed', 'test.jed'], work, 1)
                assert 'Step 0:' in text, text
    print(f'PASS: {checks} PAL18V8 simulation and equivalence checks')


if __name__ == '__main__':
    main()
