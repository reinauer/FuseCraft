#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""GAL20XV10 hardware ownership, reviewed records and complete fuse plots."""
from collections import Counter
import hashlib
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import catalog, model, syntax
from devlang.compare import normalize_compatibility
from defects import fuses

NAMES = {f'g20xv10{mode}{package}' for mode in ('', 'i', 'f') for package in ('', 'lcc')}
PLOTS = {'automatic': hashlib.sha256(b'').hexdigest(),
         'dip': '6750e564ccf3094421c36f79305f4816a983059ce2aaf53ff5c6b02d8c135e54',
         'plcc': 'a41bc56dd0673e3ba66b9d78f2699e5e6827bddb5984b531296c925d25eb1246'}


def check_records(actual, original, description):
    a, b = map(catalog.records, (actual, original))
    normalize_compatibility(a, Counter())
    normalize_compatibility(b, Counter())
    assert b[3][0][:2] == bytes([3, 0]) and b[3][0][9:11] == bytes([0, 10])
    assert b[3][0][47] == 0
    b[3][0][:2], b[3][0][9:11], b[3][0][47] = bytes([1, 0]), bytes(2), 2
    assert b[11] == [bytes(24)]
    b[11] = []
    profile = ('automatic' if description['mode'] == 'automatic' else
               'dip' if description['package'].pins == 24 else 'plcc')
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == PLOTS[profile]
    a[8] = b[8] = []  # each generated fuse value is verified below
    assert a == b, (description['mnemonic'], [i for i in range(13) if a[i] != b[i]])


def check_plot(text, bits, h):
    plot = text.split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
    rendered = lambda data: ''.join('-' if bit else 'x' for bit in data)
    rows = re.findall(r'^\s*(\d+)\s+([x-]{40})\s*$', plot, re.M)
    assert [(int(a), b) for a, b in rows] == [(i, rendered(bits[i:i+40])) for i in range(0, 1600, 40)]
    configs = re.findall(r'Pin #\s*(\d+)\s+(\d+)\s+XOR\s*([x-])\s+(\d+)\s+AC0\s*([x-])\s+(\d+)\s+AC1\s*([x-])', plot)
    assert len(configs) == 10, plot
    for i, row in enumerate(configs):
        pin, xor, x, ac0, a, ac1, b = row
        assert int(pin) == h['package'].number(23-i)
        assert tuple(map(int, (xor, ac0, ac1))) == (1600+i, 1610+i, 1620+i)
        assert (x, a, b) == tuple(rendered([bits[p+i]]) for p in (1600, 1610, 1620))
    for label, first, count in [('SYN', 1630, 1), ('User', 1631, 40)]:
        found = re.search(label + r'\s*(\d+)\s+([x-]+)', plot)
        assert found and int(found[1]) == first and found[2] == rendered(bits[first:first+count]), plot


def main():
    bindir = Path(sys.argv[1]).resolve()
    source = (ROOT / 'devices/families/gal20x.dev').read_text()
    descriptions = {h['mnemonic']: h for h in model.models(syntax.parse(source))}
    generated = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(source))}
    original = {e['name']: e['image'] for e in catalog.entries(
        devcompile.compile_directory(ROOT / 'devices', NAMES, hardware=False))}
    assert set(descriptions) == set(generated) == set(original) == NAMES
    for name, h in descriptions.items():
        check_records(generated[name], original[name], h)
        assert set(h['fuse_owners']) == set(range(1671))
        for i, cell in enumerate(h['cells']):
            routing = cell['feedback']
            local = routing.sources['feedback']
            assert routing.selector.choices == dict(feedback=0, input=1)
            assert local.selector == cell['output_type']
            assert local.sources == dict(registered=syntax.symbol('inverted(state.q)'),
                                         combinational=syntax.symbol(f'pin_level({23-i})'))
            expected = (syntax.symbol('device.global_clock') if i == 0 else
                        syntax.symbol('device.global_disable') if i == 9 else local)
            assert routing.sources['input'] == expected
    mutations = [('columns = 40', 'columns = 36'), ('fuses = 1671', 'fuses = 1670'),
                 ('row = 4', 'row = 3'), ('1600 + index', '1601 + index'),
                 ('fuses = [1630]', 'fuses = [1629]'), ('feedback = 0 input = 1', 'feedback = 1 input = 0'),
                 ('rows(logic, row + 2, 2)', 'rows(logic, row + 2, 1)'),
                 ('split_xor = xor(left, right)', 'split_xor = xor(left, sum)'),
                 ('data = selected_data', 'data = sum'), ('registered = inverted(state.q)', 'registered = state.q'),
                 ('input_source = device.global_clock', 'input_source = cell_feedback'),
                 ('power_up = low', 'power_up = high'), ('first_fuse = 1631', 'first_fuse = 1630'),
                 ('unconnected = [1, 8, 15, 22]', 'unconnected = [1, 8, 15, 23]')]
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
    with tempfile.TemporaryDirectory(prefix='devgal20x-') as tmp:
        root = Path(tmp)
        hardware, archive = root / 'hardware.dl', root / 'archive.dl'
        hardware.write_bytes(devcompile.compile_text(source))
        archive.write_bytes(catalog.pack_library([dict(name=n, image=original[n]) for n in sorted(NAMES)]))
        for name, registered, xor in itertools.product(sorted(NAMES), (False, True), (False, True)):
            h, maps = descriptions[name], []
            p = h['package'].number
            for library in (hardware, archive):
                work = root / f'{name}-{registered}-{xor}-{library.stem}'
                work.mkdir()
                text = (f'Name test;Device {name};pin {p(1)}=clk;pin {p(2)}=a;pin {p(3)}=b;'
                        f'pin {p(5)}=en;pin {p(13)}=disable;\n')
                for i in range(10):
                    text += (f'pin {p(23-i)}={"!" if i%2 else ""}q{i};'
                             f'q{i}{".d" if registered else ""}={"a$b" if xor else "a"};'
                             f'q{i}.{"oemux=disable" if xor else "oe=en"};\n')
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
            assert maps[0] == maps[1], (name, registered, xor)
    print(f'PASS: six GAL20XV10 views, every fuse owned, 14 invalid models, reviewed records, '
          f'{checks} native maps and full plots')


if __name__ == '__main__':
    main()
