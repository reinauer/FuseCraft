#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit PAL32VX10 hardware, exact catalog bytes and emitted fuse maps."""
import hashlib
import itertools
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
from devlang.hardware import Mux,SignalMux
from csim_fixed_pal import DIP24_TO_LCC
from defects import fuses

# AMD Programmable Logic Handbook/Data Book (1988), numbered array p.5-78.
CELLS=[(23,1,8),(22,12,10),(21,25,12),(20,40,14),(19,57,16),
       (18,76,16),(17,95,14),(16,112,12),(15,127,10),(14,140,8)]
INPUTS=[(1,0),*[(p,6*(p-1)) for p in range(2,12)],(13,62)]
PLOTS={'p32vx10':'8300ee8c0f8d2d0fd97ef4aedce4f612fb041b96260dfef30e0a0f5771b4e45a',
       'p32vx10lcc':'5cc0ad117c6b5ad31485ce5e5f1e244c594a83acb34122866a859b08cadcf9f7'}


def row(bits,number,*columns):
    bits[number*64:(number+1)*64]=[1]*64
    for column in columns:bits[number*64+column]=0


def audit(actual,original,name):
    a,b=map(catalog.records,(actual,original))
    assert u16(b[3][0],37)==120 and u16(a[3][0],37)==152
    struct.pack_into('<H',b[3][0],37,152)
    assert b[3][0][9:11]==bytes([0,10]) and a[3][0][9:11]==bytes(2)
    b[3][0][10]=0
    if name.endswith('lcc'):
        assert u16(b[3][0],41)==35 and u16(a[3][0],41)==39
        struct.pack_into('<H',b[3][0],41,39)
        changed=0
        for r in b[6]:
            if u16(r,2)==19 and r[4] in (0,34) and r[5]==11:
                assert u16(r,0)==22 and r[7:9]==bytes([44,43]);r[8]=45;changed+=1
        assert changed==2
        for i,r in enumerate(b[6][-4:]):
            assert u16(r,0)==35 and u16(r,2)==[1,8,15,22][i] and r[5]==19
            struct.pack_into('<H',r,0,35+i)
    assert hashlib.sha256(b''.join(b[8])).hexdigest()==PLOTS[name]
    b[8]=a[8]
    assert b[11]==[bytearray(24)] and not a[11];b[11]=[]
    assert a==b,(name,[i for i,(x,y)in enumerate(zip(a,b))if x!=y])


