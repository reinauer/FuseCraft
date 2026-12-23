#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check paired PLC generation and live library admission."""
import ast
import copy
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

from devdecode_v8 import ROOT, u16, u32
from defects import fuses
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog, decoder
from devlang.compare import images
from devlang.syntax import Error


def tables(text):
    def literal(value):
        value = re.sub(r'UINT64_C\((\d+)\)', r'\1', value)
        return ast.literal_eval(value.replace('{', '[').replace('}', ']'))
    arrays = {name: literal('{' + body + '}') for name, body in re.findall(
        r'static const devdecode_plc_(?:cell|route)_t (plc_(?:cell|route)_\d+)\[\] = \{\n(.*?)\n\};', text, re.S)}
    result = {}
    for row in re.findall(r'^    (\{"f(?:16|18|20)v8[^\n]+),$', text, re.M):
        values = literal(re.sub(r'\b(plc_(?:cell|route)_\d+)\b', r'"\1"', row))
        keys = ('name', 'fuses', 'binding', 'pins', 'ground', 'supply', 'clock', 'enable', 'enable_active',
                'combinational_view', 'cell_count', 'route_count', 'controls', 'preset', 'reset', 'cells', 'routes')
        assert len(values) == len(keys)
        description = dict(zip(keys, values))
        for key in ('cells', 'routes'): description[key] = arrays[description[key]]
        assert len(description['cells']) == description.pop('cell_count') == 8
        assert len(description['routes']) == description.pop('route_count')
        result[description.pop('name')] = description
    return result


def paired(source):
    models = []
    data = devcompile.compile_text(source, decoder_models=models)
    return data, tables(decoder.generate(models).decode())


