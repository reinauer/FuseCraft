#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""ECL16P hardware models, exact byte audits and independently derived maps."""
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
from csim_ecl16p import NAMES, OUTPUTS, COLUMNS, physical, row
from defects import fuses

PLOTS = {'p1016p4': '0c159bdcfcd4cdb3945775c403ef2732588c4d61753c04d13d2cb507354f5b2a',
         'p1016p8': '20b7501cb54ff09b0be0f492dfbdfb8034756cdab0c345e84be0120e71b5ce87',
         'p16p4c': '1b0d54d72d3244d1c40573253b244540e5a42631e1d3ef20426a849caf7257dd',
         'p16p8c': '0fc17307abb57fadd24e5bed29d7e031f0b9fb1efaad14e51550e786ea351268',
         'p16p4clcc': '980dda9623b6cbe8e6519b82115a8293e8433375ab4d4e9731c2783ad99cc3b9',
         'p16p8clcc': '39ec7584dfa1e9cef974af7cc1729808160fb847e7b7cdd90b1843ccf8fd3385'}


def audit(new, old, name):
    a = catalog.records(catalog.preserve_compatibility(new, old, name))
    b = catalog.records(old)
    count = NAMES[name]
    assert u16(b[3][0], 0) == (2 if name == 'p1016p8' else 1)
    assert u16(a[3][0], 0) == 1
    struct.pack_into('<H', b[3][0], 0, 1)
    assert u16(b[3][0], 37) == (70 if name.endswith('c') else 40)
    assert u16(a[3][0], 37) == 8 * count
    struct.pack_into('<H', b[3][0], 37, 8 * count)
    assert b[3][0][9:11] == bytes((0, count)) and a[3][0][9:11] == bytes(2)
    b[3][0][10] = 0
    if name.endswith('c'):
        for mc in range(count):
            positive, negative, products = b[7][3 * mc:3 * mc + 3]
            assert [r[4] for r in (positive, negative, products)] == [0, 0, binary.ARRAY]
            assert [r[5] for r in (positive, negative, products)] == [7, 6, 1]
            assert all(u16(r, 0) == mc + 1 and u16(r, 2) == physical(name, OUTPUTS[count][mc])
                       for r in (positive, negative, products))
            struct.pack_into('<H', products, 2, 0)
            b[7][3 * mc:3 * mc + 3] = [products, positive, negative]
    assert b[11] == [bytes(24)] and not a[11]
    b[11] = []
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == PLOTS[name]
    assert a[8]
    a[8] = b[8] = []  # Every generated address, bit and output label is checked below.
    assert a == b, (name, 'unreviewed ECL16P record difference')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    source = (ROOT / 'devices/families/pal_ecl_sum.dev').read_text()
    models = {h['mnemonic']: h for h in model.models(syntax.parse(source))}
    data = devcompile.compile_text(source)
    old_data = devcompile.compile_directory(ROOT / 'devices', sorted(NAMES), hardware=False)
    new, old, default = map(images, (data, old_data, library.read_bytes()))
    assert set(new) == set(old) == set(models) == set(NAMES)
    for name, h in models.items():
        count = NAMES[name]
        assert h['fuses'] == 2056 and h['array'].rows == 8 * count and h['array'].columns == 32
        assert h['array'].first_fuse == (512 if count == 4 else 0)
        assert h['columns'] == {pin: (high, high + 1) for pin, high in COLUMNS.items()}
        assert set(h['fuse_owners']) == set(range(2056))
        assert h['power'] == dict(negative_supply=12, supply=[6, 19, 24])
        # LCC views keep the DIP reference numbering behind a package map.
        assert h['package'].pins == (28 if name.endswith('lcc') else 24)
        assert all(h['package'].number(p) == physical(name, p) for p in range(1, 25))
        for mc, cell in enumerate(h['cells']):
            assert cell['pin'] == OUTPUTS[count][mc]
            assert cell['products'].first_row == 8 * mc and cell['products'].count == 8
            assert cell['polarity'].positions == ((2050 if count == 4 else 2048) + mc,)
            assert cell['polarity'].choices == dict(active_high=0, active_low=1)
            expected = count == 8 and mc in (0, 1, 6, 7)
            assert bool(cell['feedback']) == expected
            if expected:
                fb = cell['feedback']
                assert fb.source == syntax.symbol(f'pin_level({cell["pin"]})')
                assert (fb.high_column, fb.low_column) == h['columns'][cell['pin']]
        audit(new[name], old[name], name)
        assert default[name] == catalog.preserve_compatibility(new[name], old[name], name)
        # ARRAY identities deliberately omit their legacy physical-pin label.
        # Sentinels and shuffled records prove every donor remains its own.
        original = catalog.records(old[name])
        for record in original[7]:
            record[26] = 13 * u16(record, 0) + record[4]
        original[7].reverse()
        attached = catalog.records(catalog.preserve_compatibility(new[name], binary.image(original), name))
        assert all(r[26] == 13 * u16(r, 0) + r[4] for r in attached[7])
    invalid = [('fuses = 2056', 'fuses = 2057'), ('columns = 32', 'columns = 34'),
               ('negative_supply = 12', 'negative_supply = 11'),
               ('rows = 32 columns', 'rows = 31 columns'), ('first_fuse = 512', 'first_fuse = 0'),
               ('active_high = 0 active_low = 1', 'active_high = 1 active_low = 0'),
               ('polarity_fuse = 2050', 'polarity_fuse = 2051'),
               ('feedback_column = 10', 'feedback_column = 8'),
               ('source = pin_level(pin)', 'source = inverted(pin_level(pin))'),
               ('0..511, 1536..2049', '0..512, 1536..2049'),
               ('0..511, 1536..2049', '0..510, 1536..2049'),
               ('value = 0', 'value = 1'), ('package = DIP24', 'package = LCC28'),
               ('unconnected = [1, 8, 15, 22]', 'unconnected = [1, 8, 15]'),
               ('physical = [2, 3, 4, 5,', 'physical = [3, 4, 5,'),
               ('package = LCC28\n    pins = 28', 'package = LCC28\n    pins = 24')]
    for before, after in invalid:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted invalid ECL16P model', after))
    checks = designs = capacities = 0
    with tempfile.TemporaryDirectory(prefix='devecl16p-') as temp:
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
            assert p.returncode == expected, (work.name, tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, count in NAMES.items():
            work = root / name
            work.mkdir()
            first_row = 16 if count == 4 else 0
            first_selector = 2050 if count == 4 else 2048
            outputs = OUTPUTS[count]
            run('devlib_read_test', [library, name, work / 'loaded.image'], work)
            assert (work / 'loaded.image').read_bytes() == default[name]
            for pin, phase, inverse in itertools.product(sorted(set(COLUMNS) - set(outputs)), (0, 1), (0, 1)):
                body = f'Name test;Device {name};pin {physical(name, pin)}=a;'
                expected = [0] * 2056
                for mc, output in enumerate(outputs):
                    low = (mc + phase) % 2
                    body += f'pin {physical(name, output)}={"!" if low else ""}q{mc};'
                    body += f'q{mc}={"!" if inverse else ""}a;'
                    expected[first_selector + mc] = low
                    row(expected, first_row + 8 * mc, COLUMNS[pin] + inverse)
                for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                    target = work / label
                    target.mkdir(exist_ok=True)
                    (target / 'test.pld').write_text(body.replace(';', ';\n'))
                    run('cupl', ['-jafm0', '-u', lib, 'test.pld'], target)
                    bits = fuses(target / 'test.jed')
                    assert bits == expected, (name, pin, phase, inverse, label)
                    if label != 'archive':
                        plot = (target / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                        printed = re.findall(r'(?:(Pin|Pol) #(\d+)\s+)?(\d{5})\s+([x-]+)', plot)
                        seen = set()
                        for kind, output, address, chars in printed:
                            start = int(address)
                            assert chars == ''.join('x-'[v] for v in bits[start:start + len(chars)])
                            seen.update(range(start, start + len(chars)))
                            if kind == 'Pin':
                                assert int(output) == physical(name, outputs[(start // 32 - first_row) // 8])
                            elif kind == 'Pol':
                                assert int(output) == physical(name, outputs[start - first_selector])
                        assert seen == set(range(2056)), (name, sorted(set(range(2056)) - seen))
                        assert sum(k == 'Pin' for k, *_ in printed) == count
                        assert sum(k == 'Pol' for k, *_ in printed) == count
                    vectors = [str(a) + 'LH'[a ^ inverse] * count for a in (0, 1, 0)]
                    (target / 'test.si').write_text('ORDER:a,' + ','.join(f'q{i}' for i in range(count)) +
                                                  ';\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                    for flags in ('-l', '-fl'):
                        run('csim', [flags, '-u', lib, 'test'], target)
                    designs += 1
            if count == 8:
                for src, src_low, dest_low, inverse in itertools.product(
                        (0, 1, 6, 7), (0, 1), (0, 1), (0, 1)):
                    dest = 2 + src % 4
                    body = (f'Name test;Device {name};pin {physical(name, 1)}=a;'
                            f'pin {physical(name, outputs[src])}={"!" if src_low else ""}s;'
                            f'pin {physical(name, outputs[dest])}={"!" if dest_low else ""}q;'
                            f's=a;q={"!" if inverse else ""}s;')
                    expected = [0] * 2056
                    expected[2048 + src], expected[2048 + dest] = src_low, dest_low
                    row(expected, 8 * src, COLUMNS[1])
                    row(expected, 8 * dest, COLUMNS[outputs[src]] + (src_low ^ inverse))
                    for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                        target = work / label
                        (target / 'test.pld').write_text(body.replace(';', ';\n'))
                        run('cupl', ['-jam0', '-u', lib, 'test.pld'], target)
                        assert fuses(target / 'test.jed') == expected, (name, src, src_low, dest_low, inverse, label)
                        vectors = [str(a) + 'LH'[a] + 'LH'[a ^ inverse] for a in (0, 1, 0)]
                        (target / 'test.si').write_text('ORDER:a,s,q;\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                        for flags in ('-l', '-fl'):
                            run('csim', [flags, '-u', lib, 'test'], target)
                        designs += 1
            terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}'
                               for bit in range(4)) for value in range(9)]
            pins = (1, 2, 3, 9)
            body = f'Name test;Device {name};' + ''.join(f'pin {physical(name, p)}=a{i};'
                                                        for i, p in enumerate(pins))
            equations = []
            expected = [0] * 2056
            for mc, output in enumerate(outputs):
                body += f'pin {physical(name, output)}=q{mc};'
                equations.append(f'q{mc}=' + '#'.join(terms[:8]) + ';')
                for term in range(8):
                    row(expected, first_row + 8 * mc + term, *(COLUMNS[p] + (1 - (term >> bit & 1))
                        for bit, p in enumerate(pins)))
            (work / 'test.pld').write_text((body + ''.join(equations)).replace(';', ';\n'))
            for lib in (explicit, archive):
                run('cupl', ['-jm0', '-u', lib, 'test.pld'], work)
                assert fuses(work / 'test.jed') == expected
            equations[0] = equations[0][:-1] + '#' + terms[8] + ';'
            (work / 'test.pld').write_text((body + ''.join(equations)).replace(';', ';\n'))
            assert 'product terms' in run('cupl', ['-jm0', '-u', explicit, 'test.pld'], work, 1).lower()
            capacities += 1
    print(f'PASS: {len(models)} ECL16P models, {designs} native maps, {capacities} capacity limits, '
          f'{len(invalid)} invalid models and {checks} checks')


if __name__ == '__main__':
    main()
