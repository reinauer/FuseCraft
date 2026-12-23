#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check VP8 hardware lowering, archival deltas and native fuse plots."""
import copy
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
from devlang.compare import canonical, u16, u32
from csim_gal_vp8 import geometry
from defects import fuses
from gal20vp8_pins import corrected


def descriptions():
    return {h['mnemonic']: h for size in (16, 20) for h in model.models(syntax.parse(
        (ROOT / f'devices/families/gal{size}vp8.dev').read_text()))}


def compare_records(actual, original, h, generated, originals):
    name, package = h['mnemonic'], h['package']
    wide, automatic = h['architecture'] == 'gal20vp8', h['mode'] == 'automatic'
    a, _ = canonical(actual, repairs=False, family=h['architecture'])
    b, _ = canonical(corrected(original) if package.pins == 28 else original,
                     repairs=False, family=h['architecture'])
    if not wide and automatic:
        assert u32(b[3][0], 62) == 2048
        struct.pack_into('<I', b[3][0], 62, 2056)
        # The automatic interface retained V8 (three-resource) link IDs;
        # VP8 adds a buffer resource before the sum in every macrocell.
        for row in b[10]:
            function, pin = u16(row, 5), u16(row, 2)
            i = [19, 18, 17, 16, 14, 13, 12, 11].index(pin) if pin not in (1, 10) else None
            if function == binary.D:
                assert u16(row, 0) == 3 * (i + 1)
                struct.pack_into('<H', row, 0, 4 * (i + 1))
            elif function in (binary.NONE, binary.OE):
                assert u16(row, 0) == 3 * i + (1 if function == binary.OE else 2)
                struct.pack_into('<H', row, 0, 4 * i + (1 if function == binary.OE else 3))
    if name == 'g16vp8ms':
        link = b[10][9]
        assert u16(link, 2) == 11 and u16(link, 5) == binary.OE_TERM
        struct.pack_into('<H', link, 2, 10)  # same correction as native reader
    if name == 'g20vp8ms':
        for i, row in enumerate(b[10]):
            group = 1 if i < 9 else 2 if i < 18 else 3 + (i - 18) // 2
            assert u16(row, 7) == group
            struct.pack_into('<H', row, 7, group - 1)
    if wide and automatic:
        target = h['alternatives']['registered']
        fixed, _ = canonical(generated[target], repairs=False, family=h['architecture'])
        old, _ = canonical(corrected(originals[target]) if package.pins == 28 else originals[target],
                           repairs=False, family=h['architecture'])
        # Automatic entries are selection skeletons. Check the exact old
        # placeholder form before replacing it with the registered model.
        pins = [1, 24, *range(2, 6), *range(7, 18), *range(19, 24), 18, 6]
        expected = [bytearray(binary.record(16, binary.PIN_FIELDS,
                    dict(line=i, pin=package.number(p), kind=2 if p == 18 else 3 if p == 6 else 0)))
                    for i, p in enumerate(pins, 1)]
        expected += [bytearray(binary.record(16, binary.PIN_FIELDS, dict(line=25 + i, pin=p, kind=19)))
                     for i, p in enumerate(package.unconnected)]
        assert b[6] == expected, name
        for row in old[7]:
            row[7] = row[9] = row[29] = 0
            row[10:14] = bytes(4)
            row[18:22] = bytes(4)
            if row[4] != binary.ARRAY:
                row[27] = 0
        assert b[7] == old[7]
        for section in (8, 9, 10):
            assert b[section] == []
        for section in (6, 7, 8, 10):
            assert a[section] == fixed[section]
        assert a[9] == fixed[9][:1] + fixed[9][2:]
        for section in (6, 7, 9, 10):
            b[section] = copy.deepcopy(a[section])
    # Generated plots describe all rows and derive labels from package pins.
    # Freeze each reviewed old program; native execution checks every new
    # row, label and control below, rather than ignoring arbitrary bytes.
    if wide and automatic:
        assert b[8] == []
    else:
        expected = ('d3e4cacae41d03c04ff5591c5c349578ede20ab82b899809d0e27aaf986ab01c' if automatic else
                    '63fc3fa9566f90ae3cda3acc0a4a6466fa68db3be39b26c9a5d182d7d48dc18a' if package.pins == 28 else
                    '98793e7cb11536d5cf9b48aa7da7862606e8fe36c3e2af708730bd8b567d6d3a' if wide else
                    '8e80293f0ea5abdb78655c3248c3df1b6256e869b12dba855c0950f452e2b5fe')
        assert hashlib.sha256(b''.join(b[8])).hexdigest() == expected
    b[8] = a[8]
    assert a == b, (name, [i for i in range(13) if a[i] != b[i]])


def check_plot(text, bits, size, pins):
    width, plane = 2 * size, 128 * size
    assert list(map(int, re.findall(r'Pin #\s*(\d+)', text))) == pins
    rows = re.findall(r'^\s*(\d{5})\s+([x-]{' + str(width) + r'})\s*$', text, re.M)
    assert [int(a) for a, _ in rows] == list(range(0, plane, width))
    for address, row in rows:
        assert [int(v == '-') for v in row] == bits[int(address):int(address) + width]
    for label, addresses in [('Syn', [plane + 144]), ('Ac0', [plane + 145]),
                              ('Pol', range(plane, plane + 8)), ('Ac1', range(plane + 72, plane + 80)),
                              ('Ac2', range(plane + 146, plane + 154))]:
        pattern = (rf'{label}\s+(\d{{5}})\s+([x-]+)' if label in ('Syn', 'Ac0') else
                   rf'(\d{{5}})\s+{label}\s+([x-]+)')
        values = re.findall(pattern, text)
        assert [int(a) for a, _ in values] == list(addresses), (label, values)
        for address, value in values:
            assert [int(v == '-') for v in value] == bits[int(address):int(address) + len(value)]


