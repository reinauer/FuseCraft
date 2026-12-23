#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL1016RD8 hardware, exact archival bytes and independent compiled maps."""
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
from csim_ecl16rd8 import COLUMNS, INPUTS, OUTPUTS, jed, row
from defects import fuses


def audit(new, old):
    a = catalog.records(catalog.preserve_compatibility(new, old, 'p1016rd8'))
    b = catalog.records(old)
    assert u16(b[3][0], 0) == 3 and u16(a[3][0], 0) == 1
    struct.pack_into('<H', b[3][0], 0, 1)
    assert u16(b[3][0], 37) == 70 and u16(a[3][0], 37) == 64
    struct.pack_into('<H', b[3][0], 37, 64)
    assert b[3][0][9:11] == bytes((0, 8)) and a[3][0][9:11] == bytes(2)
    b[3][0][10] = 0
    assert b[11] == [bytes(24)] and not a[11]
    b[11] = []
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == \
        '20b7501cb54ff09b0be0f492dfbdfb8034756cdab0c345e84be0120e71b5ce87'
    assert a[8]
    a[8] = b[8] = []  # Every generated fuse and output label is checked below.
    assert a == b, 'unreviewed PAL1016RD8 record difference'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    source = (ROOT / 'devices/families/pal_ecl_register.dev').read_text()
    h, = (h for h in model.models(syntax.parse(source)) if h['mnemonic'] == 'p1016rd8')
    data = devcompile.compile_text(source)
    old_data = devcompile.compile_directory(ROOT / 'devices', ['p1016rd8'], hardware=False)
    new, old, default = (images(d)['p1016rd8'] for d in (data, old_data, library.read_bytes()))
    assert h['mnemonic'] == 'p1016rd8' and h['package'].pins == 24
    assert (h['array'].rows, h['array'].columns, h['array'].first_fuse) == (64, 32, 0)
    assert h['columns'] == {pin: (column, column + 1) for pin, column in COLUMNS.items()}
    assert h['power'] == dict(negative_supply=12, supply=[6, 19, 24])
    assert h['controls'] == dict(reset=1, disable=13, clocks=[9, 16])
    assert set(h['fuse_owners']) == set(range(2056)) and len(h['cells']) == 8
    for i, cell in enumerate(h['cells']):
        assert cell['products'].first_row == 8 * i and cell['products'].count == 8
        assert cell['pin'] == OUTPUTS[i]
        assert cell['polarity'].positions == (2048 + i,)
        assert cell['polarity'].choices == dict(active_high=0, active_low=1)
        state = cell['register']
        assert state.clock.source == (16 if i % 2 == 0 else 9) and state.clock.edge == 'rising'
        assert state.power_up == 'unknown' and state.kind == syntax.symbol('d')
        assert state.asynchronous_reset == syntax.symbol('pin_level(1)')
        assert state.data.selector == cell['polarity']
        assert state.data.sources == dict(active_high=syntax.symbol('sum'),
                                          active_low=syntax.symbol('inverted(sum)'))
        assert cell['feedback'].source == syntax.symbol('register_state')
        assert (cell['feedback'].high_column, cell['feedback'].low_column) == h['columns'][cell['pin']]
        assert cell['output']['enable'] == syntax.symbol('pin_low(13)')
        assert cell['output']['disabled'] == syntax.symbol('low')
    audit(new, old)
    assert default == catalog.preserve_compatibility(new, old, 'p1016rd8')
    original = catalog.records(old)
    for record in original[7]:
        record[26] = 13 * u16(record, 0) + u16(record, 2) + record[4]
    original[7].reverse()
    attached = catalog.records(catalog.preserve_compatibility(new, binary.image(original), 'p1016rd8'))
    assert all(r[26] == 13 * u16(r, 0) + u16(r, 2) + r[4] for r in attached[7])
    invalid = [('fuses = 2056', 'fuses = 2057'), ('columns = 32', 'columns = 34'),
               ('negative_supply = 12', 'negative_supply = 13'),
               ('rows = 64 columns', 'rows = 63 columns'), ('first_fuse = 0', 'first_fuse = 512'),
               ('first_row = 8', 'first_row = 0'), ('rows(logic, first_row, 8)', 'rows(logic, first_row, 7)'),
               ('pin = 21 first_row', 'pin = 20 first_row'),
               ('active_high = 0 active_low = 1', 'active_high = 1 active_low = 0'),
               ('polarity_fuse = 2049', 'polarity_fuse = 2048'),
               ('data = polarity(sum)', 'data = sum'), ('edge = rising', 'edge = falling'),
               ('clock = 16 feedback', 'clock = 15 feedback'),
               ('asynchronous_reset = pin_level(1)', 'asynchronous_reset = pin_low(1)'),
               ('power_up = unknown', 'power_up = low'), ('disabled = low', 'disabled = high_z'),
               ('feedback { source = register_state', 'feedback { source = pin_level(pin)'),
               ('package = DIP24', 'package = PLCC28')]
    for before, after in invalid:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted invalid PAL1016RD8 model', after))
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='devecl16rd8-') as temp:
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

        def design(body, expected, order, vectors, plot=False):
            nonlocal designs
            for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                work = root / label
                work.mkdir(exist_ok=True)
                (work / 'test.pld').write_text(body.replace(';', ';\n'))
                run('cupl', ['-jafm0', '-u', lib, 'test.pld'], work)
                bits = fuses(work / 'test.jed')
                assert bits == expected, (body, label)
                if plot and label != 'archive':
                    text = (work / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                    printed = re.findall(r'(?:(Pin|Pol) #(\d+)\s+)?(\d{5})\s+([x-]+)', text)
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
                (work / 'test.si').write_text('ORDER:' + order + ';\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                for flags in ('-l', '-fl'):
                    run('csim', [flags, '-u', lib, 'test'], work)
                designs += 1

        run('devlib_read_test', [library, 'p1016rd8', root / 'loaded.image'], root)
        assert (root / 'loaded.image').read_bytes() == default
        base = 'Name test;Device p1016rd8;pin 1=reset;pin 9=lc;pin 16=rc;pin 13=disable;'
        for pin, phase, inverse in itertools.product(INPUTS, (0, 1), (0, 1)):
            body = base + f'pin {pin}=a;'
            expected = [0] * 2056
            lows = []
            for mc, output in enumerate(OUTPUTS):
                low = (mc + phase) % 2
                lows.append(low)
                body += f'pin {output}={"!" if low else ""}q{mc};q{mc}.d={"!" if inverse else ""}a;'
                expected[2048 + mc] = low
                row(expected, 8 * mc, COLUMNS[pin] + inverse)
            reset = ''.join('LH'[low] for low in lows)
            vectors = ['10000' + reset, '0CC00' + 'LH'[inverse] * 8,
                       '00001' + 'LH'[inverse] * 8, '0CC01' + 'LH'[1 ^ inverse] * 8,
                       '00011' + reset, '00001' + 'LH'[1 ^ inverse] * 8, '10000' + reset]
            design(body, expected, 'reset,lc,rc,disable,a,' + ','.join(f'q{i}' for i in range(8)), vectors, True)
        for src, src_low, dest_low, phase in itertools.product(range(8), (0, 1), (0, 1), (0, 1)):
            dest = src ^ 1
            body = (base + f'pin 2=a;pin {OUTPUTS[src]}={"!" if src_low else ""}q;'
                    f'pin {OUTPUTS[dest]}={"!" if dest_low else ""}r;q.d=a;r.d={"!" if phase else ""}q;')
            expected = [0] * 2056
            expected[2048 + src], expected[2048 + dest] = src_low, dest_low
            row(expected, 8 * src, COLUMNS[2])
            row(expected, 8 * dest, COLUMNS[OUTPUTS[src]] + (src_low ^ phase))
            src_clock = '0C' if src % 2 == 0 else 'C0'
            dest_clock = 'C0' if src % 2 == 0 else '0C'
            masked = 'LH'[src_low] + 'LH'[dest_low]
            vectors = ['10000' + masked, '0' + src_clock + '01H' + 'LH'[dest_low],
                       '00011' + masked, '0' + dest_clock + '11' + masked,
                       '00001H' + 'LH'[1 ^ phase], '10000' + masked]
            design(body, expected, 'reset,lc,rc,disable,a,q,r', vectors)
        for alias in ('p1016rm4lcc', 'p1016lm4lcc', 'p1016xx'):
            alias_library = root / (alias + '.dl')
            entry = next(e for e in catalog.entries(data) if e['name'] == 'p1016rd8')
            alias_library.write_bytes(catalog.pack_library([dict(entry, name=alias)]))
            (root / 'test.jed').write_text(jed(expected, alias))
            run('jedcompare', ['--list-state', '-u', alias_library,
                               '-d', alias, 'test.jed'], root)
        # Even a custom library cannot label another package as the known
        # DIP24 map. Use matching QP so only the library-header guard rejects it.
        wrong_package = catalog.records(new)
        wrong_package[3][0][8] = 28
        entry = next(e for e in catalog.entries(data) if e['name'] == 'p1016rd8')
        entry['image'] = binary.image(wrong_package)
        wrong_library = root / 'wrong-package.dl'
        wrong_library.write_bytes(catalog.pack_library([entry]))
        (root / 'test.jed').write_text(jed(expected, pins=28))
        text = run('jedcompare', ['-u', wrong_library, '-d', 'p1016rd8',
                                 'test.jed', 'test.jed'], root, 2)
        assert 'does not match generated ECL model' in text, text
        terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}'
                           for bit in range(4)) for value in range(9)]
        pins = [2, 3, 10, 11]
        body = base + ''.join(f'pin {p}=a{i};' for i, p in enumerate(pins))
        expected = [0] * 2056
        equations = []
        for mc, pin in enumerate(OUTPUTS):
            body += f'pin {pin}=q{mc};'
            equations.append(f'q{mc}.d=' + '#'.join(terms[:8]) + ';')
            for term in range(8):
                row(expected, 8 * mc + term, *(COLUMNS[p] + (1 - (term >> bit & 1))
                                              for bit, p in enumerate(pins)))
        (root / 'test.pld').write_text((body + ''.join(equations)).replace(';', ';\n'))
        for lib in (library, explicit, archive):
            run('cupl', ['-jm0', '-u', lib, 'test.pld'], root)
            assert fuses(root / 'test.jed') == expected
        equations[0] = 'q0.d=' + '#'.join(terms) + ';'
        (root / 'test.pld').write_text((body + ''.join(equations)).replace(';', ';\n'))
        for lib in (library, explicit, archive):
            run('cupl', ['-jm0', '-u', lib, 'test.pld'], root, 1)
    print(f'PASS: {designs} complete ECL16RD8 maps, {checks} native checks, '
          f'one capacity boundary and {len(invalid)} invalid models')


if __name__ == '__main__':
    main()
