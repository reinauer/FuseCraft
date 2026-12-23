#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit PAL23S8 hardware, archival records, maps and complete fuse plots."""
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
from csim_pal23s8 import INPUTS,CELLS,BURIED,OBSERVED,CONFIGURABLE,row
from defects import fuses


def audit(actual,original):
    a,b=map(catalog.records,(actual,original))
    for offset,code,old,new in [(0,'H',6,1),(10,'B',8,0),(37,'H',140,135)]:
        assert struct.unpack_from('<'+code,b[3][0],offset)[0]==old
        assert struct.unpack_from('<'+code,a[3][0],offset)[0]==new
        struct.pack_into('<'+code,b[3][0],offset,new)
    assert b[11]==[bytearray(24)] and not a[11];b[11]=[]
    assert hashlib.sha256(b''.join(b[8])).hexdigest()==PLOT_HASH
    b[8]=a[8]
    assert a==b,[i for i,(x,y)in enumerate(zip(a,b))if x!=y]


PLOT_HASH='396264b830c6e5d767d1f89d0599a71ba013df7c6b9e79689f1da608d877f563'


def main():
    bindir=Path(sys.argv[1]).resolve();library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    source=(ROOT/'devices/families/pal23s8.dev').read_text()
    hardware=model.models(syntax.parse(source));assert len(hardware)==1;h=hardware[0]
    data=devcompile.compile_text(source);new=images(data)['p23s8']
    archive_data=devcompile.compile_directory(ROOT/'devices',['p23s8'],hardware=False)
    original=images(archive_data)['p23s8'];default=images(library.read_bytes())['p23s8']
    attached=catalog.preserve_compatibility(new,original);audit(attached,original);assert default==attached
    assert set(h['fuse_owners'])==set(range(6234))
    assert h['columns']=={p:(c,c+1)for p,c in INPUTS.items()}
    assert h['package'].pins==20
    for c in h['cells']:
        pin=c['pin'];oe,first,count,column,sel=CELLS[pin];p=c['products'];r=c['register']
        assert(p['enable'].first_row,p['sum'].first_row,p['sum'].count)==(oe,first,count)
        assert r.data==p['sum'] and r.clock.source==1 and r.clock.edge=='rising'
        assert r.power_up=='unspecified' and r.kind=='d'
        assert r.asynchronous_reset.first_row==134 and r.synchronous_preset.first_row==133
        assert c['selectors']['enable_polarity'].positions==(sel,) and c['selectors']['enable_polarity'].choices==dict(high=0,low=1)
        assert c['selectors']['polarity'].positions==(sel+1,) and c['selectors']['polarity'].choices==dict(negative=0,positive=1)
        assert c['feedback'].high_column==column and c['feedback'].low_column==column+1
        assert c['configurable']==(pin in CONFIGURABLE)
        if pin in CONFIGURABLE:
            assert c['selectors']['drive'].positions==(sel+2,)
            assert c['selectors']['feedback'].positions==(sel+3,)
            assert c['feedback'].source.sources['register']==syntax.Expr('call',(syntax.symbol('not'),r))
        if pin in OBSERVED:
            assert isinstance(c['output'],SignalMux) and c['output'].control.first_row==132
            b=next(b for b in h['buried'] if b['node']==OBSERVED[pin])
            assert c['output'].high==syntax.Expr('call',(syntax.symbol('not'),b['register']))
        else:assert c['output']==c['normal']
    for b in h['buried']:
        first,count,col=BURIED[b['node']]
        assert(b['products']['sum'].first_row,b['products']['sum'].count)==(first,count)
        assert(b['feedback'].high_column,b['feedback'].low_column)==(col,col+1)
        assert b['feedback'].source==syntax.Expr('call',(syntax.symbol('not'),b['register']))
    records=catalog.records(original)
    def identity(r):return u16(r,0),0 if r[4]==14 else u16(r,2),r[4],r[5]
    sentinels={key:(17+11*i)%256 for i,key in enumerate(sorted({identity(r)for r in records[7]}))}
    for r in records[7]:r[26]=sentinels[identity(r)]
    records[7].reverse()
    for i in (4,5,7,20):records[3][0][i]=31+i
    mapped=catalog.records(catalog.preserve_compatibility(new,binary.image(records)))
    assert all(r[26]==sentinels[identity(r)]for r in mapped[7])
    assert all(mapped[3][0][i]==31+i for i in(4,5,7,20))
    for before,after in [('rows = 135','rows = 134'),('columns = 46','columns = 44'),
            ('first_row = 9','first_row = 8'),('terms = 12','terms = 13'),
            ('first_selector = 6214','first_selector = 6210'),('negative = 0 positive = 1','negative = 1 positive = 0'),
            ('register = 0 pad = 1','register = 1 pad = 0'),('high = 0 low = 1','high = 1 low = 0'),
            ('power_up = unspecified','power_up = low'),('simulation_startup = low','simulation_startup = high'),
            ('edge = rising','edge = falling'),('observe_node = 25','observe_node = 26'),
            ('product(logic, 132)','product(logic, 131)'),('product(logic, 134)','product(logic, 133)'),
            ('node = 21 first_row','node = 22 first_row'),('feedback_column = 22','feedback_column = 20'),
            ('source = not(state.q)','source = state.q'),('pin_level(pin)','state.q'),
            ('ground = 10','ground = 9'),('pins = 20','pins = 24'),('mnemonic = p23s8','mnemonic = p23sv8')]:
        assert before in source
        try:devcompile.compile_text(source.replace(before,after))
        except syntax.Error:pass
        else:raise AssertionError(('accepted invalid PAL23S8',after))
    checks=maps=capacities=0
    with tempfile.TemporaryDirectory(prefix='devpal23s8-')as temp:
        root=Path(temp);explicit=root/'model.dl';explicit.write_bytes(data)
        archive=root/'archive.dl';archive.write_bytes(archive_data)
        def run(tool,args,work,wanted=0):
            nonlocal checks
            exe=bindir/(tool+('.exe'if os.name=='nt'else''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1;assert p.returncode==wanted,(work.name,args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        for lib,wanted in [(library,default),(explicit,new),(archive,original)]:
            loaded=root/'loaded';run('devlib_read_test',[lib,'p23s8',loaded],root);assert loaded.read_bytes()==wanted
        for (pin,column),phase,inverse in itertools.product(INPUTS.items(),(0,1),(0,1)):
            en,obs,sp,ar=[p for p in INPUTS if p!=pin][:4]
            source='Name test;Device p23s8;pin 1=clk;'+''.join(f'pin {p}={n};'for p,n in [(pin,'a'),(en,'en'),(obs,'obs'),(sp,'sp'),(ar,'ar')])
            polarity={p:(p+phase)%2 for p in CELLS}
            for p in CELLS:source+=f'pin {p}={"!"if polarity[p]else""}q{p};q{p}.d={"!"if inverse else""}a;q{p}.oe=en;'
            for n in BURIED:source+=f'pinnode {n}=r{n};r{n}.d=a;'
            source+='q19.obs=obs;q19.sp=sp;q19.ar=ar;'
            expected=[0]*6234
            for p,(oe,first,count,col,sel)in CELLS.items():
                row(expected,oe,INPUTS[en]);row(expected,first,column+inverse);expected[sel+1]=1-polarity[p]
            for first,count,col in BURIED.values():row(expected,first,column)
            for r,p in[(132,obs),(133,sp),(134,ar)]:row(expected,r,INPUTS[p])
            vectors=[];state=buried=0;previous=0
            for ck,a,enable,observe,preset,reset in[(0,0,1,0,0,1),(0,0,1,0,0,0),(1,1,1,0,0,0),
                    (0,0,1,1,0,0),(0,0,0,1,0,0),(1,0,1,0,1,0),(0,0,1,1,0,0),(0,1,1,0,0,1)]:
                if reset:state=buried=0
                elif ck and not previous:state=1 if preset else a^inverse;buried=1 if preset else a
                previous=ck
                outputs=''.join('Z'if not enable else'LH'[(1-buried)^polarity[p]if observe and p in OBSERVED else state]for p in CELLS)
                vectors.append(f'{ck}{a}{enable}{observe}{preset}{reset}'+outputs+'LH'[buried]*6)
            header='ORDER:clk,a,en,obs,sp,ar,'+','.join([*(f'q{p}'for p in CELLS),*(f'r{n}'for n in BURIED)])+';\nVECTORS:\n'
            for label,lib in[('default',library),('model',explicit),('archive',archive)]:
                work=root/f'{pin}-{phase}-{inverse}-{label}';work.mkdir();(work/'test.pld').write_text(source.replace(';',';\n'))
                run('cupl',['-jafm0','-u',lib,'test.pld'],work);actual=fuses(work/'test.jed')
                assert actual==expected,(work.name,[i for i,(a,b)in enumerate(zip(actual,expected))if a!=b][:30])
                if label!='archive':
                    plot=(work/'test.doc').read_text().split('Fuse Plot',1)[1].split('LEGEND',1)[0];seen=set()
                    for address,chars in re.findall(r'\b(\d{5})\s+(?:Mode\s*)?([x-]+)',plot):
                        first=int(address);owned=set(range(first,first+len(chars)))
                        assert chars==''.join('x-'[b]for b in actual[first:first+len(chars)])
                        assert not seen&owned;seen.update(owned)
                    assert seen==set(range(6234)),(sorted(set(range(6234))-seen)[:20],plot[-600:])
                (work/'test.si').write_text(header+'\n'.join(vectors)+'\n')
                for flags in('-l','-fl'):run('csim',[flags,'-u',lib,'test'],work)
                maps+=1
        terms=[' & '.join((''if v>>i&1 else'!')+f'a{i}'for i in range(6))for v in range(64)if v.bit_count()%2]
        for p,capacity in[(p,v[2])for p,v in CELLS.items()]+[(p,v[1])for p,v in BURIED.items()]:
            work=root/f'capacity-{p}';work.mkdir()
            base='Name test;Device p23s8;pin 1=clk;'+''.join(f'pin {i+2}=a{i};'for i in range(6))
            base+=f'{"pinnode"if p>20 else"pin"} {p}=q;'
            for count,wanted in[(capacity,0),(capacity+1,1)]:
                (work/'test.pld').write_text((base+'q.d='+' #\n'.join(terms[:count])+';').replace(';',';\n'))
                out=run('cupl',['-jam0','-u',explicit,'test.pld'],work,wanted)
                if wanted:assert'product terms'in out.lower()
                capacities+=1
            for control in(['oe']if p<20 else[])+['obs','ar','sp']:
                for expression,wanted in[('a1',0),('a1 # a2',1)]:
                    (work/'test.pld').write_text((base+f'q.d=a0;q.{control}={expression};').replace(';',';\n'))
                    out=run('cupl',['-jam0','-u',explicit,'test.pld'],work,wanted)
                    if wanted:assert'product terms'in out.lower()
                    capacities+=1
    print(f'PAL23S8 hardware: {maps} full maps, {capacities} capacity cases, {checks} checks')


if __name__=='__main__':main()