def main():
    bindir=Path(sys.argv[1]).resolve();library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    text=(ROOT/'devices/families/pal32vx10.dev').read_text()
    hardware=model.models(syntax.parse(text));data=devcompile.compile_text(text)
    new,default=images(data),images(library.read_bytes())
    archive_data=devcompile.compile_directory(ROOT/'devices',new,hardware=False);old=images(archive_data)
    for h in hardware:
        name=h['mnemonic'];attached=catalog.preserve_compatibility(new[name],old[name])
        audit(attached,old[name],name);assert default[name]==attached
        assert set(h['fuse_owners'])==set(range(9738)) and h['columns']=={p:(c,c+1)for p,c in INPUTS}
        assert h['reset'].first_row==0 and h['preset'].first_row==151
        for i,(c,(pin,start,count)) in enumerate(zip(h['cells'],CELLS)):
            products=c['products'];r=c['register']
            assert (c['pin'],products['enable'].first_row,products['sum'].count)==(pin,start,count)
            assert [products[k].first_row for k in ('bypass','xor_term','sum')]==[start+1,start+2,start+3]
            assert r.data==syntax.Expr('call',(syntax.symbol('xor'),products['xor_term'],products['sum']))
            assert r.clock.source==1 and r.clock.edge=='rising' and r.power_up=='high'
            assert r.synchronous_reset==h['reset'] and r.asynchronous_preset==h['preset']
            assert r.asynchronous_reset is None and r.synchronous_preset is None
            assert c['polarity'].positions==(9728+i,) and c['polarity'].choices==dict(q=0,qbar=1)
            assert isinstance(c['bypass'],SignalMux) and c['bypass'].control==products['bypass']
            assert c['bypass'].high==r.data and isinstance(c['bypass'].low,Mux)
            assert c['bypass'].low.sources==dict(q=r,qbar=syntax.Expr('call',(syntax.symbol('not'),r)))
            assert c['output']==syntax.Expr('call',(syntax.symbol('not'),c['bypass']))
            rf,pf=c['feedback']['register'],c['feedback']['pad']
            assert (rf.high_column,rf.low_column,rf.alias)==(2+6*i,3+6*i,34-i)
            assert rf.source==syntax.Expr('call',(syntax.symbol('not'),r))
            assert c['register_alias'].source==r and c['register_alias'].alias==34-i
            assert (c['register_alias'].high_column,c['register_alias'].low_column)==(3+6*i,2+6*i)
            assert (pf.high_column,pf.low_column)==(4+6*i,5+6*i)
            assert pf.source==syntax.Expr('call',(syntax.symbol('pin_level'),pin))
        raw=catalog.records(old[name])
        def identity(r):return u16(r,0),0 if r[4]==14 else u16(r,2),r[4],r[5]
        sentinels={k:(11+7*i)%256 for i,k in enumerate(sorted({identity(r)for r in raw[7]}))}
        for r in raw[7]:r[26]=sentinels[identity(r)]
        raw[7].reverse()
        mapped=catalog.records(catalog.preserve_compatibility(new[name],binary.image(raw)))
        assert all(r[26]==sentinels[identity(r)] for r in mapped[7])
    for before,after in [('terms = 8 polarity_fuse','terms = 9 polarity_fuse'),
            ('first_row = 12','first_row = 11'),('polarity_fuse = 9729','polarity_fuse = 9728'),
            ('q = 0 qbar = 1','q = 1 qbar = 0'),('power_up = high','power_up = low'),
            ('source = not(state.q)','source = state.q'),('source = pin_level(pin)','source = state.q'),
            ('alias_source = state.q','alias_source = not(state.q)'),('alias = 33','alias = 34'),
            ('edge = rising','edge = falling'),('ground = 12','ground = 11'),
            ('product(logic, 151)','product(logic, 150)'),('product(logic, 0)','product(logic, 1)'),
            ('pin 13 { high = 62 low = 63 }','pin 13 { high = 60 low = 61 }'),
            ('fuses = 9738','fuses = 9739'),('mnemonic = p32vx10 }','mnemonic = p32vx10test }'),
            ('physical = [2..7, 9..14, 16..21, 23..28]','physical = [1..24]')]:
        assert before in text,before
        try:devcompile.compile_text(text.replace(before,after))
        except syntax.Error:pass
        else:raise AssertionError(('accepted invalid PAL32VX10',after))
    checks=designs=capacities=0
    with tempfile.TemporaryDirectory(prefix='devpal32vx10-') as temp:
        root=Path(temp);explicit=root/'model.dl';explicit.write_bytes(data)
        archive=root/'archive.dl';archive.write_bytes(archive_data)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe'if os.name=='nt'else''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1;assert p.returncode==expected,(work.name,args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        for name in new:
            pin=lambda p:DIP24_TO_LCC[p]if name.endswith('lcc')else p
            loaded=root/'loaded.image';run('devlib_read_test',[library,name,loaded],root)
            assert loaded.read_bytes()==default[name]
            for (dp,dc),phase,inverse in itertools.product(INPUTS,(0,1),(0,1)):
                available=[p for p,c in INPUTS if p not in (1,dp)]
                bp,en,byp,sr,ap=available[:5];cols=dict(INPUTS)
                labels={dp:'a',bp:'b',en:'en',byp:'byp',sr:'sr',ap:'ap'}
                if dp==1:labels[1]='clk'
                else:labels[1]='clk'
                source=f'Name test;Device {name};'+''.join(f'pin {pin(p)}={label};'for p,label in labels.items())
                signal='clk'if dp==1 else'a';low=[(i+phase)%2 for i in range(10)]
                for i,(p,start,count) in enumerate(CELLS):
                    source+=f'pin {pin(p)}={"!"if low[i]else""}q{i};q{i}.d={"!"if inverse else""}{signal} $ b;'
                    source+=f'q{i}.oe=en;q{i}.byp=byp;q{i}.sr=sr;q{i}.ap=ap;'
                maps=[]
                for label,lib in [('default',library),('model',explicit),('archive',archive)]:
                    work=root/f'{name}-{dp}-{phase}-{inverse}-{label}';work.mkdir()
                    (work/'test.pld').write_text(source.replace(';',';\n'))
                    run('cupl',['-jafm0','-u',lib,'test.pld'],work);bits=fuses(work/'test.jed');maps.append(bits)
                    expected=[0]*9738;row(expected,0,cols[sr]);row(expected,151,cols[ap])
                    for i,(p,start,count)in enumerate(CELLS):
                        for offset,col in [(0,cols[en]),(1,cols[byp]),(2,dc+inverse),(3,cols[bp])]:row(expected,start+offset,col)
                        expected[9728+i]=1-low[i]
                    assert bits==expected,(name,dp,phase,inverse,[i for i,(a,b)in enumerate(zip(bits,expected))if a!=b][:20])
                    if label!='archive':
                        plot=(work/'test.doc').read_text().split('Fuse Plot',1)[1].split('LEGEND',1)[0]
                        assert list(map(int,re.findall(r'Pin #(\d+)',plot)))==[pin(c[0])for c in CELLS]
                        seen=set()
                        for address,chars in re.findall(r'\b(\d{5})\s+(?:(?:Mode|SR|AP)\s*)?([x-]+)',plot):
                            first=int(address);owned=set(range(first,first+len(chars)))
                            assert chars==''.join('x-'[b]for b in bits[first:first+len(chars)])
                            assert not seen&owned;seen.update(owned)
                        assert seen==set(range(9738)),sorted(set(range(9738))-seen)[:20]
                    state=1;previous=0;vectors=[]
                    sequence=[(0,0,0,1,0,0,0),(1,1,0,1,0,0,0),(0,0,1,1,1,0,0),
                              (0,1,1,1,0,0,0),(1,0,1,1,1,0,0),(0,0,0,1,0,0,0),
                              (0,0,0,1,1,0,1),(0,0,0,1,0,0,0),(1,1,0,1,1,1,0),
                              (0,0,0,1,0,0,0),(1,1,0,0,0,0,0),(0,0,0,1,0,0,0)]
                    for ck,a,b,oe,bypass,reset,preset in sequence:
                        value=ck if dp==1 else a;data_value=value^inverse^b
                        # a register whose data reads the clock pin loads
                        # the level before the edge
                        loaded=(previous if dp==1 else a)^inverse^b
                        if preset:state=1
                        elif ck and not previous:state=0 if reset else loaded
                        previous=ck
                        values=''.join('Z'if not oe else'LH'[(1^data_value^low[i])if bypass else state]for i in range(10))
                        vectors.append(f'{ck}'+(''if dp==1 else str(a))+f'{b}{oe}{bypass}{reset}{preset}'+values)
                    order='clk,'+(''if dp==1 else'a,')+'b,en,byp,sr,ap,'+','.join(f'q{i}'for i in range(10))
                    (work/'test.si').write_text('ORDER:'+order+';\nVECTORS:\n'+'\n'.join(vectors)+'\n')
                    for flags in ('-l','-fl'):run('csim',[flags,'-u',lib,'test'],work)
                    designs+=1
                assert maps[0]==maps[1]==maps[2]
            for p,start,capacity in CELLS:
                work=root/f'capacity-{name}-{p}';work.mkdir()
                terms=[' & '.join((''if v>>bit&1 else'!')+f'a{bit}'for bit in range(6))for v in range(64)if v.bit_count()%2]
                base=f'Name test;Device {name};pin {pin(1)}=clk;pin {pin(p)}=q;'+''.join(f'pin {pin(2+i)}=a{i};'for i in range(6))
                for count,wanted in [(capacity,0),(capacity+1,1)]:
                    (work/'test.pld').write_text((base+'q.d=a0 $ ('+' #\n'.join(terms[:count])+');').replace(';',';\n'))
                    result=run('cupl',['-jam0','-u',explicit,'test.pld'],work,wanted)
                    if wanted:assert 'product terms'in result.lower()
                    capacities+=1
                for control in ('oe','byp','sr','ap'):
                    for expression,wanted in [('a1',0),('a1 # a2',1)]:
                        body=base+f'q.d=a0;q.{control}={expression};'
                        (work/'test.pld').write_text(body.replace(';',';\n'))
                        result=run('cupl',['-jam0','-u',explicit,'test.pld'],work,wanted)
                        if wanted:assert 'product terms'in result.lower()
                        capacities+=1
    print(f'PASS: PAL32VX10 models, {designs} full maps and two simulation paths, {capacities} capacity cases, {checks} checks')


if __name__=='__main__':main()
