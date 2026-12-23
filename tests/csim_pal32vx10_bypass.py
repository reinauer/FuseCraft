#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check the PAL32VX10 output mux independently of retained register state."""
import itertools
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from csim_fixed_pal import DIP24_TO_LCC
from defects import fuses

# AMD Programmable Logic Handbook/Data Book (1988), pp. 5-71, 5-73,
# 5-78. Bypass selects D before the registered polarity mux. Both paths
# pass through the inverting pad driver; Q-bar feedback is independent.
STARTS = [1, 12, 25, 40, 57, 76, 95, 112, 127, 140]
COUNTS = [8, 10, 12, 14, 16, 16, 14, 12, 10, 8]
INPUTS = [(1, 0), *[(p, 6*(p-1)) for p in range(2, 12)], (13, 62)]
OUTPUTS = list(range(23, 13, -1))


def invert(value):
    return None if value is None else 1-value


def mux(select, low, high):
    return high if select == 1 else low if select == 0 else low if low == high else None


_rows = [None, None]


def connections(bits):
    """the columns each row reads, or None for a row that is physically
    contradictory, so false even if that signal's current level is
    unknown; kept for the map of the last call, which the oracle asks for
    many times"""
    key = tuple(bits)
    if _rows[0] != key:
        rows = []
        for row in range(152):
            fuses = bits[64*row:64*row+64]
            if any(not fuses[c] and not fuses[c+1] for c in range(0, 64, 2)):
                rows.append(None)
            else:
                rows.append([c for c in range(64) if not fuses[c]])
        _rows[:] = key, rows
    return _rows[1]


