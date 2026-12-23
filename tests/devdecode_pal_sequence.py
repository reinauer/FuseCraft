#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check paired PAL storage generation, binding and load-only simulation."""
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
from csim_jed import vector_lines
from csim_pal23s8 import BURIED, CELLS, CONFIGURABLE, OBSERVED

FIXED = [4294967295, 0, 0]


def u16(row, at):
    return struct.unpack_from('<H', row, at)[0]


def u32(row, at):
    return struct.unpack_from('<I', row, at)[0]


def table(text):
    def literal(value):
        value = re.sub(r'UINT64_C\((\d+)\)', r'\1', value)
        value = re.sub(r'(\d+)u\b', r'\1', value)
        return ast.literal_eval(value.replace('{', '[').replace('}', ']'))
    groups = {name: literal('{' + body + '}') for name, body in re.findall(
        r'static const devdecode_pal_sequence_cell_t (pal_sequence_\d+)\[\] = \{\n(.*?)\n\};', text, re.S)}
    row = re.search(r'^    (\{"p23s8", [^\n]+),$', text, re.M).group(1)
    result = literal(re.sub(r'\b(pal_sequence_\d+)\b', r'"\1"', row))
    result[-1] = groups[result[-1]]
    assert result[-3] == len(result[-1])
    return result


def oracle(description, image):
    name, fuses, binding, pins, outputs, count, observation, cells = description
    assert (name, fuses, pins, outputs, count, observation) == ('p23s8', 6234, 20, 8, 14, [6072, 1, 46])
    expected = []
    for p, (oe, first, terms, column, selector) in CELLS.items():
        expected.append([p, 1, column, column + 1, [first * 46, terms, 46], [oe * 46, 1, 46],
                         [6164, 1, 46], [6118, 1, 46],
                         [selector + 2, 1, 1] if p in CONFIGURABLE else FIXED,
                         [selector + 1, 1, 1], [selector, 1, 1],
                         [selector + 3, 1, 1] if p in CONFIGURABLE else FIXED, OBSERVED.get(p, 0)])
    for p, (first, terms, column) in BURIED.items():
        expected.append([p, 1, column, column + 1, [first * 46, terms, 46], [0, 0, 0],
                         [6164, 1, 46], [6118, 1, 46], FIXED, FIXED, FIXED, FIXED, 0])
    assert cells == expected
    parts = catalog.records(image)
    arrays = {(u32(n, 10), u16(n, 31), n[27]) for n in parts[7] if n[4] == 14}
    for c in cells:
        assert all(tuple(span) in arrays for span in [c[4], c[6], c[7], *([c[5]] if c[5][1] else [])])
        assert any(u16(p, 2) == c[0] and list(p[7:9]) == c[2:4] for p in parts[6])


