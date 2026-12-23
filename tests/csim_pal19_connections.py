#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL19 input-clock endpoints and independently driven register traces."""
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

PAL19_LCC = {f'p19{kind}{storage}lcc' for kind in ('l8', 'r4', 'r6', 'r8')
             for storage in ('r', 't')}


def check_pal19_records(actual, original, name):
    rows = catalog.records(original)
    matches = [r for r in rows[10] if struct.unpack_from('<HH', r) == (2, 2)
               and r[5] in (0x17, 0x18)]
    assert len(matches) == 1, name
    struct.pack_into('<H', matches[0], 2, 3)
    assert actual == binary.image(rows), (name, 'unexpected catalog change')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal19-connections-') as temp:
        work = Path(temp)
        names = sorted(PAL19_LCC | {n[:-3] for n in PAL19_LCC})
        entries = []
        for name in names:
            entries.extend(catalog.entries(devcompile.compile_text(
                (ROOT / f'devices/cupl/{name}.dev').read_text())))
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

        for name in names:
            physical = lambda p: DIP24_TO_LCC[p] if name.endswith('lcc') else p
            loaded = []
            for source in (archive, library):
                image = work / (source.stem + '.image')
                run('devlib_read_test', [source, name, image])
                loaded.append(image.read_bytes())
                rows = catalog.records(loaded[-1])
                # Every stored input must find exactly one own connection.
                for pin in rows[6]:
                    if pin[4] in (0x17, 0x18):
                        own = [r for r in rows[10] if r[:4] == pin[:4] and r[5] == pin[4]]
                        assert len(own) == 1, (name, pin.hex())
                if 't' in name:
                    continue
                for pin in [*range(2, 12), 23]:
                    registered = not name.startswith('p19l8')
                    out = 19 if registered else 22
                    text = (f'Name test; Device {name}; pin {physical(pin)}=a; '
                            f'pin {physical(14)}=ic; pin {physical(out)}=q; '
                            f'q{".d" if registered else ""}=a.dq;')
                    if registered:
                        text += f'pin {physical(1)}=oc; pin {physical(13)}=oe;'
                        order = 'a,ic,oc,oe,q'
                        vectors = ['0C00*', '00C0L', '1000L', '1C00L',
                                   '10C0H', '0000H', '0C00H', '00C0L']
                    else:
                        text += "q.oe='b'1;"
                        order = 'a,ic,q'
                        vectors = ['0CL', '10L', '1CH', '00H', '0CL']
                    (work / 'test.pld').write_text(text)
                    run('cupl', ['-jaxm0', '-u', source, 'test.pld'])
                    si = work / 'test.si'
                    header = f'ORDER:{order};\nVECTORS:\n'
                    for flags in ('-l', '-fl'):
                        si.write_text(header + '\n'.join(vectors) + '\n')
                        run('csim', [flags, '-u', source, 'test'])
                        wrong = vectors.copy()
                        wrong[-1] = wrong[-1][:-1] + 'H'
                        si.write_text(header + '\n'.join(wrong) + '\n')
                        assert 'user expected' in run('csim', [flags, '-u', source, 'test'], 1)
            from devpal19 import audit
            original = next(e['image'] for e in entries if e['name'] == name)
            if name in PAL19_LCC:
                check_pal19_records(loaded[0], original, name)
            else:
                assert loaded[0] == original, name
            audit(loaded[1], original, name)
    print(f'PASS: {checks} PAL19 input-clock checks')


if __name__ == '__main__':
    main()
