#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20XRP hardware records, compiler maps and split-product capacities."""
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
from devlang.compare import u16
from csim_pal20xrp import COLUMNS, OUTPUTS, NAMES, geometry, blank, row
from defects import fuses

PLOTS = {
    'p20xrp10': '720a75942e2f74f707647c25ecab2988af903919dbecbdd443c4ab36a9ddadbc',
    'p20xrp10lcc': 'd00619d4b328fcaa549f150a5c6c1b1afd1e757a2742295bde7d70b65953a1b1',
    'p20xrp4': 'b873a436130d7f95f2991ecfaff86f4a75986e96ce5113b9cd880b2e1044295e',
    'p20xrp4lcc': 'e5a2227ec701554a570c0be44c53f66b50e54733c46c093ac5c9cb397fcf00a9',
    'p20xrp6': '61ca755f7c46929619ec80e3a1abd4d18b0165e10d1cecc106cd1396200e8d6e',
    'p20xrp6lcc': '0e11060ba1d0ee870289433d6e35288e703df0973248c5eb44e2a7acaf8710c1',
    'p20xrp8': '6e1ed1b9bd315ebbe91d1cc266ae8bf01796b90615ac0530049d2927672c945d',
    'p20xrp8lcc': '5ddd2489f9f8c91665eb558c7c33a10fddb988f38f06e68d7ad76fcec60164c7',
}


