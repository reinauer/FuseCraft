#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check shared V8 model generation and structural decoder admission."""
import ast
import copy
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
from devlang import binary, catalog
from devlang.compare import images
from csim_jed import vector_lines
from defects import fuses
from devv8 import NAMES


AUTOMATIC = {
    'g16v8': ('g16v8ms', 'g16v8ma', 'g16v8s'),
    'g16v8a': ('g16v8ms', 'g16v8ma', 'g16v8as'),
    'g16v8c': ('g16v8cms', 'g16v8cma', 'g16v8cas'),
    'g16v8cp': ('g16v8cpms', 'g16v8cpma', 'g16v8cpas'),
}
for suffix in ('', 'lcc'):
    for stem, simple in (('g20v8', 'g20v8s'), ('g20v8a', 'g20v8as'),
                         ('g20v8cp', 'g20v8cps')):
        base = 'g20v8cp' if 'cp' in stem else 'g20v8'
        AUTOMATIC[stem + suffix] = tuple(n + suffix for n in (base + 'ms', base + 'ma', simple))
MODES = ('registered', 'complex', 'simple')



def u16(row, offset):
    return struct.unpack_from('<H', row, offset)[0]


def u32(row, offset):
    return struct.unpack_from('<I', row, offset)[0]


def physical(name, pin):
    if not name.endswith('lcc'):
        return pin
    return (2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14,
            16, 17, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28)[pin - 1]


def fixed_mode(name):
    stem = name.removesuffix('lcc')
    return 'registered' if stem.endswith('ms') else 'complex' if stem.endswith('ma') else 'simple'


def swap_inputs(text):
    def swap(match):
        values = [int(n.strip()) for n in match[2].split(',')]
        return match[1] + ', '.join(str(3 if n == 2 else 2 if n == 3 else n) for n in values) + ']'
    changed, count = re.subn(r'(^        (?:registered|complex|simple) = \[)([0-9, ]+)\]',
                             swap, text, flags=re.M)
    assert count == 3, count
    return changed


def jed(bits, pins):
    return f'\x02*QF{len(bits)}*QP{pins}*F0*L0 ' + ''.join(map(str, bits)) + '*\x030000\n'


def tables(text):
    """Read emitted C data without calling either lowering's model helpers."""
    def literal(value):
        value = re.sub(r'UINT64_C\((\d+)\)', r'\1', value)
        value = re.sub(r'(\d+)u\b', r'\1', value)
        return ast.literal_eval(value.replace('{', '[').replace('}', ']'))
    arrays = {}
    for name, body in re.findall(
            r'static const devdecode_v8_(?:cell|route)_t (v8_(?:cells|routes)_\d+)\[\] = \{\n(.*?)\n\};',
            text, re.S):
        arrays[name] = literal('{' + body + '}')
    declarations = re.findall(
        r'^const devdecode_v8_t fusecraft_v8_decoders\[\] = \{\n(.*?)^\};$',
        text, re.M | re.S)
    assert len(declarations) == 1, 'Expected exactly one V8 decoder table'
    result = {}
    for row in re.findall(r'^    (\{"g(?:16|20)(?:v(?:p)?8|z8)[^\n]+),$',
                          declarations[0], re.M):
        row = re.sub(r'\b(v8_(?:cells|routes)_\d+)\b', r'"\1"', row)
        values = literal(row)
        keys = ('name', 'fuses', 'binding', 'pins', 'mode', 'complex_always', 'mode_select',
                'product_enable', 'clock', 'enable', 'enable_active', 'power',
                'cell_count', 'route_count', 'cells', 'routes')
        assert len(values) == len(keys), values
        device = dict(zip(keys, values))
        for key in ('cells', 'routes'):
            device[key] = arrays[device[key]]
        assert len(device['cells']) == device.pop('cell_count') == 8
        assert len(device['routes']) == device.pop('route_count')
        name = device.pop('name')
        assert name not in result
        result[name] = device
    return result


