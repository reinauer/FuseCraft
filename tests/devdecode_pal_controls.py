#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check shared PAL feedback controls and paired model generation."""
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
from devlang.compare import images
from csim_jed import vector_lines
from csim_pal20g10 import PACKAGES
from csim_pal26 import CELLS

FIXED = [4294967295, 0, 0]
NAMES = {'pal_g': {'p18g8', *PACKAGES}, 'pal26v12': {'p26v12'}, 'pal18n8': {'p18n8'}, 'pal18pu': {'p18p8', 'p18u8'}}


def u16(row, offset):
    return struct.unpack_from('<H', row, offset)[0]


def u32(row, offset):
    return struct.unpack_from('<I', row, offset)[0]


def tables(text):
    def literal(value):
        value = re.sub(r'UINT64_C\((\d+)\)', r'\1', value)
        value = re.sub(r'(\d+)u\b', r'\1', value)
        return ast.literal_eval(value.replace('{', '[').replace('}', ']'))
    cells = {name: literal('{' + body + '}') for name, body in re.findall(
        r'static const devdecode_pal_cell_t (pal_cells_\d+)\[\] = \{\n(.*?)\n\};', text, re.S)}
    result = {}
    for row in re.findall(r'^    (\{"p(?:18g|20g|26v|18n|18p|18u)[^\n]+),$', text, re.M):
        row = re.sub(r'\b(pal_cells_\d+)\b', r'"\1"', row)
        name, fuses, binding, family, pins, count, group = literal(row)
        assert count == len(cells[group]) and name not in result
        result[name] = dict(fuses=fuses, binding=binding, family=family, pins=pins, cells=cells[group])
    assert result
    return result


def reference(name, description, image):
    parts = catalog.records(image)
    arrays = {(u32(n, 10), u16(n, 31), n[27]) for n in parts[7] if n[4] == 14}
    assert description['fuses'] == u32(parts[3][0], 21)
    assert description['pins'] == parts[3][0][8]
    for index, cell in enumerate(description['cells']):
        assert tuple(cell[1]) in arrays
        if name.startswith(('p18g', 'p20g')):
            g8 = name == 'p18g8'
            count, width, base, stride = (8, 36, 2592, 4) if g8 else (10, 44, 3960, 3)
            p = (lambda pin: pin) if g8 else (lambda pin: PACKAGES[name][pin])
            cfg, first = base + stride * index, 9 * width * index
            expected = [p((19 if g8 else 23) - index), [first + width, 8, width],
                        [first, 1, width], [cfg + 1, 1, 0], [cfg, 1, 1],
                        [cfg + 2, 1, int(not g8)], [cfg + (3 if g8 else 1), 1, 1],
                        FIXED, [p(1), p(1)], p(11 if g8 else 13), 0,
                        4 * index + 2, 4 * index + 3, [1, 0, 1, 0]]
            assert len(description['cells']) == count
        elif name == 'p26v12':
            pin, first_row, count = CELLS[index]
            expected = [pin, [(first_row + 1) * 52, count, 52], [first_row * 52, 1, 52],
                        [7812 + index, 1, 0], [7800 + index, 1, 1], FIXED,
                        [7836 + index, 1, 1], [7824 + index, 1, 1], [4, 1], 0, 0,
                        4 * index + 6, 4 * index + 7, [1, 0, 0, 1]]
            assert len(description['cells']) == 12
        elif name in ('p18p8', 'p18u8'):
            universal = name == 'p18u8'
            column = 2 + 4 * index if universal else [32, 6, 10, 14, 18, 22, 26, 34][index]
            expected = [19 - index, [(9 * index + 1) * 36, 8, 36], [9 * index * 36, 1, 36],
                        [2664 + index, 1, 0] if universal else FIXED,
                        [(2672 if universal else 2592) + index, 1, 1],
                        [2680 + index, 1, 1] if universal else FIXED, FIXED, FIXED,
                        [1, 1] if universal else [0, 0], 11 if universal else 0, 0,
                        column, column + 1, [0, 0, 1, 1] if universal else [0, 0, 0, 0]]
            assert len(description['cells']) == 8
        else:
            expected = [19 - index, [36 * index, 1, 36], [0, 0, 0],
                        FIXED, FIXED, FIXED, [288 + index, 1, 1], FIXED,
                        [0, 0], 0, 0, 4 * index + 6, 4 * index + 7, [0, 2, 0, 2]]
            assert len(description['cells']) == 8
        assert cell == expected, (name, index, cell, expected)
        if cell[2][1]:
            assert tuple(cell[2]) in arrays
        assert any(u16(p, 2) == cell[0] and p[7:9] == bytes(cell[11:13]) for p in parts[6])


