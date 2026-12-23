#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PEEL18CV8 register feedback uses Q-bar before the output mux."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    suffix = '.exe' if os.name == 'nt' else ''
    count = 0
    with tempfile.TemporaryDirectory(prefix='peel18-feedback-') as tmp:
        work = Path(tmp)

        def run(tool, *args):
            p = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)],
                               cwd=work, env=env, capture_output=True, text=True, timeout=20)
            assert p.returncode == 0, (pin, low, extension, p.stdout, p.stderr)
            return p.stdout

        for pin, low, extension in itertools.product(range(12, 20), (0, 1), ('', '.dfb')):
            other = 18 if pin == 19 else 19
            (work / 'test.pld').write_text('Name test;Device p18cv8;pin 1=clk;pin 2=a;'
                f'pin {pin}={"!" if low else ""}q;pin {other}=y;q.d=a;y=q{extension};\n')
            run('cupl', '-jaxm1', '-u', library, 'test.pld')
            text = (work / 'test.jed').read_text()
            bits = [0] * 2696
            for address, data in re.findall(r'\bL(\d+)\s+([01\s]+)\*', text):
                values = [int(c) for c in data if c in '01']
                start = int(address)
                bits[start:start + len(values)] = values
            # The first feedback column carries Q-bar; logical q reads its
            # complement. Inspect the emitted row independently of csim.
            start = (19-other) * 8 * 36
            expected = [1] * 36
            expected[7 + (19-pin)*4] = 0
            assert bits[start:start+36] == expected, (pin, low, extension, bits[start:start+36])
            (work / 'test.si').write_text('ORDER:clk,a,q,y;\nVECTORS:\n00LL\nC1HH\n00HH\nC0LL\n')
            if not extension:
                output = run('csim', '-l', '-u', library, 'test')
                assert len(re.findall(r'^\d{4}:', output, re.M)) == 4
            count += 1
    print(f'PASS: {count} PEEL18CV8 feedback maps and {count // 2} ABS simulations')


if __name__ == '__main__':
    main()
