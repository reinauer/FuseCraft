#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL16P8/RP models, exact archival deltas and independent native maps."""
import copy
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
from csim_pal16rp import NAMES as REGISTER_COUNTS, OUTPUTS, columns, registered, row
from defects import fuses
NAMES = set(REGISTER_COUNTS)


def guard(array, pin):
    return binary.record(39, binary.NODE_FIELDS, dict(array=array, pin=pin, sharing=2))


def audit(new, old, name):
    a = catalog.records(catalog.preserve_compatibility(new, old, name))
    b = catalog.records(old)
    assert u16(b[3][0], 0) == {'p16p8': 8, 'p16p8h': 7, 'p16rp4': 15, 'p16rp6': 15,
                               'p16rp8': 14}[name]
    assert u16(a[3][0], 0) == 1
    struct.pack_into('<H', b[3][0], 0, 1)
    assert u16(b[3][0], 37) == 70 and u16(a[3][0], 37) == 64
    struct.pack_into('<H', b[3][0], 37, 64)
    assert b[3][0][9:11] == bytes((0, 8)) and a[3][0][9:11] == bytes(2)
    b[3][0][10] = 0
    if name == 'p16p8h':
        # The revision 07 entry reverses every polarity selector: MMI and
        # AMD specify intact (0) as active low, as p16p8 encodes it.
        selectors = [r for r in b[7] if r[5] in (binary.NORMAL_OUTPUT, binary.INVERTED_OUTPUT)]
        assert len(selectors) == 16
        for r in selectors:
            assert u16(r, 7) == (r[5] == binary.INVERTED_OUTPUT)
            r[7] ^= 1
    if name not in ('p16p8', 'p16p8h'):
        expected_extensions = [1] if name == 'p16rp8' else [1, 2]
        assert [r[20] for r in b[4]] == expected_extensions
        if name != 'p16rp8':
            b[4].reverse()
    assert sorted(u16(r, 0) for r in b[6]) == list(range(1, len(b[6]) + 1))
    b[6].sort(key=lambda r: u16(r, 2))
    old_lines, lines = {}, {}
    for line, record in enumerate(b[6], 1):
        pin = u16(record, 2)
        old_lines[pin], lines[pin] = u16(record, 0), line
        struct.pack_into('<H', record, 0, line)
    for record in b[10]:
        if record[10]:
            pin = u16(record, 2)
            assert u16(record, 0) == old_lines[pin]
            struct.pack_into('<H', record, 0, lines[pin])
    if name == 'p16rp4':
        for array, pin in [(10, 13), (12, 12)]:
            extra = guard(array, pin)
            assert b[7].count(extra) == 1
            b[7].remove(extra)
    if name == 'p16rp8':
        source = guard(8, 13)
        assert b[7].count(source) == 1
        b[7][b[7].index(source)] = bytearray(guard(8, 12))
    assert b[11] == [bytes(24)] and not a[11]
    b[11] = []
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == (
        '7e366e66cb1d38f005c581680b2182ff407f286dabf1b5d799a2e818d1731f56')
    assert a[8]
    a[8] = b[8] = []  # Native plot checks cover every label, address and bit.
    assert a == b, (name, 'unreviewed PAL16RP record difference')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    text = (ROOT / 'devices/families/pal16rp.dev').read_text()
    models = {h['mnemonic']: h for h in model.models(syntax.parse(text))}
    data = devcompile.compile_text(text)
    old_data = devcompile.compile_directory(ROOT / 'devices', sorted(NAMES), hardware=False)
    new, old, default = map(images, (data, old_data, library.read_bytes()))
    assert set(new) == set(models) == set(old) == NAMES
    for name, h in models.items():
        count = REGISTER_COUNTS[name]
        regs = registered(count)
        assert h['package'].pins == 20 and h['array'].rows == 64 and h['array'].columns == 32
        assert h['fuses'] == 2056 and set(h['fuse_owners']) == set(range(2056))
        assert h['columns'] == {pin: (high, high + 1) for pin, high in columns(count).items()}
        assert h['pre_register_polarity'] == bool(count) and h['power_up'] == bool(count)
        for mc, cell in enumerate(h['cells']):
            assert cell['pin'] == OUTPUTS[mc] and cell['registered'] == (mc in regs)
            assert cell['products'].first_row == 8 * mc + (mc not in regs)
            assert cell['products'].count == 8 - (mc not in regs)
            assert cell['polarity'].positions == (2048 + mc,)
            assert cell['polarity'].choices == dict(active_low=0, active_high=1)
        audit(new[name], old[name], name)
        assert default[name] == catalog.preserve_compatibility(new[name], old[name], name)
    # Different guard sentinels prove that the last register retains its
    # own metadata despite the duplicate physical pin in the source.
    source = catalog.records(old['p16rp8'])
    for record in source[7]:
        if record[4] == binary.NONE:
            record[26] = 23 * u16(record, 0)
    source[7].reverse()
    attached = catalog.records(catalog.preserve_compatibility(new['p16rp8'], binary.image(source), 'p16rp8'))
    assert all(r[26] == 23 * u16(r, 0) for r in attached[7] if r[4] == binary.NONE)
    rejections = 0
    for offset, value in [(0, 9), (2, 14), (4, 1), (5, 1), (27, 1), (36, 1), (37, 1)]:
        for which in ('source', 'target'):
            before = copy.deepcopy(source)
            target = catalog.records(new['p16rp8'])
            records = before if which == 'source' else target
            record = next(r for r in records[7] if u16(r, 0) == 8 and r[4] == binary.NONE)
            record[offset] = value
            assert not catalog.pal16rp8_guard_identity(before, target)
            try:
                catalog.preserve_compatibility(binary.image(target), binary.image(before), 'p16rp8')
            except syntax.Error:
                rejections += 1
            else:
                # Changing the target identity can name an already valid
                # source row; only assert rejection of an attempted donor.
                assert which == 'target' and offset in (0, 2, 4)
    invalid = [('fuses = 2056', 'fuses = 2057'), ('rows = 64', 'rows = 63'),
               ('columns = 32', 'columns = 34'), ('ground = 10', 'ground = 9'),
               ('data = xor(sum, polarity)', 'data = sum'),
               ('power_up = low', 'power_up = unknown'),
               ('source = inverted(state.q)', 'source = state.q'),
               ('active_low = 0 active_high = 1', 'active_low = 1 active_high = 0'),
               ('high = 4 low = 5', 'high = 0 low = 1'),
               ('polarity_fuse = 2048', 'polarity_fuse = 2049')]
    for before, after in invalid:
        assert before in text
        try:
            devcompile.compile_text(text.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted invalid PAL16RP description', after))
    checks = designs = capacities = 0
    with tempfile.TemporaryDirectory(prefix='devpal16rp-') as temp:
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

        for name, count in REGISTER_COUNTS.items():
            regs, pairs = registered(count), columns(count)
            work = root / name
            work.mkdir()
            run('devlib_read_test', [library, name, work / 'loaded.image'], work)
            assert (work / 'loaded.image').read_bytes() == default[name]
            inputs = [pin for pin in pairs if pin not in OUTPUTS]
            for pin, phase, inverse in itertools.product(inputs, (0, 1), (0, 1)):
                lows = [(mc + phase) % 2 for mc in range(8)]
                body = f'Name test;Device {name};pin {pin}=a;'
                if count:
                    body += 'pin 1=clk;pin 11=disable;'
                for mc, output in enumerate(OUTPUTS):
                    body += f'pin {output}={"!" if lows[mc] else ""}q{mc};'
                    body += f'q{mc}{".d" if mc in regs else ""}={"!" if inverse else ""}a;'
                expected = [0] * 2048 + [1 - low for low in lows]
                for mc in range(8):
                    if mc not in regs:
                        row(expected, 8 * mc)
                    row(expected, 8 * mc + (mc not in regs), pairs[pin] + inverse)
                for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                    target = work / label
                    target.mkdir(exist_ok=True)
                    (target / 'test.pld').write_text(body.replace(';', ';\n'))
                    run('cupl', ['-jafm0', '-u', lib, 'test.pld'], target)
                    bits = fuses(target / 'test.jed')
                    if name == 'p16p8h' and label == 'archive':
                        # The archival revision 07 selectors are reversed.
                        bits[2048:] = [1 - v for v in bits[2048:]]
                    assert bits == expected, (name, pin, phase, inverse, label)
                    if label != 'archive':
                        plot = (target / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                        printed = re.findall(r'(?:(Pin|Pol) #(\d+)\s+)?(\d{5})\s+([x-]+)', plot)
                        assert len(printed) == 72
                        for index, (kind, output, address, chars) in enumerate(printed):
                            start, width = (index * 32, 32) if index < 64 else (2048 + index - 64, 1)
                            assert int(address) == start
                            assert chars == ''.join('x-'[v] for v in bits[start:start + width])
                            label_pin = str(OUTPUTS[index // 8]) if index < 64 and index % 8 == 0 else str(OUTPUTS[index - 64]) if index >= 64 else ''
                            assert output == label_pin and kind == (('Pin' if index < 64 else 'Pol') if output else '')
                    state = [1 - low for low in lows]
                    vectors = []
                    for clock, a, disable in [('0', 0, 0), ('C', 1, 0), ('0', 0, 1), ('C', 0, 1), ('0', 1, 0), ('C', 0, 0)]:
                        if clock == 'C':
                            state = [a ^ inverse] * 8
                        values = ''.join('Z' if disable and mc in regs else 'LH'[state[mc] if mc in regs else a ^ inverse] for mc in range(8))
                        vectors.append((f'{clock}{a}{disable}' if count else str(a)) + values)
                    order = (['clk', 'a', 'disable'] if count else ['a']) + [f'q{i}' for i in range(8)]
                    (target / 'test.si').write_text('ORDER:' + ','.join(order) + ';\nVECTORS:\n' + '\n'.join(vectors) + '\n')
                    for flags in ('-l', '-fl'):
                        run('csim', [flags, '-u', lib, 'test'], target)
                    designs += 1
            terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}' for bit in range(4)) for value in range(9)]
            body = f'Name test;Device {name};' + ''.join(f'pin {pin}=a{i};' for i, pin in enumerate([2, 3, 4, 5]))
            if count:
                body += 'pin 1=clk;pin 11=disable;'
            equations = []
            for mc, output in enumerate(OUTPUTS):
                body += f'pin {output}=!q{mc};'
                equations.append(f'q{mc}{".d" if mc in regs else ""}=' + '#'.join(terms[:8 - (mc not in regs)]) + ';')
            (work / 'test.pld').write_text((body + ''.join(equations)).replace(';', ';\n'))
            maps = []
            for lib in (explicit, archive):
                run('cupl', ['-jm0', '-u', lib, 'test.pld'], work)
                maps.append(fuses(work / 'test.jed'))
            if name == 'p16p8h':
                assert maps[1][2048:] == [1] * 8
                maps[1][2048:] = [0] * 8
            expected = [0] * 2056
            for mc in range(8):
                first = 8 * mc
                if mc not in regs:
                    row(expected, first)
                    first += 1
                for term in range(8 - (mc not in regs)):
                    row(expected, first + term, *(pairs[pin] + (1 - (term >> bit & 1))
                        for bit, pin in enumerate([2, 3, 4, 5])))
            assert maps[0] == maps[1] == expected
            equations[0] = equations[0][:-1] + '#' + terms[8 - (0 not in regs)] + ';'
            (work / 'test.pld').write_text((body + ''.join(equations)).replace(';', ';\n'))
            assert 'product terms' in run('cupl', ['-jm0', '-u', explicit, 'test.pld'], work, 1).lower()
            capacities += 1
    print(f'PASS: {len(models)} PAL16P8/RP models, {designs} native maps, {capacities} capacity limits, '
          f'{len(invalid)} invalid models, {rejections} metadata rejections, {checks} checks')


if __name__ == '__main__':
    main()
