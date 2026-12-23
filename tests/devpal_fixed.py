#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit fixed PAL hardware models against records and independent geometry."""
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
from devlang.compare import canonical, u16
from csim_fixed_pal import geometry, DIP24_TO_LCC, DIP24_TO_MLCC
from csim_pal_wide import PARTS as WIDE_PARTS, PACKAGES as WIDE_PACKAGES
from csim_pal24 import geometry as pal24_geometry
from defects import fuses

FIXED_NAMES = {f'p{size}{mode}{suffix}' for size in (16, 20) for mode in ('l8', 'r4', 'r6', 'r8')
         for suffix in (('', 'alcc') if size == 16 else ('', 'lcc', 'mlcc'))} | {'p16h8'}


WIDE_NAMES = {part + suffix for part in WIDE_PARTS for suffix in WIDE_PACKAGES[part]}
PAL24_NAMES = {'p24l10', 'p24r4', 'p24r8', 'p24r10'}
DEDICATED_NAMES = {'p16ld8', 'p16hd8'}
DECODER_NAMES = {'p6l16', 'p8l14', 'p12l10', 'p12l10lcc', 'p12l10mlcc',
                 'p14l8', 'p14l8lcc', 'p14l8mlcc',
                 'p16l6', 'p16l6lcc', 'p16l6mlcc'}
HIGH_NAMES = {"p12h10", "p14h8", "p16h6", "p18h4", "p20h2", "p20h8", "p20h10"}
NAMES = HIGH_NAMES | FIXED_NAMES | WIDE_NAMES | PAL24_NAMES | DEDICATED_NAMES | {'p16n8'}


def hardware_geometry(name):
    if name in HIGH_NAMES:
        name = name.replace("h", "l")
    if name == 'p16n8':
        columns, outputs, clock, enable, pins, registered = geometry(16, 0, '')
        return columns, outputs, clock, enable, pins, registered, [2] * 8, set(range(8))
    if name in DEDICATED_NAMES:
        return ([2, 1, 3, 18, 4, 17, 5, 16, 6, 15, 7, 14, 8, 13, 9, 11],
                list(range(19, 11, -1)), 0, 0, 20, set(), [8] * 8, set())
    if name in PAL24_NAMES:
        registers = int(name[4:]) if name.startswith('p24r') else 0
        columns, outputs, clock, enable, pins, registered = pal24_geometry(registers)
        return columns, outputs, clock, enable, pins, registered, [8] * 10, set(range(10)) - registered
    if name in WIDE_NAMES:
        base = next(part for part in WIDE_PARTS if name.startswith(part))
        suffix = name[len(base):]
        columns, outputs, counts, enabled = WIDE_PARTS[base]
        mapping = {'': tuple(range(25)), 'lcc': DIP24_TO_LCC, 'mlcc': DIP24_TO_MLCC}[suffix]
        return ([mapping[p] for p in columns], [mapping[p] for p in outputs], 0, 0,
                28 if suffix else 24, set(), counts, set(range(len(outputs))) if enabled else set())
    columns, outputs, clock, enable, pins, registered = geometry(*description(name))
    return columns, outputs, clock, enable, pins, registered, [8] * 8, set(range(8)) - registered


def description(name):
    match = re.fullmatch(r'p(16|20)([lhr])(4|6|8)(.*)', name)
    size, mode, count, suffix = match.groups()
    return int(size), int(count) if mode == 'r' else 0, suffix


