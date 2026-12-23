#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20RP package feedback pins in compiled equations and ABS traces."""
import itertools
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog

PAL20RP_FEEDBACK = {'p20rp4lcc': [(16, 19, 30, 7)],
                    'p20rp8lcc': [(16, 19, 30, 11), (15, 18, 34, 11)]}


def check_pal20rp_feedback_records(actual, original, name):
    rows = catalog.records(original)
    for old, new, column, kind in PAL20RP_FEEDBACK[name]:
        matches = [r for r in rows[6] if struct.unpack_from('<H', r, 2)[0] == old
                   and r[4] == 0 and r[5] == kind and r[7:9] == bytes((column, column+1))]
        assert len(matches) == 1, name
        struct.pack_into('<H', matches[0], 2, new)
    assert actual == binary.image(rows), (name, 'unexpected catalog change')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal20rp-feedback-') as temp:
        work = Path(temp)
        entries = []
        for name in PAL20RP_FEEDBACK:
            entries.extend(catalog.entries(devcompile.compile_text((ROOT / f'devices/cupl/{name}.dev').read_text())))
        archive = work / 'archive.dl'
        archive.write_bytes(catalog.pack_library(entries))

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, repairs in PAL20RP_FEEDBACK.items():
            registered = name == 'p20rp8lcc'
            loaded = []
            for source in (archive, library):
                image = work / (source.stem + '.image')
                run('devlib_read_test', [source, name, image])
                loaded.append(image.read_bytes())
                for (_, pin, _, _), low, inverse in itertools.product(repairs, (0, 1), (0, 1)):
                    dest = 26 if registered else 18
                    text = (f'Name test;Device {name};pin 2=clk;pin 16=disable;pin 3=a;pin 4=b;'
                            f'pin {pin}={"!" if low else ""}q;pin {dest}=r;'
                            f'q{".d" if registered else ""}=a;'
                            f'r{".d" if registered else ""}={"!" if inverse else ""}(q $ b);')
                    (work / 'test.pld').write_text(text.replace(';', ';\n'))
                    run('cupl', ['-jaxm0', '-u', source, 'test.pld'])
                    state_q = state_r = 0
                    vectors = []
                    steps = [('C', 0, 0, 0)]*2
                    steps += [(clock, a, b, disable) for a, b, disable in itertools.product((0, 1), repeat=3)
                              for clock in ('0', 'C', '0')]
                    for step, (clock, a, b, disable) in enumerate(steps):
                        if registered and clock == 'C':
                            state_q, state_r = a, state_q ^ b ^ inverse
                        q, r = (state_q, state_r) if registered else (a, a ^ b ^ inverse)
                        shown = ('ZZ' if registered and disable else
                                 'LH'[q]+('X' if registered and step == 0 else 'LH'[r]))
                        vectors.append(f'{clock}{disable}{a}{b}'+shown)
                    header = 'ORDER:clk,disable,a,b,q,r;\nVECTORS:\n'
                    si = work / 'test.si'
                    si.write_text(header+'\n'.join(vectors)+'\n')
                    result = run('csim', ['-l', '-u', source, 'test'])
                    assert len(re.findall(r'^\d{4}:', result, re.M)) == len(vectors), result
                    # End with buffers enabled before testing a wrong bit.
                    si.write_text(header+'\n'.join(vectors)+f'\n00{a}{b}'+
                                  ('LH'[state_q] if registered else 'LH'[a])+('LH'[1-r])+'\n')
                    assert 'user expected' in run('csim', ['-l', '-u', source, 'test'], 1)
            from devpal20rp import audit
            original = next(e['image'] for e in entries if e['name'] == name)
            check_pal20rp_feedback_records(loaded[0], original, name)
            audit(loaded[1], original, name)
    print(f'PASS: {checks} PAL20RP package feedback checks')


if __name__ == '__main__':
    main()
