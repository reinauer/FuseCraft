#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""Prove fuse maps equivalent by matching their registers."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

HEADER = ('Name test; Device f1508plcc84;\n'
          'Pin 83 = clk; Pin 1 = rst; Pin 4 = en; Pin [5,6,8,9] = [q0..3];\n'
          'Pinnode = [r0..3]; Pin 10 = y;\n')
SHIFT = ('r0.d = q3; r1.d = r0; r2.d = r1; r3.d = r2; [r0..3].ck = clk;\n'
         '[q0..3].ck = clk; [q0..3].ar = rst;\ny = r3 & q2;\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    if not library.is_file():
        print('SKIP: device library is required')
        return 77
    checks = 0
    with tempfile.TemporaryDirectory(prefix='jedcompare registers ') as temp:
        root = Path(temp)
        env = dict(os.environ, LIBCUPL=str(library), FUSECRAFT_SHARE=str(library.parent))
        env.pop('FUSECRAFT_FITTERS', None)

        def run(tool, *args, code=0, cwd=root):
            nonlocal checks
            result = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)], cwd=cwd,
                                    env=env, capture_output=True, text=True, timeout=120)
            text = result.stdout + result.stderr
            assert result.returncode == code, (tool, args, result.returncode, text)
            checks += 1
            return text

        def compile_map(name, body, header=HEADER):
            (root / f'{name}.pld').write_text(header + body)
            run('cupl', '-jxm1', '-u', library, f'{name}.pld')
            return root / f'{name}.jed'

        toggle = compile_map('toggle', 'q0.t = en; q1.t = en & q0; q2.t = en & q0 & q1;\n'
                             'q3.t = en & q0 & q1 & q2;\n' + SHIFT)
        data = compile_map('data', 'q0.d = q0 $ en; q1.d = q1 $ (en & q0);\n'
                           'q2.d = q2 $ (en & q0 & q1); q3.d = q3 $ (en & q0 & q1 & q2);\n' + SHIFT)
        # A toggle counter and the same counter with D registers
        text = run('jedcompare', '--registers', toggle, data)
        assert 'Equivalent from power-up: 5 outputs' in text and '(8 matched)' in text, text
        # One more input to a buried register: no matching proves it
        gated = compile_map('gated', (root / 'toggle.pld').read_text()[len(HEADER):]
                            .replace('r3.d = r2', 'r3.d = r2 & en'))
        text = run('jedcompare', '--registers', toggle, gated, code=2)
        assert 'inconclusive: P10 is not proven' in text, text
        # Ignoring the only pin that reads it
        run('jedcompare', '--registers', '-i', '10', toggle, gated)

        # Combinational logic of more inputs than a truth table takes
        wide = ('Name wide; Device f1508plcc84;\n'
                'Pin [4..6,8..12,15..18,20,21,24,25,27..31,33..37] = [a0..23];\n'
                'Pin 39 = y; Pin 40 = z;\n')
        one = compile_map('one', 'y = [a0..23]:&; z = a0 $ a1 $ a2 $ a3;\n', wide)
        two = compile_map('two', 'y = ([a0..11]:&) & ([a12..23]:&);\n'
                          'z = (a0 $ a1) $ (a2 $ a3);\n', wide)
        text = run('jedcompare', one, two, code=2)
        assert 'exceed the limit' in text, text
        text = run('jedcompare', '--registers', one, two)
        assert 'Equivalent from power-up: 2 outputs, 24 inputs' in text, text
        three = compile_map('three', 'y = [a0..23]:&; z = a0 $ a1 $ a2 $ !a3;\n', wide)
        text = run('jedcompare', '--registers', one, three, code=1)
        assert 'Not equivalent: P40 differs' in text and 'Inputs:' in text, text

        # Different packages, and options that do not go together
        small = compile_map('small', 'y = a & b;\n', 'Name s; Device f1502plcc44;\n'
                            'Pin 4 = a; Pin 5 = b; Pin 6 = y;\n')
        text = run('jedcompare', '--registers', small, one, code=2)
        assert 'packages differ' in text, text
        run('jedcompare', '--registers', '--sequential', one, two, code=2)
        run('jedcompare', '--registers', '--sample', '4', one, two, code=2)

    print(f'PASS: {checks} register matching checks')
    return 0


if __name__ == '__main__':
    sys.exit(main())
