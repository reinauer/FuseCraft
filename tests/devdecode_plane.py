#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check generated shared-bank routing against independent map coordinates."""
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
from devpal_shared import geometry
from csim_pal_ecl import COLUMNS, OUTPUTS
from csim_fixed_pal import DIP24_TO_LCC
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog, decoder
from devlang.compare import images
from devlang.syntax import Error
from defects import fuses


def tables(text):
    def literal(value):
        value = re.sub(r'UINT64_C\((\d+)\)', r'\1', value)
        value = re.sub(r'(\d+)u\b', r'\1', value)
        return ast.literal_eval(value.replace('{', '[').replace('}', ']'))
    arrays = {name: literal('{' + body + '}') for name, body in re.findall(
        r'static const devdecode_plane_(?:cell|bank|route)_t (plane_(?:cell|bank|route)_\d+)\[\] = \{\n(.*?)\n\};', text, re.S)}
    result = {}
    for row in re.findall(r'^    (\{"[pf][^\n]+, plane_cell_[^\n]+),$', text, re.M):
        values = literal(re.sub(r'\b(plane_(?:cell|bank|route)_\d+)\b', r'"\1"', row))
        keys = ('name', 'fuses', 'binding', 'active_fuses', 'pins', 'family', 'exclusive', 'startup', 'gated', 'enable',
                'cell_count', 'bank_count', 'route_count', 'cells', 'banks', 'routes')
        assert len(values) == len(keys)
        d = dict(zip(keys, values))
        for key in ('cells', 'banks', 'routes'):
            d[key] = arrays[d[key]]
            assert len(d[key]) == d.pop(key[:-1] + '_count')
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
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devdecode-plane-') as temp:
        root = Path(temp)
        def run(tool, args, code=0):
            nonlocal checks
            p = subprocess.run([str(bindir / (tool + ('.exe' if os.name == 'nt' else ''))), *map(str, args)],
                               cwd=root, env=env, text=True, capture_output=True, timeout=60)
            checks += 1
            assert p.returncode == code, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr
        def consumers(library, name, rejected=False):
            args = []
            if not rejected:
                listing = run('jedcompare', ['--list-state', '-u', library, '-d', name, 'test.jed'])
                states = re.findall(r'^([RL]\d+)=', listing, re.M)
                if states:
                    preload = ','.join(s + '=0' for s in states)
                    args = ['--preload-left', preload, '--preload-right', preload]
            for tool, args, code in [('csim', ['-fl', '-u', library, name, 'test'], int(rejected)),
                    ('jedcompare', ['--sequential', *args, '-u', library, '-d', name, 'test.jed', 'test.jed'], 2 if rejected else 0)]:
                result = run(tool, args, code)
                if rejected: assert 'does not match generated routed-plane model' in result
        for family in ('pal_shared', 'pal_ecl', 'pal_ecl_g8'):
            source = (ROOT / 'devices/families' / (family + '.dev')).read_text()
            data, descriptions = paired(source)
            entries = images(data)
            lib = root / 'model.dl'; lib.write_bytes(data)
            archive = root / 'archive.dl'
            archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', list(entries), hardware=False))
            for name, d in descriptions.items():
                if family == 'pal_shared':
                    cols, outputs, clock, oe, pins, registered, width, routes, terms, enables, count = geometry(name)
                    assert d['active_fuses'] == count
                    assert d['fuses'] == count + (8 if name == 'p20rs4mlcc' else 0)
                    assert d['pins'] == pins and d['exclusive'] == int('sp' not in name)
                    assert d['startup'] == int('sp' not in name) and not d['gated']
                    for i, c in enumerate(d['cells']):
                        first, rows = terms[i][0], len(terms[i])
                        b = d['banks'][c[1]]
                        assert b[0] == [first * width, rows, width]
                        assert b[1] == ([routes[first][0], rows, 2] if first in routes else [0, 0, 0])
                        assert b[2:] == [0,width,2 if first in routes else 0] and c[0] == outputs[i]
                        assert c[3] == int(i in registered) and c[4] == 0
                        assert c[5] == [width * (64 if 'sp' in name else 80) + i, 1, 1]
                        assert c[8] == ([enables[i] * width, 1, width] if i in enables else [0, 0, 0])
                        assert c[9:11] == [int(i in registered)] * 2
                        assert c[11:] == [[0xffffffff, 0, 0], 0, 0, 0, 0]
                    registered_output = 0 in registered
                else:
                    mapping = DIP24_TO_LCC if name.endswith('lcc') else {p:p for p in range(1,25)}
                    cols, outputs = [mapping[p] for p in COLUMNS], [mapping[p] for p in OUTPUTS]
                    assert d['fuses'] == d['active_fuses'] == 1352
                    assert d['exclusive'] and not d['startup'] and d['gated'] == int(family.endswith('g8'))
                    assert d['banks'] == [[[i*320,8,40],[1288+i*16,8,2],0,40,2] for i in range(4)]
                    for i,c in enumerate(d['cells']):
                        assert c[:4] == [outputs[i], i//2, i%2, 0]
                        assert c[4] == (mapping[1 if i < 4 else 13] if d['gated'] else 0)
                        assert c[6 if d['gated'] else 5] == [1280+i,1,0]
                    registered_output = False
                assert d['routes'] == [[p,2*i,2*i+1] for i,p in enumerate(cols)]
                a = next(p for p in cols if p not in outputs)
                body = f'Name test;Device {name};pin {a}=a;pin {outputs[0]}=q;q{".d" if registered_output else ""}=a;'
                if registered_output: body += f'pin {clock}=clk;pin {oe}=disable;'
                elif family == 'pal_shared': body += "q.oe='b'1;"
                (root / 'test.pld').write_text(body)
                (root / 'test.si').write_text('ORDER:' + (f'P{clock},P{oe},' if registered_output else '') +
                    f'P{a},P{outputs[0]};\nVECTORS:\n' + ('C0' if registered_output else '') + '0L\n' +
                    ('C0' if registered_output else '') + '1H\n')
                run('cupl', ['-jm0', '-u', lib, 'test.pld'])
                for library in (lib, default, archive): consumers(library, name)
                renamed = root / 'renamed.dl'
                renamed.write_bytes(catalog.pack_library([dict(name='myplane', image=entries[name])]))
                consumers(renamed, 'myplane')
                if name in ('p20rs8', 'p20rs10'):
                    other = 'p20rs10' if name == 'p20rs8' else 'p20rs8'
                    substituted = root / 'substituted.dl'
                    substituted.write_bytes(catalog.pack_library([dict(name=name, image=entries[other])]))
                    consumers(substituted, name, True)
                parts = catalog.records(entries[name])
                for label in ('metadata', 'column', 'routing', 'selector', 'link'):
                    changed = copy.deepcopy(parts)
                    if label == 'metadata': changed[3][0][0] = 9; changed[7][0][26] = 7
                    if label == 'column': next(r for r in changed[6] if r[7] != r[8])[7] ^= 2
                    if label == 'routing':
                        n = next(n for n in changed[7] if n[4] == 14 and n[28]);struct.pack_into('<I', n, 14, u32(n,14)+1)
                    if label == 'selector':
                        n = next(n for n in changed[7] if n[27] and n[4] != 14);struct.pack_into('<I', n,10,u32(n,10)+1)
                    if label == 'link':
                        if not changed[10]: continue
                        changed[10][0][2] ^= 1
                    mutant = root / 'mutant.dl'
                    mutant.write_bytes(catalog.pack_library([dict(name=name, image=binary.image(changed))]))
                    consumers(mutant, name, label != 'metadata')
                if name in ('p20rs8', 'p20rs10', 'p1020g8lcc'):
                    normalized = root / 'normalized.image'
                    run('devlib_read_test', [archive, name, normalized])
                    old = catalog.records(normalized.read_bytes())
                    for field in (4, 7, 11):
                        changed = copy.deepcopy(old)
                        if name == 'p1020g8lcc': next(r for r in changed[6] if r[5] == 12)[field] ^= 1
                        else: next(r for r in changed[7] if r[36] == 2)[field] = 1
                        mutant.write_bytes(catalog.pack_library([dict(name=name, image=binary.image(changed))]))
                        consumers(mutant, name, True)
            old, new = 'sources = [2, 1, 3,', 'sources = [3, 1, 2,'
            assert old in source
            changed_data, changed_tables = paired(source.replace(old, new, 1))
            changed_images = images(changed_data)
            for name, before in descriptions.items():
                after = changed_tables[name]
                if before == after: continue
                assert before['banks'] == after['banks'] and before['cells'] == after['cells']
                assert before['binding'] != after['binding'] and before['routes'] != after['routes']
                assert catalog.records(entries[name])[6] != catalog.records(changed_images[name])[6]
            name = next(n for n in descriptions if descriptions[n] != changed_tables[n])
            d = descriptions[name]
            a, q = d['routes'][0][0], d['cells'][0][0]
            assert not d['cells'][0][3]
            (root / 'test.pld').write_text(f'Name test;Device {name};pin {a}=a;pin {q}=q;q=a;' +
                                          ("q.oe='b'1;" if family == 'pal_shared' else ''))
            maps = []
            for content in (data, changed_data):
                lib.write_bytes(content)
                run('cupl', ['-jm0', '-u', lib, 'test.pld'])
                maps.append(fuses(root / 'test.jed'))
            first = d['banks'][d['cells'][0][1]][0][0]
            assert [i for i,(a,b) in enumerate(zip(*maps)) if a != b] == [first, first+4]
            for before, after in [('connected = 0 disconnected = 1', 'connected = 1 disconnected = 0'),
                                  ('rows(logic, 1, 14)', 'rows(logic, 1, 13)')]:
                if before not in source: continue
                try: paired(source.replace(before, after, 1))
                except Error: checks += 1
                else: raise AssertionError('invalid routing geometry accepted')
    print(f'PASS: {checks} shared routed-plane decoder checks')


if __name__ == '__main__': main()