def check_table(name, description, image):
    wide = name.startswith('g20')
    width, base, last, enable = (40, 2560, 22, 13) if wide else (32, 2048, 19, 11)
    mode = fixed_mode(name)
    p = lambda pin: physical(name, pin)
    assert description['pins'] == (28 if name.endswith('lcc') else 24 if wide else 20)
    assert description['mode'] == MODES.index(mode)
    assert description['complex_always'] == 0
    assert description['fuses'] == base + 146 + ('cp' in name)
    assert description['mode_select'] == [base + 144, 2, dict(registered=2, complex=3, simple=1)[mode]]
    assert description['product_enable'] == [base + 80, 1, 1]
    assert (description['clock'], description['enable'], description['enable_active']) == (p(1), p(enable), 0)
    assert description['power'] == ([[base + 146, 1, 1], p(4), 8, 9] if 'cp' in name else
                                     [[4294967295, 0, 0], 0, 0, 0])
    columns = ({
        'registered': [2, 23, 3, 22, 4, 21, 5, 20, 6, 19, 7, 18, 8, 17, 9, 16, 10, 15, 11, 14],
        'complex': [2, 1, 3, 23, 4, 21, 5, 20, 6, 19, 7, 18, 8, 17, 9, 16, 10, 14, 11, 13],
        'simple': [2, 1, 3, 23, 4, 22, 5, 21, 6, 20, 7, 17, 8, 16, 9, 15, 10, 14, 11, 13],
    } if wide else {
        'registered': [2, 19, 3, 18, 4, 17, 5, 16, 6, 15, 7, 14, 8, 13, 9, 12],
        'complex': [2, 1, 3, 18, 4, 17, 5, 16, 6, 15, 7, 14, 8, 13, 9, 11],
        'simple': [2, 1, 3, 19, 4, 18, 5, 17, 6, 14, 7, 13, 8, 12, 9, 11],
    })[mode]
    assert description['routes'] == [[p(pin), 2 * i, 2 * i + 1, [4294967295, 0, 0], 0, 0] for i, pin in enumerate(columns)]
    parts = catalog.records(image)
    arrays = {(u32(n, 10), u16(n, 31), n[27]) for n in parts[7] if n[4] == 14}
    for i, cell in enumerate(description['cells']):
        first = 8 * i * width
        assert cell == [p(last - i), [base + i, 1, 1], [base + 72 + i, 1, 0],
                        [base + 72 + i, 1, 0], [first, 8, width], [first + width, 7, width],
                        [first, 1, width], 1, 1, [4294967295, 0, 1], [4294967295, 0, 0], 0]
        for product in ([cell[4]] if mode == 'simple' else cell[5:7] if mode == 'complex' else cell[4:7]):
            assert tuple(product) in arrays, (name, cell[0], product)
    for pin, high, low, *_ in description['routes']:
        if 'cp' in name and pin == p(4):
            continue  # The selected option reserves this pair for power-down.
        assert any(u16(r, 2) == pin and r[7:9] == bytes([high, low]) for r in parts[6]), (name, pin)


