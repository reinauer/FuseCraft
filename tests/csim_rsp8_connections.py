#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20RSP8 clock and enable endpoints, including archival libraries."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog


def check_rsp8_records(actual, original, name):
    rows = catalog.records(original)
    old, new = (19, 18) if name.endswith('lcc') else (16, 15)
    for group in (1, 2):
        matches = [r for r in rows[10] if struct.unpack_from('<HH', r) == (4, old)
                   and r[5] == 1 and struct.unpack_from('<H', r, 7)[0] == group]
        assert len(matches) == 2 and matches[0] == matches[1], (name, group)
        struct.pack_into('<H', matches[1], 2, new)
    assert actual == binary.image(rows), (name, 'unexpected catalog change')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    models = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(
        (ROOT / 'devices/families/pal_shared.dev').read_text()))}
    checks = 0
    with tempfile.TemporaryDirectory(prefix='rsp8-connections-') as temp:
        work = Path(temp)
        entries = []
        for name in ('p20rsp8', 'p20rsp8lcc'):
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

        for name in ('p20rsp8', 'p20rsp8lcc'):
            pins = list(range(22, 14, -1))
            clk, oe, a = 1, 13, 2
            if name.endswith('lcc'):
                pins = [DIP24_TO_LCC[p] for p in pins]
                clk, oe, a = (DIP24_TO_LCC[p] for p in (clk, oe, a))
            loaded = []
            for source in (archive, library):
                image = work / (source.stem + '.image')
                run('devlib_read_test', [source, name, image])
                loaded.append(image.read_bytes())
                for low in (False, True):
                    text = f'Name test; Device {name}; pin {clk}=clk; pin {oe}=oe; pin {a}=a;'
                    for i, pin in enumerate(pins):
                        text += f'pin {pin}={"!" if low else ""}q{i};q{i}.d=a;'
                    (work / 'test.pld').write_text(text)
                    run('cupl', ['-jaxm0', '-u', source, 'test.pld'])
                    header = 'ORDER:clk,oe,a,' + ','.join(f'q{i}' for i in range(8)) + ';\nVECTORS:\n'
                    vectors = ['C00'+'L'*8, '001'+'L'*8, 'C01'+'H'*8, '010'+'Z'*8,
                               'C10'+'Z'*8, '001'+'L'*8, 'C01'+'H'*8]
                    (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                    run('csim', ['-l', '-u', source, 'test'])
                    vectors[-1] = vectors[-1][:-1] + 'L'
                    (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                    assert 'user expected' in run('csim', ['-l', '-u', source, 'test'], 1)
            original = next(e['image'] for e in entries if e['name'] == name)
            check_rsp8_records(loaded[0], original, name)
            assert loaded[1] == catalog.preserve_compatibility(models[name], original), name
    print(f'PASS: {checks} PAL20RSP8 connection checks')


if __name__ == '__main__':
    main()
