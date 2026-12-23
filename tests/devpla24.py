#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Review complete PLA records and compare compiled hardware and archive maps."""
import hashlib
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
import devcompile
from devlang import binary, catalog, model, syntax
from devlang.compare import compare_libraries
from defects import fuses
from devdefault import check_metadata
from csim_pla24 import GEOMETRY


def main():
    bindir = Path(sys.argv[1]).resolve()
    source = (ROOT / 'devices/families/pla24.dev').read_text()
    models = {m['mnemonic']: m for m in model.models(syntax.parse(source))}
    generated = devcompile.compile_text(source)
    new = {e['name']: e['image'] for e in catalog.entries(generated)}
    archived = devcompile.compile_directory(ROOT / 'devices', list(GEOMETRY), hardware=False)
    old = {e['name']: e['image'] for e in catalog.entries(archived)}
    assert set(new) == set(GEOMETRY)
    for name,result in compare_libraries(generated,archived).items():
        assert not result['canonical_equal'] and {d['section'] for d in result['differences']} == {'attributes','fuse_plot'}, (name,result)
    hashes = {'f161': 'def6e27bdcde1e4cc3c331a1bbe2547b11b0f2c2051cd447078227b0fe4aa938', 'f173': 'efab080252e8ffe1dcb624c867aecc97ee9870173a3e4a796a1048636686031f', 'f173lcc': 'efab080252e8ffe1dcb624c867aecc97ee9870173a3e4a796a1048636686031f'}
    for name, (pins, rows, columns, outputs, polarity) in GEOMETRY.items():
        h = models[name]
        assert h['package'].pins == pins and h['input_width'] == len(columns)*2
        assert [h['package'].number(p) for p in h['columns']] == columns
        assert [h['package'].number(p) for p in h['outputs']] == outputs
        assert h['array'].rows == rows and h['array'].columns == len(columns)*2 + len(outputs)
        assert set(h['fuse_owners']) == set(range(polarity+len(outputs)))
        assert [c['polarity'].positions for c in h['cells']] == [(polarity+i,) for i in range(len(outputs))]
        actual = catalog.preserve_compatibility(new[name], old[name], name)
        a,b = map(catalog.records, (actual,old[name]))
        assert hashlib.sha256(b''.join(b[8])).hexdigest() == hashes[name]
        assert b[11] == [bytes(24)] and a[11] == []
        b[11] = []
        attrs=b[3][0]
        assert struct.unpack_from('<H',attrs)[0] == (14 if name=='f161' else 1)
        assert struct.unpack_from('<H',attrs,37)[0] == (70 if name=='f161' else 100)
        assert attrs[10] == len(outputs) and attrs[11] == (4 if name.endswith('lcc') else 0)
        struct.pack_into('<H',attrs,0,1)
        attrs[10] = 0
        struct.pack_into('<H',attrs,37,rows+(10 if name!='f161' else 0))
        # Old plot hashes are fixed; every generated address/bit is checked below.
        a[8]=b[8]=[]
        assert a == b, name
        shuffled=catalog.records(old[name])
        for i,r in enumerate(shuffled[7]): r[26]=(i*17+r[5])%256
        shuffled[7].reverse()
        sentinel=binary.image(shuffled)
        attached=catalog.preserve_compatibility(new[name],sentinel,name)
        check_metadata(attached,new[name],sentinel,name)
    invalid=[('fuses = 1544','fuses = 1545'),('ground = 12','ground = 13'),
             ('rows = 48','rows = 47'),('columns = 24','columns = 22'),
             ('or_plane { columns = 8 }','or_plane { columns = 9 }'),
             ('connected = 0 disconnected = 1','connected = 1 disconnected = 0'),
             ('pin 7 { high = 0 low = 1 }','pin 7 { high = 2 low = 3 }'),
             ('column = 1','column = 0'),('1536 + column','1535 + column'),
             ('active_high = 0','active_high = 1'),('routed(logic, column)','routed(logic, column + 1)'),
             ('global_enable = inverted(pin(17))','global_enable = pin(17)'),
             ('enable = pin(1)','enable = pin(2)'),('source = pin_level(pin)','source = sum'),
             ('first_fuse = 1728','first_fuse = 1729'),('product(enables, 9 - column)','product(enables, column)'),
             ('unconnected = [5, 11, 19, 25]','unconnected = [5, 11, 19, 24]'),
             ('23, 24, 26, 27, 28]','23, 24, 27, 26, 28]')]
    for before,after in invalid:
        assert before in source,before
        try: devcompile.compile_text(source.replace(before,after,1))
        except syntax.Error: pass
        else: raise AssertionError(('accepted malformed PLA model',after))
    env=dict(os.environ,FUSECRAFT_SHARE=str(bindir.parent/'share/fusecraft'))
    env.pop('LIBCUPL',None);env.pop('FITTERDIR',None)
    checks,designs=0,0
    with tempfile.TemporaryDirectory(prefix='devpla24-') as tmp:
        root=Path(tmp)
        libraries={'default':bindir.parent/'share/fusecraft/fusecraft.dl',
                   'model':root/'model.dl','archive':root/'archive.dl'}
        libraries['model'].write_bytes(generated);libraries['archive'].write_bytes(archived)
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1
            assert p.returncode==expected,(work.name,args,p.returncode,p.stdout,p.stderr)
            return p.stdout+p.stderr
        for name,(pins,rows,columns,outputs,polarity) in GEOMETRY.items():
            width,count=len(columns)*2,len(outputs);stride=width+count
            for kind,library in libraries.items():
                work=root/f'{name}-{kind}';work.mkdir()
                run('devlib_read_test',[library,name,work/'read.image'],work)
                expected=catalog.preserve_compatibility(new[name],old[name],name) if kind=='default' else new[name] if kind=='model' else old[name]
                assert (work/'read.image').read_bytes()==expected
            inputs=[p for p in columns if p not in outputs]
            for pin,inverse,low in itertools.product(inputs,(0,1),(0,1)):
                source=f'Name test; Device {name}; pin {pin}=a;'
                for i,p in enumerate(outputs):
                    source+=f'pin {p}={"!" if (i+low)%2 else ""}q{i};q{i}={"!" if inverse else ""}a;'
                expected=[0]*(polarity+count)
                expected[:width]=[1]*width
                expected[2*columns.index(pin)+inverse]=0
                if name!='f161':expected[1728:2168]=[1]*440
                expected[polarity:]=[(i+low)%2 for i in range(count)]
                for kind,library in libraries.items():
                    work=root/f'{name}-{kind}';(work/'test.pld').write_text(source)
                    run('cupl',['-jiaxfm0','-u',library,'test.pld'],work);designs+=1
                    bits=fuses(work/'test.jed');assert bits==expected,(name,pin,inverse,low,kind)
                    vectors=[str(a)+'LH'[a^inverse]*count for a in (0,1,0)]
                    header='ORDER:a,'+','.join(f'q{i}' for i in range(count))+';\nVECTORS:\n'
                    (work/'test.si').write_text(header+'\n'.join(vectors)+'\n')
                    for flag in ('-l','-fl'):run('csim',[flag,'-u',library,'test'],work)
                    hl=(work/'test.hl').read_text()
                    compact=re.sub(r'\s+', '', hl).strip('\x02\x03')
                    compact=re.sub(r'\*P([0-9]+)',lambda m:'*P'+str(int(m[1])),compact)
                    if kind=='default': hardware_hl=compact
                    else: assert compact==hardware_hl,(name,kind,'H/L format')
                    if kind!='archive':
                        plot=(work/'test.doc').read_text()
                        printed=re.findall(r'^\s*(\d{5})\s+([x-]+)\s*$',plot,re.M)
                        addresses=[]
                        for address,text in printed:
                            start=int(address);addresses+=list(range(start,start+len(text)))
                            assert [int(v=='-') for v in text]==bits[start:start+len(text)]
                        assert addresses==list(range(len(bits))), (name,kind,len(addresses))
            # Malformed library geometry must fail before reading a fuse.
            work=root/f'{name}-bad';work.mkdir()
            from csim_pla24 import jed
            (work/'test.jed').write_text(jed([0]*(polarity+count),name,pins))
            (work/'test.si').write_text(f'ORDER:P{outputs[0]};\nVECTORS:L\n')
            mutations=[(10,4,1),(27,1,width-1),(28,1,count-1),(31,2,rows-1)]
            for offset,size,value in mutations:
                recs=catalog.records(new[name]);a=next(r for r in recs[7] if r[4]==14 and r[28])
                a[offset:offset+size]=value.to_bytes(size,'little')
                broken=root/'broken.dl';broken.write_bytes(catalog.pack_library([dict(name=name,image=binary.image(recs))]))
                result=run('csim',['-f','-u',broken,'test'],work,1)
                assert 'does not match generated routed-plane model' in result,result
            recs=catalog.records(new[name]);a=next(r for r in recs[7] if r[4]==0 and r[5]==7)
            a[14:18]=(width-1).to_bytes(4,'little')
            broken.write_bytes(catalog.pack_library([dict(name=name,image=binary.image(recs))]))
            # Activate a row so routing-column validation is exercised.
            bits=[0]*(polarity+count);bits[:width]=[1]*width
            if name!='f161':bits[1728:2168]=[1]*440
            (work/'test.jed').write_text(jed(bits,name,pins))
            result=run('csim',['-f','-u',broken,'test'],work,1)
            assert 'does not match generated routed-plane model' in result,result
            # Shared products consume one row regardless of their fanout.
            # Pairwise nonadjacent parity cubes cannot be merged at m0.
            selected=inputs[:7]
            cubes=[' & '.join(('' if value>>i&1 else '!')+f'a{i}' for i in range(7))
                   for value in range(128) if value.bit_count()%2==0]
            body=f'Name test;Device {name};'+''.join(f'pin {p}=a{i};' for i,p in enumerate(selected))
            for kind,library in libraries.items():
                work=root/f'{name}-{kind}'
                for terms in (rows,rows+1):
                    text=body+''.join(f'pin {p}=q{i};q{i}='+ ' #\n'.join(cubes[:terms])+';' for i,p in enumerate(outputs))
                    (work/'test.pld').write_text(text)
                    result=run('cupl',['-jm0','-u',library,'test.pld'],work,0 if terms==rows else 1)
                    if terms>rows:assert 'excessive number of product terms' in result.lower(),result
                    else:
                        bits=fuses(work/'test.jed')
                        assert all(bits[r*stride:r*stride+width].count(0)==7 for r in range(rows))
                        assert all(bits[r*stride+width:(r+1)*stride]==[0]*count for r in range(rows))
    print(f'PASS: {designs} full PLA maps, {checks} native checks, 18 malformed models, exact record audit')


if __name__ == '__main__':
    main()
