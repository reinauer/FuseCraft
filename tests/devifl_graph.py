#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check IFL family images and frozen native compiler output across libraries."""
import hashlib
import itertools
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import catalog, model, syntax
from defects import fuses


def abs_payload(path):
    data = bytearray(path.read_bytes())
    # abs.c copies the directory entry into CF_HDR_DEVICE at offset 0x65.
    # A standalone library changes its directory flags and image file offset;
    # retain the size, name, and every other header and expression byte.
    data[0x65 + 0x11] = 0
    data[0x65 + 0x16:0x65 + 0x1a] = bytes(4)
    return data


def main():
    bindir = Path(sys.argv[1]).resolve()
    fixtures = json.loads((ROOT / 'tests/data/native_ifl.json').read_text())
    expected_names = set(fixtures['cases'])
    assert len(expected_names) == 32
    entries, models = [], {}
    for path in sorted((ROOT / 'devices/families').glob('native_ifl_*.dev')):
        source = path.read_text()
        entries.extend(catalog.entries(devcompile.compile_text(source)))
        models.update((m['mnemonic'], m) for m in model.models(syntax.parse(source)))
    assert len(entries) == len(expected_names)
    assert {e['name'] for e in entries} == expected_names
    generated = catalog.pack_library(entries)
    archived = devcompile.compile_directory(ROOT / 'devices', sorted(expected_names),
                                            hardware=False)
    new = {e['name']: e['image'] for e in entries}
    old = {e['name']: e['image'] for e in catalog.entries(archived)}
    for name in expected_names:
        # No field, capacity, sentinel, record order or plot byte is excluded.
        assert new[name] == old[name], name
        assert hashlib.sha256(new[name]).hexdigest() == fixtures['image_sha256'][name]
        assert models[name]['architecture'] == 'native_graph'
    env = dict(os.environ, FUSECRAFT_SHARE=str(bindir.parent / 'share/fusecraft'))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    checks, maps, independent, native_abs, rejected = 0, 0, 0, 0, 0
    with tempfile.TemporaryDirectory(prefix='devifl-graph-') as directory:
        root = Path(directory)
        libraries = {'default': bindir.parent / 'share/fusecraft/fusecraft.dl',
                     'model': root / 'model.dl', 'archive': root / 'archive.dl'}
        libraries['model'].write_bytes(generated)
        libraries['archive'].write_bytes(archived)

        def run(tool, args, work, expected=0):
            nonlocal checks
            suffix = '.exe' if os.name == 'nt' else ''
            result = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)],
                                    cwd=work, env=env, capture_output=True, text=True,
                                    timeout=30)
            checks += 1
            assert result.returncode == expected, (work.name, args, result.returncode,
                                                    result.stdout, result.stderr)
            return result.stdout + result.stderr

        for name in sorted(expected_names):
            assert len(fixtures['cases'][name]) == 6, name
            for kind, library in libraries.items():
                work = root / f'{name}-{kind}'
                work.mkdir()
                run('devlib_read_test', [library, name, work / 'read.image'], work)
                assert (work / 'read.image').read_bytes() == old[name], (name, kind)
                for case in fixtures['cases'][name]:
                    (work / 'fixture.pld').write_text(case['source'])
                    # MAPL invokes a separate mapl2jed program for JEDEC output.
                    # Exercise its native compiler through the complete ABS image.
                    flags = '-afm0' if name.startswith('mapl') else '-jafm0'
                    result = run('cupl', [flags, '-u', library, 'fixture.pld'], work,
                                 case.get('returncode', 0))
                    if 'returncode' in case:
                        assert case['diagnostic'] in result.lower(), (name, kind, result)
                        rejected += 1
                        continue
                    if case['format'] == 'abs':
                        payload = abs_payload(work / 'fixture.abs')
                        native_abs += 1
                    else:
                        payload = bytes(fuses(work / 'fixture.jed'))
                        maps += 1
                    assert len(payload) == case['size'], (name, kind, case['source'])
                    assert hashlib.sha256(payload).hexdigest() == case['sha256'], (
                        name, kind, case['source'])
        # F502 has a distinct 26-column clock plane. Its D-register data
        # products use the 160-column plane and invert the source literal.
        # Exercise both ends of the alternate input view for all eight D
        # cells, constructing the complete map from these fixed coordinates.
        data_rows = (6656, 6496, 8096, 8256, 15296, 15616, 17056, 17376)
        for cell, clock_pin, data_inverse, clock_inverse in itertools.product(
                range(8), (17, 18), (0, 1), (0, 1)):
            source = ('Name fixture;Device f502;pin 53=a;'
                      f'pin {clock_pin}=c;pinnode {77 + cell}=q;'
                      f'q.d={"!" if data_inverse else ""}a;'
                      f'q.ck={"!" if clock_inverse else ""}c;\n')
            expected = [0] * 23464
            clock_start = 26 + 52 * cell
            expected[clock_start:clock_start + 26] = [1] * 26
            expected[clock_start + 22 + 2 * (clock_pin - 17) + clock_inverse] = 0
            start = data_rows[cell]
            expected[start:start + 160] = [1] * 160
            expected[start + 1 - data_inverse] = 0
            for kind, library in libraries.items():
                work = root / f'f502-{kind}'
                (work / 'fixture.pld').write_text(source)
                run('cupl', ['-jafm0', '-u', library, 'fixture.pld'], work)
                assert fuses(work / 'fixture.jed') == expected, (kind, source)
                independent += 1
    print(f'PASS: 32 exact IFL images, {maps} frozen full fuse maps, '
          f'{independent} independently predicted maps, {native_abs} ABS images, '
          f'{rejected} capacity rejections, {checks} native checks')


if __name__ == '__main__':
    main()
