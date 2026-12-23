#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check paired device outputs and structural decoder admission."""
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


NAMES = {
    750: {'v750', 'v750b', 'v750c', 'v750cext', 'v750cppk', 'v750cextppk',
          'v750lcc', 'v750blcc', 'v750clcc', 'v750cextlcc', 'v750cppklcc',
          'v750cextppklcc'},
    2500: {'v2500', 'v2500b', 'v2500c', 'v2500cppk', 'v2500lcc',
           'v2500blcc', 'v2500clcc', 'v2500cppklcc'},
}


def u16(data, offset):
    return struct.unpack_from('<H', data, offset)[0]


def u32(data, offset):
    return struct.unpack_from('<I', data, offset)[0]


def unique_presets(parts):
    # Preset ordering is immaterial only while each lookup key is unique.
    keys = [(u16(n, 0), u16(n, 2), n[4]) for n in parts[7] if n[4] == 3]
    assert len(keys) == len(set(keys)), 'ambiguous preset records'


def generated_tables(text):
    """Read numeric C initializers, independently of generator helpers."""
    cells = {}
    for index, body in re.findall(r'static const devdecode_cell_t cells_(\d+)\[\] = \{\n(.*?)\n\};',
                                  text, re.S):
        literal = re.sub(r'(\d+)u\b', r'\1', body).replace('{', '[').replace('}', ']')
        cells[int(index)] = ast.literal_eval('[' + literal + ']')
    devices = {}
    for name, count, binding, family, pins, size, index in re.findall(
            r'\{"([a-z0-9_]+)", (\d+), UINT64_C\((\d+)\), (\d+), '
            r'(\d+), (\d+), cells_(\d+),', text):
        assert name not in devices, name
        devices[name] = dict(fuses=int(count), binding=int(binding), family=int(family),
                             pins=int(pins), cells=cells[int(index)])
        assert len(devices[name]['cells']) == int(size), name
    assert devices, 'generated decoder table is empty'
    return devices


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devdecoders-') as temp:
        root = Path(temp)

        def run(command, directory=root, code=0):
            nonlocal checks
            p = subprocess.run(list(map(str, command)), cwd=directory, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == code, (command, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def native(tool, args, directory=root, code=0):
            return run([bindir / (tool + ('.exe' if os.name == 'nt' else '')),
                        *args], directory, code)

        def generate(source, directory, *, code=0):
            directory.mkdir(exist_ok=True)
            dl, table = directory / 'devices.dl', directory / 'decoders.c'
            output = run([sys.executable, ROOT / 'tools/devcompile.py', source,
                          '-o', dl, '--decoder-output', table], code=code)
            return dl, table, output

        for family, filename, width, high, other in (
                (750, 'atf750c.dev', 84, 75, 67),
                (2500, 'atf2500.dev', 172, 46, 48)):
            source = ROOT / 'devices/families' / filename
            text = source.read_text()
            work = root / str(family)
            work.mkdir()
            dl, table, _ = generate(source, work / 'canonical')
            descriptions = generated_tables(table.read_text())
            entries = {e['name']: e for e in catalog.entries(dl.read_bytes())}
            assert descriptions.keys() == entries.keys() == NAMES[family]
            # Standalone paired compilation and selected directory assembly
            # must expose exactly the same device set and decoder data.
            selected = root / f'{family}-selected'
            selected.mkdir()
            selected_dl, selected_c = selected / 'devices.dl', selected / 'decoders.c'
            run([sys.executable, ROOT / 'tools/devcompile.py', ROOT / 'devices',
                 '-o', selected_dl, '--decoder-output', selected_c,
                 *[item for name in sorted(entries) for item in ('--device', name)]])
            assert generated_tables(selected_c.read_text()) == descriptions
            assert images(selected_dl.read_bytes()).keys() == entries.keys()
            for name, device in descriptions.items():
                parts = catalog.records(entries[name]['image'])
                unique_presets(parts)
                assert device['family'] == family and device['pins'] == parts[3][0][8]
                assert device['fuses'] == u32(parts[3][0], 21)
                assert len(device['cells']) == (10 if family == 750 else 24)
                # Every generated cell/control block has the same physical
                # product coordinates as an emitted DL array record.
                arrays = {(u32(n, 10), u16(n, 31), n[27]) for n in parts[7] if n[4] == 14}
                for cell in device['cells']:
                    assert tuple(cell[4]) in arrays, (name, cell[0], cell[4])
                    assert tuple(cell[5]) in arrays, (name, cell[0], cell[5])
                    for reg in cell[6]:
                        for terms in reg[6:9]:
                            assert tuple(terms) in arrays, (name, reg[0], terms)
            # Fixed coordinates establish an oracle outside both lowerings.
            first = descriptions[f'v{family}c']['cells'][0]
            if family == 750:
                assert first[:6] == [23, [14364, 1, 1], [14366, 1, 1],
                                    [14365, 1, 1], [0, 8, 84], [1008, 1, 84]]
                assert first[6][0][:5] == [44, 78, 79, [14397, 1, 1], [14395, 1, 1]]
                assert first[7][:8] == [255, 15] * 4
            else:
                assert first[:3] == [29, [71554, 1, 1], [71555, 1, 1]]
                assert first[4:6] == [[0, 12, 172], [2752, 1, 172]]
                assert first[6][0][:5] == [82, 88, 89, [71649, 1, 1], [71651, 1, 1]]

            # Swapping two complete input pairs is a valid model change.
            # It must change the DL and its generated structural binding,
            # while compiled equations move only their literal coordinates.
            low, other_low = (high - 1, other - 1) if family == 750 else (high + 1, other + 1)
            a, b = f'high = {high} low = {low}', f'high = {other} low = {other_low}'
            assert text.count(a) == text.count(b) == 1
            modified = text.replace(a, '__PAIR__').replace(b, a).replace('__PAIR__', b)
            changed_source = work / 'changed.dev'
            changed_source.write_text(modified)
            changed_dl, changed_c, _ = generate(changed_source, work / 'changed')
            changed = generated_tables(changed_c.read_text())
            assert dl.read_bytes() != changed_dl.read_bytes()
            assert descriptions.keys() == changed.keys()
            for name in descriptions:
                assert descriptions[name]['binding'] != changed[name]['binding'], name
                assert descriptions[name]['cells'] == changed[name]['cells'], name
            for inverted in (False, True):
                fusemaps = []
                for label, lib in (('original', dl), ('swapped', changed_dl)):
                    target = work / f'{label}-{inverted}'
                    target.mkdir()
                    output_pin = 23 if family == 750 else 29
                    (target / 'test.pld').write_text(
                        f'Name test;Device v{family}c;Pin 2=a;Pin {output_pin}=q;'
                        f'q={"!" if inverted else ""}a;')
                    native('cupl', ['-jm0', '-u', lib, 'test.pld'], target)
                    fusemaps.append(fuses(target / 'test.jed'))
                differences = [i for i, pair in enumerate(zip(*fusemaps)) if pair[0] != pair[1]]
                assert len(differences) == 2, (family, inverted, differences)
                assert {i % width for i in differences} == ({low, other_low} if inverted else {high, other})

            # Unlike a dedicated-input change, swapping register feedback
            # pairs must also change coordinates in the decoder cell table.
            feedback_text = text
            expressions = (('6 + 8 * (pin - 14)', '4 + 8 * (pin - 14)'),
                           ('7 + 8 * (pin - 14)', '5 + 8 * (pin - 14)')) if family == 750 else (
                               ('io_column - 2', 'io_column - 4'),
                               ('io_column - 1', 'io_column - 3'))
            for before, after in expressions:
                assert before in feedback_text and after in feedback_text
                feedback_text = feedback_text.replace(before, '__FEEDBACK__').replace(
                    after, before).replace('__FEEDBACK__', after)
            feedback_source = work / 'feedback.dev'
            feedback_source.write_text(feedback_text)
            feedback_dl, feedback_c, _ = generate(feedback_source, work / 'feedback')
            feedback_tables = generated_tables(feedback_c.read_text())
            feedback_images = images(feedback_dl.read_bytes())
            for name, device in descriptions.items():
                expected = copy.deepcopy(device['cells'])
                for cell in expected:
                    primary, secondary = cell[6]
                    primary[1:3], secondary[1:3] = secondary[1:3], primary[1:3]
                assert feedback_tables[name]['cells'] == expected, name
                assert feedback_tables[name]['binding'] != device['binding'], name
                pins = catalog.records(feedback_images[name])[6]
                for cell in expected:
                    for reg in cell[6]:
                        assert any(u16(pin, 2) == reg[0] and list(pin[7:9]) == reg[1:3]
                                   for pin in pins), (name, reg[:3])

            # Invalid geometry never damages an older output pair, nor
            # leaves one half of a new pair behind.
            invalid = work / 'invalid.dev'
            invalid.write_text(text.replace(f'columns = {width}', f'columns = {width - 1}', 1))
            previous = (dl.read_bytes(), table.read_bytes())
            _, _, message = generate(invalid, work / 'canonical', code=1)
            assert 'exist' not in message.lower(), message
            assert (dl.read_bytes(), table.read_bytes()) == previous
            empty = work / 'invalid-output'
            failed_dl, failed_c, _ = generate(invalid, empty, code=1)
            assert not failed_dl.exists() and not failed_c.exists()
            occupied = work / 'occupied'
            occupied.mkdir()
            (occupied / 'decoders.c').write_bytes(b'keep decoder\n')
            failed_dl, failed_c, _ = generate(source, occupied, code=1)
            assert not failed_dl.exists() and failed_c.read_bytes() == b'keep decoder\n'
            invalid.write_text(text.replace('combinational = 1', 'combinational = 0', 1))
            generate(invalid, work / 'canonical', code=1)
            assert (dl.read_bytes(), table.read_bytes()) == previous

            archive = work / 'archive.dl'
            archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', sorted(entries), hardware=False))
            for image in images(archive.read_bytes()).values():
                unique_presets(catalog.records(image))
            for name in sorted(entries):
                device = descriptions[name]
                output_pin = device['cells'][0][0]
                input_pin = 3 if family == 750 and name.endswith('lcc') else 2
                target = work / name
                target.mkdir()
                (target / 'test.pld').write_text(f'Name test;Device {name};Pin {input_pin}=a;'
                                                f'Pin {output_pin}=q;q=a;')
                native('cupl', ['-jam0', '-u', dl, 'test.pld'], target)
                (target / 'test.si').write_text(f'ORDER:P{input_pin},P{output_pin};\nVECTORS:\n0L\n1H\n')
                if family == 2500:
                    # Routing 01 with registered output has no specified
                    # primary data path, even though combinational 01 is
                    # valid. Both consumers must reject that encoding.
                    bad_bits = fuses(target / 'test.jed')
                    bad_bits[71552:71555] = [1, 0, 0]
                    (target / 'invalid.jed').write_text(
                        f'\x02Device {name}*QF{len(bad_bits)}*QP{device["pins"]}*L0 ' +
                        ''.join(map(str, bad_bits)) + '*\x030000\n')
                    (target / 'invalid.si').write_text((target / 'test.si').read_text())
                    diagnostic = 'routing encoding is not defined by the device model'
                    assert diagnostic in native('csim', ['-fl', '-u', dl, name, 'invalid'], target, 1)
                    assert diagnostic in native('jedcompare', ['--sequential', '-u', dl, '-d', name,
                                                               'invalid.jed', 'invalid.jed'], target, 2)
                for lib in (dl, library, archive):
                    # These archived interfaces have reversed live feedback
                    # pairs. Unlike metadata, that wiring cannot be ignored
                    # when binding them to the corrected hardware model.
                    if lib == archive and name in ('v750cppk', 'v750clcc'):
                        error = 'device library does not match generated ATF model'
                        assert error in native('csim', ['-fl', '-u', lib, name, 'test'], target, 1)
                        assert error in native('jedcompare', ['--sequential', '-u', lib, '-d', name,
                                                             'test.jed', 'test.jed'], target, 2)
                        continue
                    native('csim', ['-fl', '-u', lib, name, 'test'], target)
                    assert [line[6:].replace(' ', '') for line in vector_lines(
                        (target / 'test.so').read_text())] == ['0L', '1H'], (name, lib)
                    # EXT power-down is an explored input (doc/device-implementation.md).
                    used = '2 used inputs' if 'ext' in name else '1 used inputs'
                    assert used in native('jedcompare', ['--sequential', '-u', lib, '-d', name,
                                                         'test.jed', 'test.jed'], target)
                parts = catalog.records(entries[name]['image'])
                metadata = copy.deepcopy(parts)
                metadata[3][0][0] ^= 1  # descriptive revision
                for node in metadata[7]:
                    node[26] ^= 0x5a  # reviewed compatibility byte
                metadata_lib = target / 'metadata.dl'
                metadata_lib.write_bytes(catalog.pack_library([
                    dict(entries[name], image=binary.image(metadata))]))
                native('csim', ['-fl', '-u', metadata_lib, name, 'test'], target)
                assert [line[6:].replace(' ', '') for line in vector_lines(
                    (target / 'test.so').read_text())] == ['0L', '1H'], name
                native('jedcompare', ['--sequential', '-u', metadata_lib, '-d', name,
                                      'test.jed', 'test.jed'], target)
                # A changed input literal, product address or selector must
                # not silently use the decoder compiled for another model.
                altered = []
                pin = copy.deepcopy(parts)
                record = next(p for p in pin[6] if u16(p, 2) == input_pin and p[7] != p[8])
                record[7], record[8] = record[8], record[7]
                altered.append(pin)
                product = copy.deepcopy(parts)
                record = next(n for n in product[7] if n[4] == 14)
                struct.pack_into('<I', record, 10, u32(record, 10) + width)
                altered.append(product)
                selector = copy.deepcopy(parts)
                record = next(n for n in selector[7] if n[4] != 14 and
                              u16(n, 2) == output_pin and n[27])
                record[7] ^= 1
                altered.append(selector)
                for rows in altered:
                    custom = target / 'custom.dl'
                    custom.write_bytes(catalog.pack_library([
                        dict(entries[name], image=binary.image(rows))]))
                    error = 'device library does not match generated ATF model'
                    assert error in native('csim', ['-fl', '-u', custom, name, 'test'], target, 1)
                    assert error in native('jedcompare', ['--sequential', '-u', custom, '-d', name,
                                                         'test.jed', 'test.jed'], target, 2)
    print(f'PASS: {checks} shared device generation and decoder checks')


if __name__ == '__main__':
    main()
