#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL18P8/U8 geometry, modes and controls from independent fuse maps."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from defects import fuses

# AMD AmPAL18P8, diagram 05799A-7; AMD/MMI PALC18U8Q,
# publication 10267 rev A, figures 1, 2 and 6.
INPUTS = {
    'p18p8': {1: 2, 2: 0, 3: 4, 4: 8, 5: 12, 6: 16, 7: 20, 8: 24, 9: 28, 11: 30},
    'p18u8': {1: 32, 2: 0, 3: 4, 4: 8, 5: 12, 6: 16, 7: 20, 8: 24, 9: 28, 11: 34},
}
FEEDBACK = {'p18p8': [32, 6, 10, 14, 18, 22, 26, 34], 'p18u8': list(range(2, 31, 4))}


def row(bits, term, *columns):
    bits[term*36:(term+1)*36] = [1]*36
    for column in columns:
        bits[term*36+column] = 0


def mode(bits, mc, registered=0, positive=1, pin_enable=0):
    if len(bits) == 2600:
        bits[2592+mc] = positive
    else:
        bits[2664+mc], bits[2672+mc], bits[2680+mc] = 1-registered, positive, pin_enable


def blank(device):
    bits = [0]*(2600 if device == 'p18p8' else 2688)
    for mc in range(8):
        mode(bits, mc)
    return bits


