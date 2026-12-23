#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check fixed ECL tables, archival forms and model-owned cell metadata."""
import ast
import copy
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

from devdecode_v8 import ROOT, u16, u32
from csim_ecl_packages import COLUMNS as STORAGE_COLUMNS, OUTPUTS as STORAGE_OUTPUTS, LCC, expected_vectors
from csim_ecl16p import COLUMNS as SUM_COLUMNS, OUTPUTS as SUM_OUTPUTS
from csim_ecl16pe8 import COLUMNS as WIDE_COLUMNS, OUTPUTS as WIDE_OUTPUTS
from csim_ecl16c4 import PAIRS
from csim_v8h_jed import blank as hd_blank, product as hd_product
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog, decoder
from devlang.compare import images

FAMILIES = ('pal_ecl_sum', 'pal_ecl_expanded', 'pal_ecl_complementary',
            'pal_ecl_register', 'pal_ecl_multiple_clock', 'pal_ecl_multiple_gate')


def tables(text):
    def literal(value):
        value = re.sub(r'UINT64_C\((\d+)\)', r'\1', value)
        value = re.sub(r'(\d+)u\b', r'\1', value)
        return ast.literal_eval(value.replace('{','[').replace('}',']'))
    arrays = {name:literal('{'+body+'}') for name,body in re.findall(
        r'static const devdecode_ecl_(?:cell|route)_t (ecl_(?:cell|route)_\d+)\[\] = \{\n(.*?)\n\};',text,re.S)}
    result = {}
    for row in re.findall(r'^    (\{"p[^\n]+, ecl_cell_[^\n]+),$',text,re.M):
        values=literal(re.sub(r'\b(ecl_(?:cell|route)_\d+)\b',r'"\1"',row))
        d=dict(zip(('name','fuses','binding','pins','latches','combined','cell_count','route_count','cells','routes'),values))
        for key in ('cells','routes'):
            d[key]=arrays[d[key]];assert len(d[key])==d.pop(key[:-1]+'_count')
        result[d.pop('name')]=d
    return result


def paired(source):
    models=[]
    data=devcompile.compile_text(source,decoder_models=models)
    return data,tables(decoder.generate(models).decode())


