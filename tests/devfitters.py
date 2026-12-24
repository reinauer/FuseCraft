#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check every fitter family, preserved image, native reader and exchange."""
import json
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
from devlang import catalog
from devlang.syntax import Error
from devxc95_pins import CORRECTED, MACROCELLS, RESTORED, restore


EXAMPLE = '''format = 1
family Demo {
    architecture = external_fitter
    package { pins = 8 }
    compiler { revision = 1 array_slots = auto input_line_slots = auto }
    exchange { format = 1 executable = "demo" options = [tool_header] }
    capability input { view pin { role = input } }
    capability output {
        parameters = [column]
        view pad { role = feedback high = column low = column + 1 }
        view state { role = register_feedback high = column low = column + 1 }
    }
    portmap {
        ports inputs : input { pins = [1, 2] }
        ports outputs : output { pins = [6, 7] column = [4, 6] }
    }
    cell_type data {
        parameters = [pad, address]
        mode q { pins = [pad] function = d polarity = positive }
        products sum { columns = 8 terms = 2 address = address }
    }
    logic {
        reserved { }
        resource first : data { pad = 6 address = 0 }
        resource second : data { pad = 7 address = 16 }
    }
    route_type clock {
        link source { source_signals = [1] pins = [1] functions = [ck] compiler_link = yes }
        link sinks { resources = [first, second] pins = [6, 7] functions = [d] }
    }
    routing {
        groups = [global_clock]
        route global_clock : clock { }
    }
}
device demo : Demo { }
'''


def check_plcc44(generated, archival, sibling, internal, jtag, sections):
    """Audit a fitter image that deliberately differs from its entry.

    The archival f1502plcc44 and f1504plcc44 images count 109 input lines
    but record neither their buried register nodes nor the two pin-4 clock
    views. The generated images add the two views and one node line from 45
    on for each internal node, one per macrocell: 45..108 for the 64 of the
    ATF1504, 45..76 for the 32 of the ATF1502. The f1504a alias of the same
    package has the same records. f1502ispplcc44, whose four JTAG pins are
    unconnected, counts 32 internal nodes like f1502plcc44 but carries 64
    node lines; the comparison leaves out its lines above 76.
    """
    new, old, peer = (catalog.records(image) for image in (generated, archival, sibling))
    assert [n for n, (a, b) in enumerate(zip(new, old)) if a != b] == [6]
    attr = new[3][0]
    # 44 pins, the internal nodes and 109 input lines, as in the archival header.
    assert (attr[8], *struct.unpack_from('<H', attr, 12),
            *struct.unpack_from('<H', attr, 41)) == (44, internal, 109)
    # The sibling differs in its pin records and one argument text; f1504a
    # also has another inactive-address marker in its node record.
    assert [n for n, (a, b) in enumerate(zip(new, peer)) if a != b] == sections
    assert sum(a != b for a, b in zip(new[11], peer[11])) == 1

    def views(rows):
        return [(*struct.unpack_from('<HH', row), row[4], row[5]) for row in rows]

    rows, base = [bytes(r) for r in new[6]], [bytes(r) for r in old[6]]
    assert max(pin for _, pin, _, _ in views(base)) == 44 and len(base) == 177
    # Pin 4: pad, register, .io, .iod and .iol feedback views.
    assert views(base[4:9]) == [(4, 4, 0, 7), (4, 4, 0, 11), (4, 4, 0x25, 7),
                                (4, 4, 0x33, 7), (4, 4, 0x34, 7)]
    # The .iod view again as a clock (5) and as an unspecified (0) source.
    clock, plain = bytearray(base[7]), bytearray(base[7])
    clock[5], plain[5] = 5, 0
    # Nodes repeat the register-feedback record of a pin on their own line.
    last = 45 + internal
    nodes = [struct.pack('<HH', n, n) + base[5][4:] for n in range(45, last)]
    assert rows == base[:9] + [bytes(clock), bytes(plain)] + base[9:] + nodes
    assert len(rows) == 179 + internal
    # The sibling has one unconnected view on each JTAG pin and is equal
    # elsewhere, up to the last node line of the device.
    assert ([v for v in views(rows) if v[1] not in jtag] ==
            [v for v in views(peer[6]) if v[1] not in jtag and v[1] < last])
    assert [v for v in views(peer[6]) if v[1] in jtag] == [(pin, pin, 0, 19) for pin in jtag]
    return len(rows) - len(base)


