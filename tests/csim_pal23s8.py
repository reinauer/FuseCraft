#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check PAL23S8 maps against physical rows, selectors and stored Q."""
import itertools
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from devlang import binary, catalog

# Data I/O Logic Diagram Package (1990), pp. 184-185. Buried names here
# follow the catalog; product rows and observation pads establish identity.
INPUTS = {2:0, 3:4, 4:8, 5:12, 6:16, 7:28, 8:32, 9:36, 11:40}
# pin: OE row, first data row, capacity, feedback column, first selector
CELLS = {19:(0,1,8,2,6210), 18:(9,10,10,6,6214), 17:(26,27,8,14,6218),
         16:(43,44,12,20,6220), 15:(76,77,12,26,6222),
         14:(97,98,8,34,6224), 13:(112,113,10,42,6226), 12:(123,124,8,44,6230)}
BURIED = {21:(56,10,22), 22:(66,10,24), 23:(35,8,18),
          24:(89,8,30), 25:(20,6,10), 26:(106,6,38)}
OBSERVED = {18:25, 17:23, 16:21, 15:22, 14:24, 13:26}
CONFIGURABLE = (12, 13, 18, 19)


def inv(x): return None if x is None else 1-x

def both(values):
    return 0 if 0 in values else None if None in values else 1

def either(values):
    return 1 if 1 in values else None if None in values else 0

def mux(s, a, b): return a if s == 0 else b if s == 1 else a if a == b else None


def row(bits, number, *columns):
    bits[number*46:(number+1)*46] = [1]*46
    for c in columns: bits[number*46+c] = 0


def blank():
    bits = [0]*6234
    for pin,(oe,first,count,column,selector) in CELLS.items():
        row(bits,oe)
        bits[selector+1] = 1
    return bits


def write_map(path, bits, name='p23s8', pins=20):
    path.write_text('\x02'+(f'Device {name}\n' if name else 'raw\n')+
                    f'*QF{len(bits)}*QP{pins}*L0 '+''.join(map(str,bits))+'*\x030000\n')


def settle(bits, state, external):
    pads = {p:None for p in CELLS}
    for iteration in range(40):
        columns = [None]*46
        for p,c in INPUTS.items(): columns[c:c+2] = [external.get(p,0), inv(external.get(p,0))]
        for n,(first,count,c) in BURIED.items(): columns[c:c+2] = [inv(state[n]),state[n]]
        for p,(oe,first,count,c,sel) in CELLS.items():
            q = state[p]
            value = (inv(q) if p in CONFIGURABLE and not bits[sel+3] else
                     external.get(p) if pads[p] == 'Z' else pads[p])
            columns[c:c+2] = [value,inv(value)]
        products = []
        for r in range(135):
            connected = [c for c in range(46) if bits[r*46+c] == 0]
            # A contradictory literal pair is false even for an unknown pin.
            products.append(0 if any(c in connected and c+1 in connected for c in range(0,46,2))
                            else both([columns[c] for c in connected]))
        data = {p:either(products[first:first+count]) for p,(_,first,count,_,_) in CELLS.items()}
        data.update({n:either(products[first:first+count]) for n,(first,count,_) in BURIED.items()})
        updated = {}
        for p,(oe,first,count,c,sel) in CELLS.items():
            source = data[p] if p in CONFIGURABLE and bits[sel+2] else state[p]
            normal = source if bits[sel+1] else inv(source)
            value = mux(products[132],normal,inv(state[OBSERVED[p]])) if p in OBSERVED else normal
            enable = inv(products[oe]) if bits[sel] else products[oe]
            updated[p] = 'Z' if enable == 0 else value if enable == 1 else None
        if updated == pads: return data,updated,products[133],products[134]
        pads = updated
    raise AssertionError('oracle did not settle')


