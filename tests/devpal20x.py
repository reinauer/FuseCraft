#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20X raw-record preservation and independent compiler fuse maps."""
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
sys.path.insert(0, str(ROOT/'tools'))
import devcompile
from devlang import binary, catalog, model, syntax
from devlang.compare import u16
from csim_pal20x import COLUMNS, OUTPUTS, NAMES, geometry, blank, row
from defects import fuses


PLOTS = {
    'p20x10': 'a65db05b81ab4ae232e510e1ac27628a59c0943dd2fba0371b97313603afa324',
    'p20x10lcc': 'a13e126b75c404031980b7a10599fc5a09e7f22706e34ad6cffbaa3f270b6ac2',
    'p20x10mlcc': '3073d65440225db64c7a043cfdd4bdaa9d38c3a77893830babfcbd667a78c5e6',
    'p20x4': 'a65db05b81ab4ae232e510e1ac27628a59c0943dd2fba0371b97313603afa324',
    'p20x4lcc': '8447e3e1859163483ceb0fcad2155eeb3b5a281e45a32b78bacf4837cb576e3e',
    'p20x4mlcc': '3073d65440225db64c7a043cfdd4bdaa9d38c3a77893830babfcbd667a78c5e6',
    'p20x8': 'a65db05b81ab4ae232e510e1ac27628a59c0943dd2fba0371b97313603afa324',
    'p20x8lcc': '8447e3e1859163483ceb0fcad2155eeb3b5a281e45a32b78bacf4837cb576e3e',
    'p20x8mlcc': '3073d65440225db64c7a043cfdd4bdaa9d38c3a77893830babfcbd667a78c5e6',
}


def audit(actual, original, name):
    a = catalog.records(catalog.preserve_compatibility(actual, original, name))
    b = catalog.records(original)
    physical, registered = geometry(name)
    h = b[3][0]
    revision = {4:11,8:12,10:8}[len(registered)] + name.endswith('mlcc')
    assert u16(h,0)==revision and u16(a[3][0],0)==1
    struct.pack_into('<H',h,0,1)
    assert u16(h,37)==70 and u16(a[3][0],37)==40
    struct.pack_into('<H',h,37,40)
    assert h[9:11]==bytes((0,10)) and a[3][0][9:11]==bytes(2)
    h[10]=0  # No PROM consumer for this PAL.
    assert h[49]==0 and a[3][0][49]==1
    h[49]=1  # Manufacturer's raw-Q-low power-up reset.
    if len(registered)==4:
        assert u16(h,39)==18 and u16(a[3][0],39)==17
        struct.pack_into('<H',h,39,17)
    if name.endswith('mlcc'):
        assert h[2]==14 and a[3][0][2]==15
        h[2]=15
    if len(registered)==8:
        first=b[7][0]
        assert (u16(first,0),u16(first,2),first[4],first[5],first[27],u16(first,31)) == (1,physical[23],14,1,40,3)
        assert first[10:14]==bytes(4)
        first[5],first[31]=binary.CONTROL,1
    b[6].sort(key=lambda r:u16(r,2))
    for line,r in enumerate(b[6],1): struct.pack_into('<H',r,0,line)
    lines={u16(r,2):u16(r,0) for r in b[6]}
    for r in b[10]:
        if r[10]:
            assert r[9]==1 and u16(r,5) in (binary.CK,binary.OE_TERM)
            struct.pack_into('<H',r,0,lines[u16(r,2)])
    assert b[11]==[bytes(24)] and not a[11]
    b[11]=[]
    # The replacement plot is checked at every physical fuse below.
    assert a[8] and hashlib.sha256(b''.join(b[8])).hexdigest() == PLOTS[name]
    a[8]=b[8]=[]
    assert a==b,(name,'unreviewed raw-record difference')


