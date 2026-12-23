#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check shared split-XOR model generation and decoder admission."""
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
from csim_v8h_jed import PLCC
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
        r'static const devdecode_xv_(?:cell|route)_t (xv_(?:cell|route)_\d+)\[\] = \{\n(.*?)\n\};', text, re.S)}
    result = {}
    for row in re.findall(r'^    (\{"g20xv10[^\n]+),$', text, re.M):
        values = literal(re.sub(r'\b(xv_(?:cell|route)_\d+)\b', r'"\1"', row))
        keys = ('name', 'fuses', 'binding', 'pins', 'clock', 'disable', 'cell_count', 'route_count', 'routing', 'cells', 'routes')
        assert len(values) == len(keys)
        d = dict(zip(keys, values))
        for key in ('cells', 'routes'): d[key] = arrays[d[key]]
        assert len(d['cells']) == d.pop('cell_count') == 10
        assert len(d['routes']) == d.pop('route_count') == 20
        result[d.pop('name')] = d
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
    source = (ROOT / 'devices/families/gal20x.dev').read_text()
    data, descriptions = paired(source)
    entries = images(data)
    assert len(entries) == 6 and len(descriptions) == 4
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devdecode-xv-') as temp:
        root = Path(temp)
        lib = root / 'hardware.dl'; lib.write_bytes(data)
        archive = root / 'archive.dl'
        archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', list(entries), hardware=False))

        def run(tool, args, code=0):
            nonlocal checks
            p = subprocess.run([str(bindir / (tool + ('.exe' if os.name == 'nt' else ''))), *map(str, args)],
                               cwd=root, env=env, text=True, capture_output=True, timeout=60)
            checks += 1
            assert p.returncode == code, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def consumers(library, name, rejected=False):
            result = run('csim', ['-fl', '-u', library, name, 'test'], int(rejected))
            if rejected: assert 'does not match generated XV model' in result
            result = run('jedcompare', ['--sequential', '-u', library, '-d', name, 'test.jed', 'test.jed'], 2 if rejected else 0)
            if rejected: assert 'does not match generated XV model' in result

        for name, d in descriptions.items():
            lcc, inputs = name.endswith('lcc'), name.startswith('g20xv10i')
            p = lambda pin: PLCC[pin-1] if lcc else pin
            assert (d['fuses'], d['pins'], d['clock'], d['disable']) == (1671, 28 if lcc else 24, p(1), p(13))
            assert d['routing'] == [1630, 1, int(inputs)]
            for i, cell in enumerate(d['cells']):
                assert cell == [p(23-i), [1600+i, 1, 1], [1610+i, 1, 0], [1620+i, 1, 0],
                                [(4*i+1)*40, 3, 40], [4*i*40, 4, 40], [4*i*40, 1, 40], 2, 1, 1]
            expected = [[p(i+2), 4*i, 4*i+1] for i in range(10)]
            expected += [[p(1 if inputs and i == 0 else 13 if inputs and i == 9 else 23-i), 4*i+2, 4*i+3] for i in range(10)]
            assert d['routes'] == expected
            (root / 'test.pld').write_text(f"Name test;Device {name};pin {p(2)}=a;pin {p(23)}=q;q=a;q.oe='b'1;")
            (root / 'test.si').write_text(f'ORDER:P{p(2)},P{p(23)};\nVECTORS:\n0L\n1H\n0L\n')
            run('cupl', ['-jm0', '-u', lib, 'test.pld'])
            for library in (lib, default, archive):
                consumers(library, name)
                consumers(library, 'g20xv10' + ('lcc' if lcc else ''))
            renamed = root / 'renamed.dl'; renamed.write_bytes(catalog.pack_library([dict(name='myxv', image=entries[name])]))
            consumers(renamed, 'myxv')
            parts = catalog.records(entries[name])
            for label in ('metadata', 'columns', 'split', 'polarity', 'clock', 'links'):
                changed = copy.deepcopy(parts)
                if label == 'metadata':
                    changed[3][0][0] = 8; changed[7][0][26] = 7
                    changed[7][0][2:4] = b'\0\0'  # Inactive array label, not its function endpoint.
                if label == 'columns': next(r for r in changed[6] if r[7] != r[8])[7] ^= 2
                if label == 'split': next(n for n in changed[7] if n[4] == 14 and n[33])[33] += 1
                if label == 'polarity':
                    node = next(n for n in changed[7] if n[29]); struct.pack_into('<I', node, 18, u32(node, 18)+1)
                if label == 'clock': next(r for r in changed[10] if u16(r, 5) == 15 and r[9])[2] += 1
                if label == 'links': changed[10].pop()
                mutant = root / 'mutant.dl'; mutant.write_bytes(catalog.pack_library([dict(name=name, image=binary.image(changed))]))
                consumers(mutant, name, label != 'metadata')
        old, new = 'physical = [2, 3, 4, 5', 'physical = [3, 2, 4, 5'
        assert source.count(old) == 1
        changed_data, changed_tables = paired(source.replace(old, new))
        changed_images = images(changed_data)
        for name, d in descriptions.items():
            expected = copy.deepcopy(d)
            if name.endswith('lcc'):
                expected['clock'] = 3
                for route in expected['routes']:
                    if route[0] in (2, 3): route[0] = 5-route[0]
                expected['binding'] = changed_tables[name]['binding']
                assert expected['binding'] != d['binding']
                links = catalog.records(changed_images[name])[10]
                assert any(u16(r, 2) == 3 and u16(r, 5) == 15 for r in links)
            assert changed_tables[name] == expected
        for before, after in [('split_xor = xor(left, right)', 'split_xor = xor(left, sum)'),
                              ('registered = inverted(state.q)', 'registered = state.q')]:
            try: paired(source.replace(before, after, 1))
            except Error: checks += 1
            else: raise AssertionError('invalid dataflow accepted')
    print(f'PASS: {checks} shared XV decoder checks')


if __name__ == '__main__': main()
