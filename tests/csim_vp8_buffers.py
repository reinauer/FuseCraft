#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""VP8 ABS output-buffer controls, including polarity, OE and feedback."""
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
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='vp8-buffer-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def simulate(work, order, vectors):
            header = 'ORDER:'+','.join(order)+';\nVECTORS:\n'
            (work / 'test.si').write_text(header+'\n'.join(vectors)+'\n')
            text = run('csim', ['-l', '-u', library, 'test'], work)
            assert len(re.findall(r'^\d{4}:', text, re.M)) == len(vectors)
            wrong = vectors.copy()
            wrong[-1] = wrong[-1][:-1]+('H' if wrong[-1][-1] != 'H' else 'L')
            (work / 'test.si').write_text(header+'\n'.join(wrong)+'\n')
            assert 'user expected' in run('csim', ['-l', '-u', library, 'test'], work, 1)

        for size, mode, automatic in itertools.product((16, 20), ('s', 'ma', 'ms'), (False, True)):
            outputs = [19, 18, 17, 16, 14, 13, 12, 11] if size == 16 else [22, 21, 20, 19, 17, 16, 15, 14]
            inp, oe = (20, 10) if size == 16 else (24, 12)
            name = f'g{size}vp8' + ('' if automatic else mode)
            for mc, inverted, totem in itertools.product(range(8), (0, 1), (0, 1)):
                work = root / f'{name}-{mode}-{mc}-{inverted}-{totem}'
                work.mkdir()
                source = f'Name test;Device {name};pin {inp}=a;pin {outputs[mc]}={"!" if inverted else ""}q;'
                source += f"q.tec='b'{totem};"
                levels = ['Z' if not totem and (a^inverted) else 'LH'[a] for a in (0, 1)]
                if mode == 'ms':
                    source += f'pin 1=clock;pin {oe}=enable;q.d=a;'
                    initial = ('L' if inverted else 'H') if totem else 'Z'
                    order = ['clock', 'enable', 'a', 'q']
                    vectors = ['000'+initial, 'C00'+levels[0], 'C01'+levels[1], 'C11Z', 'C00'+levels[0]]
                elif mode == 'ma':
                    source += 'pin 2=enable;q=a;q.oe=enable;'
                    order = ['enable', 'a', 'q']
                    vectors = ['00Z', '10'+levels[0], '11'+levels[1], '01Z', '10'+levels[0]]
                else:
                    source += 'q=a;'
                    order, vectors = ['a', 'q'], ['0'+levels[0], '1'+levels[1], '0'+levels[0]]
                (work / 'test.pld').write_text(source)
                run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
                assert fuses(work / 'test.jed')[size*128+146+mc] == totem
                simulate(work, order, vectors)
            # In each mode, take a source whose feedback is available and
            # read it through another cell. External pin levels resolve
            # a released combinational pad; registers retain Q feedback.
            work = root / f'{name}-{mode}-feedback'
            work.mkdir()
            src, dst = outputs[1], outputs[2]
            source = f'Name test;Device {name};pin {inp}=a;pin {src}=q;pin {dst}=y;q.tec=\'b\'0;'
            if mode == 'ms':
                source += f'pin 1=clock;pin {oe}=enable;q.d=a;y.d=q;'
                order = ['clock', 'enable', 'a', 'q', 'y']
                vectors = ['000ZH', 'C10ZZ', 'C00LL', 'C01ZL', 'C01ZH']
            elif mode == 'ma':
                source += "q=a;y=q;q.oe='b'1;y.oe='b'1;"
                order, vectors = ['a', 'q', 'y'], ['0LL', '10L', '11H']
            else:
                source += 'q=a;y=q;'
                order, vectors = ['a', 'q', 'y'], ['0LL', '10L', '11H']
            (work / 'test.pld').write_text(source)
            run('cupl', ['-jaxm0', '-u', library, 'test.pld'], work)
            simulate(work, order, vectors)
    print(f'PASS: {checks} VP8 output-buffer checks')


if __name__ == '__main__':
    main()
