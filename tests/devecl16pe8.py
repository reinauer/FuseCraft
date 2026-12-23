#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL1016PE8 hardware, exact archival deltas and complete emitted maps."""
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
from csim_ecl16pe8 import COLUMNS, OUTPUTS, jed, row
from defects import fuses


def audit(new, old):
    a = catalog.records(catalog.preserve_compatibility(new, old, 'p1016pe8'))
    b = catalog.records(old)
    assert u16(b[3][0], 37) == 40 and u16(a[3][0], 37) == 64
    struct.pack_into('<H', b[3][0], 37, 64)
    assert b[3][0][9:11] == bytes((0, 8)) and a[3][0][9:11] == bytes(2)
    b[3][0][10] = 0
    assert b[11] == [bytes(24)] and not a[11]
    b[11] = []
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == \
        'b2ef783ca647b4058c1d6a25c5caa08f737db0d0b45fe4f3b80db38a86acd3f9'
    assert a[8]
    a[8] = b[8] = []  # Every generated fuse and output label is checked below.
    assert a == b, 'unreviewed PAL1016PE8 record difference'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    source = (ROOT / 'devices/families/pal_ecl_expanded.dev').read_text()
    h, = model.models(syntax.parse(source))
    data = devcompile.compile_text(source)
    old_data = devcompile.compile_directory(ROOT / 'devices', ['p1016pe8'], hardware=False)
    new, old, default = (images(d)['p1016pe8'] for d in (data, old_data, library.read_bytes()))
    assert h['mnemonic'] == 'p1016pe8' and h['package'].pins == 28
    assert (h['array'].rows, h['array'].columns, h['array'].first_fuse) == (64, 32, 0)
    assert h['columns'] == {pin: (column, column + 1) for pin, column in COLUMNS.items()}
    assert h['power'] == dict(negative_supply=14, supply=[7, 23, 28])
    assert not h['unused'] and set(h['fuse_owners']) == set(range(2056))
    assert len(h['cells']) == 8
    for i, cell in enumerate(h['cells']):
        assert cell['products'].first_row == 8 * i and cell['products'].count == 8
        assert cell['pin'] == OUTPUTS[i] and cell['feedback'] is None
        assert cell['polarity'].positions == (2048 + i,)
        assert cell['polarity'].choices == dict(active_high=0, active_low=1)
    audit(new, old)
    assert default == catalog.preserve_compatibility(new, old, 'p1016pe8')
    original = catalog.records(old)
    for record in original[7]:
        record[26] = 13 * u16(record, 0) + u16(record, 2) + record[4]
    original[7].reverse()
    attached = catalog.records(catalog.preserve_compatibility(new, binary.image(original), 'p1016pe8'))
    assert all(r[26] == 13 * u16(r, 0) + u16(r, 2) + r[4] for r in attached[7])
    invalid = [('fuses = 2056', 'fuses = 2057'), ('columns = 32', 'columns = 34'),
               ('negative_supply = 14', 'negative_supply = 13'),
               ('rows = 64 columns', 'rows = 63 columns'), ('first_fuse = 0', 'first_fuse = 512'),
               ('first_row = 8', 'first_row = 0'), ('rows(logic, first_row, 8)', 'rows(logic, first_row, 7)'),
               ('pin = 25 first_row', 'pin = 24 first_row'),
               ('active_high = 0 active_low = 1', 'active_high = 1 active_low = 0'),
               ('polarity_fuse = 2049', 'polarity_fuse = 2048'),
               ('source = sum', 'source = pin_level(1)'),
               ('feedback { source = none }', 'feedback { source = pin_level(pin) high_column = 0 low_column = 1 }'),
               ('pin 27 { high = 2 low = 3 }', 'pin 27 { high = 0 low = 1 }'),
               ('package = PLCC28', 'package = DIP24'), ('pins = 28', 'pins = 24')]
    for before, after in invalid:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted invalid PAL1016PE8 model', after))
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='devecl16pe8-') as temp:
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

        run('devlib_read_test', [library, 'p1016pe8', root / 'loaded.image'], root)
        assert (root / 'loaded.image').read_bytes() == default
        for pin, phase, inverse in itertools.product(COLUMNS, (0, 1), (0, 1)):
            body = f'Name test;Device p1016pe8;pin {pin}=a;'
            expected = [0] * 2056
            for mc, output in enumerate(OUTPUTS):
                low = (mc + phase) % 2
                body += f'pin {output}={"!" if low else ""}q{mc};'
                body += f'q{mc}={"!" if inverse else ""}a;'
                expected[2048 + mc] = low
                row(expected, 8 * mc, COLUMNS[pin] + inverse)
            for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                work = root / label
                work.mkdir(exist_ok=True)
                (work / 'test.pld').write_text(body.replace(';', ';\n'))
                run('cupl', ['-jafm0', '-u', lib, 'test.pld'], work)
                bits = fuses(work / 'test.jed')
                assert bits == expected, (pin, phase, inverse, label)
                if label != 'archive':
                    plot = (work / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                    printed = re.findall(r'(?:(Pin|Pol) #(\d+)\s+)?(\d{5})\s+([x-]+)', plot)
                    seen, pins, selectors = set(), [], []
                    for kind, output, address, chars in printed:
                        start = int(address)
                        assert chars == ''.join('x-'[v] for v in bits[start:start + len(chars)])
                        seen.update(range(start, start + len(chars)))
                        if kind == 'Pin':
                            assert int(output) == OUTPUTS[start // 256]
                            pins.append(int(output))
                        elif kind == 'Pol':
                            assert int(output) == OUTPUTS[start - 2048]
                            selectors.append(int(output))
                    assert seen == set(range(2056)) and sum(len(c) for *_, c in printed) == 2056
                    assert pins == selectors == OUTPUTS
                vectors = [str(a) + 'LH'[a ^ inverse] * 8 for a in (0, 1, 0)]
                (work / 'test.si').write_text('ORDER:a,' + ','.join(f'q{i}' for i in range(8)) +
                                            ';\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                for flags in ('-l', '-fl'):
                    run('csim', [flags, '-u', lib, 'test'], work)
                designs += 1
        # A renamed image retains the same validated hardware semantics.
        for alias in ('p1016pe8lcc', 'p1016pe8x'):
            alias_library = root / (alias + '.dl')
            alias_library.write_bytes(devcompile.compile_text(source.replace('mnemonic = p1016pe8',
                                                                             'mnemonic = ' + alias)))
            (root / 'test.jed').write_text(jed(expected, alias))
            run('jedcompare', ['--list-state', '-u', alias_library,
                               '-d', alias, 'test.jed'], root)
        terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}'
                           for bit in range(4)) for value in range(9)]
        pins = [1, 2, 3, 4]
        body = 'Name test;Device p1016pe8;' + ''.join(f'pin {p}=a{i};' for i, p in enumerate(pins))
        expected = [0] * 2056
        equations = []
        for mc, pin in enumerate(OUTPUTS):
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
    print(f'PASS: {designs} complete ECL16PE8 maps, {checks} native checks, '
          f'one capacity boundary and {len(invalid)} invalid models')


if __name__ == '__main__':
    main()