# Fitter images that deliberately differ from their archival entries: the
# sibling that has the records, the internal nodes, the sibling's JTAG pins
# and the sections in which the generated image differs from the sibling.
DELIBERATE = {'f1502plcc44': ('f1502ispplcc44', 32, (7, 13, 32, 38), [6, 11]),
              'f1504plcc44': ('f1504a', 64, (), [6, 7, 11])}

# Fitter images whose node lines continue past 255, one per macrocell: the
# number of macrocells. The archival images end at node 255, which leaves
# these packages fewer node numbers than macrocells.
EXTENDED = {'xc95108pq160': 108, 'xc95144pq160': 144, 'xc95180pq160': 180,
            'xc95180hq208': 180, 'xc95216pq160': 216, 'xc95216hq208': 216,
            'xc95288hq208': 288, 'f1508pqfp160': 128, 'f1508isppqfp160': 128}
# The XC9500XL and MAX 7000S entries have no archival images; their catalog descriptions
# are the fitter images, with node lines up to the last macrocell.
COMPLETE = {'xc95144xltq144': 144, 'xc95288xltq144': 288, 'xc95288xlpq208': 288,
            'epm7128spqfp160': 128}
# Every fitter image that differs from its archival image. The 5 V XC9500
# entries of the XC95108 and larger also count their macrocells as internal
# nodes in the header (devxc95_pins).
DIFFERENT = set(DELIBERATE) | set(EXTENDED) | RESTORED


def last_node(image, macrocells):
    """The node lines follow the last package pin, one per macrocell."""
    records = catalog.records(image)
    pins = records[3][0][8]
    numbers = [struct.unpack_from('<H', row, 2)[0] for row in records[6]]
    tail = numbers[numbers.index(pins + 1):]
    assert tail == list(range(pins + 1, pins + macrocells + 1)), (pins, tail[:3], tail[-3:])
    return pins + macrocells


def check_extended(generated, archival, macrocells):
    """Audit node lines added past 255 to an archival fitter image.

    The archival image ends with the register-feedback line of node 255.
    The generated image repeats that record on its own line for every
    further macrocell and keeps every other record.
    """
    new, old = catalog.records(generated), catalog.records(archival)
    assert [n for n, (a, b) in enumerate(zip(new, old)) if a != b] == [6]
    rows, base = [bytes(r) for r in new[6]], [bytes(r) for r in old[6]]
    assert struct.unpack_from('<HH', base[-1]) == (255, 255)
    last = last_node(generated, macrocells)
    nodes = [struct.pack('<HH', n, n) + base[-1][4:] for n in range(256, last + 1)]
    assert rows == base + nodes
    return len(nodes)


