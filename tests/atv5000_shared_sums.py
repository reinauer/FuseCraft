#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""An allocated Q2 sum must not become extra product terms for Q1 or a pad."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

PINS = [*range(4, 16), 17, 18, 19, *range(21, 32),
        *range(38, 50), 51, 52, 53, *range(55, 66)]
CLOCKS = [2, 32, 36, 66]
INPUTS = [1, 2, 32, 34, 35, 36, 66, 68]


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='atv5000-shared-sums-') as tmp:
        root = Path(tmp)
        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            assert p.returncode == expected, (work.name, tool, p.stdout, p.stderr)
            checks += 1
            return p.stdout + p.stderr
        for mc, registered in itertools.product(range(52), (False, True)):
            q, j = divmod(mc, 13)
            secondary = 93 + q * 13 + (j if q % 2 else 12 - j)
            output = PINS[q * 13 + (j + 1) % 13]
            for global_inputs in (False, True):
                work = root / f'{mc}-{registered}-{global_inputs}'
                work.mkdir()
                pins = ([PINS[(mc + 13 + k) % 52] for k in range(4)] if global_inputs else
                        [p for p in INPUTS if p != CLOCKS[q]][:5])
                products = ([f'a{i}' for i in range(4)] if global_inputs else
                            [f'a{i}&a{k}' for i, k in itertools.combinations(range(5), 2)])
                prefix = (f'Name test;Device v5000;pin {CLOCKS[q]}=clk;' +
                    ''.join(f'pin {pin}=a{i};' for i, pin in enumerate(pins)) +
                    f'pinnode {secondary}=r;pin {PINS[mc]}=y;pin {output}=z;'
                    f'r.{"t" if mc % 2 else "d"}=\'b\'0;z=r;')
                target = 'y.d' if registered else 'y'
                (work / 'test.pld').write_text(prefix + target + '=' + '#'.join(products[:-1]) + ';')
                run('cupl', ['-jaxm1', '-u', library, 'test.pld'], work)
                width = 3 if global_inputs else len(pins)
                vectors = ['0' + '0' * width + 'LL', 'C' + '1' * width + 'HL',
                           '0' + '0' * width + ('HL' if registered else 'LL'),
                           'C' + '0' * width + 'LL']
                si = work / 'test.si'
                order = 'ORDER:clk,' + ','.join(f'a{i}' for i in range(width)) + ',y,z;\nVECTORS:\n'
                si.write_text(order + '\n'.join(vectors) + '\n')
                for flags in ('-l', '-fl'):
                    run('csim', [flags, '-u', library, 'test'], work)
                vectors[-1] = vectors[-1][:-1] + 'H'
                si.write_text(order + '\n'.join(vectors) + '\n')
                assert 'user expected' in run('csim', ['-fl', '-u', library, 'test'], work, 1)
                # A fourth universal term or tenth total term requires C,
                # even though the zero-valued Q2 left every C row clear.
                (work / 'bad.pld').write_text(prefix + target + '=' + '#'.join(products) + ';')
                diagnostic = run('cupl', ['-jaxm1', '-u', library, 'bad.pld'], work, 1)
                assert 'excessive number of product terms' in diagnostic
                assert not (work / 'bad.jed').exists()
    print(f'PASS: {checks} shared-sum capacity, ABS and JEDEC checks')


if __name__ == '__main__':
    main()
