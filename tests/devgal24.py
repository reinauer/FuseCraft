#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""GAL24V10 qualified modes, strict archival deltas and full fuse plots."""
from collections import Counter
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
from devlang import catalog, model, syntax
from devlang.compare import normalize_compatibility
from defects import fuses

NAMES = {'g24v10', 'g24v10s', 'g24v10ma', 'g24v10ms'}
PLOTS = {
    'g24v10': 'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855',
    'g24v10ma': '58d62f0bdb68183e7ccae67fdea9a7da1157c50050572dfcdaa62f07336ade7a',
    'g24v10ms': '00d255471df52ffb92443f02667fcb37ae7ebdf07ac1a62cb4446da0f058f880',
    'g24v10s': '8d82959874c6139643ebc01ce6d88da92ab40e995676f5916db5aa9d77974ce5',
}


def check_records(actual, original, name):
    a, b = map(catalog.records, (actual, original))
    normalize_compatibility(a, Counter())
    normalize_compatibility(b, Counter())
    assert b[3][0][:2] == bytes([2, 0]) and b[3][0][9:11] == bytes([0, 10])
    b[3][0][:2], b[3][0][9:11] = bytes([1, 0]), bytes(2)
    if name == 'g24v10':
        assert struct.unpack_from('<I', b[3][0], 21)[0] == 3492
        struct.pack_into('<I', b[3][0], 21, 3942)
    if name == 'g24v10ms':
        changes = Counter()
        for row in b[7]:
            number, pin = struct.unpack_from('<HH', row)
            first = struct.unpack_from('<I', row, 10)[0]
            count = struct.unpack_from('<H', row, 31)[0]
            if row[4] != 14:
                continue
            if number == 20 and pin == 19 and first == 2452:
                struct.pack_into('<I', row, 10, 2352)
                changes['start'] += 1
            if number == 19 and pin == 19 and first == 2304 and count == 8:
                struct.pack_into('<H', row, 31, 1)
                changes['oe'] += 1
            elif number in (20, 23, 26, 29) and 16 <= pin <= 19 and count == 8:
                struct.pack_into('<H', row, 31, 7)
                changes['terms'] += 1
        assert changes == dict(start=1, oe=1, terms=4)
        broken = struct.pack('<IIB', 2640, 2703, 1)
        assert b[9].count(broken) == 1
        b[9].remove(broken)
        changed = 0
        for row in b[10]:
            if struct.unpack_from('<HH', row) == (1, 26) and row[5] == 1 and struct.unpack_from('<H', row, 7)[0] == 1:
                struct.pack_into('<H', row, 0, 3)
                changed += 1
        assert changed == 1
    assert b[11] == [bytes(24)]
    b[11] = []
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == PLOTS[name]
    a[8] = b[8] = []
    assert a == b, (name, [i for i in range(13) if a[i] != b[i]])


def check_plot(text, bits, h):
    plot = text.split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
    rendered = lambda data: ''.join('-' if bit else 'x' for bit in data)
    rows = re.findall(r'^\s*(\d+)\s+([x-]{48})\s*$', plot, re.M)
    assert [(int(a), b) for a, b in rows] == [(i, rendered(bits[i:i+48])) for i in range(0, 3840, 48)]
    configs = re.findall(r'Pin #\s*(\d+)\s+(\d+)\s+XOR\s*([x-])\s+(\d+)\s+AC1\s*([x-])', plot)
    assert len(configs) == 10, plot
    for i, (pin, xor, x, ac1, a) in enumerate(configs):
        assert int(pin) == h['cells'][i]['pin']
        assert (int(xor), int(ac1)) == (3840+i, 3850+i)
        assert (x, a) == tuple(rendered([bits[p+i]]) for p in (3840, 3850))
    for label, first, count in [('SYN', 3860, 1), ('AC0', 3861, 1), ('User', 3862, 80)]:
        found = re.search(label + r'\s*(\d+)\s+([x-]+)', plot)
        assert found and int(found[1]) == first and found[2] == rendered(bits[first:first+count]), plot


def main():
    bindir = Path(sys.argv[1]).resolve()
    source = (ROOT / 'devices/families/gal24.dev').read_text()
    descriptions = {h['mnemonic']: h for h in model.models(syntax.parse(source))}
    generated = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(source))}
    original = {e['name']: e['image'] for e in catalog.entries(
        devcompile.compile_directory(ROOT / 'devices', NAMES, hardware=False))}
    assert set(descriptions) == set(generated) == set(original) == NAMES
    for name, h in descriptions.items():
        check_records(generated[name], original[name], name)
        assert set(h['fuse_owners']) == set(range(3942))
        for cell in h['cells']:
            fb = cell['feedback'].sources
            assert fb['complex'] == fb['simple'] == syntax.symbol(f'pin_level({cell["pin"]})')
            assert fb['registered'].sources['registered'] == syntax.symbol('inverted(state.q)')
            assert fb['registered'].sources['combinational'] == fb['complex']
    mutations = [('columns = 48', 'columns = 46'), ('fuses = 3942', 'fuses = 3941'),
                 ('row = 8', 'row = 7'), ('3840 + index', '3841 + index'),
                 ('fuses = [3860, 3861]', 'fuses = [3859, 3861]'), ('simple = 1', 'simple = 0'),
                 ('rows(logic, row + 1, 7)', 'rows(logic, row + 1, 8)'),
                 ('registered = [2, 28', 'registered = [2, 27'),
                 ('data = xor(registered, polarity)', 'data = registered'),
                 ('registered = inverted(state.q)', 'registered = state.q'),
                 ('power_up = low', 'power_up = high'), ('first_fuse = 3862', 'first_fuse = 3861')]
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
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devgal24-') as tmp:
        root = Path(tmp)
        hardware, archive = root / 'hardware.dl', root / 'archive.dl'
        hardware.write_bytes(devcompile.compile_text(source))
        archive.write_bytes(catalog.pack_library([dict(name=n, image=original[n]) for n in sorted(NAMES)]))
        for name in sorted(NAMES):
            h = descriptions[name]
            for registered in (False, True) if h['mode'] in ('automatic', 'registered') else (False,):
                for invert in (False, True):
                    maps = []
                    for library in (hardware, archive):
                        work = root / f'{name}-{registered}-{invert}-{library.stem}'
                        work.mkdir()
                        text = f'Name test;Device {name};pin 1=clk;pin 2=a;pin 4=en;pin 15=disable;\n'
                        for i, cell in enumerate(h['cells']):
                            text += (f'pin {cell["pin"]}={"!" if i%2 else ""}q{i};'
                                     f'q{i}{".d" if registered else ""}={"!" if invert else ""}a;')
                            text += f'q{i}.oe=en;\n' if not registered and h['mode'] != 'simple' else '\n'
                        (work / 'test.pld').write_text(text)
                        exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
                        run = subprocess.run([str(exe), '-jaxfm1', '-u', str(library), 'test.pld'],
                                             cwd=work, env=env, capture_output=True, text=True, timeout=30)
                        assert run.returncode == 0, (name, run.stdout, run.stderr)
                        bits = fuses(work / 'test.jed')
                        maps.append(bits)
                        if library == hardware:
                            check_plot((work / 'test.doc').read_text(), bits, h)
                        checks += 1
                    assert maps[0] == maps[1], (name, registered, invert)
    print(f'PASS: four GAL24V10 views, every fuse owned, 12 invalid models, reviewed records, '
          f'{checks} native maps and full plots')


if __name__ == '__main__':
    main()
