#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL19T input latches sample at low enable and hold at high enable."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC
from defects import fuses


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal19-latches-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        # TI Programmable Logic Data Book (1988), pages 2-181 and 2-185:
        # INLE low is transparent. No input-latch power-up value is promised.
        events = [(0, 1, 'X'), (1, 1, 'X'), (0, 0, 'L'), (1, 1, 'L'),
                  (1, 0, 'H'), (0, 1, 'H'), (1, 1, 'H'), (1, 'X', 'H'),
                  (0, 'X', 'X'), (0, 1, 'X'), (0, 0, 'L'), (1, 0, 'H')]
        for kind in ('l8', 'r4', 'r6', 'r8'):
            for lcc in (False, True):
                name = f'p19{kind}t' + ('lcc' if lcc else '')
                physical = lambda p: DIP24_TO_LCC[p] if lcc else p
                pins = [*range(2, 12), 23]
                for pin in pins:
                    for inverted in (False, True):
                        work = root / f'{name}-{pin}-{inverted}'
                        work.mkdir()
                        registered = kind != 'l8'
                        out = 19 if registered else 22
                        source = (f'Name test; Device {name}; pin {physical(pin)}=a; '
                                  f'pin {physical(14)}=le; pin {physical(out)}=' +
                                  ('!q;' if inverted else 'q;') +
                                  f'q{".d" if registered else ""}=a.lq;')
                        if registered:
                            source += f'pin {physical(1)}=clk; pin {physical(13)}=oe;'
                        else:
                            source += "q.oe='b'1;"
                        (work / 'test.pld').write_text(source)
                        run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                        bits = fuses(work / 'test.jed')
                        selected = 2432 if pin == 23 else 2433 + pin - 2
                        assert len(bits) == 2443 and bits[selected] == 0
                        order = 'a,le,' + ('clk,oe,' if registered else '') + 'q'
                        # C supplies an output-clock pulse after settling
                        # this vector's data through any transparent latch.
                        vectors = [f'{a}{le}' + ('C0' if registered else '') + value
                                   for a, le, value in events]
                        header = f'ORDER:{order};\nVECTORS:\n'
                        si = work / 'test.si'
                        for flags in ('-l', '-fl'):
                            si.write_text(header + '\n'.join(vectors) + '\n')
                            text = run('csim', [flags, '-u', library, 'test'], work)
                            lines = re.findall(r'^\d{4}:\s*(\S+)', text, re.M)
                            assert len(lines) == len(vectors), text
                            assert [line[-1] for line in lines] == [v[-1] for v in vectors], text
                            for index, value in ((0, 'L'), (0, 'H'), (3, 'H'), (8, 'L'), (8, 'H')):
                                wrong = vectors.copy()
                                wrong[index] = wrong[index][:-1] + value
                                si.write_text(header + '\n'.join(wrong) + '\n')
                                assert 'user expected' in run('csim', [flags, '-u', library, 'test'], work, 1)
    print(f'PASS: {checks} PAL19T latch, startup and unknown-enable checks')


if __name__ == '__main__':
    main()