def main():
    bindir = Path(sys.argv[1]).resolve()
    default = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(default.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devdecode-plc-') as temp:
        root = Path(temp)

        def run(tool, args, code=0):
            nonlocal checks
            result = subprocess.run([str(bindir / (tool + ('.exe' if os.name == 'nt' else ''))), *map(str, args)],
                                    cwd=root, env=env, text=True, capture_output=True, timeout=60)
            checks += 1
            assert result.returncode == code, (tool, args, result.returncode, result.stdout, result.stderr)
            return result.stdout + result.stderr

        def consumers(lib, name, rejected=False):
            result = run('csim', ['-fl', '-u', lib, name, 'test'], int(rejected))
            if rejected: assert 'does not match generated PLC model' in result
            result = run('jedcompare', ['--sequential', '-u', lib, '-d', name, 'test.jed', 'test.jed'], 2 if rejected else 0)
            if rejected: assert 'does not match generated PLC model' in result

        for family in ('plc_v8', 'plc18'):
            source = (ROOT / 'devices/families' / (family + '.dev')).read_text()
            data, descriptions = paired(source)
            entries = images(data)
            lib = root / 'hardware.dl'; lib.write_bytes(data)
            archive = root / 'archive.dl'
            archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', list(entries), hardware=False))
            for name, d in descriptions.items():
                wide, shared = name.startswith('f20'), name.startswith('f18')
                width, pins, last = (44, 24, 22) if wide else (36, 20, 19)
                base = 72 * width
                assert d['fuses'] == base + 25 + 72 * shared
                assert [d[k] for k in ('pins', 'ground', 'supply', 'clock', 'enable', 'enable_active')] == [pins, pins//2, pins, 1, pins//2+1, 0]
                assert d['controls'] == [base + 24, 1, 1]
                assert d['preset'] == ([2617, 1, 36] if shared else [0, 0, 0])
                assert d['reset'] == ([2653, 1, 36] if shared else [0, 0, 0])
                for i, c in enumerate(d['cells']):
                    assert c == [last-i, [base+i, 1, 1], [base+8+2*i, 2, 3], [0, 1, 2, 3],
                                 [(9*i+1)*width, 8, width], [9*i*width, 1, width], int(not shared), 1, 0]
                columns = ([2, 1, 3, 22, 4, 21, 5, 20, 6, 19, 7, 18, 8, 17, 9, 16, 10, 15, 11, 13, 14, 23] if wide else
                           [2, 19, 3, 18, 4, 17, 5, 16, 6, 15, 7, 14, 8, 13, 9, 12, 1, 11])
                assert d['routes'] == [[pin, 2*i, 2*i+1] for i, pin in enumerate(columns)]
                registered = not name.endswith('s')
                text = f'Name test;Device {name};pin 2=a;pin {last}=q;'
                if registered:
                    text += f'pin 1=clk;pin {pins//2+1}=oe;q.d=a;'
                    order, vectors = f'P1,P2,P{pins//2+1},P{last}', 'C00L\nC10H\nC11Z\nC00L\n'
                else:
                    text += 'q=a;'
                    order, vectors = f'P2,P{last}', '0L\n1H\n0L\n'
                (root / 'test.pld').write_text(text)
                (root / 'test.si').write_text(f'ORDER:{order};\nVECTORS:\n'+vectors)
                run('cupl', ['-jm0', '-u', lib, 'test.pld'])
                for library in (lib, default, archive):
                    consumers(library, name)
                    consumers(library, name[:-1])
                renamed = root / 'renamed.dl'
                renamed.write_bytes(catalog.pack_library([dict(name='myplc', image=entries[name])]))
                consumers(renamed, 'myplc')
                parts = catalog.records(entries[name])
                for label in ('metadata', 'columns', 'product', 'mode', 'links'):
                    changed = copy.deepcopy(parts)
                    if label == 'metadata': changed[3][0][0] = 9; changed[7][0][26] = 3
                    if label == 'columns': next(r for r in changed[6] if r[7] != r[8])[7] ^= 2
                    if label == 'product':
                        row = next(n for n in changed[7] if n[4] == 14 and n[27] > 1)
                        struct.pack_into('<I', row, 10, u32(row, 10) + width)
                    if label == 'mode':
                        row = next(n for n in changed[7] if n[29])
                        struct.pack_into('<I', row, 18, u32(row, 18) + 1)
                    if label == 'links': changed[10].pop()
                    mutant = root / 'mutant.dl'; mutant.write_bytes(catalog.pack_library([dict(name=name, image=binary.image(changed))]))
                    consumers(mutant, name, label != 'metadata')
                if name == 'f18v8zs':
                    changed = catalog.records(images(archive.read_bytes())[name])
                    row = next(n for n in changed[7] if n[4] == 2)
                    struct.pack_into('<I', row, 10, u32(row, 10) + 3)
                    mutant.write_bytes(catalog.pack_library([dict(name=name, image=binary.image(changed))]))
                    consumers(mutant, name, True)
            # A legal literal permutation changes native and generated routes
            # together, and exactly two bits of a simple compiled product.
            changed_source = source.replace('sources = [2, 19, 3', 'sources = [3, 19, 2').replace('sources = [2, 1, 3', 'sources = [3, 1, 2')
            changed_data, changed_tables = paired(changed_source)
            for name, d in descriptions.items():
                expected = copy.deepcopy(d)
                for r in expected['routes']:
                    if r[0] in (2, 3): r[0] = 5-r[0]
                expected['binding'] = changed_tables[name]['binding']
                assert expected['binding'] != d['binding'] and changed_tables[name] == expected
                assert any(u16(r, 2) == 2 and r[7:9] == b'\4\5' for r in catalog.records(images(changed_data)[name])[6])
            changed_lib = root / 'changed.dl'; changed_lib.write_bytes(changed_data)
            name = 'f18v8zs' if family == 'plc18' else 'f16v8s'
            (root / 'test.pld').write_text(f'Name test;Device {name};pin 2=a;pin 19=q;q=a;')
            maps = []
            for library in (lib, changed_lib):
                run('cupl', ['-jm0', '-u', library, 'test.pld']); maps.append(fuses(root/'test.jed'))
            delta = [i for i, (a,b) in enumerate(zip(*maps)) if a != b]
            assert len(delta) == 2 and {i % 36 for i in delta} == {0, 4}
            try: paired(source.replace('registered = 3', 'registered = 2', 1))
            except Error: checks += 1
            else: raise AssertionError('duplicate selector choice accepted')
    print(f'PASS: {checks} shared PLC decoder checks')


if __name__ == '__main__': main()
