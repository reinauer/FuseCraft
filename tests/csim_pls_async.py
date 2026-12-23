#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PLS155/157/159 preset priority from manufacturer flip-flop tables."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT/'tools'))
from devlang import binary, catalog


# Signetics 1987 PLD Data Book, printed 4-28, 4-38, 4-48: each note 5
# specifies raw Q=1 for P=R=1, independent of the clock.
def possibilities(value):
    return (0,1) if value == 'X' else (int(value),)


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent/'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = cases = 0
    with tempfile.TemporaryDirectory(prefix='pls-controls-') as temp:
        work = Path(temp)

        def run(tool,args,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,
                             capture_output=True,text=True,timeout=30)
            checks+=1
            assert p.returncode==expected,(args,p.returncode,p.stdout,p.stderr)
            return p.stdout+p.stderr

        for device,pins in [('f155',range(14,18)), ('f157',range(13,19)),
                            ('f159',range(12,20))]:
            for pin,kind in itertools.product(pins,('d','jk')):
                # Active-low register outputs invert raw Q. Logical D=0 stores
                # raw Q=1; logical J=K=1 gives raw J=K=0 and holds its state.
                equations="q.d='b'0;" if kind=='d' else "q.j='b'1;q.k='b'1;"
                (work/'test.pld').write_text((f'Name test;Device {device};pin 1=clk;pin 2=p;'
                    f'pin 3=r;pin {pin}=q;q.ap=p;q.ar=r;'+equations).replace(';',';\n'))
                run('cupl',['-jam0','-u',library,'test.pld'])
                vectors=[];wanted=[]

                def append(clock,preset,reset,level):
                    vectors.append(str(clock)+str(preset)+str(reset)+'*')
                    wanted.append(level)

                # The table specifies Q=1 for P=R=1. Enumerate possible
                # controls for X and require the common result, or unknown.
                for initial,preset,reset in itertools.product((0,1),'01X','01X'):
                    append(0,initial,1-initial,'HL'[initial])
                    append(0,0,0,'HL'[initial])
                    states={1 if p else 0 if r else initial
                            for p,r in itertools.product(possibilities(preset),possibilities(reset))}
                    level='HL'[states.pop()] if len(states)==1 else 'X'
                    append(0,preset,reset,level)
                    cases+=1
                for initial,preset,reset in itertools.product((0,1),(0,1),(0,1)):
                    append(0,initial,1-initial,'HL'[initial])
                    append(0,0,0,'HL'[initial])
                    value=1 if preset else 0 if reset else 1 if kind=='d' else initial
                    append(1,preset,reset,'HL'[value])
                    cases+=1
                # Clocked ambiguous controls remain conservative: the async
                # override helper does not see the candidate D/JK next state.
                # Include P=X,R=0,D=1 explicitly: its exact binary union is
                # Q=1, but this implementation intentionally reports unknown.
                for initial,preset,reset in itertools.product((0,1),'01X','01X'):
                    if 'X' not in (preset,reset):continue
                    append(0,initial,1-initial,'HL'[initial])
                    append(0,0,0,'HL'[initial])
                    level='L' if preset=='1' else 'X'
                    append(1,preset,reset,level)
                    cases+=1
                # Releasing either control first exposes the specified state.
                for sequence in [('11','01','00'),('11','10','00')]:
                    level='L'
                    for p,r in sequence:
                        if p=='1':level='L'
                        elif r=='1':level='H'
                        append(0,p,r,level)
                header='ORDER:clk,p,r,q;\nVECTORS:\n'
                (work/'test.si').write_text(header+'\n'.join(vectors)+'\n')
                output=run('csim',['-l','-u',library,'test'])
                actual=re.findall(r'^\d+: ([01XLHZ]+)$',output,re.M)
                assert len(actual)==len(wanted),(device,kind,pin,output)
                assert [v[-1] for v in actual]==wanted,(device,kind,pin,list(zip(actual,wanted)))
                wrong=vectors.copy();wrong[0]=wrong[0][:-1]+('L' if wanted[0]=='H' else 'H')
                (work/'test.si').write_text(header+'\n'.join(wrong)+'\n')
                assert 'user expected' in run('csim',['-l','-u',library,'test'],1)
            # Mutated interface identities retain the ordinary reset priority.
            # Use the same valid ABS and unambiguous vectors for every mutant.
            (work/'test.si').write_text(header+'010L\n000L\n011H\n111H\n')
            original=next(e['image'] for e in catalog.entries(library.read_bytes())
                          if e['name']==device)
            original_abs=(work/'test.abs').read_bytes()
            for label,offset,value in [('name',None,None),('pins',8,19),
                                       ('family',0x11,4),('qf',0x15,0x3d)]:
                records=catalog.records(original)
                name={'f155':'f156','f157':'f158','f159':'f160'}[device] if label=='name' else device
                if offset is not None:records[3][0][offset]=value
                mutant=work/'mutant.dl'
                mutant.write_bytes(catalog.pack_library([dict(name=name,image=binary.image(records))]))
                (work/'test.abs').write_bytes(original_abs.replace(device.encode(),name.encode()))
                if label=='family' and device=='f155':
                    # This fixture uses shared-sum controls that need the
                    # sequencer family binder. The 157/159 fixtures select
                    # their final bank's directly bound product controls.
                    (work/'test.si').write_text(header+'010H\n000H\n011H\n111H\n')
                else:
                    (work/'test.si').write_text(header+'010L\n000L\n011H\n111H\n')
                try:run('csim',['-l','-u',mutant,'test'])
                except AssertionError as error:raise AssertionError((device,label)) from error
    print(f'PASS: {cases} PLS155/157/159 D/JK control cases, {checks} native checks')


if __name__=='__main__':main()
