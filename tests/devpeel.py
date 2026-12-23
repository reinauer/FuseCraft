#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PEEL hardware ownership, archival deltas and complete native fuse plots."""
from collections import Counter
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
from devlang.compare import normalize_compatibility
from defects import fuses

NAMES = {'p18cv8', 'p20cg10', 'p20cg10lcc', 'p22cv10z', 'p22cv10lcc'}
PLOTS = {
    'p18cv8': '2f9bae486d6f0f6dd219ea67e2e9ac360e74dcd8f8b003c7494745452d93e704',
    'p20cg10': 'a37ee3ca5408726be00bbd8f5188df450119bf3f30c0ceab90eaf7a2241dea6b',
    'p20cg10lcc': 'a37ee3ca5408726be00bbd8f5188df450119bf3f30c0ceab90eaf7a2241dea6b',
    'p22cv10z': 'cbbd874c897342536c82ded4439c79e19dd89cd62aeb3021879043b146d2bb4d',
    'p22cv10lcc': '23cc63e08b6f138795f6085399fa95646db036de94bde6befd3f8a9fda6570f4',
}


def check_records(actual, original, name, h):
    a, b = map(catalog.records, (actual, original))
    normalize_compatibility(a, Counter())
    normalize_compatibility(b, Counter())
    assert b[3][0][:2] == bytes([2, 0])
    assert b[3][0][9:11] == bytes([0, 8 if name == 'p18cv8' else 10])
    b[3][0][:2], b[3][0][9:11] = bytes([1, 0]), bytes(2)
    if name == 'p18cv8':
        rows = [r for r in b[7] if r[4] == 1 and r[5] in (6, 7)]
        assert len(rows) == 16
        for row in rows:
            assert row[6] == int(row[5] == 6)
            row[6] = int(row[5] == 7)  # same correction as the native reader
    assert b[11] == [bytes(24)]
    b[11] = []
    if name == 'p20cg10lcc':
        # The archival entry keeps the DIP numbering: 24 pins, ground 12,
        # supply 24. The generated one numbers the PLCC28 package.
        physical = h['package'].number
        assert b[3][0][2:4] == bytes([12, 24]) and b[3][0][8] == 24
        assert struct.unpack_from('<H', b[3][0], 41)[0] == 25
        b[3][0][2:4], b[3][0][8] = bytes([physical(12), physical(24)]), 28
        struct.pack_into('<H', b[3][0], 41, 29)
        for section in (6, 7, 10):
            for row in b[section]:
                pin = struct.unpack_from('<H', row, 2)[0]
                assert pin <= 24
                struct.pack_into('<H', row, 2, physical(pin))
        for line, pin in enumerate(h['package'].unconnected, 25):
            b[6].append(bytearray(struct.pack('<HHBB', line, pin, 0, 19) + bytes(10)))
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == PLOTS[name]
    a[8] = b[8] = []  # every generated plot bit is checked below
    assert a == b, (name, [s for s in range(13) if a[s] != b[s]])


def check_plot(text, bits, description):
    plot = text.split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
    rendered = lambda data: ''.join('-' if bit else 'x' for bit in data)
    width = description['array'].columns
    matrix_end = description['array'].fuse_count
    rows = re.findall(r'^\s*(\d+)\s+([x-]{'+str(width)+r'})\s*$', plot, re.M)
    assert [(int(a), b) for a, b in rows] == [
        (i, rendered(bits[i:i+width])) for i in range(0, matrix_end, width)]
    configs = re.findall(r'Pin #\s*(\d+)\s+OE\s*(\d+)\s+Data\s*(\d+)\s+(\d+)\s+Out\s*([x-]{2})\s+(\d+)\s+FB\s*([x-]{1,2})', plot)
    assert len(configs) == len(description['cells']), plot
    for found, cell in zip(configs, description['cells']):
        pin, oe, data, first, output, feedback, value = found
        assert int(pin) == description['package'].number(cell['pin'])
        assert (int(oe), int(data)) == (cell['products']['output_enable'].first_fuse,
                                       cell['products']['sum'].first_fuse)
        assert int(first) == cell['polarity'].positions[0]
        assert output == rendered(bits[int(first):int(first)+2])
        positions = cell['feedback']['registered'].selector.positions
        assert int(feedback) == positions[0] and value == rendered([bits[i] for i in positions])
    if description['standby']:
        for label, first, count in [('Standby', 5848, 1), ('User', 5849, 24)]:
            found = re.search(label + r'\s*(\d+)\s+([x-]+)', plot)
            assert found and int(found[1]) == first and found[2] == rendered(bits[first:first+count]), plot


