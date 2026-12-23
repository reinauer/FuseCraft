#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PLC V8 power-up outputs and feedback before and after clock edges."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from plc_v8_feedback import ROOT, devcompile, catalog


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='plc-startup-') as temp:
        work = Path(temp)
        entries = []
        for family, suffix in itertools.product((16, 20), ('', 'd', 's')):
            name = f'f{family}v8{suffix}'
            entries.extend(catalog.entries(devcompile.compile_text((ROOT / f'devices/cupl/{name}.dev').read_text())))
        archive = work / 'archive.dl'
        archive.write_bytes(catalog.pack_library(entries))

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for family, suffix, phase, inverse, source in itertools.product(
                (16, 20), ('', 'd'), (0, 1), (0, 1), (archive, library)):
            last, oe = (19, 11) if family == 16 else (22, 13)
            low = [(mc + phase) % 2 for mc in range(8)]
            text = f'Name test;Device f{family}v8{suffix};pin 1=clk;pin 2=a;pin {oe}=disable;'
            for mc in range(8):
                text += f'pin {last-mc}={"!" if low[mc] else ""}q{mc};'
            for mc in range(8):
                text += f'q{mc}.d={"!" if inverse else ""}(a $ q{(mc+7)%8});'
            (work / 'test.pld').write_text(text.replace(';', ';\n'))
            run('cupl', ['-jaxm0', '-u', source, 'test.pld'])
            # Every physical output starts high; declarations determine
            # its logical level. Clock the ring while outputs are disabled.
            state = [1-v for v in low]
            vectors = []
            for clock, a, disable in [('0',0,0), ('0',1,1), ('0',0,0), ('C',1,0),
                                      ('0',0,0), ('C',0,1), ('0',1,0), ('C',1,1), ('0',0,0)]:
                if clock == 'C':
                    state = [a ^ state[(mc+7)%8] ^ inverse for mc in range(8)]
                vectors.append(f'{clock}{a}{disable}' + ('Z'*8 if disable else ''.join('LH'[v] for v in state)))
            header = 'ORDER:clk,a,disable,' + ','.join(f'q{mc}' for mc in range(8)) + ';\nVECTORS:\n'
            for flag in ('-l', '-fl'):
                (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                result = run('csim', [flag, '-u', source, 'test'])
                assert len(re.findall(r'^\d{4}:', result, re.M)) == len(vectors)
                wrong = vectors.copy()
                wrong[0] = wrong[0][:-1] + 'LH'[low[7]]
                (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
                assert 'user expected' in run('csim', [flag, '-u', source, 'test'], 1)
    print(f'PASS: {checks} PLC V8 power-up simulation checks')


if __name__ == '__main__':
    main()
