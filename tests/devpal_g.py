#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit G-series family lowering, mode bits, package routing and fuse plots."""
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
from devlang import binary, catalog, model, syntax
from devlang.compare import canonical
from csim_pal20g10 import PACKAGES
from defects import fuses

NAMES = {'p18g8', 'p20g10', 'p20g10lcc', 'p20g10slcc', 'p20g10mlcc'}
PLOTS = {
    'p18g8': '519c421d26cfc26f10ceb973fdc4da11f65aba2da17ea1b9acffcf759cd488c9',
    'p20g10': 'c63a76aca02a201e12bda23dd7fa06f5f7ad21347d0b9fb1310f1f974d769f21',
    'p20g10lcc': 'd1d61e2e417bd043a5f3bea99f0c8546ee76f774d0d2c0d23f078c55405d4ced',
    'p20g10slcc': 'f414d54e49dcd12c53bb7bc099e69829cbd44dc3a4e0a578155fcf83c3170e4a',
    'p20g10mlcc': 'b60d54de66e49cb7acb7e3855b50a01afd66b36ec1b327cc87c1602e59f5ed0c',
}


def compare_records(actual, original, name):
    a, _ = canonical(actual, repairs=False, family='pal_g')
    b, _ = canonical(original, repairs=False, family='pal_g')
    revision = 1 if name == 'p18g8' else 4 if name in ('p20g10lcc', 'p20g10slcc') else 3
    assert struct.unpack_from('<H', b[3][0])[0] == revision
    assert struct.unpack_from('<H', b[3][0], 37)[0] == 120
    struct.pack_into('<H', b[3][0], 0, 1)
    struct.pack_into('<H', b[3][0], 37, 72 if name == 'p18g8' else 90)
    if name.endswith('lcc'):
        endpoints = [r for r in b[10] if r[5] == 1 and struct.unpack_from('<H', r, 7)[0] == 1]
        assert len(endpoints) == 10
        for i, row in enumerate(endpoints):
            assert struct.unpack_from('<H', row)[0] == 3*i + 2 and row[9:12] == bytes(3)
            struct.pack_into('<H', row, 0, 3*i + 1)
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == PLOTS[name]
    b[8] = a[8]
    assert a == b, (name, [i for i in range(13) if a[i] != b[i]])


