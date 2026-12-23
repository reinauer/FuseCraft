#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check coupled M16 library/decoder generation and strict live-data binding."""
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

NAMES = {'m16v8a', 'm16v8as', 'm16v8ac', 'm16v8ar'}


def tables(text):
    def literal(value):
        value = re.sub(r'UINT64_C\((\d+)\)', r'\1', value)
        return ast.literal_eval(value.replace('{', '[').replace('}', ']'))
    groups = {name: literal('{' + body + '}') for name, body in re.findall(
        r'static const devdecode_m16_\w+_t (m16_\w+_\d+)\[\] = \{\n(.*?)\n\};', text, re.S)}
    result = {}
    for row in re.findall(r'^    (\{"m16v8a[^\n]+),$', text, re.M):
        values = literal(re.sub(r'\b(m16_\w+_\d+)\b', r'"\1"', row))
        name, fuses, binding, mode, pins, literals, stride, nc, ni, nf, cells, inputs, fixed = values
        assert (len(groups[cells]), len(groups[inputs]), len(groups[fixed])) == (nc, ni, nf)
        result[name] = dict(fuses=fuses, binding=binding, mode=mode, pins=pins, literals=literals,
                            stride=stride, cells=groups[cells], inputs=groups[inputs], fixed=groups[fixed])
    return result


def oracle(name, model, image):
    mode = name[-1]
    assert (model['fuses'], model['pins'], model['literals'], model['stride']) == (3136, 20, 32, 48)
    assert model['mode'] == {'s': 1, 'c': 2, 'r': 3}[mode]
    feedback = ([1, 19, 18, 17, 14, 13, 12, 11] if mode == 's' else
                [1, 18, 17, 16, 15, 14, 13, 11] if mode == 'c' else list(range(19, 11, -1)))
    inputs = [(i + 2, 4 * i, 4 * i + 1) for i in range(8)]
    inputs += [(pin, 4 * i + 2, 4 * i + 3) for i, pin in enumerate(feedback)]
    assert sorted(map(tuple, model['inputs'])) == sorted(inputs)
    records = catalog.records(image)
    arrays = {u16(n, 0): [u32(n, 10), u16(n, 31), n[27], n[28]] for n in records[7] if n[4] == 14}
    assert len(model['cells']) == 8
    for i, cell in enumerate(model['cells']):
        pin, comb, reg, enable, active, reg_active, cc, rc, choices, first, rows = cell
        assert (pin, cc, rc, first, rows) == (19-i, 40+i, 32+i, i*384, 8)
        assert comb[1:] == [[i*384 + (0 if mode == 's' else 48), 8 if mode == 's' else 7, 48], 32, 16]
        if mode == 'r':
            assert reg[1:] == [[i*384, 8, 48], 32, 16]
            assert reg_active == [[3096+i, 0], 1, 1]
        else:
            assert reg == [0, [0, 0, 0], 0, 0]
            assert reg_active == [[0, 0], 0, 0]
        if mode != 's':
            assert enable[1:] == [[i*384, 1, 48], 48, 0]
        else:
            assert enable == [0, [0, 0, 0], 0, 0]
        expected_active = ([[3096+i, 3112+i], 2, 0] if mode == 's' else
                           [[3104+i, 0], 1, int(i not in (0, 7))] if mode == 'c' else
                           [[3096+i, 0], 1, 0])
        assert active == expected_active
        expected_choices = (1 if i in (3, 4) else 9) if mode == 's' else 0
        assert choices == expected_choices
        for bank in (comb, reg, enable):
            number, (start, count, stride), width, or_width = bank
            if count:
                assert arrays[number] == [start, count, width, or_width]
                assert stride == width + or_width
    expected_fixed = {'s': [[3072,3079,1], [3088,3095,1], [3099,3100,0],
                            [3104,3111,0], [3115,3116,0]],
                      'c': [[3072,3079,1], [3088,3095,1], [3096,3104,0],
                            [3111,3111,0], [3112,3119,1]],
                      'r': [[3088,3095,1], [3104,3119,1]]}
    assert model['fixed'] == expected_fixed[mode]


