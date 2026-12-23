#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""G8 model, complete fuse ownership, archival bytes and native plots."""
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
from devlang.hardware import Feedback, Mux, Register
from defects import fuses

NAMES = ('p1020g8', 'p1020g8lcc')
OUTPUTS = (4, 5, 7, 8, 17, 18, 20, 21)
COLUMNS = (2, 1, 3, 4, 9, 5, 10, 7, 11, 8, 13, 17, 14, 18, 15, 20, 16, 21, 22, 23)
MAP = [0, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
       16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28]


def compare_records(actual, original, name, metadata=False):
    a, b = catalog.records(actual), catalog.records(original)
    assert b[3][0][0] == 2 and b[3][0][10] == 8 and b[3][0][37] == 40
    b[3][0][0], b[3][0][10], b[3][0][37] = 1, 0, 32
    if not metadata:
        for field in catalog.ATTRIBUTES['compatibility']:
            b[3][0][field.offset:field.offset + field.width] = bytes(field.width)
    for row in b[7]:
        if row[4] == 28:
            assert row[5] in (6, 7)
            row[4] = 0 if row[5] == 6 else 28
            row[5] = 2
        if not metadata:
            row[26] = 0
    if name.endswith('lcc'):
        assert b[6][1][2] == b[10][0][2] == 1
        assert b[6][1][5] == b[6][10][5] == 12
        b[6][1][2] = b[10][0][2] = 2
        b[6][1][5] = b[6][10][5] = 21
    digest = ('4ab3a955cd64add25dc6a414ea7b83bf1f2ec9893eb77cdddd31ffd0a01a76dd'
              if name.endswith('lcc') else
              '2802a635d3545982092da41ee0a83171494696b23443bfbfe133aab5f5714859')
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == digest
    b[8] = a[8]
    assert b[11] == [bytes(24)]
    b[11] = []
    assert actual == binary.image(b), (name, [i for i in range(13) if a[i] != b[i]])