def main():
    bindir = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else None
    text = (ROOT / 'devices/families/pal_g.dev').read_text()
    models = {h['mnemonic']: h for h in model.models(syntax.parse(text))}
    new = {e['name']: e['image'] for e in catalog.entries(devcompile.compile_text(text))}
    archived = devcompile.compile_directory(ROOT / 'devices', NAMES, hardware=False)
    old = {e['name']: e['image'] for e in catalog.entries(archived)}
    assert set(models) == set(new) == NAMES
    for name, h in models.items():
        compare_records(new[name], old[name], name)
        assert set(h['fuse_owners']) == set(range(2624 if name == 'p18g8' else 3990))
        expected = tuple(range(1, 21)) if name == 'p18g8' else PACKAGES[name][1:]
        assert h['package'].physical == expected
    invalid = [('first_row = 9 control_fuse', 'first_row = 0 control_fuse'),
               ('fuses = 2624', 'fuses = 2625'), ('normal = 1', 'normal = 0'),
               ('global = 0', 'global = 1'), ('control_fuse = 2592', 'control_fuse = 2593'),
               ('feedback_column = 2', 'feedback_column = 4'), ('source = independent', 'source = output_mode'),
               ('power_up = low', 'power_up = high'), ('update = always', 'update = registered'),
               ('edge = rising', 'edge = falling'), ('clock_pin = 1', 'clock_pin = 2'),
               ('first_row + 1, 8', 'first_row + 1, 7'), ('pin = 19 first_row', 'pin = 18 first_row'),
               ('[2..7, 9..14, 16..21, 23..28]', '[2..7, 9..14, 16..22, 24..28]')]
    for before, after in invalid:
        assert before in text
        try:
            devcompile.compile_text(text.replace(before, after, 1))
        except syntax.Error:
            pass
        else:
            raise AssertionError(('malformed G-series model accepted', after))
    if not bindir:
        print('PASS: five G-series models, complete fuse ownership and exact reviewed record differences')
        return
    env = dict(os.environ, FUSECRAFT_SHARE=str(bindir.parent / 'share/fusecraft'))
    env.pop('LIBCUPL', None)
    designs = 0
    with tempfile.TemporaryDirectory(prefix='devpal-g-') as tmp:
        root = Path(tmp)
        libraries = {'model': root / 'model.dl', 'archive': root / 'archive.dl'}
        libraries['model'].write_bytes(catalog.pack_library([dict(name=n, image=b) for n,b in new.items()]))
        libraries['archive'].write_bytes(archived)
        def run(tool, args, work, expected=0):
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work, env=env,
                               capture_output=True, text=True, timeout=30)
            assert p.returncode == expected, (work.name, tool, args, p.stdout, p.stderr)
            return p.stdout + p.stderr
        for name, h in models.items():
            physical = h['package'].number
            g8 = name == 'p18g8'
            count, width, control_bits = (8,36,4) if g8 else (10,44,3)
            start, supply, enable = 9*count*width, 20 if g8 else 24, 11 if g8 else 13
            loaded = root / (name + '.image')
            run('devlib_read_test', [libraries['model'], name, loaded], root)
            assert loaded.read_bytes() == new[name], name
            for data_pin, registered, polarity, local_oe in itertools.product(range(2,count+2), (0,1), (0,1), (0,1)):
                gate_pin = 3 if data_pin != 3 else 4
                source = f'Name test; Device {name}; pin {physical(1)}=clk; pin {physical(enable)}=disable;\n'
                source += f'pin {physical(data_pin)}=a; pin {physical(gate_pin)}=gate;\n'
                for i in range(count):
                    source += f'pin {physical(supply-1-i)}={"!" if polarity else ""}q{i}; q{i}{".d" if registered else ""}=a;\n'
                    if local_oe:
                        source += f'q{i}.oe=gate;\n'
                maps=[]
                for kind, library in libraries.items():
                    work = root / f'{name}-{data_pin}-{registered}-{polarity}-{local_oe}-{kind}'
                    work.mkdir()
                    (work/'test.pld').write_text(source)
                    run('cupl', ['-jaxfm0','-u',library,'test.pld'], work)
                    bits=fuses(work/'test.jed');maps.append(bits)
                    for i in range(count):
                        first=(9*i+1)*width
                        assert bits[first:first+width] == [int(j != 4*(data_pin-1)) for j in range(width)], (work.name,i,'data')
                        assert bits[first+width:first+8*width] == [0]*(7*width)
                        expected=[1-polarity, 1-registered, 1 if g8 else int(registered and not local_oe)]
                        if g8:
                            expected += [0]  # No feedback reference writes C3.
                        assert bits[start+control_bits*i:start+control_bits*(i+1)] == expected, (work.name,i,'control',bits[start+control_bits*i:start+control_bits*(i+1)],expected)
                    vectors=[];state=0;previous=0
                    for clk,a,disable,gate in ((0,0,0,1),(0,1,0,1),(1,1,0,1),(1,0,0,1),
                                               (0,0,0,0),(1,0,0,0),(0,1,0,1),(1,1,0,1)):
                        if clk and not previous: state=a
                        previous=clk
                        value=state if registered else a
                        vectors.append(f'{clk}{a}{disable}{gate}' + ('Z' if local_oe and not gate else 'LH'[value])*count)
                    header='ORDER:clk,a,disable,gate,'+','.join(f'q{i}' for i in range(count))+';\nVECTORS:\n'
                    (work/'test.si').write_text(header+'\n'.join(vectors)+'\n')
                    for flag in ('-l','-fl'):
                        run('csim',[flag,'-u',library,'test'],work)
                    if kind=='model':
                        plot=(work/'test.doc').read_text()
                        assert list(map(int,re.findall(r'Pin #\s*(\d+)',plot))) == [physical(supply-1-i) for i in range(count)]
                        rows=re.findall(r'^\s*(\d{5})\s+([x-]{'+str(width)+r'})\s*$',plot,re.M)
                        assert [int(a) for a,_ in rows] == [width*r for r in range(9*count)]
                        for a,values in rows:
                            assert [int(v=='-') for v in values] == bits[int(a):int(a)+width]
                        modes=re.findall(r'(\d{5})\s+Mode\s+([x-]{'+str(control_bits)+r'})',plot)
                        assert [int(a) for a,_ in modes] == list(range(start,len(bits),control_bits))
                        for a,values in modes:
                            assert [int(v=='-') for v in values] == bits[int(a):int(a)+control_bits]
                assert maps[0]==maps[1],name
                designs+=1
        # Exercise every physical data row, then cross both resource limits.
        for name, registered in itertools.product(sorted(NAMES), (0, 1)):
            g8 = name == 'p18g8'
            count, width, nctrl = (8, 36, 4) if g8 else (10, 44, 3)
            supply, enable = (20, 11) if g8 else (24, 13)
            physical = models[name]['package'].number
            inputs, gate = [2, 3, 4, 5], 6
            terms = [' & '.join(('' if value >> bit & 1 else '!') + f'a{bit}'
                               for bit in range(4)) for value in range(9)]
            header = (f'Name test; Device {name}; pin {physical(1)}=clk; '
                      f'pin {physical(enable)}=disable; pin {physical(gate)}=gate;')
            header += ''.join(f'pin {physical(pin)}=a{i};' for i, pin in enumerate(inputs))
            header += ''.join(f'pin {physical(supply-1-i)}=q{i};' for i in range(count))
            header = header.replace(';', ';\n')
            equations = [f'q{i}{".d" if registered else ""}=' + ' # '.join(terms[:8]) + ';'
                         for i in range(count)]
            enables = [f'q{i}.oe=gate;' for i in range(count)]
            maps = []
            for kind, library in libraries.items():
                work = root / f'{name}-capacity-{registered}-{kind}'
                work.mkdir()
                source = work / 'test.pld'
                source.write_text(header + '\n'.join(equations + enables))
                run('cupl', ['-jafm0', '-u', library, 'test.pld'], work)
                bits = fuses(work / 'test.jed')
                maps.append(bits)
                expected = [0] * (9 * count * width + count * nctrl)
                for i in range(count):
                    row = 9 * i
                    expected[row*width:(row+1)*width] = [1] * width
                    expected[row*width + 4*(gate-1)] = 0
                    for term in range(8):
                        row = 9*i + 1 + term
                        expected[row*width:(row+1)*width] = [1] * width
                        for bit, pin in enumerate(inputs):
                            expected[row*width + 4*(pin-1) + (1 - (term >> bit & 1))] = 0
                    start = 9*count*width + i*nctrl
                    expected[start:start+nctrl] = [1, 1-registered, 1 if g8 else 0] + ([0] if g8 else [])
                assert bits == expected, (name, registered, kind, 'full map')
                order = ['clk', 'disable', 'gate', *[f'a{i}' for i in range(4)],
                         *[f'q{i}' for i in range(count)]]
                vectors = ['C01' + ''.join(str(value >> bit & 1) for bit in range(4)) +
                           'LH'[value < 8]*count for value in range(16)]
                vec_header = 'ORDER:' + ','.join(order) + ';\nVECTORS:\n'
                for flag in ('-l', '-fl'):
                    (work / 'test.si').write_text(vec_header + '\n'.join(vectors) + '\n')
                    run('csim', [flag, '-u', library, 'test'], work)
                    wrong = vectors.copy()
                    wrong[-1] = wrong[-1][:-1] + 'H'
                    (work / 'test.si').write_text(vec_header + '\n'.join(wrong) + '\n')
                    assert 'user expected' in run('csim', [flag, '-u', library, 'test'], work, 1)
                for cell in (0, count-1):
                    overflow = equations.copy()
                    overflow[cell] = overflow[cell][:-1] + ' # ' + terms[8] + ';'
                    source.write_text(header + '\n'.join(overflow + enables))
                    assert 'product terms' in run('cupl', ['-jam0', '-u', library, 'test.pld'], work, 1).lower()
                bad_oe = enables.copy()
                bad_oe[-1] = f'q{count-1}.oe=gate # a0;'
                source.write_text(header + '\n'.join(equations + bad_oe))
                assert 'product terms' in run('cupl', ['-jam0', '-u', library, 'test.pld'], work, 1).lower()
            assert maps[0] == maps[1], name
            designs += 1
    print(f'PASS: five G-series models, {designs} independently checked maps, matching archival compilation, simulations, complete plots and capacity limits')


if __name__ == '__main__':
    main()