def main():
    bindir = Path(sys.argv[1]).resolve()
    default = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(default.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devdecode-m16-') as temp:
        work = Path(temp)

        def run(command, directory=work, expected=0):
            nonlocal checks
            p = subprocess.run(list(map(str, command)), cwd=directory, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == expected, (command, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def native(tool, args, directory, expected=0):
            return run([bindir / (tool + ('.exe' if os.name == 'nt' else '')), *args], directory, expected)

        def generate(source, prefix, expected=0, selection=()):
            dl, c = work / (prefix + '.dl'), work / (prefix + '.c')
            run([sys.executable, ROOT / 'tools/devcompile.py', source, '-o', dl,
                 '--decoder-output', c, *selection], expected=expected)
            return dl, c

        source = ROOT / 'devices/families/native_logic_mode7.dev'
        text = source.read_text()
        dl, c = generate(source, 'canonical')
        models = tables(c.read_text())
        entries = {e['name']: e for e in catalog.entries(dl.read_bytes())}
        assert entries.keys() == NAMES
        assert models.keys() == NAMES - {'m16v8a'}
        for name, model in models.items():
            oracle(name, model, entries[name]['image'])
        for name in NAMES:
            selected_dl, selected_c = generate(ROOT / 'devices', name, selection=['--device', name])
            assert [e['name'] for e in catalog.entries(selected_dl.read_bytes())] == [name]
            # An auto-only library retains its aliases; their targets must
            # also be selected before that library can simulate a device.
            assert tables(selected_c.read_text()) == ({name: models[name]} if name in models else {})
        changed = work / 'changed.dev'
        changed.write_text(text.replace('((arg_pin * -4) + 78)', '((arg_pin * 4) - 46)').replace(
                                        '((arg_pin * -4) + 79)', '((arg_pin * 4) - 45)'))
        changed_dl, changed_c = generate(changed, 'changed')
        changed_models = tables(changed_c.read_text())
        changed_entries = {e['name']: e for e in catalog.entries(changed_dl.read_bytes())}
        for name, model in models.items():
            expected = copy.deepcopy(model)
            if name[-1] in 'cr':
                for item in expected['inputs']:
                    if item[0] in (range(13, 19) if name[-1] == 'c' else range(12, 20)):
                        item[1], item[2] = 4 * item[0] - 46, 4 * item[0] - 45
                expected['binding'] = changed_models[name]['binding']
                assert expected['binding'] != model['binding']
                assert changed_entries[name]['image'] != entries[name]['image']
            assert changed_models[name] == expected
        invalid = work / 'invalid.dev'
        invalid.write_text(text.replace('columns = 32 or_columns = 16', 'columns = 31 or_columns = 16'))
        before = dl.read_bytes(), c.read_bytes()
        generate(invalid, 'canonical', 1)
        assert (dl.read_bytes(), c.read_bytes()) == before
        missing_dl, missing_c = generate(invalid, 'missing', 1)
        assert not missing_dl.exists() and not missing_c.exists()
        archive = work / 'archive.dl'
        archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', sorted(NAMES), hardware=False))
        assert {e['name']: e['image'] for e in catalog.entries(archive.read_bytes())} == {
            name: e['image'] for name, e in entries.items()}
        for name in sorted(NAMES):
            target = work / name
            target.mkdir()
            (target / 'test.pld').write_text(f'Name test;Device {name};Pin 2=a;Pin 19=q;q=a;')
            native('cupl', ['-jam0', '-u', dl, 'test.pld'], target)
            (target / 'test.pld').unlink()
            (target / 'test.abs').unlink()
            (target / 'test.si').write_text('ORDER:P2,P19;\nVECTORS:\n0L\n1H\n0L\n')

            def admitted(lib):
                native('csim', ['-fl', '-u', lib, name, 'test'], target)
                rows = [line[6:].replace(' ', '') for line in vector_lines((target / 'test.so').read_text())]
                assert rows == ['0L', '1H', '0L']
                assert 'Equivalent:' in native('jedcompare', ['--sequential', '-u', lib,
                       '-d', name, 'test.jed', 'test.jed'], target)

            for lib in (dl, default, archive):
                admitted(lib)
            if name == 'm16v8a':
                continue
            parts = catalog.records(entries[name]['image'])
            meta = copy.deepcopy(parts)
            meta[3][0][0] ^= 1
            for n in meta[7]:
                n[26] ^= 0x5a
            metadata = target / 'metadata.dl'
            metadata.write_bytes(catalog.pack_library([dict(entries[name], image=binary.image(meta))]))
            admitted(metadata)
            for kind in ('column', 'selector', 'product', 'or-column'):
                changed = copy.deepcopy(parts)
                if kind == 'column':
                    p = next(p for p in changed[6] if u16(p, 2) == 2)
                    p[7], p[8] = p[8], p[7]
                elif kind == 'product':
                    n = next(n for n in changed[7] if n[4] == 14)
                    struct.pack_into('<I', n, 10, u32(n, 10) + 48)
                else:
                    n = next(n for n in changed[7] if n[4] == 0)
                    if kind == 'selector':
                        n[7] ^= 1
                    else:
                        struct.pack_into('<I', n, 14, u32(n, 14) + 1)
                bad = target / (kind + '.dl')
                bad.write_bytes(catalog.pack_library([dict(entries[name], image=binary.image(changed))]))
                for tool, args, code in [('csim', ['-fl', '-u', bad, name, 'test'], 1),
                        ('jedcompare', ['--sequential', '-u', bad, '-d', name, 'test.jed', 'test.jed'], 2)]:
                    assert 'generated M16V8 model' in native(tool, args, target, code)
    print(f'PASS: three M16 modes, auto aliases, source mutations and {checks} checks')


if __name__ == '__main__':
    main()
