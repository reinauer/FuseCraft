#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL1016C4 hardware, exact archival deltas and complete emitted maps."""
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
from csim_ecl16c4 import COLUMNS, PAIRS, jed, row
from defects import fuses


def audit(new, old):
    a = catalog.records(catalog.preserve_compatibility(new, old, 'p1016c4'))
    b = catalog.records(old)
    assert u16(b[3][0], 37) == 40 and u16(a[3][0], 37) == 32
    struct.pack_into('<H', b[3][0], 37, 32)
    assert b[3][0][9:11] == bytes((0, 8)) and a[3][0][9:11] == bytes(2)
    b[3][0][10] = 0
    assert b[11] == [bytes(24)] and not a[11]
    b[11] = []
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == \
        '8ec431a07bfe5e66996220478169ea5304c6d561efebe8d3c4fbb61e677ba3a4'
    assert a[8]
    a[8] = b[8] = []  # Every generated fuse and both output labels are checked below.
    assert a == b, 'unreviewed PAL1016C4 record difference'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    source = (ROOT / 'devices/families/pal_ecl_complementary.dev').read_text()
    h, = model.models(syntax.parse(source))
    data = devcompile.compile_text(source)
    old_data = devcompile.compile_directory(ROOT / 'devices', ['p1016c4'], hardware=False)
    new, old, default = (images(d)['p1016c4'] for d in (data, old_data, library.read_bytes()))
    assert h['mnemonic'] == 'p1016c4' and h['package'].pins == 28
    assert (h['array'].rows, h['array'].columns, h['array'].first_fuse) == (32, 32, 512)
    assert h['columns'] == {pin: (column, column + 1) for pin, column in COLUMNS.items()}
    assert h['power'] == dict(negative_supply=14, supply=[7, 23, 28])
    assert set(h['unused']) == set(range(512)) | set(range(1536, 2056))
    assert set(h['fuse_owners']) == set(range(2056))
    assert len(h['cells']) == 4
    for i, cell in enumerate(h['cells']):
        assert cell['products'].first_row == 8 * i and cell['products'].count == 8
        assert cell['outputs'] == [dict(pin=PAIRS[i][0], polarity='active_high'),
                                   dict(pin=PAIRS[i][1], polarity='active_low')]
    audit(new, old)
    assert default == catalog.preserve_compatibility(new, old, 'p1016c4')
    original = catalog.records(old)
    for record in original[7]:
        record[26] = 13 * u16(record, 0) + u16(record, 2) + record[4]
    original[7].reverse()
    attached = catalog.records(catalog.preserve_compatibility(new, binary.image(original), 'p1016c4'))
    assert all(r[26] == 13 * u16(r, 0) + u16(r, 2) + r[4] for r in attached[7])
    invalid = [('fuses = 2056', 'fuses = 2057'), ('columns = 32', 'columns = 34'),
               ('negative_supply = 14', 'negative_supply = 13'),
               ('rows = 32 columns', 'rows = 31 columns'), ('first_fuse = 512', 'first_fuse = 0'),
               ('rows(logic, 8, 8)', 'rows(logic, 0, 8)'),
               ('rows(logic, 8, 8)', 'rows(logic, 8, 7)'),
               ('pin = 25', 'pin = 24'), ('polarity = active_low', 'polarity = active_high'),
               ('source = sum', 'source = pin_level(1)'),
               ('pin 27 { high = 2 low = 3 }', 'pin 27 { high = 0 low = 1 }'),
               ('0..511, 1536..2055', '0..512, 1536..2055'),
               ('0..511, 1536..2055', '0..510, 1536..2055'),
               ('value = 0', 'value = 1'), ('package = PLCC28', 'package = DIP28')]
    for before, after in invalid:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted invalid PAL1016C4 model', after))
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='devecl16c4-') as temp:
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

        run('devlib_read_test', [library, 'p1016c4', root / 'loaded.image'], root)
        assert (root / 'loaded.image').read_bytes() == default
        for pin, phase in itertools.product(COLUMNS, (0, 1)):
            body = f'Name test;Device p1016c4;pin {pin}=a;'
            expected = [0] * 2056
            for mc, (true_pin, complement_pin) in enumerate(PAIRS):
                inverse = (mc + phase) % 2
                body += f'pin {true_pin}=q{mc};pin {complement_pin}=!n{mc};'
                body += f'q{mc}={"!" if inverse else ""}a;n{mc}={"!" if inverse else ""}a;'
                row(expected, 8 * mc, COLUMNS[pin] + inverse)
            for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                work = root / label
                work.mkdir(exist_ok=True)
                (work / 'test.pld').write_text(body.replace(';', ';\n'))
                run('cupl', ['-jafm0', '-u', lib, 'test.pld'], work)
                bits = fuses(work / 'test.jed')
                assert bits == expected, (pin, phase, label)
                if label != 'archive':
                    plot = (work / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                    printed = re.findall(r'(?:Pins #(\d+)\s*/\s*(\d+)\s+)?(\d{5})\s+([x-]+)', plot)
                    seen, pairs = set(), []
                    for true_pin, complement_pin, address, chars in printed:
                        start = int(address)
                        assert chars == ''.join('x-'[v] for v in bits[start:start + len(chars)])
                        seen.update(range(start, start + len(chars)))
                        if true_pin:
                            pair = int(true_pin), int(complement_pin)
                            assert pair == PAIRS[(start - 512) // 256]
                            pairs.append(pair)
                    assert seen == set(range(2056)), sorted(set(range(2056)) - seen)
                    assert sum(len(chars) for *_, chars in printed) == 2056
                    assert pairs == PAIRS, (pairs, plot)
                vectors = [str(a) + ''.join('LH'[a ^ ((mc + phase) % 2)] * 2 for mc in range(4))
                           for a in (0, 1, 0)]
                (work / 'test.si').write_text('ORDER:a,' + ','.join(f'q{i},n{i}' for i in range(4)) +
                                            ';\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                for flags in ('-l', '-fl'):
                    run('csim', [flags, '-u', lib, 'test'], work)
                designs += 1
        # A renamed image retains the same validated hardware semantics.
        for alias in ('p1016c4lcc', 'p1016c4x', 'p1012c4'):
            alias_library = root / (alias + '.dl')
            alias_library.write_bytes(devcompile.compile_text(source.replace('mnemonic = p1016c4',
                                                                             'mnemonic = ' + alias)))
            (root / 'test.jed').write_text(jed(expected, alias))
            run('jedcompare', ['--list-state', '-u', alias_library,
                               '-d', alias, 'test.jed'], root)
        terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}'
                           for bit in range(4)) for value in range(9)]
        pins = [1, 2, 3, 4]
        body = 'Name test;Device p1016c4;' + ''.join(f'pin {p}=a{i};' for i, p in enumerate(pins))
        expected = [0] * 2056
        equations = []
        for mc, (pin, _) in enumerate(PAIRS):
            body += f'pin {pin}=q{mc};'
            equations.append(f'q{mc}=' + '#'.join(terms[:8]) + ';')
            for term in range(8):
                row(expected, 8 * mc + term, *(COLUMNS[p] + (1 - (term >> bit & 1))
                                              for bit, p in enumerate(pins)))
        (root / 'test.pld').write_text((body + ''.join(equations)).replace(';', ';\n'))
        for lib in (library, explicit, archive):
            run('cupl', ['-jm0', '-u', lib, 'test.pld'], root)
            assert fuses(root / 'test.jed') == expected
        equations[0] = 'q0=' + '#'.join(terms) + ';'
        (root / 'test.pld').write_text((body + ''.join(equations)).replace(';', ';\n'))
        for lib in (library, explicit, archive):
            run('cupl', ['-jm0', '-u', lib, 'test.pld'], root, 1)
    print(f'PASS: {designs} complete ECL16C4 maps, {checks} native checks, '
          f'one capacity boundary and {len(invalid)} invalid models')


if __name__ == '__main__':
    main()
