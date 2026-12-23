#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PLC family coverage, reviewed catalog changes and native fuse plots."""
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
from plc_v8_feedback import corrected_plc_records
from defects import fuses

NAMES = {f'f{size}v8{suffix}' for size in (16, 20) for suffix in ('', 'd', 's')}
# Restrict plot replacement to the reviewed catalog programs. Their GAL
# labels/geometry are replaced by independent PLC geometry checks below.
PLOTS = {
    'f16v8': '7d42ae48346a7166beabe2e26a108e433f324bc09e932cc11be8f2fc32e671b0',
    'f16v8d': 'e5833834df805dabdc46af4c160180050e003eb8b9a43c067c1b6157a34dab37',
    'f16v8s': 'e5833834df805dabdc46af4c160180050e003eb8b9a43c067c1b6157a34dab37',
    'f20v8': '46c31b08329b0b796c5405e23173f2c8f4e2429195791efa5e92cf69d59fbdb9',
    'f20v8d': '1e2b6287964bca738b0afdb3d9490a7319fdc1ddf826bc0e3d96fc7aeda1d84b',
    'f20v8s': '1e2b6287964bca738b0afdb3d9490a7319fdc1ddf826bc0e3d96fc7aeda1d84b',
}


def check_records(actual, original, name):
    a = catalog.records(actual)
    b = catalog.records(corrected_plc_records(original, name))
    # Compatibility fields are checked separately by devdefault. This
    # comparison covers every remaining byte, including inactive operands.
    normalize_compatibility(a, Counter())
    normalize_compatibility(b, Counter())
    assert int.from_bytes(b[3][0][:2], 'little') == (2 if name.startswith('f16') else 3)
    b[3][0][:2] = bytes([1, 0])
    assert b[3][0][9:11] == bytes([0, 8])
    b[3][0][9:11] = bytes(2)  # these PLDs have no PROM data width
    assert b[11] == [bytes(24)]
    b[11] = []
    if name == 'f20v8':
        # The automatic selection body uses the same input-mode selector
        # as its fixed registered view: AC2 selects input, not AC1.
        rows = [p for p in b[6] if p[5] == 7]
        assert len(rows) == 8
        for mc, row in enumerate(rows):
            assert row[10:12] == bytes([1, 1])
            assert struct.unpack_from('<I', row, 12)[0] == 3176 + 2*mc
            struct.pack_into('<I', row, 12, 3177 + 2*mc)
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == PLOTS[name]
    # The generated plot is tested by executing it, including all row and
    # selector addresses. No array, node, routing or initializer is excluded.
    a[8] = b[8] = []
    assert a == b, (name, [s for s in range(13) if a[s] != b[s]])


def main():
    bindir = Path(sys.argv[1]).resolve()
    source = (ROOT / 'devices/families/plc_v8.dev').read_text()
    descriptions = {h['mnemonic']: h for h in model.models(syntax.parse(source))}
    generated = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(source))}
    originals = {e['name']: e['image'] for e in catalog.entries(
        devcompile.compile_directory(ROOT / 'devices', NAMES, hardware=False))}
    assert set(descriptions) == set(generated) == set(originals) == NAMES
    for name, h in descriptions.items():
        check_records(generated[name], originals[name], name)
        assert set(h['fuse_owners']) == set(range(h['fuses']))
        assert h['global_selector'].choices == {'inputs': 0, 'clock_enable': 1}
        assert all(c['cell_mode'].choices == {'bidirectional': 0, 'output': 1, 'input': 2, 'registered': 3}
                   for c in h['cells'])
    mutations = [('columns = 36', 'columns = 32'), ('fuses = 2617', 'fuses = 2616'),
                 ('fuses = [2616]', 'fuses = [2615]'), ('first_row = 9', 'first_row = 8'),
                 ('polarity_fuse = 2593', 'polarity_fuse = 2592'), ('mode_fuse = 2602', 'mode_fuse = 2603'),
                 ('input = 2', 'input = 1'), ('registered = inverted(state.q)', 'registered = state.q'),
                 ('power_up = low', 'power_up = high'), ('clock_enable = 1', 'clock_enable = 0'),
                 ('sources = [2, 19', 'sources = [2, 18'), ('output_enable = registered', 'output_enable = invalid')]
    for before, after in mutations:
        assert before in source
        try:
            devcompile.compile_text(source.replace(before, after, 1))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('invalid PLC model accepted', after))
    env = dict(os.environ, FUSECRAFT_SHARE=str(bindir.parent / 'share/fusecraft'))
    env.pop('LIBCUPL', None)
    with tempfile.TemporaryDirectory(prefix='devplc-') as tmp:
        root = Path(tmp)
        hardware, archive = root / 'hardware.dl', root / 'archive.dl'
        hardware.write_bytes(devcompile.compile_text(source))
        archive.write_bytes(catalog.pack_library([dict(name=n, image=originals[n]) for n in sorted(NAMES)]))
        for name in sorted(NAMES):
            wide = name.startswith('f20')
            last, width, control = (22, 44, 3192) if wide else (19, 36, 2616)
            registered = not name.endswith('s')
            maps = []
            for lib in (hardware, archive):
                work = root / (name + lib.stem)
                work.mkdir()
                text = f'Name test;Device {name};pin 2=a;'
                for mc in range(8):
                    text += f'pin {last-mc}={"!" if mc%2 else ""}q{mc};q{mc}{".d" if registered else ""}=a;'
                (work/'test.pld').write_text(text)
                p = subprocess.run([str(bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')), '-jaxfm0', '-u', str(lib), 'test.pld'],
                                   cwd=work, env=env, capture_output=True, text=True, timeout=30)
                assert p.returncode == 0, (name, p.stdout, p.stderr)
                maps.append(fuses(work/'test.jed'))
                if lib == hardware:
                    doc = (work/'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                    assert list(map(int, re.findall(r'Pin #\s*(\d+)', doc))) == list(range(last, last-8, -1)), doc
                    rows = re.findall(r'^\s*(\d+)\s+([x-]{'+str(width)+r'})\s*$', doc, re.M)
                    assert [int(a) for a, _ in rows] == list(range(0, width*72, width)), doc
                    bits = maps[-1]
                    assert [r for _, r in rows] == [''.join('-' if v else 'x' for v in bits[i:i+width])
                                                  for i in range(0, width*72, width)]
                    match = re.search(r'Controls\s*(\d+)\s+([x-])', doc)
                    assert match and int(match[1]) == control and match[2] == ('-' if bits[control] else 'x'), doc
                    selectors = re.findall(r'(\d+)\s+Pol\s*([x-])\s*(\d+)\s+Mode\s*([x-]{2})', doc)
                    assert [(int(p), int(m)) for p, _, m, _ in selectors] == [
                        (width*72+i, width*72+8+2*i) for i in range(8)], doc
                    for polarity, value, mode, encoding in selectors:
                        assert value == ('-' if bits[int(polarity)] else 'x'), doc
                        assert encoding == ''.join('-' if bit else 'x'
                                                   for bit in bits[int(mode):int(mode)+2]), doc
            assert maps[0] == maps[1], name
    print('PASS: six PLC hardware views, every fuse owned, 12 invalid models, '
          'reviewed records and native maps/plots')


if __name__ == '__main__':
    main()
