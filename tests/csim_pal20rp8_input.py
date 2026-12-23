#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Enhanced PAL20RP8 LCC dedicated inputs and physical column pairs."""
import itertools
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog


def check_pal20rp8_input_records(actual, original, name):
    rows = catalog.records(original)
    # This interface also carries the reviewed pre-D XOR and reset fix.
    assert rows[3][0][47] == rows[3][0][49] == 0, name
    rows[3][0][47], rows[3][0][49] = 2, 1
    matches = [r for r in rows[6] if struct.unpack_from('<H', r, 2)[0] == 8
               and r[4:6] == bytes((0, 0)) and r[7:9] == bytes((20, 21))]
    assert len(matches) == 1, name
    struct.pack_into('<H', matches[0], 2, 9)
    assert actual == binary.image(rows), (name, 'unexpected catalog change')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal20rp8-input-') as temp:
        work = Path(temp)
        name = 'p20rp8alcc'
        archive = work / 'archive.dl'
        archive.write_bytes(devcompile.compile_text((ROOT / f'devices/cupl/{name}.dev').read_text()))

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        # AMD 1988 handbook pp.5-295 and 5-302: DIP input 7 is LCC pin 9,
        # wired to true/complement columns 20/21. LCC pin 8 is unconnected.
        loaded = []
        for source in (archive, library):
            image = work / (source.stem + '.image')
            run('devlib_read_test', [source, name, image])
            loaded.append(image.read_bytes())
            for pin, phase, inverse in itertools.product(range(2, 12), (0, 1), (0, 1)):
                text = f'Name test;Device {name};pin 2=clk;pin 16=disable;pin {DIP24_TO_LCC[pin]}=a;'
                for mc in range(10):
                    text += f'pin {DIP24_TO_LCC[23-mc]}={"!" if (mc+phase)%2 else ""}q{mc};'
                    text += f'q{mc}{".d" if 0 < mc < 9 else ""}={"!" if inverse else ""}a;'
                (work / 'test.pld').write_text(text.replace(';', ';\n'))
                run('cupl', ['-jaxm0', '-u', source, 'test.pld'])
                state = 0
                vectors = []
                for clock, a, disable in [('C', 0, 0), ('0', 1, 0), ('C', 1, 0),
                                          ('0', 0, 1), ('C', 0, 1), ('0', 1, 0), ('C', 0, 0)]:
                    if clock == 'C':
                        state = a ^ inverse
                    shown = ''.join('Z' if 0 < mc < 9 and disable else
                                    'LH'[state if 0 < mc < 9 else a ^ inverse] for mc in range(10))
                    vectors.append(f'{clock}{a}{disable}'+shown)
                header = 'ORDER:clk,a,disable,' + ','.join(f'q{mc}' for mc in range(10)) + ';\nVECTORS:\n'
                si = work / 'test.si'
                si.write_text(header+'\n'.join(vectors)+'\n')
                result = run('csim', ['-l', '-u', source, 'test'])
                assert len(re.findall(r'^\d{4}:', result, re.M)) == len(vectors), result
                wrong = vectors.copy()
                wrong[-1] = wrong[-1][:-1] + 'LH'[1 ^ inverse]
                si.write_text(header+'\n'.join(wrong)+'\n')
                assert 'user expected' in run('csim', ['-l', '-u', source, 'test'], 1)
        from devpal20rp import audit
        original = catalog.entries(archive.read_bytes())[0]['image']
        check_pal20rp8_input_records(loaded[0], original, name)
        audit(loaded[1], original, name)
    print(f'PASS: {checks} PAL20RP8 package input checks')


if __name__ == '__main__':
    main()
