#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL26V12 muxes and storage against independently constructed fuse maps."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

# AMD PALCE26V12 logic diagram: output pin, OE row, product capacity.
CELLS = [(27, 1, 8), (26, 10, 8), (25, 19, 10), (24, 30, 12),
         (23, 43, 14), (22, 58, 16), (20, 75, 16), (19, 92, 14),
         (18, 107, 12), (17, 120, 10), (16, 131, 8), (15, 140, 8)]


def write_map(path, bits):
    path.write_text('\x02PAL26V12 test*QF7848*QP28*L0 ' +
                    ''.join(map(str, bits)) + '*\x030000\n')


def row(bits, index, *columns):
    bits[index * 52:(index + 1) * 52] = [1] * 52
    for col in columns:
        bits[index * 52 + col] = 0


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal26-jed-') as tmp:
        root = Path(tmp)

        def run(tool, args, work, code=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            assert p.returncode == code, (work.name, args, p.stdout, p.stderr)
            checks += 1
            return p.stdout + p.stderr

        def simulate(work, order, vectors):
            (work / 'test.si').write_text(f'ORDER:{order};\nVECTORS:\n' + '\n'.join(vectors) + '\n')
            run('csim', ['-fl', '-u', library, 'test'], work)
            assert len(re.findall(r'^\d{4}:', (work / 'test.so').read_text(), re.M)) == len(vectors)

        # Explicit rising/falling edges on both clocks; reset without a
        # clock, synchronous preset, OE disable and externally driven I/O.
        events = [(0, 0, 0, 0, 1, 0, 0), (0, 0, 1, 0, 1, 0, 0),
                  (1, 0, 1, 0, 1, 0, 0), (1, 1, 1, 0, 1, 0, 0),
                  (1, 1, 0, 0, 1, 0, 0), (0, 0, 0, 0, 1, 1, 0),
                  (1, 0, 0, 0, 1, 1, 0), (1, 1, 0, 0, 1, 1, 0),
                  (0, 0, 1, 1, 1, 0, 0), (0, 0, 0, 0, 0, 0, 1),
                  (1, 1, 1, 0, 0, 0, 0), (0, 0, 0, 0, 0, 0, 1),
                  (0, 0, 0, 0, 1, 0, 0), (1, 1, 0, 0, 1, 0, 0)]
        for mc, (pin, start, terms) in enumerate(CELLS):
            observer = (mc + 1) % 12
            other, other_row, _ = CELLS[observer]
            for s0, s1, s2, s3 in itertools.product((0, 1), repeat=4):
                work = root / f'raw-{pin}-{s0}{s1}{s2}{s3}'
                work.mkdir()
                bits = [0] * 7848
                bits[7812:7824] = [1] * 12
                bits[7836:7848] = [1] * 12
                for address, value in zip((7800, 7812, 7824, 7836), (s0, s1, s2, s3)):
                    bits[address + mc] = value
                bits[7800 + observer] = 1
                row(bits, start, 16)             # OE = pin 5
                row(bits, start + terms, 4)      # last data product = pin 2
                row(bits, 0, 8)                  # AR = pin 3
                row(bits, 149, 20)               # SP = pin 6
                row(bits, other_row)             # observer always enabled
                row(bits, other_row + 1, 6 + 4 * mc)
                write_map(work / 'test.jed', bits)
                state, previous, vectors = 0, 0, []
                for ck1, ck2, a, reset, enable, preset, external in events:
                    clock = ck1 if s2 else ck2
                    if reset:
                        state = 0
                    elif not previous and clock:
                        state = 1 if preset else a
                    previous = clock
                    physical = ((a if s1 else state) ^ (1 - s0)) if enable else external
                    feedback = physical if s1 == s3 else 1 - state
                    observed = 'LH'[physical] if enable else str(external)
                    vectors.append(f'{ck1}{ck2}{a}{reset}{enable}{preset}' + observed + 'LH'[feedback])
                simulate(work, f'P1,P4,P2,P3,P5,P6,P{pin},P{other}', vectors)
                # Wrong expected feedback must fail, not disappear from ORDER.
                bad = vectors.copy()
                bad[-1] = bad[-1][:-1] + ('H' if bad[-1][-1] == 'L' else 'L')
                (work / 'test.si').write_text(f'ORDER:P1,P4,P2,P3,P5,P6,P{pin},P{other};\nVECTORS:\n' + '\n'.join(bad) + '\n')
                assert 'user expected' in run('csim', ['-fl', '-u', library, 'test'], work, 1)

        # Compiled maps: both clock choices and output polarities, on every
        # cell, with explicit Q feedback or physical output feedback.
        for mc, (pin, _, _) in enumerate(CELLS):
            other = CELLS[(mc + 1) % 12][0]
            for clock, low, feedback in itertools.product((1, 4), (0, 1), ('dfb', 'io')):
                work = root / f'compiled-{pin}-{clock}-{low}-{feedback}'
                work.mkdir()
                (work / 'test.pld').write_text(f'Name test; Device p26v12; pin {clock}=clk; '
                    f'pin 2=a;pin {pin}={"!" if low else ""}q;pin {other}=y;\n'
                    f'q.d=a;q.ckmux=clk;y=q.{feedback};\n')
                run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
                vectors = ['00LL', 'C1HH', '00HH', 'C0LL']
                simulate(work, 'clk,a,q,y', vectors)
                # Comparison loads no source or ABS naming information.
                text = run('jedcompare', ['--list-state', 'test.jed'], work)
                assert f'R{pin}=0' in text, text
                run('jedcompare', ['--sequential', 'test.jed', 'test.jed'], work)
        # A released, empty macrocell used as an input remains an input
        # interface for equivalence, rather than becoming a Z output.
        for pin, start, terms in CELLS:
            other = 26 if pin != 26 else 27
            work = root / f'input-{pin}'
            work.mkdir()
            (work / 'test.pld').write_text(f'Name test; Device p26v12; '
                f'pin {pin}=a;pin {other}=y;y=a;\n')
            run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
            simulate(work, 'a,y', ['0L', '1H'])
            run('jedcompare', ['test.jed', 'test.jed'], work)

        # A data-polarity change needs a clock edge before it is observable.
        work = root / 'compiled-27-1-0-dfb'
        from defects import fuses
        bits = fuses(work / 'test.jed')
        bits[2 * 52 + 4:2 * 52 + 6] = [1, 0]
        write_map(work / 'other.jed', bits)
        text = run('jedcompare', ['--sequential', 'test.jed', 'other.jed'], work, 1)
        assert 'Step 1:' in text and 'P26 is 0 versus 1' in text, text

        # Hidden storage must be reported and excluded from combinational
        # equivalence even though both observed pins are combinational.
        work = root / 'raw-27-1110'
        text = run('jedcompare', ['--list-state', 'test.jed'], work)
        assert 'R29=0' in text, text
        text = run('jedcompare', ['test.jed', 'test.jed'], work, 2)
        assert 'sequential' in text, text
        run('jedcompare', ['--sequential', '--preload-left', 'R29=s',
                           '--preload-right', 'R29=s', 'test.jed', 'test.jed'], work)
        text = run('jedcompare', ['--sequential', '--preload-left', 'R29=0',
                                 '--preload-right', 'R29=1', 'test.jed', 'test.jed'], work, 1)
        assert 'Step 0:' in text and 'P26' in text, text
    print(f'PASS: {checks} PAL26V12 decoder and equivalence checks')


if __name__ == '__main__':
    main()
