#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit PAL20RP geometry, selector placement and register polarity paths."""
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
from devlang.compare import canonical, u16
from csim_fixed_pal import DIP24_TO_LCC
from csim_pal20rp_feedback import PAL20RP_FEEDBACK
from defects import fuses

NAMES = {f'p20rp{n}{enhanced}{suffix}' for enhanced, counts in (('', (4, 6, 8)), ('a', (4, 6, 8, 10)))
         for n in counts for suffix in ('', 'lcc')}


def geometry(name):
    base = name.removesuffix('lcc')
    enhanced = base.endswith('a')
    count = 10 if enhanced else 8
    registered = int(base[5:].removesuffix('a'))
    outputs = list(range(23 if enhanced else 22, 13 if enhanced else 14, -1))
    cells = set(range((count-registered)//2, (count+registered)//2))
    starts, cursor = [], 0
    for i in range(count):
        starts.append(cursor)
        cursor += 8 + int(enhanced and i not in cells)
    columns = [p for pair in zip(range(2, 12), range(23, 13, -1)) for p in pair]
    return enhanced, outputs, cells, starts, cursor, columns


def audit(actual, original, name):
    a, _ = canonical(actual, repairs=False, family='pal_fixed')
    b, _ = canonical(original, repairs=False, family='pal_fixed')
    enhanced, outputs, registered, starts, rows, columns = geometry(name)
    assert u16(b[3][0], 0) == ({4: 2, 6: 3, 8: 4, 10: 2}[len(registered)] if enhanced else 1)
    assert u16(b[3][0], 37) == 70
    struct.pack_into('<H', b[3][0], 0, 1)
    struct.pack_into('<H', b[3][0], 37, rows)
    if enhanced:
        assert b[3][0][47] == b[3][0][49] == 0
        b[3][0][47], b[3][0][49] = 2, 1
    for old, new, column, kind in PAL20RP_FEEDBACK.get(name, []):
        matches = [r for r in b[6] if u16(r, 2) == old and r[4:6] == bytes((0, kind))
                   and r[7:9] == bytes((column, column+1))]
        assert len(matches) == 1
        struct.pack_into('<H', matches[0], 2, new)
    if name == 'p20rp8alcc':
        matches = [r for r in b[6] if u16(r, 2) == 8 and r[4:6] == bytes((0, 0))
                   and r[7:9] == bytes((20, 21))]
        assert len(matches) == 1
        struct.pack_into('<H', matches[0], 2, 9)
    if name in ('p20rp4a', 'p20rp6a'):
        unused = [r for r in b[4] if r == binary.text_field('io', 20) + bytes([binary.IO])]
        assert len(unused) == 1 and all(r[4] != binary.IO for r in b[6] + b[7])
        b[4].remove(unused[0])
    if len(registered) == 10:
        assert b[4][0] == binary.text_field('oe', 20) + bytes([binary.OE])
        assert all(r[4] != binary.OE for r in b[7])
        b[4].pop(0)
    if not enhanced and len(registered) in (6, 8):
        for row in list(b[7]):
            if row[36] == 2:
                i = b[7].index(row)
                assert [r[4] for r in b[7][i-1:i+3]] == [binary.ARRAY, 0, binary.D, binary.D]
                b[7][i:i+3] = b[7][i+1:i+3] + [row]
    b[6].sort(key=lambda r: u16(r, 2))
    for line, row in enumerate(b[6], 1):
        struct.pack_into('<H', row, 0, line)
    lines = {u16(r, 2): u16(r, 0) for r in b[6]}
    for row in b[10]:
        if row[10]:
            assert u16(row, 5) in (binary.CK, binary.OE_TERM)
            struct.pack_into('<H', row, 0, lines[u16(row, 2)])
    # Every array and polarity bit in the generated plot is checked below.
    a[8] = b[8] = []
    if a != b:
        for section, (ra, rb) in enumerate(zip(a, b)):
            if ra != rb:
                print(name, 'section', section, 'lengths', len(ra), len(rb))
                for i, (x, y) in enumerate(zip(ra, rb)):
                    if x != y: print(i, [(j, c, d) for j, (c, d) in enumerate(zip(x, y)) if c != d])
    assert a == b, (name, 'unreviewed PAL20RP record difference')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    source = (ROOT / 'devices/families/pal20rp.dev').read_text()
    models = {m['mnemonic']: m for m in model.models(syntax.parse(source))}
    assert set(models) == NAMES
    installed = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    original_data = devcompile.compile_directory(ROOT / 'devices', sorted(NAMES), hardware=False)
    originals = {e['name']: e['image'] for e in catalog.entries(original_data)}
    for before, after in [('active_low = 0', 'active_low = 1'),
                          ('polarity_fuse = 2560', 'polarity_fuse = 2559'),
                          ('polarity_fuse = 2561', 'polarity_fuse = 2560'),
                          ('data = xor(sum, polarity)', 'data = sum'),
                          ('source = inverted(xor(state.q, polarity))', 'source = inverted(state.q)'),
                          ('power_up = low', 'power_up = unknown'),
                          ('high = 0 low = 1', 'high = 2 low = 3')]:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(f'accepted invalid PAL20RP model: {after}')
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='devpal20rp-') as temp:
        root = Path(temp)
        archive = root / 'archive.dl'
        archive.write_bytes(original_data)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, h in models.items():
            work = root / name
            work.mkdir()
            audit(installed[name], originals[name], name)
            image = work / 'native.image'
            run('devlib_read_test', [library, name, image], work)
            assert image.read_bytes() == installed[name], name
            enhanced, outputs, registered, starts, rows, columns = geometry(name)
            physical = lambda p: DIP24_TO_LCC[p] if name.endswith('lcc') else p
            count = len(outputs)
            qf = rows*40+count
            assert h['array'].rows == rows and h['array'].columns == 40
            assert set(h['fuse_owners']) == set(range(qf))
            assert h['columns'] == {p: (2*i, 2*i+1) for i, p in enumerate(columns)}
            assert h['power_up'] == int(enhanced) and h['pre_register_polarity'] == enhanced
            for i, cell in enumerate(h['cells']):
                assert cell['pin'] == outputs[i] and cell['registered'] == (i in registered)
                assert cell['products'].first_row == starts[i]+(i not in registered)
                assert cell['products'].count == 8-(not enhanced and i not in registered)
                assert cell['polarity'].positions == (rows*40+i,)
                assert cell['polarity'].choices == dict(active_low=0, active_high=1)
            for pin in [p for p in columns if p not in outputs]:
                for phase in (0, 1):
                    for inverse in (0, 1):
                        low = [(i+phase)%2 for i in range(count)]
                        body = f'Name test;Device {name};pin {physical(pin)}=a;pin {physical(1)}=clk;pin {physical(13)}=oe;'
                        for i, output in enumerate(outputs):
                            body += f'pin {physical(output)}={"!" if low[i] else ""}q{i};'
                            body += f'q{i}{".d" if i in registered else ""}={"!" if inverse else ""}a;'
                        (work / 'test.pld').write_text(body)
                        run('cupl', ['-jafm0', 'test.pld'], work)
                        bits = fuses(work / 'test.jed')
                        expected = [0]*(rows*40) + [1-v for v in low]
                        for i in range(count):
                            row = starts[i]
                            if i not in registered:
                                expected[row*40:(row+1)*40] = [1]*40
                                row += 1
                            expected[row*40:(row+1)*40] = [1]*40
                            expected[row*40+2*columns.index(pin)+inverse] = 0
                        assert bits == expected, (name, pin, phase, inverse)
                        plot = (work / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                        printed = re.findall(r'(?:(Pin|Pol) #(\d+)\s+)?(\d{5})\s+([x-]+)', plot)
                        assert len(printed) == rows+count, (name, plot)
                        for row, (kind, label, address, chars) in enumerate(printed):
                            start, width = (row*40, 40) if row < rows else (rows*40+row-rows, 1)
                            assert int(address) == start and chars == ''.join('x-'[b] for b in bits[start:start+width])
                            expected_label = str(physical(outputs[starts.index(row)])) if row in starts else str(physical(outputs[row-rows])) if row >= rows else ''
                            assert label == expected_label
                            assert kind == (('Pin' if row < rows else 'Pol') if label else '')
                        vectors, state = [], 0
                        for clock, value in [('C', 0), ('0', 1), ('C', 1), ('0', 0), ('C', 0)]:
                            if clock == 'C':
                                state = value
                            vectors.append(f'{clock}{value}0' + ''.join('LH'[(state if i in registered else value)^inverse] for i in range(count)))
                        order = ['clk', 'a', 'oe'] + [f'q{i}' for i in range(count)]
                        (work / 'test.si').write_text('ORDER:' + ','.join(order) + ';\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                        for flags in ('-l', '-fl'):
                            run('csim', [flags, 'test'], work)
                        run('cupl', ['-jam0', '-u', archive, 'test.pld'], work)
                        assert fuses(work / 'test.jed') == bits, name
                        designs += 1
            # Populate every data sum, independently of the emitted resource
            # counts. Enhanced combinational cells keep eight data terms.
            inputs = [2, 3, 4, 5]
            terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}'
                                for bit in range(4)) for value in range(9)]
            body = f'Name test;Device {name};pin {physical(1)}=clk;pin {physical(13)}=oe;' + ''.join(
                f'pin {physical(pin)}=a{i};' for i, pin in enumerate(inputs))
            equations = []
            for i, output in enumerate(outputs):
                body += f'pin {physical(output)}=!q{i};'
                terms_count = 8-(not enhanced and i not in registered)
                equations.append(f'q{i}{".d" if i in registered else ""}=' + ' # '.join(terms[:terms_count]) + ';')
            (work / 'test.pld').write_text(body.replace(';', ';\n') + '\n'.join(equations))
            run('cupl', ['-jam0', 'test.pld'], work)
            bits = fuses(work / 'test.jed')
            expected = [0]*qf
            for i in range(count):
                start = starts[i]
                if i not in registered:
                    expected[start*40:(start+1)*40] = [1]*40
                    start += 1
                for term in range(8-(not enhanced and i not in registered)):
                    row = start+term
                    expected[row*40:(row+1)*40] = [1]*40
                    for bit, pin in enumerate(inputs):
                        expected[row*40+2*columns.index(pin)+(1-(term >> bit & 1))] = 0
            assert bits == expected, (name, 'full product capacity')
            run('cupl', ['-jam0', '-u', archive, 'test.pld'], work)
            assert fuses(work / 'test.jed') == bits
            equations[0] = equations[0][:-1] + ' # ' + terms[8-(not enhanced and 0 not in registered)] + ';'
            (work / 'test.pld').write_text(body.replace(';', ';\n') + '\n'.join(equations))
            assert 'product terms' in run('cupl', ['-jam0', 'test.pld'], work, 1).lower()
            if name in ('p20rp4a', 'p20rp6a', 'p20rp10a', 'p20rp10alcc'):
                extension = 'io' if len(registered) < 10 else 'oe'
                (work / 'test.pld').write_text(f'Name test;Device {name};pin {physical(2)}=a;pin {physical(outputs[0])}=q;q.{extension}=a;')
                # The removed alias had no matching function resources.
                for lib in (archive, library):
                    run('cupl', ['-jam0', '-u', lib, 'test.pld'], work, 1)
    print(f'PASS: {len(models)} PAL20RP models, {designs} independent maps and {checks} native checks')


if __name__ == '__main__':
    main()