def audit(actual, original, name):
    a = catalog.records(catalog.preserve_compatibility(actual, original, name))
    b = catalog.records(original)
    mapping, registered, starts, rows = geometry(name)
    h = b[3][0]
    assert u16(h, 0) == (2 if len(registered) == 4 else 1)
    assert u16(a[3][0], 0) == 1
    struct.pack_into('<H', h, 0, 1)
    assert u16(h, 37) == 70 and u16(a[3][0], 37) == rows
    struct.pack_into('<H', h, 37, rows)
    assert h[9:11] == bytes((0, 10)) and a[3][0][9:11] == bytes(2)
    h[10] = 0
    assert h[47] == h[49] == 0 and (a[3][0][47], a[3][0][49]) == (2, 1)
    h[47], h[49] = 2, 1
    b[6].sort(key=lambda r: u16(r, 2))
    for line, r in enumerate(b[6], 1):
        struct.pack_into('<H', r, 0, line)
    lines = {u16(r, 2): u16(r, 0) for r in b[6]}
    for r in b[10]:
        if r[10]:
            assert r[9] == 1 and u16(r, 5) in (binary.CK, binary.OE_TERM)
            struct.pack_into('<H', r, 0, lines[u16(r, 2)])
    if len(registered) == 4:
        # The third combinational cell owns OE5 and DATA6. These two
        # archival connections refer to the preceding array numbers.
        for r, old, new, function in [(b[10][14], 4, 5, binary.OE), (b[10][15], 5, 6, 0)]:
            assert (u16(r, 0), u16(r, 2), u16(r, 5), u16(r, 7)) == (old, mapping[21], function, 4)
            struct.pack_into('<H', r, 0, new)
    assert b[11] == [bytes(24)] and not a[11]
    b[11] = []
    assert a[8] and hashlib.sha256(b''.join(b[8])).hexdigest() == PLOTS[name]
    a[8] = b[8] = []
    assert a == b, (name, 'unreviewed raw-record difference')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent/'share/fusecraft/fusecraft.dl'
    source = (ROOT/'devices/families/pal20xrp.dev').read_text()
    models = {h['mnemonic']: h for h in model.models(syntax.parse(source))}
    assert set(models) == NAMES
    originals = {n: catalog.entries(devcompile.compile_text((ROOT/f'devices/cupl/{n}.dev').read_text()))[0]['image'] for n in NAMES}
    installed = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    for before, after in [('rows(logic, first_row + 2, 6)', 'rows(logic, first_row + 2, 5)'),
                          ('data = xor(xor(left, right), polarity)', 'data = xor(left, right)'),
                          ('power_up = low', 'power_up = unknown'), ('high = 0 low = 1', 'high = 2 low = 3'),
                          ('polarity_fuse = 3441', 'polarity_fuse = 3440'),
                          ('source = inverted(state.q)', 'source = state.q')]:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted invalid model', after))
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='devpal20xrp-') as temp:
        root = Path(temp)
        archive = root/'archive.dl'
        archive.write_bytes(catalog.pack_library([dict(name=n, image=originals[n]) for n in sorted(NAMES)]))
        explicit = root/'model.dl'
        explicit.write_bytes(devcompile.compile_text(source))
        def run(tool, args, work, expected=0):
            nonlocal checks
            result = subprocess.run([str(bindir/(tool+('.exe' if os.name == 'nt' else ''))), *map(str, args)],
                                    cwd=work, env=env, capture_output=True, text=True, timeout=30)
            checks += 1
            assert result.returncode == expected, (work.name, tool, args, result.returncode, result.stdout, result.stderr)
            return result.stdout+result.stderr
        for name, h in models.items():
            work = root/name
            work.mkdir()
            mapping, registered, starts, rows = geometry(name)
            audit(installed[name], originals[name], name)
            sentinel = catalog.records(originals[name])
            widths = {}
            for i, record in enumerate(sentinel[7]):
                identity = (u16(record, 0), 0 if record[4] == binary.ARRAY else u16(record, 2), record[4], record[5])
                record[26] = widths[identity] = (41+17*i)%256
            sentinel[7].reverse()
            attached = catalog.records(catalog.preserve_compatibility(installed[name], binary.image(sentinel), name))
            for record in attached[7]:
                identity = (u16(record, 0), 0 if record[4] == binary.ARRAY else u16(record, 2), record[4], record[5])
                assert record[26] == widths[identity]
            image = work/'native.image'
            run('devlib_read_test', [library, name, image], work)
            assert image.read_bytes() == installed[name]
            assert set(h['fuse_owners']) == set(range(rows*40+10))
            assert h['columns'] == {p: (2*i, 2*i+1) for i, p in enumerate(COLUMNS)}
            for mc, cell in enumerate(h['cells']):
                assert cell['pin'] == OUTPUTS[mc] and cell['registered'] == (mc in registered)
                assert cell['products'].first_row == starts[mc]+(mc not in registered)
                assert cell['products'].count == 8 and cell['split'] == (2 if mc in registered else 0)
                assert cell['polarity'].positions == (rows*40+mc,)
            for pin, inverse, phase in itertools.product(range(2, 12), (0, 1), (0, 1)):
                low = [(mc+phase)%2 for mc in range(10)]
                body = f'Name test;Device {name};pin {mapping[1]}=clk;pin {mapping[13]}=oe;pin {mapping[pin]}=a;'
                for mc, p in enumerate(OUTPUTS):
                    body += f'pin {mapping[p]}={"!" if low[mc] else ""}q{mc};q{mc}{".d" if mc in registered else ""}={"!" if inverse else ""}a;'
                (work/'test.pld').write_text(body.replace(';', ';\n'))
                run('cupl', ['-jafm0', 'test.pld'], work)
                bits = fuses(work/'test.jed')
                expected = blank(registered, starts, rows, [1-v for v in low])
                for mc in range(10):
                    row(expected, starts[mc]+(0 if mc in registered else 1), 2*COLUMNS.index(pin)+inverse)
                assert bits == expected, (name, pin, inverse, phase)
                plot = (work/'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                printed = re.findall(r'(?:(Pin|Pol) #(\d+)\s+)?(\d{5})\s+([x-]+)', plot)
                assert len(printed) == rows+10, (name, plot)
                for index, (kind, label, address, chars) in enumerate(printed):
                    start, width = (40*index, 40) if index < rows else (40*rows+index-rows, 1)
                    assert int(address) == start and chars == ''.join('x-'[b] for b in bits[start:start+width])
                    expected_label = str(mapping[OUTPUTS[starts.index(index)]]) if index in starts else str(mapping[OUTPUTS[index-rows]]) if index >= rows else ''
                    assert label == expected_label
                    assert kind == (('Pin' if index < rows else 'Pol') if label else '')
                vectors, state = [], 0
                for clk, a in [('C', 0), ('0', 1), ('C', 1), ('0', 0), ('C', 0)]:
                    if clk == 'C': state = a
                    vectors.append(f'{clk}{a}0'+''.join('LH'[(state if mc in registered else a)^inverse] for mc in range(10)))
                (work/'test.si').write_text('ORDER:clk,a,oe,'+','.join(f'q{mc}' for mc in range(10))+';\nVECTORS:\n'+'\n'.join(vectors)+'\n')
                for flags in ('-l', '-fl'): run('csim', [flags, 'test'], work)
                for source_library in (explicit, archive):
                    run('cupl', ['-jam0', '-u', source_library, 'test.pld'], work)
                    actual = fuses(work/'test.jed')
                    reference = expected.copy()
                    assert actual == reference, (name, source_library.name, pin, inverse, phase,
                        [(i, a, b) for i, (a, b) in enumerate(zip(actual, reference)) if a != b])
                designs += 1
            body = f'Name test;Device {name};pin {mapping[1]}=clk;'+''.join(f'pin {mapping[p]}=a{i};' for i, p in enumerate(range(2, 6)))
            mc = min(registered)
            body += f'pin {mapping[OUTPUTS[mc]]}=!q;'
            terms = [' & '.join(('' if value>>bit & 1 else '!')+f'a{bit}' for bit in range(4)) for value in range(8)]
            for left, right, expected_code in [(terms[:2], terms[2:], 0), (terms[:3], terms[3:6], 1), (terms[:1], terms[1:], 1)]:
                (work/'test.pld').write_text((body+'q.d=('+ ' # '.join(left)+') $ ('+' # '.join(right)+');').replace(';', ';\n'))
                run('cupl', ['-jam0', 'test.pld'], work, expected_code)
                if not expected_code:
                    bits = fuses(work/'test.jed')
                    expected = [0]*(40*rows+10)
                    for i in range(8):
                        row(expected, starts[mc]+i, *[2*COLUMNS.index(pin)+(1-(i>>bit & 1)) for bit, pin in enumerate(range(2, 6))])
                    assert bits == expected, (name, 'two-plus-six product capacity')
    print(f'PASS: {len(models)} PAL20XRP models, {designs} independent maps and {checks} native checks')


if __name__ == '__main__':
    main()
