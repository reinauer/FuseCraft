#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check PAL22VP10 hardware, catalog bytes, native maps and full plots."""
import hashlib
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
from devlang import binary,catalog,model,syntax
from devlang.compare import images,u16
from defects import fuses

# TI Programmable Logic Data Book (1990), numbered array on page 2-328.
CELLS=[(23,1,8),(22,10,10),(21,21,12),(20,34,14),(19,49,16),
       (18,66,16),(17,83,14),(16,98,12),(15,111,10),(14,122,8)]
DIP_TO_LCC=[0,2,3,4,5,6,7,9,10,11,12,13,14,16,17,18,19,20,21,23,24,25,26,27,28]
PLOTS={'p22vp10':'7bc7ac2da5fbe3631545630542c651d374d41af267f5c198c571981eca6acee5',
       'p22vp10lcc':'23cc63e08b6f138795f6085399fa95646db036de94bde6befd3f8a9fda6570f4'}


def row(bits,number,*columns):
    bits[number*44:(number+1)*44]=[1]*44
    for column in columns:bits[number*44+column]=0


def main():
    bindir=Path(sys.argv[1]).resolve();library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None);env.pop('FITTERDIR',None)
    text=(ROOT/'devices/families/pal22vp10.dev').read_text()
    hardware=model.models(syntax.parse(text));data=devcompile.compile_text(text)
    new=images(data);default=images(library.read_bytes())
    archive_data=devcompile.compile_directory(ROOT/'devices',list(new),hardware=False);old=images(archive_data)
    for h in hardware:
        name=h['mnemonic']
        attached=catalog.preserve_compatibility(new[name],old[name])
        a=catalog.records(attached);b=catalog.records(old[name])
        assert u16(b[3][0],37)==120 and u16(a[3][0],37)==132
        struct.pack_into('<H',b[3][0],37,132)
        assert b[3][0][9:11]==bytes([0,10]) and a[3][0][9:11]==bytes([0,0])
        b[3][0][10]=0
        changed=0
        for p in b[6]:
            if p[4]==34:
                cell=struct.unpack_from('<I',p,12)[0]-5828
                assert 0<=cell<10 and p[7:9]==bytes([2+4*cell,3+4*cell])
                physical=DIP_TO_LCC[23-cell] if name.endswith('lcc') else 23-cell
                assert u16(p,2)==physical and p[5:7]==bytes([11,0])
                assert p[10:12]==bytes([1,1]);p[10]=0;changed+=1
        assert changed==10
        assert hashlib.sha256(b''.join(b[8])).hexdigest()==PLOTS[name]
        b[8]=a[8]
        assert b[11]==[bytearray(24)] and a[11]==[];b[11]=[]
        assert a==b, name
        assert default[name]==attached
        raw_old=catalog.records(old[name])
        assert set(h['fuse_owners'])==set(range(5838))
        for i,(c,(pin,start,count)) in enumerate(zip(h['cells'],CELLS)):
            assert (c['pin'],c['enable'].first_row,c['products'].count)==(pin,start,count)
            assert c['mode'].positions==(5808+2*i,5809+2*i) and c['feedback_select'].positions==(5828+i,)
            assert c['register'].data==c['products'] and c['register'].clock.source==1
            for key,value in c['feedback'].source.sources.items():
                if key.startswith('registered'):
                    assert value.selector==c['feedback_select']
                    assert value.sources==dict(internal='inverted(state.q)',pin=f'pin_level({pin})')
                else:assert value==f'pin_level({pin})'
            for key,value in c['output'].sources.items():
                expected='state.q' if key.startswith('registered') else c['products']
                if key.endswith('inverted'):expected=syntax.Expr('call',(syntax.symbol('not'),expected))
                assert value==expected
        def identity(r):return u16(r,0),0 if r[4]==14 else u16(r,2),r[4]
        widths={k:(31+9*i)%256 for i,k in enumerate(sorted({identity(r) for r in raw_old[7]}))}
        for r in raw_old[7]:r[26]=widths[identity(r)]
        raw_old[7].reverse()
        attached=catalog.records(catalog.preserve_compatibility(new[name],binary.image(raw_old)))
        assert all(r[26]==widths[identity(r)] for r in attached[7])
    for before,after in [('terms = 8 mode_fuse = 5808','terms = 9 mode_fuse = 5808'),
            ('enable_row = 10','enable_row = 9'),('mode_fuse = 5810','mode_fuse = 5808'),
            ('feedback_fuse = 5829','feedback_fuse = 5828'),('registered_normal = 1','registered_normal = 0'),
            ('internal = 0','internal = 1'),('power_up = low','power_up = unknown'),
            ('internal = inverted(state.q)','internal = state.q'),('combinational = pin_level(pin)','combinational = state.q'),
            ('registered = feedback_select','registered = state.q'),('edge = rising','edge = falling'),
            ('ground = 12','ground = 11'),('pin 13 { high = 42 low = 43 }','pin 13 { high = 40 low = 41 }'),
            ('fuses = 5838','fuses = 5839'),('physical = [2..7, 9..14, 16..21, 23..28]','physical = [1..24]')]:
        assert before in text,before
        try:devcompile.compile_text(text.replace(before,after))
        except syntax.Error:pass
        else:raise AssertionError(('accepted invalid PAL22VP10',after))
    checks=designs=capacities=0
    with tempfile.TemporaryDirectory(prefix='devpal22vp10-') as temp:
        root=Path(temp);explicit=root/'model.dl';explicit.write_bytes(data);archive=root/'archive.dl';archive.write_bytes(archive_data)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1;assert p.returncode==expected,(work.name,args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        for name in new:
            pin=lambda p:DIP_TO_LCC[p] if name.endswith('lcc') else p
            loaded=root/'loaded.image';run('devlib_read_test',[library,name,loaded],root);assert loaded.read_bytes()==default[name]
            inputs=list(range(1,12))+[13];columns={p:4*i for i,p in enumerate(inputs[:-1])};columns[13]=42
            for dp in inputs:
                reset,preset,enable=[p for p in inputs if p not in (1,dp)][:3]
                for phase in (0,1):
                    for mixed in (0,1):
                        work=root/f'{name}-{dp}-{phase}-{mixed}';work.mkdir()
                        low=[(i+phase)%2 for i in range(10)];registered=[not mixed or i%2==0 for i in range(10)]
                        signal='clk' if dp==1 else 'a'
                        body=f'Name test;Device {name};pin {pin(1)}=clk;pin {pin(reset)}=ar;pin {pin(preset)}=sp;pin {pin(enable)}=en;'
                        if dp!=1:body+=f'pin {pin(dp)}=a;'
                        for i,(p,_,_) in enumerate(CELLS):
                            body+=f'pin {pin(p)}={"!" if low[i] else ""}q{i};q{i}{".d" if registered[i] else ""}={signal};q{i}.oe=en;'
                            if registered[i]:body+=f'q{i}.ar=ar;q{i}.sp=sp;'
                        maps=[]
                        for label,lib in [('default',library),('model',explicit),('archive',archive)]:
                            d=work/label;d.mkdir();(d/'test.pld').write_text(body.replace(';',';\n'))
                            run('cupl',['-jafm0','-u',lib,'test.pld'],d);bits=fuses(d/'test.jed');maps.append(bits)
                            expected=[0]*5838;row(expected,0,columns[reset]);row(expected,131,columns[preset])
                            for i,(_,first,_) in enumerate(CELLS):
                                row(expected,first,columns[enable]);row(expected,first+1,columns[dp])
                                expected[5808+2*i:5810+2*i]=[1-low[i],int(not registered[i])]
                            assert bits==expected,(name,dp,phase,mixed,[i for i,(a,b) in enumerate(zip(bits,expected)) if a!=b][:15])
                            if label!='archive':
                                plot=(d/'test.doc').read_text().split('Fuse Plot',1)[1].split('LEGEND',1)[0]
                                assert list(map(int,re.findall(r'Pin #(\d+)',plot)))==[pin(c[0]) for c in CELLS]
                                seen=set()
                                for address,chars in re.findall(r'\b(\d{5})\s+(?:(?:Mode|AR|SP|FB)\s*)?([x-]+)',plot):
                                    first=int(address);owned=set(range(first,first+len(chars)))
                                    assert chars==''.join('x-'[b] for b in bits[first:first+len(chars)])
                                    assert not seen&owned;seen.update(owned)
                                assert seen==set(range(5838)),sorted(set(range(5838))-seen)[:20]
                            states=[0]*10;previous=0;vectors=[]
                            for ck,a,ar,sp,en in [(0,0,0,0,1),(1,1,0,0,1),(0,0,0,0,1),(0,1,1,0,1),
                                    (1,0,0,1,1),(0,0,0,0,0),(1,0,0,0,1),(0,1,0,0,1)]:
                                value=ck if dp==1 else a
                                # a register whose data reads the clock pin
                                # loads the level before the edge
                                loaded=previous if dp==1 else a
                                for i in range(10):
                                    if ar:states[i]=0
                                    elif ck and not previous:states[i]=1 if sp else loaded
                                previous=ck
                                values=''.join('Z' if not en else 'LH'[states[i] if registered[i] else value] for i in range(10))
                                vectors.append(f'{ck}'+('' if dp==1 else str(a))+f'{ar}{sp}{en}'+values)
                            order='clk,'+('' if dp==1 else 'a,')+'ar,sp,en,'+','.join(f'q{i}' for i in range(10))
                            (d/'test.si').write_text('ORDER:'+order+';\nVECTORS:\n'+'\n'.join(vectors)+'\n')
                            for flags in ('-l','-fl'):run('csim',[flags,'-u',lib,'test'],d)
                            designs+=1
                        assert maps[0]==maps[1]==maps[2]
            for p,_,capacity in CELLS:
                for registered in (0,1):
                    work=root/f'capacity-{name}-{p}-{registered}';work.mkdir()
                    terms=[' & '.join(('' if v>>bit&1 else '!')+f'a{bit}' for bit in range(6)) for v in range(64) if v.bit_count()%2]
                    base=f'Name test;Device {name};pin {pin(1)}=clk;pin {pin(p)}=q;'+''.join(f'pin {pin(2+i)}=a{i};' for i in range(6))
                    target='q.d=' if registered else 'q=';maps=[]
                    for lib in (explicit,archive):
                        (work/'test.pld').write_text((base+target+' #\n'.join(terms[:capacity])+';').replace(';',';\n'))
                        run('cupl',['-jam0','-u',lib,'test.pld'],work);maps.append(fuses(work/'test.jed'))
                    assert maps[0]==maps[1]
                    (work/'test.pld').write_text((base+target+' #\n'.join(terms[:capacity+1])+';').replace(';',';\n'))
                    assert 'product terms' in run('cupl',['-jm0','-u',explicit,'test.pld'],work,1).lower();capacities+=1
    print(f'PASS: PAL22VP10 models, {designs} independent designs, {capacities} capacity boundaries, {checks} checks')


if __name__=='__main__':main()