def main():
    bindir=Path(sys.argv[1]).resolve(); library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    checks=maps=vectors_checked=0
    with tempfile.TemporaryDirectory(prefix='pal23s8-raw-') as temp:
        work=Path(temp)
        def run(tool,args,wanted=0,timeout=60):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=timeout)
            checks+=1
            assert p.returncode==wanted,(args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        def simulate(bits,steps,negative=False):
            nonlocal maps,vectors_checked
            state={p:0 for p in [*CELLS,*BURIED]};previous=0;vectors=[]
            order=[1,*INPUTS,*sorted(CELLS),*BURIED]
            for external in steps:
                ck=external.get(1,0)
                data,out,preset,reset=settle(bits,state,external)
                if reset: state={p:0 for p in state}
                elif ck and not previous: state={p:1 if preset else data[p] for p in state}
                previous=ck
                data,out,preset,reset=settle(bits,state,external)
                values=[str(ck)]+['X' if external.get(p,0) is None else str(external.get(p,0)) for p in INPUTS]
                values += [str(external[p]) if p in external else 'X' if out[p] is None else
                           'Z' if out[p]=='Z' else 'LH'[out[p]] for p in sorted(CELLS)]
                values += ['X' if state[p] is None else 'LH'[state[p]] for p in BURIED]
                vectors.append(''.join(values))
            header='ORDER:'+','.join('P'+str(p) for p in order)+';\nVECTORS:\n'
            valid=header+'\n'.join(vectors)+'\n';(work/'test.si').write_text(valid)
            write_map(work/'test.jed',bits)
            text=run('csim',['-fl','-u',library,'test'])
            assert len(re.findall(r'^\d{4}:',text,re.M))==len(vectors)
            maps+=1;vectors_checked+=len(vectors)
            if negative:
                bad=vectors.copy();i=next(i for i,c in enumerate(bad[-1]) if c in 'LH')
                bad[-1]=bad[-1][:i]+('L' if bad[-1][i]=='H' else 'H')+bad[-1][i+1:]
                (work/'test.si').write_text(header+'\n'.join(bad)+'\n')
                assert 'user expected' in run('csim',['-fl','-u',library,'test'],1)
                (work/'test.si').write_text(valid)
        # Every product row and dedicated input literal. Include the buried
        # states in ORDER, so every row is independently observable.
        for number,(pin,col),inverse in itertools.product(range(135),INPUTS.items(),(0,1)):
            bits=blank();row(bits,number,col+inverse)
            if number in (133,134):
                for p,(_,first,_,_,_) in CELLS.items(): row(bits,first)
                for first,count,col0 in BURIED.values():row(bits,first)
            simulate(bits,[{1:ck,pin:a} for ck,a in [(0,0),(1,0),(0,1),(1,1),(0,0),(1,0)]],
                     negative=number%23==0 and pin==2 and inverse==0)
        # Independent output/feedback modes, both polarities, enable senses,
        # unknown OBS, and external levels while the physical driver is off.
        for p,(oe,first,count,col,sel) in CELLS.items():
            for comb,pad,pol,oe_low,inverse in itertools.product((0,1) if p in CONFIGURABLE else (0,),
                    (0,1) if p in CONFIGURABLE else (1,),(0,1),(0,1),(0,1)):
                bits=blank();row(bits,oe,4+oe_low);row(bits,first,0)
                bits[sel]=oe_low;bits[sel+1]=pol
                if p in CONFIGURABLE:bits[sel+2:sel+4]=[comb,pad]
                row(bits,132,8)
                if p in OBSERVED:row(bits,BURIED[OBSERVED[p]][0],12)
                observer=12 if p!=12 else 19;ofirst=CELLS[observer][1]
                row(bits,ofirst,col+inverse);bits[CELLS[observer][4]+2:CELLS[observer][4]+4]=[1,1]
                steps=[{1:ck,2:a,3:en,4:obs,5:b,**({p:drive} if drive is not None else {})}
                       for ck,a,en,obs,b,drive in [(0,0,1,0,0,None),(1,1,1,0,1,None),
                           (0,0,1,0,0,None),(0,0,1,1,0,None),(0,1,1,None,0,None),
                           (0,0,0,1,0,0),(0,0,0,1,0,1),(0,0,1,0,0,None)]]
                simulate(bits,steps,negative=True)
        # Both column senses of every buried Q feed the same AND plane.
        for n,(first,count,column) in BURIED.items():
            for inverse,polarity in itertools.product((0,1),(0,1)):
                bits=blank();row(bits,first,0);row(bits,CELLS[12][1],column+inverse)
                bits[6231:6234]=[polarity,1,1]
                simulate(bits,[{1:ck,2:a} for ck,a in [(0,0),(1,1),(0,0),(1,0),(0,1)]],negative=True)
        # Common reset and clocked preset reach retained storage even
        # when the pad bypasses it and OBS or OE changes independently.
        for p in CONFIGURABLE:
            bits=blank();oe,first,count,col,sel=CELLS[p]
            bits[sel+2:sel+4]=[1,0];row(bits,first,0);row(bits,oe,4)
            row(bits,132,16);row(bits,133,8);row(bits,134,12)
            if p in OBSERVED:row(bits,BURIED[OBSERVED[p]][0],28)
            observer=12 if p!=12 else 19
            row(bits,CELLS[observer][1],col+1)
            bits[CELLS[observer][4]+2:CELLS[observer][4]+4]=[1,1]
            simulate(bits,[{1:ck,2:a,3:en,4:sp,5:ar,6:obs,7:b}
                for ck,a,en,sp,ar,obs,b in [(0,0,1,0,1,0,0),(0,1,1,0,0,0,0),
                    (1,1,1,0,0,0,1),(0,0,0,0,0,1,0),(0,0,1,0,0,0,0),
                    (1,0,1,1,0,0,0),(0,0,1,0,0,1,0),(0,0,1,0,1,0,0),
                    (1,1,1,1,1,0,0),(0,0,1,0,0,0,0)]],negative=True)
        # Retained storage is independent of the live combinational pad.
        # List and seed each hidden register by a stable physical-cell index.
        left,right=blank(),blank()
        for p in CONFIGURABLE:
            first,sel=CELLS[p][1],CELLS[p][4]
            for bits in (left,right):bits[sel+2:sel+4]=[1,0]
            row(left,first,0);row(right,first,0,4);row(right,first+1,0,5)
        # Observe retained P19 Q through a different combinational cell.
        for bits in (left,right):
            row(bits,CELLS[12][1],3);bits[6233]=1
            bits[46*(CELLS[12][1]+1):46*(CELLS[12][1]+2)]=[0]*46
            row(bits,133,8);row(bits,134,12)
        for label,bits in [('left',left),('right',right)]:write_map(work/(label+'.jed'),bits)
        state=run('jedcompare',['-u',library,'--list-state','left.jed'])
        names=re.findall(r'^(R\d+)=0$',state,re.M)
        assert set(names)=={f'R{p}' for p in [14,15,16,17,21,22,23,24,25,26,28,29,30]},state
        seeds=','.join(n+'='+('s'+n[1:] if n in ('R28','R29','R30') else '0') for n in names)
        for preload in ([],['--preload-left',seeds,'--preload-right',seeds]):
            text=run('jedcompare',['-u',library,'--sequential',*preload,'left.jed','right.jed'],timeout=120)
            assert 'Equivalent:' in text
        late=blank();late[6212:6214]=[1,0]
        write_map(work/'late.jed',late)
        late_state=run('jedcompare',['-u',library,'--list-state','late.jed'])
        assert 'R30=0' in late_state and not any('R'+str(n)+'=' in late_state for n in (27,28,29)),late_state
        # A different initial retained Q is observable before the clock.
        assert 'Not equivalent:' in run('jedcompare',['-u',library,'--sequential',
            '--preload-left','R30=0','--preload-right','R30=1','left.jed','left.jed'],1)
        # Valid SI precedes every admission check; QP may be overridden only
        # in interactive simulation, while proof requires the exact package.
        simulate(blank(),[{1:0},{1:1}],negative=True)
        for bits in (blank()[:-1],blank()+[0]):
            write_map(work/'test.jed',bits)
            assert f'has {len(bits)} fuses' in run('csim',['-fl','-u',library,'p23s8','test'],1)
        write_map(work/'test.jed',blank(),'p23sv8')
        assert 'device' in run('csim',['-fl','-u',library,'test'],1).lower()
        write_map(work/'test.jed',blank(),pins=24)
        run('csim',['-fl','-u',library,'p23s8','test'])
        assert 'has QP24' in run('jedcompare',['-u',library,'test.jed','test.jed'],2)
        write_map(work/'test.jed',blank())
        image=next(e['image'] for e in catalog.entries(library.read_bytes()) if e['name']=='p23s8')
        for offset,value in [(10,1),(27,45),(31,0),(28,1),(33,1)]:
            records=catalog.records(image);a=next(r for r in records[7] if r[4]==14)
            a[offset]=value
            bad=work/'bad.dl';bad.write_bytes(catalog.pack_library([dict(name='p23s8',image=binary.image(records))]))
            text=run('csim',['-fl','-u',bad,'test'],1)
            assert 'generated PAL storage model' in text,(offset,text)
        # Mutations must fail for profile consistency, with a valid map
        # and vector file so no earlier admission error can mask them.
        for mutation in ('missing-cell','duplicate-cell','missing-obs','duplicate-obs',
                         'selector','feedback-column','control-row','connection'):
            records=catalog.records(image)
            if mutation=='missing-cell':records[7].pop(5)
            elif mutation=='duplicate-cell':records[7][5]=records[7][6].copy()
            elif mutation=='missing-obs':records[7]=[r for r in records[7] if r[4]!=32]
            elif mutation=='duplicate-obs':
                indices=[i for i,r in enumerate(records[7]) if r[4]==32]
                records[7][indices[0]]=records[7][indices[1]].copy()
            elif mutation=='selector':
                r=next(r for r in records[7] if r[4]==1 and struct.unpack_from('<H',r,2)[0]==19)
                r[10]+=1
            elif mutation=='feedback-column':records[6][1][7]+=2
            elif mutation=='control-row':
                r=next(r for r in records[7] if r[4]==14 and struct.unpack_from('<H',r)[0]==23)
                struct.pack_into('<I',r,10,6118)
            elif mutation=='connection':records[10][-1][7]=1
            bad=work/'bad.dl';bad.write_bytes(catalog.pack_library([dict(name='p23s8',image=binary.image(records))]))
            assert 'generated PAL storage model' in run('csim',['-fl','-u',bad,'test'],1),mutation
    print(f'PAL23S8 JEDEC: {maps} maps, {vectors_checked} vectors, {checks} checks')


if __name__=='__main__':main()