def main():
    bindir = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else None
    hardware = descriptions()
    generated = {n: binary.image(binary.sections(h, ())) for n, h in hardware.items()}
    original_data = devcompile.compile_directory(ROOT / 'devices', hardware, hardware=False)
    originals = {e['name']: e['image'] for e in catalog.entries(original_data)}
    assert len(hardware) == 12
    for name, h in hardware.items():
        compare_records(generated[name], originals[name], h, generated, originals)
        assert set(h['fuse_owners']) == set(range(h['fuses']))
        size = 20 if h['architecture'] == 'gal20vp8' else 16
        package = 'lcc' if h['package'].pins == 28 else ''
        for mode, tag in [('simple', 's'), ('complex', 'ma'), ('registered', 'ms')]:
            columns, pins, clock, enable, _ = geometry(size, tag, package)
            assert [h['package'].number(p) for p in h['columns'][mode]] == columns
            assert [h['package'].number(c['pin']) for c in h['cells']] == pins
            assert h['package'].number(1) == clock
            assert h['package'].number(h['enable_pin']) == enable
    source = (ROOT / 'devices/families/gal20vp8.dev').read_text()
    for before, after in [('fuses = 2714', 'fuses = 2706'), ('buffer_fuse = 2706', 'buffer_fuse = 2705'),
                          ('ground = 18', 'ground = 12'), ('supply = 6', 'supply = 24'),
                          ('totem_pole = 1', 'totem_pole = 0'), ('open_drain = 0', 'open_drain = 1'),
                          ('7, 16, 8, 15', '7, 17, 8, 15'), ('buffer = buffer', 'buffer = fixed')]:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after, 1))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('accepted invalid VP8 model', after))
    if not bindir:
        print('PASS: 12 VP8 models, fuse ownership, independent geometry and reviewed archival deltas')
        return
    env = dict(os.environ, FUSECRAFT_SHARE=str(bindir.parent / 'share/fusecraft'))
    env.pop('LIBCUPL', None)
    with tempfile.TemporaryDirectory(prefix='devvp8-') as temp:
        root = Path(temp)
        libraries = {'hardware': root / 'hardware.dl', 'archive': root / 'archive.dl'}
        libraries['hardware'].write_bytes(catalog.pack_library([dict(name=n, image=b) for n, b in generated.items()]))
        libraries['archive'].write_bytes(original_data)
        def run(tool, args, work, expected=0):
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            assert p.returncode == expected, (work.name, args, p.stdout, p.stderr)
            return p.stdout + p.stderr
        for name, h in hardware.items():
            image = root / (name + '.image')
            run('devlib_read_test', [libraries['hardware'], name, image], root)
            assert image.read_bytes() == generated[name]
            size = 20 if h['architecture'] == 'gal20vp8' else 16
            package = 'lcc' if h['package'].pins == 28 else ''
            modes = ('s', 'ma', 'ms') if h['mode'] == 'automatic' else ({'simple': 's', 'complex': 'ma', 'registered': 'ms'}[h['mode']],)
            for tag in modes:
                columns, pins, clock, enable, _ = geometry(size, tag, package)
                for cell, output in enumerate(pins):
                    inputs = [p for p in columns if p not in pins and p not in (clock, enable)]
                    body = f'PIN {inputs[0]}=a; PIN {output}=y;\n'
                    if tag == 'ms':
                        body += f'PIN {clock}=clk; PIN {enable}=en; y.d=a;\n'
                        order, vectors = 'clk,en,a,y', '000H\nC01H\nC00L\n010Z\n'
                    elif tag == 'ma':
                        body += f'PIN {inputs[1]}=en; y=a; y.oe=en;\n'
                        order, vectors = 'a,en,y', '00Z\n01L\n11H\n10Z\n'
                    else:
                        body += 'y=a;\n'
                        order, vectors = 'a,y', '0L\n1H\n'
                    # Clear AC1 on both center outputs using actual output
                    # equations; never silently normalize unsupported bits.
                    for center in pins[3:5]:
                        if center != output:
                            body += f'PIN {center}=center{center}; center{center}=a;\n'
                    maps = []
                    for kind, library in libraries.items():
                        work = root / f'{name}-{tag}-{cell}-{kind}'
                        work.mkdir()
                        (work / 'test.pld').write_text(f'Name test; Partno VP8TEST1; Device {name};\n' + body)
                        (work / 'test.si').write_text(f'ORDER:{order};\nVECTORS:\n' + vectors)
                        run('cupl', ['-jaxfm1', '-u', library, 'test.pld'], work)
                        bits = fuses(work / 'test.jed')
                        assert bits[128*size + 8:128*size + 72] == [int(b) for c in b'VP8TEST1' for b in f'{c:08b}']
                        maps.append(bits)
                        for flag in ('-l', '-fl'):
                            run('csim', [flag, '-u', library, 'test'], work)
                        if kind == 'hardware':
                            check_plot((work / 'test.doc').read_text(), bits, size, pins)
                    assert maps[0] == maps[1], (name, tag, cell)
    print('PASS: 12 VP8 models, 144 compiled designs, native readers, simulations and complete fuse plots')


if __name__ == '__main__':
    main()
