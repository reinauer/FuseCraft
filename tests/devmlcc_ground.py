#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""LCC ground attributes must preserve pin 14 as an exported signal."""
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
from csim_pal20l2_package import check_pal20l2_records
from csim_ra10_startup import check_ra10_startup
from devpal20x import NAMES as PAL20X, audit as audit_pal20x
from devpal_fixed import NAMES as FIXED_PAL, audit as audit_fixed_pal
from devpal_complementary import audit as audit_complementary_pal

MLCC_GROUND = (
    'p14l8mlcc', 'p16l6mlcc', 'p18l4mlcc', 'p20c1mlcc', 'p20l2mlcc',
    'p20l8mlcc', 'p20r4mlcc', 'p20r6mlcc', 'p20r8mlcc', 'p20ra10slcc',
    'p20rs10mlcc', 'p20rs4mlcc', 'p20rs8mlcc', 'p20s10mlcc',
    'p20x10mlcc', 'p20x4mlcc', 'p20x8mlcc',
)


def check_mlcc_ground_records(actual, original, name):
    if name in ("p20x4mlcc", "p20x8mlcc", "p20x10mlcc"):
        from csim_pal20x_startup import check_pal20x_startup
        check_pal20x_startup(actual, original, name, reader=True)
        return
    rows = catalog.records(actual)
    old = catalog.records(original)
    assert old[3][0][2] == 14 and rows[3][0][2] == 15, name
    rows[3][0][2] = 14
    restored = binary.image(rows)
    if name == 'p20l2mlcc':
        check_pal20l2_records(restored, original)
    elif name == 'p20ra10slcc':
        check_ra10_startup(restored, original, name)
    else:
        assert restored == original, (name, 'unexpected catalog delta')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    models = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(
        (ROOT / 'devices/families/pal_shared.dev').read_text()))}
    ra10_models = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(
        (ROOT / 'devices/families/ra10.dev').read_text()))}
    checks = 0
    with tempfile.TemporaryDirectory(prefix='mlcc-ground-') as tmp:
        work = Path(tmp)
        names = (*MLCC_GROUND, 'p18l4lcc', 'p18l4')
        entries = []
        for name in names:
            entries.extend(catalog.entries(devcompile.compile_text(
                (ROOT / f'devices/cupl/{name}.dev').read_text())))
        archive = work / 'archive.dl'
        archive.write_bytes(catalog.pack_library(entries))

        def run(tool, args):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == 0, (name, tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        # Published MMI LCC maps place ground on 15 and supply on 28.
        # DIP and JEDEC LCC maps retain their separate assignments.
        for name in names:
            loaded, programming = [], []
            ground = 15 if name in MLCC_GROUND else 14 if name.endswith('lcc') else 12
            supply = 24 if name == 'p18l4' else 28
            input_pin = 14 if name in MLCC_GROUND else 13 if name.endswith('lcc') else 11
            output_pin = 19 if name == 'p18l4' else 23
            registered = name.startswith(('p20r', 'p20x'))
            for source in (archive, library):
                image = work / (source.stem + '.image')
                run('devlib_read_test', [source, name, image])
                loaded.append(image.read_bytes())
                rows = catalog.records(loaded[-1])
                assert rows[3][0][2:4] == bytes((ground, supply)), name
                assert any(struct.unpack_from('<H', p, 2)[0] == ground and p[5] == 2 for p in rows[6]), name
                text = (f'Name test;Device {name};pin {input_pin}=a;pin {output_pin}=q;'
                        f'q{".d" if registered else ""}=a;')
                if registered:
                    text += f'pin {2 if name == "p20ra10slcc" else 1}=clk;pin 16=oe;'
                if name == 'p20ra10slcc':
                    text += "q.ck=clk;q.ar='b'0;q.ap='b'0;q.oe='b'1;"
                (work / 'test.pld').write_text(text)
                run('cupl', ['-jaxcm0', '-u', source, 'test.pld'])
                pds = (work / 'test.pds').read_text()
                ports = pds.split('CHIP ', 1)[1].split('\n', 1)[1].split('EQUATIONS', 1)[0].split()
                assert ports[ground - 1] == 'GND' and ports[supply - 1] == 'VCC', (name, ports)
                assert ports[input_pin - 1] == 'a', (name, ports)
                programming.append(re.findall(rb'L\d+\s+[01\s]+\*', (work / 'test.jed').read_bytes()))
            if name in FIXED_PAL:
                original = next(e['image'] for e in entries if e['name'] == name)
                audit_fixed_pal(loaded[1], original, name)
            elif name == 'p20c1mlcc':
                original = next(e['image'] for e in entries if e['name'] == name)
                check_mlcc_ground_records(loaded[0], original, name)
                audit_complementary_pal(loaded[1], original, name)
            elif name in PAL20X:
                original = next(e['image'] for e in entries if e['name'] == name)
                check_mlcc_ground_records(loaded[0], original, name)
                audit_pal20x(loaded[1], original, name)
            elif name in models:
                original = next(e['image'] for e in entries if e['name'] == name)
                check_mlcc_ground_records(loaded[0], original, name)
                assert loaded[1] == catalog.preserve_compatibility(models[name], original), name
            elif name in ra10_models:
                original = next(e['image'] for e in entries if e['name'] == name)
                check_mlcc_ground_records(loaded[0], original, name)
                assert loaded[1] == catalog.preserve_compatibility(ra10_models[name], original), name
            else:
                assert loaded[0] == loaded[1], name
            assert programming[0] == programming[1], name
    print(f'PASS: {checks} MLCC ground and netlist checks')


if __name__ == '__main__':
    main()
