#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit PAL22RX8 hardware records, XOR products, controls and fuse plots."""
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
from csim_pal22rx8 import COLUMNS, OUTPUTS, row
from csim_fixed_pal import DIP24_TO_LCC
from defects import fuses

PLOTS = {
    'p22rx8': 'f35c5f9e94050886ad2172a9128c26d8999f37d93f2de66a32ac1c0365e2773a',
    'p22rx8lcc': 'f59d48172dd4fc146af8e6c4780a949b1d0c1087f6cc9a30cc1f8f7b2e912063',
}


def audit(actual, original, name):
    a, _ = canonical(actual, repairs=False, family='pal22rx8')
    b, _ = canonical(original, repairs=False, family='pal22rx8')
    assert u16(b[3][0], 0) == 5 and u16(b[3][0], 37) == 120
    struct.pack_into('<H', b[3][0], 0, 1)
    struct.pack_into('<H', b[3][0], 37, 82)
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == PLOTS[name]
    a[8] = b[8] = []
    assert a == b, (name, [i for i, (x, y) in enumerate(zip(a, b)) if x != y])


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    env.pop('FITTERDIR', None)
    text = (ROOT / 'devices/families/pal22rx8.dev').read_text()
    models = {h['mnemonic']: h for h in model.models(syntax.parse(text))}
    data = devcompile.compile_text(text)
    new, default = images(data), images(library.read_bytes())
    archive_data = devcompile.compile_directory(ROOT / 'devices', PLOTS, hardware=False)
    old = images(archive_data)
    assert set(models) == set(new) == set(PLOTS)
    for name, h in models.items():
        p = lambda pin: DIP24_TO_LCC[pin] if name.endswith('lcc') else pin
        assert h['package'].physical == tuple(p(pin) for pin in range(1, 25))
        assert set(h['fuse_owners']) == set(range(3616)) and h['sources'] == COLUMNS
        for i, cell in enumerate(h['cells']):
            assert cell['pin'] == OUTPUTS[i]
            for key, offset in (('enable', 0), ('xor_term', 1), ('sum', 2)):
                assert cell['products'][key].first_fuse == (10 * i + offset) * 44
                assert cell['products'][key].count == (8 if key == 'sum' else 1)
            assert cell['mode'].positions == (3608 + i,)
            assert cell['feedback'].high_column == 4 * i + 6
            assert cell['feedback'].source.selector == cell['mode']
            assert cell['feedback'].source.sources == dict(registered='inverted(state.q)', combinational=f'pin_level({OUTPUTS[i]})')
            assert cell['register'].data == syntax.Expr('call', (syntax.symbol('xor'), cell['products']['xor_term'], cell['products']['sum']))
        assert h['preset'].first_fuse == 3520 and h['reset'].first_fuse == 3564
        audit(new[name], old[name], name)
        assert default[name] == catalog.preserve_compatibility(new[name], old[name])
        records = catalog.records(old[name])
        def identity(r):
            return u16(r, 0), 0 if r[4] == 14 else u16(r, 2), r[4]
        widths = {k: (13 + 7 * i) % 256 for i, k in enumerate(sorted({identity(r) for r in records[7]}))}
        for r in records[7]:
            r[26] = widths[identity(r)]
        records[7].reverse()
        attached = catalog.records(catalog.preserve_compatibility(new[name], binary.image(records)))
        assert all(r[26] == widths[identity(r)] for r in attached[7])
    for before, after in [
            ('first_row = 10 mode_fuse', 'first_row = 0 mode_fuse'),
            ('first_row + 2, 8', 'first_row + 2, 9'), ('first_row + 1, 1', 'first_row + 1, 2'),
            ('registered = 0 combinational = 1', 'registered = 1 combinational = 0'),
            ('mode_fuse = 3615', 'mode_fuse = 3614'), ('power_up = low', 'power_up = unknown'),
            ('registered = not(state.q)', 'registered = state.q'),
            ('combinational = pin_level(pin)', 'combinational = state.q'),
            ('priority = reset', 'priority = preset'), ('rows(logic, 80, 1)', 'rows(logic, 81, 1)'),
            ('edge = rising', 'edge = falling'), ('fuses = 3616', 'fuses = 3617'),
            ('physical = [2..7, 9..14', 'physical = [2..8, 10..14'),
            ('sources = [2, 23', 'sources = [2, 22')]:
        assert before in text
        try:
            devcompile.compile_text(text.replace(before, after))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('invalid PAL22RX8 model accepted', after))
    checks = designs = capacities = 0
    with tempfile.TemporaryDirectory(prefix='devpal22rx8-') as temp:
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
        for name in PLOTS:
            p = lambda pin: DIP24_TO_LCC[pin] if name.endswith('lcc') else pin
            work = root / name
            work.mkdir()
            loaded = work / 'loaded.image'
            run('devlib_read_test', [library, name, loaded], work)
            assert loaded.read_bytes() == default[name]
            inputs = list(range(2, 12)) + [13, 14, 23]
            for data_pin in inputs:
                b_pin, reset, preset, enable = [pin for pin in inputs if pin != data_pin][:4]
                for phase in (0, 1):
                    for mixed in (0, 1):
                        low = [(i + phase) % 2 for i in range(8)]
                        registered = [not mixed or i % 2 == 0 for i in range(8)]
                        body = f'Name test; Device {name}; pin {p(1)}=clk; '
                        body += ''.join(f'pin {p(pin)}={label};' for pin, label in
                                        ((data_pin, 'a'), (b_pin, 'b'), (reset, 'ar'), (preset, 'ap'), (enable, 'en')))
                        for i, pin in enumerate(OUTPUTS):
                            body += f'pin {p(pin)}={"!" if low[i] else ""}q{i};q{i}{".d" if registered[i] else ""}=a $ b;q{i}.oe=en;'
                            if registered[i]:
                                body += f'q{i}.ar=ar;q{i}.ap=ap;'
                        maps = []
                        for label, lib in [('default', library), ('model', explicit), ('archive', archive)]:
                            d = work / label
                            d.mkdir(exist_ok=True)
                            (d / 'test.pld').write_text(body.replace(';', ';\n'))
                            run('cupl', ['-jafm0', '-u', lib, 'test.pld'], d)
                            bits = fuses(d / 'test.jed')
                            maps.append(bits)
                            expected = [0] * 3616
                            for i in range(8):
                                row(expected, 10*i, 2*COLUMNS.index(enable))
                                row(expected, 10*i+1, 2*COLUMNS.index(data_pin)+1-low[i])
                                row(expected, 10*i+2, 2*COLUMNS.index(b_pin))
                                expected[3608+i] = int(not registered[i])
                            row(expected, 80, 2*COLUMNS.index(preset))
                            row(expected, 81, 2*COLUMNS.index(reset))
                            assert bits == expected, (name, data_pin, phase, mixed, [i for i,(a,b) in enumerate(zip(bits,expected)) if a!=b][:20])
                            if label != 'archive':
                                plot = (d / 'test.doc').read_text().split('Fuse Plot', 1)[1].split('LEGEND', 1)[0]
                                assert list(map(int, re.findall(r'Pin #(\d+)', plot))) == [p(pin) for pin in OUTPUTS]
                                seen = set()
                                for address, chars in re.findall(r'\b(\d{5})\s+(?:(?:Mode|AP|AR)\s*)?([x-]+)', plot):
                                    first = int(address)
                                    assert chars == ''.join('x-'[b] for b in bits[first:first+len(chars)])
                                    owned = set(range(first, first+len(chars)))
                                    assert not seen & owned
                                    seen.update(owned)
                                assert seen == set(range(3616)), name
                            states, vectors = [0]*8, []
                            for ck,a,b,en,ar,ap in [('0',0,0,1,0,0), ('C',1,0,1,0,0), ('0',0,0,1,0,0),
                                    ('0',0,1,1,0,1), ('0',0,0,1,1,0), ('C',1,1,1,0,0),
                                    ('0',1,0,0,0,1), ('0',0,1,1,1,0), ('C',0,1,1,0,0)]:
                                for i in range(8):
                                    if ar: states[i]=0
                                    elif ap: states[i]=1
                                    elif ck=='C': states[i]=a^b^1^low[i]
                                values=''.join('Z' if not en else 'LH'[(states[i]^1^low[i]) if registered[i] else a^b] for i in range(8))
                                vectors.append(f'{ck}{a}{b}{en}{ar}{ap}'+values)
                            header='ORDER:clk,a,b,en,ar,ap,'+','.join(f'q{i}' for i in range(8))+';\nVECTORS:\n'
                            (d / 'test.si').write_text(header+'\n'.join(vectors)+'\n')
                            for flag in ('-l', '-fl'):
                                run('csim', [flag, '-u', lib, 'test'], d)
                            designs += 1
                        assert maps[0] == maps[1] == maps[2], name
            # The OR operand has eight terms; it cannot borrow the XOR row.
            for pin in OUTPUTS:
                terms = [' & '.join(('' if v >> bit & 1 else '!') + f'a{bit}' for bit in range(4)) for v in range(9)]
                base = f'Name test; Device {name}; pin {p(2)}=x; pin {p(pin)}=q;\n'
                base += ''.join(f'pin {p(3+bit)}=a{bit};\n' for bit in range(4))
                maps=[]
                for lib in (explicit, archive):
                    (work/'test.pld').write_text(base+'q=x $ ('+' # '.join(terms[:8])+');\n')
                    run('cupl', ['-jam0','-u',lib,'test.pld'],work)
                    maps.append(fuses(work/'test.jed'))
                assert maps[0]==maps[1]
                (work/'test.pld').write_text(base+'q=x $ ('+' # '.join(terms)+');\n')
                assert 'product terms' in run('cupl',['-jm0','-u',explicit,'test.pld'],work,1).lower()
                capacities+=1
    print(f'PASS: two PAL22RX8 models, {designs} independent native designs, {capacities} capacity boundaries, {checks} checks')


if __name__ == '__main__':
    main()