def write_map(path, bits, device=''):
    heading=f'Device {device}\n' if device else ''
    path.write_text(f'\x02{heading}*QF{len(bits)}*QP20*L0 ' + ''.join(map(str,bits)) + '*\x030000\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent/'share/fusecraft/fusecraft.dl'
    env = dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='pal18pu-') as tmp:
        root = Path(tmp)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe = bindir/(tool+('.exe' if os.name=='nt' else ''))
            p = subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=60)
            checks += 1
            assert p.returncode == expected,(work.name,args,p.returncode,p.stdout,p.stderr)
            return p.stdout+p.stderr
        def simulate(work,device,order,vectors,flags='-fl'):
            si=work/'test.si';header='ORDER:'+','.join(order)+';\nVECTORS:\n'
            si.write_text(header+'\n'.join(vectors)+'\n')
            args=[flags,'-u',library,device,'test']
            text=run('csim',args,work)
            assert len(re.findall(r'^\d{4}:',text,re.M))==len(vectors),text
            wrong=vectors.copy();assert wrong[-1][-1] in 'LH'
            wrong[-1]=wrong[-1][:-1]+('H' if wrong[-1][-1]=='L' else 'L')
            si.write_text(header+'\n'.join(wrong)+'\n')
            assert 'user expected' in run('csim',args,work,1)

        for device in INPUTS:
            universal=device=='p18u8'
            for mc,registered,positive,pin_enable in itertools.product(range(8),range(2 if universal else 1),(0,1),range(2 if universal else 1)):
                work=root/f'{device}-mode-{mc}-{registered}-{positive}-{pin_enable}';work.mkdir()
                other=(mc+1)%8;bits=blank(device);mode(bits,mc,registered,positive,pin_enable)
                row(bits,mc*9,12);row(bits,mc*9+1,0);row(bits,mc*9+2,4,9)
                row(bits,other*9);row(bits,other*9+1,FEEDBACK[device][mc])
                if universal:row(bits,72,16);row(bits,73,20)
                write_map(work/'test.jed',bits)
                state=previous=0;vectors=[]
                steps=[(ck,a,b,c,en,dis,0,0) for a,b,c,en,dis in itertools.product((0,1),repeat=5) for ck in (0,1,0)]
                if universal:steps += [(0,0,0,0,1,0,1,0),(0,0,0,0,1,0,0,0),(0,0,0,0,1,0,0,1),
                                      (1,0,0,0,1,0,0,1),(0,0,0,0,1,0,0,0),(1,1,0,0,1,0,1,1)]
                for ck,a,b,c,en,dis,rst,pre in steps:
                    data=a|(b&(1-c))
                    if rst:state=0
                    elif ck and not previous:state=1 if pre else data
                    previous=ck;value=(state if registered else data)^(1-positive)
                    enabled=1-dis if pin_enable else en;external=a^b^c
                    shown='LH'[value] if enabled else 'Z' if registered else str(external)
                    feedback=1-state if registered else value if enabled else external
                    inputs=(ck,a,b,c,en,dis,rst,pre) if universal else (a,b,c,en)
                    vectors.append(''.join(map(str,inputs))+shown+'LH'[feedback])
                pins=(1,2,3,4,5,11,6,7) if universal else (2,3,4,5)
                simulate(work,device,[f'P{p}' for p in (*pins,19-mc,19-other)],vectors)
            # Every data row and dedicated input, in both literal senses.
            work=root/f'{device}-rows';work.mkdir()
            for mc,term,(pin,column),inverse in itertools.product(range(8),range(1,9),INPUTS[device].items(),(0,1)):
                bits=blank(device);row(bits,mc*9);row(bits,mc*9+term,column+inverse)
                write_map(work/'test.jed',bits)
                simulate(work,device,[f'P{pin}',f'P{19-mc}'],[str(a)+'LH'[a^inverse] for a in (0,1,0)])
            for literals,value in (((),1),((0,1),0)):
                bits=blank(device);row(bits,0);row(bits,1,*literals);write_map(work/'test.jed',bits)
                simulate(work,device,['P19'],['LH'[value]])
            # All physical feedback inputs, both literal senses, remain
            # usable with their source output disabled.
            for mc,inverse in itertools.product(range(8),(0,1)):
                other=(mc+1)%8;bits=blank(device);row(bits,other*9)
                row(bits,other*9+1,FEEDBACK[device][mc]+inverse);write_map(work/'test.jed',bits)
                simulate(work,device,[f'P{19-mc}',f'P{19-other}'],[str(a)+'LH'[a^inverse] for a in (0,1,0)])
            # Changed covers prove equal; polarity changes produce a
            # counterexample. U8 also proves all shared initial states.
            for registered in range(2 if universal else 1):
                work=root/f'{device}-proof-{registered}';work.mkdir()
                bits=blank(device)
                for mc in range(8):mode(bits,mc,registered);row(bits,mc*9);row(bits,mc*9+1,0)
                write_map(work/'left.jed',bits)
                for mc in range(8):
                    bits[(mc*9+1)*36:(mc*9+2)*36]=[0]*36
                    row(bits,mc*9+2,0,4);row(bits,mc*9+3,0,5)
                write_map(work/'right.jed',bits)
                args=['-d',device,'-u',library,*(['--sequential'] if registered else [])]
                assert 'Equivalent:' in run('jedcompare',[*args,'left.jed','right.jed'],work)
                if registered:
                    listing=run('jedcompare',['-d',device,'-u',library,'--list-state','left.jed'],work)
                    assert set(re.findall(r'^(R\d+)=0$',listing,re.M))=={f'R{p}' for p in range(12,20)},listing
                    preload=','.join(f'R{p}=init{p}' for p in range(12,20))
                    text=run('jedcompare',[*args,'--preload-left',preload,'--preload-right',preload,'left.jed','right.jed'],work)
                    assert '256 initial assignments' in text,text
                    assert 'Step 0:' in run('jedcompare',[*args,'--preload-left','R19=0','--preload-right','R19=1','left.jed','left.jed'],work,1)
                bits[2672 if universal else 2592]^=1;write_map(work/'right.jed',bits)
                assert 'Not equivalent' in run('jedcompare',[*args,'left.jed','right.jed'],work,1)
            # All declarations, output modes, and default/explicit enables
            # must agree between compiler ABS and independently decoded JED.
            for mc,low,registered,explicit in itertools.product(range(8),(0,1),range(2 if universal else 1),range(3 if universal else 2)):
                work=root/f'{device}-compiled-{mc}-{low}-{registered}-{explicit}';work.mkdir()
                source=f'Name test;Device {device};pin 1=clk;pin 2=a;pin 3=en;pin 4=rst;pin 5=pre;pin 11=disable;pin {19-mc}={"!" if low else ""}q;'
                source+=f'q{".d" if registered else ""}=a;'
                if registered:source+='q.ar=rst;q.sp=pre;'
                if explicit==1:source+='q.oe=en;'
                if explicit==2:source+='q.oemux=disable;'
                (work/'test.pld').write_text(source);run('cupl',['-jaxm0','-u',library,'test.pld'],work)
                bits=fuses(work/'test.jed')
                assert bits[(2672 if universal else 2592)+mc]==1-low
                if universal:
                    assert bits[2664+mc]==1-registered
                    assert bits[2680+mc]==int(explicit==2),(mc,low,registered,explicit,bits[2664:])
                state=0;vectors=[]
                for ck,a,en,dis,rst,pre in [('0',0,1,0,0,0),('C',1,1,0,0,0),('0',0,0,1,0,0),
                         ('C',0,0,0,0,0),('0',1,1,1,1,0),('0',0,1,0,0,1),('C',0,1,0,0,1),('0',0,1,0,0,0)]:
                    if rst:state=0
                    elif ck=='C':state=1 if pre else a
                    enabled=en if explicit==1 else 1-dis if explicit==2 else 1
                    value=state if registered else a
                    vectors.append(f'{ck if universal else 0}{a}{en}{dis}{rst}{pre}'+('LH'[value] if enabled else 'Z'))
                for flags in ('-l','-fl'):simulate(work,device,['clk','a','en','disable','rst','pre','q'],vectors,flags)
        # QF2688 also names a different shared-product architecture.
        work=root/'ambiguous';work.mkdir();bits=blank('p18u8');write_map(work/'test.jed',bits)
        (work/'test.si').write_text('ORDER:P2;\nVECTORS:\n0\n')
        assert 'require a device name' in run('csim',['-fl','-u',library,'test'],work,1)
        run('jedcompare',['-u',library,'test.jed','test.jed'],work,2)
        write_map(work/'test.jed',bits,'p18u8')
        run('csim',['-fl','-u',library,'test'],work)
    print(f'PASS: {checks} PAL18P8/U8 simulation and equivalence checks')


if __name__=='__main__':main()
