#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Keep I/O latch uncertainty tied to settled sources and phase-held state."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def output(value):
    return {'0': 'L', '1': 'H', 'X': 'X'}[value]


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    checks = vectors_checked = 0
    with tempfile.TemporaryDirectory(prefix='csim-io-latch-settle-') as directory:
        root = Path(directory)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            result = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                                    capture_output=True, text=True, timeout=30)
            checks += 1
            text = result.stdout + result.stderr
            assert result.returncode == expected, (work.name, args, text)
            return text

        def simulate(work, order, vectors, modes=('-l', '-fl')):
            nonlocal vectors_checked
            source = 'ORDER:' + order + ';\nVECTORS:\n'
            si = work / 'test.si'
            for flags in modes:
                si.write_text(source + '\n'.join(vectors) + '\n')
                text = run('csim', [flags, '-u', library, 'test'], work)
                actual = re.findall(r'^\d{4}:\s*(.*?)\s*$', text, re.M)
                assert actual == vectors, (work.name, flags, actual, vectors)
                vectors_checked += len(vectors)
                # X expectations alone are not evidence of an unknown result.
                # The listing above checks actual values, and both known
                # alternatives must fail for an indeterminate stored value.
                unknown = next((i for i, vector in enumerate(vectors) if vector[-1] == 'X'), None)
                if unknown is None:
                    continue
                for value in 'LH':
                    wrong = vectors.copy()
                    wrong[unknown] = wrong[unknown][:-1] + value
                    si.write_text(source + '\n'.join(wrong) + '\n')
                    text = run('csim', [flags, '-u', library, 'test'], work, 1)
                    assert 'user expected' in text

        profiles = (('v5000', 1, 2, 4, 18, 8, '0'),
                    ('g16v8hs', 4, 2, 22, 23, 20, '1'))
        for profile, reverse_pins, reverse_equations, chained in itertools.product(
                profiles, (False, True), (False, True), (False, True)):
            name, gate, data, pad, observer, middle, opened = profile
            closed = str(1 - int(opened))
            work = root / f'{name}-{reverse_pins}-{reverse_equations}-{chained}'
            work.mkdir()
            pins = [f'pin {gate}=le;', f'pin {data}=a;', f'pin {pad}=p;',
                    f'pin {observer}=y;']
            equations = ['p=a;', 'y=p.iol;']
            if chained:
                pins.append(f'pin {middle}=m;')
                equations = ['m=a;', 'p=m;', 'y=p.iol;']
            if reverse_pins:
                pins.reverse()
            if reverse_equations:
                equations.reverse()
            (work / 'test.pld').write_text(f'Name test;Device {name};' +
                                          ''.join(pins + equations))
            run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
            vectors = []
            for held, sample in itertools.product('01X', repeat=2):
                merged = held if held == sample else 'X'
                events = [(opened, held, held), ('X', sample, merged),
                          (closed, sample, merged), (opened, '1', '1'),
                          (closed, '1', '1'), (closed, '0', '1'),
                          (opened, '0', '0'), ('Z', '0', '0'),
                          ('X', '1', 'X'), (closed, '0', 'X'),
                          (opened, '0', '0')]
                vectors.extend(le + a + output(a) + output(q) for le, a, q in events)
            simulate(work, 'le,a,p,y', vectors)
            # Equal hold/sample alternatives remain known through both
            # clock-pulse phases and the following uncertain gate.
            if name == 'v5000':
                simulate(work, 'le,a,p,y', [opened + '0LL', 'C0LL', 'X0LL',
                                           opened + '1HH', 'K1HH', 'X1HH',
                                           'X0LX', opened + '0LL'])

        for name, gate, data, pad, observer, middle, opened in profiles:
            closed = str(1 - int(opened))
            work = root / f'{name}-external-pad'
            work.mkdir()
            device = 'g16v8hma' if name == 'g16v8hs' else name
            enable = 3 if device.startswith('g16') else 34
            (work / 'test.pld').write_text(f'Name test;Device {device};pin {gate}=le;'
                f'pin {data}=a;pin {pad}=p;pin {observer}=y;pin {enable}=en;'
                "p=a;p.oe=en;y=p.iol;y.oe='b'1;")
            run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
            events = [(opened, '0', '1', 'L', 'L'), ('X', '0', '1', 'L', 'L'),
                      (closed, '0', '0', '1', 'L'), (opened, '0', '0', '1', 'H'),
                      ('X', '0', '0', '1', 'H'), ('X', '0', '0', '0', 'X'),
                      (closed, '0', '0', '0', 'X'), (opened, '0', '0', '0', 'L'),
                      ('X', '0', '0', 'Z', 'X'), (opened, '1', '1', 'H', 'H')]
            # The compiled ABS output binding rejects numeric drive on p;
            # the JEDEC decoder exposes its bidirectional physical pad.
            simulate(work, 'le,a,en,p,y', [''.join(e) for e in events], ('-fl',))

            for declared in (False, True):
                work = root / f'{name}-omitted-{declared}'
                work.mkdir()
                (work / 'test.pld').write_text(f'Name test;Device {name};'
                    + (f'pin {gate}=le;' if declared else '')
                    + f'pin {data}=a;pin {pad}=p;pin {observer}=y;p=a;y=p.iol;')
                run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                # Retain the existing distinction between a missing ABS
                # clock symbol and a declared input omitted from ORDER.
                for flags in ('-l', '-fl'):
                    value = 'L' if name == 'v5000' and not declared and flags == '-l' else 'X'
                    simulate(work, 'a,p,y', ['0L' + value, '1H' + value, '0L' + value],
                             (flags,))
    print(f'PASS: {vectors_checked} settled I/O latch vectors and {checks} native checks')


if __name__ == '__main__':
    main()
