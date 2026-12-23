#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20P8 hardware models, native compilation and exact archival deltas."""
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
from devlang import catalog, model, syntax
from devlang.compare import images, u16
from csim_pal20p8 import NAMES, OUTPUTS, COLUMNS, physical, row
from defects import fuses


def audit(new, old, name):
    a = catalog.records(catalog.preserve_compatibility(new, old, name))
    b = catalog.records(old)
    assert u16(a[3][0], 0) == u16(b[3][0], 0) == 1
    assert u16(b[3][0], 37) == 70 and u16(a[3][0], 37) == 64
    struct.pack_into('<H', b[3][0], 37, 64)
    assert b[3][0][9:11] == bytes((0, 8)) and a[3][0][9:11] == bytes(2)
    b[3][0][10] = 0
    assert sorted(u16(r, 0) for r in b[6]) == list(range(1, len(b[6]) + 1))
    b[6].sort(key=lambda r: u16(r, 2))
    for line, record in enumerate(b[6], 1):
        struct.pack_into('<H', record, 0, line)
    assert b[11] == [bytes(24)] and not a[11]
    b[11] = []
    digest = {'p20p8': '9b6dabbd6a8826d39cc77556387aca9fd64fd077b3f6775093a6599ba7b42e30',
              'p20p8lcc': '87c978e5312e48a81b548eda74e0c889b01942950b96103887f37111d1398862'}
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == digest[name]
    assert a[8]
    a[8] = b[8] = []  # Every generated row, bit and pin label is checked below.
    assert a == b, (name, 'unreviewed PAL20P8 record difference')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    source = (ROOT / 'devices/families/pal20p8.dev').read_text()
    models = {h['mnemonic']: h for h in model.models(syntax.parse(source))}
    data = devcompile.compile_text(source)
    old_data = devcompile.compile_directory(ROOT / 'devices', sorted(NAMES), hardware=False)
    new, old, default = map(images, (data, old_data, library.read_bytes()))
    assert set(new) == set(old) == set(models) == NAMES
    for name, h in models.items():
        assert h['fuses'] == 2568 and h['array'].rows == 64 and h['array'].columns == 40
        assert h['columns'] == {pin: (high, high + 1) for pin, high in COLUMNS.items()}
        assert set(h['fuse_owners']) == set(range(2568))
        assert h['clock'] is None and h['enable'] is None and h['power_up'] == 0
        for mc, cell in enumerate(h['cells']):
            assert cell['pin'] == OUTPUTS[mc] and not cell['registered']
            assert cell['products'].first_row == 8 * mc + 1 and cell['products'].count == 7
            assert cell['polarity'].positions == (2560 + mc,)
            assert cell['polarity'].choices == dict(active_low=0, active_high=1)
        audit(new[name], old[name], name)
        assert default[name] == catalog.preserve_compatibility(new[name], old[name], name)
    invalid = [('fuses = 2568', 'fuses = 2569'), ('rows = 64', 'rows = 63'),
               ('columns = 40', 'columns = 42'), ('ground = 12', 'ground = 11'),
               ('high = 6 low = 7', 'high = 10 low = 11'),
               ('source = pin_level(pin)', 'source = inverted(pin_level(pin))'),
               ('active_low = 0 active_high = 1', 'active_low = 1 active_high = 0'),
               ('polarity_fuse = 2560', 'polarity_fuse = 2561'),
               ('unconnected = [1, 8, 15, 22]', 'unconnected = [1, 8, 15, 23]')]
    for before, after in invalid:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted invalid PAL20P8 model', after))
    checks = designs = capacities = 0
    with tempfile.TemporaryDirectory(prefix='devpal20p8-') as temp:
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

        inputs = sorted(set(COLUMNS) - set(OUTPUTS))
        for name in sorted(NAMES):
            work = root / name
            work.mkdir()
            pin = lambda p: physical(name, p)
            run('devlib_read_test', [library, name, work / 'loaded.image'], work)
            assert (work / 'loaded.image').read_bytes() == default[name]
            for source_pin, phase, inverse in itertools.product(inputs, (0, 1), (0, 1)):
                lows = [(mc + phase) % 2 for mc in range(8)]
                body = f'Name test;Device {name};pin {pin(source_pin)}=a;'
                expected = [0] * 2560 + [1 - low for low in lows]
                for mc, output in enumerate(OUTPUTS):
                    body += f'pin {pin(output)}={"!" if lows[mc] else ""}q{mc};'
                    body += f'q{mc}={"!" if inverse else ""}a;'
                    row(expected, 8 * mc)
                    row(expected, 8 * mc + 1, COLUMNS[source_pin] + inverse)
                for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                    target = work / label
                    target.mkdir(exist_ok=True)
                    (target / 'test.pld').write_text(body.replace(';', ';\n'))
                    run('cupl', ['-jafm0', '-u', lib, 'test.pld'], target)
                    bits = fuses(target / 'test.jed')
                    assert bits == expected, (name, source_pin, phase, inverse, label)
                    if label != 'archive':
                        plot = (target / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                        printed = re.findall(r'(?:(Pin|Pol) #(\d+)\s+)?(\d{5})\s+([x-]+)', plot)
                        assert len(printed) == 72
                        for index, (kind, output, address, chars) in enumerate(printed):
                            start, width = (index * 40, 40) if index < 64 else (2560 + index - 64, 1)
                            assert int(address) == start
                            assert chars == ''.join('x-'[v] for v in bits[start:start + width])
                            if index >= 64:
                                assert (kind, output) == ('Pol', str(pin(OUTPUTS[index - 64])))
                            elif index % 8 == 0:
                                assert (kind, output) == ('Pin', str(pin(OUTPUTS[index // 8])))
                            else:
                                assert not kind and not output
                    vectors = [str(a) + 'LH'[a ^ inverse] * 8 for a in (0, 1, 0)]
                    (target / 'test.si').write_text('ORDER:a,' + ','.join(f'q{i}' for i in range(8)) +
                                                  ';\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                    for flags in ('-l', '-fl'):
                        run('csim', [flags, '-u', lib, 'test'], target)
                    designs += 1
            terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}'
                               for bit in range(4)) for value in range(8)]
            body = f'Name test;Device {name};' + ''.join(f'pin {pin(p)}=a{i};' for i, p in enumerate((2, 3, 4, 5)))
            equations = []
            expected = [0] * 2568
            for mc, output in enumerate(OUTPUTS):
                body += f'pin {pin(output)}=!q{mc};'
                equations.append(f'q{mc}=' + '#'.join(terms[:7]) + ';')
                row(expected, 8 * mc)
                for term in range(7):
                    row(expected, 8 * mc + 1 + term, *(COLUMNS[p] + (1 - (term >> bit & 1))
                        for bit, p in enumerate((2, 3, 4, 5))))
            (work / 'test.pld').write_text((body + ''.join(equations)).replace(';', ';\n'))
            for lib in (explicit, archive):
                run('cupl', ['-jm0', '-u', lib, 'test.pld'], work)
                assert fuses(work / 'test.jed') == expected
            equations[0] = equations[0][:-1] + '#' + terms[7] + ';'
            (work / 'test.pld').write_text((body + ''.join(equations)).replace(';', ';\n'))
            assert 'product terms' in run('cupl', ['-jm0', '-u', explicit, 'test.pld'], work, 1).lower()
            capacities += 1
    print(f'PASS: {len(models)} PAL20P8 models, {designs} native maps, {capacities} capacity limits, '
          f'{len(invalid)} invalid models and {checks} checks')


if __name__ == '__main__':
    main()
