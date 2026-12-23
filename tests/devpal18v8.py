#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check PAL18V8 row geometry, mux dataflow, native maps and full plots."""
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
from csim_pal18 import row
from defects import fuses

CELLS = [(19-i, 9*i, 8) for i in range(8)]


def main():
    bindir=Path(sys.argv[1]).resolve();library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None);env.pop('FITTERDIR',None)
    text=(ROOT/'devices/families/pal18v8.dev').read_text()
    h,=model.models(syntax.parse(text));data=devcompile.compile_text(text)
    new=images(data)['p18v8'];default=images(library.read_bytes())['p18v8']
    archive_data=devcompile.compile_directory(ROOT/'devices',['p18v8'],hardware=False);old=images(archive_data)['p18v8']
    # Compare every stored record byte after only these reviewed changes.
    a=catalog.records(catalog.preserve_compatibility(new,old));b=catalog.records(old)
    assert b[3][0][10]==8 and a[3][0][10]==0;b[3][0][10]=0
    assert u16(b[3][0],37)==120;struct.pack_into('<H',b[3][0],37,74)
    old_selectors=[5817,5819,5821,5823,5825,5827,5827,5827]
    repaired=0
    for r in b[6]:
        if r[5]==7:
            index=19-u16(r,2)
            assert struct.unpack_from('<I',r,12)[0]==old_selectors[index]
            struct.pack_into('<I',r,12,2665+2*index);repaired+=1
    assert repaired==8
    assert b[11]==[bytes(24)] and a[11]==[];b[11]=[]
    assert hashlib.sha256(b''.join(b[8])).hexdigest()=='d97b0e5459fd91f1c0bb54c1e217300530367315f047289924becb35fd02b2df'
    a[8]=b[8]=[];assert a==b
    assert a[3][0][61:66]==bytes(5), 'signature text emission must stay disabled'
    assert h['signature']==dict(first_fuse=2680,bits=72,encoding=syntax.symbol('unresolved'))
    assert default==catalog.preserve_compatibility(new,old)
    assert set(h['fuse_owners'])==set(range(2752))
    for i,(c,(pin,start,count)) in enumerate(zip(h['cells'],CELLS)):
        assert (c['pin'],c['enable'].first_row,c['products'].count)==(pin,start,count)
        assert c['mode'].positions==(2664+2*i,2665+2*i)
        assert c['register'].data==c['products'] and c['register'].clock.source==1
        assert c['register'].asynchronous_reset.first_row==72
        assert c['register'].synchronous_preset.first_row==73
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
    for before,after in [('terms = 8 mode_fuse = 2664','terms = 9 mode_fuse = 2664'),
            ('enable_row = 9','enable_row = 8'),('mode_fuse = 2666','mode_fuse = 2664'),
            ('registered_normal = 1','registered_normal = 0'),('power_up = low','power_up = unknown'),
            ('registered = inverted(state.q)','registered = state.q'),('combinational = pin_level(pin)','combinational = state.q'),
            ('pin 11 { high = 2 low = 3 }','pin 11 { high = 0 low = 1 }'),('edge = rising','edge = falling'),('encoding = unresolved','encoding = text_order'),
            ('first_fuse = 2680','first_fuse = 2679'),('bits = 72','bits = 71'),('ground = 10','ground = 9')]:
        assert before in text
        try:devcompile.compile_text(text.replace(before,after))
        except syntax.Error:pass
        else:raise AssertionError(('accepted invalid PAL18V8',after))
    checks=designs=capacities=0
    with tempfile.TemporaryDirectory(prefix='devpal18v8-') as temp:
        root=Path(temp);explicit=root/'model.dl';explicit.write_bytes(data);archive=root/'archive.dl';archive.write_bytes(archive_data)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1;assert p.returncode==expected,(work.name,args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        loaded=root/'loaded.image';run('devlib_read_test',[library,'p18v8',loaded],root);assert loaded.read_bytes()==default
        inputs=[2,3,4,5,6,7,8,9,11]
        columns={p:4*i for i,p in enumerate([1,*inputs[:-1]])};columns[11]=2
        for dp in inputs:
            reset,preset,enable=[p for p in inputs if p!=dp][:3]
            for phase in (0,1):
                for mixed in (0,1):
                    work=root/f'{dp}-{phase}-{mixed}';work.mkdir()
                    low=[(i+phase)%2 for i in range(8)];registered=[not mixed or i%2==0 for i in range(8)]
                    body=f'Name test;Device p18v8;pin 1=clk;pin {dp}=a;pin {reset}=ar;pin {preset}=sp;pin {enable}=en;'
                    for i,(pin,_,_) in enumerate(CELLS):
                        body+=f'pin {pin}={"!" if low[i] else ""}q{i};q{i}{".d" if registered[i] else ""}=a;q{i}.oe=en;'
                        if registered[i]:body+=f'q{i}.ar=ar;q{i}.sp=sp;'
                    maps=[]
                    for label,lib in [('default',library),('model',explicit),('archive',archive)]:
                        d=work/label;d.mkdir();(d/'test.pld').write_text(body.replace(';',';\n'))
                        run('cupl',['-jafm0','-u',lib,'test.pld'],d);bits=fuses(d/'test.jed');maps.append(bits)
                        expected=[0]*2752
                        row(expected,2592,columns[reset]);row(expected,2628,columns[preset])
                        for i,(_,first,_) in enumerate(CELLS):
                            row(expected,first*36,columns[enable]);row(expected,(first+1)*36,columns[dp])
                            expected[2664+2*i:2666+2*i]=[1-low[i],int(not registered[i])]
                        assert bits==expected,(dp,phase,mixed,[i for i,(a,b) in enumerate(zip(bits,expected)) if a!=b][:15])
                        if label!='archive':
                            plot=(d/'test.doc').read_text().split('Fuse Plot',1)[1].split('LEGEND',1)[0]
                            assert list(map(int,re.findall(r'Pin #(\d+)',plot)))==[c[0] for c in CELLS]
                            seen=set()
                            for address,chars in re.findall(r'\b(\d{5})\s+(?:(?:Mode|AR|SP|Meta)\s*)?([x-]+)',plot):
                                first=int(address);owned=set(range(first,first+len(chars)))
                                assert chars==''.join('x-'[b] for b in bits[first:first+len(chars)])
                                assert not seen&owned;seen.update(owned)
                            assert seen==set(range(2752))
                        states=[0]*8;vectors=[]
                        for ck,a,ar,sp,en in [('0',0,0,0,1),('C',1,0,0,1),('0',0,0,0,1),('0',1,1,0,1),
                                ('C',0,0,1,1),('0',0,0,0,0),('C',0,0,0,1),('0',1,0,0,1)]:
                            for i in range(8):
                                if ar:states[i]=0
                                elif ck=='C':states[i]=1 if sp else a
                            values=''.join('Z' if not en else 'LH'[states[i] if registered[i] else a] for i in range(8))
                            vectors.append(f'{ck}{a}{ar}{sp}{en}'+values)
                        (d/'test.si').write_text('ORDER:clk,a,ar,sp,en,'+','.join(f'q{i}' for i in range(8))+';\nVECTORS:\n'+'\n'.join(vectors)+'\n')
                        for flags in ('-l','-fl'):run('csim',[flags,'-u',lib,'test'],d)
                        designs+=1
                    assert maps[0]==maps[1]==maps[2]
        # Every output can become a physical input. Its S1 selector must
        # use the repaired local mode bit, including the final two cells.
        for index,(pin,_,_) in enumerate(CELLS):
            other,start,_=CELLS[(index+1)%8]
            work=root/f'input-{pin}';work.mkdir();maps=[]
            for label,lib in [('default',library),('model',explicit),('archive',archive)]:
                d=work/label;d.mkdir()
                (d/'test.pld').write_text(f'Name test;Device p18v8;pin {pin}=a;pin {other}=q;q=a;')
                run('cupl',['-jam0','-u',lib,'test.pld'],d);bits=fuses(d/'test.jed');maps.append(bits)
                assert bits[2665+2*index]==1
                assert bits[(start+1)*36:(start+2)*36]==[int(col!=6+4*index) for col in range(36)]
                assert bits[2680:]==[0]*72
                (d/'test.si').write_text('ORDER:a,q;\nVECTORS:\n0L\n1H\n0L\n')
                for flags in ('-l','-fl'):run('csim',[flags,'-u',lib,'test'],d)
                designs+=1
            assert maps[0]==maps[1]==maps[2]
        for pin,_,capacity in CELLS:
            for registered in (0,1):
                work=root/f'capacity-{pin}-{registered}';work.mkdir()
                terms=[' & '.join(('' if v>>bit&1 else '!')+f'a{bit}' for bit in range(5)) for v in range(32) if v.bit_count()%2]
                base=f'Name test;Device p18v8;pin 1=clk;pin {pin}=q;'+''.join(f'pin {2+i}=a{i};' for i in range(5))
                target='q.d=' if registered else 'q='
                maps=[]
                for lib in (explicit,archive):
                    (work/'test.pld').write_text((base+target+' #\n'.join(terms[:capacity])+';').replace(';',';\n'))
                    run('cupl',['-jam0','-u',lib,'test.pld'],work);maps.append(fuses(work/'test.jed'))
                assert maps[0]==maps[1]
                (work/'test.pld').write_text((base+target+' #\n'.join(terms[:capacity+1])+';').replace(';',';\n'))
                assert 'product terms' in run('cupl',['-jm0','-u',explicit,'test.pld'],work,1).lower();capacities+=1
    print(f'PASS: PAL18V8 model, {designs} independent native designs, {capacities} capacity boundaries, {checks} checks')


if __name__=='__main__':main()