def nodes_exchange(bindir, old, new, root):
    """Buried nodes and pin-4 views reach the fitter unchanged.

    A fitter-family entry binds a pin or node without a record to record
    zero, so the archival image already compiles such designs. The added
    records must leave every exchange file as it was, and equal to that of
    the sibling apart from the device name. No design uses a JTAG pin.
    """
    exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
    env = dict(os.environ, FUSECRAFT_SHARE=str(bindir.parent / 'share/fusecraft'))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    designs = [
        'pin 43=clk; pin 8=d; pin 5=e; pin 6=q; pinnode 45=n1; pinnode 60=n2; pinnode 108=n3;'
        'n1.d=d&e; n1.ck=clk; n2.d=n1$d; n2.ck=clk; n3.t=n2#e; n3.ck=clk; q=n1&n2&!n3;',
        'pin 43=clk; pin 8=d; pin 5=e; pin 6=q; node n1; node n2;'
        'n1.d=d&e; n1.ck=clk; n2.d=n1$d; n2.ck=clk; q=n1&n2;',
        'pin 4=ck; pin 8=d; pin 5=e; pin 6=q; pin 9=r;'
        'q.d=d&e; q.ck=ck; r.d=q$d; r.ck=ck;',
        'pin 43=clk; pin 4=x; pin 8=d; pin 6=q; pin 9=r;'
        'q.d=x.iod&d; q.ck=clk; r=x.iod$q;',
        'pin 4=x; pin 8=d; pin 6=q; q.d=d; q.ck=x.iod;',
    ]
    for number, (name, body) in enumerate((n, b) for n in DELIBERATE for b in designs):
        results = []
        for label, library, device in (('old', old, name), ('new', new, name),
                                       ('sibling', new, DELIBERATE[name][0])):
            work = root / f'nodes-{number}-{label}'
            work.mkdir()
            (work / 'test.pld').write_text(f'Name test; Device {device}; {body}')
            proc = subprocess.run([str(exe), '-bm1', '-u', str(library), 'test.pld'],
                cwd=work, env=env, capture_output=True, text=True, timeout=15)
            assert proc.returncode == 0, (number, label, proc.stdout, proc.stderr)
            files = {p.suffix: re.sub(r'^#\s+Created.*$', '', p.read_text(), flags=re.M)
                         .replace(device, 'DEVICE')
                     for p in work.iterdir() if p.suffix in ('.pla', '.tt2')}
            assert set(files) == {'.pla', '.tt2'}, (number, label)
            results.append(files)
        assert results[0] == results[1] == results[2], (name, number)
    return len(designs) * len(DELIBERATE)


def rejected(text):
    try:
        devcompile.compile_text(text)
    except Error:
        return
    raise AssertionError('accepted malformed fitter model')


