#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit PAL22P10A model bytes, metadata, plots and native capacity."""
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
from csim_pal22p10 import INPUTS,OUTPUTS,FEEDBACK,QF,POLARITY,product
from defects import fuses

PLOTS={'p22p10a':'6760c3925cf61b828958112496e169d9566763c4dba4b3f08320d9a470f692c3',
       'p22p10alcc':'b51e1a5593cfb8fd45bc7c39032d220a5a96cd22a8dff259fda9c9695bd6eac1'}


def main():
    bindir=Path(sys.argv[1]).resolve();library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    text=(ROOT/'devices/families/pal22p10.dev').read_text()
    models=model.models(syntax.parse(text));data=devcompile.compile_text(text)
    emitted={e['name']:e['image'] for e in catalog.entries(data)}
    archive_data=devcompile.compile_directory(ROOT/'devices',list(PLOTS),hardware=False)
    originals={e['name']:e['image'] for e in catalog.entries(archive_data)}
    installed={e['name']:e['image'] for e in catalog.entries(library.read_bytes())}
    for h in models:
        name=h['mnemonic'];new,old=emitted[name],originals[name]
        attached=catalog.preserve_compatibility(new,old)
        assert installed[name]==attached
        a,b=catalog.records(attached),catalog.records(old)
        assert b[3][0][10]==10 and a[3][0][10]==0
        assert struct.unpack_from('<H',b[3][0],37)[0]==70 and struct.unpack_from('<H',a[3][0],37)[0]==90
        b[3][0][10]=0;struct.pack_into('<H',b[3][0],37,90)
        assert b[11]==[bytearray(24)] and a[11]==[];b[11]=[]
        assert hashlib.sha256(b''.join(b[8])).hexdigest()==PLOTS[name]
        b[8]=a[8];assert a==b,(name,'unreviewed record delta')
        assert set(h['fuse_owners'])==set(range(QF))
        for mc,c in enumerate(h['cells']):
            assert (c['pin'],c['enable'].first_row,c['products'].first_row,c['products'].count)==(23-mc,9*mc,9*mc+1,8)
            assert c['output'].selector==c['polarity'] and c['polarity'].positions==(POLARITY+mc,)
            assert c['output'].sources=={'active_high':c['products'],'active_low':syntax.Expr('call',(syntax.symbol('not'),c['products']))}
            assert c['feedback'].source==f'pin_level({23-mc})'
            assert h['columns'][23-mc]==(FEEDBACK[mc],FEEDBACK[mc]+1)
        rows=catalog.records(old)
        def identity(r):return struct.unpack_from('<H',r)[0],0 if r[4]==14 else struct.unpack_from('<H',r,2)[0],r[4]
        sentinels={key:(31+7*i)%256 for i,key in enumerate(sorted({identity(r) for r in rows[7]}))}
        for r in rows[7]:r[26]=sentinels[identity(r)]
        rows[7].reverse()
        saved=catalog.records(catalog.preserve_compatibility(new,binary.image(rows)))
        assert all(r[26]==sentinels[identity(r)] for r in saved[7])
    for before,after in [('rows = 90','rows = 89'),('columns = 44','columns = 42'),
            ('fuses = 3970','fuses = 3971'),('default_fuse = 0','default_fuse = 1'),
            ('ground = 12','ground = 13'),('connected = 0 disconnected = 1','connected = 1 disconnected = 0'),
            ('enable_row = 9','enable_row = 8'),('enable_row + 1, 8','enable_row + 1, 9'),
            ('polarity_fuse = 3961','polarity_fuse = 3960'),('active_low = 0 active_high = 1','active_low = 1 active_high = 0'),
            ('source = pin_level(pin)','source = sum'),('source = sum polarity','source = state.q polarity'),
            ('feedback_column = 6','feedback_column = 4'),('pin 1 { high = 2 low = 3 }','pin 1 { high = 0 low = 1 }'),
            ('unconnected = [1, 8, 15, 22]','unconnected = [1, 8, 15, 21]')]:
        assert before in text
        try:devcompile.compile_text(text.replace(before,after))
        except syntax.Error:pass
        else:raise AssertionError(('accepted invalid model',after))
    checks=designs=capacities=0
    with tempfile.TemporaryDirectory(prefix='devpal22p10-') as temp:
        root=Path(temp);explicit=root/'model.dl';explicit.write_bytes(data);archive=root/'archive.dl';archive.write_bytes(archive_data)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1;assert p.returncode==expected,(work.name,args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        for h in models:
            name=h['mnemonic'];pin=h['package'].number
            for lib,wanted in [(library,installed[name]),(explicit,emitted[name]),(archive,originals[name])]:
                output=root/'loaded.image';run('devlib_read_test',[lib,name,output],root);assert output.read_bytes()==wanted
            for (dp,column),phase,inverse in itertools.product(INPUTS,(0,1),(0,1)):
                body=f'Name test;Device {name};pin {pin(dp)}=a;'
                expected=[0]*QF
                for mc,op in enumerate(OUTPUTS):
                    negative=(mc+phase)%2
                    body+=f'pin {pin(op)}={"!" if negative else ""}q{mc};q{mc}={"!" if inverse else ""}a;'
                    product(expected,9*mc);product(expected,9*mc+1,column+inverse);expected[POLARITY+mc]=1-negative
                for label,lib in [('default',library),('model',explicit),('archive',archive)]:
                    work=root/f'{name}-{dp}-{phase}-{inverse}-{label}';work.mkdir()
                    (work/'test.pld').write_text(body.replace(';',';\n'))
                    run('cupl',['-jafm0','-u',lib,'test.pld'],work);bits=fuses(work/'test.jed');assert bits==expected
                    if label!='archive':
                        plot=(work/'test.doc').read_text().split('Fuse Plot',1)[1].split('LEGEND',1)[0]
                        assert list(map(int,re.findall(r'Pin #(\d+)',plot)))==[pin(p) for p in OUTPUTS]
                        seen=set()
                        for address,chars in re.findall(r'\b(\d{5})\s+([x-]+)',plot):
                            first=int(address);owned=set(range(first,first+len(chars)))
                            assert chars==''.join('x-'[v] for v in bits[first:first+len(chars)])
                            assert not seen&owned;seen.update(owned)
                        assert seen==set(range(QF))
                    (work/'test.si').write_text('ORDER:a,'+','.join(f'q{mc}' for mc in range(10))+';\nVECTORS:\n'+
                        '\n'.join(str(a)+'LH'[a^inverse]*10 for a in (0,1,0))+'\n')
                    for mode in ('-l','-fl'):run('csim',[mode,'-u',lib,'test'],work)
                    designs+=1
            terms=[' & '.join(('' if value>>i&1 else '!')+f'a{i}' for i in range(5)) for value in range(32) if value.bit_count()%2]
            for output,negative,enable in itertools.product(OUTPUTS,(0,1),(False,True)):
                work=root/f'capacity-{name}-{output}-{negative}-{enable}';work.mkdir()
                base=f'Name test;Device {name};pin {pin(output)}={"!" if negative else ""}q;'+''.join(f'pin {pin(i+2)}=a{i};' for i in range(5))
                target,capacity=('q.oe=',1) if enable else ('q=',8)
                if enable:base+='q=a0;'
                maps=[]
                for lib in (explicit,archive):
                    (work/'test.pld').write_text((base+target+' # '.join(terms[:capacity])+';').replace(';',';\n'))
                    run('cupl',['-jam0','-u',lib,'test.pld'],work);maps.append(fuses(work/'test.jed'))
                assert maps[0]==maps[1]
                (work/'test.pld').write_text((base+target+' # '.join(terms[:capacity+1])+';').replace(';',';\n'))
                assert 'product terms' in run('cupl',['-jm0','-u',explicit,'test.pld'],work,1).lower()
                capacities+=1
    print(f'PASS: two PAL22P10A models, {designs} full native maps, {capacities} capacity boundaries, {checks} checks')


if __name__=='__main__':main()
