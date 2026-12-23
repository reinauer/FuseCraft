#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL23S8 combinational outputs retain independent register feedback."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from defects import fuses

# AMD 1988 PAL data book, pp. 5-172/5-173; Data I/O September 1990,
# pp. 184/185: OE row, data row, feedback column, first selector.
CELLS = {19: (0, 1, 2, 6210), 18: (9, 10, 6, 6214),
         13: (112, 113, 42, 6226), 12: (123, 124, 44, 6230)}


def level(value):
    return 'X' if value is None else 'LH'[value]


def main():
    mode = '-fl' if '--jedec' in sys.argv[2:] else '-l'
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = vectors_count = 0
    with tempfile.TemporaryDirectory(prefix='pal23s8-hidden-') as temp:
        work = Path(temp)
        archive = work / 'archive.dl'
        archive.write_bytes(devcompile.compile_directory(
            ROOT / 'devices', ['p23s8'], hardware=False))

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work,
                               env=env, text=True, capture_output=True,
                               timeout=30)
            checks += 1
            assert p.returncode == expected, (args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for lib, pin, negative, inverse, input_low, feedback_low in itertools.product(
                (library, archive), CELLS, (0, 1), (0, 1), (0, 1), (0, 1)):
            observer = 12 if pin != 12 else 19
            oe, data, column, selector = CELLS[pin]
            obs_oe, obs_data, _, obs_selector = CELLS[observer]
            source = (f'Name test; Device p23s8; pin 1=clk; '
                      f'pin 2={"!" if input_low else ""}a; pin 3=en; '
                      f'pin 4=ar; pin 5=sp; '
                      f'pin {pin}={"!" if negative else ""}q; '
                      f'pin {observer}=r; q={"!" if inverse else ""}a; '
                      f'q.oe=en; q.ar=ar; q.sp=sp; '
                      f'r={"!" if feedback_low else ""}q.dfb;')
            (work / 'test.pld').write_text(source.replace(';', ';\n'))
            run('cupl', ['-jam0', '-u', lib, 'test.pld'])
            expected = [0] * 6234

            def row(number, literal=None):
                expected[number*46:(number+1)*46] = [1] * 46
                if literal is not None:
                    expected[number*46+literal] = 0

            row(oe, 4)
            row(data, inverse ^ input_low)
            row(obs_oe)
            row(obs_data, column + (1 ^ feedback_low))
            row(133, 12)
            row(134, 8)
            expected[selector+1:selector+4] = [1-negative, 1, 0]
            expected[obs_selector+1:obs_selector+4] = [1, 1, 1]
            actual = fuses(work / 'test.jed')
            assert actual == expected, (source, [i for i, (a, b) in
                                                enumerate(zip(actual, expected)) if a != b])
            maps += 1
            state = previous = 0
            rows = []
            # Hold the register while its live pad changes, including when
            # disabled; common reset and synchronous preset still act on Q.
            for clock, a, en, ar, sp in [
                    (0, 0, 1, 1, 0), (0, 1, 1, 0, 0),
                    (1, 1, 1, 0, 0), (1, 0, 1, 0, 0),
                    (0, 0, 0, 0, 0), (1, 0, 0, 0, 0),
                    (0, 1, 1, 0, 1), (1, 0, 1, 0, 1),
                    (0, 0, 0, 1, 1), (0, 1, 1, 0, 0),
                    (1, None, 1, 0, 0), (0, 0, 1, 0, 0),
                    (0, 1, 0, 1, 0), (1, 1, 1, 0, 0)]:
                if ar:
                    state = 0
                elif clock and not previous:
                    state = 1 if sp else None if a is None else a ^ inverse
                previous = clock
                out = None if a is None else a ^ inverse
                feedback = None if state is None else state ^ feedback_low
                rows.append(f'{clock}{"X" if a is None else a}{en}{ar}{sp}' +
                            (level(out) if en else 'Z') + level(feedback))
            header = 'ORDER:clk,a,en,ar,sp,q,r;\nVECTORS:\n'
            (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
            text = run('csim', [mode, '-u', lib, 'test'])
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(rows)
            vectors_count += len(rows)
            external = rows.copy()
            for index in (4, 5, 8, 12):
                external[index] = external[index][:5] + str(index & 1) + external[index][-1]
            (work / 'test.si').write_text(header + '\n'.join(external) + '\n')
            run('csim', [mode, '-u', lib, 'test'])
            vectors_count += len(external)
            for index in (2, 5, 7, 8, 13):
                wrong = rows.copy()
                wrong[index] = wrong[index][:-1] + ('H' if wrong[index][-1] == 'L' else 'L')
                (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', [mode, '-u', lib, 'test'], 1)
    print(f'PASS: {maps} complete maps, {vectors_count} simulation vectors, {checks} checks')


if __name__ == '__main__':
    main()