def check_language():
    item, = catalog.entries(devcompile.compile_text(EXAMPLE))
    rows = catalog.records(item['image'])
    assert struct.unpack_from('<HH', rows[3][0], 39) == (3, 8)
    assert [struct.unpack_from('<HH', row) for row in rows[6]] == [
        (1, 1), (2, 2), (6, 6), (6, 6), (7, 7), (7, 7)]
    assert [tuple(row[7:9]) for row in rows[6][2:]] == [(4, 5), (4, 5), (6, 7), (6, 7)]
    assert [struct.unpack_from('<HHB', row) for row in rows[7]] == [
        (0, 0, 0), (1, 6, 1), (1, 0, 14), (2, 7, 1), (2, 0, 14)]
    assert [struct.unpack_from('<I', row, 10)[0] for row in rows[7]] == [0, 0, 0, 0, 16]
    assert [tuple(row) for row in rows[10]] == [
        (1, 0, 1, 0, 0, 15, 0, 1, 0, 0, 0, 1, 0),
        (1, 0, 6, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0),
        (2, 0, 7, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0)]
    pairs = [
        ('architecture = external_fitter', 'architecture = typo'),
        ('column = [4, 6]', 'column = [4]'),
        ('column = [4, 6]', 'column = [4, 256]'),
        ('column = [4, 6]', 'column = [4, 6] extra = 1'),
        ('pins = [6, 7] column', 'pins = [6, -7] column'),
        ('pins = [6, 7] column', 'pins = [6, 6] column'),
        ('pins = [1, 2]', 'pins = [1, 1]'),
        ('view pin { role = input }', 'view pin { role = input repeat = yes }'),
        ('role = feedback high = column', 'role = feedback line = 2 high = column'),
        ('role = register_feedback', 'role = feedback'),
        ('capability input {', 'capability input { parameters = [pins]'),
        ('capability input {', 'capability input { parameters = [signals]'),
        ('route_type clock {', 'route_type clock { parameters = [group]'),
        ('resource first : data', 'resource first : missing'),
        ('products sum {', 'products sum { function = d'),
        ('columns = 8 terms = 2', 'columns = 0 terms = 2'),
        ('columns = 8 terms = 2', 'columns = 8 terms = 0'),
        ('resources = [first, second]', 'resources = [first, missing]'),
        ('source_signals = [1]', 'source_signals = [3]'),
        ('source_signals = [1]', 'source_signals = [1] resources = [first]'),
        ('resources = [first, second]', 'resources = [first]'),
        ('groups = [global_clock]', 'groups = [other_clock]'),
        ('groups = [global_clock]', 'groups = [global_clock, global_clock]'),
        ('compiler { revision = 1', 'compiler { revision = 0'),
        ('compiler { revision = 1', 'compiler { family = pal revision = 1'),
        ('capability input {', 'capability unused { view bad { unknown = 1 } } capability input {'),
        ('ports inputs : input', 'ports inputs : missing'),
        ('reserved { }', 'reserved { array = 1 }'),
    ]
    for before, after in pairs:
        assert before in EXAMPLE
        rejected(EXAMPLE.replace(before, after, 1))
    repeated = EXAMPLE.replace('view pin { role = input }',
        'view pin { role = input } view duplicate { role = input repeat = yes }')
    rows = catalog.records(catalog.entries(devcompile.compile_text(repeated))[0]['image'])
    assert rows[6][0] == rows[6][1] and rows[6][2] == rows[6][3]
    rejected(repeated.replace('role = input repeat', 'role = input high = 1 repeat'))
    # A mnemonic of hyphenated words is quoted; it has at most 16
    # characters and no empty word.
    quoted = EXAMPLE.replace('device demo :', 'device "demo-tq8" :')
    assert [e['name'] for e in catalog.entries(devcompile.compile_text(quoted))] == ['demo-tq8']
    for bad in ('"demo-tq8-padded-x"', '"demo--tq8"', '"demo-"', '"-demo"', '"demo tq8"'):
        rejected(EXAMPLE.replace('device demo :', 'device %s :' % bad))
    rejected(EXAMPLE.replace('device demo :', 'device demo-tq8 :'))
    return len(pairs) + 7


def check_manifest(archive, definition, text, root):
    folder = root / 'catalog'
    folder.mkdir()
    source = folder / 'source'
    source.mkdir()
    name = definition['devices'][0]
    # Use the existing standalone archival source as the independent input.
    manifests = [json.loads((ROOT / 'devices' / c / 'manifest.json').read_text())
                 for c in ('Atmel', 'cupl')]
    (folder / 'family.dev').write_text(text)
    entries = [archive[n] for n in definition['devices']]
    good = dict(file='family.dev', devices=definition['devices'])
    selected = devcompile.fitter_entries(folder, [good], entries, {name}, set())
    assert selected[0]['image'] == archive[name]['image']
    invalid = [[], [dict(good, file='../outside.dev')], [dict(good, file='/absolute.dev')],
               [dict(good, file='family.json')], [dict(good, devices=[name, name])],
               [dict(good, devices=[name])], [good, good], [dict(good, devices=['missing'])],
               [dict(good, extra=1)]]
    for definitions in invalid:
        try:
            devcompile.fitter_entries(folder, definitions, entries, None, set())
        except Error:
            pass
        else:
            raise AssertionError(f'accepted invalid fitter registration: {definitions}')
    try:
        devcompile.fitter_entries(folder, [good], entries, {name}, {name})
    except Error:
        pass
    else:
        raise AssertionError('accepted colliding hardware/fitter registration')
    # Format 4 does not need a leftover interface directory. Preserve the
    # old archive order while installing both categories from source.
    names = definition['devices'] + ['p10l8']
    archive_entries = []
    for device in names:
        original = next(ROOT / 'devices' / c / entry['file']
            for c, manifest in zip(('Atmel', 'cupl'), manifests)
            for entry in manifest['entries'] if entry['name'] == device)
        (source / (device + '.dev')).write_text(original.read_text())
        archive_entries.append(dict(name=device, flags=archive[device]['flags'], file=device + '.dev'))
    (source / 'manifest.json').write_text(json.dumps(dict(
        format='fusecraft-device-catalog-1', entries=archive_entries)))
    (folder / 'hardware.dev').write_text((ROOT / 'devices/families/pal_simple.dev').read_text())
    manifest = dict(format='fusecraft-device-catalog-set-4', catalogs=['source'],
        hardware=[dict(file='hardware.dev', devices=['p10l8'])], fitters=[good])
    (folder / 'manifest.json').write_text(json.dumps(manifest))
    result = catalog.entries(devcompile.compile_directory(folder))
    assert [e['name'] for e in result] == names
    assert all(e['image'] == archive[e['name']]['image'] for e in result[:-1])
    return len(invalid) + 1


