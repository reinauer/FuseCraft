#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit shared PAL sums, archival bytes, native maps and generated plots."""
import hashlib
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
from devlang import binary, catalog, model, syntax
from devlang.compare import images, u16
from csim_pal_complementary import NAMES, geometry, row
from defects import fuses

PLOTS = {
    'p16c1': '54b956027cdb552c4836a0413be9750442995bf1a46af492a6f83db17d0ca454',
    'p20c1': '279d5a0f43cd652733ea1eef85c90ff4258725929c06f7da6b05330468e8cec3',
    'p20c1lcc': 'ad0fa855cd0cfc3d9c2095cf26d17c81471ab9736e201c2a9a349ed4aa1ce74b',
    'p20c1mlcc': '211fda63983b45267b258b197c5c9176a1f916783e64cc488ad827acfb3f1c9e',
}


def audit(new, old, name):
    a = catalog.records(catalog.preserve_compatibility(new, old, name))
    b = catalog.records(old)
    assert u16(b[3][0], 0) == (8 if name.endswith('mlcc') else 7)
    assert u16(a[3][0], 0) == 1
    struct.pack_into('<H', b[3][0], 0, 1)
    assert u16(b[3][0], 37) == 40 and u16(a[3][0], 37) == 16
    struct.pack_into('<H', b[3][0], 37, 16)
    assert b[3][0][9:11] == bytes((0, 2)) and a[3][0][9:11] == bytes(2)
    b[3][0][10] = 0  # These devices have no PROM data field.
    if name.endswith('mlcc'):
        assert b[3][0][2] == 14 and a[3][0][2] == 15
        b[3][0][2] = 15  # Match the already-correct ground pin record.
    assert [u16(r, 0) for r in b[6]] == list(range(1, len(b[6]) + 1))
    b[6].sort(key=lambda r: u16(r, 2))
    for line, record in enumerate(b[6], 1):
        struct.pack_into('<H', record, 0, line)
    if name != 'p16c1':
        # This pinless ARRAY annotation cannot select output polarity;
        # the two active output nodes retain their opposite polarities.
        assert len(b[7]) == 3 and b[7][0][4:6] == bytes((14, 1))
        assert u16(b[7][0], 2) == 0 and not b[7][0][37]
        b[7][0][5] = 0
        b[7][1:] = sorted(b[7][1:], key=lambda r: u16(r, 2))
    assert b[11] == [bytes(24)] and not a[11]
    b[11] = []
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == PLOTS[name]
    assert a[8]
    a[8] = b[8] = []  # Native plots below check every label/address/bit.
    assert a == b, (name, 'unreviewed complementary PAL record difference')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    text = (ROOT / 'devices/families/pal_complementary.dev').read_text()
    models = {h['mnemonic']: h for h in model.models(syntax.parse(text))}
    data = devcompile.compile_text(text)
    generated = images(data)
    old_data = devcompile.compile_directory(ROOT / 'devices', sorted(NAMES), hardware=False)
    original = images(old_data)
    default = images(library.read_bytes())
    assert set(models) == set(generated) == set(original) == NAMES
    for name, h in models.items():
        columns, positive, negative, pins = geometry(name)
        width = len(columns) * 2
        assert h['package'].pins == pins and h['array'].columns == width
        assert set(h['fuse_owners']) == set(range(16 * width))
        assert h['products'].first_row == 0 and h['products'].count == 16
        assert all(o['products'] is h['products'] for o in h['outputs'])
        assert {h['package'].number(o['pin']): o['polarity'] for o in h['outputs']} == {
            positive: 'active_high', negative: 'active_low'}
        assert {h['package'].number(p): pair for p, pair in h['columns'].items()} == {
            p: (2 * i, 2 * i + 1) for i, p in enumerate(columns)}
        audit(generated[name], original[name], name)
        assert default[name] == catalog.preserve_compatibility(generated[name], original[name], name)
        records = catalog.records(original[name])
        def identity(r):
            return u16(r, 0), 0 if r[4] == binary.ARRAY else u16(r, 2), r[4]
        widths = {identity(r): 41 + 37 * i for i, r in enumerate(records[7])}
        for r in records[7]:
            r[26] = widths[identity(r)]
        records[7].reverse()
        attached = catalog.records(catalog.preserve_compatibility(generated[name], binary.image(records), name))
        assert all(r[26] == widths[identity(r)] for r in attached[7])
    bad = [('rows(logic, 0, 16)', 'rows(logic, 0, 15)'),
           ('rows(logic, 0, 16)', 'rows(logic, 1, 16)'),
           ('source = sum', 'source = state.q'), ('enable = always', 'enable = pin(1)'),
           ('polarity = active_high', 'polarity = active_low'),
           ('pin 16 { source', 'pin 15 { source'), ('ground = 10', 'ground = 9'),
           ('fuses = 512', 'fuses = 513'), ('columns = 32', 'columns = 34'),
           ('high = 2 low = 3', 'high = 0 low = 1'),
           ('unconnected = [1, 8, 15, 22]', 'unconnected = [1, 8, 15, 23]'),
           ('unconnected = [1, 8, 15, 22]\n        ground = []',
            'unconnected = [8, 15, 22]\n        ground = [1]'),
           ('unconnected = [1, 8, 15, 22]\n        ground = [] supply = []',
            'unconnected = [8, 15, 22]\n        ground = [] supply = [1]')]
    for before, after in bad:
        assert before in text
        try:
            devcompile.compile_text(text.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted invalid shared PAL description', after))
    checks = designs = capacities = 0
    with tempfile.TemporaryDirectory(prefix='devpal-complementary-') as temp:
        root = Path(temp)
        explicit, archive = root / 'model.dl', root / 'archive.dl'
        explicit.write_bytes(data)
        archive.write_bytes(old_data)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name in sorted(NAMES):
            columns, positive, negative, pins = geometry(name)
            width = 2 * len(columns)
            work = root / name
            work.mkdir()
            loaded = work / 'loaded.image'
            run('devlib_read_test', [library, name, loaded], work)
            assert loaded.read_bytes() == default[name]
            # Each input literal feeds both complementary pads. Compile
            # with all three libraries and compare the entire raw map.
            for pair, pin in enumerate(columns):
                for phase in (0, 1):
                    body = (f'Name test;Device {name};pin {pin}=a;pin {positive}=q;'
                            f'pin {negative}=!n;q={"!" if phase else ""}a;n={"!" if phase else ""}a;')
                    expected = [0] * (16 * width)
                    row(expected, width, 0, 2 * pair + phase)
                    for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                        target = work / label
                        target.mkdir(exist_ok=True)
                        (target / 'test.pld').write_text(body.replace(';', ';\n'))
                        run('cupl', ['-jafm0', '-u', lib, 'test.pld'], target)
                        bits = fuses(target / 'test.jed')
                        assert bits == expected, (name, pin, phase, label)
                        vectors = [str(a) + 'LH'[a ^ phase] * 2 for a in (0, 1, 0)]
                        (target / 'test.si').write_text('ORDER:a,q,n;\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                        for flags in ('-l', '-fl'):
                            run('csim', [flags, '-u', lib, 'test'], target)
                        if label != 'archive':
                            plot = (target / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                            assert re.findall(r'Pin #(\d+)', plot) == [str(positive)]
                            printed = re.findall(r'\b(\d{5})\s+([x-]+)', plot)
                            assert len(printed) == 16
                            for index, (address, chars) in enumerate(printed):
                                assert int(address) == index * width
                                assert chars == ''.join('x-'[v] for v in bits[index * width:(index + 1) * width])
                        designs += 1
            # A complete 16-minterm parity sum must fit both pads. There
            # is one shared pool; complementary outputs do not double it.
            terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}' for bit in range(6))
                     for value in range(64) if value.bit_count() % 2]
            base = (f'Name test;Device {name};pin {positive}=q;pin {negative}=!n;' +
                    ''.join(f'pin {pin}=a{i};' for i, pin in enumerate(columns[:6])))
            maps = []
            for lib in (explicit, archive):
                expression = ' #\n'.join(terms[:16])
                (work / 'test.pld').write_text((base + f'q={expression};n={expression};').replace(';', ';\n'))
                run('cupl', ['-jm0', '-u', lib, 'test.pld'], work)
                maps.append(fuses(work / 'test.jed'))
            assert maps[0] == maps[1]
            expression = ' #\n'.join(terms[:17])
            (work / 'test.pld').write_text((base + f'q={expression};n={expression};').replace(';', ';\n'))
            assert 'product terms' in run('cupl', ['-jm0', '-u', explicit, 'test.pld'], work, 1).lower()
            capacities += 1
    print(f'PASS: {len(models)} complementary PAL models, {designs} native maps, '
          f'{capacities} shared-capacity boundaries, {len(bad)} invalid descriptions, {checks} checks')


if __name__ == '__main__':
    main()