def main():
    bindir = Path(sys.argv[1]).resolve()
    default = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(default.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devdecode-v8-') as temp:
        root = Path(temp)

        def run(command, directory=root, code=0):
            nonlocal checks
            result = subprocess.run(list(map(str, command)), cwd=directory, env=env,
                                    capture_output=True, text=True, timeout=60)
            checks += 1
            assert result.returncode == code, (command, result.returncode, result.stdout, result.stderr)
            return result.stdout + result.stderr

        def native(tool, args, directory=root, code=0):
            return run([bindir / (tool + ('.exe' if os.name == 'nt' else '')), *args], directory, code)

        def generate(source, target, names=(), code=0):
            target.mkdir()
            dl, table = target / 'devices.dl', target / 'decoders.c'
            run([sys.executable, ROOT / 'tools/devcompile.py', source, '-o', dl,
                 '--decoder-output', table,
                 *[arg for name in names for arg in ('--device', name)]], code=code)
            return dl, table

        def check_trace(target, rows):
            actual = [line[6:].replace(' ', '') for line in
                      vector_lines((target / 'test.so').read_text())]
            assert actual == rows, (target, actual, rows)

        for family in ('gal16v8', 'gal20v8'):
            wide = family == 'gal20v8'
            width, base = (40, 2560) if wide else (32, 2048)
            source = ROOT / 'devices/families' / (family + '.dev')
            text = source.read_text()
            work = root / family
            work.mkdir()
            library, table = generate(source, work / 'canonical')
            entries = {entry['name']: entry for entry in catalog.entries(library.read_bytes())}
            assert entries.keys() == NAMES[family]
            descriptions = tables(table.read_text())
            assert descriptions.keys() == entries.keys() - AUTOMATIC.keys()
            assert len(descriptions) == (14 if wide else 10)
            for name, description in descriptions.items():
                check_table(name, description, entries[name]['image'])
            # A standalone automatic view requires its three named targets.
            # Explicit selection must emit exactly this complete subset.
            automatic = 'g20v8cplcc' if wide else 'g16v8cp'
            selected = [automatic, *AUTOMATIC[automatic]]
            selected_dl, selected_c = generate(ROOT / 'devices', work / 'selected', selected)
            assert images(selected_dl.read_bytes()).keys() == set(selected)
            assert tables(selected_c.read_text()) == {n: descriptions[n] for n in selected[1:]}

            # A legal source-column permutation changes the actual generated
            # routing table, the DL pin coordinates and compiled fuse maps.
            changed_source = work / 'changed.dev'
            changed_source.write_text(swap_inputs(text))
            changed_dl, changed_c = generate(changed_source, work / 'changed')
            changed_tables, changed_images = tables(changed_c.read_text()), images(changed_dl.read_bytes())
            assert changed_tables.keys() == descriptions.keys()
            for name, description in descriptions.items():
                changed = copy.deepcopy(description)
                for route in changed['routes']:
                    if route[0] == physical(name, 2):
                        route[0] = physical(name, 3)
                    elif route[0] == physical(name, 3):
                        route[0] = physical(name, 2)
                changed['binding'] = changed_tables[name]['binding']
                assert changed['binding'] != description['binding']
                assert changed_tables[name] == changed, name
                rows = catalog.records(changed_images[name])[6]
                assert any(u16(r, 2) == physical(name, 2) and r[7:9] == bytes([4, 5]) for r in rows)
                assert any(u16(r, 2) == physical(name, 3) and r[7:9] == bytes([0, 1]) for r in rows)
            for invert in (False, True):
                fusemaps = []
                for label, lib in (('original', library), ('swapped', changed_dl)):
                    target = work / f'{label}-{invert}'
                    target.mkdir()
                    name, output = ('g20v8s', 22) if wide else ('g16v8s', 19)
                    (target / 'test.pld').write_text(
                        f'Name test;Device {name};Pin 2=a;Pin {output}=q;q={"!" if invert else ""}a;')
                    native('cupl', ['-jm0', '-u', lib, 'test.pld'], target)
                    fusemaps.append(fuses(target / 'test.jed'))
                delta = [i for i, pair in enumerate(zip(*fusemaps)) if pair[0] != pair[1]]
                assert len(delta) == 2 and {i % width for i in delta} == ({1, 5} if invert else {0, 4}), delta
            if wide:
                old = 'physical = [2..7, 9..14, 16..21, 23..28]'
                new = 'physical = [2..7, 9..14, 16..21, 23, 24, 26, 25, 27, 28]'
                assert text.count(old) == 2
                package_source = work / 'package.dev'
                package_source.write_text(text.replace(old, new))
                package_dl, package_c = generate(package_source, work / 'package')
                package_tables, package_images = tables(package_c.read_text()), images(package_dl.read_bytes())
                for name, description in descriptions.items():
                    changed = copy.deepcopy(description)
                    if name.endswith('lcc'):
                        for cell in changed['cells']:
                            cell[0] = 25 if cell[0] == 26 else 26 if cell[0] == 25 else cell[0]
                        for route in changed['routes']:
                            route[0] = 25 if route[0] == 26 else 26 if route[0] == 25 else route[0]
                        changed['binding'] = package_tables[name]['binding']
                        assert changed['binding'] != description['binding']
                        nodes = catalog.records(package_images[name])[7]
                        assert any(u16(n, 2) == 25 and n[4] == 14 and u32(n, 10) in (0, width)
                                   for n in nodes)
                    assert package_tables[name] == changed, name
            # Both outputs are validated before any destination is opened.
            invalid = work / 'invalid.dev'
            invalid.write_text(text.replace(f'columns = {width}', f'columns = {width - 1}', 1))
            before = library.read_bytes(), table.read_bytes()
            result = run([sys.executable, ROOT / 'tools/devcompile.py', invalid,
                          '-o', library, '--decoder-output', table], code=1)
            assert 'exist' not in result.lower()
            assert (library.read_bytes(), table.read_bytes()) == before
            failed_dl, failed_c = generate(invalid, work / 'invalid-output', code=1)
            assert not failed_dl.exists() and not failed_c.exists()

            archive = work / 'archive.dl'
            archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', sorted(entries), hardware=False))

            # The full raw-map and equation matrices live in devv8 and
            # csim_v8_power. Here each selected mode crosses the generated
            # model boundary using only its JEDEC map and physical pins.
            for name in sorted(entries):
                modes = MODES if name in AUTOMATIC else (fixed_mode(name),)
                for mode in modes:
                    target = work / (name + '-' + mode)
                    target.mkdir()
                    p = lambda pin: physical(name, pin)
                    last, enable = (22, 13) if wide else (19, 11)
                    body = f'Name test; Device {name}; Pin {p(2)}=a; Pin {p(last)}=q; '
                    if mode == 'registered':
                        body += f'Pin {p(1)}=clk; Pin {p(enable)}=disable; q.d=a;'
                        order = f'P{p(1)},P{p(2)},P{p(enable)},P{p(last)}'
                        rows = ['C00L', 'C10H', '010H', 'C11Z', '000H', 'C00L']
                    elif mode == 'complex':
                        body += f'Pin {p(6)}=enable; q=a; q.oe=enable;'
                        order = f'P{p(2)},P{p(6)},P{p(last)}'
                        rows = ['01L', '11H', '10Z', '00Z', '11H']
                    else:
                        body += 'q=a;'
                        order = f'P{p(2)},P{p(last)}'
                        rows = ['0L', '1H', '0L']
                    (target / 'test.pld').write_text(body)
                    native('cupl', ['-jam0', '-u', library, 'test.pld'], target)
                    bits = fuses(target / 'test.jed')
                    assert bits[base + 144:base + 146] == {
                        'registered': [0, 1], 'complex': [1, 1], 'simple': [1, 0]}[mode]
                    (target / 'test.si').write_text(f'ORDER:{order};\nVECTORS:\n' + '\n'.join(rows) + '\n')
                    (target / 'test.pld').unlink()
                    (target / 'test.abs').unlink()
                    fixed = AUTOMATIC[name][MODES.index(mode)] if name in AUTOMATIC else name
                    for lib in (library, default, archive):
                        native('csim', ['-fl', '-u', lib, name, 'test'], target)
                        check_trace(target, rows)
                        code = 2 if 'cp' in name else 0
                        result = native('jedcompare', ['--sequential', '-u', lib, '-d', name,
                                                       'test.jed', 'test.jed'], target, code)
                        assert ('indeterminate' if code else 'Equivalent:') in result, result
                    if name in AUTOMATIC:
                        continue
                    # Archive compatibility recognizes only the reviewed
                    # compiler write or exact misplaced control reservation.
                    # Nearby malformed records must retain their identity.
                    if name in ('g16v8s', 'g20v8s', 'g20v8slcc'):
                        archived = catalog.records(images(archive.read_bytes())[name])
                        source_index = next(i for i, r in enumerate(archived[6])
                                            if r[4] == 0 and r[5] == 0 and r[11] == 1)
                        bad_rows = []
                        for offset, value in ((10, 0), (11, 2), (4, 37), (7, 1)):
                            changed = copy.deepcopy(archived)
                            changed[6][source_index][offset] = value
                            bad_rows.append(changed)
                        changed = copy.deepcopy(archived)
                        record = changed[6][source_index]
                        struct.pack_into('<I', record, 12, u32(record, 12) + 1)
                        bad_rows.append(changed)
                    elif name == 'g20v8cpms':
                        archived = catalog.records(images(archive.read_bytes())[name])
                        changed = copy.deepcopy(archived)
                        record = next(r for r in changed[6] if u16(r, 2) == 4)
                        record[7] ^= 1
                        bad_rows = [changed]
                    else:
                        bad_rows = []
                    for changed in bad_rows:
                        custom = target / 'malformed-archive.dl'
                        custom.write_bytes(catalog.pack_library([
                            dict(entries[name], image=binary.image(changed))]))
                        error = 'device library does not match generated V8 model'
                        assert error in native('csim', ['-fl', '-u', custom, name, 'test'], target, 1)
                        assert error in native('jedcompare', ['--sequential', '-u', custom, '-d', name,
                                                             'test.jed', 'test.jed'], target, 2)
                    parts = catalog.records(entries[name]['image'])
                    metadata = copy.deepcopy(parts)
                    metadata[3][0][0] ^= 1
                    for pin in metadata[6]:
                        pin[9] ^= 0x5a
                    for node in metadata[7]:
                        node[26] ^= 0x5a
                    metadata_lib = target / 'metadata.dl'
                    metadata_lib.write_bytes(catalog.pack_library([
                        dict(entries[name], image=binary.image(metadata))]))
                    native('csim', ['-fl', '-u', metadata_lib, name, 'test'], target)
                    check_trace(target, rows)
                    code = 2 if 'cp' in name else 0
                    result = native('jedcompare', ['--sequential', '-u', metadata_lib, '-d', name,
                                                   'test.jed', 'test.jed'], target, code)
                    assert ('indeterminate' if code else 'Equivalent:') in result
                    # Mutating an active literal, product address or output
                    # selector cannot silently borrow the built-in decoder.
                    mutations = []
                    pins = copy.deepcopy(parts)
                    pin = next(r for r in pins[6] if u16(r, 2) == p(2))
                    pin[7], pin[8] = pin[8], pin[7]
                    mutations.append(pins)
                    products = copy.deepcopy(parts)
                    node = next(r for r in products[7] if r[4] == 14 and r[27] == width)
                    struct.pack_into('<I', node, 10, u32(node, 10) + width)
                    mutations.append(products)
                    selection = copy.deepcopy(parts)
                    node = next(r for r in selection[7] if r[4] != 14 and
                                u16(r, 2) == p(last) and r[27])
                    node[7] ^= 1
                    mutations.append(selection)
                    for parts in mutations:
                        custom = target / 'custom.dl'
                        custom.write_bytes(catalog.pack_library([
                            dict(entries[name], image=binary.image(parts))]))
                        error = 'device library does not match generated V8 model'
                        assert error in native('csim', ['-fl', '-u', custom, name, 'test'], target, 1)
                        assert error in native('jedcompare', ['--sequential', '-u', custom, '-d', name,
                                                             'test.jed', 'test.jed'], target, 2)

        # Registered feedback is the internal Q-bar path, even while the
        # physical output is disabled. Exercise both decoders' saved models
        # without an ABS file supplying register metadata.
        for name, q, y, clock, enable in (
                ('g16v8ms', 19, 18, 1, 11), ('g20v8ms', 22, 21, 1, 13),
                ('g20v8mslcc', 26, 25, 2, 16)):
            target = root / (name + '-feedback')
            target.mkdir()
            lib = root / ('gal16v8' if name.startswith('g16') else 'gal20v8') / 'canonical/devices.dl'
            (target / 'test.pld').write_text(
                f'Name test;Device {name};Pin {clock}=clk;Pin {enable}=disable;'
                f'Pin {q}=q;Pin {y}=y;q.d=!q;y=q;')
            native('cupl', ['-jam0', '-u', lib, 'test.pld'], target)
            rows = ['C0LL', 'C1ZH', 'C1ZL', 'C0HH']
            (target / 'test.si').write_text(
                f'ORDER:P{clock},P{enable},P{q},P{y};\nVECTORS:\n' + '\n'.join(rows) + '\n')
            (target / 'test.pld').unlink()
            (target / 'test.abs').unlink()
            native('csim', ['-fl', '-u', lib, name, 'test'], target)
            check_trace(target, rows)
            assert 'Equivalent:' in native('jedcompare', ['--sequential', '-u', lib,
                                                          '-d', name, 'test.jed', 'test.jed'], target)
            # A one-fuse polarity change is observable in independently
            # loaded contexts; comparing a model with itself is insufficient.
            changed = fuses(target / 'test.jed')
            polarity = 2048 if name.startswith('g16') else 2560
            changed[polarity] ^= 1
            (target / 'changed.jed').write_text(jed(changed, 28 if name.endswith('lcc') else
                                                   20 if name.startswith('g16') else 24))
            result = native('jedcompare', ['--sequential', '-u', lib, '-d', name,
                                           'test.jed', 'changed.jed'], target, 1)
            assert 'Not equivalent:' in result

        # The CP fuse controls storage of the physical output. Interleave
        # two load-only models and restore earlier snapshots with the
        # existing independent C harness, using all three package maps.
        for plain, cp, pins, data, power, output in (
                ('g16v8s', 'g16v8cpas', 20, 2, 4, 19),
                ('g20v8s', 'g20v8cps', 24, 2, 4, 22),
                ('g20v8slcc', 'g20v8cpslcc', 28, 3, 5, 26)):
            target = root / (cp + '-power')
            target.mkdir()
            lib = root / ('gal16v8' if plain.startswith('g16') else 'gal20v8') / 'canonical/devices.dl'
            (target / 'test.pld').write_text(
                f'Name test;Device {cp};Pin {data}=a;Pin {output}=q;q=a;')
            native('cupl', ['-jam0', '-u', lib, 'test.pld'], target)
            bits = fuses(target / 'test.jed')
            assert bits[-1] == 1
            (target / 'test.jed').write_text(jed(bits, pins))
            (target / 'test.pld').unlink()
            (target / 'test.abs').unlink()
            rows = ['00L', '10H', '01H', '00L', '1XX', '10H']
            (target / 'test.si').write_text(
                f'ORDER:P{data},P{power},P{output};\nVECTORS:\n' + '\n'.join(rows) + '\n')
            native('csim', ['-fl', '-u', lib, 'test'], target)
            check_trace(target, rows)
            native('v8_power_seq_test', ['test.jed', lib, data, power, 0, 0, output, 0, 0], target)
            # Clearing the option restores the pad as an ordinary input.
            (target / 'test.pld').write_text(
                f'Name test;Device {plain};Pin {power}=a;Pin {output}=q;q=a;')
            native('cupl', ['-jam0', '-u', lib, 'test.pld'], target)
            bits = fuses(target / 'test.jed') + [0]
            (target / 'test.jed').write_text(jed(bits, pins))
            (target / 'test.pld').unlink()
            (target / 'test.abs').unlink()
            rows = ['0L', '1H', '0L']
            (target / 'test.si').write_text(
                f'ORDER:P{power},P{output};\nVECTORS:\n' + '\n'.join(rows) + '\n')
            native('csim', ['-fl', '-u', lib, 'test'], target)
            check_trace(target, rows)
            assert 'Equivalent:' in native('jedcompare', ['-u', lib, 'test.jed', 'test.jed'], target)

    print(f'PASS: {checks} shared V8 generation and decoder checks')


if __name__ == '__main__':
    main()