def main():
    bindir = Path(sys.argv[1]).resolve()
    default = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(default.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devdecode-pal-controls-') as temp:
        root = Path(temp)

        def run(command, directory=root, code=0):
            nonlocal checks
            result = subprocess.run(list(map(str, command)), cwd=directory, env=env,
                                    capture_output=True, text=True, timeout=60)
            checks += 1
            assert result.returncode == code, (command, result.returncode, result.stdout, result.stderr)
            return result.stdout + result.stderr

        def native(tool, args, directory=root, code=0):
            return run([bindir / (tool + ('.exe' if os.name == 'nt' else '')), *args], directory, code)

        def generate(source, target, names=(), code=0):
            target.mkdir()
            dl, table = target / 'devices.dl', target / 'decoders.c'
            result = run([sys.executable, ROOT / 'tools/devcompile.py', source,
                          '-o', dl, '--decoder-output', table,
                          *[arg for name in names for arg in ('--device', name)]], code=code)
            return dl, table, result

        def trace(target):
            rows = [line[6:].replace(' ', '') for line in vector_lines((target / 'test.so').read_text())]
            assert rows == ['0L', '1H', '0L'], (target, rows)

        for architecture, names in NAMES.items():
            work = root / architecture
            work.mkdir()
            source = ROOT / 'devices/families' / (architecture + '.dev')
            text = source.read_text()
            dl, table, _ = generate(source, work / 'canonical')
            descriptions = tables(table.read_text())
            entries = {e['name']: e for e in catalog.entries(dl.read_bytes())}
            assert entries.keys() == descriptions.keys() == names
            for name in names:
                reference(name, descriptions[name], entries[name]['image'])
            selected = sorted(names)[-1]
            selected_dl, selected_c, _ = generate(ROOT / 'devices', work / 'selected', [selected])
            assert images(selected_dl.read_bytes()).keys() == {selected}
            assert tables(selected_c.read_text()) == {selected: descriptions[selected]}
            if architecture in ('pal_g', 'pal18n8', 'pal18pu'):
                changed_source = work / 'changed.dev'
                if architecture == 'pal_g':
                    changed_text = text.replace('pin_map = [1..20]', 'pin_map = [2, 1, 3..20]', 1)
                else:
                    changed_text = re.sub(r'feedback_column = (6|10)(?=\s)',
                        lambda match: 'feedback_column = ' + ('10' if match[1] == '6' else '6'), text)
                assert changed_text != text
                changed_source.write_text(changed_text)
                changed_dl, changed_c, _ = generate(changed_source, work / 'changed')
                changed_tables, changed_images = tables(changed_c.read_text()), images(changed_dl.read_bytes())
                for name, description in descriptions.items():
                    expected = copy.deepcopy(description)
                    if name == 'p18g8':
                        for cell in expected['cells']:
                            cell[8] = [2, 2]
                        expected['binding'] = changed_tables[name]['binding']
                        assert expected['binding'] != description['binding']
                        pins = catalog.records(changed_images[name])[6]
                        assert any(u16(p, 2) == 2 and p[5] == 12 for p in pins)
                    elif name == 'p18n8':
                        expected['cells'][0][11:13], expected['cells'][1][11:13] = [10, 11], [6, 7]
                        expected['binding'] = changed_tables[name]['binding']
                        assert expected['binding'] != description['binding']
                        pins = catalog.records(changed_images[name])[6]
                        assert any(u16(p, 2) == 19 and p[7:9] == bytes([10, 11]) for p in pins)
                        assert any(u16(p, 2) == 18 and p[7:9] == bytes([6, 7]) for p in pins)
                    elif name in ('p18p8', 'p18u8'):
                        expected['cells'][1][11:13], expected['cells'][2][11:13] = [10, 11], [6, 7]
                        expected['binding'] = changed_tables[name]['binding']
                        assert expected['binding'] != description['binding']
                        pins = catalog.records(changed_images[name])[6]
                        assert any(u16(p, 2) == 18 and p[7:9] == bytes([10, 11]) for p in pins)
                        assert any(u16(p, 2) == 17 and p[7:9] == bytes([6, 7]) for p in pins)
                    assert changed_tables[name] == expected, name
            invalid = work / 'invalid.dev'
            invalid.write_text(text.replace('columns = ', 'columns = 1 + ', 1))
            previous = dl.read_bytes(), table.read_bytes()
            result = run([sys.executable, ROOT / 'tools/devcompile.py', invalid,
                          '-o', dl, '--decoder-output', table], code=1)
            assert 'exist' not in result.lower()
            assert (dl.read_bytes(), table.read_bytes()) == previous
            failed_dl, failed_c, _ = generate(invalid, work / 'invalid-output', code=1)
            assert not failed_dl.exists() and not failed_c.exists()
            archive = work / 'archive.dl'
            archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', sorted(names), hardware=False))
            for name in sorted(names):
                target = work / name
                target.mkdir()
                first = descriptions[name]['cells'][0]
                data = 2 if name not in PACKAGES else PACKAGES[name][2]
                body = f'Name test;Device {name};Pin {data}=a;Pin {first[0]}='
                body += '!q;q=!a;' if name == 'p18n8' else 'q;q=a;'
                (target / 'test.pld').write_text(body)
                native('cupl', ['-jam0', '-u', dl, 'test.pld'], target)
                (target / 'test.si').write_text(f'ORDER:P{data},P{first[0]};\nVECTORS:\n0L\n1H\n0L\n')
                (target / 'test.pld').unlink()
                (target / 'test.abs').unlink()
                for lib in (dl, default, archive):
                    native('csim', ['-fl', '-u', lib, name, 'test'], target)
                    trace(target)
                    assert 'Equivalent:' in native('jedcompare', ['--sequential', '-u', lib,
                                                                  '-d', name, 'test.jed', 'test.jed'], target)
                parts = catalog.records(entries[name]['image'])
                metadata = copy.deepcopy(parts)
                metadata[3][0][0] ^= 1
                if name in ('p18p8', 'p18u8'):
                    metadata[3][0][9] = 7
                for n in metadata[7]:
                    n[26] ^= 0x5a
                if name == 'p18n8':
                    metadata[6].reverse()
                    for i, pin in enumerate(metadata[6]):
                        struct.pack_into('<H', pin, 0, 100 + i)
                meta = target / 'metadata.dl'
                meta.write_bytes(catalog.pack_library([dict(entries[name], image=binary.image(metadata))]))
                native('csim', ['-fl', '-u', meta, name, 'test'], target)
                trace(target)
                assert 'Equivalent:' in native('jedcompare', ['--sequential', '-u', meta,
                                                              '-d', name, 'test.jed', 'test.jed'], target)
                mutations = []
                changed = copy.deepcopy(parts)
                pin = next(p for p in changed[6] if u16(p, 2) == data)
                pin[7], pin[8] = pin[8], pin[7]
                mutations.append(changed)
                changed = copy.deepcopy(parts)
                node = next(n for n in changed[7] if n[4] == 14 and n[27] > 1)
                struct.pack_into('<I', node, 10, u32(node, 10) + node[27])
                mutations.append(changed)
                changed = copy.deepcopy(parts)
                node = next(n for n in changed[7] if n[4] != 14 and n[27] and u16(n, 2) == first[0])
                node[7] ^= 1
                mutations.append(changed)
                if name == 'p18n8':
                    changed = copy.deepcopy(parts)
                    changed[6][1] = changed[6][0][:]
                    mutations.append(changed)
                for changed in mutations:
                    custom = target / 'custom.dl'
                    custom.write_bytes(catalog.pack_library([dict(entries[name], image=binary.image(changed))]))
                    error = 'device library does not match generated PAL control model'
                    assert error in native('csim', ['-fl', '-u', custom, name, 'test'], target, 1)
                    assert error in native('jedcompare', ['--sequential', '-u', custom, '-d', name,
                                                         'test.jed', 'test.jed'], target, 2)
    print(f'PASS: {checks} shared PAL control generation and decoder checks')


if __name__ == '__main__':
    main()