def main():
    bindir=Path(sys.argv[1]).resolve()
    library=bindir.parent/'share/fusecraft/fusecraft.dl'
    source=(ROOT/'devices/families/pal20x.dev').read_text()
    models={h['mnemonic']:h for h in model.models(syntax.parse(source))}
    assert set(models)==NAMES
    originals={n:catalog.entries(devcompile.compile_text((ROOT/f'devices/cupl/{n}.dev').read_text()))[0]['image'] for n in NAMES}
    installed={e['name']:e['image'] for e in catalog.entries(library.read_bytes())}
    for before,after in [('rows(logic, first_row + 2, 2)','rows(logic, first_row + 1, 2)'),
                         ('data = xor(left, right)','data = left'),('power_up = low','power_up = unknown'),
                         ('high = 0 low = 1','high = 2 low = 3'),('first_row = 4 feedback','first_row = 0 feedback'),
                         ('source = inverted(state.q)','source = state.q')]:
        assert before in source
        try: devcompile.compile_text(source.replace(before,after))
        except syntax.Error: pass
        else: raise AssertionError(('accepted invalid model',after))
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    checks=designs=0
    with tempfile.TemporaryDirectory(prefix='devpal20x-') as temp:
        root=Path(temp)
        def run(tool,args,work,expected=0):
            nonlocal checks
            p=subprocess.run([str(bindir/(tool+('.exe' if os.name=='nt' else ''))),*map(str,args)],
                             cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1
            assert p.returncode==expected,(work.name,tool,args,p.returncode,p.stdout,p.stderr)
            return p.stdout+p.stderr
        for name,h in models.items():
            work=root/name;work.mkdir()
            physical,registered=geometry(name)
            audit(installed[name],originals[name],name)
            sentinel = catalog.records(originals[name])
            widths = {}
            for i, record in enumerate(sentinel[7]):
                identity = (u16(record, 0), 0 if record[4] == binary.ARRAY else u16(record, 2), record[4], record[5])
                record[26] = widths[identity] = (41 + 17*i) % 256
            sentinel[7].reverse()
            attached = catalog.records(catalog.preserve_compatibility(installed[name], binary.image(sentinel), name))
            for record in attached[7]:
                identity = (u16(record, 0), 0 if record[4] == binary.ARRAY else u16(record, 2), record[4], record[5])
                if len(registered) == 8 and identity == (1, 0, binary.ARRAY, binary.CONTROL):
                    identity = (1, 0, binary.ARRAY, binary.NEGATIVE)
                assert record[26] == widths[identity]
            image=work/'native.image';run('devlib_read_test',[library,name,image],work)
            assert image.read_bytes()==installed[name]
            physical,registered=geometry(name)
            assert set(h['fuse_owners'])==set(range(1600))
            assert h['columns']=={p:(2*i,2*i+1) for i,p in enumerate(COLUMNS)}
            for mc,c in enumerate(h['cells']):
                assert c['pin']==OUTPUTS[mc] and c['registered']==(mc in registered)
                assert c['products'].first_row==4*mc+(mc not in registered)
                assert c['products'].count==(4 if mc in registered else 3)
                assert c['split']==(2 if mc in registered else 0)
            for pin in range(2,12):
                for inverse, negative in itertools.product((0, 1), repeat=2):
                    body=f'Name test;Device {name};pin {physical[1]}=clk;pin {physical[13]}=oe;pin {physical[pin]}=a;'
                    for mc,p in enumerate(OUTPUTS):
                        body+=f'pin {physical[p]}={"!" if negative else ""}q{mc};q{mc}{".d" if mc in registered else ""}={"!" if inverse else ""}a;'
                    (work/'test.pld').write_text(body.replace(';',';\n'))
                    run('cupl',['-jafm0','test.pld'],work)
                    bits=fuses(work/'test.jed');expected=blank(registered)
                    for mc in range(10):row(expected,4*mc+(0 if mc in registered else 1),2*COLUMNS.index(pin)+(inverse ^ (not negative)))
                    assert bits==expected,(name,pin,inverse,[(i,x,y) for i,(x,y) in enumerate(zip(bits,expected)) if x!=y][:12])
                    plot=(work/'test.doc').read_text().split('Fuse Plot',1)[1].split('LEGEND',1)[0]
                    printed=re.findall(r'(?:Pin #(\d+)\s+)?(\d{5})\s+([x-]+)',plot)
                    assert len(printed)==40,(name,plot)
                    for index,(label,address,chars) in enumerate(printed):
                        assert int(address)==40*index and chars==''.join('x-'[b] for b in bits[40*index:40*(index+1)])
                        assert label==(str(physical[OUTPUTS[index//4]]) if index%4==0 else '')
                    vectors=[];state=0
                    for clk,a in [('C',0),('0',1),('C',1),('0',0),('C',0)]:
                        if clk=='C':state=a
                        vectors.append(f'{clk}{a}0'+''.join('LH'[(state if mc in registered else a)^inverse] for mc in range(10)))
                    (work/'test.si').write_text('ORDER:clk,a,oe,'+','.join(f'q{mc}' for mc in range(10))+';\nVECTORS:\n'+'\n'.join(vectors)+'\n')
                    for flags in ('-l','-fl'):run('csim',[flags,'test'],work)
                    designs+=1
            # Each two-term operand may fill independently. Three terms in
            # either operand must fail, even though the other has space.
            body=f'Name test;Device {name};pin {physical[1]}=clk;'+''.join(f'pin {physical[p]}=a{i};' for i,p in enumerate(range(2,7)))
            mc=min(registered);body+=f'pin {physical[OUTPUTS[mc]]}=!q;'
            for left_extra, right_extra in [('', ''), (' # a4', ''), ('', ' # a4')]:
                expected_code = int(bool(left_extra or right_extra))
                (work/'test.pld').write_text((body+f'q.d=(a0 # a1{left_extra}) $ (a2 # a3{right_extra});').replace(';',';\n'))
                run('cupl',['-jam0','test.pld'],work,expected_code)
                if not expected_code:
                    bits=fuses(work/'test.jed');expected=[0]*1600
                    for i,pin in enumerate(range(2,6)):row(expected,4*mc+i,2*COLUMNS.index(pin))
                    assert bits==expected,(name,'split XOR operands')
    print(f'PASS: {len(models)} PAL20X models, {designs} independent maps and {checks} native checks')


if __name__=='__main__':
    main()