def settle(bits, state, external):
    pads = [None]*10
    rows = connections(bits)
    for _ in range(16):
        columns = [None]*64
        for pin, column in INPUTS:
            columns[column:column+2] = external.get(pin), invert(external.get(pin))
        for mc in range(10):
            columns[6*mc+2:6*mc+6] = invert(state[mc]), state[mc], pads[mc], invert(pads[mc])
        def product(row):
            if rows[row] is None:
                return 0
            literals = [columns[c] for c in rows[row]]
            return 0 if 0 in literals else None if None in literals else 1
        data, driven = [], []
        for mc, first in enumerate(STARTS):
            values = [product(row) for row in range(first+3, first+3+COUNTS[mc])]
            total = 1 if 1 in values else None if None in values else 0
            left = product(first+2)
            d = None if left is None or total is None else left ^ total
            data.append(d)
            registered = None if state[mc] is None else state[mc] ^ 1 ^ bits[9728+mc]
            output = mux(product(first+1), registered, invert(d))
            enable = product(first)
            driven.append(output if enable == 1 else 'Z' if enable == 0 else None)
        updated = [external.get(pin) if level == 'Z' else level for pin,level in zip(OUTPUTS,driven)]
        if updated == pads:
            return data, driven, product(0), product(151)
        pads = updated
    raise AssertionError('independent pad equations did not settle')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent/'share/fusecraft/fusecraft.dl'
    env = dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    checks = designs = vectors_checked = 0
    with tempfile.TemporaryDirectory(prefix='pal32-bypass-') as temp:
        root = Path(temp)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1
            assert p.returncode==expected,(work.name,args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        for lcc, mc, negative, inverse in itertools.product((False,True),range(10),(0,1),(0,1)):
            name='p32vx10'+('lcc' if lcc else '')
            physical=lambda p:DIP24_TO_LCC[p] if lcc else p
            work=root/f'{name}-{mc}-{negative}-{inverse}';work.mkdir()
            observed=[mc,(mc+1)%10,(mc+2)%10,(mc+3)%10]
            source=f'Name test;Device {name};'+''.join(f'pin {physical(p)}={n};' for p,n in [(1,'clk'),(2,'a'),(3,'b'),(4,'oe'),(5,'sr'),(6,'ap')])
            source+=''.join(f'pin {physical(OUTPUTS[cell])}={"!" if i==0 and negative else ""}{n};' for i,(cell,n) in enumerate(zip(observed,['q','pad','reg','ordinary'])))
            source+=f'q.d={"!" if inverse else ""}a;q.byp=b;q.oe=oe;q.sr=sr;q.ap=ap;pad=q.io;reg=q.dfb;ordinary=q;'
            (work/'test.pld').write_text(source.replace(';',';\n'))
            run('cupl',['-jaxm0','-u',library,'test.pld'],work)
            bits=fuses(work/'test.jed');assert len(bits)==9738 and bits[9728+mc]==1-negative
            first=STARTS[mc]
            for row,column in [(first,18),(first+1,12),(first+2,6+inverse),(0,24),(151,30)]:
                assert [c for c in range(64) if not bits[64*row+c]]==[column],(name,mc,row)
            assert all(not v for v in bits[64*(first+3):64*(first+3+COUNTS[mc])])
            # Clock while bypassed; leave bypass without a clock; preset
            # and reset while bypassed; disabled pad driven externally;
            # unknown select with equal and unequal mux branches.
            sequence=[('C',1,0,1,0,0,None),('0',1,1,1,0,0,None),
                      ('0',0,1,1,0,0,None),('0',0,0,1,0,0,None),
                      ('C',0,1,1,0,0,None),('0',1,0,1,0,0,None),
                      ('C',1,1,1,0,0,None),('0',0,0,1,0,0,None),
                      ('0',0,1,1,0,1,None),('0',0,0,1,0,0,None),
                      ('C',1,1,1,1,0,None),('0',1,0,1,0,0,None),
                      ('0',0,1,0,0,0,0),('0',1,1,0,0,0,1),
                      ('0',0,0,0,0,0,None),('C',0,0,1,0,0,None),
                      ('0',0,None,1,0,0,None),('0',1,None,1,0,0,None),
                      ('0',1,0,1,0,0,None)]
            state=[1]*10;vectors=[]
            for clk,a,b,oe,sr,ap,pad_level in sequence:
                external={p:0 for p,_ in INPUTS};external.update({2:a,3:b,4:oe,5:sr,6:ap})
                if pad_level is not None:external[OUTPUTS[mc]]=pad_level
                if clk=='C':
                    external[1]=1
                    data,_,reset,preset=settle(bits,state,external)
                    state=[1 if preset else 0 if reset else d for d in data]
                external[1]=0
                data,out,reset,preset=settle(bits,state,external)
                if preset:
                    state=[1]*10;data,out,reset,preset=settle(bits,state,external)
                values=[]
                for i,cell in enumerate(observed):
                    value=out[cell]
                    if i==0 and pad_level is not None:
                        values.append(str(pad_level^negative));continue
                    if value in (0,1) and i==0 and negative:value=1-value
                    values.append('X' if value is None else value if value=='Z' else 'LH'[value])
                vectors.append(clk+str(a)+('X' if b is None else str(b))+str(oe)+str(sr)+str(ap)+''.join(values))
            header='ORDER:clk,a,b,oe,sr,ap,q,pad,reg,ordinary;\nVECTORS:\n'
            (work/'test.si').write_text(header+'\n'.join(vectors)+'\n')
            text=run('csim',['-l','-u',library,'test'],work)
            assert len(re.findall(r'^\d{4}:',text,re.M))==len(vectors)
            vectors_checked+=len(vectors);designs+=1
            wrong=vectors.copy();assert wrong[1][6] in 'LH'
            wrong[1]=wrong[1][:6]+('H' if wrong[1][6]=='L' else 'L')+wrong[1][7:]
            (work/'test.si').write_text(header+'\n'.join(wrong)+'\n')
            assert 'user expected' in run('csim',['-l','-u',library,'test'],work,1)
        # An absent .byp remains an ordinary register; an unbound
        # control must not accidentally use a constant or input symbol.
        for lcc,negative,inverse in itertools.product((False,True),(0,1),(0,1)):
            name='p32vx10'+('lcc' if lcc else '')
            physical=lambda p:DIP24_TO_LCC[p] if lcc else p
            work=root/f'unbound-{name}-{negative}-{inverse}';work.mkdir()
            source=f'Name test;Device {name};pin {physical(1)}=clk;pin {physical(2)}=a;pin {physical(23)}={"!" if negative else ""}q;q.d={"!" if inverse else ""}a;'
            (work/'test.pld').write_text(source.replace(';',';\n'))
            run('cupl',['-jaxm0','-u',library,'test.pld'],work)
            bits=fuses(work/'test.jed');assert bits[128:192]==[0]*64
            vectors=['C1'+'LH'[1^inverse],'00'+'LH'[1^inverse],
                     'C0'+'LH'[inverse],'01'+'LH'[inverse]]
            (work/'test.si').write_text('ORDER:clk,a,q;\nVECTORS:\n'+'\n'.join(vectors)+'\n')
            run('csim',['-l','-u',library,'test'],work)
            designs+=1;vectors_checked+=len(vectors)
    print(f'PASS: {designs} PAL32VX10 designs, {vectors_checked} independent mux/state vectors, {checks} checks')


if __name__=='__main__':main()