def audit_fixed(actual, original, name):
    a, _ = canonical(actual, repairs=False, family='pal_fixed')
    b, _ = canonical(original, repairs=False, family='pal_fixed')
    size, registers, suffix = description(name)
    # Revision and initial allocations describe generated compiler tables.
    revisions = {'p16l8': 8, 'p16h8': 8, 'p16r4': 11, 'p16r6': 14, 'p16r8': 10,
                 'p16l8alcc': 1, 'p16r4alcc': 2, 'p16r6alcc': 1, 'p16r8alcc': 1,
                 'p20l8': 8, 'p20r4': 10, 'p20r6': 10, 'p20r8': 9}
    base = name.removesuffix(suffix) if suffix else name
    revision = revisions[name] if name in revisions else revisions[base] + 1
    assert u16(b[3][0], 0) == revision and u16(a[3][0], 0) == 1
    struct.pack_into('<H', b[3][0], 0, 1)
    assert u16(b[3][0], 37) == (120 if suffix == 'alcc' else 70)
    struct.pack_into('<H', b[3][0], 37, 64)
    slots = 17 - registers
    old_slots = {'p16l8alcc': 23, 'p16r4': 14, 'p16r4alcc': 23,
                 'p16r6alcc': 23, 'p16r8': 10}.get(name, slots)
    assert u16(b[3][0], 39) == old_slots and u16(a[3][0], 39) == slots
    struct.pack_into('<H', b[3][0], 39, slots)
    if suffix == 'mlcc':
        assert b[3][0][2] == 14 and a[3][0][2] == 15
        b[3][0][2] = 15
    # Input line IDs follow package order. Product IDs retain row order so
    # catalog compatibility fields still transfer by exact node identity.
    b[6].sort(key=lambda r: u16(r, 2))
    for line, row in enumerate(b[6], 1):
        struct.pack_into('<H', row, 0, line)
    if name == 'p16r4alcc':
        row = next(r for r in b[6] if u16(r, 2) == 10)
        assert row[5] == 11
        row[5] = 7  # Unregistered pad feedback, including when used as input.
    lines = {u16(r, 2): u16(r, 0) for r in b[6]}
    for row in b[10]:
        if row[10]:
            assert row[9] == 1 and u16(row, 5) in (binary.CK, binary.OE_TERM)
            struct.pack_into('<H', row, 0, lines[u16(row, 2)])
    # Plot instruction layout is regenerated. Its complete output is
    # checked against every physical address, label and bit below.
    a[8] = b[8] = []
    assert a == b, (name, 'unreviewed record difference')


def audit_wide(actual, original, name):
    a, _ = canonical(actual, repairs=False, family='pal_fixed')
    b, _ = canonical(original, repairs=False, family='pal_fixed')
    columns, outputs, _, _, _, _, counts, enabled = hardware_geometry(name)
    suffix = 'mlcc' if name.endswith('mlcc') else 'lcc' if name.endswith('lcc') else ''
    assert u16(b[3][0], 0) == (7 if 'l10' not in name else 6) + (suffix == 'mlcc')
    struct.pack_into('<H', b[3][0], 0, 1)
    assert u16(b[3][0], 37) == (70 if enabled else 40)
    struct.pack_into('<H', b[3][0], 37, sum(counts))
    if suffix == 'mlcc':
        assert b[3][0][2] == 14 and a[3][0][2] == 15
        b[3][0][2] = 15
    if name.startswith('p18l4') and suffix:
        assert u16(b[3][0], 41) == 21
        struct.pack_into('<H', b[3][0], 41, 25)
    if name == 'p20l10mlcc':
        ground = [r for r in b[6] if r[5] == binary.GROUND]
        assert len(ground) == 1 and u16(ground[0], 2) == 14
        struct.pack_into('<H', ground[0], 2, 15)
    if name == 'p20l2mlcc':
        changed = [r for r in b[7] if u16(r, 0) == 2]
        assert len(changed) == 2 and all(u16(r, 2) == 21 for r in changed)
        for row in changed:
            struct.pack_into('<H', row, 2, 22)
    b[6].sort(key=lambda r: u16(r, 2))
    for line, row in enumerate(b[6], 1):
        struct.pack_into('<H', row, 0, line)
    a[8] = b[8] = []
    assert a == b, (name, 'unreviewed wide PAL record difference')


