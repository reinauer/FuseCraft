#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PLS151 hardware records, independently predicted compiler maps and H/L."""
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
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog, model, syntax
from devlang.compare import images, u16
from csim_pls151 import COLUMNS, PADS, jed, row
from defects import fuses


def hl(bits, archive=False):
    def literals(index):
        base = 36 * index
        order = list(range(base + 10, base - 1, -2)) + list(range(base + 12, base + 36, 2))
        return ''.join('0HL-'[2 * bits[p] + bits[p + 1]] for p in order)
    text = '*DIR' + ''.join('A.'[v] for v in reversed(bits[552:]))
    text += '*POL' + ''.join('LH'[v] for v in reversed(bits[540:552]))
    for i in range(12):
        values = literals(i)
        text += f'*{"P" if archive else "T"}{i:02d}*I{values[:6]}*B'
        text += ('' if archive else 'I') + values[6:]
    for i, index in enumerate([12, 13, 14] if archive else [14, 13, 12]):
        values = literals(index)
        label = f'*D{i:02d}' if archive else f'*TD{2 - i}'
        text += label + '*I' + values[:6] + ('*B' if archive else '*BI') + values[6:]
    return text


def main():
    bindir = Path(sys.argv[1]).resolve()
    installed = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(installed.parent))
    env.pop('LIBCUPL', None)
    source = (ROOT / 'devices/families/pls151.dev').read_text()
    h, = model.models(syntax.parse(source))
    data = devcompile.compile_text(source)
    archive = devcompile.compile_directory(ROOT / 'devices', ['f151'], hardware=False)
    new, old, default = (images(v)['f151'] for v in (data, archive, installed.read_bytes()))
    assert h['package'].pins == 20 and (h['array'].rows, h['array'].columns) == (15, 36)
    assert h['columns'] == {p: (col, col + 1) for p, col in COLUMNS.items()}
    assert set(h['fuse_owners']) == set(range(564))
    assert [c['product'].first_row for c in h['controls']] == [14, 13, 12]
    assert all(c['polarity'] == 'active_low' for c in h['controls'])
    for i, c in enumerate(h['cells']):
        assert c['pin'] == PADS[i] and c['products'].first_row == i
        assert c['bank'] == i // 4
        assert c['polarity'].positions == (540 + i,) and c['polarity'].choices == dict(active_low=0, active_high=1)
        assert c['direction'].positions == (552 + i,) and c['direction'].choices == dict(output=0, input=1)
        assert c['enable'].selector == c['direction']
        assert c['enable'].sources == dict(output=syntax.symbol(f'inverted(control({i // 4}))'), input=syntax.symbol('low'))
        assert c['feedback'].source == syntax.symbol(f'pin_level({PADS[i]})')
    assert default == catalog.preserve_compatibility(new, old, 'f151')
    a, b = map(catalog.records, (default, old))
    assert u16(b[3][0], 0) == 13 and u16(a[3][0], 0) == 1
    struct.pack_into('<H', b[3][0], 0, 1)
    assert u16(b[3][0], 37) == 70 and u16(a[3][0], 37) == 15
    struct.pack_into('<H', b[3][0], 37, 15)
    assert b[3][0][9:11] == bytes((0, 12)) and a[3][0][9:11] == bytes(2)
    b[3][0][10] = 0
    assert b[11] == [bytes(24)] and not a[11]
    b[11] = []
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == \
        'a4c28647679dbccecdb106efbfb40b95db4f42939ae561b83e9b7f0c963fc2d8'
    a[8] = b[8] = []  # Every emitted fuse and H/L field is checked below.
    assert a == b, 'unreviewed PLS151 archival byte difference'
    sentinel = catalog.records(old)
    for record in sentinel[7]:
        record[26] = 13 * u16(record, 0) + u16(record, 2) + record[4]
    sentinel[7].reverse()
    attached = catalog.records(catalog.preserve_compatibility(new, binary.image(sentinel), 'f151'))
    assert all(r[26] == 13 * u16(r, 0) + u16(r, 2) + r[4] for r in attached[7])
    invalid = [('pins = 20', 'pins = 24'), ('fuses = 564', 'fuses = 565'),
               ('ground = 10', 'ground = 9'), ('rows = 15', 'rows = 14'),
               ('columns = 36', 'columns = 38'), ('product(logic, 14)', 'product(logic, 13)'),
               ('polarity = active_low', 'polarity = active_high'),
               ('first_fuse = 0', 'first_fuse = 1'), ('index = 1 bank', 'index = 0 bank'),
               ('active_high = 1', 'active_high = 0'), ('output = 0 input = 1', 'output = 1 input = 0'),
               ('552 + index', '551 + index'), ('540 + index', '539 + index'),
               ('bank = 1 feedback_column', 'bank = 0 feedback_column'),
               ('disabled = high_z', 'disabled = low'),
               ('source = pin_level(pin)', 'source = sum'),
               ('high = 0 low = 1', 'high = 2 low = 3')]
    for before, after in invalid:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after, 1))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted invalid PLS151 model', after))
    maps = checks = 0
    with tempfile.TemporaryDirectory(prefix='devpls151-') as temp:
        root = Path(temp)
        explicit, archived = root / 'model.dl', root / 'archive.dl'
        explicit.write_bytes(data)
        archived.write_bytes(archive)
        libraries = [('default', installed), ('model', explicit), ('archive', archived)]

        def run(tool, args, work=root, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def design(body, expected, order, vectors, plots=False):
            nonlocal maps
            for label, library in libraries:
                work = root / label
                work.mkdir(exist_ok=True)
                (work / 'test.pld').write_text(body.replace(';', ';\n'))
                run('cupl', ['-jiaxfm0', '-u', library, 'test.pld'], work)
                assert fuses(work / 'test.jed') == expected, (label, body)
                actual = re.sub(r'\s+', '', (work / 'test.hl').read_text()).strip('\x02\x03')
                assert actual == hl(expected, label == 'archive'), (label, body, actual, hl(expected))
                if plots and label != 'archive':
                    text = (work / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                    addresses = []
                    for address, bits in re.findall(r'(\d{5})\s+([x-]+)', text):
                        first = int(address)
                        addresses += list(range(first, first + len(bits)))
                        assert [int(v == '-') for v in bits] == expected[first:first + len(bits)]
                    assert addresses == list(range(564))
                (work / 'test.si').write_text('ORDER:' + order + ';\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                for flag in ('-l', '-fl'):
                    run('csim', [flag, '-u', library, 'test'], work)
                maps += 1

        run('devlib_read_test', [installed, 'f151', root / 'read.image'])
        assert (root / 'read.image').read_bytes() == default
        for source_pin, inverse, low in itertools.product(range(1, 7), (0, 1), (0, 1)):
            enables = [p for p in range(1, 7) if p != source_pin][:3]
            body = f'Name test;Device f151;pin {source_pin}=a;'
            body += ''.join(f'pin {p}=e{i};' for i, p in enumerate(enables))
            expected = [0] * 564
            for i, p in enumerate(PADS):
                body += f'pin {p}={"!" if (i + low) % 2 else ""}q{i};q{i}={"!" if inverse else ""}a;q{i}.oe=e{i // 4};'
                expected[540 + i] = 1 - (i + low) % 2
                row(expected, i, COLUMNS[source_pin] + inverse)
            for i, p in enumerate(enables):
                row(expected, 14 - i, COLUMNS[p])
            vectors = []
            for values in itertools.product((0, 1), repeat=4):
                a, *en = values
                vectors.append(''.join(map(str, values)) + ''.join('LH'[a ^ inverse] if en[i // 4] else 'Z' for i in range(12)))
            design(body, expected, 'a,e0,e1,e2,' + ','.join(f'q{i}' for i in range(12)), vectors, True)
        for src, offset, low, inverse in itertools.product(range(12), (1, 4), (0, 1), (0, 1)):
            dest = (src + offset) % 12
            expected = [0] * 564
            expected[552 + src] = 1
            expected[540 + dest] = 1 - low
            row(expected, dest, COLUMNS[PADS[src]] + inverse)
            row(expected, 14 - dest // 4, COLUMNS[1])
            body = (f'Name test;Device f151;pin 1=en;pin {PADS[src]}=a;'
                    f'pin {PADS[dest]}={"!" if low else ""}q;q={"!" if inverse else ""}a;q.oe=en;')
            design(body, expected, 'a,en,q', ['00Z', '10Z', '01' + 'LH'[inverse], '11' + 'LH'[1 ^ inverse]])
            expected = [0] * 564
            expected[540 + src], expected[540 + dest] = 1 - low, dest % 2
            row(expected, src, COLUMNS[1])
            row(expected, dest, COLUMNS[PADS[src]] + (low ^ inverse))
            row(expected, 14 - src // 4)
            row(expected, 14 - dest // 4)
            body = (f'Name test;Device f151;pin 1=a;pin {PADS[src]}={"!" if low else ""}q;'
                    f'pin {PADS[dest]}={"!" if dest % 2 == 0 else ""}r;q=a;r={"!" if inverse else ""}q;')
            design(body, expected, 'a,q,r', [str(a) + 'LH'[a] + 'LH'[a ^ inverse] for a in (0, 1, 0)])
        for label, library in libraries:
            for expression, status in [('a & b', 0), ('a # b', 1)]:
                (root / 'test.pld').write_text('Name test;Device f151;pin 1=a;pin 2=b;pin 7=q;q=' + expression + ';')
                run('cupl', ['-jm0', '-u', library, 'test.pld'], expected=status)
        entry, = catalog.entries(data)
        wrong = catalog.records(new)
        wrong[3][0][8] = 24
        entry['image'] = binary.image(wrong)
        (root / 'wrong.dl').write_bytes(catalog.pack_library([entry]))
        (root / 'test.jed').write_text(jed(expected, pins=24))
        text = run('jedcompare', ['-u', root / 'wrong.dl', '-d', 'f151', 'test.jed', 'test.jed'], expected=2)
        assert 'cannot be simulated from a JEDEC file' in text, text
    print(f'PASS: {maps} complete PLS151 maps, {checks} native checks, {len(invalid)} invalid models')


if __name__ == '__main__':
    main()
