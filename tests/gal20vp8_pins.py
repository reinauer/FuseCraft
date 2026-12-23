#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""GAL20VP8 PLCC package endpoints and matching DIP/PLCC compilation."""
import itertools
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC
from defects import fuses

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog

VP8_PLCC = ('g20vp8lcc', 'g20vp8malcc', 'g20vp8mslcc', 'g20vp8slcc')


def corrected(original):
    rows = catalog.records(original)
    rows[3][0][2:4] = bytes((21, 7))
    for section in (6, 7, 10):
        for row in rows[section]:
            pin = struct.unpack_from('<H', row, 2)[0]
            if 1 <= pin <= 28:
                struct.pack_into('<H', row, 2, (pin+6)%28+1)
    for row in rows[8]:
        if row[9] == 14 and struct.unpack_from('<I', row, 11)[0] == 2:
            pin = struct.unpack_from('<I', row, 15)[0]
            assert pin in (13, 19), pin
            struct.pack_into('<I', row, 15, pin+7)
    return binary.image(rows)


def check_vp8_pins(actual, original, name):
    assert actual == corrected(original), (name, 'unexpected catalog change')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    from devvp8 import compare_records, descriptions
    hardware = descriptions()
    generated = {n: binary.image(binary.sections(h, ())) for n, h in hardware.items()}
    all_originals = {e['name']: e['image'] for e in catalog.entries(
        devcompile.compile_directory(ROOT / 'devices', hardware, hardware=False))}
    checks = 0
    with tempfile.TemporaryDirectory(prefix='vp8-pins-') as temp:
        root = Path(temp)
        originals = []
        for name in VP8_PLCC:
            originals.extend(catalog.entries(devcompile.compile_text(
                (ROOT / f'devices/cupl/{name}.dev').read_text())))
        archive = root / 'archive.dl'
        archive.write_bytes(catalog.pack_library(originals))
        originals = {e['name']: e for e in originals}
        for source in (library, archive):
            assert source.exists()

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name in VP8_PLCC:
            images = []
            for source in (library, archive):
                image = root / (source.stem+'.image')
                run('devlib_read_test', [source, name, image], root)
                images.append(image.read_bytes())
                if source == archive:
                    check_vp8_pins(images[-1], originals[name]['image'], name)
                else:
                    compare_records(images[-1], originals[name]['image'], hardware[name],
                                    generated, all_originals)
            entry = dict(originals[name], image=images[0])
            fixed = root / 'fixed.dl'
            fixed.write_bytes(catalog.pack_library([entry]))
            image = root / 'fixed.image'
            run('devlib_read_test', [fixed, name, image], root)
            assert image.read_bytes() == images[0], 'reader repair was not idempotent'

        # Lattice GAL20VP8 data sheet pages1,5,7,9: DIP6/18 power maps to
        # PLCC7/21; DIP1 clock and DIP12 OE map to PLCC2/14. Data columns,
        # product rows and selector bits are otherwise identical.
        outputs = (22, 21, 20, 19, 17, 16, 15, 14)
        inputs = (1, 2, 3, 4, 5, 7, 8, 9, 10, 11, 12, 13, 23, 24)
        for mode, automatic in itertools.product(('s', 'ma', 'ms'), (False, True)):
            for pin, output in itertools.product(inputs, outputs):
                if mode == 'ms' and pin in (1, 12):
                    continue
                enable = 24 if pin != 24 else 23
                programs = []
                for package, source in (('', library), ('lcc', library), ('lcc', archive)):
                    name = 'g20vp8' + ('' if automatic else mode) + package
                    work = root / f'{mode}-{automatic}-{pin}-{output}-{package}-{source.stem}'
                    work.mkdir()
                    physical = lambda p: DIP24_TO_LCC[p] if package else p
                    text = f'Name test; Device {name}; pin {physical(pin)}=a; pin {physical(output)}=q;'
                    if mode == 'ms':
                        text += f'pin {physical(1)}=clock;pin {physical(12)}=enable;q.d=a;'
                        order, vectors = ['clock', 'enable', 'a', 'q'], ['000H', 'C00L', 'C01H', '001H', 'C11Z', 'C00L']
                    elif mode == 'ma':
                        text += f'pin {physical(enable)}=enable;q=a;q.oe=enable;'
                        order, vectors = ['enable', 'a', 'q'], ['00Z', '10L', '11H', '01Z', '10L']
                    else:
                        text += 'q=a;'
                        order, vectors = ['a', 'q'], ['0L', '1H', '0L']
                    (work / 'test.pld').write_text(text)
                    plot = pin == (2 if mode == 'ms' else 1) and output == outputs[0]
                    run('cupl', ['-jaxfm0' if plot else '-jaxm0', '-u', source, 'test.pld'], work)
                    if plot:
                        doc = (work / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                        labels = list(map(int, re.findall(r'Pin #\s*(\d+)', doc)))
                        assert labels == [physical(p) for p in outputs], (name, labels)
                    programs.append(fuses(work / 'test.jed'))
                    header = 'ORDER:' + ','.join(order) + ';\nVECTORS:\n'
                    (work / 'test.si').write_text(header+'\n'.join(vectors)+'\n')
                    result = run('csim', ['-l', '-u', source, 'test'], work)
                    assert len(re.findall(r'^\d{4}:', result, re.M)) == len(vectors)
                    wrong = vectors.copy()
                    wrong[-1] = wrong[-1][:-1]+('H' if wrong[-1][-1] == 'L' else 'L')
                    (work / 'test.si').write_text(header+'\n'.join(wrong)+'\n')
                    assert 'user expected' in run('csim', ['-l', '-u', source, 'test'], work, 1)
                assert programs[0] == programs[1] == programs[2], (mode, automatic, pin, output)
    print(f'PASS: {checks} GAL20VP8 package checks')


if __name__ == '__main__':
    main()
