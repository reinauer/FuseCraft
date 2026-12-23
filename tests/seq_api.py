#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""Compile small designs and run the extended sequential model API checks."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    if not library.is_file():
        print('SKIP: device library is required')
        return 77
    source = Path(__file__).resolve().parent
    checks = 0
    with tempfile.TemporaryDirectory(prefix='seq api ') as temp:
        root = Path(temp)
        empty = root / 'empty'
        empty.mkdir()
        env = dict(os.environ, LIBCUPL=str(library), FUSECRAFT_SHARE=str(library.parent),
                   FITTERDIR=str(empty))
        env.pop('FUSECRAFT_FITTERS', None)

        def run(tool, args, cwd=root, code=0):
            nonlocal checks
            result = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)], cwd=cwd,
                                    env=env, capture_output=True, text=True, timeout=60)
            text = result.stdout + result.stderr
            assert result.returncode == code, (tool, args, result.returncode, text)
            checks += 1
            return text

        def compile_map(name, text, options='-j'):
            work = root / name
            work.mkdir()
            (work / f'{name}.pld').write_text(text)
            run('cupl', [options, '-u', library, f'{name}.pld'], work)
            return work / f'{name}.jed'

        def api(*args, code=0):
            return run('seq_api_test', [library, *args], code=code)

        work = root / 't16c'
        work.mkdir()
        shutil.copy(source / 'csim_jed/t16c.pld', work)
        run('cupl', ['-j', '-u', library, 't16c.pld'], work)
        api('bidirectional', work / 't16c.jed')
        # Names come from the .pld next to the map, whatever its suffix.
        renamed = root / 'renamed'
        renamed.mkdir()
        shutil.copy(work / 't16c.jed', renamed / 't16c.bin')
        shutil.copy(work / 't16c.pld', renamed / 't16c.pld')
        api('bidirectional', renamed / 't16c.bin')
        # A .pld for another pin count neither names pins nor picks the device.
        text = (work / 't16c.pld').read_text().replace('g16v8;', 'g22v10;')
        (renamed / 't16c.pld').write_text(text)
        assert api('unnamed', renamed / 't16c.bin').strip() == 'g16v8ma'

        gal = compile_map('dff', 'Name dff; Device g22v10;\n'
                          'Pin 1 = clk; Pin 2 = a; Pin 23 = !q;\nq.d = a;\n')
        api('registered', gal, 1, 2, 23, 1, 'R23')
        cpld = compile_map('cpld', 'Name cpld; Device f1502plcc44;\n'
                           'pin 2 = clk; pin 5 = a; pin 4 = q;\nq.d = a; q.ck = clk;\n', '-jxm1')
        out = run('jedcompare', ['--list-state', cpld])
        storage = next(line.split('=')[0] for line in out.splitlines() if line.startswith('MC'))
        api('registered', cpld, 2, 5, 4, 0, storage)

        loop = compile_map('loop', 'Name loop; Device g22v10;\nPin 2 = a; Pin 23 = y;\ny = !y # a;\n')
        api('oscillator', loop, 23, 2)
        comb = compile_map('comb', 'Name comb; Device g22v10;\nPin 2 = a; Pin 3 = b; Pin 23 = y;\n'
                           'y = a & b;\n')
        api('combinational', comb)
    print(f'{checks} sequential API checks passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
