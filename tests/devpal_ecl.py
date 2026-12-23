#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check paired product-bank lowering, routing capacity and fuse plots."""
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
from devlang.compare import canonical, u16
from csim_fixed_pal import DIP24_TO_LCC
from csim_pal_ecl import COLUMNS, OUTPUTS
from defects import fuses

NAMES = {'p1020p8', 'p1020p8lcc'}


def compare_records(actual, original, name):
    a, _ = canonical(actual, repairs=False, family='pal_steering')
    b, _ = canonical(original, repairs=False, family='pal_steering')
    assert u16(b[3][0], 0) == 6 and u16(b[3][0], 37) == 40
    struct.pack_into('<H', b[3][0], 0, 1)
    struct.pack_into('<H', b[3][0], 37, 32)
    # Freeze both reviewed old programs. New programs use explicit package
    # labels and independently checked logic, polarity and steering fields.
    digest = ('4ab3a955cd64add25dc6a414ea7b83bf1f2ec9893eb77cdddd31ffd0a01a76dd' if name.endswith('lcc') else
              '2802a635d3545982092da41ee0a83171494696b23443bfbfe133aab5f5714859')
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == digest
    b[8] = a[8]
    assert a == b, (name, [i for i in range(13) if a[i] != b[i]])


def main():
    bindir = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else None
    text = (ROOT / 'devices/families/pal_ecl.dev').read_text()
    descriptions = {h['mnemonic']: h for h in model.models(syntax.parse(text))}
    new = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(text))}
    archived = devcompile.compile_directory(ROOT / 'devices', NAMES, hardware=False)
    old = {e['name']: e['image'] for e in catalog.entries(archived)}
    assert set(new) == set(descriptions) == NAMES
    for name, h in descriptions.items():
        compare_records(new[name], old[name], name)
        assert set(h['fuse_owners']) == set(range(1352))
        assert tuple(h['sources']) == COLUMNS
        assert tuple(c['pin'] for b in h['banks'] for c in b['cells']) == OUTPUTS
        assert [b['products'].first_fuse for b in h['banks']] == [0, 320, 640, 960]
        assert [b['routing'].first_fuse for b in h['banks']] == [1288, 1304, 1320, 1336]
    invalid = [('first_fuse = 1288', 'first_fuse = 1287'), ('fuses = 1352', 'fuses = 1353'),
               ('rows(logic, first_row, 8)', 'rows(logic, first_row, 7)'),
               ('first_row = 8 left_pin', 'first_row = 0 left_pin'),
               ('right_pin = 5', 'right_pin = 4'), ('selection = exclusive', 'selection = shared'),
               ('normal = 0', 'normal = 1'), ('polarity_fuse = 1280', 'polarity_fuse = 1281'),
               ('feedback = pin_level(left_pin)', 'feedback = sum'),
               ('[2..7, 9..14, 16..21, 23..28]', '[2..7, 9..14, 16..22, 24..28]')]
    for before, after in invalid:
        assert before in text
        try:
            devcompile.compile_text(text.replace(before, after, 1))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted malformed steering model', after))
    if not bindir:
        print('PASS: two steering PAL models, full fuse ownership and reviewed archival differences')
        return
    env = dict(os.environ, FUSECRAFT_SHARE=str(bindir.parent / 'share/fusecraft'))
    env.pop('LIBCUPL', None)
    with tempfile.TemporaryDirectory(prefix='devpal-ecl-') as tmp:
        root = Path(tmp)
        libraries = {'hardware': root / 'hardware.dl', 'archive': root / 'archive.dl'}
        libraries['hardware'].write_bytes(catalog.pack_library([dict(name=n, image=b) for n, b in new.items()]))
        libraries['archive'].write_bytes(archived)
        def run(tool, args, work, expected=0):
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            assert p.returncode == expected, (work.name, tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr
        for name in sorted(NAMES):
            physical = lambda p: DIP24_TO_LCC[p] if name.endswith('lcc') else p
            image = root / (name + '.image')
            run('devlib_read_test', [libraries['hardware'], name, image], root)
            assert image.read_bytes() == new[name]
            for pin, inverse in itertools.product([p for p in COLUMNS if p not in OUTPUTS], (0, 1)):
                source = f'Name test; Device {name}; pin {physical(pin)}=a;'
                for i, output in enumerate(OUTPUTS):
                    source += f'pin {physical(output)}={"!" if i%2 else ""}q{i};q{i}={"!" if inverse else ""}a;'
                maps = []
                for kind, library in libraries.items():
                    work = root / f'{name}-{pin}-{inverse}-{kind}'
                    work.mkdir()
                    (work / 'test.pld').write_text(source)
                    run('cupl', ['-jaxfm0', '-u', library, 'test.pld'], work)
                    bits = fuses(work / 'test.jed')
                    maps.append(bits)
                    assert bits[1280:1288] == [i%2 for i in range(8)]
                    header = 'ORDER:a,' + ','.join(f'q{i}' for i in range(8)) + ';\nVECTORS:\n'
                    vectors = [str(a) + 'LH'[a^inverse]*8 for a in (0, 1, 0)]
                    (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                    for flag in ('-l', '-fl'):
                        run('csim', [flag, '-u', library, 'test'], work)
                    if kind == 'hardware':
                        plot = (work / 'test.doc').read_text()
                        assert list(map(int, re.findall(r'Pin #\s*(\d+)', plot))) == [physical(p) for p in OUTPUTS]
                        rows = re.findall(r'^\s*(\d{5})\s+([x-]{40})\s+(\d{5})\s+([x-]{2})\s*$', plot, re.M)
                        assert [(int(a), int(b)) for a, _, b, _ in rows] == [(40*r, 1288+2*r) for r in range(32)]
                        for a, and_bits, b, route_bits in rows:
                            assert [int(v == '-') for v in and_bits] == bits[int(a):int(a)+40]
                            assert [int(v == '-') for v in route_bits] == bits[int(b):int(b)+2]
                        pol = re.findall(r'(\d{5})\s+Pol\s+([x-])', plot)
                        assert [(int(a), int(v == '-')) for a, v in pol] == [(1280+i, i%2) for i in range(8)]
                        vectors[-1] = vectors[-1][:-1] + ('H' if vectors[-1][-1] == 'L' else 'L')
                        (work / 'test.si').write_text(header + '\n'.join(vectors) + '\n')
                        for flag in ('-l', '-fl'):
                            assert 'user expected' in run('csim', [flag, '-u', library, 'test'], work, 1)
                assert maps[0] == maps[1], (name, pin, inverse)
            # Eight non-combinable parity cubes fit in a bank. Exclusive
            # steering prevents sharing them with the other output.
            cubes = [' & '.join(('!' if not (value >> i) & 1 else '') + f'a{i}' for i in range(4))
                     for value in range(16) if value.bit_count() % 2 == 0]
            work = root / f'{name}-full-array'
            work.mkdir()
            source = f'Name test; Device {name}; ' + ''.join(
                f'pin {physical(p)}=a{i};' for i, p in enumerate((1, 2, 3, 9)))
            for bank in range(4):
                source += f'\npin {physical(OUTPUTS[2*bank])}=q{bank}; q{bank}=' + ' # '.join(cubes) + ';'
            (work / 'test.pld').write_text(source)
            run('cupl', ['-jm0', '-u', libraries['hardware'], 'test.pld'], work)
            bits = fuses(work / 'test.jed')
            assert all(bits[40*r:40*(r+1)].count(0) == 4 for r in range(32))
            assert bits[1288:] == [0, 1] * 32
            for bank in range(4):
                work = root / f'{name}-capacity-{bank}'
                work.mkdir()
                source = f'Name test; Device {name}; ' + ''.join(
                    f'pin {physical(p)}=a{i};' for i, p in enumerate((1, 2, 3, 9)))
                source += f'pin {physical(OUTPUTS[2*bank])}=q; q=' + ' # '.join(cubes) + ';'
                (work / 'test.pld').write_text(source)
                run('cupl', ['-jm0', '-u', libraries['hardware'], 'test.pld'], work)
                source += f'pin {physical(OUTPUTS[2*bank+1])}=r; r=' + ' # '.join(cubes) + ';'
                (work / 'test.pld').write_text(source)
                run('cupl', ['-jm0', '-u', libraries['hardware'], 'test.pld'], work, 1)
    print('PASS: two steering PAL models, 48 matching compiled designs, simulations, plots and shared-bank limits')


if __name__ == '__main__':
    main()
