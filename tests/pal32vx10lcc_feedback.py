#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check physical PAL32VX10 register feedback columns in both packages."""
import itertools
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC
from defects import fuses

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog


def repaired(original):
    rows = catalog.records(original)
    matches = [r for r in rows[6] if r[:9] in
               (struct.pack('<HHBBBBB',22,19,0,11,1,44,43),
                struct.pack('<HHBBBBB',22,19,34,11,0,44,43))]
    assert len(matches) == 2
    for r in matches:
        assert r[10:] == bytes(6)
        r[8] = 45
    return binary.image(rows)


def check_pal32vx10lcc_feedback(actual, original, name):
    assert name == 'p32vx10lcc'
    assert actual == repaired(original), 'unexpected PAL32VX10 LCC record change'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent/'share/fusecraft/fusecraft.dl'
    env = dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='pal32-feedback-') as temp:
        root = Path(temp)
        def run(tool,args,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=root,env=env,capture_output=True,text=True,timeout=30)
            checks+=1
            assert p.returncode==expected,(args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        for name in ('p32vx10','p32vx10lcc'):
            physical=lambda p:DIP24_TO_LCC[p] if name.endswith('lcc') else p
            archive=root/(name+'.dl')
            archive.write_bytes(devcompile.compile_text((ROOT/f'devices/cupl/{name}.dev').read_text()))
            old=catalog.entries(archive.read_bytes())[0]['image']
            for lib in (archive,library):
                loaded=root/'loaded.image';run('devlib_read_test',[lib,name,loaded])
                if lib==archive:
                    assert loaded.read_bytes()==(repaired(old) if name.endswith('lcc') else old)
                else:
                    actual=next(e['image'] for e in catalog.entries(lib.read_bytes()) if e['name']==name)
                    assert loaded.read_bytes()==actual
                # AMD 1988 handbook p.5-78: each register has Q-bar/Q
                # columns 2+6*cell and 3+6*cell, separate from pad columns.
                for mc, negative, inverse, explicit in itertools.product(range(10),(0,1),(0,1),(False,True)):
                    target=(mc+1)%10
                    text=f'Name test;Device {name};pin {physical(1)}=clk;pin {physical(2)}=a;'
                    text+=f'pin {physical(23-mc)}={"!" if negative else ""}q;pin {physical(23-target)}=y;'
                    text+=f'q.d=a;y={"!" if inverse else ""}q{".dfb" if explicit else ""};'
                    (root/'test.pld').write_text(text.replace(';',';\n'))
                    run('cupl',['-jaxm0','-u',lib,'test.pld'])
                    bits=fuses(root/'test.jed')
                    first=[1,12,25,40,57,76,95,112,127,140][target]+2
                    selected=[c for c in range(64) if not bits[first*64+c]]
                    assert selected==[6*mc+2+inverse],(name,mc,negative,inverse,explicit,selected)
                    # q.d=a stores raw a. Logical q follows its declaration;
                    # the fixed negative combinational pad inverts Q-bar.
                    values=['C0L'+'LH'[inverse], '01L'+'LH'[inverse],
                            'C1H'+'LH'[1^inverse], '00H'+'LH'[1^inverse]]
                    (root/'test.si').write_text('ORDER:clk,a,q,y;\nVECTORS:\n'+'\n'.join(values)+'\n')
                    run('csim',['-l','-u',lib,'test'])
                    designs+=1
            if name.endswith('lcc'):
                original=catalog.records(old)
                target=next(i for i,r in enumerate(original[6]) if r[:9]==struct.pack('<HHBBBBB',22,19,34,11,0,44,43))
                # Every guard mutation must preserve the changed record;
                # the other independently matching record may still repair.
                for section,index,offset in [(3,0,x) for x in (2,3,8,9,17,21)]+[(6,target,x) for x in (0,1,2,3,4,5,6,7,8,10,11,12)]:
                    rows=catalog.records(old);rows[section][index][offset]^=1
                    changed=bytes(rows[6][target]);fixture=root/'mutated.dl'
                    fixture.write_bytes(catalog.pack_library([dict(name=name,image=binary.image(rows))]))
                    run('devlib_read_test',[fixture,name,loaded])
                    actual=catalog.records(loaded.read_bytes())
                    assert bytes(actual[6][target])==changed,(section,index,offset)
                fixture=root/'renamed.dl';fixture.write_bytes(catalog.pack_library([dict(name='p32vx10test',image=old)]))
                run('devlib_read_test',[fixture,'p32vx10test',loaded]);assert loaded.read_bytes()==old
                fixture=root/'corrected.dl';fixture.write_bytes(catalog.pack_library([dict(name=name,image=repaired(old))]))
                run('devlib_read_test',[fixture,name,loaded]);assert loaded.read_bytes()==repaired(old)
    print(f'PASS: {designs} PAL32VX10 feedback maps and ABS traces, {checks} checks')


if __name__=='__main__':main()