def main():
    bindir = Path(sys.argv[1]).resolve()
    default = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(default.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devdecode-pal-sequence-') as temp:
        work = Path(temp)

        def run(command, wanted=0):
            nonlocal checks
            p = subprocess.run(list(map(str, command)), cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == wanted, (command, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def native(tool, args, wanted=0):
            return run([bindir / (tool + ('.exe' if os.name == 'nt' else '')), *args], wanted)

        def generate(source, prefix, wanted=0, select=()):
            dl, c = work / (prefix + '.dl'), work / (prefix + '.c')
            run([sys.executable, ROOT / 'tools/devcompile.py', source, '-o', dl,
                 '--decoder-output', c, *select], wanted)
            return dl, c

        source = ROOT / 'devices/families/pal23s8.dev'
        text = source.read_text()
        dl, c = generate(source, 'canonical')
        entries = catalog.entries(dl.read_bytes())
        assert len(entries) == 1
        entry = entries[0]
        description = table(c.read_text())
        oracle(description, entry['image'])
        selected, selected_c = generate(ROOT / 'devices', 'selected', select=['--device', 'p23s8'])
        assert table(selected_c.read_text()) == description
        assert catalog.entries(selected.read_bytes())[0]['name'] == 'p23s8'
        # Reassign two complete feedback pairs without losing column coverage.
        changed = work / 'changed.dev'
        changed.write_text(text.replace('feedback_column = 2 ', 'feedback_column = TEMP ').replace(
            'feedback_column = 6 ', 'feedback_column = 2 ').replace('feedback_column = TEMP ', 'feedback_column = 6 '))
        changed_dl, changed_c = generate(changed, 'changed')
        changed_description = table(changed_c.read_text())
        expected = copy.deepcopy(description)
        expected[2] = changed_description[2]
        assert expected[2] != description[2]
        expected[-1][0][2:4], expected[-1][1][2:4] = [6, 7], [2, 3]
        assert changed_description == expected
        changed_pins = catalog.records(catalog.entries(changed_dl.read_bytes())[0]['image'])[6]
        assert all(list(p[7:9]) == ([6, 7] if u16(p, 2) == 19 else [2, 3])
                   for p in changed_pins if u16(p, 2) in (18, 19))
        invalid = work / 'invalid.dev'
        invalid.write_text(text.replace('first_selector = 6214', 'first_selector = 6210'))
        before = dl.read_bytes(), c.read_bytes()
        generate(invalid, 'canonical', 1)
        assert (dl.read_bytes(), c.read_bytes()) == before
        failed_dl, failed_c = generate(invalid, 'missing', 1)
        assert not failed_dl.exists() and not failed_c.exists()
        archive = work / 'archive.dl'
        archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', ['p23s8'], hardware=False))
        (work / 'test.pld').write_text('Name test;Device p23s8;Pin 2=a;Pin 19=q;q=a;')
        native('cupl', ['-jam0', '-u', dl, 'test.pld'])
        (work / 'test.si').write_text('ORDER:P2,P19;\nVECTORS:\n0L\n1H\n0L\n')
        (work / 'test.pld').unlink()
        (work / 'test.abs').unlink()

        def admitted(lib):
            native('csim', ['-fl', '-u', lib, 'p23s8', 'test'])
            rows = [row[6:].replace(' ', '') for row in vector_lines((work / 'test.so').read_text())]
            assert rows == ['0L', '1H', '0L']
            assert 'Equivalent:' in native('jedcompare', ['--sequential', '-u', lib, '-d', 'p23s8', 'test.jed', 'test.jed'])

        for lib in (dl, default, archive):
            admitted(lib)
        parts = catalog.records(entry['image'])
        meta = copy.deepcopy(parts)
        meta[3][0][0] ^= 1
        for n in meta[7]:
            n[26] ^= 0x5a
        metadata = work / 'metadata.dl'
        metadata.write_bytes(catalog.pack_library([dict(entry, image=binary.image(meta))]))
        admitted(metadata)
        mutations = []
        for kind in ('column', 'selector', 'product', 'connection'):
            changed = copy.deepcopy(parts)
            if kind == 'column':
                pin = next(p for p in changed[6] if u16(p, 2) == 19)
                pin[7], pin[8] = pin[8], pin[7]
            elif kind == 'selector':
                node = next(n for n in changed[7] if u16(n, 2) == 19 and n[27] == 3)
                node[7] ^= 1
            elif kind == 'product':
                node = next(n for n in changed[7] if n[4] == 14)
                struct.pack_into('<I', node, 10, u32(node, 10) + 46)
            else:
                changed[10][0][9] ^= 1
            bad = work / (kind + '.dl')
            bad.write_bytes(catalog.pack_library([dict(entry, image=binary.image(changed))]))
            mutations.append(bad)
        for lib in [changed_dl, *mutations]:
            assert 'generated PAL storage model' in native('csim', ['-fl', '-u', lib, 'p23s8', 'test'], 1)
            assert 'generated PAL storage model' in native('jedcompare', ['--sequential', '-u', lib,
                  '-d', 'p23s8', 'test.jed', 'test.jed'], 2)
    print(f'PASS: paired storage tables, source mutation and {checks} checks')


if __name__ == '__main__':
    main()
