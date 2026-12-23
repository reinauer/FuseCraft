#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compiled IFL fault IDs follow interleaved AND/OR physical row addresses."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from defects import fuses


def main():
    bindir=Path(sys.argv[1]).resolve()
    library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL',None)
    checks=0
    with tempfile.TemporaryDirectory(prefix='pla-faults-') as temp:
        root=Path(temp)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1
            assert p.returncode==expected,(work.name,args,p.returncode,p.stdout,p.stderr)
            return p.stdout+p.stderr
        # Physical pin/row layouts from the Signetics logic diagrams.
        devices=[('f100',48,32,8,[9,8,7,6,5,4,3],18),
                 ('f153',32,36,10,[1,2,3,4,5,6,7],19),
                 ('f161',48,24,8,[7,6,5,4,3,2,23],16),
                 ('f173',32,44,10,[1,2,3,4,5,6,7],23),
                 ('f173lcc',32,44,10,[1,2,3,4,6,7,8],27)]
        for name,rows,width,or_width,pins,output in devices:
            work=root/name;work.mkdir()
            values=[v for v in range(128) if v.bit_count()%2][:rows]
            cubes=[' & '.join(('' if v>>i&1 else '!')+f'a{i}' for i in range(7)) for v in values]
            source=f'Name test;Device {name};\n'+''.join(f'pin {p}=a{i};\n' for i,p in enumerate(pins))
            source+=f'pin {output}=q;\nq='+' #\n'.join(cubes)+';\n'
            (work/'test.pld').write_text(source)
            run('cupl',['-jam0','-u',library,'test.pld'],work)
            bits=fuses(work/'test.jed');stride=width+or_width
            header='ORDER:'+','.join([f'a{i}' for i in range(7)]+['q'])+';\nVECTORS:\n'
            # The compiler may reorder products; identify each physical
            # row by its independently decoded seven-literal cube.
            assignments=[]
            for row in range(rows):
                pairs=[bits[row*stride+2*i:row*stride+2*i+2] for i in range(7)]
                assert all(p in ([0,1],[1,0]) for p in pairs),(name,row,pairs)
                a=''.join('1' if p==[0,1] else '0' for p in pairs)
                assignments.append(a)
            assert {sum(int(c)<<i for i,c in enumerate(a)) for a in assignments}==set(values)
            def simulate(directive,vectors,expected=0):
                (work/'test.si').write_text(directive+header+'\n'.join(vectors)+'\n')
                return run('csim',['-l','-u',library,'test'],work,expected)
            simulate('',[a+'H' for a in assignments]+['0000000L'])
            for row,a in enumerate(assignments):
                simulate(f'STUCKL {row*stride};\n',[a+'L','0000000L'])
                simulate(f'STUCKH {row*stride};\n',['0000000H',a+'H'])
                assert 'user expected' in simulate(f'STUCKL {row*stride};\n',[a+'H'],1)
            # An AND-only stride, an OR-column address and an address
            # beyond the shared plane must not select another product.
            for address in (width,width+1,rows*stride+1):
                text=simulate(f'STUCKL {address};\n',['0000000L'],1)
                assert 'bad fault id' in text,text
    print(f'PASS: {checks} compiled PLA physical fault-address checks')


if __name__=='__main__':
    main()
