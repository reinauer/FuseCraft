#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check generated PAL XOR/async storage against independent fuse coordinates."""
import ast
import copy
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
from devdecode_pal_controls import u16, u32
from csim_jed import vector_lines
from csim_fixed_pal import DIP24_TO_LCC
from csim_ra10_bypass import PACKAGES
from devpal32vx10 import CELLS

NAMES = {'pal32vx10': {'p32vx10', 'p32vx10lcc'}, 'ra8': {'p16ra8'}, 'ra10': set(PACKAGES)}
EMPTY = [0, 0, 0]


def tables(text):
    def literal(value):
        value = re.sub(r'UINT64_C\((\d+)\)', r'\1', value)
        value = re.sub(r'(\d+)u\b', r'\1', value)
        return ast.literal_eval(value.replace('{', '[').replace('}', ']'))
    groups = {name: literal('{' + body + '}') for name, body in re.findall(
        r'static const devdecode_pal_async_cell_t (pal_async_\d+)\[\] = \{\n(.*?)\n\};', text, re.S)}
    result = {}
    for row in re.findall(r'^    (\{"[pg](?:32vx10|16ra8|20ra10)[^\n]+),$', text, re.M):
        name, fuses, binding, family, pins, count, group = literal(re.sub(r'\b(pal_async_\d+)\b', r'"\1"', row))
        assert len(groups[group]) == count
        result[name] = dict(fuses=fuses, binding=binding, family=family, pins=pins, cells=groups[group])
    assert result
    return result


def mapping(name):
    if name in PACKAGES:
        return PACKAGES[name]
    return DIP24_TO_LCC if name.endswith('lcc') else tuple(range(25))


def oracle(name, description, image):
    p = mapping(name)
    parts = catalog.records(image)
    arrays = {(u32(n, 10), u16(n, 31), n[27]) for n in parts[7] if n[4] == 14}
    assert description['fuses'] == u32(parts[3][0], 21)
    assert description['pins'] == parts[3][0][8]
    for i, cell in enumerate(description['cells']):
        if name.startswith('p32'):
            pin, start, count = CELLS[i]
            expected = [p[pin], 34 - i + (4 if name.endswith('lcc') else 0), p[1],
                        [(start + 3) * 64, count, 64], [(start + 2) * 64, 1, 64],
                        [start * 64, 1, 64], EMPTY, [0, 1, 64], [9664, 1, 64],
                        [(start + 1) * 64, 1, 64], [9728 + i, 1, 1],
                        2 + 6 * i, 3 + 6 * i, 4 + 6 * i, 5 + 6 * i]
            assert (cell[4][0], cell[3][1] + 1, 64) in arrays
        else:
            narrow = name == 'p16ra8'
            width, count, last = (32, 8, 19) if narrow else (40, 10, 23)
            base = 8 * i * width
            expected = [p[last - i], 0, 0, [base + 4 * width, 4, width], EMPTY,
                        [base, 1, width], [base + width, 1, width],
                        [base + 2 * width, 1, width], [base + 3 * width, 1, width], EMPTY,
                        [8 * count * width + i, 1, 1], 0, 0, 4 * i + 2, 4 * i + 3]
            assert tuple(cell[3]) in arrays
        assert cell == expected, (name, i, cell, expected)
        for span in cell[5:10]:
            if span[1]:
                assert tuple(span) in arrays


