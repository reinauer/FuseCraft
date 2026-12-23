#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check GAL26CV12 row geometry, mux dataflow, native maps and full plots."""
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
from devlang.compare import canonical,images,u16
from csim_gal26 import CELLS,row
from defects import fuses


def main():
    bindir=Path(sys.argv[1]).resolve();library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None);env.pop('FITTERDIR',None)
    text=(ROOT/'devices/families/gal26cv12.dev').read_text()
    h,=model.models(syntax.parse(text));data=devcompile.compile_text(text)
    new=images(data)['g26cv12'];default=images(library.read_bytes())['g26cv12']
    archive_data=devcompile.compile_directory(ROOT/'devices',['g26cv12'],hardware=False);old=images(archive_data)['g26cv12']
    a,_=canonical(new,repairs=False,family='gal26cv12');b,_=canonical(old,repairs=False,family='gal26cv12')
    for offset,before,after in ((0,3,1),(29,120,122),(37,120,122),(44,30,36)):
        assert u16(b[3][0],offset)==before;struct.pack_into('<H',b[3][0],offset,after)
    assert hashlib.sha256(b''.join(b[8])).hexdigest()=='52a94c4be1feb24a6d9d7470d9d77beaf1fc1c821ca12c0dc9580b0e924b179c'
    a[8]=b[8]=[];assert a==b
    assert default==catalog.preserve_compatibility(new,old)
    assert set(h['fuse_owners'])==set(range(6432))
    for i,(c,(pin,start,count)) in enumerate(zip(h['cells'],CELLS)):
        assert (c['pin'],c['enable'].first_row,c['products'].count)==(pin,start,count)
        assert c['mode'].positions==(6344+2*i,6345+2*i)
        assert c['register'].data==c['products'] and c['register'].clock.source==1
        for key,value in c['feedback'].source.sources.items():
            assert value==('inverted(state.q)' if key.startswith('registered') else f'pin_level({pin})')
        for key,value in c['output'].sources.items():
            expected='state.q' if key.startswith('registered') else c['products']
            if key.endswith('inverted'):expected=syntax.Expr('call',(syntax.symbol('not'),expected))
            assert value==expected
    records=catalog.records(old)
    def identity(r):return u16(r,0),0 if r[4]==14 else u16(r,2),r[4]
    widths={k:(31+9*i)%256 for i,k in enumerate(sorted({identity(r) for r in records[7]}))}
    for r in records[7]:r[26]=widths[identity(r)]
    records[7].reverse()
    attached=catalog.records(catalog.preserve_compatibility(new,binary.image(records)))
    assert all(r[26]==widths[identity(r)] for r in attached[7])
    for before,after in [('terms = 8 mode_fuse = 6344','terms = 9 mode_fuse = 6344'),
            ('enable_row = 10','enable_row = 9'),('mode_fuse = 6346','mode_fuse = 6344'),
            ('registered_normal = 1','registered_normal = 0'),('power_up = low','power_up = unknown'),
            ('registered = inverted(state.q)','registered = state.q'),('combinational = pin_level(pin)','combinational = state.q'),
            ('pin 28 { high = 2 low = 3 }','pin 28 { high = 0 low = 1 }'),('edge = rising','edge = falling'),
            ('first_fuse = 6368','first_fuse = 6367'),('bits = 64','bits = 63'),('ground = 21','ground = 14')]:
        assert before in text
        try:devcompile.compile_text(text.replace(before,after))
        except syntax.Error:pass
        else:raise AssertionError(('accepted invalid GAL26CV12',after))
    checks=designs=capacities=0
    with tempfile.TemporaryDirectory(prefix='devgal26cv12-') as temp:
        root=Path(temp);explicit=root/'model.dl';explicit.write_bytes(data);archive=root/'archive.dl';archive.write_bytes(archive_data)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1;assert p.returncode==expected,(work.name,args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        loaded=root/'loaded.image';run('devlib_read_test',[library,'g26cv12',loaded],root);assert loaded.read_bytes()==default
        inputs=[2,3,4,5,6,8,9,10,11,12,13,14,28]
        columns={p:4*i for i,p in enumerate([1,*inputs[:-1]])};columns[28]=2
        for dp in inputs:
            reset,preset,enable=[p for p in inputs if p!=dp][:3]
            for phase in (0,1):
                for mixed in (0,1):
                    work=root/f'{dp}-{phase}-{mixed}';work.mkdir()
                    low=[(i+phase)%2 for i in range(12)];registered=[not mixed or i%2==0 for i in range(12)]
                    body=f'Name test;Device g26cv12;pin 1=clk;pin {dp}=a;pin {reset}=ar;pin {preset}=sp;pin {enable}=en;'
                    for i,(pin,_,_) in enumerate(CELLS):
                        body+=f'pin {pin}={"!" if low[i] else ""}q{i};q{i}{".d" if registered[i] else ""}=a;q{i}.oe=en;'
                        if registered[i]:body+=f'q{i}.ar=ar;q{i}.sp=sp;'
                    maps=[]
                    for label,lib in [('default',library),('model',explicit),('archive',archive)]:
                        d=work/label;d.mkdir();(d/'test.pld').write_text(body.replace(';',';\n'))
                        run('cupl',['-jafm0','-u',lib,'test.pld'],d);bits=fuses(d/'test.jed');maps.append(bits)
                        expected=[0]*6368
                        row(expected,0,columns[reset]);row(expected,121,columns[preset])
                        for i,(_,first,_) in enumerate(CELLS):
                            row(expected,first,columns[enable]);row(expected,first+1,columns[dp])
                            expected[6344+2*i:6346+2*i]=[1-low[i],int(not registered[i])]
                        assert bits[:6368]==expected,(dp,phase,mixed,[i for i,(a,b) in enumerate(zip(bits,expected)) if a!=b][:15])
                        if label!='archive':
                            plot=(d/'test.doc').read_text().split('Fuse Plot',1)[1].split('LEGEND',1)[0]
                            assert list(map(int,re.findall(r'Pin #(\d+)',plot)))==[c[0] for c in CELLS]
                            seen=set()
                            for address,chars in re.findall(r'\b(\d{5})\s+(?:(?:Mode|AR|SP|Sig)\s*)?([x-]+)',plot):
                                first=int(address);owned=set(range(first,first+len(chars)))
                                assert chars==''.join('x-'[b] for b in bits[first:first+len(chars)])
                                assert not seen&owned;seen.update(owned)
                            assert seen==set(range(6432))
                        states=[0]*12;vectors=[]
                        for ck,a,ar,sp,en in [('0',0,0,0,1),('C',1,0,0,1),('0',0,0,0,1),('0',1,1,0,1),
                                ('C',0,0,1,1),('0',0,0,0,0),('C',0,0,0,1),('0',1,0,0,1)]:
                            for i in range(12):
                                if ar:states[i]=0
                                elif ck=='C':states[i]=1 if sp else a
                            values=''.join('Z' if not en else 'LH'[states[i] if registered[i] else a] for i in range(12))
                            vectors.append(f'{ck}{a}{ar}{sp}{en}'+values)
                        (d/'test.si').write_text('ORDER:clk,a,ar,sp,en,'+','.join(f'q{i}' for i in range(12))+';\nVECTORS:\n'+'\n'.join(vectors)+'\n')
                        for flags in ('-l','-fl'):run('csim',[flags,'-u',lib,'test'],d)
                        designs+=1
                    assert maps[0]==maps[1]==maps[2]
        for pin,_,capacity in CELLS:
            for registered in (0,1):
                work=root/f'capacity-{pin}-{registered}';work.mkdir()
                terms=[' & '.join(('' if v>>bit&1 else '!')+f'a{bit}' for bit in range(5)) for v in range(32) if v.bit_count()%2]
                base=f'Name test;Device g26cv12;pin 1=clk;pin {pin}=q;'+''.join(f'pin {2+i}=a{i};' for i in range(5))
                target='q.d=' if registered else 'q='
                maps=[]
                for lib in (explicit,archive):
                    (work/'test.pld').write_text((base+target+' #\n'.join(terms[:capacity])+';').replace(';',';\n'))
                    run('cupl',['-jam0','-u',lib,'test.pld'],work);maps.append(fuses(work/'test.jed'))
                assert maps[0]==maps[1]
                (work/'test.pld').write_text((base+target+' #\n'.join(terms[:capacity+1])+';').replace(';',';\n'))
                assert 'product terms' in run('cupl',['-jm0','-u',explicit,'test.pld'],work,1).lower();capacities+=1
    print(f'PASS: GAL26CV12 model, {designs} independent native designs, {capacities} capacity boundaries, {checks} checks')


if __name__=='__main__':main()
