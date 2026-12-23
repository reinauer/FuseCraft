#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The ispGAL16Z8 simple-mode input on DIP8 maps to PLCC10, not NC8."""
import itertools
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'tools'))
import devcompile
from devlang import binary,catalog
from defects import fuses

# Lattice 1990 data book pp. 97/99: direct input columns and package map.
DIP_TO_LCC=[0,2,3,4,5,6,7,9,10,11,12,13,14,16,17,18,19,20,21,23,24,25,26,27,28]
INPUTS=[(3,0),(1,2),(4,4),(5,8),(6,12),(7,16),(8,20),(9,24),(10,28),(13,30)]


def corrected_input(rows):
    old=[p for p in rows[6] if struct.unpack_from('<H',p)[0]==11]
    assert len(old)==1
    p=old[0];assert p[2:9]==bytes([8,0,0,0,0,20,21]) and p[10:]==bytes(6)
    struct.pack_into('<H',p,2,10)
    return rows


def check_gal16z8_simple_input_records(actual,original,feedback=False):
    rows = catalog.records(original)
    if feedback:
        from gal16z8_simple_feedback import corrected
        rows = corrected(rows)
    assert catalog.records(actual)==corrected_input(rows), 'unexpected simple-mode input record delta'


def main():
    from gal16z8_simple_feedback import corrected
    bindir=Path(sys.argv[1]).resolve();library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    names=['g16z8s','g16z8slcc'];archive_data=devcompile.compile_directory(ROOT/'devices',names,hardware=False)
    originals={e['name']:e['image'] for e in catalog.entries(archive_data)}
    feedback_fixed={name:binary.image(corrected(catalog.records(image))) for name,image in originals.items()}
    defaults={e['name']:e['image'] for e in catalog.entries(library.read_bytes())}
    selected={e['name']:e['image'] for e in catalog.entries(devcompile.compile_directory(ROOT/'devices',names))}
    assert all(defaults[name]==selected[name] for name in names)
    checks=designs=0
    with tempfile.TemporaryDirectory(prefix='gal16z8-input-') as temp:
        root=Path(temp);archive=root/'archive.dl';archive.write_bytes(archive_data)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1;assert p.returncode==expected,(work.name,args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        # Unrelated, malformed and already corrected records remain untouched.
        for section,index,offset,value in [(3,0,8,24),(3,0,9,1),(3,0,2,12),(3,0,21,148),
                (3,0,25,1),(3,0,27,1),(6,10,2,9),(6,10,4,34),(6,10,5,7),
                (6,10,7,18),(6,10,8,19),(6,10,10,1),(6,10,11,1),(6,10,12,1),(6,23,5,0)]:
            records=catalog.records(feedback_fixed['g16z8slcc']);records[section][index][offset]=value
            malformed=root/'guard.dl';expected=binary.image(records)
            malformed.write_bytes(catalog.pack_library([dict(name='g16z8slcc',image=expected)]))
            output=root/'guard.image';run('devlib_read_test',[malformed,'g16z8slcc',output],root)
            assert output.read_bytes()==expected,(section,index,offset,value)
        for alias in ('g16z8s','g16z8malcc'):
            control=root/'control.dl';control.write_bytes(catalog.pack_library([dict(name=alias,image=feedback_fixed['g16z8slcc'])]))
            output=root/'control.image';run('devlib_read_test',[control,alias,output],root)
            assert output.read_bytes()==feedback_fixed['g16z8slcc']
        for name in names:
            pin=lambda p:DIP_TO_LCC[p] if name.endswith('lcc') else p
            for lib in (archive,library):
                image=root/'loaded.image';run('devlib_read_test',[lib,name,image],root)
                if lib==library:assert image.read_bytes()==defaults[name]
                elif name.endswith('lcc'):check_gal16z8_simple_input_records(image.read_bytes(),feedback_fixed[name])
                else:assert image.read_bytes()==feedback_fixed[name]
                repaired=root/'repaired.dl';repaired.write_bytes(catalog.pack_library([dict(name=name,image=image.read_bytes())]))
                expected=image.read_bytes();run('devlib_read_test',[repaired,name,image],root);assert image.read_bytes()==expected
            for (input_pin,column),mc,negative,complement in itertools.product(INPUTS,range(8),(0,1),(0,1)):
                work=root/f'{name}-{input_pin}-{mc}-{negative}-{complement}';work.mkdir();maps=[]
                for label,lib in [('archive',archive),('default',library)]:
                    d=work/label;d.mkdir()
                    text=f'Name test;Partno 12345678;Device {name};pin {pin(input_pin)}=a;pin {pin(22-mc)}={"!" if negative else ""}q;q={"!" if complement else ""}a;'
                    (d/'test.pld').write_text(text.replace(';',';\n'))
                    run('cupl',['-jam0','-u',lib,'test.pld'],d);bits=fuses(d/'test.jed');maps.append(bits)
                    expected=[0]*2195;expected[mc*256:mc*256+32]=[1]*32;expected[mc*256+column+complement]=0
                    expected[2048+mc]=1-negative
                    expected[2056:2120]=[int(bit) for value in b'12345678' for bit in f'{value:08b}']
                    expected[2120:2193]=[1]*73;expected[2120+mc]=0
                    assert bits==expected,(name,input_pin,mc,negative,complement,[i for i,(x,y) in enumerate(zip(bits,expected)) if x!=y])
                    (d/'test.si').write_text('ORDER:a,q;\nVECTORS:\n0'+'LH'[complement]+'\n1'+'LH'[1-complement]+'\n')
                    for mode in ('-l','-fl'):run('csim',[mode,'-u',lib,'test'],d)
                    designs+=1
                assert maps[0]==maps[1]
        work=root/'nc';work.mkdir();(work/'test.pld').write_text('Name test;\nDevice g16z8slcc;\npin 8=a;\npin 26=q;\nq=a;\n')
        assert 'invalid' in run('cupl',['-j','-u',library,'test.pld'],work,1).lower()
    print(f'PASS: {designs} ispGAL16Z8 simple-mode maps, {checks} checks')


if __name__=='__main__':main()
