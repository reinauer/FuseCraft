#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""ATV5000 input latches are transparent low and capture on a rising edge."""
import itertools
import os
from pathlib import Path
import subprocess
import sys
import tempfile

PINS = [*range(4,16),17,18,19,*range(21,32),*range(38,50),51,52,53,*range(55,66)]


def main():
    bindir=Path(sys.argv[1]).resolve()
    library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    count=0
    with tempfile.TemporaryDirectory(prefix='atv5000-latch-') as tmp:
        work=Path(tmp)
        def run(tool,args,code=0):
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,
                             capture_output=True,text=True,timeout=30)
            assert p.returncode==code,(pin,ext,driven,p.stdout,p.stderr)
            return p.stdout
        for index,ext,driven in itertools.product(range(52),('lq','iol'),(0,1)):
            if bool(driven) != (ext=='iol'): continue
            pin=PINS[index];other=PINS[(index+13)%52];clock=[1,34,35,68][index//13]
            source=2 if clock!=2 else 32
            (work/'test.pld').write_text(f'Name test;Device v5000;pin {clock}=clk;pin {pin}=p;'
                f'pin {other}=y;'+(f'pin {source}=a;p=a;' if driven else '')+f'y=p.{ext};')
            run('cupl',['-jaxm1','-u',library,'test.pld'])
            vectors=['00L','01H','11H','10H','00L','10L','11L','01H']
            order='clk,'+('a' if driven else 'p')+',y'
            (work/'test.si').write_text('ORDER:'+order+';\nVECTORS:\n'+'\n'.join(vectors)+'\n')
            run('csim',['-l','-u',library,'test'])
            vectors[-1]='01L'
            (work/'test.si').write_text('ORDER:'+order+';\nVECTORS:\n'+'\n'.join(vectors)+'\n')
            assert 'user expected' in run('csim',['-l','-u',library,'test'],1)
            count+=1
    print(f'PASS: {count} input-latch configurations and negative controls')


if __name__=='__main__':main()
