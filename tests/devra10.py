#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit RA10 hardware records, controls, package maps and native fuse plots."""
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
from devlang.compare import canonical, images, u16
from csim_ra10_bypass import PACKAGES
from defects import fuses

PLOTS = {
    'p20ra10': '17552b4b3bbf9bd4db811173aa335837eb64c5a539e61933db2c6d0add0b0cf2',
    'p20ra10lcc': '7456b761ef17319c2196879077a5a5311ec534340bb11eaae6295a77430ce5ca',
    'p20ra10slcc': 'e49769af9c431421431ef8699fce624e1ca3a70871a7686ca7511fd515ddfa92',
    'p20ra10mlcc': '349c7760a04a9d918c7e68badd21e0ca88f4fa65ede87872941b3d92dd34856b',
    'g20ra10': '17552b4b3bbf9bd4db811173aa335837eb64c5a539e61933db2c6d0add0b0cf2',
    'g20ra10lcc': '8309d42cb8c3db4a66bd2ff615099a6284c94aec953bb4549078c64925bb56bc',
}


def audit(actual, original, name):
    a, _ = canonical(actual, repairs=False, family='ra10')
    b, _ = canonical(original, repairs=False, family='ra10')
    assert u16(b[3][0], 0) == (15 if name.startswith('p') else 2 if name.endswith('lcc') else 3)
    struct.pack_into('<H', b[3][0], 0, 1)
    assert u16(b[3][0], 37) == 140
    struct.pack_into('<H', b[3][0], 37, 80)
    if name.startswith('p'):
        assert b[3][0][49] == 0
        b[3][0][49] = 1
    if name.startswith('g') or name == 'p20ra10slcc':
        assert u16(b[3][0], 39) == 52
        struct.pack_into('<H', b[3][0], 39, 51)
    if name == 'p20ra10slcc':
        assert b[3][0][2] == 14 and u16(b[3][0], 41) == 24
        b[3][0][2] = 15
        struct.pack_into('<H', b[3][0], 41, 29)
        for i in range(10):
            row = b[6][1 + 3 * i]
            assert row[5] == 12 and u16(row, 2) == PACKAGES[name][i + 2]
            row[5] = 22
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == PLOTS[name]
    a[8] = b[8] = []
    assert a == b, (name, [i for i, (x, y) in enumerate(zip(a, b)) if x != y])


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    text = (ROOT / 'devices/families/ra10.dev').read_text()
    models = {h['mnemonic']: h for h in model.models(syntax.parse(text))}
    data = devcompile.compile_text(text)
    new, default = images(data), images(library.read_bytes())
    archive_data = devcompile.compile_directory(ROOT / 'devices', PACKAGES, hardware=False)
    old = images(archive_data)
    assert set(models) == set(new) == set(PACKAGES)
    for name, h in models.items():
        assert h['package'].physical == PACKAGES[name][1:]
        assert set(h['fuse_owners']) == set(range(3274 if name.startswith('g') else 3210))
        for i, cell in enumerate(h['cells']):
            assert cell['pin'] == 23 - i
            for key, offset in (('enable', 0), ('clock', 1), ('reset', 2), ('preset', 3), ('sum', 4)):
                assert cell['products'][key].first_fuse == (8 * i + offset) * 40
                assert cell['products'][key].count == (4 if key == 'sum' else 1)
            assert cell['polarity'].positions == (3200 + i,)
            assert cell['register'].data == syntax.Expr('call', (syntax.symbol('xor'), cell['products']['sum'], cell['polarity']))
            assert cell['feedback'].high_column == 4 * i + 2
        audit(new[name], old[name], name)
        assert default[name] == catalog.preserve_compatibility(new[name], old[name])
        records = catalog.records(old[name])
        def identity(row):
            return u16(row, 0), 0 if row[4] == 14 else u16(row, 2), row[4]
        keys = sorted({identity(r) for r in records[7]})
        widths = {k: (13 + 7 * i) % 256 for i, k in enumerate(keys)}
        for row in records[7]:
            row[26] = widths[identity(row)]
        records[7].reverse()
        attached = catalog.records(catalog.preserve_compatibility(new[name], binary.image(records)))
        assert all(row[26] == widths[identity(row)] for row in attached[7])
    for before, after in [
            ('first_row = 8 polarity_fuse', 'first_row = 0 polarity_fuse'),
            ('first_row + 4, 4', 'first_row + 4, 5'),
            ('normal = 1', 'normal = 0'), ('polarity_fuse = 3209', 'polarity_fuse = 3208'),
            ('state_after = unknown', 'state_after = low'), ('power_up = low', 'power_up = unknown'),
            ('when = all(reset, preset)', 'when = any(reset, preset)'),
            ('source = pin_level(pin)', 'source = state.q'),
            ('data = not(pin_level(output.pin))', 'data = pin_level(output.pin)'),
            ('active_level = 0', 'active_level = 1'),
            ('edge = rising', 'edge = falling'), ('bits = 64', 'bits = 63'),
            ('fuses = 3274', 'fuses = 3275'), ('physical = [2..7, 9..14', 'physical = [2..8, 10..14'),
            ('sources = [2, 23', 'sources = [2, 22')]:
        assert before in text
        try:
            devcompile.compile_text(text.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('invalid RA10 model accepted', after))
    checks = designs = capacities = 0
    with tempfile.TemporaryDirectory(prefix='devra10-') as temp:
        root = Path(temp)
        archive, explicit = root / 'archive.dl', root / 'models.dl'
        archive.write_bytes(archive_data)
        explicit.write_bytes(data)
        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            result = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                                    capture_output=True, text=True, timeout=30)
            checks += 1
            assert result.returncode == expected, (work.name, args, result.stdout, result.stderr)
            return result.stdout + result.stderr
        for name, mapping in PACKAGES.items():
            p = lambda pin: mapping[pin]
            work = root / name
            work.mkdir()
            loaded = work / 'loaded.image'
            run('devlib_read_test', [library, name, loaded], work)
            assert loaded.read_bytes() == default[name]
            for data_pin in range(2, 12):
                clock, reset, preset, enable = [pin for pin in range(2, 12) if pin != data_pin][:4]
                for phase in (0, 1):
                    low = [(i + phase) % 2 for i in range(10)]
                    body = f'Name test; Device {name}; pin {p(1)}=pl; pin {p(13)}=disable; '
                    body += ''.join(f'pin {p(pin)}={label};' for pin, label in
                                    ((data_pin, 'a'), (clock, 'clk'), (reset, 'reset'), (preset, 'preset'), (enable, 'en')))
                    for i in range(10):
                        body += (f'pin {p(23-i)}={"!" if low[i] else ""}q{i};'
                                 f'q{i}.d=a; q{i}.ck=clk; q{i}.ar=reset; q{i}.ap=preset; q{i}.oe=en;')
                    maps = []
                    for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                        d = work / label
                        d.mkdir(exist_ok=True)
                        (d / 'test.pld').write_text(body.replace(';', ';\n'))
                        run('cupl', ['-jafm0', '-u', lib, 'test.pld'], d)
                        bits = fuses(d / 'test.jed')
                        maps.append(bits)
                        expected = [0] * 3210
                        for i in range(10):
                            for offset, pin in ((0, enable), (1, clock), (2, reset), (3, preset), (4, data_pin)):
                                first = (8*i+offset)*40
                                expected[first:first+40] = [int(c != 4 * (pin-2)) for c in range(40)]
                            expected[3200+i] = 1-low[i]
                        assert bits[:3210] == expected, (name, data_pin, phase, 'physical fuse map')
                        if label != 'archive':
                            plot = (d / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                            assert list(map(int, re.findall(r'Pin #(\d+)', plot))) == [p(23-i) for i in range(10)]
                            seen = set()
                            for address, chars in re.findall(r'\b(\d{5})\s+(?:(?:Pol|Sig)\s*)?([x-]+)', plot):
                                first = int(address)
                                assert chars == ''.join('x-'[b] for b in bits[first:first+len(chars)])
                                owned = set(range(first, first+len(chars)))
                                assert not seen & owned
                                seen.update(owned)
                            assert seen == set(range(len(bits))), name
                        vectors = ['1000010'+''.join('LH'[1-v] for v in low),
                                   '1C10010'+'H'*10, '1000010'+'H'*10,
                                   '1001010'+''.join('LH'[1-v] for v in low),
                                   '1000110'+''.join('LH'[v] for v in low),
                                   '1011110'+'H'*10, '1000010'+'X'*10,
                                   '1001010'+''.join('LH'[1-v] for v in low),
                                   '1C00010'+'L'*10, '1000011'+'Z'*10]
                        header = 'ORDER:pl,clk,a,reset,preset,en,disable,' + ','.join(f'q{i}' for i in range(10)) + ';\nVECTORS:\n'
                        (d / 'test.si').write_text(header+'\n'.join(vectors)+'\n')
                        for flag in ('-l', '-fl'):
                            run('csim', [flag, '-u', lib, 'test'], d)
                        designs += 1
                    assert maps[0] == maps[1] == maps[2], name
            # Four independently encoded minterms exhaust each cell's
            # sum; a fifth must fail without consuming a control row.
            for i in range(10):
                terms = [' & '.join(('' if v >> bit & 1 else '!') + f'a{bit}' for bit in range(3))
                         for v in range(5)]
                base = f'Name test; Device {name}; pin {p(5)}=clk; pin {p(23-i)}=q; q.ck=clk;\n'
                base += ''.join(f'pin {p(2+bit)}=a{bit};\n' for bit in range(3))
                maps = []
                for lib in (explicit, archive):
                    (work / 'test.pld').write_text(base+'q.d='+' # '.join(terms[:4])+';\n')
                    run('cupl', ['-jam0', '-u', lib, 'test.pld'], work)
                    maps.append(fuses(work / 'test.jed'))
                assert maps[0] == maps[1], (name, i, 'capacity')
                (work / 'test.pld').write_text(base+'q.d='+' # '.join(terms)+';\n')
                assert 'product terms' in run('cupl', ['-jm0', '-u', explicit, 'test.pld'], work, 1).lower()
                capacities += 1
    print(f'PASS: six RA10 models, {designs} independent native designs, {capacities} capacity boundaries, {checks} checks')


if __name__ == '__main__':
    main()