def main():
    bindir = Path(sys.argv[1]).resolve()
    source = (ROOT / 'devices/families/peel.dev').read_text()
    descriptions = {h['mnemonic']: h for h in model.models(syntax.parse(source))}
    generated = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(source))}
    original = {e['name']: e['image'] for e in catalog.entries(
        devcompile.compile_directory(ROOT / 'devices', NAMES, hardware=False))}
    assert set(descriptions) == set(generated) == set(original) == NAMES
    for name, h in descriptions.items():
        check_records(generated[name], original[name], name, h)
        assert set(h['fuse_owners']) == set(range(h['fuses']))
        for cell in h['cells']:
            for mux in cell['feedback'].values():
                assert set(mux.selector.choices.values()) == ({0, 1} if name == 'p22cv10lcc' else {0, 1, 3})
    mutations = [('columns = 36', 'columns = 32'), ('fuses = 2696', 'fuses = 2695'),
                 ('first_row = 8', 'first_row = 7'), ('config = 2668', 'config = 2664'),
                 ('feedback_fuses = [2666, 2667]', 'feedback_fuses = [2665, 2666]'),
                 ('register = 0 sum = 1 physical = 3', 'register = 0 sum = 2 physical = 3'),
                 ('normal_encoding = 0', 'normal_encoding = 1'),
                 ('data = sum', 'data = polarity(sum)'), ('register = inverted(state.q)', 'register = state.q'),
                 ('power_up = low', 'power_up = high'), ('sources = [1, 11', 'sources = [1, 12'),
                 ('unconnected = [1, 8, 15, 22]', 'unconnected = [1, 8, 15, 23]'),
                 ('fuse = 5848', 'fuse = 5847'), ('first_fuse = 5849', 'first_fuse = 5848')]
    for before, after in mutations:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after, 1))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('invalid model accepted', after))
    env = dict(os.environ, FUSECRAFT_SHARE=str(bindir.parent / 'share/fusecraft'))
    env.pop('LIBCUPL', None)
    count = 0
    with tempfile.TemporaryDirectory(prefix='devpeel-') as tmp:
        root = Path(tmp)
        hardware, archive = root / 'hardware.dl', root / 'archive.dl'
        hardware.write_bytes(devcompile.compile_text(source))
        archive.write_bytes(catalog.pack_library([dict(name=n, image=original[n]) for n in sorted(NAMES)]))
        for name, registered, invert in itertools.product(sorted(NAMES), (False, True), (False, True)):
            h, maps = descriptions[name], []
            for library in (hardware, archive):
                # The archival p20cg10lcc takes DIP numbers only.
                p = ((lambda pin: pin) if (name, library) == ('p20cg10lcc', archive)
                     else h['package'].number)
                work = root / f'{name}-{registered}-{invert}-{library.stem}'
                work.mkdir()
                text = (f'Name test;Device {name};pin {p(1)}=clk;pin {p(2)}=a;pin {p(3)}=en;'
                        f'pin {p(4)}=pre;pin {p(5)}=rst;\n')
                for mc, cell in enumerate(h['cells']):
                    text += (f'pin {p(cell["pin"])}={"!" if mc%2 else ""}q{mc};'
                             f'q{mc}{".d" if registered else ""}={"!" if invert else ""}a;q{mc}.oe=en;')
                    text += f'q{mc}.sp=pre;q{mc}.ar=rst;\n' if registered else '\n'
                (work / 'test.pld').write_text(text)
                exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
                run = subprocess.run([str(exe), '-jaxfm0', '-u', str(library), 'test.pld'],
                                     cwd=work, env=env, capture_output=True, text=True, timeout=30)
                assert run.returncode == 0, (name, run.stdout, run.stderr)
                bits = fuses(work / 'test.jed')
                maps.append(bits)
                if library == hardware:
                    check_plot((work / 'test.doc').read_text(), bits, h)
                count += 1
            assert maps[0] == maps[1], (name, registered, invert)
    print(f'PASS: five PEEL entries, every fuse owned, 14 invalid models, reviewed records, '
          f'{count} native maps and full plots')


if __name__ == '__main__':
    main()