def exchange(bindir, old, new, entries, root):
    exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
    env = dict(os.environ, FUSECRAFT_SHARE=str(bindir.parent / 'share/fusecraft'))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    cases = 0
    skipped = set()
    for entry in entries:
        sections = catalog.records(entry['image'])
        attr = sections[3][0]
        pins = [(int.from_bytes(row[2:4], 'little'), row[5]) for row in sections[6]
                if row[4] == 0 and 0 < int.from_bytes(row[2:4], 'little') <= attr[8]
                and row[5] in (0, 7, 11, 12, 13, 14, 16, 21, 22, 23)]
        outputs = [n for n, role in pins if role in (7, 11, 16, 23)]
        if not outputs or not any(n != outputs[0] for n, _ in pins):
            skipped.add(entry['name'])
            input_pin, output = 1, 2
        else:
            output = outputs[0]
            input_pin = next(n for n, _ in pins if n != output)
        for expression in ('a', '!a'):
            results = []
            for label, library in (('old', old), ('new', new)):
                work = root / f'{entry["name"]}-{cases}-{label}'
                work.mkdir()
                (work / 'test.pld').write_text(f'Name test; Device {entry["name"]}; '
                    f'pin {input_pin}=a; pin {output}=y; y={expression};')
                proc = subprocess.run([str(exe), '-bam1', '-u', str(library), 'test.pld'],
                    cwd=work, env=env, capture_output=True, text=True, timeout=15)
                assert proc.returncode == 0, (entry['name'], label, proc.stdout, proc.stderr)
                files = {p.suffix: re.sub(r'^#\s+Created.*$', '', p.read_text(), flags=re.M)
                         for p in work.iterdir() if p.suffix in ('.pla', '.tt2')}
                assert '.pla' in files, entry['name']
                if b'2' in bytes(attr[112:132]):
                    assert '.tt2' in files, entry['name']
                results.append(files)
            assert results[0] == results[1], (entry['name'], expression)
            cases += 1
    assert skipped == {'atfvirtual', 'virtual', 'max5032', 'epm7032', 'ga2000', 'ga3000',
        'ga4000', 'plsi', 'isplsi', 'p8x12', 'p8x12a', 'c332', 'c336', 'c337', 'c338',
        'c339', 'xc73108bg225', 'xc73108pg144'}, skipped
    return cases


