#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check PAL22VP10 register feedback selectors against independent maps."""
import itertools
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
from devlang import catalog
from defects import fuses

DIP_TO_LCC=[0,2,3,4,5,6,7,9,10,11,12,13,14,16,17,18,19,20,21,23,24,25,26,27,28]
ENABLE_ROWS=[1,10,21,34,49,66,83,98,111,122]


def row(bits,number,*columns):
    bits[number*44:(number+1)*44]=[1]*44
    for column in columns:bits[number*44+column]=0


def main():
    bindir=Path(sys.argv[1]).resolve();library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    archive_data=devcompile.compile_directory(ROOT/'devices',['p22vp10','p22vp10lcc'],hardware=False)
    entries={e['name']:e['image'] for e in catalog.entries(archive_data)}
    checks=designs=0
    with tempfile.TemporaryDirectory(prefix='pal22vp10-register-') as temp:
        root=Path(temp);archive=root/'archive.dl';archive.write_bytes(archive_data)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1;assert p.returncode==expected,(work.name,args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        for device in ('p22vp10','p22vp10lcc'):
            pin=lambda p:DIP_TO_LCC[p] if device.endswith('lcc') else p
            # All original bytes survive except the ten reviewed S2 values.
            image=root/f'{device}.image';run('devlib_read_test',[archive,device,image],root)
            expected=bytearray(entries[device]);count=struct.unpack_from('<H',expected,6*20+4)[0]
            start=struct.unpack_from('<I',expected,6*20+8)[0];changed=[]
            for i in range(count):
                p=start+16*i
                if expected[p+4]==34:
                    assert expected[p+10:p+12]==bytes([1,1])
                    expected[p+10]=0;changed.append(p+10)
            assert len(changed)==10 and image.read_bytes()==expected
            repaired=root/f'{device}.dl';repaired.write_bytes(catalog.pack_library([dict(name=device,image=bytes(expected))]))
            run('devlib_read_test',[repaired,device,image],root);assert image.read_bytes()==expected
            for mc,negative,alias in itertools.product(range(10),(0,1),('', '.dfb','.io')):
                work=root/f'{device}-{mc}-{negative}-{alias or "plain"}';work.mkdir()
                other=(mc+1)%10
                body=f'Name test;Device {device};pin {pin(1)}=clk;pin {pin(2)}=a;pin {pin(3)}=en;pin {pin(4)}=rst;pin {pin(5)}=pre;'
                body+=f'pin {pin(23-mc)}={"!" if negative else ""}q;pin {pin(23-other)}=y;q.d=a;q.oe=en;q.ar=rst;q.sp=pre;y=q{alias};'
                (work/'test.pld').write_text(body.replace(';',';\n'))
                run('cupl',['-jam0','-u',library,'test.pld'],work);bits=fuses(work/'test.jed')
                expected=[0]*5838
                row(expected,0,12);row(expected,131,16)
                row(expected,ENABLE_ROWS[mc],8);row(expected,ENABLE_ROWS[mc]+1,4)
                row(expected,ENABLE_ROWS[other]);row(expected,ENABLE_ROWS[other]+1,2+4*mc+(negative if alias=='.io' else 1))
                expected[5808+2*mc:5810+2*mc]=[1-negative,0]
                expected[5808+2*other:5810+2*other]=[1,1];expected[5828+mc]=int(alias=='.io')
                assert bits==expected,(device,mc,negative,alias,[i for i,(a,b) in enumerate(zip(bits,expected)) if a!=b])
                vectors=[];state=0
                for ck,a,en,rst,pre,external in [('0',0,1,0,0,0),('C',1,1,0,0,0),('0',0,0,0,0,0),
                        ('0',0,0,0,0,1),('0',1,1,1,0,0),('C',0,1,0,1,0),('C',0,1,0,0,0)]:
                    if rst:state=0
                    elif ck=='C':state=1 if pre else a
                    q='LH'[state] if en else (str(external) if alias=='.io' else 'Z')
                    y=external if alias=='.io' and not en else state
                    vectors.append(f'{ck}{a}{en}{rst}{pre}{q}'+'LH'[y])
                (work/'test.si').write_text('ORDER:clk,a,en,rst,pre,q,y;\nVECTORS:\n'+'\n'.join(vectors)+'\n')
                for flags in ('-l','-fl'):run('csim',[flags,'-u',library,'test'],work)
                designs+=1
    print(f'PASS: {designs} PAL22VP10 register-feedback maps, {checks} checks')


if __name__=='__main__':main()
