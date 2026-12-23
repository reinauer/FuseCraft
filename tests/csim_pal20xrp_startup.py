#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20XRP startup and pre-register polarity in both packages."""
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
from defects import fuses

PAL20XRP_REPAIRED = {f'p20xrp{n}{suffix}' for n in (4, 6, 8, 10) for suffix in ('', 'lcc')}


def check_pal20xrp_records(actual, original, name):
    rows = catalog.records(original)
    assert rows[3][0][47] == rows[3][0][49] == 0, name
    rows[3][0][47], rows[3][0][49] = 2, 1
    if name in ('p20xrp4', 'p20xrp4lcc'):
        links = [r for r in rows[10] if struct.unpack_from('<H', r, 7)[0] == 4]
        assert [struct.unpack_from('<H', r)[0] for r in links] == [4, 5], name
        assert [struct.unpack_from('<H', r, 5)[0] for r in links] == [2, 0], name
        for row, array in zip(links, (5, 6)):
            struct.pack_into('<H', row, 0, array)
    assert actual == binary.image(rows), (name, 'unexpected catalog change')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    installed = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal20xrp-startup-') as temp:
        work = Path(temp)
        entries = []
        for name in sorted(PAL20XRP_REPAIRED):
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

        # AMD Programmable Logic Handbook/Data Book (1988), pp.5-278 and
        # 5-280 through 5-283: the XOR precedes D, raw Q resets low, and
        # the fixed Q-bar output and feedback are independent of OE.
        for registers, lcc in itertools.product((4, 6, 8, 10), (False, True)):
            name = f'p20xrp{registers}' + ('lcc' if lcc else '')
            physical = lambda p: DIP24_TO_LCC[p] if lcc else p
            pins = list(range(23-(10-registers)//2, 13+(10-registers)//2, -1))
            loaded = []
            maps = {}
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
                    bits = fuses(work / 'test.jed')
                    key = phase, inverted
                    if key in maps:
                        assert maps[key] == bits, (name, key, 'library map difference')
                    else:
                        maps[key] = bits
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
                    si.write_text(header + '\n'.join(vectors) + '\n')
                    result = run('csim', ['-l', '-u', source, 'test'])
                    assert len(re.findall(r'^\d{4}:', result, re.M)) == len(vectors), result
                    for step in (0, len(vectors)-1):
                        wrong = vectors.copy()
                        wrong[step] = wrong[step][:-1] + ('H' if wrong[step][-1] == 'L' else 'L')
                        si.write_text(header + '\n'.join(wrong) + '\n')
                        assert 'user expected' in run('csim', ['-l', '-u', source, 'test'], 1)
            original = next(e['image'] for e in entries if e['name'] == name)
            check_pal20xrp_records(loaded[0], original, name)
            assert loaded[1] == installed[name], name
    print(f'PASS: {checks} PAL20XRP startup, polarity and feedback checks')


if __name__ == '__main__':
    main()
