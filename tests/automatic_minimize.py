#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check capacity-triggered minimization and explicit optimization limits."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from defects import fuses


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='automatic-minimize-') as tmp:
        root = Path(tmp)

        def run(tool, args, work, status=0):
            result = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)], cwd=work,
                                    env=env, capture_output=True, text=True, timeout=30)
            assert result.returncode == status, (work.name, result.stdout, result.stderr)
            return result.stdout + result.stderr

        def compile_case(label, flags, body, status=0, retries=0):
            nonlocal checks
            work = root / label
            work.mkdir()
            (work / 'test.pld').write_text('Name test; Device p10h8;\n'
                                          'pin 2=a; pin 3=b; pin 4=c; pin 18=y;\n' + body)
            log = run('cupl', ['-jaxl', *flags, '-u', library, 'test.pld'], work, status)
            assert log.count('retrying with Espresso') == retries, log
            assert not list(work.glob('C[ABCM]??????')), list(work.iterdir())
            assert not (work / 'runfit.$$$').exists()
            if status:
                assert not (work / 'test.jed').exists()
                assert not (work / 'test.abs').exists()
            else:
                assert 'excessive number of product terms' not in log
                assert 'excessive number of product terms' not in (work / 'test.lst').read_text()
            checks += 1
            return work

        # Consensus adds a redundant third product to a two-product PAL.
        expression = 'y = (a & b) # (!a & c) # (b & c);\n'
        automatic = compile_case('automatic', [], expression, retries=1)
        explicit = compile_case('espresso', ['-m4'], expression)
        assert fuses(automatic / 'test.jed') == fuses(explicit / 'test.jed')
        for flag in ('-m', '-m0', '-m1'):
            compile_case('explicit-' + flag[1:], [flag], expression, status=1)
        for flag in ('-m2', '-m3'):
            compile_case('explicit-' + flag[1:], [flag], expression)

        # Source-level MIN still overrides the stronger default retry.
        for level in (0, 1):
            compile_case(f'min-{level}', [], f'MIN y = {level};\n' + expression,
                         status=1, retries=1)
        compile_case('source-espresso', [], 'MIN y = 4;\n' + expression)
        easy = compile_case('fits-quickly', [], 'y = a & b;\n')
        quick = compile_case('explicit-quick', ['-m1'], 'y = a & b;\n')
        assert fuses(easy / 'test.jed') == fuses(quick / 'test.jed')
        compile_case('cannot-fit', [], 'y = a $ b $ c;\n', status=1, retries=1)
        compile_case('syntax-error', [], 'y = a & ;\n', status=1)

        # Independent truth table checks the final ABS and physical fuse map.
        vectors = [f'{a}{b}{c}' + 'LH'[(a & b) | ((1 - a) & c)]
                   for a, b, c in itertools.product((0, 1), repeat=3)]
        for work in (automatic, explicit):
            for flags in ('-l', '-fl'):
                (work / 'test.si').write_text('ORDER:a,b,c,y;\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                run('csim', [flags, '-u', library, 'test'], work)
                assert len(re.findall(r'^\d{4}:', (work / 'test.so').read_text(), re.M)) == 8
                wrong = vectors.copy()
                wrong[0] = wrong[0][:-1] + 'H'
                (work / 'test.si').write_text('ORDER:a,b,c,y;\nVECTORS:\n' + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', [flags, '-u', library, 'test'], work, 1)
    print(f'PASS: {checks} automatic/explicit minimization cases and ABS/JEDEC truth tables')


if __name__ == '__main__':
    main()
