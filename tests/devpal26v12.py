#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit PAL26V12 clocks, feedback muxes, native maps and capacity limits."""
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
from devlang.compare import canonical,images,u16
from csim_pal26 import CELLS
from defects import fuses


def main():
    bindir=Path(sys.argv[1]).resolve();library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None);env.pop('FITTERDIR',None)
    text=(ROOT/'devices/families/pal26v12.dev').read_text();h,=model.models(syntax.parse(text));data=devcompile.compile_text(text)
    new=images(data)['p26v12'];default=images(library.read_bytes())['p26v12']
    archive_data=devcompile.compile_directory(ROOT/'devices',['p26v12'],hardware=False);old=images(archive_data)['p26v12']
    a,_=canonical(new,repairs=False,family='pal26v12');b,_=canonical(old,repairs=False,family='pal26v12')
    for offset,before,after in ((0,4,1),(37,120,150)):
        assert u16(b[3][0],offset)==before;struct.pack_into('<H',b[3][0],offset,after)
    repaired=0
    for r in b[6]:
        if 15<=u16(r,2)<=20 and r[4]==37:
            expected=7847-(u16(r,2)-15)
            assert struct.unpack_from('<I',r,12)[0]==expected-10
            struct.pack_into('<I',r,12,expected);repaired+=1
    assert repaired==6
    assert hashlib.sha256(b''.join(b[8])).hexdigest()=='ef0c0c104467cdd46f905432a442e515a4afd18783ad82bb215ee53b22210978'
    a[8]=b[8]=[];assert a==b
    assert default==catalog.preserve_compatibility(new,old)
    assert set(h['fuse_owners'])==set(range(7848))
    for i,(c,(pin,start,count)) in enumerate(zip(h['cells'],CELLS)):
        assert (c['pin'],c['enable'].first_row,c['products'].count)==(pin,start,count)
        assert c['mode'].positions==(7800+i,7812+i)
        assert c['clock'].positions==(7824+i,) and c['feedback_mode'].positions==(7836+i,)
        assert c['register'].data==c['products']
        assert {name:(ck.source,ck.edge) for name,ck in c['register'].clock.sources.items()}=={'pin1':(1,'rising'),'pin4':(4,'rising')}
        for key,mux in c['feedback'].source.sources.items():
            expected={'automatic':'inverted(state.q)','opposite':f'pin_level({pin})'} if key.startswith('registered') else {'automatic':f'pin_level({pin})','opposite':'inverted(state.q)'}
            assert mux.selector==c['feedback_mode'] and mux.sources==expected
        for key,value in c['output'].sources.items():
            expected='state.q' if key.startswith('registered') else c['products']
            if key.endswith('inverted'):expected=syntax.Expr('call',(syntax.symbol('not'),expected))
            assert value==expected
    records=catalog.records(old)
    def identity(r):return u16(r,0),0 if r[4]==14 else u16(r,2),r[4]
    widths={k:(37+13*i)%256 for i,k in enumerate(sorted({identity(r) for r in records[7]}))}
    for r in records[7]:r[26]=widths[identity(r)]
    records[7].reverse()
    attached=catalog.records(catalog.preserve_compatibility(new,binary.image(records)))
    assert all(r[26]==widths[identity(r)] for r in attached[7])
    for before,after in [('terms = 8 mode_fuse = 7800','terms = 9 mode_fuse = 7800'),('enable_row = 10','enable_row = 9'),
            ('mode_fuse = 7801','mode_fuse = 7800'),('mode_fuse + 12','mode_fuse + 1'),
            ('clock_fuse = 7825','clock_fuse = 7824'),('feedback_fuse = 7837','feedback_fuse = 7836'),
            ('pin4 = 0 pin1 = 1','pin4 = 1 pin1 = 0'),('opposite = 0 automatic = 1','opposite = 1 automatic = 0'),
            ('registered_normal = 1','registered_normal = 0'),('power_up = low','power_up = unknown'),
            ('registered_automatic = inverted(state.q)','registered_automatic = state.q'),
            ('combinational_opposite = inverted(state.q)','combinational_opposite = pin_level(pin)'),
            ('pin 28 { high = 2 low = 3 }','pin 28 { high = 0 low = 1 }'),('edge = rising','edge = falling')]:
        assert before in text
        try:devcompile.compile_text(text.replace(before,after))
        except syntax.Error:pass
        else:raise AssertionError(('accepted invalid PAL26V12',after))
    checks=designs=capacities=0
    with tempfile.TemporaryDirectory(prefix='devpal26v12-') as temp:
        root=Path(temp);explicit=root/'model.dl';explicit.write_bytes(data);archive=root/'archive.dl';archive.write_bytes(archive_data)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1;assert p.returncode==expected,(work.name,args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        loaded=root/'loaded.image';run('devlib_read_test',[library,'p26v12',loaded],root);assert loaded.read_bytes()==default
        inputs=[2,3,5,6,8,9,10,11,12,13,14,28]
        columns={p:4*i for i,p in enumerate([1,2,3,4,5,6,8,9,10,11,12,13,14])};columns[28]=2
        for i,(pin,start,count) in enumerate(CELLS):
            other,other_row,_=CELLS[(i+1)%12];dp=inputs[i]
            for clock,low,feedback in itertools.product((1,4),(0,1),('dfb','io')):
                work=root/f'{pin}-{clock}-{low}-{feedback}';work.mkdir()
                body=f'Name test;Device p26v12;pin {clock}=clk;pin {dp}=a;pin {pin}={"!" if low else ""}q;pin {other}=y;q.d=a;q.ckmux=clk;y=q.{feedback};'
                maps=[]
                for label,lib in [('default',library),('model',explicit),('archive',archive)]:
                    d=work/label;d.mkdir();(d/'test.pld').write_text(body.replace(';',';\n'))
                    run('cupl',['-jafm0','-u',lib,'test.pld'],d);bits=fuses(d/'test.jed');maps.append(bits)
                    assert bits[(start+1)*52:(start+2)*52]==[int(col!=columns[dp]) for col in range(52)]
                    assert [bits[pos+i] for pos in (7800,7812,7824,7836)]==[1-low,0,int(clock==1),int(feedback=='dfb')]
                    expected_col=6+4*i+(1 if feedback=='dfb' else low)
                    assert bits[(other_row+1)*52:(other_row+2)*52]==[int(col!=expected_col) for col in range(52)]
                    if label!='archive':
                        plot=(d/'test.doc').read_text().split('Fuse Plot',1)[1].split('LEGEND',1)[0]
                        assert list(map(int,re.findall(r'Pin #(\d+)',plot)))==[c[0] for c in CELLS]
                        seen=set()
                        for address,chars in re.findall(r'\b(\d{5})\s+(?:(?:Pol|Mode|Clock|Feed|AR|SP)\s*)?([x-]+)',plot):
                            first=int(address);owned=set(range(first,first+len(chars)))
                            assert chars==''.join('x-'[b] for b in bits[first:first+len(chars)])
                            assert not seen&owned;seen.update(owned)
                        assert seen==set(range(7848))
                    (d/'test.si').write_text('ORDER:clk,a,q,y;\nVECTORS:\n00LL\nC1HH\n00HH\nC0LL\n')
                    for flags in ('-l','-fl'):run('csim',[flags,'-u',lib,'test'],d)
                    designs+=1
                assert maps[0]==maps[1]==maps[2]
        for pin,_,capacity in CELLS:
            for registered in (0,1):
                work=root/f'capacity-{pin}-{registered}';work.mkdir()
                terms=[' & '.join(('' if v>>bit&1 else '!')+f'a{bit}' for bit in range(6)) for v in range(64) if v.bit_count()%2]
                base=f'Name test;Device p26v12;pin 1=clk;pin {pin}=q;'+''.join(f'pin {p}=a{i};' for i,p in enumerate([2,3,5,6,8,9]))
                if registered:base+='q.ckmux=clk;'
                target='q.d=' if registered else 'q='
                maps=[]
                for lib in (explicit,archive):
                    (work/'test.pld').write_text((base+target+' #\n'.join(terms[:capacity])+';').replace(';',';\n'))
                    run('cupl',['-jam0','-u',lib,'test.pld'],work);maps.append(fuses(work/'test.jed'))
                assert maps[0]==maps[1]
                (work/'test.pld').write_text((base+target+' #\n'.join(terms[:capacity+1])+';').replace(';',';\n'))
                assert 'product terms' in run('cupl',['-jm0','-u',explicit,'test.pld'],work,1).lower();capacities+=1
    print(f'PASS: PAL26V12 model, {designs} independent native designs, {capacities} capacity boundaries, {checks} checks')


if __name__=='__main__':main()