def main():
    bindir=Path(sys.argv[1]).resolve();default=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(default.parent));env.pop('LIBCUPL',None)
    checks=0
    with tempfile.TemporaryDirectory(prefix='devdecode-ecl-') as temp:
        root=Path(temp);saved={}
        def run(tool,args,code=0):
            nonlocal checks
            p=subprocess.run([str(bindir/(tool+('.exe' if os.name=='nt' else ''))),*map(str,args)],
                             cwd=root,env=env,text=True,capture_output=True,timeout=60)
            checks+=1
            assert p.returncode==code,(tool,args,p.returncode,p.stdout,p.stderr)
            return p.stdout+p.stderr
        def consumers(lib,name,reject=False):
            args=[]
            if not reject:
                listing=run('jedcompare',['--list-state','-u',lib,'-d',name,'test.jed'])
                states=re.findall(r'^([RL]\d+)=',listing,re.M)
                if states:
                    preload=','.join(s+'=0' for s in states);args=['--preload-left',preload,'--preload-right',preload]
            for tool,argv,code in [('csim',['-fl','-u',lib,name,'test'],int(reject)),
                    ('jedcompare',['--sequential',*args,'-u',lib,'-d',name,'test.jed','test.jed'],2 if reject else 0)]:
                result=run(tool,argv,code)
                if reject: assert 'does not match generated ECL model' in result, (name,tool,result)
        def write_map(bits,name,pins,path='test.jed'):
            (root/path).write_text(f'\x02Device {name}\n*QF{len(bits)}*QP{pins}*L0 '+''.join(map(str,bits))+'*\x030000\n')
        for family in FAMILIES:
            source=(ROOT/'devices/families'/(family+'.dev')).read_text()
            data,descriptions=paired(source);entries=images(data)
            lib=root/'model.dl';lib.write_bytes(data)
            archive=root/'archive.dl';archive.write_bytes(devcompile.compile_directory(ROOT/'devices',list(entries),hardware=False))
            for name,d in descriptions.items():
                storage=family in FAMILIES[3:];combined=name in ('p1016rm4','p1016lm4')
                mapping=LCC if name.endswith('lcc') else list(range(29))
                columns=STORAGE_COLUMNS if storage else WIDE_COLUMNS if family in FAMILIES[1:3] else SUM_COLUMNS
                # Only the named LCC views remap their DIP reference pins.
                expected=[[mapping[p],c,c+1] for p,c in columns.items()]
                assert sorted(d['routes'])==sorted(expected)
                assert d['fuses']==2056 and d['combined']==int(name=='p1016rm4')
                assert d['latches']==int('ld' in name or 'lm' in name)
                assert d['pins']==(28 if name.endswith('lcc') or family in FAMILIES[1:3] else 24)
                if family=='pal_ecl_complementary':
                    for i,c in enumerate(d['cells']):
                        assert c[:3]==[PAIRS[i//2][i%2],0,2 if i%2==0 else 1]
                        assert c[4]==[512+(i//2)*256,8,32] and c[5:]==[0]*6
                else:
                    outputs=([20,5,18,7] if combined else STORAGE_OUTPUTS) if storage else WIDE_OUTPUTS if family=='pal_ecl_expanded' else SUM_OUTPUTS[4 if '4' in name else 8]
                    first=512 if combined or len(outputs)==4 else 0
                    for i,c in enumerate(d['cells']):
                        registered=storage and (combined or ('4' not in name) or i in range(2,6))
                        kind=(28 if d['latches'] else 1) if registered else 0
                        assert c[:3]==[mapping[outputs[i]],kind,0]
                        assert c[3]==[2048+first//256+i,1,0] and c[4]==[first+256*i,8,32]
                        expected=[mapping[16 if i%2==0 else 9],mapping[13] if combined else 0,
                                  mapping[1],0 if combined else mapping[13],d['latches'],int(not combined)] if registered else [0]*6
                        assert c[5:]==expected
                bits=[0]*2056
                a=mapping[2] if storage else next(mapping[p] for p in columns if mapping[p] not in [c[0] for c in d['cells']])
                literal=next(r[1] for r in d['routes'] if r[0]==a)
                for c in d['cells']:
                    first=c[4][0];bits[first:first+32]=[1]*32;bits[first+literal]=0
                observed=next((i for i,c in enumerate(d['cells']) if c[1]),0);q=d['cells'][observed][0]
                if storage:
                    order=[mapping[p] for p in (1,9,16,13,2)]+[q]
                    vectors=(['10000L','00001H','00110H','00010H','00000L','00101L','10001L'] if name=='p1016lm4' else
                             ['10000L','00001L','00C01H','00000H','000C0L','10001L'] if name=='p1016rm4' else
                             expected_vectors(name,observed,0,0))
                else:order=[a,q];vectors=['0L','1H','0L']
                write_map(bits,name,d['pins']);saved[name]=bits
                (root/'test.si').write_text('ORDER:'+','.join('P'+str(p) for p in order)+';\nVECTORS:\n'+'\n'.join(vectors)+'\n')
                for library in (lib,default,archive):consumers(library,name)
                renamed=root/'renamed.dl';renamed.write_bytes(catalog.pack_library([dict(name='myecl',image=entries[name])]))
                consumers(renamed,'myecl')
                parts=catalog.records(entries[name]);arrays=[r for r in parts[7] if r[4]==14]
                assert len({u16(r,0) for r in arrays})==len(arrays)
                for label in ('metadata','column','row','polarity','control','duplicate','placement'):
                    changed=copy.deepcopy(parts)
                    if label=='metadata':changed[3][0][0]=9;changed[7][0][26]=7
                    if label=='column':next(r for r in changed[6] if r[7]!=r[8])[7]^=2
                    if label=='row':next(r for r in changed[7] if r[4]==14)[10]+=1
                    if label=='polarity':next(r for r in changed[7] if r[4]!=14)[5]^=1
                    if label=='control':
                        if not changed[10]:continue
                        changed[10][0][2]^=1
                    if label=='duplicate':
                        rows=[r for r in changed[7] if r[4]==14];rows[1][:2]=rows[0][:2]
                    if label=='placement':changed[7]=[r for r in changed[7] if r[4]!=14]+[r for r in changed[7] if r[4]==14]
                    mutant=root/'mutant.dl';mutant.write_bytes(catalog.pack_library([dict(name=name,image=binary.image(changed))]))
                    consumers(mutant,name,label not in ('metadata','placement'))
                if name=='p1016lm4':
                    changed=copy.deepcopy(parts)
                    source=next(r for r in changed[10] if u16(r,2)==13 and r[9:11]==bytes((1,1)))
                    assert source[5]==29;source[5]=15
                    mutant.write_bytes(catalog.pack_library([dict(name=name,image=binary.image(changed))]));consumers(mutant,name)
                if name=='p1016rm4':
                    group=next(r[7:9] for r in parts[10] if u16(r,2)==13 and r[10]==1)
                    indices=[i for i,r in enumerate(parts[10]) if r[7:9]==group and not r[10]]
                    assert len(indices)==4 and len({bytes(parts[10][i][:4]) for i in indices})==4
                    changed=copy.deepcopy(parts)
                    for i,j in zip(indices,reversed(indices)):changed[10][i]=parts[10][j]
                    mutant.write_bytes(catalog.pack_library([dict(name=name,image=binary.image(changed))]));consumers(mutant,name)
                    changed[10][indices[0]]=changed[10][indices[1]]
                    mutant.write_bytes(catalog.pack_library([dict(name=name,image=binary.image(changed))]));consumers(mutant,name,True)
                if name=='p1016ld4lcc':
                    normalized=root/'normalized.image';run('devlib_read_test',[archive,name,normalized])
                    old=catalog.records(normalized.read_bytes())
                    for field in (4,7,11):
                        changed=copy.deepcopy(old);next(r for r in changed[6] if r[5]==20)[field]=1
                        mutant.write_bytes(catalog.pack_library([dict(name=name,image=binary.image(changed))]));consumers(mutant,name,True)
                if name=='p1016rd8':
                    mutant.write_bytes(catalog.pack_library([dict(name=name,image=entries['p1016rd4'])]));consumers(mutant,name,True)
            if family=='pal_ecl_register':
                changed=source.replace('9, 10, 11, 12, 13, 14,','9, 10, 19, 12, 13, 14,').replace('16, 17, 18, 19, 20, 21,','16, 17, 18, 11, 20, 21,')
                altered,models=paired(changed)
                for name,d in descriptions.items():
                    wanted=copy.deepcopy(d)
                    if name.endswith('lcc'):
                        wanted['binding']=models[name]['binding'];assert wanted['binding']!=d['binding']
                        for c in wanted['cells']:
                            if c[5]:c[5]=30-c[5]
                        assert catalog.records(images(altered)[name])[10]!=catalog.records(entries[name])[10]
                    assert wanted==models[name]
        # Independent raw maps for alternating ECL, HD, G8 and plain cells.
        write_map(saved['p1016lm4'],'p1016lm4',24,'lm4.jed');write_map(saved['p1016rd8'],'p1016rd8',24,'rd8.jed')
        write_map(saved['p1016rm4'],'p1016rm4',24,'rm4.jed')
        bits=[0]*1352;bits[:40]=[1]*40;bits[0]=0;bits[1288:1290]=[0,1]
        write_map(bits,'p1020g8',24,'g8.jed')
        bits=hd_blank('registered');bits[2120]=0;bits[2194]=0;hd_product(bits,0,'registered',2)
        write_map(bits,'g16v8hms',24,'hd.jed')
        (root/'plain.pld').write_text('Name plain;Device g22v10;pin 2=a;pin 3=disable;pin 23=q;q=a;q.oe=!disable;')
        run('cupl',['-jm0','-u',default,'plain.pld'])
        run('ecl_model_context_test',[default,'lm4.jed','rd8.jed','g8.jed','hd.jed','plain.jed','rm4.jed'])
    print(f'PASS: {checks} shared ECL model checks')


if __name__=='__main__':main()
