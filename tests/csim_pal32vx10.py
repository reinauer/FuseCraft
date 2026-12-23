#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Decode PAL32VX10 raw maps against an independent physical-array oracle.

Usage: csim_pal32vx10.py <bindir> [dip|lcc]
Both packages by default; ctest runs each package as a test of its own,
so that the two halves run side by side.
"""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_pal32vx10_bypass import INPUTS,OUTPUTS,STARTS,COUNTS,settle
from csim_fixed_pal import DIP24_TO_LCC

ROOT=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/'tools'))
from devlang import binary,catalog


def row(bits,number,*columns):
    bits[64*number:64*(number+1)]=[1]*64
    for c in columns:bits[64*number+c]=0


def blank(phase=0):
    bits=[0]*9728+[(i+phase)%2 for i in range(10)]
    for first in STARTS:row(bits,first)
    return bits


def write_map(path,bits,name,pins):
    path.write_text('\x02'+(f'Device {name}\n'if name else'raw\n')+
                    f'*QF{len(bits)}*QP{pins}*L0 '+''.join(map(str,bits))+'*\x030000\n')


def main():
    bindir=Path(sys.argv[1]).resolve();library=bindir.parent/'share/fusecraft/fusecraft.dl'
    packages=sys.argv[2:]or['dip','lcc']
    assert set(packages)<={'dip','lcc'},packages
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    checks=maps=vectors_checked=0
    with tempfile.TemporaryDirectory(prefix='pal32-raw-')as temp:
        root=Path(temp)
        def run(tool,args,work,expected=0,timeout=60):
            nonlocal checks
            exe=bindir/(tool+('.exe'if os.name=='nt'else''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=timeout)
            checks+=1;assert p.returncode==expected,(work.name,args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        for lcc in [package=='lcc'for package in packages]:
            name='p32vx10'+('lcc'if lcc else'');pins=28 if lcc else 24
            physical=lambda p:DIP24_TO_LCC[p]if lcc else p
            work=root/name;work.mkdir()
            def simulate(bits,steps,negative=False):
                nonlocal maps,vectors_checked
                write_map(work/'test.jed',bits,name,pins)
                order=[p for p,c in INPUTS]+OUTPUTS
                state=[1]*10;previous=0;vectors=[]
                for values in steps:
                    external={p:0 for p,c in INPUTS};external.update(values)
                    # at the edge the array still sees the clock pin
                    # at its level before it; the preset then follows
                    # the new level
                    data,out,reset,preset=settle(bits,state,{**external,1:previous})
                    if preset:state=[1]*10
                    elif external[1]and not previous:state=[0]*10 if reset else data
                    if settle(bits,state,external)[3]:state=[1]*10
                    previous=external[1]
                    data,out,reset,preset=settle(bits,state,external)
                    vector=''.join('X'if external[p]is None else str(external[p])for p,c in INPUTS)
                    vector+=''.join(str(external[p])if p in external else
                                    'X'if value is None else value if value=='Z'else'LH'[value]
                                    for p,value in zip(OUTPUTS,out))
                    vectors.append(vector)
                header='ORDER:'+','.join('P'+str(physical(p))for p in order)+';\nVECTORS:\n'
                valid=header+'\n'.join(vectors)+'\n';(work/'test.si').write_text(valid)
                args=['-fl','-u',library,'test']
                text=run('csim',args,work)
                assert len(re.findall(r'^\d{4}:',text,re.M))==len(vectors)
                maps+=1;vectors_checked+=len(vectors)
                if negative:
                    wrong=vectors.copy();index=next(i for i,c in enumerate(wrong[-1])if c in'LH')
                    wrong[-1]=wrong[-1][:index]+('H'if wrong[-1][index]=='L'else'L')+wrong[-1][index+1:]
                    (work/'test.si').write_text(header+'\n'.join(wrong)+'\n')
                    assert 'user expected'in run('csim',args,work,1)
                    (work/'test.si').write_text(valid)
            # Every physical row, dedicated literal and cell polarity.
            for number,(pin,col),inverse in itertools.product(range(152),INPUTS,(0,1)):
                bits=blank((number+inverse)%2);row(bits,number,col+inverse)
                steps=[{1:ck,**({pin:a}if pin!=1 else{})}for ck,a in
                       [(0,0),(1,0),(0,1),(1,1),(0,0),(1,0)]]
                simulate(bits,steps,negative=number%23==0 and pin==2 and inverse==0)
            # Separate register and pad feedback, disabled externally
            # driven pads, both selector values and both feedback senses.
            for source,phase,pad,inverse in itertools.product(range(10),(0,1),(False,True),(0,1)):
                target=(source+1)%10;bits=blank(phase)
                row(bits,STARTS[source]+2,6);row(bits,STARTS[source],12)
                row(bits,STARTS[source]+1,18)
                row(bits,STARTS[target]+1)
                row(bits,STARTS[target]+2,6*source+(4 if pad else 2)+inverse)
                steps=[{1:ck,2:a,3:oe,4:byp,**({OUTPUTS[source]:external}if external is not None else{})}
                       for ck,a,oe,byp,external in
                       [(0,0,1,0,None),(1,0,1,0,None),(0,1,1,1,None),
                        (0,1,1,0,None),(1,1,1,1,None),(0,0,1,0,None),
                        (0,0,0,0,0),(0,0,0,0,1),(0,0,1,0,None),
                        (0,0,1,None,None),(0,1,1,None,None),(0,0,1,0,None)]]
                simulate(bits,steps,negative=True)
            # Numbered nodes observe raw Q, sharing the physical output's
            # storage even when polarity differs or the pad is disabled.
            for phase in (0,1):
                bits=blank(phase)
                for i,first in enumerate(STARTS):
                    row(bits,first,12);row(bits,first+2,6+i%2)
                write_map(work/'test.jed',bits,name,pins)
                state=[1]*10;previous=0;vectors=[]
                for ck,a,en in [(0,0,1),(1,0,1),(0,1,0),(1,1,0),(0,0,1)]:
                    if ck and not previous:state=[a^i%2 for i in range(10)]
                    previous=ck
                    vectors.append(f'{ck}{a}{en}'+''.join('LH'[q]for q in state)+
                                   ''.join('Z'if not en else'LH'[q^1^bits[9728+i]]for i,q in enumerate(state)))
                aliases=[34-i+(4 if lcc else 0)for i in range(10)]
                order=[physical(1),physical(2),physical(3),*aliases,*map(physical,OUTPUTS)]
                (work/'test.si').write_text('ORDER:'+','.join('P'+str(p)for p in order)+';\nVECTORS:\n'+'\n'.join(vectors)+'\n')
                run('csim',['-fl','-u',library,'test'],work);maps+=1;vectors_checked+=len(vectors)
            # Equivalent D implementations retain ten real flip-flops,
            # even when bypass is constant. Prove shared arbitrary preload
            # as well as configured power-up, and reject a polarity change.
            left,right=blank(1),blank(1)
            for first in STARTS:
                row(left,first+2,6);row(left,first+3,12)
                row(right,first+3,6,13);row(right,first+4,7,12)
            for label,bits in [('left',left),('right',right)]:write_map(work/(label+'.jed'),bits,name,pins)
            state=run('jedcompare',['--list-state','left.jed'],work)
            names=re.findall(r'^(R\d+)=1$',state,re.M)
            assert set(names)=={'R'+str(physical(p))for p in OUTPUTS},state
            seed=','.join(f'{n}=s{i}'for i,n in enumerate(names))
            for preload in ([],['--preload-left',seed,'--preload-right',seed]):
                # All 1,024 shared initial states also run under O0
                # sanitizers; keep their proof allowance separate.
                text=run('jedcompare',['--sequential','--max-states','100000',
                                      '--max-transitions','2000000',*preload,'left.jed','right.jed'],work,
                         timeout=240 if preload else 60)
                assert 'Equivalent:'in text
            changed=right.copy();changed[-1]^=1;write_map(work/'different.jed',changed,name,pins)
            assert 'Not equivalent:'in run('jedcompare',['--sequential','left.jed','different.jed'],work,1)
            assert 'sequential'in run('jedcompare',['left.jed','right.jed'],work,2).lower()
            # Admission requires the exact interface and hardware package.
            # JEDEC QP is strict for proof; interactive package overrides
            # intentionally remain available to csim.
            simulate(left,[{1:0},{1:1},{1:0,2:1}])
            for bits in (left[:-1],left+[0]):
                write_map(work/'test.jed',bits,name,pins)
                text=run('csim',['-fl','-u',library,name,'test'],work,1)
                assert f'has {len(bits)} fuses, device {name} has 9738'in text
            write_map(work/'test.jed',left,'',pins)
            assert 'no device for JEDEC'in run('csim',['-fl','-u',library,'test'],work,1)
            write_map(work/'test.jed',left,name,24 if lcc else 28)
            run('csim',['-fl','-u',library,name,'test'],work)
            assert 'has QP'in run('jedcompare',['test.jed','test.jed'],work,2)
            image=next(e['image']for e in catalog.entries(library.read_bytes())if e['name']==name)
            for offset,value in [(8,24 if lcc else 28),(9,1)]:
                records=catalog.records(image);records[3][0][offset]=value
                fixture=work/'mutant.dl';fixture.write_bytes(catalog.pack_library([dict(name=name,image=binary.image(records))]))
                write_map(work/'test.jed',left,name,pins)
                # Package pins occupy byte 8; byte 9 is unrelated PROM metadata.
                text=run('csim',['-fl','-u',fixture,name,'test'],work,1 if offset == 8 else 0)
                if offset == 8:
                    assert 'device cannot be simulated from a JEDEC file'in text,text
    print(f'PASS: {maps} PAL32VX10 raw maps, {vectors_checked} independent vectors, {checks} checks')


if __name__=='__main__':main()
