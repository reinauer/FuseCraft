#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit PAL19 arrays, per-input storage choices and package connections."""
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
from defects import fuses

NAMES = {f'p19{kind}{storage}{suffix}' for kind in ('l8', 'r4', 'r6', 'r8')
         for storage in ('r', 't') for suffix in ('', 'lcc')}


def audit(actual, original, name):
    a, _ = canonical(actual, repairs=False, family='pal_fixed')
    b, _ = canonical(original, repairs=False, family='pal_fixed')
    registered = 0 if name.startswith('p19l8') else int(name[4])
    expected_revision = 2 if name.removesuffix('lcc').endswith('t') else 6 if registered else 7
    assert u16(b[3][0], 0) == expected_revision
    assert u16(b[3][0], 37) == 70
    struct.pack_into('<H', b[3][0], 0, 1)
    struct.pack_into('<H', b[3][0], 37, 64)
    assert u16(b[3][0], 39) == (17 - registered if registered else 18)
    struct.pack_into('<H', b[3][0], 39, 17 - registered)
    # Alias rows share a line ID with their physical input, irrespective
    # of archival record ordering. No selector or routing field is omitted.
    b[6].sort(key=lambda r: (u16(r, 2), r[4]))
    lines = {pin: i for i, pin in enumerate(sorted({u16(r, 2) for r in b[6]}), 1)}
    for row in b[6]:
        struct.pack_into('<H', row, 0, lines[u16(row, 2)])
    if name.endswith('lcc'):
        first = [r for r in b[10] if u16(r, 2) == 2 and u16(r, 5) in (binary.DQ, binary.LQ)]
        assert len(first) == 1 and u16(first[0], 0) == 2
        struct.pack_into('<H', first[0], 2, 3)
    for row in b[10]:
        if row[10]:
            struct.pack_into('<H', row, 0, lines[u16(row, 2)])
        if not registered and u16(row, 7) == 10:
            struct.pack_into('<H', row, 7, 9)
    # Complete plot contents are checked independently against every fuse.
    a[8] = b[8] = []
    if a != b:
        for section, (ra, rb) in enumerate(zip(a, b)):
            if ra != rb:
                print(name, 'section', section, 'lengths', len(ra), len(rb))
                for i, (x, y) in enumerate(zip(ra, rb)):
                    if x != y: print(i, [(j, c, d) for j, (c, d) in enumerate(zip(x, y)) if c != d])
    assert a == b, (name, 'unreviewed PAL19 record difference')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    source = (ROOT / 'devices/families/pal19.dev').read_text()
    models = {m['mnemonic']: m for m in model.models(syntax.parse(source))}
    assert set(models) == NAMES
    installed = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    originals_data = devcompile.compile_directory(ROOT / 'devices', sorted(NAMES), hardware=False)
    originals = {e['name']: e['image'] for e in catalog.entries(originals_data)}
    for before, after in [('trigger = low', 'trigger = high'), ('stored = 0', 'stored = 1'),
                          ('fuse = 2432', 'fuse = 2431'), ('fuse = 2433', 'fuse = 2432'),
                          ('control = pin(14)', 'control = pin(13)'),
                          ('power_up = unknown', 'power_up = low'),
                          ('high = 0 low = 1', 'high = 2 low = 3')]:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(f'accepted invalid PAL19 model: {after}')
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='devpal19-') as temp:
        root = Path(temp)
        archive = root / 'archive.dl'
        archive.write_bytes(originals_data)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, h in models.items():
            audit(installed[name], originals[name], name)
            work = root / name
            work.mkdir()
            image = work / 'native.image'
            run('devlib_read_test', [library, name, image], work)
            assert image.read_bytes() == installed[name], name
            # Geometry from the PAL19 logic diagrams, independent of the
            # model's record IDs, aliases and source declaration order.
            registered = 0 if name.startswith('p19l8') else int(name[4])
            cells = set(range((8-registered)//2, (8+registered)//2))
            columns = [2, 23, 3, 22, 4, 21, 5, 20, 6, 19, 7, 18, 8, 17, 9, 16, 10, 15, 11]
            if not registered:
                columns[3], columns[17] = 1, 13
            physical = lambda p: DIP24_TO_LCC[p] if name.endswith('lcc') else p
            outputs = list(range(22, 14, -1))
            selectors = [23, *range(2, 12)]
            assert h['array'].rows == 64 and h['array'].columns == 38
            assert h['columns'] == {p: (2*i, 2*i+1) for i, p in enumerate(columns)}
            assert set(h['fuse_owners']) == set(range(2443))
            assert h['storage']['control'] == 14
            for i, pin in enumerate(selectors):
                selector = h['storage']['selectors'][pin]
                assert selector.positions == (2432+i,) and selector.choices == dict(direct=1, stored=0)
            for i, cell in enumerate(h['cells']):
                assert cell['pin'] == outputs[i] and cell['registered'] == (i in cells)
                assert cell['products'].first_row == 8*i + (i not in cells)
                assert cell['products'].count == 8 - (i not in cells)
            storage = 'r' if name.removesuffix('lcc').endswith('r') else 't'
            assert h['storage']['type'] == ('register' if storage == 'r' else 'latch')
            for pin in [p for p in columns if p not in outputs]:
                for stored in ((False, True) if pin in selectors else (False,)):
                    for inverse in (0, 1):
                        body = f'Name test; Device {name}; pin {physical(pin)}=a; pin {physical(14)}=ic;'
                        if registered:
                            body += f'pin {physical(1)}=oc;pin {physical(13)}=oe;'
                        for i, output in enumerate(outputs):
                            body += f'pin {physical(output)}=!q{i};q{i}{".d" if i in cells else ""}='
                            body += ('!' if inverse else '') + 'a'
                            if stored:
                                body += '.dq' if storage == 'r' else '.lq'
                            body += ';'
                        (work / 'test.pld').write_text(body)
                        run('cupl', ['-jafm0', 'test.pld'], work)
                        bits = fuses(work / 'test.jed')
                        expected = [0]*2443
                        if pin in selectors:
                            expected[2432+selectors.index(pin)] = int(not stored)
                        for i in range(8):
                            row = 8*i
                            if i not in cells:
                                expected[row*38:(row+1)*38] = [1]*38
                                row += 1
                            expected[row*38:(row+1)*38] = [1]*38
                            expected[row*38+2*columns.index(pin)+inverse] = 0
                        assert bits == expected, (name, pin, stored, inverse)
                        plot = (work / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                        printed = re.findall(r'(?:(Pin|In) #(\d+)\s+)?(\d{5})\s+([x-]+)', plot)
                        assert len(printed) == 75, (name, plot)
                        for row, (kind, label, address, chars) in enumerate(printed):
                            start, width = (row*38, 38) if row < 64 else (2432+row-64, 1)
                            assert int(address) == start and chars == ''.join('x-'[b] for b in bits[start:start+width])
                            expected_label = str(physical(outputs[row//8])) if row < 64 and row % 8 == 0 else str(physical(selectors[row-64])) if row >= 64 else ''
                            assert label == expected_label
                            assert kind == (('Pin' if row < 64 else 'In') if label else '')
                        order = ['a', 'ic'] + (['oc', 'oe'] if registered else []) + [f'q{i}' for i in range(8)]
                        vectors = []
                        for value in (0, 1, 0):
                            if stored and storage == 'r':
                                vectors.append(f'{value}C' + ('00' if registered else '') + '*'*8)
                            vectors.append(f'{value}0' + ('C0' if registered else '') + 'LH'[value ^ inverse]*8)
                            if stored:
                                vectors.append(f'{1-value}{0 if storage == "r" else 1}' + ('C0' if registered else '') + 'LH'[value ^ inverse]*8)
                        (work / 'test.si').write_text('ORDER:' + ','.join(order) + ';\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                        for flags in ('-l', '-fl'):
                            run('csim', [flags, 'test'], work)
                        run('cupl', ['-jam0', '-u', archive, 'test.pld'], work)
                        assert fuses(work / 'test.jed') == bits, name
                        designs += 1
            # Exercise the generated product workspace at its physical limit.
            inputs = [2, 23, 3, 4]
            terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}'
                                for bit in range(4)) for value in range(9)]
            body = f'Name test;Device {name};' + ''.join(
                f'pin {physical(pin)}=a{i};' for i, pin in enumerate(inputs))
            if registered:
                body += f'pin {physical(1)}=oc;pin {physical(13)}=oe;'
            equations = []
            for i, output in enumerate(outputs):
                body += f'pin {physical(output)}=!q{i};'
                equations.append(f'q{i}{".d" if i in cells else ""}=' +
                                 ' # '.join(terms[:8 - (i not in cells)]) + ';')
            (work / 'test.pld').write_text(body.replace(';', ';\n') + '\n'.join(equations))
            run('cupl', ['-jam0', 'test.pld'], work)
            bits = fuses(work / 'test.jed')
            expected = [0]*2443
            for pin in inputs:
                expected[2432+selectors.index(pin)] = 1
            for i in range(8):
                start = 8*i
                if i not in cells:
                    expected[start*38:(start+1)*38] = [1]*38
                    start += 1
                for term in range(8 - (i not in cells)):
                    row = start + term
                    expected[row*38:(row+1)*38] = [1]*38
                    for bit, pin in enumerate(inputs):
                        expected[row*38+2*columns.index(pin)+(1 - (term >> bit & 1))] = 0
            assert bits == expected, (name, 'full product capacity')
            run('cupl', ['-jam0', '-u', archive, 'test.pld'], work)
            assert fuses(work / 'test.jed') == bits
            equations[0] = equations[0][:-1] + ' # ' + terms[8 - (0 not in cells)] + ';'
            (work / 'test.pld').write_text(body.replace(';', ';\n') + '\n'.join(equations))
            assert 'product terms' in run('cupl', ['-jam0', 'test.pld'], work, 1).lower()
    print(f'PASS: {len(models)} PAL19 models, {designs} independent maps and {checks} native checks')


if __name__ == '__main__':
    main()
