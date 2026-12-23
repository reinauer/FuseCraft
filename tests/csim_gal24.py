#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check the GAL24V10 catalog's three mode layouts and all output cells."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

OUTPUTS = (26, 25, 24, 23, 22, 20, 19, 18, 17, 16)


def row(bits, number, *columns):
    bits[number * 48:(number + 1) * 48] = [1] * 48
    for column in columns:
        bits[number * 48 + column] = 0


def write_map(path, bits):
    path.write_text(f'\x02raw*QF{len(bits)}*QP28*L0 ' + ''.join(map(str, bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='gal24-jed-') as temp:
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

        for mode, registered, mc, positive in itertools.product(
                ('s', 'ma', 'ms'), (0, 1), range(10), (0, 1)):
            if registered and mode != 'ms':
                continue
            pin, other = OUTPUTS[mc], (mc + 1) % 10
            work = root / f'raw-{mode}-{registered}-{mc}-{positive}'
            work.mkdir()
            bits = [0] * 3942
            bits[3850:3860] = [1] * 10
            bits[3860:3862] = {'s': [1, 0], 'ma': [1, 1], 'ms': [0, 1]}[mode]
            bits[3840 + mc] = positive
            bits[3850 + mc] = 0 if registered or mode == 's' else 1
            bits[3840 + other] = 1
            bits[3850 + other] = 0 if mode == 's' else 1
            row(bits, mc * 8 + 7, 0)  # exercise the last product row
            if not registered and mode != 's':
                row(bits, mc * 8, 8)  # term OE = pin 4
            if mode != 's':
                row(bits, other * 8)
            row(bits, other * 8 + 7, 10 + mc * 4)
            q, previous, vectors = 0, 0, []
            for a, enable, disable in itertools.product((0, 1), repeat=3):
                for clock in (0, 1, 0):
                    if clock and not previous:
                        q = a ^ positive
                    previous = clock
                    enabled = not disable if registered else (enable if mode != 's' else 1)
                    physical = 1 - q if registered else a ^ (1 - positive)
                    external = a ^ enable
                    observed = 'LH'[physical] if enabled else 'Z' if registered or (mode != 'ms' and mc in (0, 9)) else str(external)
                    fb = physical if registered or enabled else external
                    if mode != 'ms' and mc in (0, 9):
                        fb = clock if mc == 0 else disable
                    vectors.append(f'{clock}{a}{enable}{disable}' + observed + 'LH'[fb])
            order = f'P1,P2,P4,P15,P{pin},P{OUTPUTS[other]}'
            for count in (3942, 3862):
                write_map(work / 'test.jed', bits[:count])
                simulate(work, order, vectors)
            bad = vectors.copy()
            bad[-1] = bad[-1][:-1] + ('H' if bad[-1][-1] == 'L' else 'L')
            (work / 'test.si').write_text(f'ORDER:{order};\nVECTORS:\n' + '\n'.join(bad) + '\n')
            assert 'user expected' in run('csim', ['-fl', '-u', library, 'test'], work, 1)
            if mc == 0:
                proof = bits.copy()
                if not registered and mode != 's':
                    row(proof, mc * 8)  # keep pad feedback driven during proof
                write_map(work / 'test.jed', proof)
                run('jedcompare', ['--sequential', 'test.jed', 'test.jed'], work)

        for mode, registered, pin, low in itertools.product(
                ('', 's', 'ma', 'ms'), (0, 1), OUTPUTS, (0, 1)):
            if registered and mode in ('s', 'ma'):
                continue
            device = 'g24v10' + mode
            work = root / f'compiled-{mode}-{registered}-{pin}-{low}'
            work.mkdir()
            (work / 'test.pld').write_text(f'Name test;Device {device};pin 1=clk;pin 2=a;'
                f'pin 4=en;pin 15=disable;pin {pin}={"!" if low else ""}q;'
                f'q{".d" if registered else ""}=a;'
                f'{"q.oe=en;" if not registered and mode != "s" else ""}\n')
            run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
            (work / 'test.abs').unlink()
            vectors = ['0010' + ('L' if low else 'H') if registered else '0010L',
                       'C110H', '0010' + ('H' if registered else 'L'), 'C010L',
                       '0011Z' if registered else '0000Z' if mode != 's' else '0000L',
                       'C110H']
            if not registered:
                vectors = [v.replace('C', '0') for v in vectors]
            simulate(work, 'clk,a,en,disable,q', vectors)
            if pin == 26:
                run('jedcompare', [*(['--sequential'] if registered else []), 'test.jed', 'test.jed'], work)
        print(f'PASS: {checks} GAL24V10 decoder and equivalence checks')


if __name__ == '__main__':
    main()
