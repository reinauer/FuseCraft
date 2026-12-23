#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check ISP V8 generated coordinates and structural decoder admission."""
import copy
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from devdecode_v8 import ROOT, tables, physical, fixed_mode, u16, u32
from devlang import binary, catalog
from devlang.compare import images
import devcompile


def main():
    bindir = Path(sys.argv[1]).resolve()
    default = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(default.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    source = ROOT / 'devices/families/gal16z8.dev'
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devdecode-isp-') as tmp:
        root = Path(tmp)

        def run(args, cwd=root, code=0):
            nonlocal checks
            p = subprocess.run(list(map(str, args)), cwd=cwd, env=env,
                               capture_output=True, text=True, timeout=60)
            checks += 1
            assert p.returncode == code, (args, p.returncode, p.stdout, p.stderr)
            return p.stdout + p.stderr

        def native(tool, args, cwd, code=0):
            return run([bindir / (tool + ('.exe' if os.name == 'nt' else '')), *args], cwd, code)

        def generate(path, label, selected=()):
            dl, c = root / (label + '.dl'), root / (label + '.c')
            run([sys.executable, ROOT / 'tools/devcompile.py', path,
                 '-o', dl, '--decoder-output', c,
                 *[arg for name in selected for arg in ('--device', name)]])
            return dl, tables(c.read_text())

        library, decoded = generate(source, 'canonical')
        entries = {e['name']: e for e in catalog.entries(library.read_bytes())}
        assert len(entries) == 8 and len(decoded) == 6
        routes = {
            'registered': [3, 22, 4, 21, 5, 20, 6, 19, 7, 18, 8, 17, 9, 16, 10, 15],
            'complex': [3, 1, 4, 21, 5, 20, 6, 19, 7, 18, 8, 17, 9, 16, 10, 13],
            'simple': [3, 1, 4, 22, 5, 21, 6, 20, 7, 17, 8, 16, 9, 15, 10, 13],
        }
        for name, d in decoded.items():
            p = lambda pin: physical(name, pin)
            mode = fixed_mode(name)
            assert d['fuses'] == 2195
            assert d['pins'] == (28 if name.endswith('lcc') else 24)
            assert d['mode_select'] == [2192, 2, dict(registered=2, complex=3, simple=1)[mode]]
            assert d['product_enable'] == [2128, 1, 1]
            assert (d['clock'], d['enable'], d['enable_active']) == (p(1), p(13), 0)
            assert d['power'] == [[4294967295, 0, 0], 0, 0, 0]
            assert d['routes'] == [[p(pin), i * 2, i * 2 + 1, [4294967295, 0, 0], 0, 0]
                                   for i, pin in enumerate(routes[mode])]
            for i, cell in enumerate(d['cells']):
                assert cell == [p(22-i), [2048+i, 1, 1], [2120+i, 1, 0], [2120+i, 1, 0],
                                [256*i, 8, 32], [256*i+32, 7, 32], [256*i, 1, 32],
                                1, 1, [4294967295, 0, 1], [4294967295, 0, 0], 0]
        selected = ['g16z8lcc', 'g16z8mslcc', 'g16z8malcc', 'g16z8slcc']
        selected_dl, selected_c = generate(ROOT / 'devices', 'selected', selected)
        assert images(selected_dl.read_bytes()).keys() == set(selected)
        assert selected_c == {n: decoded[n] for n in selected[1:]}

        # TC selects programming behavior only. Its initialization changes
        # the DL, while the functional decoder is identical in both cases.
        held = root / 'held.dev'
        held.write_text(source.read_text().replace('selection = release', 'selection = hold'))
        held_dl, held_c = generate(held, 'held')
        assert held_c == decoded and held_dl.read_bytes() != library.read_bytes()

        # Package changes must reach both artifacts, not just their names.
        remapped = root / 'remapped.dev'
        remapped.write_text(source.read_text().replace(
            'physical = [2..7, 9..14, 16..21, 23..28]',
            'physical = [2..7, 9..14, 16..21, 23, 24, 26, 25, 27, 28]'))
        remapped_dl, remapped_c = generate(remapped, 'remapped')
        remapped_images = images(remapped_dl.read_bytes())
        for name, d in decoded.items():
            expected = copy.deepcopy(d)
            if name.endswith('lcc'):
                for cell in expected['cells']:
                    cell[0] = {25: 26, 26: 25}.get(cell[0], cell[0])
                for route in expected['routes']:
                    route[0] = {25: 26, 26: 25}.get(route[0], route[0])
                expected['binding'] = remapped_c[name]['binding']
                assert expected['binding'] != d['binding']
                nodes = catalog.records(remapped_images[name])[7]
                assert any(u16(n, 2) == 25 and n[4] == 14 and u32(n, 10) in (0, 32)
                           for n in nodes)
            assert remapped_c[name] == expected

        archive = root / 'archive.dl'
        archive.write_bytes(devcompile.compile_directory(ROOT / 'devices', sorted(entries), hardware=False))
        for name in decoded:
            target = root / name
            target.mkdir()
            p = lambda pin: physical(name, pin)
            body = f'Name test; Device {name}; Pin {p(3)}=a; Pin {p(22)}=q; '
            mode = fixed_mode(name)
            if mode == 'registered':
                body += f'Pin {p(1)}=clk; Pin {p(13)}=disable; q.d=a;'
                order, rows = [1, 3, 13, 22], ['C00L', 'C10H', 'C11Z', 'C00L']
            elif mode == 'complex':
                body += f'Pin {p(7)}=enable; q=a; q.oe=enable;'
                order, rows = [3, 7, 22], ['01L', '11H', '10Z', '00Z']
            else:
                body += 'q=a;'
                order, rows = [3, 22], ['0L', '1H', '0L']
            (target / 'test.pld').write_text(body)
            native('cupl', ['-jm0', '-u', library, 'test.pld'], target)
            (target / 'test.pld').unlink()
            (target / 'test.si').write_text('ORDER:' + ','.join(f'P{p(n)}' for n in order)
                                           + ';\nVECTORS:\n' + '\n'.join(rows) + '\n')
            for lib in (library, default, archive):
                native('csim', ['-fl', '-u', lib, name, 'test'], target)
                assert 'Equivalent:' in native('jedcompare', ['--sequential', '-u', lib,
                    '-d', name, 'test.jed', 'test.jed'], target)
            parts = catalog.records(entries[name]['image'])
            metadata = copy.deepcopy(parts)
            metadata[3][0][0] ^= 1
            for pin in metadata[6]:
                pin[9] ^= 0x5a
            for node in metadata[7]:
                node[26] ^= 0x5a
            custom = target / 'custom.dl'
            custom.write_bytes(catalog.pack_library([dict(entries[name], image=binary.image(metadata))]))
            native('csim', ['-fl', '-u', custom, name, 'test'], target)
            for kind in ('column', 'product', 'selector'):
                changed = copy.deepcopy(parts)
                if kind == 'column':
                    pin = next(r for r in changed[6] if u16(r, 2) == p(3))
                    pin[7], pin[8] = pin[8], pin[7]
                elif kind == 'product':
                    node = next(r for r in changed[7] if r[4] == 14 and r[27] == 32)
                    struct.pack_into('<I', node, 10, u32(node, 10) + 32)
                else:
                    node = next(r for r in changed[7] if r[4] != 14 and u16(r, 2) == p(22) and r[27])
                    node[7] ^= 1
                custom.write_bytes(catalog.pack_library([dict(entries[name], image=binary.image(changed))]))
                error = 'device library does not match generated V8 model'
                assert error in native('csim', ['-fl', '-u', custom, name, 'test'], target, 1)
                assert error in native('jedcompare', ['--sequential', '-u', custom, '-d', name,
                                                    'test.jed', 'test.jed'], target, 2)
    print(f'PASS: {checks} shared ISP V8 generation and decoder checks')


if __name__ == '__main__':
    main()
