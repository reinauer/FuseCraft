#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check shared buffered V8 selectors, latch routes and library admission."""
import copy
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from devdecode_v8 import ROOT, tables, u16, u32
from csim_v8h_jed import blank as hd_blank, product as hd_product, COLUMNS, OUTPUTS, PLCC
from csim_gal_vp8 import geometry, DIP24_TO_LCC
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog, decoder
from devlang.compare import images
from devlang.syntax import Error

FIXED = 4294967295
STALE_HD = {'g16v8hma', 'g16v8hs', 'g16v8hmslcc', 'g16v8hmalcc', 'g16v8hslcc'}


def paired(text):
    models = []
    data = devcompile.compile_text(text, decoder_models=models)
    return data, tables(decoder.generate(models).decode())


def check_geometry(name, description, image, hd, wide):
    mode = ('registered', 'complex', 'simple')[description['mode']]
    lcc = name.endswith('lcc')
    p = lambda pin: (PLCC[pin - 1] if hd else DIP24_TO_LCC[pin]) if lcc else pin
    width, base = (40, 2560) if wide else (32, 2048)
    if hd:
        columns, outputs = [p(n) for n in COLUMNS[mode]], [p(n) for n in OUTPUTS]
        clock, enable, size = p(1), p(10), 2226
    else:
        columns, outputs, clock, enable, size = geometry(20 if wide else 16,
            {'registered': 'ms', 'complex': 'ma', 'simple': 's'}[mode], 'lcc' if lcc else '')
        size = base + 154
    assert description['fuses'] == size
    assert description['mode_select'] == [base + 144, 2, {'registered': 2, 'complex': 3, 'simple': 1}[mode]]
    assert description['complex_always'] == (not hd)
    assert description['clock'] == clock and description['enable'] == enable
    parts = catalog.records(image)
    for i, cell in enumerate(description['cells']):
        assert cell[0] == outputs[i]
        assert cell[1:4] == [[base + i, 1, 1], [base + 72 + i, 1, 0], [base + 72 + i, 1, 0]]
        assert cell[4:7] == [[8 * i * width, 8, width], [(8 * i + 1) * width, 7, width], [8 * i * width, 1, width]]
        assert cell[9] == ([2218 + i, 1, 1] if hd else [FIXED, 0, 1])
        assert cell[10] == [2210 + i if hd else base + 146 + i, 1, 1]
        assert cell[11] == (not hd and i in (3, 4))
        assert any(n[4] == 14 and u32(n, 10) == cell[10][0] and n[27] == 1 for n in parts[7])
    for i, route in enumerate(description['routes']):
        assert route[:3] == [columns[i], 2 * i, 2 * i + 1]
        reference = PLCC.index(route[0]) + 1 if lcc and hd else route[0]
        expected = ([2194 + reference - 2, 1, 1] if 2 <= reference <= 9 else
                    [2202 + (2 * i - 2) // 4, 1, 1]) if hd else [FIXED, 0, 0]
        assert route[3:] == [expected, p(4) if hd else 0, int(hd)]
        if hd:
            rows = [r for r in parts[6] if u16(r, 2) == route[0] and r[4] == 24]
            assert len(rows) == 1 and u32(rows[0], 12) == expected[0] and rows[0][10:12] == b'\0\1'


def main():
    bindir = Path(sys.argv[1]).resolve()
    default = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(default.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devdecode-buffered-') as temp:
        root = Path(temp)

        def run(tool, arguments, code=0):
            nonlocal checks
            result = subprocess.run([str(bindir / (tool + ('.exe' if os.name == 'nt' else ''))),
                                     *map(str, arguments)], cwd=root, env=env,
                                    text=True, capture_output=True, timeout=60)
            checks += 1
            assert result.returncode == code, (tool, arguments, result.returncode, result.stdout, result.stderr)
            return result.stdout + result.stderr

        def write_map(bits, pins):
            (root / 'test.jed').write_text(f'\x02*QF{len(bits)}*QP{pins}*F0*L0 '+''.join(map(str, bits))+'*\x030000\n')

        def consumers(lib, name, rejected=False):
            result = run('csim', ['-fl', '-u', lib, name, 'test'], int(rejected))
            if rejected:
                assert 'does not match generated V8 model' in result
            result = run('jedcompare', ['--sequential', '-u', lib, '-d', name, 'test.jed', 'test.jed'], 2 if rejected else 0)
            if rejected:
                assert 'does not match generated V8 model' in result

        for family in ('gal16vp8', 'gal20vp8', 'palce16v8hd'):
            hd, wide = family == 'palce16v8hd', family == 'gal20vp8'
            source = (ROOT / 'devices/families' / (family + '.dev')).read_text()
            data, descriptions = paired(source)
            entries = images(data)
            library = root / (family + '.dl'); library.write_bytes(data)
            archive = root / (family + '-archive.dl')
            archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', list(entries), hardware=False))
            assert len(descriptions) == (3 if family == 'gal16vp8' else 6)
            for name, description in descriptions.items():
                check_geometry(name, description, entries[name], hd, wide)
                lcc = name.endswith('lcc')
                p = lambda pin: (PLCC[pin - 1] if hd else DIP24_TO_LCC[pin]) if lcc else pin
                mode = ('registered', 'complex', 'simple')[description['mode']]
                if hd:
                    bits = hd_blank(mode)
                    hd_product(bits, int(mode != 'simple'), mode, 2)
                    if mode != 'simple': hd_product(bits, 0, mode)
                    inp, output = p(2), p(23)
                else:
                    width, base = (40, 2560) if wide else (32, 2048)
                    bits = [0] * base + [1] * (description['fuses'] - base)
                    bits[base + 144:base + 146] = {'registered': [0, 1], 'complex': [1, 1], 'simple': [1, 0]}[mode]
                    bits[base + 72:base + 80] = [int(mode != 'simple')] * 8
                    inp, output = p(2), p(22 if wide else 19)
                    row = int(mode != 'simple')
                    bits[row * width:(row + 1) * width] = [1] * width
                    bits[row * width + 4] = 0
                    if mode != 'simple': bits[:width] = [1] * width
                write_map(bits, description['pins'])
                (root / 'test.si').write_text(f'ORDER:P{inp},P{output};\nVECTORS:\n0L\n1H\n0L\n')
                for lib in (library, default, archive):
                    consumers(lib, name, lib == archive and name in STALE_HD)
                renamed = root / 'renamed.dl'
                renamed.write_bytes(catalog.pack_library([dict(name='myv8', image=entries[name])]))
                consumers(renamed, 'myv8')
                # Inactive annotations remain compatible; live control fields
                # and incomplete relationships must not pass admission.
                parts = catalog.records(entries[name])
                annotated = copy.deepcopy(parts)
                annotated[3][0][0] = 9
                annotated[7][0][26] = 7
                metadata = root / 'metadata.dl'
                metadata.write_bytes(catalog.pack_library([dict(name=name, image=binary.image(annotated))]))
                consumers(metadata, name)
                mutations = []
                changed = copy.deepcopy(parts)
                route = next(r for r in changed[6] if r[7] != r[8]); route[7] ^= 2
                mutations.append(changed)
                changed = copy.deepcopy(parts)
                buffer = next(n for n in changed[7] if n[4] == 14 and n[27] == 1)
                struct.pack_into('<I', buffer, 10, u32(buffer, 10) + 1)
                mutations.append(changed)
                if hd:
                    changed = copy.deepcopy(parts)
                    latch = next(r for r in changed[6] if r[4] == 24)
                    struct.pack_into('<I', latch, 12, u32(latch, 12) + 1)
                    mutations.append(changed)
                    changed = copy.deepcopy(parts)
                    changed[10].pop()  # A single missing gate endpoint is live.
                    mutations.append(changed)
                if name == 'g20vp8ms':
                    changed = catalog.records(next(e['image'] for e in catalog.entries(archive.read_bytes()) if e['name'] == name))
                    changed[10][0][7] += 1  # The archival shift must be uniform.
                    mutations.append(changed)
                for changed in mutations:
                    mutant = root / 'mutant.dl'
                    mutant.write_bytes(catalog.pack_library([dict(name=name, image=binary.image(changed))]))
                    consumers(mutant, name, True)
            if hd:
                # Moving the physical gate through a valid package map changes
                # every generated latch gate and the native connection source.
                old = 'physical = [2, 3, 4, 5, 6, 7'
                new = 'physical = [2, 3, 4, 6, 5, 7'
                assert old in source
                changed_data, changed_tables = paired(source.replace(old, new))
                changed_images = images(changed_data)
                for name, description in descriptions.items():
                    changed = changed_tables[name]
                    if name.endswith('lcc'):
                        assert all(r[4] == 6 for r in changed['routes'])
                        assert all(r[4] == 5 for r in description['routes'])
                        assert changed['binding'] != description['binding']
                        links = catalog.records(changed_images[name])[10]
                        assert any(u16(r, 2) == 6 and u16(r, 5) == 29 for r in links)
                    else:
                        assert changed == description
            invalid = source.replace('transparent = high', 'transparent = low', 1) if hd else source.replace('complex = always_combinational', 'complex = cell_mode', 1)
            try:
                paired(invalid)
            except Error:
                checks += 1
            else:
                raise AssertionError('invalid hardware behavior accepted')
    print(f'PASS: {checks} buffered V8 decoder checks')


if __name__ == '__main__':
    main()
