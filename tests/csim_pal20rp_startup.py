#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Enhanced PAL20RP startup and pre-register polarity in both packages."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog

PAL20RP_REPAIRED = {f'p20rp{n}{suffix}' for n in (4, 6, 8, 10) for suffix in ('a', 'alcc')}


def check_pal20rp_records(actual, original, name):
    rows = catalog.records(original)
    assert rows[3][0][47] == rows[3][0][49] == 0, name
    rows[3][0][47], rows[3][0][49] = 2, 1
    assert actual == binary.image(rows), (name, 'unexpected catalog change')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal20rp-startup-') as temp:
        work = Path(temp)
        entries = []
        for name in sorted(PAL20RP_REPAIRED):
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

        # AMD Programmable Logic Handbook/Data Book (1988), pp.5-298 and
        # 5-300 through 5-303: the XOR precedes D, raw Q resets low, and
        # the fixed Q-bar output and feedback are independent of OE.
        for registers, lcc in itertools.product((4, 6, 8, 10), (False, True)):
            name = f'p20rp{registers}a' + ('lcc' if lcc else '')
            physical = lambda p: DIP24_TO_LCC[p] if lcc else p
            pins = list(range(23-(10-registers)//2, 13+(10-registers)//2, -1))
            loaded = []
            for source in (archive, library):
                image = work / (source.stem + '.image')
                run('devlib_read_test', [source, name, image])
                loaded.append(image.read_bytes())
                for phase, inverted in itertools.product((0, 1), (0, 1)):
                    low = [(mc+phase)%2 for mc in range(registers)]
                    text = (f'Name test;Device {name};pin {physical(1)}=clk;'
                            f'pin {physical(2)}=a;pin {physical(13)}=disable;')
                    for mc, pin in enumerate(pins):
                        text += f'pin {physical(pin)}={"!" if low[mc] else ""}q{mc};'
                    for mc in range(registers):
                        text += f'q{mc}.d={"!" if inverted else ""}(a $ q{(mc-1)%registers});'
                    (work / 'test.pld').write_text(text.replace(';', ';\n'))
                    run('cupl', ['-jaxm0', '-u', source, 'test.pld'])
                    state = [1-v for v in low]
                    vectors = []
                    for clock, a, disable in [('0', 0, 0), ('0', 1, 1), ('0', 0, 0), ('C', 1, 0),
                                              ('0', 0, 0), ('C', 0, 1), ('0', 1, 0), ('C', 1, 1), ('0', 0, 0)]:
                        if clock == 'C':
                            state = [a ^ state[(mc-1)%registers] ^ inverted for mc in range(registers)]
                        vectors.append(f'{clock}{a}{disable}' + ('Z'*registers if disable else
                                                               ''.join('LH'[v] for v in state)))
                    header = 'ORDER:clk,a,disable,' + ','.join(f'q{mc}' for mc in range(registers)) + ';\nVECTORS:\n'
                    si = work / 'test.si'
                    for flags in ('-l', '-fl'):
                        si.write_text(header + '\n'.join(vectors) + '\n')
                        result = run('csim', [flags, '-u', source, 'test'])
                        assert len(re.findall(r'^\d{4}:', result, re.M)) == len(vectors), result
                        wrong = vectors.copy()
                        wrong[0] = wrong[0][:-1] + 'LH'[low[-1]]
                        si.write_text(header + '\n'.join(wrong) + '\n')
                        assert 'user expected' in run('csim', [flags, '-u', source, 'test'], 1)
            from devpal20rp import audit
            original = next(e['image'] for e in entries if e['name'] == name)
            if name == 'p20rp8alcc':
                from csim_pal20rp8_input import check_pal20rp8_input_records
                check_pal20rp8_input_records(loaded[0], original, name)
            else:
                check_pal20rp_records(loaded[0], original, name)
            audit(loaded[1], original, name)
    print(f'PASS: {checks} PAL20RP startup, polarity and feedback checks')


if __name__ == '__main__':
    main()
