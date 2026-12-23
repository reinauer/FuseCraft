#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit gate-array records, complete compiler maps and product capacity."""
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
sys.path.insert(0, str(ROOT/'tools'))
import devcompile
from devlang import binary, catalog, model, syntax
from devlang.compare import compare_libraries
from defects import fuses
from devdefault import check_metadata
from csim_pls_gates import GEOMETRY


def main():
    bindir = Path(sys.argv[1]).resolve()
    source = (ROOT/'devices/families/pls_gates.dev').read_text()
    models = {m['mnemonic']: m for m in model.models(syntax.parse(source))}
    generated = devcompile.compile_text(source)
    new = {e['name']: e['image'] for e in catalog.entries(generated)}
    archived = devcompile.compile_directory(ROOT/'devices', list(GEOMETRY), hardware=False)
    old = {e['name']: e['image'] for e in catalog.entries(archived)}
    assert set(new) == set(GEOMETRY)
    hashes = {
        'f103': '575d829f3472b48b5b0c03761f89cc753725f2c061c90fd2c24282cbfb9a7173',
        'f162': '588ac9c3e52967aa12ccc2f894b47ac41b8957f98bc0b1cbfcdc5683eedbff5d',
        'f163': '088847bee43af6c86fefb716d556a9c60133dfc0a8cd9ac3d3f7c2f3dfe88389',
    }
    for name, result in compare_libraries(generated, archived).items():
        expected = {'attributes', 'fuse_plot'} | ({'connections'} if name == 'f162' else set())
        assert not result['canonical_equal'] and {d['section'] for d in result['differences']} == expected, (name, result)
    for name, (pins, inputs, outputs, enable, stride, selectors) in GEOMETRY.items():
        h = models[name]
        assert h['package'].pins == pins and h['input_width'] == len(inputs)*2
        assert list(h['columns']) == inputs and h['outputs'] == outputs
        assert h['array'].rows == len(outputs) and h['array'].columns == stride
        assert set(h['fuse_owners']) == set(range(len(outputs)*(2*len(inputs)+1)))
        assert [c['polarity'].positions for c in h['cells']] == [(p,) for p in selectors]
        actual = catalog.preserve_compatibility(new[name], old[name], name)
        a, b = map(catalog.records, (actual, old[name]))
        assert hashlib.sha256(b''.join(b[8])).hexdigest() == hashes[name]
        assert b[11] == [bytes(24)] and a[11] == []
        b[11] = []
        attrs = b[3][0]
        assert struct.unpack_from('<H', attrs)[0] == (9 if name == 'f103' else 7)
        assert struct.unpack_from('<H', attrs,37)[0] == 70
        assert struct.unpack_from('<H', attrs,10)[0] == len(outputs)
        struct.pack_into('<H', attrs,0,1)
        struct.pack_into('<H', attrs,10,0)
        # Expansion requires at least ten initial workspace rows. This
        # allocation is independent of each gate's single physical product.
        struct.pack_into('<H', attrs,37,max(10,len(outputs)))
        if name == 'f162':
            # The trailing entry cannot match a node or pin: both identity
            # fields are zero. No control role is assigned to it either.
            assert b[10][-1] == bytes(13) and len(b[10]) == 7
            assert all(int.from_bytes(r[0:2], 'little') and int.from_bytes(r[2:4], 'little')
                       for section in (6, 7) for r in b[section])
            b[10].pop()
        # Every replacement plot address and bit is checked below.
        a[8] = b[8] = []
        assert a == b, name
        shuffled = catalog.records(old[name])
        for i, record in enumerate(shuffled[7]):
            record[26] = (i*17+record[5]) % 256
        shuffled[7].reverse()
        sentinel = binary.image(shuffled)
        attached = catalog.preserve_compatibility(new[name], sentinel, name)
        check_metadata(attached, new[name], sentinel, name)
    invalid = [
        ('fuses = 297', 'fuses = 298'), ('ground = 14', 'ground = 13'),
        ('rows = 9', 'rows = 8'), ('columns = 32', 'columns = 30'),
        ('row_stride = 33', 'row_stride = 32'), ('first_fuse = 0', 'first_fuse = 1'),
        ('connected = 0 disconnected = 1', 'connected = 1 disconnected = 0'),
        ('pin 8 { high = 0 low = 1 }', 'pin 8 { high = 2 low = 3 }'),
        ('index = 1', 'index = 0'), ('33 * index + 32', '33 * index + 31'),
        ('active_high = 1', 'active_high = 0'),
        ('global_enable = inverted(pin(19))', 'global_enable = pin(19)'),
        ('source = none', 'source = pin_level(pin)'),
        ('sum = product(logic, index)', 'sum = product(logic, index + 1)'),
        ('package = DIP28', 'package = DIP24'), ('pin = 18 index = 0', 'pin = 19 index = 0'),
    ]
    for before, after in invalid:
        assert before in source, before
        try:
            devcompile.compile_text(source.replace(before, after, 1))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted malformed gate model', after))
    env = dict(os.environ, FUSECRAFT_SHARE=str(bindir.parent/'share/fusecraft'))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    checks, designs = 0, 0
    with tempfile.TemporaryDirectory(prefix='devpls-gates-') as tmp:
        root = Path(tmp)
        libraries = {'default': bindir.parent/'share/fusecraft/fusecraft.dl',
                     'model': root/'model.dl', 'archive': root/'archive.dl'}
        libraries['model'].write_bytes(generated)
        libraries['archive'].write_bytes(archived)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir/(tool+('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, args, p.returncode, p.stdout, p.stderr)
            return p.stdout+p.stderr

        for name, (pins, inputs, outputs, enable, stride, selectors) in GEOMETRY.items():
            width, count = len(inputs)*2, len(outputs)
            for kind, library in libraries.items():
                work = root/f'{name}-{kind}'
                work.mkdir()
                run('devlib_read_test', [library, name, work/'read.image'], work)
                expected = catalog.preserve_compatibility(new[name], old[name], name) if kind == 'default' else new[name] if kind == 'model' else old[name]
                assert (work/'read.image').read_bytes() == expected
            # Every dedicated input and both equation/output polarities.
            # The complete map is predicted without the hardware lowerer.
            for pin, inverse, low in itertools.product(inputs, (0, 1), (0, 1)):
                design = f'Name test; Device {name}; pin {pin}=a;'
                expected = [0]*(count*(width+1))
                for i, p in enumerate(outputs):
                    design += f'pin {p}={"!" if (i+low)%2 else ""}q{i};q{i}={"!" if inverse else ""}a;'
                    expected[i*stride:i*stride+width] = [1]*width
                    expected[i*stride+2*inputs.index(pin)+inverse] = 0
                    expected[selectors[i]] = 1-(i+low)%2
                for kind, library in libraries.items():
                    work = root/f'{name}-{kind}'
                    (work/'test.pld').write_text(design)
                    run('cupl', ['-jiaxfm0', '-u', library, 'test.pld'], work)
                    designs += 1
                    bits = fuses(work/'test.jed')
                    assert bits == expected, (name, pin, inverse, low, kind)
                    vectors = [str(a)+'LH'[a ^ inverse]*count for a in (0, 1, 0)]
                    header = 'ORDER:a,'+','.join(f'q{i}' for i in range(count))+';\nVECTORS:\n'
                    (work/'test.si').write_text(header+'\n'.join(vectors)+'\n')
                    for flag in ('-l', '-fl'):
                        run('csim', [flag, '-u', library, 'test'], work)
                    hl = re.sub(r'\s+', '', (work/'test.hl').read_text()).strip('\x02\x03')
                    literals = ''.join('0HL-'[2*bits[i]+bits[i+1]]
                                       for i in range(width-2, -1, -2))
                    if kind == 'archive' and name != 'f103':
                        # Retain an exact check of the obsolete POL-header
                        # form. The documented H/L reader expects per-gate A.
                        expected_hl = '*POL'+''.join('LH'[bits[p]] for p in reversed(selectors))
                        expected_hl += ''.join(f'*G{i:02d}*I{literals}' for i in range(count))
                    else:
                        expected_hl = ''.join(f'*G{i:02d}*A'+ 'LH'[bits[selectors[i]]]+f'*I{literals}'
                                              for i in range(count))
                    assert hl == expected_hl, (name, kind, 'H/L format', hl, expected_hl)
                    if kind != 'archive':
                        plot = (work/'test.doc').read_text()
                        printed = re.findall(r'^\s*(\d{5})\s+([x-]+)\s*$', plot, re.M)
                        addresses = []
                        for address, text in printed:
                            start = int(address)
                            addresses += list(range(start, start+len(text)))
                            assert [int(v == '-') for v in text] == bits[start:start+len(text)]
                        assert addresses == list(range(len(bits))), (name, kind, len(addresses))
            for kind, library in libraries.items():
                work = root/f'{name}-{kind}'
                prefix = f'Name test;Device {name};pin {inputs[0]}=a;pin {inputs[1]}=b;pin {outputs[0]}=q;'
                for expression, expected in [('a & b', 0), ('a # b', 1)]:
                    (work/'test.pld').write_text(prefix+'q='+expression+';')
                    result = run('cupl', ['-jm0', '-u', library, 'test.pld'], work, expected)
                    if expected:
                        assert 'excessive number of product terms' in result.lower(), result
    print(f'PASS: {designs} full gate maps, {checks} native checks, {len(invalid)} malformed models, exact record audit')


if __name__ == '__main__':
    main()