def main():
    bindir = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else None
    path = ROOT / 'devices/families/pal_ecl_g8.dev'
    text = path.read_text()
    models = {h['mnemonic']: h for h in model.models(syntax.parse(text))}
    new = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(text))}
    archive = devcompile.compile_directory(ROOT / 'devices', NAMES, hardware=False)
    originals = {e['name']: e['image'] for e in catalog.entries(archive)}
    for name, h in models.items():
        compare_records(new[name], originals[name], name)
        assert set(h['fuse_owners']) == set(range(1352))
        assert tuple(h['sources']) == COLUMNS
        cells = [c for b in h['banks'] for c in b['cells']]
        assert [c['pin'] for c in cells] == list(OUTPUTS)
        for i, cell in enumerate(cells):
            assert cell['mode'].positions == (1280 + i,)
            assert cell['mode'].choices == dict(latched=0, combinational=1)
            assert isinstance(cell['register'], Register)
            assert cell['register'].power_up == 'unknown'
            assert cell['register'].data == syntax.symbol('routed_sum')
            assert cell['register'].clock == syntax.symbol(f'pin_low({1 if i < 4 else 13})')
            assert isinstance(cell['source'], Mux)
            assert cell['source'].sources == dict(latched=cell['register'], combinational=syntax.symbol('routed_sum'))
            assert cell['feedback'] == Feedback(syntax.symbol(f'pin_level({OUTPUTS[i]})'),
                                               2*COLUMNS.index(OUTPUTS[i]),
                                               2*COLUMNS.index(OUTPUTS[i]) + 1, OUTPUTS[i])
        # Per-mode sentinels must survive the identity change, even if
        # source rows have different widths for the two old polarity kinds.
        old = catalog.records(originals[name])
        for index, row in enumerate(old[7]):
            row[26] = 71 + index
        attached = catalog.preserve_compatibility(new[name], binary.image(old), name)
        compare_records(attached, binary.image(old), name, metadata=True)
        old[7].reverse()
        shuffled = catalog.preserve_compatibility(new[name], binary.image(old), name)
        assert shuffled == attached
        for target in (False, True):
            for index, offset in itertools.product(range(20), range(39)):
                if offset == 26:
                    continue
                rows = catalog.records(new[name] if target else originals[name])
                rows[7][index][offset] ^= 1
                try:
                    catalog.preserve_compatibility(binary.image(rows) if target else new[name],
                                                   originals[name] if target else binary.image(rows), name)
                except syntax.Error:
                    pass
                else:
                    raise AssertionError(('accepted wrong metadata identity', name, target, index, offset))
            for index, remove in itertools.product(range(20), (False, True)):
                rows = catalog.records(new[name] if target else originals[name])
                if remove:
                    rows[7].pop(index)
                else:
                    rows[7].append(rows[7][index].copy())
                try:
                    catalog.preserve_compatibility(binary.image(rows) if target else new[name],
                                                   originals[name] if target else binary.image(rows), name)
                except syntax.Error:
                    pass
                else:
                    raise AssertionError(('accepted missing/duplicate metadata identity', name, target, index))
    invalid = [('first_fuse = 1288', 'first_fuse = 1287'),
               ('fuses = 1352', 'fuses = 1353'), ('pins = [1, 13]', 'pins = [1, 12]'),
               ('gate_pin = 1', 'gate_pin = 13'), ('enable = pin_low(gate_pin)', 'enable = pin_high(gate_pin)'),
               ('latched = 0 combinational = 1', 'latched = 1 combinational = 0'),
               ('power_up = unknown', 'power_up = low'), ('data = routed_sum', 'data = inverted(routed_sum)'),
               ('source = selected_mode', 'source = routed_sum'),
               ('feedback = pin_level(left_pin)', 'feedback = register_state'),
               ('selection = exclusive', 'selection = shared'), ('right_pin = 5', 'right_pin = 4')]
    for before, after in invalid:
        assert before in text
        try:
            devcompile.compile_text(text.replace(before, after, 1))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted invalid model', after))
    if not bindir:
        print('PASS: two G8 models, 1352 fuse owners and strict metadata/record audit')
        return
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    defaults = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = 0
    with tempfile.TemporaryDirectory(prefix='devecl-g8-') as temporary:
        work = Path(temporary)
        old = work / 'archive.dl'
        old.write_bytes(archive)
        standalone = work / 'standalone.dl'
        standalone.write_bytes(catalog.pack_library([dict(name=n, image=i) for n, i in new.items()]))

        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        inputs = [p for p in COLUMNS if p not in OUTPUTS and p not in (1, 13)]
        for name in NAMES:
            mapping = MAP if name.endswith('lcc') else list(range(25))
            assert defaults[name] == catalog.preserve_compatibility(new[name], originals[name], name)
            compare_records(defaults[name], originals[name], name, metadata=True)
            for lib in (library, standalone):
                image = work / 'loaded.image'
                run('devlib_read_test', [lib, name, image])
                assert image.read_bytes() == (defaults[name] if lib == library else new[name])
            for source, phase, pattern in itertools.product(inputs, (0, 1), (0, 85, 170, 255)):
                bypass = [(pattern >> i) & 1 for i in range(8)]
                body = (f'Name test; Device {name}; pin {mapping[1]}=left; '
                        f'pin {mapping[13]}=right; pin {mapping[source]}=a;')
                for i, pin in enumerate(OUTPUTS):
                    body += (f'pin {mapping[pin]}={"!" if i % 2 else ""}q{i}; '
                             f'q{i}{"" if bypass[i] else ".l"}={"!" if phase else ""}a;')
                (work / 'test.pld').write_text(body.replace(';', ';\n'))
                expected = [0] * 1280 + bypass + [0] * 64
                for i in range(8):
                    row = 8*(i//2) + i%2
                    expected[40*row:40*(row+1)] = [1] * 40
                    expected[40*row + 2*COLUMNS.index(source) + (phase ^ (i%2))] = 0
                    expected[1288 + 2*row + 1 - i%2] = 1
                for lib in (library, old):
                    run('cupl', ['-jaxfm0', '-u', lib, 'test.pld'])
                    bits = fuses(work / 'test.jed')
                    assert bits == expected, (name, source, phase, pattern)
                    state, rows = [None]*8, []
                    for left, right, data in [(0,0,0), (0,0,1), (1,1,0), (0,1,0), (1,0,1), (0,0,0)]:
                        for i in range(8):
                            if bypass[i] or not (left if i < 4 else right):
                                state[i] = data ^ phase
                        rows.append(f'{left}{right}{data}' + ''.join('LH'[v] for v in state))
                    header = 'ORDER:left,right,a,' + ','.join(f'q{i}' for i in range(8)) + ';\nVECTORS:\n'
                    (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
                    for flag in ('-l', '-fl'):
                        run('csim', [flag, '-u', lib, 'test'])
                    if lib == library:
                        plot = (work / 'test.doc').read_text()
                        assert list(map(int, re.findall(r'Pin #\s*(\d+)', plot))) == [mapping[p] for p in OUTPUTS]
                        links = re.findall(r'^\s*(\d{5})\s+([x-]{40})\s+(\d{5})\s+([x-]{2})\s*$', plot, re.M)
                        assert [(int(a), int(b)) for a, _, b, _ in links] == [(40*r, 1288+2*r) for r in range(32)]
                        for a, data, b, routing in links:
                            assert [int(v == '-') for v in data] == bits[int(a):int(a)+40]
                            assert [int(v == '-') for v in routing] == bits[int(b):int(b)+2]
                        modes = re.findall(r'(\d{5})\s+Mode\s+([x-])', plot)
                        assert [(int(a), int(v == '-')) for a, v in modes] == [(1280+i, bypass[i]) for i in range(8)]
                    maps += 1
            cubes = [' & '.join(('!' if not (value >> i) & 1 else '') + f'a{i}' for i in range(4))
                     for value in range(16) if value.bit_count() % 2 == 0]
            body = f'Name test; Device {name}; ' + ''.join(
                f'pin {mapping[p]}=a{i};' for i, p in enumerate((2, 3, 9, 10)))
            for bank in range(4):
                body += f'pin {mapping[OUTPUTS[2*bank]]}=q{bank}; q{bank}{".l" if bank%2 else ""}=' + ' # '.join(cubes) + ';'
            capacity_maps = []
            for lib in (library, old):
                (work / 'test.pld').write_text(body.replace(';', ';\n'))
                run('cupl', ['-jm0', '-u', lib, 'test.pld'])
                bits = fuses(work / 'test.jed')
                capacity_maps.append(bits)
                assert all(bits[40*r:40*(r+1)].count(0) == 4 for r in range(32))
                assert bits[1288:] == [0, 1]*32
                for bank in range(4):
                    extra = f'pin {mapping[OUTPUTS[2*bank+1]]}=extra; extra=a0;'
                    (work / 'test.pld').write_text((body + extra).replace(';', ';\n'))
                    run('cupl', ['-jm0', '-u', lib, 'test.pld'], 1)
            assert capacity_maps[0] == capacity_maps[1]
    print(f'PASS: two G8 models, {maps} complete compiled maps, plots and {checks} checks')


if __name__ == '__main__':
    main()
