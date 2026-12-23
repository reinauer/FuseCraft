#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL18P8/U8 dataflow, archival-byte audit and independent native maps."""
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
from devlang.hardware import Mux
from csim_pal18pu import INPUTS,FEEDBACK,blank,mode,row
from defects import fuses


def main():
    bindir=Path(sys.argv[1]).resolve();library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    text=(ROOT/'devices/families/pal18pu.dev').read_text()
    models={h['mnemonic']:h for h in model.models(syntax.parse(text))}
    data=devcompile.compile_text(text);new=images(data);defaults=images(library.read_bytes())
    archived=devcompile.compile_directory(ROOT/'devices',list(models),hardware=False);old=images(archived)
    for name,h in models.items():
        universal=name=='p18u8';a=catalog.records(catalog.preserve_compatibility(new[name],old[name]));b=catalog.records(old[name])
        # The only active-record deltas are reviewed compiler allocation
        # fields and ignored operands. Every other byte must be identical.
        assert a[3][0][:2]==b[3][0][:2]==bytes([2 if universal else 3,0])
        assert b[3][0][10]==8 and a[3][0][10]==0;b[3][0][10]=0
        assert u16(b[3][0],37)==(120 if universal else 70)
        struct.pack_into('<H',b[3][0],37,74 if universal else 72)
        assert u16(b[3][0],29)==72
        if universal:struct.pack_into('<H',b[3][0],29,74)
        if universal:
            ignored=0
            for r in b[7]:
                pin=u16(r,2)
                if r[4]==2 and 12<=pin<=17:
                    assert u16(r,0)==3*(19-pin)+1 and r[27]==0
                    assert struct.unpack_from('<I',r,10)[0]==2680+19-pin
                    struct.pack_into('<I',r,10,0);ignored+=1
            assert ignored==6
        assert b[11]==[bytes(24)] and a[11]==[];b[11]=[]
        expected_hash='648d2c611bdfe51edebd92720f6f903eb9d4f1ee5386e0c81ea70e3734a2b4bf' if universal else '364faee30715796c8ae311fda8b3c5dc30ea15a56e55a75a895de47b64dd76a7'
        assert hashlib.sha256(b''.join(b[8])).hexdigest()==expected_hash
        a[8]=b[8]=[];assert a==b,name
        assert defaults[name]==catalog.preserve_compatibility(new[name],old[name])
        assert set(h['fuse_owners'])==set(range(2688 if universal else 2600))
        assert h['columns']=={p:(col,col+1) for p,col in INPUTS[name].items()}
        for mc,c in enumerate(h['cells']):
            assert (c['pin'],c['products'].first_row,c['products'].count,c['enable'].first_row)==(19-mc,9*mc+1,8,9*mc)
            assert (c['feedback'].high_column,c['feedback'].low_column)==(FEEDBACK[name][mc],FEEDBACK[name][mc]+1)
            source=c['output'].sources['normal']
            assert c['output'].sources['inverted']==syntax.Expr('call',(syntax.symbol('not'),source))
            if universal:
                reg=c['register'];assert reg.data==c['products'] and reg.clock.source==1 and reg.clock.edge=='rising'
                assert reg.asynchronous_reset.first_row==72 and reg.synchronous_preset.first_row==73 and reg.power_up=='low'
                assert isinstance(source,Mux) and source.sources==dict(registered=reg,combinational=c['products'])
                assert c['feedback'].source.sources==dict(registered='inverted(state.q)',combinational=f'pin_level({19-mc})')
                assert c['output_enable'].sources==dict(product_term=c['enable'],
                    global_pin=syntax.Expr('call',(syntax.symbol('inverted'),
                        syntax.Expr('call',(syntax.symbol('pin'),11)))))
            else:assert source==c['products'] and c['register'] is None and c['feedback'].source==f'pin_level({19-mc})'
        # Reordered archival nodes and distinctive metadata must attach by
        # resource identity; preserving values cannot depend on row order.
        records=catalog.records(old[name])
        def identity(r):return u16(r,0),0 if r[4]==14 else u16(r,2),r[4]
        sentinels={k:(29+11*i)%256 for i,k in enumerate(sorted({identity(r) for r in records[7]}))}
        for r in records[7]:r[26]=sentinels[identity(r)]
        records[7].reverse()
        attached=catalog.records(catalog.preserve_compatibility(new[name],binary.image(records)))
        assert all(r[26]==sentinels[identity(r)] for r in attached[7])
    for before,after in [('rows = 72','rows = 73'),('rows = 74','rows = 72'),('ground = 10','ground = 9'),
            ('enable_row = 9','enable_row = 8'),('polarity_fuse = 2593','polarity_fuse = 2592'),
            ('mode_fuse = 2665','mode_fuse = 2664'),('enable_fuse = 2681','enable_fuse = 2680'),
            ('normal = 1','normal = 0'),('registered = 0','registered = 1'),('global_pin = 1','global_pin = 0'),
            ('sum = rows(logic, enable_row + 1, 8)','sum = rows(logic, enable_row + 1, 9)'),
            ('registered = inverted(state.q)','registered = state.q'),('combinational = pin_level(pin)','combinational = state.q'),
            ('registered = state.q','registered = sum'),('global_enable = device.global_enable','global_enable = output_enable'),
            ('power_up = low','power_up = high'),('edge = rising','edge = falling'),
            ('pin 1 { high = 32 low = 33 }','pin 1 { high = 0 low = 1 }'),
            ('feedback_column = 32','feedback_column = 2'),('fuses = 2688','fuses = 2689')]:
        assert before in text
        try:devcompile.compile_text(text.replace(before,after))
        except syntax.Error:pass
        else:raise AssertionError(('accepted invalid PAL18 model',after))
    checks=designs=capacities=0
    with tempfile.TemporaryDirectory(prefix='devpal18pu-') as tmp:
        root=Path(tmp);explicit=root/'model.dl';explicit.write_bytes(data);archive=root/'archive.dl';archive.write_bytes(archived)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1;assert p.returncode==expected,(work.name,args,p.stdout,p.stderr);return p.stdout+p.stderr
        for name in models:
            universal=name=='p18u8';loaded=root/'loaded.image'
            run('devlib_read_test',[library,name,loaded],root);assert loaded.read_bytes()==defaults[name]
            for dp,phase,kind,global_oe in itertools.product(range(2,10) if universal else INPUTS[name],(0,1),range(3 if universal else 1),range(2 if universal else 1)):
                ar,sp,en=[p for p in range(2,10) if p!=dp][:3]
                work=root/f'{name}-{dp}-{phase}-{kind}-{global_oe}';work.mkdir();maps=[]
                registered=[kind==2 or (kind==1 and mc%2==0) for mc in range(8)]
                source=f'Name test;Device {name};pin {dp}=a;pin {en}=en;'
                if universal:source+=f'pin 1=clk;pin 11=disable;pin {ar}=ar;pin {sp}=sp;'
                for mc in range(8):
                    low=phase^(mc%2)
                    source+=f'pin {19-mc}={"!" if low else ""}q{mc};q{mc}{".d" if registered[mc] else ""}=a;'
                    source+=f'q{mc}.oemux=disable;' if global_oe else f'q{mc}.oe=en;'
                    if registered[mc]:source+=f'q{mc}.ar=ar;q{mc}.sp=sp;'
                expected=blank(name)
                for mc in range(8):
                    mode(expected,mc,registered[mc],1-(phase^(mc%2)),global_oe)
                    row(expected,9*mc+1,INPUTS[name][dp])
                    if not global_oe:row(expected,9*mc,INPUTS[name][en])
                if any(registered):row(expected,72,INPUTS[name][ar]);row(expected,73,INPUTS[name][sp])
                for label,lib in [('default',library),('model',explicit),('archive',archive)]:
                    d=work/label;d.mkdir();(d/'test.pld').write_text(source.replace(';',';\n'))
                    run('cupl',['-jafm0','-u',lib,'test.pld'],d);bits=fuses(d/'test.jed');maps.append(bits)
                    assert bits==expected,(name,dp,phase,kind,global_oe,[(i,a,b) for i,(a,b) in enumerate(zip(bits,expected)) if a!=b][:15])
                    if label!='archive':
                        plot=(d/'test.doc').read_text().split('Fuse Plot',1)[1].split('LEGEND',1)[0]
                        assert list(map(int,re.findall(r'Pin #(\d+)',plot)))==list(range(19,11,-1)),plot
                        seen=set()
                        for address,chars in re.findall(r'\b(\d{5})\s+(?:(?:Mode|Pol|OE|AR|SP)\s*)?([x-]+)',plot):
                            first=int(address);owned=set(range(first,first+len(chars)))
                            assert chars==''.join('x-'[b] for b in bits[first:first+len(chars)])
                            assert not seen&owned;seen.update(owned)
                        assert seen==set(range(len(bits))),(name,sorted(set(range(len(bits)))-seen))
                    states=[0]*8;vectors=[]
                    for ck,a,rst,pre,enable,disable in [('0',0,0,0,1,0),('C',1,0,0,1,0),('0',0,0,0,0,1),('0',1,1,0,1,0),
                            ('0',0,0,1,1,0),('C',0,0,1,1,0),('C',0,0,0,1,0),('0',1,0,0,1,0)]:
                        for mc in range(8):
                            if rst:states[mc]=0
                            elif ck=='C':states[mc]=1 if pre else a
                        enabled=1-disable if global_oe else enable
                        values=''.join('LH'[states[mc] if registered[mc] else a] if enabled else 'Z' for mc in range(8))
                        vectors.append((f'{ck}{a}{rst}{pre}{enable}{disable}' if universal else f'{a}{enable}')+values)
                    order=('clk,a,ar,sp,en,disable,' if universal else 'a,en,')+','.join(f'q{mc}' for mc in range(8))
                    (d/'test.si').write_text('ORDER:'+order+';\nVECTORS:\n'+'\n'.join(vectors)+'\n')
                    for flags in ('-l','-fl'):run('csim',[flags,'-u',lib,'test'],d)
                    designs+=1
                assert maps[0]==maps[1]==maps[2]
            for pin,registered in itertools.product(range(12,20),range(2 if universal else 1)):
                d=root/f'{name}-capacity-{pin}-{registered}';d.mkdir();maps=[]
                terms=[' & '.join(('' if v>>bit&1 else '!')+f'a{bit}' for bit in range(5)) for v in range(32) if v.bit_count()%2]
                base=f'Name test;Device {name};pin {pin}=q;'+('pin 1=clk;' if universal else '')+''.join(f'pin {2+i}=a{i};' for i in range(5))
                target='q.d=' if registered else 'q='
                for lib in (explicit,archive):
                    (d/'test.pld').write_text((base+target+' #\n'.join(terms[:8])+';').replace(';',';\n'))
                    run('cupl',['-jam0','-u',lib,'test.pld'],d);maps.append(fuses(d/'test.jed'))
                assert maps[0]==maps[1]
                (d/'test.pld').write_text((base+target+' #\n'.join(terms[:9])+';').replace(';',';\n'))
                assert 'product terms' in run('cupl',['-jm0','-u',explicit,'test.pld'],d,1).lower();capacities+=1
    print(f'PASS: PAL18P8/U8 models, {designs} independent native maps, {capacities} capacity boundaries, {checks} checks')


if __name__=='__main__':main()
