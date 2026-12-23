#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Simple-mode pad feedback must not rewrite the output's AC1 selection."""
import copy
import itertools
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT/'tools'))
import devcompile
from devlang import binary, catalog
from defects import fuses

NAMES = {'g16z8s', 'g16z8slcc'}
CELLS = [0,1,2,5,6,7]
DIP_TO_LCC = [0,2,3,4,5,6,7,9,10,11,12,13,14,16,17,18,19,20,21,23,24,25,26,27,28]


def corrected(rows):
    changed = 0
    for r in rows[6]:
        if struct.unpack_from('<I', r, 12)[0] in [2120+c for c in CELLS]:
            assert r[4:7] == bytes(3) and r[10:12] == bytes([1,1])
            r[5] = 7; r[10:16] = bytes(6); changed += 1
    assert changed == 6
    return rows


def check_gal16z8_feedback(actual, original, name):
    assert actual == binary.image(corrected(catalog.records(original))), name


def main():
    from gal16z8_simple_input import corrected_input
    bindir = Path(sys.argv[1]).resolve(); library = bindir.parent/'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent)); env.pop('LIBCUPL', None)
    archive_data = devcompile.compile_directory(ROOT/'devices', sorted(NAMES), hardware=False)
    entries = catalog.entries(archive_data)
    original = {e['name']: e['image'] for e in entries}
    pin_fixed = {name: binary.image(corrected_input(catalog.records(image))) if name.endswith('lcc') else image
                 for name,image in original.items()}
    installed = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='gal16z8-feedback-') as temp:
        root = Path(temp); archive = root/'archive.dl'; archive.write_bytes(archive_data)
        def run(tool, args, expected=0):
            nonlocal checks
            exe = bindir/(tool+('.exe' if os.name == 'nt' else ''))
            result = subprocess.run([str(exe), *map(str,args)], cwd=root, env=env,
                                    capture_output=True, text=True, timeout=30)
            checks += 1
            assert result.returncode == expected, (tool,args,result.stdout,result.stderr)
            return result.stdout+result.stderr
        for name in sorted(NAMES):
            pin = lambda p: DIP_TO_LCC[p] if name.endswith('lcc') else p
            loaded = root/'loaded.image'
            run('devlib_read_test', [archive,name,loaded])
            check_gal16z8_feedback(loaded.read_bytes(),pin_fixed[name],name)
            run('devlib_read_test', [library,name,loaded]); assert loaded.read_bytes() == installed[name]
            # Lattice GAL Data Book1990, pp.108/109: six simple-mode pad
            # feedback paths; the two center outputs have no feedback.
            for lib, index, low, qlow, inverse, driven in itertools.product(
                    (archive,library), range(6), (0,1), (0,1), (0,1), (False,True)):
                if not driven and low:
                    continue
                mc = CELLS[index]; source = 22-mc; dest = 19
                body = f'Name test;Partno FBTEST12;Device {name};pin {pin(3)}=a;pin {pin(source)}={"!" if low else ""}s;pin {pin(dest)}={"!" if qlow else ""}q;'
                if driven: body += 's=a;'
                body += f'q={"!" if inverse else ""}s;'
                (root/'test.pld').write_text(body.replace(';',';\n'))
                run('cupl',['-jam0','-u',lib,'test.pld'])
                expected = [0]*2195; expected[2120:2193] = [1]*73
                expected[2056:2120] = [int(v) for c in b'FBTEST12' for v in f'{c:08b}']
                def row(index,column):
                    expected[32*index:32*(index+1)] = [1]*32
                    expected[32*index+column] = 0
                if driven:
                    row(8*mc,0); expected[2048+mc] = 1-low; expected[2120+mc] = 0
                row(24,6+4*index+(low^inverse)); expected[2051] = 1-qlow; expected[2123] = 0
                actual = fuses(root/'test.jed')
                assert actual == expected, (name,index,low,qlow,inverse,driven,[(i,a,b) for i,(a,b) in enumerate(zip(actual,expected)) if a!=b])
                if driven:
                    order='a,s,q'; rows=[str(a)+'LH'[a]+'LH'[a^inverse] for a in (0,1,0)]
                else:
                    order='s,q'; rows=[str(a)+'LH'[a^low^inverse] for a in (0,1,0)]
                header='ORDER:'+order+';\nVECTORS:\n'
                (root/'test.si').write_text(header+'\n'.join(rows)+'\n')
                for flags in ('-l','-fl'):
                    out=run('csim',[flags,'-u',lib,'test']); assert len(re.findall(r'^\d{4}:',out,re.M)) == len(rows)
                wrong=rows.copy(); wrong[-1]=wrong[-1][:-1]+('H' if wrong[-1][-1]=='L' else 'L')
                (root/'test.si').write_text(header+'\n'.join(wrong)+'\n')
                assert 'user expected' in run('csim',['-fl','-u',lib,'test'],1)
                designs += 1
            source = catalog.records(pin_fixed[name])
            def check_mutation(rows, label, repair=False, entry_name=name):
                raw = binary.image(rows)
                (root/'mutant.dl').write_bytes(catalog.pack_library([dict(name=entry_name,image=raw)]))
                run('devlib_read_test',[root/'mutant.dl',entry_name,loaded])
                expected = binary.image(corrected(copy.deepcopy(rows))) if repair else raw
                assert loaded.read_bytes() == expected, (name,label)
            for offset in (2,3,8,17,21,25):
                rows=copy.deepcopy(source); rows[3][0][offset]^=1; check_mutation(rows,('header',offset))
            feedback=[i for i,r in enumerate(source[6]) if struct.unpack_from('<I',r,12)[0] in [2120+c for c in CELLS]]
            arrays=[i for i,r in enumerate(source[7]) if r[4]==14 and struct.unpack_from('<H',r)[0] in [c+1 for c in CELLS]]
            for section,indices,offsets in [(6,feedback,(2,4,5,6,7,8,10,11,12)),(7,arrays,(0,2,4,5,10,27,31,33))]:
                for index in indices:
                    for offset in offsets:
                        rows=copy.deepcopy(source);rows[section][index][offset]^=1
                        check_mutation(rows,(section,index,offset))
                    rows=copy.deepcopy(source);rows[section].append(rows[section][index].copy())
                    check_mutation(rows,('duplicate',section,index))
            check_mutation(source,'different name',entry_name='g16z8sother')
            check_mutation(corrected(copy.deepcopy(source)),'already repaired')
            rows=copy.deepcopy(source);rows[6].reverse();rows[7].reverse()
            for i,r in enumerate(rows[7]):r[26]=(13*i)%256
            check_mutation(rows,'metadata and order',repair=True)
    print(f'PASS: {designs} ispGAL16Z8 feedback designs and {checks} checks')


if __name__=='__main__': main()
