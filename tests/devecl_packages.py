#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""ECL storage package models, exact records and independent complete maps."""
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
from csim_ecl_packages import COLUMNS, INPUTS, LCC, NAMES, OUTPUTS, feedback_case, jed, profile, row
from defects import fuses


def audit(new, old, name):
    a = catalog.records(catalog.preserve_compatibility(new, old, name))
    b = catalog.records(old)
    lcc = name.endswith('lcc')
    assert u16(b[3][0], 0) == (1 if lcc else 3)
    assert u16(a[3][0], 0) == 1
    struct.pack_into('<H', b[3][0], 0, 1)
    assert u16(b[3][0], 37) == 70 and u16(a[3][0], 37) == 64
    struct.pack_into('<H', b[3][0], 37, 64)
    assert b[3][0][9:11] == bytes((0, 8)) and a[3][0][9:11] == bytes(2)
    b[3][0][10] = 0
    assert b[3][0][47] == 0 and a[3][0][47] == 1
    b[3][0][47] = 1
    if name == 'plsi1016ld4':
        # This catalog entry already has the corrected storage selectors.
        assert sum(node[5] in (6, 7) and u16(node, 7) == (node[5] == 6) for node in b[7]) == 16
    elif name != 'p1016rd4':
        selected = 0
        for node in b[7]:
            if node[5] in (6, 7):
                assert u16(node, 7) == (node[5] == 7)
                struct.pack_into('<H', node, 7, node[5] == 6)
                selected += 1
        assert selected == 16
    if lcc:
        assert u16(b[6][0], 2) == 2 and b[6][0][5] == 18
        b[6][0][5] = 24
        reset, = [r for r in b[10] if u16(r, 2) == 2]
        assert u16(reset, 5) == 26
        struct.pack_into('<H', reset, 5, 47)
    if name in ('p1016ld4lcc', 'plsi1016ld4'):
        for pin in ((11, 19) if lcc else (9, 16)):
            control, = [r for r in b[6] if u16(r, 2) == pin]
            assert control[5] == 20
            control[5] = 5
            link, = [r for r in b[10] if u16(r, 2) == pin]
            assert u16(link, 5) == 29
            struct.pack_into('<H', link, 5, 15)
    assert b[11] == [bytes(24)] and not a[11]
    b[11] = []
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == (
        '29aa00e8fc41850d47bf0c23d43470dfde09e83fcffe6a547ada6894a1a6289c' if lcc else
        '20b7501cb54ff09b0be0f492dfbdfb8034756cdab0c345e84be0120e71b5ce87')
    assert a[8]
    a[8] = b[8] = []  # Every generated address and physical label is checked below.
    assert a == b, ('unreviewed ECL package record difference', name)


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    source = (ROOT / 'devices/families/pal_ecl_register.dev').read_text()
    models = {h['mnemonic']: h for h in model.models(syntax.parse(source))}
    data = devcompile.compile_text(source)
    old_data = devcompile.compile_directory(ROOT / 'devices', NAMES, hardware=False)
    new, old, default = map(images, (data, old_data, library.read_bytes()))
    for name in NAMES:
        h = models[name]
        mapping, latch, stored = profile(name)
        assert h['package'].pins == (28 if name.endswith('lcc') else 24)
        assert h['package'].physical == tuple(mapping[1:])
        assert h['package'].unconnected == ((1, 8, 15, 22) if name.endswith('lcc') else ())
        assert h['package'].drawing == (4 if name.endswith('lcc') else 0)
        assert (h['array'].rows, h['array'].columns, h['array'].first_fuse) == (64, 32, 0)
        assert h['columns'] == {pin: (col, col + 1) for pin, col in COLUMNS.items()}
        assert h['controls'] == dict(reset=1, disable=13, clocks=[9, 16])
        assert h['power'] == dict(negative_supply=12, supply=[6, 19, 24])
        assert set(h['fuse_owners']) == set(range(2056))
        for i, cell in enumerate(h['cells']):
            assert cell['pin'] == OUTPUTS[i] and cell['products'].first_row == i * 8
            assert cell['products'].count == 8 and cell['polarity'].positions == (2048 + i,)
            assert cell['polarity'].choices == dict(active_high=0, active_low=1)
            assert (cell['feedback'].high_column, cell['feedback'].low_column) == h['columns'][OUTPUTS[i]]
            state = cell['register']
            if i not in stored:
                assert state is None and cell['clock_pin'] is None
                assert cell['feedback'].source == syntax.symbol(f'pin_level({OUTPUTS[i]})')
                assert cell['output']['source'] == syntax.symbol('sum')
                assert cell['output']['enable'] == syntax.symbol('always')
                continue
            clock = 16 if i % 2 == 0 else 9
            assert cell['clock_pin'] == clock and state.power_up == 'unknown'
            assert state.kind == syntax.symbol('latch' if latch else 'd')
            if latch:
                assert state.clock == syntax.symbol(f'pin_low({clock})')
            else:
                assert state.clock.source == clock and state.clock.edge == 'rising'
            assert state.asynchronous_reset == syntax.symbol('pin_level(1)')
            assert state.data.selector == cell['polarity']
            assert state.data.sources == dict(active_high=syntax.symbol('sum'), active_low=syntax.symbol('inverted(sum)'))
            assert cell['feedback'].source == syntax.symbol('register_state')
            assert cell['output']['enable'] == syntax.symbol('pin_low(13)')
            assert cell['output']['disabled'] == syntax.symbol('low')
        audit(new[name], old[name], name)
        assert default[name] == catalog.preserve_compatibility(new[name], old[name], name)
        donors = catalog.records(old[name])
        for r in donors[7]:
            r[26] = 13 * u16(r, 0) + u16(r, 2) + r[4]
        donors[7].reverse()
        attached = catalog.records(catalog.preserve_compatibility(new[name], binary.image(donors), name))
        assert all(r[26] == 13 * u16(r, 0) + u16(r, 2) + r[4] for r in attached[7])
    invalid = [('enable = pin_low(clock)', 'enable = pin_level(clock)'),
               ('type = latch', 'type = t'), ('power_up = unknown', 'power_up = high'),
               ('disabled = low', 'disabled = high_z'), ('edge = rising', 'edge = falling'),
               ('data = polarity(sum)', 'data = sum'), ('first_row = 8', 'first_row = 0'),
               ('polarity_fuse = 2049', 'polarity_fuse = 2048'), ('clock = 16 feedback', 'clock = 15 feedback'),
               ('source = pin_level(pin)', 'source = register_state'),
               ('source = sum polarity = polarity', 'source = register_state polarity = active_high'),
               ('physical = [2, 3, 4', 'physical = [3, 3, 4'),
               ('unconnected = [1, 8, 15, 22]', 'unconnected = [1, 8, 15]'),
               ('package = LCC28', 'package = PLCC28'), ('pins = 28', 'pins = 27'),
               ('fuses = 2056', 'fuses = 2057'), ('rows = 64', 'rows = 63'),
               ('negative_supply = 12', 'negative_supply = 13'),
               ('active_high = 0 active_low = 1', 'active_high = 1 active_low = 0')]
    for before, after in invalid:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted malformed ECL model', after))
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='devecl-packages-') as temp:
        root = Path(temp)
        explicit, archive = root / 'model.dl', root / 'archive.dl'
        explicit.write_bytes(data)
        archive.write_bytes(old_data)

        def run(tool, args, work, expected=0):
            nonlocal checks
            p = subprocess.run([str(bindir / (tool + ('.exe' if os.name == 'nt' else ''))),
                                *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (tool, args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name in NAMES:
            mapping, latch, stored = profile(name)
            for lib, image in ((library, default[name]), (explicit, new[name])):
                run('devlib_read_test', [lib, name, root / 'read.image'], root)
                assert (root / 'read.image').read_bytes() == image
            base = (f'Name test;Device {name};pin {mapping[1]}=reset;pin {mapping[9]}=lc;'
                    f'pin {mapping[16]}=rc;pin {mapping[13]}=disable;')
            for source_pin, pattern, inverse in itertools.product(INPUTS, (0, 1), (0, 1)):
                body = base + f'pin {mapping[source_pin]}=a;'
                expected, lows = [0] * 2056, []
                for mc, pin in enumerate(OUTPUTS):
                    low = (mc + pattern) % 2
                    lows.append(low)
                    extension = ('.l' if latch else '.d') if mc in stored else ''
                    body += f'pin {mapping[pin]}={"!" if low else ""}q{mc};q{mc}{extension}={"!" if inverse else ""}a;'
                    expected[2048 + mc] = low
                    row(expected, 8 * mc, COLUMNS[source_pin] + inverse)
                prefixes = (['11100', '01100', '00000', '01101', '00001', '01110', '01100', '11100']
                            if latch else ['10000', '0CC00', '00001', '0CC01', '00011', '00001', '10000'])
                state, vectors = [0] * 8, []
                for prefix in prefixes:
                    reset, left, right, disable, data_bit = prefix
                    values = []
                    for mc in range(8):
                        value = int(data_bit) ^ inverse ^ lows[mc]
                        if mc in stored:
                            clock = right if mc % 2 == 0 else left
                            if reset == '1':
                                state[mc] = 0
                            elif clock == ('0' if latch else 'C'):
                                state[mc] = value
                            value = 0 if disable == '1' else state[mc]
                        values.append('LH'[value ^ lows[mc]])
                    vectors.append(prefix + ''.join(values))
                for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                    work = root / label
                    work.mkdir(exist_ok=True)
                    (work / 'test.pld').write_text(body.replace(';', ';\n'))
                    run('cupl', ['-jafm0', '-u', lib, 'test.pld'], work)
                    bits = fuses(work / 'test.jed')
                    assert bits == expected, (name, label, source_pin, pattern, inverse)
                    if label != 'archive':
                        text = (work / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                        printed = re.findall(r'(?:(Pin|Pol) #(\d+)\s+)?(\d{5})\s+([x-]+)', text)
                        seen, labels, selectors = set(), [], []
                        for kind, pin, address, chars in printed:
                            first = int(address)
                            assert chars == ''.join('x-'[v] for v in bits[first:first + len(chars)])
                            seen.update(range(first, first + len(chars)))
                            if kind == 'Pin':
                                assert int(pin) == mapping[OUTPUTS[first // 256]]
                                labels.append(int(pin))
                            elif kind == 'Pol':
                                assert int(pin) == mapping[OUTPUTS[first - 2048]]
                                selectors.append(int(pin))
                        assert seen == set(range(2056)) and sum(len(c) for *_, c in printed) == 2056
                        assert labels == selectors == [mapping[p] for p in OUTPUTS]
                    (work / 'test.si').write_text('ORDER:reset,lc,rc,disable,a,' +
                        ','.join(f'q{i}' for i in range(8)) + ';\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                    for flags in ('-l', '-fl'):
                        run('csim', [flags, '-u', lib, 'test'], work)
                    designs += 1
            for src, dest, src_low, dest_low, phase in itertools.product(
                    range(8), range(8), (0, 1), (0, 1), (0, 1)):
                if src % 2 == dest % 2:
                    continue
                source_extension = ('.l' if latch else '.d') if src in stored else ''
                dest_extension = ('.l' if latch else '.d') if dest in stored else ''
                body = (base + f'pin {mapping[2]}=a;'
                        f'pin {mapping[OUTPUTS[src]]}={"!" if src_low else ""}q;'
                        f'pin {mapping[OUTPUTS[dest]]}={"!" if dest_low else ""}r;'
                        f'q{source_extension}=a;r{dest_extension}={"!" if phase else ""}q;')
                expected, physical = feedback_case(name, src, dest, src_low, dest_low, phase ^ src_low)
                vectors = [v[:-2] + 'LH'[(v[-2] == 'H') ^ src_low] +
                           'LH'[(v[-1] == 'H') ^ dest_low] for v in physical]
                for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                    work = root / label
                    (work / 'test.pld').write_text(body.replace(';', ';\n'))
                    run('cupl', ['-jam0', '-u', lib, 'test.pld'], work)
                    assert fuses(work / 'test.jed') == expected, (name, label, src, dest, src_low, dest_low, phase)
                    (work / 'test.si').write_text('ORDER:reset,lc,rc,disable,a,q,r;\nVECTORS:\n' +
                                                 '\n'.join(vectors) + '\n')
                    for flags in ('-l', '-fl'):
                        run('csim', [flags, '-u', lib, 'test'], work)
                    designs += 1
            # Each output has exactly eight physical product rows, regardless
            # of whether it feeds a register, latch or combinational pad.
            inputs = [2, 3, 10, 11]
            terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}'
                               for bit in range(4)) for value in range(9)]
            body = base + ''.join(f'pin {mapping[p]}=a{i};' for i, p in enumerate(inputs))
            expected, equations = [0] * 2056, []
            for mc, pin in enumerate(OUTPUTS):
                extension = ('.l' if latch else '.d') if mc in stored else ''
                body += f'pin {mapping[pin]}=q{mc};'
                equations.append(f'q{mc}{extension}=' + '#'.join(terms[:8]) + ';')
                for term in range(8):
                    row(expected, 8 * mc + term, *(COLUMNS[p] + (1 - (term >> bit & 1))
                                                  for bit, p in enumerate(inputs)))
            (root / 'test.pld').write_text((body + ''.join(equations)).replace(';', ';\n'))
            for lib in (library, explicit, archive):
                run('cupl', ['-jm0', '-u', lib, 'test.pld'], root)
                assert fuses(root / 'test.jed') == expected
                designs += 1
            for mc in range(8):
                extension = ('.l' if latch else '.d') if mc in stored else ''
                too_many = equations.copy()
                too_many[mc] = f'q{mc}{extension}=' + '#'.join(terms) + ';'
                (root / 'test.pld').write_text((body + ''.join(too_many)).replace(';', ';\n'))
                for lib in (library, explicit, archive):
                    run('cupl', ['-jm0', '-u', lib, 'test.pld'], root, 1)
            # Old LD4 LCC uses a distinct gate-pin record kind. Both native
            # encodings must expose the same physical sequential inputs.
            left = [0] * 2056
            right = [0] * 2056
            for mc in range(8):
                row(left, 8 * mc, COLUMNS[2])
                row(right, 8 * mc + 7, COLUMNS[2])
                left[2048 + mc] = right[2048 + mc] = mc % 2
            pins = 28 if name.endswith('lcc') else 24
            (root / 'left.jed').write_text(jed(left, name, pins))
            (root / 'right.jed').write_text(jed(right, name, pins))
            prefix = 'L' if latch else 'R'
            seed = ','.join(f'{prefix}{mapping[OUTPUTS[i]]}=' + (f'init_{i}' if i in (2, 3) else '0')
                            for i in sorted(stored))
            for lib in (library, explicit, archive):
                proof = run('jedcompare', ['-u', lib, '-d', name, '--sequential',
                            '--preload-left', seed, '--preload-right', seed,
                            'left.jed', 'right.jed'], root)
                assert 'Equivalent:' in proof and '4 initial assignments' in proof and '5 used inputs' in proof, proof
            # Matching QP cannot bypass the exact named package admission.
            entry = next(e for e in catalog.entries(data) if e['name'] == name)
            malformed = catalog.records(entry['image'])
            qp = 24 if name.endswith('lcc') else 28
            malformed[3][0][8] = qp
            custom = root / 'wrong.dl'
            custom.write_bytes(catalog.pack_library([dict(entry, image=binary.image(malformed))]))
            (root / 'test.jed').write_text(jed(expected, name, qp))
            text = run('jedcompare', ['-u', custom, '-d', name, 'test.jed', 'test.jed'], root, 2)
            assert 'cannot be simulated from a JEDEC file' in text, text
    print(f'PASS: {designs} complete ECL package maps, {checks} native checks, '
          f'{len(invalid)} malformed models and six exact record audits')


if __name__ == '__main__':
    main()
