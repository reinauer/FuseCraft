#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL22VP10 S2 is ignored in combinational mode, for both packages."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

# TI Programmable Logic Data Book (1990), pp. 2-328 through 2-330.
# The numbered diagram assigns 132 rows of 44 fuses and 20 mode bits.
# The catalog places the ten S2 bits immediately after those mode bits.
DIP_TO_LCC = [0,2,3,4,5,6,7,9,10,11,12,13,14,16,17,18,19,20,21,23,24,25,26,27,28]
CAPACITIES = [8,10,12,14,16,16,14,12,10,8]
ENABLE_ROWS = [1,10,21,34,49,66,83,98,111,122]


def blank():
    bits=[0]*5838
    for mc in range(10):bits[5808+2*mc:5810+2*mc]=[1,1]
    return bits


def row(bits,number,*columns):
    bits[number*44:(number+1)*44]=[1]*44
    for column in columns:bits[number*44+column]=0


def write_map(path,bits,npins):
    path.write_text(f'\x02raw*QF5838*QP{npins}*L0 '+''.join(map(str,bits))+'*\x030000\n')


def main():
    bindir=Path(sys.argv[1]).resolve();library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    checks=0
    with tempfile.TemporaryDirectory(prefix='pal22vp10-feedback-') as tmp:
        root=Path(tmp)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=45)
            checks+=1;assert p.returncode==expected,(work.name,args,p.returncode,p.stdout,p.stderr)
            return p.stdout+p.stderr
        for device in ('p22vp10','p22vp10lcc'):
            lcc=device.endswith('lcc');pin=lambda p:DIP_TO_LCC[p] if lcc else p
            for mc,registered,positive,s2 in itertools.product(range(10),(0,1),(0,1),(0,1)):
                other=(mc+1)%10;work=root/f'{device}-{mc}-{registered}-{positive}-{s2}';work.mkdir()
                bits=blank();bits[5808+2*mc:5810+2*mc]=[positive,1-registered];bits[5828+mc]=s2
                row(bits,ENABLE_ROWS[mc],12);row(bits,ENABLE_ROWS[mc]+CAPACITIES[mc],4)
                row(bits,ENABLE_ROWS[other]);row(bits,ENABLE_ROWS[other]+1,2+4*mc)
                row(bits,0,8);row(bits,131,16)
                write_map(work/'test.jed',bits,28 if lcc else 24)
                state=previous=0;vectors=[]
                events=[(ck,a,rst,en,pre,external) for a,en,external in itertools.product((0,1),repeat=3)
                        for ck,rst,pre in [(0,0,0),(1,0,0),(0,0,0),(0,1,0),(0,0,1),(1,0,1)]]
                for ck,a,rst,en,pre,external in events:
                    if rst:state=0
                    elif ck and not previous:state=1 if pre else a
                    previous=ck;value=(state if registered else a)^(1-positive)
                    physical=value if en else external
                    feedback=1-state if registered and not s2 else physical
                    vectors.append(f'{ck}{a}{rst}{en}{pre}'+('LH'[value] if en else str(external))+'LH'[feedback])
                order=','.join(f'P{pin(p)}' for p in (1,2,3,4,5,23-mc,23-other))
                header=f'ORDER:{order};\nVECTORS:\n'
                (work/'test.si').write_text(header+'\n'.join(vectors)+'\n')
                output=run('csim',['-fl','-u',library,device,'test'],work)
                assert len(re.findall(r'^\d{4}:',output,re.M))==len(vectors),output
                wrong=vectors.copy();wrong[-1]=wrong[-1][:-1]+('H' if wrong[-1][-1]=='L' else 'L')
                (work/'test.si').write_text(header+'\n'.join(wrong)+'\n')
                assert 'user expected' in run('csim',['-fl','-u',library,device,'test'],work,1)
                # Toggling S2 on a combinational cell must neither invent
                # storage nor change its machine. Keep feedback driven for
                # equivalence; a released, undriven pad is indeterminate.
                if not registered:
                    args=['-d',device,'-u',library]
                    listing=run('jedcompare',[*args,'--list-state','test.jed'],work)
                    assert not re.search(r'^R\d+=',listing,re.M),listing
                    row(bits,ENABLE_ROWS[mc])
                    write_map(work/'test.jed',bits,28 if lcc else 24)
                    bits[5828+mc]^=1;write_map(work/'other.jed',bits,28 if lcc else 24)
                    assert 'Equivalent:' in run('jedcompare',[*args,'--sequential','test.jed','other.jed'],work)
                    # A real changed data literal still needs a counterexample.
                    row(bits,ENABLE_ROWS[mc]+CAPACITIES[mc],5)
                    write_map(work/'different.jed',bits,28 if lcc else 24)
                    assert 'Not equivalent:' in run('jedcompare',[*args,'--sequential','test.jed','different.jed'],work,1)
    print(f'PASS: {checks} PAL22VP10 feedback checks across both packages')


if __name__=='__main__':main()
