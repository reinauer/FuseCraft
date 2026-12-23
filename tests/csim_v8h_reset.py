#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Both PALCE16V8HD packages reset Q low and drive registered pads high."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from csim_jed import vector_lines


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='csim-v8h-reset-') as tmp:
        root = Path(tmp)

        def run(tool, args, directory, expected=0):
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=directory,
                               env=env, capture_output=True, text=True, timeout=20)
            assert p.returncode == expected, (directory.name, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for lcc in (False, True):
            pins = [27, 26, 24, 23, 19, 18, 17, 16] if lcc else [23, 22, 20, 19, 16, 15, 14, 13]
            clk, data, disable = (2, 3, 12) if lcc else (1, 2, 10)
            for kind in ('d', 't'):
                for inverted in (False, True):
                    device = 'g16v8hms' + ('lcc' if lcc else '')
                    directory = root / f'{device}-{kind}-{inverted}'
                    directory.mkdir()
                    names = [('!' if inverted else '') + f'q{i}' for i in range(8)]
                    source = (f'Name test; Device {device}; pin {clk}=clk; '
                              f'pin {data}=a; pin {disable}=disable;\n')
                    for i, pin in enumerate(pins):
                        source += f'pin {pin}={names[i]}; q{i}.{kind}=a;\n'
                    (directory / 'test.pld').write_text(source)
                    run('cupl', ['-jam1', '-u', library, 'test.pld'], directory)
                    order = 'ORDER:clk,a,disable,' + ','.join(names) + ';\nVECTORS:\n'
                    # No clock edge: output enable may hide the reset state,
                    # but neither data nor OE changes the stored state.
                    vectors = ['000' + 'H' * 8, '011' + 'Z' * 8, '010' + 'H' * 8]
                    si = directory / 'test.si'
                    si.write_text(order + '\n'.join(vectors) + '\n')
                    for flags in ('-l', '-fl'):
                        run('csim', [flags, '-u', library, 'test'], directory)
                        assert len(vector_lines((directory / 'test.so').read_text())) == 3
                    vectors[0] = vectors[0][:-1] + 'L'
                    si.write_text(order + '\n'.join(vectors) + '\n')
                    for flags in ('-l', '-fl'):
                        diagnostic = run('csim', [flags, '-u', library, 'test'], directory, 1)
                        assert 'for q7' in diagnostic, diagnostic
                    checks += 1
    print(f'PASS: {checks} ABS and JEDEC reset traces covering all eight D/T registers')


if __name__ == '__main__':
    main()