def main():
    bindir = Path(sys.argv[1]).resolve()
    default = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(default.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devdecode-pal-async-') as temp:
        root = Path(temp)

        def run(command, directory, wanted=0):
            nonlocal checks
            p = subprocess.run(list(map(str, command)), cwd=directory, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == wanted, (command, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def native(tool, args, directory, wanted=0):
            return run([bindir / (tool + ('.exe' if os.name == 'nt' else '')), *args], directory, wanted)

        def generate(source, directory, prefix, wanted=0, select=()):
            dl, c = directory / (prefix + '.dl'), directory / (prefix + '.c')
            run([sys.executable, ROOT / 'tools/devcompile.py', source, '-o', dl,
                 '--decoder-output', c, *select], directory, wanted)
            return dl, c

        for architecture, names in NAMES.items():
            work = root / architecture
            work.mkdir()
            source = ROOT / 'devices/families' / (architecture + '.dev')
            text = source.read_text()
            dl, c = generate(source, work, 'canonical')
            descriptions = tables(c.read_text())
            entries = {e['name']: e for e in catalog.entries(dl.read_bytes())}
            assert entries.keys() == descriptions.keys() == names
            for name in names:
                oracle(name, descriptions[name], entries[name]['image'])
            chosen = sorted(names)[-1]
            _, selected = generate(ROOT / 'devices', work, 'selected', select=['--device', chosen])
            assert tables(selected.read_text()) == {chosen: descriptions[chosen]}
            if architecture != 'ra8':
                changed = work / 'changed.dev'
                changed_text = (text.replace('feedback_column = 2 ', 'feedback_column = TEMP ').replace(
                    'feedback_column = 8 ', 'feedback_column = 2 ').replace('feedback_column = TEMP ', 'feedback_column = 8 ')
                    if architecture == 'pal32vx10' else text.replace(
                        'physical = [2..7, 9..14, 16..21, 23..28]',
                        'physical = [2..7, 9..14, 16..21, 23..25, 27, 26, 28]'))
                assert changed_text != text
                changed.write_text(changed_text)
                changed_dl, changed_c = generate(changed, work, 'changed')
                changed_descriptions = tables(changed_c.read_text())
                changed_images = {e['name']: e['image'] for e in catalog.entries(changed_dl.read_bytes())}
                for name, description in descriptions.items():
                    expected = copy.deepcopy(description)
                    if architecture == 'pal32vx10':
                        expected['cells'][0][11:15], expected['cells'][1][11:15] = [8, 9, 10, 11], [2, 3, 4, 5]
                    elif name in ('p20ra10lcc', 'g20ra10lcc'):
                        expected['cells'][0][0], expected['cells'][1][0] = 26, 27
                    if expected != description:
                        expected['binding'] = changed_descriptions[name]['binding']
                        assert expected['binding'] != description['binding']
                        assert changed_images[name] != entries[name]['image']
                    assert changed_descriptions[name] == expected, name
            invalid = work / 'invalid.dev'
            invalid.write_text(text.replace('columns = ', 'columns = 1 + ', 1))
            before = dl.read_bytes(), c.read_bytes()
            generate(invalid, work, 'canonical', 1)
            assert (dl.read_bytes(), c.read_bytes()) == before
            missing_dl, missing_c = generate(invalid, work, 'missing', 1)
            assert not missing_dl.exists() and not missing_c.exists()
            archive = work / 'archive.dl'
            archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', sorted(names), hardware=False))
            for name in sorted(names):
                target = work / name
                target.mkdir()
                pin, out = mapping(name)[2], descriptions[name]['cells'][0][0]
                (target / 'test.pld').write_text(f'Name test;Device {name};Pin {pin}=a;Pin {out}=q;q=a;')
                native('cupl', ['-jam0', '-u', dl, 'test.pld'], target)
                (target / 'test.si').write_text(f'ORDER:P{pin},P{out};\nVECTORS:\n0L\n1H\n0L\n')
                (target / 'test.pld').unlink()
                (target / 'test.abs').unlink()

                def admitted(lib):
                    native('csim', ['-fl', '-u', lib, name, 'test'], target)
                    rows = [line[6:].replace(' ', '') for line in vector_lines((target / 'test.so').read_text())]
                    assert rows == ['0L', '1H', '0L']
                    assert 'Equivalent:' in native('jedcompare', ['--sequential', '-u', lib,
                          '-d', name, 'test.jed', 'test.jed'], target)

                for lib in (dl, default, archive):
                    admitted(lib)
                parts = catalog.records(entries[name]['image'])
                meta = copy.deepcopy(parts)
                meta[3][0][0] ^= 1
                meta[3][0][9] = 7  # Inactive PROM address width.
                for n in meta[7]:
                    n[26] ^= 0x5a
                for p in meta[6]:
                    if p[5] == 19:
                        struct.pack_into('<H', p, 0, 234)
                metadata = target / 'metadata.dl'
                metadata.write_bytes(catalog.pack_library([dict(entries[name], image=binary.image(meta))]))
                admitted(metadata)
                kinds = ['column', 'selector', 'product', 'connection', 'input-class']
                if name == 'p20ra10slcc':
                    kinds += ['old-input-extension', 'old-input-selector', 'old-input-column']
                if name == 'p32vx10lcc':
                    kinds.append('nc-pin')
                for kind in kinds:
                    changed = copy.deepcopy(parts)
                    if kind.startswith('old-input-'):
                        p = next(p for p in changed[6] if u16(p, 2) == pin)
                        p[5] = 12
                        if kind == 'old-input-extension':
                            p[4] = 1
                        elif kind == 'old-input-selector':
                            p[11] = 1
                            struct.pack_into('<I', p, 12, 123)
                        else:
                            p[7], p[8] = p[8], p[7]
                    elif kind == 'nc-pin':
                        p = next(p for p in changed[6] if p[5] == 19)
                        struct.pack_into('<H', p, 2, 3)
                    elif kind in ('column', 'input-class'):
                        p = next(p for p in changed[6] if u16(p, 2) == pin)
                        if kind == 'column':
                            p[7], p[8] = p[8], p[7]
                        else:
                            p[5] = 5
                    elif kind == 'selector':
                        n = next(n for n in changed[7] if n[4] in (1, 21) and u16(n, 2) == out and n[27])
                        n[7] ^= 1
                    elif kind == 'product':
                        n = next(n for n in changed[7] if n[4] == 14)
                        struct.pack_into('<I', n, 10, u32(n, 10) + n[27])
                    else:
                        changed[10][0][9] ^= 1
                    bad = target / (kind + '.dl')
                    bad.write_bytes(catalog.pack_library([dict(entries[name], image=binary.image(changed))]))
                    for tool, args, wanted in [('csim', ['-fl', '-u', bad, name, 'test'], 1),
                            ('jedcompare', ['--sequential', '-u', bad, '-d', name, 'test.jed', 'test.jed'], 2)]:
                        assert 'generated PAL asynchronous model' in native(tool, args, target, wanted)
    print(f'PASS: nine PAL interfaces, paired source mutations and {checks} checks')


if __name__ == '__main__':
    main()