def main():
    bindir = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else None
    rejected_count = check_language()
    manifest = json.loads((ROOT / 'devices/manifest.json').read_text())
    archive = {e['name']: e for e in catalog.entries(
        devcompile.compile_directory(ROOT / 'devices', hardware=False))}
    default = {e['name']: e for e in catalog.entries(devcompile.compile_directory(ROOT / 'devices'))}
    entries, sources, added, extended = {}, set(), 0, 0
    for definition in manifest['fitters']:
        path = ROOT / 'devices' / definition['file']
        sources.add(path.resolve())
        compiled = catalog.entries(devcompile.compile_text(path.read_text(), str(path)))
        assert [e['name'] for e in compiled] == definition['devices'], path
        for item in compiled:
            name = item['name']
            assert name not in entries, name
            assert catalog.records(item['image'])[3][0][17] == 9
            assert item['image'] == default[name]['image'], name
            if name in DELIBERATE:
                sibling, *facts = DELIBERATE[name]
                added += check_plcc44(item['image'], archive[name]['image'],
                                      default[sibling]['image'], *facts)
            elif name in EXTENDED:
                image = restore(name, item['image'])
                extended += check_extended(image, archive[name]['image'], EXTENDED[name])
            elif name in RESTORED:
                # devxc95_pins audits the corrected pin records and headers.
                assert item['image'] != archive[name]['image'], name
                assert restore(name, item['image']) == archive[name]['image'], name
            else:
                assert item['image'] == archive[name]['image'], name
            if name in COMPLETE:
                last_node(item['image'], COMPLETE[name])
            if name in MACROCELLS:
                # The header counts one internal node per macrocell, so the
                # node of the last macrocell lies within its count.
                header = catalog.records(item['image'])[3][0]
                pins, nodes = header[8], struct.unpack_from('<H', header, 12)[0]
                assert nodes == MACROCELLS[name], name
                if name in EXTENDED:
                    assert last_node(item['image'], EXTENDED[name]) == pins + nodes, name
            entries[name] = item
    assert len(entries) == 334 and added == 100 and extended == 877
    # Both packages have the same pins; the completed pin records of the
    # ATF1502 are those of the ATF1504 up to its last macrocell, node 76.
    assert (catalog.records(entries['f1502plcc44']['image'])[6] ==
            catalog.records(entries['f1504plcc44']['image'])[6][:-32])
    assert set(entries) == {n for n, e in archive.items() if catalog.records(e['image'])[3][0][17] == 9}
    assert sources == {p.resolve() for p in (ROOT / 'devices/fitters').glob('*.dev')}
    chosen = list(entries)[::19]
    selected = catalog.entries(devcompile.compile_directory(ROOT / 'devices', chosen))
    assert [(e['name'], e['image'], e['flags']) for e in selected] == [
        (e['name'], e['image'], e['flags']) for e in default.values() if e['name'] in chosen]
    native = cases = node_cases = 0
    with tempfile.TemporaryDirectory(prefix='devfitters-') as temp:
        root = Path(temp)
        definition = manifest['fitters'][0]
        rejected_count += check_manifest(archive, definition,
            (ROOT / 'devices' / definition['file']).read_text(), root)
        if bindir:
            old, new = root / 'archive.dl', root / 'families.dl'
            old.write_bytes(catalog.pack_library([archive[n] for n in entries]))
            new.write_bytes(catalog.pack_library(list(entries.values())))
            exe = bindir / ('devlib_read_test.exe' if os.name == 'nt' else 'devlib_read_test')
            for name in entries:
                images = []
                for library in (old, new):
                    output = root / (library.stem + '.image')
                    proc = subprocess.run([str(exe), str(library), name, str(output)],
                                          capture_output=True, text=True, timeout=15)
                    assert proc.returncode == 0, (name, proc.stdout, proc.stderr)
                    images.append(output.read_bytes())
                assert (images[0] == images[1]) == (name not in DIFFERENT), name
                native += 1
            cases = exchange(bindir, old, new, list(entries.values()), root)
            node_cases = nodes_exchange(bindir, old, new, root)
    print(f'PASS: {len(entries) - len(DIFFERENT)} exact fitter images, {added} audited '
          f'f1502plcc44 and f1504plcc44 pin records, {extended} audited node lines past 255, '
          f'{len(CORRECTED)} entries with corrected XC9500 pins, '
          f'{len(MACROCELLS)} XC9500 headers counting their macrocells, '
          f'{native} native readers, '
          f'{cases} fitter exchange cases, '
          f'{node_cases} node exchange cases, {rejected_count} malformed models/registrations')


if __name__ == '__main__':
    main()
