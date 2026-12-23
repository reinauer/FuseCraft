#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""ispGAL16Z8 power-on reset clears Q and drives enabled register pads high."""
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'tools'))
import devcompile
from devlang import binary,catalog
from defects import fuses

GAL16Z8_STARTUP=('g16z8','g16z8ms','g16z8lcc','g16z8mslcc')
DIP_TO_LCC=[0,2,3,4,5,6,7,9,10,11,12,13,14,16,17,18,19,20,21,23,24,25,26,27,28]


def check_gal16z8_startup_records(actual,original,name):
    a=catalog.records(actual);b=catalog.records(original)
    assert name in GAL16Z8_STARTUP and b[3][0][49]==0 and a[3][0][49]==1
    b[3][0][49]=1
    assert a==b,(name,'unexpected startup record delta')


def main():
    from gal16z8_simple_feedback import corrected
    from gal16z8_simple_input import corrected_input
    bindir=Path(sys.argv[1]).resolve();library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    controls=('g16z8ma','g16z8s','g16z8malcc','g16z8slcc')
    names=(*GAL16Z8_STARTUP,*controls)
    archive_data=devcompile.compile_directory(ROOT/'devices',list(names),hardware=False)
    originals={e['name']:e['image'] for e in catalog.entries(archive_data)}
    expected_controls={name:originals[name] for name in controls}
    for name in ('g16z8s','g16z8slcc'):
        rows=corrected(catalog.records(originals[name]))
        if name.endswith('lcc'):corrected_input(rows)
        expected_controls[name]=binary.image(rows)
    defaults={e['name']:e['image'] for e in catalog.entries(library.read_bytes())}
    selected={e['name']:e['image'] for e in catalog.entries(devcompile.compile_directory(ROOT/'devices',list(names)))}
    assert all(defaults[name]==selected[name] for name in names)
    checks=designs=0
    with tempfile.TemporaryDirectory(prefix='gal16z8-startup-') as temp:
        root=Path(temp);archive=root/'archive.dl';archive.write_bytes(archive_data)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1;assert p.returncode==expected,(work.name,args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        for name in names:
            for lib in (archive,library):
                image=root/'loaded.image';run('devlib_read_test',[lib,name,image],root)
                if lib==library:assert image.read_bytes()==defaults[name]
                elif name in GAL16Z8_STARTUP:check_gal16z8_startup_records(image.read_bytes(),originals[name],name)
                else:assert image.read_bytes()==expected_controls[name]
                repaired=root/'repaired.dl';repaired.write_bytes(catalog.pack_library([dict(name=name,image=image.read_bytes())]))
                expected=image.read_bytes();run('devlib_read_test',[repaired,name,image],root);assert image.read_bytes()==expected
            if name in controls:continue
            for offset,value in [(8,20),(9,1),(2,1),(3,1),(21,148),(25,7),(26,1),(27,7),(29,63),(47,1),(49,2)]:
                records=catalog.records(originals[name]);records[3][0][offset]=value;expected=binary.image(records)
                malformed=root/'guard.dl';malformed.write_bytes(catalog.pack_library([dict(name=name,image=expected)]))
                output=root/'guard.image';run('devlib_read_test',[malformed,name,output],root)
                assert output.read_bytes()==expected,(name,offset,value)
            pin=lambda p:DIP_TO_LCC[p] if name.endswith('lcc') else p
            for phase in (0,1):
                work=root/f'{name}-{phase}';work.mkdir();maps=[]
                negative=[(i+phase)%2 for i in range(8)]
                body=f'Name test;Device {name};pin {pin(1)}=clk;pin {pin(3)}=a;pin {pin(13)}=disable;'
                for i in range(8):body+=f'pin {pin(22-i)}={"!" if negative[i] else ""}q{i};q{i}.d=a;'
                for label,lib in [('archive',archive),('default',library)]:
                    d=work/label;d.mkdir();(d/'test.pld').write_text(body.replace(';',';\n'))
                    run('cupl',['-jam0','-u',lib,'test.pld'],d);maps.append(fuses(d/'test.jed'))
                    # The fixed output inverter makes every physical pad high
                    # after power-on reset, regardless of the programmed XOR.
                    logical=[1-n for n in negative];vectors=[]
                    for ck,a,disabled in [('0',0,0),('0',1,0),('0',0,1),('C',0,1),('0',1,0),('C',1,0),('0',0,0),('C',0,0)]:
                        if ck=='C':logical=[a]*8
                        vectors.append(f'{ck}{a}{disabled}'+('Z'*8 if disabled else ''.join('LH'[v] for v in logical)))
                    header='ORDER:clk,a,disable,'+','.join(f'q{i}' for i in range(8))+';\nVECTORS:\n'
                    (d/'test.si').write_text(header+'\n'.join(vectors)+'\n')
                    for mode in ('-l','-fl'):run('csim',[mode,'-u',lib,'test'],d)
                    wrong=vectors.copy();wrong[0]=wrong[0][:3]+('H' if wrong[0][3]=='L' else 'L')+wrong[0][4:]
                    (d/'test.si').write_text(header+'\n'.join(wrong)+'\n')
                    for mode in ('-l','-fl'):assert 'user expected' in run('csim',[mode,'-u',lib,'test'],d,1)
                    args=['-d',name,'-u',lib]
                    listing=run('jedcompare',[*args,'--list-state','test.jed'],d)
                    assert set(re.findall(r'^R(\d+)=(\w+)',listing,re.M))=={(str(pin(22-i)),'0') for i in range(8)},listing
                    preload=','.join(f'R{pin(22-i)}=1' for i in range(8))
                    assert 'Not equivalent:' in run('jedcompare',[*args,'--sequential','--preload-left',preload,'test.jed','test.jed'],d,1)
                    assert 'Equivalent:' in run('jedcompare',[*args,'--sequential','--preload-left',preload,'--preload-right',preload,'test.jed','test.jed'],d)
                    designs+=1
                assert maps[0]==maps[1]
    print(f'PASS: {designs} ispGAL16Z8 startup designs, {checks} checks')


if __name__=='__main__':main()