def audit_decoder(actual, original, name):
    # Preserve every compatibility byte before comparing raw records.
    # Only the named changes below may differ from the archival image.
    a = catalog.records(catalog.preserve_compatibility(actual, original, name))
    b = catalog.records(original)
    counts = hardware_geometry(name)[6]
    revision = 2 if name in ('p6l16', 'p8l14') else 8 if name.endswith('mlcc') else 7
    assert u16(b[3][0], 0) == revision and u16(a[3][0], 0) == 1
    struct.pack_into('<H', b[3][0], 0, 1)
    assert u16(b[3][0], 37) == 40 and u16(a[3][0], 37) == sum(counts)
    struct.pack_into('<H', b[3][0], 37, sum(counts))
    # PROM data width has no consumer for these combinational PALs.
    prom_width = 16 if name in ('p6l16', 'p8l14') else len(counts)
    assert b[3][0][9:11] == bytes((0, prom_width)) and a[3][0][9:11] == bytes(2)
    b[3][0][10] = 0
    if name == 'p8l14':
        assert u16(b[3][0], 29) == 16 and u16(a[3][0], 29) == 14
        struct.pack_into('<H', b[3][0], 29, 14)
    if name in ('p14l8mlcc', 'p16l6mlcc'):
        assert b[3][0][2] == 14 and a[3][0][2] == 15
        b[3][0][2] = 15
    lines = list(range(1, len(b[6]) + 1))
    if name in ('p14l8lcc', 'p14l8mlcc'):
        # The third unconnected pin repeats line 18. It has no column
        # or connection target, and receives its unique physical-order ID.
        assert catalog.PIN_TYPES[b[6][18][5]] == 'not_connected'
        lines[18] = 18
    assert [u16(r, 0) for r in b[6]] == lines
    b[6].sort(key=lambda r: u16(r, 2))
    for line, row in enumerate(b[6], 1):
        struct.pack_into('<H', row, 0, line)
    if name == 'p12l10lcc':
        changed = [r for r in b[7] if (u16(r, 0), u16(r, 2)) == (9, 16)]
        assert sorted(r[4] for r in changed) == [binary.NONE, binary.ARRAY]
        for row in changed:
            struct.pack_into('<H', row, 2, 18)
    assert b[11] == [bytes(24)] and not a[11]
    b[11] = []  # No external fitter or command exists for these parts.
    # The generated program is validated through every printed row,
    # physical label, address and fuse bit in the native compiler below.
    assert a[8] and b[8]
    a[8] = b[8] = []
    assert a == b, (name, 'unreviewed decoder PAL record difference')


def audit_pal24(actual, original, name):
    a, _ = canonical(actual, repairs=False, family='pal_fixed')
    b, _ = canonical(original, repairs=False, family='pal_fixed')
    assert u16(b[3][0], 0) == (2 if name in ('p24l10', 'p24r10') else 1)
    struct.pack_into('<H', b[3][0], 0, 1)
    assert u16(b[3][0], 37) == 70
    struct.pack_into('<H', b[3][0], 37, 80)
    if name in ('p24l10', 'p24r10'):
        assert b[3][0][2:4] == bytes((7, 21))
        b[3][0][2:4] = bytes((21, 7))
        for kind, old_pin, pin in ((binary.GROUND, 7, 21), (binary.SUPPLY, 21, 7)):
            records = [r for r in b[6] if r[5] == kind]
            assert len(records) == 1 and u16(records[0], 2) == old_pin
            struct.pack_into('<H', records[0], 2, pin)
    if name in ('p24r4', 'p24r8'):
        # The two capacities were interchanged in these interface records.
        slots = 17 if name == 'p24r4' else 13
        assert (u16(b[3][0], 39), u16(b[3][0], 41)) == (29, slots)
        struct.pack_into('<HH', b[3][0], 39, slots, 29)
    b[6].sort(key=lambda r: u16(r, 2))
    for line, row in enumerate(b[6], 1):
        struct.pack_into('<H', row, 0, line)
    lines = {u16(r, 2): u16(r, 0) for r in b[6]}
    for row in b[10]:
        if row[10]:
            assert row[9] == row[11] == 1 and u16(row, 5) in (binary.CK, binary.OE_TERM)
            struct.pack_into('<H', row, 0, lines[u16(row, 2)])
    if name == 'p24r8':
        assert len(b[10]) == 23 and b[10][-1] == bytes(13)
        b[10].pop()  # No endpoints or group are attached to this spare slot.
    a[8] = b[8] = []
    assert a == b, (name, 'unreviewed PAL24 record difference')


def audit_dedicated(actual, original, name):
    a, _ = canonical(actual, repairs=False, family='pal_fixed')
    b, _ = canonical(original, repairs=False, family='pal_fixed')
    assert u16(b[3][0], 0) == 6 and u16(b[3][0], 37) == 70
    struct.pack_into('<H', b[3][0], 0, 1)
    struct.pack_into('<H', b[3][0], 37, 64)
    b[6].sort(key=lambda r: u16(r, 2))
    for line, row in enumerate(b[6], 1):
        struct.pack_into('<H', row, 0, line)
    # Dedicated feedback retains its compiler role; there is no register
    # or output-enable resource. Its complete plots are checked below.
    a[8] = b[8] = []
    assert a == b, (name, 'unreviewed dedicated-output PAL record difference')


