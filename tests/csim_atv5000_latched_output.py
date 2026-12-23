#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Feedback latches capture physical pads without changing their drivers."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

PINS=[*range(4,16),17,18,19,*range(21,32),*range(38,50),51,52,53,*range(55,66)]


def main():
    bindir=Path(sys.argv[1]).resolve()
    library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    count=0
    with tempfile.TemporaryDirectory(prefix='atv5000-latched-output-') as tmp:
        work=Path(tmp)
        def run(tool,args,code=0):
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,
                             capture_output=True,text=True,timeout=30)
            assert p.returncode==code,(pin,kind,low,p.stdout,p.stderr)
            return p.stdout
        for mc,kind,low in itertools.product(range(52),('d','t'),(0,1)):
            pin=PINS[mc];other=PINS[(mc+13)%52];q=mc//13
            clock=[2,32,36,66][q];latch=[1,34,35,68][q]
            data,enable=[p for p in [1,2,34,35,36,66] if p not in (clock,latch)][:2]
            (work/'test.pld').write_text(f'Name test;Device v5000;pin {clock}=clk;pin {latch}=le;'
                f'pin {data}=a;pin {enable}=en;pin {pin}={"!" if low else ""}p;'
                f'pin {other}=y;p.{kind}=a;p.oe=en;y=p.iol;')
            run('cupl',['-jaxm1','-u',library,'test.pld'])
            state=hold=previous=0;vectors=[]
            for ck,le,a,en in [(0,0,0,1),(1,0,1,1),(0,1,0,1),(1,1,1,1),
                    (0,0,0,1),(1,0,1,1),(0,1,0,0),(1,1,1,0),(0,0,0,1)]:
                if ck and not previous:state=state^a if kind=='t' else a
                previous=ck
                if le==0:hold=state
                pad='LH'[state] if en else 'Z'
                vectors.append(f'{ck}{le}{a}{en}'+pad+'LH'[hold])
            si=work/'test.si';si.write_text('ORDER:clk,le,a,en,p,y;\nVECTORS:\n'+'\n'.join(vectors)+'\n')
            run('csim',['-l','-u',library,'test'])
            vectors[-1]=vectors[-1][:-1]+('L' if hold else 'H')
            si.write_text('ORDER:clk,le,a,en,p,y;\nVECTORS:\n'+'\n'.join(vectors)+'\n')
            assert 'user expected' in run('csim',['-l','-u',library,'test'],1)
            count+=1
    print(f'PASS: {count} registered pad-latch configurations and negative controls')


if __name__=='__main__':main()
