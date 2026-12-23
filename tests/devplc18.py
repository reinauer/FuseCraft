#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PLC18 family resources, reviewed records, native maps and full plots."""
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

NAMES = {'f18v8z', 'f18v8zd', 'f18v8zs'}
PLOTS = {
    'f18v8z': 'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855',
    'f18v8zd': '2d559cd49b99e372af394f13dc27b8cf1fcc99a9bd6d0fdb771204cae3f91688',
    'f18v8zs': 'e5833834df805dabdc46af4c160180050e003eb8b9a43c067c1b6157a34dab37',
}


def check_records(actual, original, name):
    a, b = map(catalog.records, (actual, original))
    normalize_compatibility(a, Counter())
    normalize_compatibility(b, Counter())
    assert b[3][0][:2] == bytes([7, 0]) and b[3][0][9:11] == bytes([0, 8])
    b[3][0][:2], b[3][0][9:11] = bytes([1, 0]), bytes(2)
    assert (b[3][0][47], b[3][0][49]) == ((2, 1) if name.endswith('d') else (0, 0))
    b[3][0][47], b[3][0][49] = 2, 1
    for n in b[7]:
        if n[4] == 2:
            assert n[34] == (2 if name == 'f18v8z' else 0)
            n[34] = 2  # same bounded correction as the native reader
            if name.endswith('s'):
                pin = struct.unpack_from('<H', n, 2)[0]
                expected = 2603 if pin == 18 else 2600 + 2*(19-pin)
                assert struct.unpack_from('<I', n, 10)[0] == expected and n[27] == 1
                # Combinational-only initialization already clears AC1; no
                # mode in this compiler view can set it. Omit redundant writes.
                struct.pack_into('<I', n, 10, 0)
                n[27] = 0
    assert b[11] == [bytes(24)]
    b[11] = []
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == PLOTS[name]
    a[8] = b[8] = []  # every generated plot bit is checked below
    assert a == b, (name, [s for s in range(13) if a[s] != b[s]])


def check_plot(text, bits):
    plot = text.split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
    rendered = lambda data: ''.join('-' if bit else 'x' for bit in data)
    assert list(map(int, re.findall(r'Pin #\s*(\d+)', plot))) == list(range(19, 11, -1))
    rows = re.findall(r'^\s*(\d+)\s+([x-]{36})\s*$', plot, re.M)
    assert [(int(a), b) for a, b in rows] == [(i, rendered(bits[i:i+36])) for i in range(0, 2592, 36)]
    for label, first, count in [('Config', 2616, 1), ('SP', 2617, 36), ('AR', 2653, 36)]:
        found = re.search(label + r'\s*(\d+)\s+([x-]+)', plot)
        assert found and int(found[1]) == first and found[2] == rendered(bits[first:first+count]), plot
    selectors = re.findall(r'(\d+)\s+Pol\s*([x-])\s*(\d+)\s+Mode\s*([x-]{2})', plot)
    assert len(selectors) == 8
    for i, (polarity, value, mode, encoding) in enumerate(selectors):
        assert (int(polarity), int(mode)) == (2592+i, 2600+2*i)
        assert value == rendered(bits[2592+i:2593+i])
        assert encoding == rendered(bits[2600+2*i:2602+2*i])


def main():
    bindir = Path(sys.argv[1]).resolve()
    source = (ROOT / 'devices/families/plc18.dev').read_text()
    descriptions = {h['mnemonic']: h for h in model.models(syntax.parse(source))}
    generated = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(source))}
    original = {e['name']: e['image'] for e in catalog.entries(
        devcompile.compile_directory(ROOT / 'devices', NAMES, hardware=False))}
    assert set(descriptions) == set(generated) == set(original) == NAMES
    for name, description in descriptions.items():
        check_records(generated[name], original[name], name)
        assert set(description['fuse_owners']) == set(range(2689))
        assert all(c['cell_mode'].choices == dict(bidirectional=0, output=1, input=2, registered=3)
                   for c in description['cells'])
    mutations = [('columns = 36', 'columns = 32'), ('fuses = 2689', 'fuses = 2688'),
                 ('first_fuse = 2617', 'first_fuse = 2616'), ('first_row = 9', 'first_row = 8'),
                 ('polarity_fuse = 2593', 'polarity_fuse = 2592'),
                 ('mode_fuse = 2602', 'mode_fuse = 2603'), ('input = 2', 'input = 1'),
                 ('registered = state.q', 'registered = inverted(state.q)'),
                 ('power_up = low', 'power_up = high'), ('clock_enable = 1', 'clock_enable = 0'),
                 ('sources = [2, 19', 'sources = [2, 18'),
                 ('asynchronous_reset = product(controls, 1)', 'asynchronous_reset = product(controls, 0)')]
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
    with tempfile.TemporaryDirectory(prefix='devplc18-') as tmp:
        root = Path(tmp)
        hardware, archive = root / 'hardware.dl', root / 'archive.dl'
        hardware.write_bytes(devcompile.compile_text(source))
        archive.write_bytes(catalog.pack_library([dict(name=n, image=original[n]) for n in sorted(NAMES)]))
        for name, registered, invert in itertools.product(sorted(NAMES), (False, True), (False, True)):
            if registered and name.endswith('s'):
                continue
            maps = []
            for library in (hardware, archive):
                work = root / f'{name}-{registered}-{invert}-{library.stem}'
                work.mkdir()
                text = f'Name test;Device {name};pin 2=a;pin 3=en;pin 4=pre;pin 5=rst;'
                for mc in range(8):
                    text += (f'pin {19-mc}={"!" if mc%2 else ""}q{mc};'
                             f'q{mc}{".d" if registered else ""}={"!" if invert else ""}a;')
                    text += f'q{mc}.sp=pre;q{mc}.ar=rst;\n' if registered else f'q{mc}.oe=en;\n'
                (work / 'test.pld').write_text(text)
                exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
                run = subprocess.run([str(exe), '-jaxfm0', '-u', str(library), 'test.pld'],
                                     cwd=work, env=env, capture_output=True, text=True, timeout=30)
                assert run.returncode == 0, (name, run.stdout, run.stderr)
                bits = fuses(work / 'test.jed')
                maps.append(bits)
                if library == hardware:
                    check_plot((work / 'test.doc').read_text(), bits)
                count += 1
            assert maps[0] == maps[1], (name, registered, invert)
    print(f'PASS: three PLC18 views, every fuse owned, 12 invalid models, reviewed records, '
          f'{count} native maps and full plots')


if __name__ == '__main__':
    main()
