#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""A preload starts the equations of an ATF150x design where its fuse map starts.

Preloading puts the given level on a register's output.  csim on the
equations (.abs), csim -f and jedsim on the fitted JEDEC file of the same
design must show the same pin levels after it, whatever the polarity the
equations give the register.  The GAL16V8 and GAL22V10 keep their behaviour.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEADER = 'Partno x; Date x; Revision 1; Designer x; Company x; Assembly x; Location x;\n'
# Preload q1/q0 to 1/0, then to 0/1; the vectors after each read the pins.
VECTORS = 'P 0 0 1 0\n0 0 0 * *\nP 0 0 0 1\n0 0 0 * *\n'
EQUATIONS = {
    'd': 'q0.d = d0; q1.d = d1;',
    'inverted-d': 'q0.d = !d0; q1.d = !d1;',
    'complemented': '!q0.d = d0; !q1.d = d0 & d1;',
    't': 'q0.t = d0; q1.t = d1;',
    'reset': 'q0.d = d0 # q1; q0.ar = d1; q1.d = d1 & q0;',
}


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    checks = 0
    with tempfile.TemporaryDirectory(prefix='ATF150x preload ') as temp:
        root = Path(temp)
        (root / 'empty').mkdir()
        env = dict(os.environ, FITTERDIR=str(root / 'empty'), LIBCUPL=str(library))
        env.pop('FUSECRAFT_FIT150X_MODE', None)

        def run(tool, args, work):
            p = subprocess.run([str(bindir / (tool + suffix)), *args], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            text = p.stdout + p.stderr
            assert p.returncode == 0, (work, tool, args, p.returncode, text)
            return text

        def outputs(work):
            """q1 q0 of the vectors after the preloads, from test.so."""
            text = (work / 'test.so').read_text()
            rows = dict(re.findall(r'^(\d{4}): (\S+)', text, re.M))
            return [rows['0002'][3:5], rows['0004'][3:5]]

        def design(name, device, pins, equations, clock):
            work = root / name
            work.mkdir()
            clk, d0, d1, q0, q1 = pins
            (work / 'test.pld').write_text(
                f'Name test;\n{HEADER}Device {device};\nPin {clk} = clk;\nPin {d0} = d0;\n'
                f'Pin {d1} = d1;\nPin {q0} = q0;\nPin {q1} = q1;\n{equations}\n'
                + ('q0.ck = clk; q1.ck = clk;\n' if clock else ''))
            (work / 'test.si').write_text(
                f'Name test;\n{HEADER}Device {device};\nORDER: clk, d1, d0, q1, q0;\n'
                f'VECTORS:\n{VECTORS}')
            run('cupl', ['-jam1', '-u', str(library), 'test.pld'], work)
            return work

        def simulate(work):
            nonlocal checks
            run('csim', ['-l', '-u', str(library), 'test'], work)
            from_equations = outputs(work)
            run('csim', ['-fl', '-u', str(library), 'test'], work)
            from_fuses = outputs(work)
            assert from_equations == from_fuses, (work, from_equations, from_fuses)
            checks += 1
            return from_equations

        for device, pins in (('f1502plcc44', (43, 4, 5, 8, 9)),
                             ('f1504plcc44', (43, 4, 5, 8, 9)),
                             ('f1508plcc84', (83, 4, 5, 8, 9))):
            for kind, equations in EQUATIONS.items():
                work = design(f'{device}-{kind}', device, pins, equations, True)
                assert simulate(work) == ['HL', 'LH'], (work, outputs(work))
                # jedsim preloads the storage of each output's macrocell.
                fit = (work / 'test.fit').read_text()
                cell = {name.lower(): mc for name, mc in
                        re.findall(r'^(\w+) is placed at pin \d+ \(MC (\d+)\)', fit, re.M)}
                shown = run('jedsim', ['-u', str(library), '-e',
                                       f'step; preload MC{cell["q1"]}=1 MC{cell["q0"]}=0; '
                                       f'preload MC{cell["q1"]}=0 MC{cell["q0"]}=1',
                                       'test.jed'], work)
                levels = re.findall(r'out: q0=(\w) q1=(\w)', shown)
                assert [q1 + q0 for q0, q1 in levels[1:]] == ['HL', 'LH'], (work, shown)
                checks += 1

        # The GAL16V8 register drives its pin through an inverter: the
        # equations and the fuse map agree, as they did before.
        work = design('g16v8a', 'g16v8a', (1, 2, 3, 19, 18), EQUATIONS['d'], False)
        assert simulate(work) == ['HL', 'LH'], work
        work = design('g22v10', 'g22v10', (1, 2, 3, 23, 22), 'q0.d = !d0; !q1.d = d1;', False)
        simulate(work)

    print(f'PASS: {checks} ATF150x and GAL preload checks')


if __name__ == '__main__':
    main()
