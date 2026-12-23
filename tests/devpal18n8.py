#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit the PAL18N8 model, preserved bytes, native maps and full plot."""
import hashlib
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
from devlang.compare import images, u16
from csim_pal18n8 import COLUMNS, OUTPUTS, row
from defects import fuses


def audit(new, old):
    a = catalog.records(catalog.preserve_compatibility(new, old, 'p18n8'))
    b = catalog.records(old)
    assert u16(b[3][0], 0) == u16(a[3][0], 0) == 1
    assert u16(b[3][0], 37) == 70 and u16(a[3][0], 37) == 10
    struct.pack_into('<H', b[3][0], 37, 10)
    assert b[3][0][9:11] == bytes((0, 8)) and a[3][0][9:11] == bytes(2)
    b[3][0][10] = 0
    assert sorted({u16(r, 0) for r in b[6]}) == list(range(1, 21))
    b[6].sort(key=lambda r: (u16(r, 2), r[4]))
    for r in b[6]:
        struct.pack_into('<H', r, 0, u16(r, 2))
    assert b[11] == [bytes(24)] and not a[11]
    b[11] = []
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == (
        'bc4f8bddfe10126751f3a43b68bb076d207a0647697297ee8b5c74cc4ef31fa4')
    assert a[8]
    a[8] = b[8] = []  # Native plots below check each label, address and bit.
    assert a == b, 'unreviewed PAL18N8 record difference'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    text = (ROOT / 'devices/families/pal18n8.dev').read_text()
    h, = model.models(syntax.parse(text))
    data = devcompile.compile_text(text)
    old_data = devcompile.compile_directory(ROOT / 'devices', ['p18n8'], hardware=False)
    generated, original, default = [images(d)['p18n8'] for d in (data, old_data, library.read_bytes())]
    assert h['array'].rows == 8 and h['array'].columns == 36
    assert h['package'].pins == 20 and h['fuses'] == 304
    assert set(h['fuse_owners']) == set(range(304))
    assert h['columns'] == {pin: (2 * i, 2 * i + 1) for i, pin in enumerate(COLUMNS)}
    for index, cell in enumerate(h['cells']):
        assert cell['pin'] == OUTPUTS[index]
        assert cell['products'].first_row == index and cell['products'].count == 1
        feedback = cell['feedback'].source
        assert feedback.selector.positions == (288 + index,)
        assert feedback.selector.choices == {'pad': 0, 'sum': 1}
        assert feedback.sources['sum'] is cell['products']
        assert model.call(feedback.sources['pad'], 'pin_level', 1) == (cell['pin'],)
        assert cell['drive'].positions == (296 + index,)
        assert cell['drive'].choices == {'input': 0, 'output': 1}
    audit(generated, original)
    assert default == catalog.preserve_compatibility(generated, original, 'p18n8')
    source = catalog.records(original)
    widths = {}
    for i, record in enumerate(source[7]):
        key = u16(record, 0), record[4]
        widths[key] = 19 + 11 * i
        record[26] = widths[key]
    source[7].reverse()
    attached = catalog.records(catalog.preserve_compatibility(generated, binary.image(source), 'p18n8'))
    assert all(r[26] == widths[u16(r, 0), r[4]] for r in attached[7])
    invalid = [('fuses = 304', 'fuses = 305'), ('rows = 8', 'rows = 9'),
               ('columns = 36', 'columns = 34'), ('ground = 10', 'ground = 11'),
               ('rows(logic, row, 1)', 'rows(logic, row, 2)'),
               ('source = sum polarity', 'source = state.q polarity'),
               ('polarity = active_low', 'polarity = active_high'),
               ('enable = drive.output', 'enable = always'),
               ('pad = pin_level(pin)', 'pad = pin_level(1)'),
               ('pad = 0 sum = 1', 'pad = 1 sum = 0'),
               ('input = 0 output = 1', 'input = 1 output = 0'),
               ('feedback_fuse = 288', 'feedback_fuse = 287'),
               ('enable_fuse = 296', 'enable_fuse = 295'),
               ('high = 2 low = 3', 'high = 0 low = 1'),
               ('pin = 19 row = 0', 'pin = 19 row = 1')]
    for before, after in invalid:
        assert before in text
        try:
            devcompile.compile_text(text.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted invalid NAND description', after))
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='devpal18n8-') as temp:
        root = Path(temp)
        explicit, archive = root / 'model.dl', root / 'archive.dl'
        explicit.write_bytes(data)
        archive.write_bytes(old_data)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        run('devlib_read_test', [library, 'p18n8', root / 'loaded.image'], root)
        assert (root / 'loaded.image').read_bytes() == default
        for mc, output in enumerate(OUTPUTS):
            for pair, pin in enumerate(COLUMNS):
                if pin == output:
                    continue
                for phase in (0, 1):
                    body = (f'Name test;Device p18n8;pin {pin}=a;pin {output}=!q;'
                            f'q={"!" if phase else ""}a;')
                    expected = [0] * 304
                    row(expected, mc, 2 * pair + phase)
                    expected[296 + mc] = 1
                    for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                        work = root / label
                        work.mkdir(exist_ok=True)
                        (work / 'test.pld').write_text(body.replace(';', ';\n'))
                        run('cupl', ['-jafm0', '-u', lib, 'test.pld'], work)
                        bits = fuses(work / 'test.jed')
                        assert bits == expected, (output, pin, phase, label)
                        rows = [str(a) + 'LH'[a ^ phase] for a in (0, 1, 0)]
                        (work / 'test.si').write_text('ORDER:a,q;\nVECTORS:\n' + '\n'.join(rows) + '\n')
                        for flags in ('-l', '-fl'):
                            run('csim', [flags, '-u', lib, 'test'], work)
                        if label != 'archive':
                            plot = (work / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                            assert re.findall(r'Pin #(\d+)', plot) == list(map(str, OUTPUTS))
                            assert re.findall(r'FB #(\d+)', plot) == list(map(str, OUTPUTS))
                            assert re.findall(r'OE #(\d+)', plot) == list(map(str, OUTPUTS))
                            printed = re.findall(r'\b(\d{5})\s+([x-]+)', plot)
                            assert len(printed) == 24
                            addresses = set()
                            for address, chars in printed:
                                address = int(address)
                                assert chars == ''.join('x-'[v] for v in bits[address:address + len(chars)])
                                addresses.update(range(address, address + len(chars)))
                            assert addresses == set(range(304))
                        designs += 1
        # The logical .int alias retains the declared source sense while
        # selecting the pre-inverter product on the physical feedback mux.
        for mc, output in enumerate(OUTPUTS):
            dest = (mc + 1) % 8
            pair = COLUMNS.index(output)
            for low in (0, 1):
                for phase in (0, 1):
                    body = (f'Name test;Device p18n8;pin 2=a;pin {output}={"!" if low else ""}s;'
                            f'pin {OUTPUTS[dest]}=q;s=a;q={"!" if phase else ""}s.int;')
                    expected = [0] * 304
                    row(expected, mc, 1 - low)
                    row(expected, dest, 2 * pair + (low ^ phase))
                    expected[288 + mc] = expected[296 + mc] = expected[296 + dest] = 1
                    for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                        work = root / label
                        (work / 'test.pld').write_text(body.replace(';', ';\n'))
                        run('cupl', ['-jam0', '-u', lib, 'test.pld'], work)
                        assert fuses(work / 'test.jed') == expected, (mc, low, phase, label)
                        rows = [str(a) + 'LH'[a] + 'LH'[a ^ phase] for a in (0, 1, 0)]
                        (work / 'test.si').write_text('ORDER:a,s,q;\nVECTORS:\n' + '\n'.join(rows) + '\n')
                        run('csim', ['-fl', '-u', lib, 'test'], work)
                        designs += 1
        # A NAND cell has exactly one data product.
        (root / 'test.pld').write_text('Name test;Device p18n8;pin 2=a;pin 3=b;pin 19=!q;q=a#b;')
        assert 'product terms' in run('cupl', ['-jm0', '-u', explicit, 'test.pld'], root, 1).lower()
    print(f'PASS: PAL18N8 model, {designs} native maps, {len(invalid)} invalid descriptions, {checks} checks')


if __name__ == '__main__':
    main()
