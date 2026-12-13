#!/usr/bin/env python3
"""Compile emitted source unchanged and compare recovered pin equations.

Requires GALETTE=/path/to/galette (0.3.0 or compatible). No source rewriting
or continuation-line normalization is performed before recompilation.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from cupl_roundtrip import equations
from support import EXE


def run(*args):
    p = subprocess.run([str(a) for a in args], capture_output=True, text=True, timeout=30)
    if p.returncode:
        raise AssertionError(f'{args}:\n{p.stdout}\n{p.stderr}')
    return p


def main():
    compiler = shutil.which(os.environ.get('GALETTE', 'galette'))
    if not compiler:
        raise SystemExit('Set GALETTE to the galette executable')
    fixtures = []
    for chip, pins, output in [('GAL16V8', 20, 19), ('GAL20V8', 24, 22), ('GAL22V10', 24, 23)]:
        fixtures.extend([
            (chip, pins, f'P{output} = P2 * /P3 + /P2 * P3;'),
            (chip, pins, f'/P{output}.T = P2;\nP{output}.E = P4;'),
            (chip, pins, f'P{output}.R = P2 * P3;'),
            (chip, pins, f'/P{output}.R = P2 + P{output};'),
            (chip, pins, f'P{output}.R = P2 + /P{output};'),
            (chip, pins, f'P{output} = VCC;\n/P{output-1} = GND;'),
        ])
    fixtures.extend([
        ('GAL22V10', 24, 'P23.R = P2;\nP23.E = P3;\nAR = P4;\nSP = P5;'),
        ('GAL20RA10', 24, 'P23.R = P2 * P3;\nP23.E = P4;\nP23.CLK = P5;\nP23.ARST = P6;\nP23.APRST = P7;'),
        ('GAL20RA10', 24, '/P22.R = P2 + P22;\nP22.E = P3;\nP22.CLK = P4;'),
        ('GAL20RA10', 24, 'P23.T = P2;\nP23.E = P4;'),
    ])
    with tempfile.TemporaryDirectory(prefix='galette-roundtrip-') as directory:
        work = Path(directory)
        for index, (chip, pins, body) in enumerate(fixtures):
            case = work / str(index)
            case.mkdir()
            names = [f'P{p}' for p in range(1, pins + 1)]
            names[pins // 2 - 1], names[-1] = 'GND', 'VCC'
            # Galette 0.3 leaves AC1 clear for undeclared complex-mode
            # cells. Use explicit disabled cells to produce a valid map.
            if chip in ('GAL16V8', 'GAL20V8') and '.T' in body:
                top = 19 if pins == 20 else 22
                for pin in range(top - 7, top):
                    body += f'\n/P{pin}.T = GND;\nP{pin}.E = GND;'
            src = case / 'original.pld'
            src.write_text(chip + '\nTest1234\n\n' + ' '.join(names[:pins//2]) + '\n' +
                           ' '.join(names[pins//2:]) + '\n\n' + body + '\nDESCRIPTION\n')
            run(compiler, '-f', '-c', '-p', src)
            original = src.with_suffix('.jed')
            generated = case / 'generated.pld'
            run(EXE, '-s', '--format=galette', '-d', chip, '-o', generated, original)
            run(compiler, '-f', '-c', '-p', generated)
            for stem in ('original', 'generated'):
                run(EXE, '-s', '--format=opal', '-d', chip, '-o', case / (stem + '.eqn'), case / (stem + '.jed'))
            a = equations(case / 'original.eqn', chip)
            b = equations(case / 'generated.eqn', chip)
            assert a == b, (chip, body, a, b, generated.read_text())
            print('ok', chip, index)
    print(f'{len(fixtures)} unchanged-source round trips passed')


if __name__ == '__main__':
    main()