def audit_n8(actual, original, name):
    a = catalog.records(catalog.preserve_compatibility(actual, original, name))
    b = catalog.records(original)
    assert u16(b[3][0], 0) == u16(a[3][0], 0) == 1
    assert u16(b[3][0], 37) == 70 and u16(a[3][0], 37) == 16
    struct.pack_into('<H', b[3][0], 37, 16)
    assert b[3][0][9:11] == bytes((0, 8)) and a[3][0][9:11] == bytes(2)
    b[3][0][10] = 0
    assert [u16(r, 0) for r in b[6]] == list(range(1, 19))
    b[6].sort(key=lambda r: u16(r, 2))
    for line, record in enumerate(b[6], 1):
        struct.pack_into('<H', record, 0, line)
    assert b[11] == [bytes(24)] and not a[11]
    b[11] = []
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == \
        'f87dfc4cd1866944b93daaaada02111e3d114505ae8ac6fb00f6fa9a9b65bd37'
    assert a[8]
    a[8] = b[8] = []
    assert a == b, (name, 'unreviewed PAL16N8 record difference')


def audit(actual, original, name):
    if name in HIGH_NAMES:
        name = name.replace("h", "l")
    if name == 'p16n8':
        return audit_n8(actual, original, name)
    if name in DECODER_NAMES:
        return audit_decoder(actual, original, name)
    if name in DEDICATED_NAMES:
        return audit_dedicated(actual, original, name)
    if name in PAL24_NAMES:
        return audit_pal24(actual, original, name)
    return audit_wide(actual, original, name) if name in WIDE_NAMES else audit_fixed(actual, original, name)


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    source = (ROOT / 'devices/families/pal_fixed.dev').read_text()
    models = {h['mnemonic']: h for h in model.models(syntax.parse(source))}
    assert set(models) == NAMES
    generated = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(source))}
    old_data = devcompile.compile_directory(ROOT / 'devices', sorted(NAMES), hardware=False)
    old = {e['name']: e['image'] for e in catalog.entries(old_data)}
    installed = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    for before, after in [('fuses = 2048', 'fuses = 2049'), ('columns = 32', 'columns = 34'),
                          ('first_row = 8', 'first_row = 7'), ('edge = rising', 'edge = falling'),
                          ('power_up = unknown', 'power_up = low'),
                          ('source = inverted(state.q)', 'source = state.q'),
                          ('enable = device.global_enable', 'enable = always'),
                          ('ground = [6, 9, 11, 13, 17, 19, 21]', 'ground = [6, 9, 11, 13, 17, 19, 23]')]:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(f'accepted invalid fixed PAL model: {after}')
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='devpal-fixed-') as tmp:
        root = Path(tmp)
        archive = root / 'archive.dl'
        archive.write_bytes(old_data)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr

        for name, h in models.items():
            columns, outputs, clock, enable, pins, registered, counts, enabled = hardware_geometry(name)
            registers = len(registered)
            width, rows = len(columns) * 2, sum(counts)
            starts = [sum(counts[:i]) for i in range(len(counts))]
            assert h['array'].rows == rows and h['array'].columns == width
            assert set(h['fuse_owners']) == set(range(width * rows))
            p = h['package'].number
            assert [p(c['pin']) for c in h['cells']] == outputs
            assert {p(pin): pair for pin, pair in h['columns'].items()} == {
                pin: (2 * i, 2 * i + 1) for i, pin in enumerate(columns)}
            assert {i for i, c in enumerate(h['cells']) if c['registered']} == registered
            for i, c in enumerate(h['cells']):
                assert c['products'].first_row == starts[i] + int(i in enabled)
                assert c['products'].count == counts[i] - int(i in enabled)
                assert c['enable'] is None if i not in enabled else c['enable'].first_row == starts[i]
            audit(generated[name], old[name], name)
            audit(installed[name], old[name], name)
            work = root / name
            work.mkdir()
            loaded = work / 'loaded.image'
            run('devlib_read_test', [library, name, loaded], work)
            assert loaded.read_bytes() == installed[name], name
            active_low = name not in HIGH_NAMES and name not in ('p16h8', 'p16hd8')
            for pair, pin in enumerate(columns):
                if pin in outputs:
                    continue
                for inverse in (0, 1):
                    body = f'Name test;Device {name};pin {pin}=a;'
                    if registers:
                        body += f'pin {clock}=clk;pin {enable}=oe;'
                    for i, output in enumerate(outputs):
                        body += f'pin {output}={"!" if active_low else ""}q{i};'
                        body += f'q{i}{".d" if i in registered else ""}={"!" if inverse else ""}a;'
                    (work / 'test.pld').write_text(body.replace(';', ';\n'))
                    run('cupl', ['-jafm0', 'test.pld'], work)
                    bits = fuses(work / 'test.jed')
                    expected = [0] * (width * rows)
                    for i in range(len(outputs)):
                        row = starts[i]
                        if i in enabled:
                            expected[row * width:(row + 1) * width] = [1] * width
                            row += 1
                        expected[row * width:(row + 1) * width] = [1] * width
                        expected[row * width + 2 * pair + inverse] = 0
                    assert bits == expected, (name, pin, inverse)
                    plot = (work / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                    printed = re.findall(r'(?:(?:Pin #(\d+))\s+)?(\d{5})\s+([x-]+)', plot)
                    assert len(printed) == rows, (name, plot)
                    for row, (label, address, chars) in enumerate(printed):
                        assert int(address) == row * width
                        assert label == (str(outputs[starts.index(row)]) if row in starts else '')
                        assert chars == ''.join('x-'[b] for b in bits[row * width:(row + 1) * width])
                    run('cupl', ['-jam0', '-u', archive, 'test.pld'], work)
                    assert fuses(work / 'test.jed') == bits, name
                    designs += 1
            # Fill every sum at once to exercise the generated workspace
            # capacities. One additional minterm must not spill into OE
            # or the neighboring cell's products.
            inputs = [pin for pin in columns if pin not in outputs][:4]
            terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}'
                                for bit in range(4)) for value in range(9)]
            body = f'Name test;Device {name};' + ''.join(
                f'pin {pin}=a{i};' for i, pin in enumerate(inputs))
            if registers:
                body += f'pin {clock}=clk;pin {enable}=oe;'
            equations = []
            for i, output in enumerate(outputs):
                count = counts[i] - int(i in enabled)
                target = f'q{i}{".d" if i in registered else ""}'
                body += f'pin {output}={"!" if active_low else ""}q{i};'
                equations.append(target + '=' + ' # '.join(terms[:count]) + ';')
            (work / 'test.pld').write_text(body.replace(';', ';\n') + '\n'.join(equations))
            run('cupl', ['-jam0', 'test.pld'], work)
            full = fuses(work / 'test.jed')
            expected = [0] * (width * rows)
            for i in range(len(outputs)):
                start, count = starts[i], counts[i] - int(i in enabled)
                if i in enabled:
                    expected[start * width:(start + 1) * width] = [1] * width
                    start += 1
                for term in range(count):
                    row = start + term
                    expected[row * width:(row + 1) * width] = [1] * width
                    for bit, pin in enumerate(inputs):
                        expected[row * width + 2 * columns.index(pin) + (1 - (term >> bit & 1))] = 0
            assert full == expected, (name, 'full product capacity')
            order = (['clk', 'oe'] if registers else []) + [f'a{i}' for i in range(4)] + [f'q{i}' for i in range(len(outputs))]
            vectors = [('C0' if registers else '') + ''.join(str(value >> bit & 1) for bit in range(4)) +
                       ''.join('LH'[value < counts[i] - int(i in enabled)] for i in range(len(outputs)))
                       for value in range(16)]
            (work / 'test.si').write_text('ORDER:' + ','.join(order) + ';\nVECTORS:\n' + '\n'.join(vectors) + '\n')
            run('csim', ['-l', 'test'], work)
            run('csim', ['-fl', 'test'], work)
            run('cupl', ['-jam0', '-u', archive, 'test.pld'], work)
            assert fuses(work / 'test.jed') == full
            count = counts[0] - int(0 in enabled)
            equations[0] = equations[0][:-1] + ' # ' + terms[count] + ';'
            (work / 'test.pld').write_text(body.replace(';', ';\n') + '\n'.join(equations))
            overflow = run('cupl', ['-jam0', 'test.pld'], work, 1)
            assert 'product terms' in overflow.lower(), overflow
            # Pin 10 is a combinational feedback pad, so it can be input
            # while another cell drives the design. This is a source-level
            # check of the corrected ALCC compiler role, beyond raw JEDEC.
            if name == 'p16r4alcc':
                (work / 'test.pld').write_text('Name test;Device p16r4alcc;pin 10=a;pin 22=!q;q=a;')
                run('cupl', ['-jam0', 'test.pld'], work)
                (work / 'test.si').write_text('ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n')
                run('csim', ['-l', 'test'], work)
                run('csim', ['-fl', 'test'], work)
    print(f'PASS: {len(models)} fixed PAL hardware models, {designs} independent fuse maps, {checks} native checks')


if __name__ == '__main__':
    main()
