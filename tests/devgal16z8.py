#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit ispGAL16Z8 records, physical maps, package pins and fuse plots."""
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
sys.path.insert(0,str(ROOT/'tools'))
import devcompile
from devlang import binary,catalog,model,syntax
from defects import fuses

# Lattice GAL Data Book1990, pp.97,99,104-110.
DIP_TO_LCC = [0,2,3,4,5,6,7,9,10,11,12,13,14,16,17,18,19,20,21,23,24,25,26,27,28]
ROUTES = {
    'registered': [3,22,4,21,5,20,6,19,7,18,8,17,9,16,10,15],
    'complex': [3,1,4,21,5,20,6,19,7,18,8,17,9,16,10,13],
    'simple': [3,1,4,22,5,21,6,20,7,17,8,16,9,15,10,13],
}
MODES = {'registered':(0,1), 'complex':(1,1), 'simple':(1,0)}
NAMES = {f'g16z8{mode}{suffix}' for suffix in ('','lcc') for mode in ('','ms','ma','s')}
PLOTS = {name: ('8ffb004eaf168a975a530949a2a2a64d2925323cba9f553fe246f14f5edec4fc'
                if name.endswith('lcc') else
                'fe368c82e97d6aff22a12ab3edda91859f51b847cc8820e627d4af2035320e29')
         for name in NAMES}


def audit(new, old, name):
    a = catalog.records(catalog.preserve_compatibility(new,old,name)); b = catalog.records(old)
    assert b[3][0][0:2] == bytes([3,0]) and a[3][0][0:2] == bytes([1,0])
    b[3][0][0] = 1
    assert b[3][0][9:11] == bytes([0,8]) and a[3][0][9:11] == bytes(2)
    b[3][0][10] = 0
    if name in ('g16z8','g16z8ms','g16z8lcc','g16z8mslcc'):
        assert b[3][0][49] == 0 and a[3][0][49] == 1
        b[3][0][49] = 1
    if name.endswith('lcc'):
        assert b[3][0][11] == 0 and a[3][0][11] == 4
        b[3][0][11] = 4
    if name in ('g16z8s','g16z8slcc'):
        changed = 0
        for r in b[6]:
            cfg = struct.unpack_from('<I',r,12)[0]
            if cfg in (2120,2121,2122,2125,2126,2127):
                assert r[4:7] == bytes(3) and r[10:12] == bytes([1,1])
                r[5] = 7; r[10:16] = bytes(6); changed += 1
        assert changed == 6
    if name == 'g16z8slcc':
        r, = [r for r in b[6] if r[0:2] == bytes([11,0])]
        assert r[2:9] == bytes([8,0,0,0,0,20,21]); r[2] = 10
    assert b[11] == [bytes(24)] and not a[11]; b[11] = []
    assert hashlib.sha256(b''.join(b[8])).hexdigest() == PLOTS[name]
    assert a[8]; a[8] = b[8] = []
    assert a == b, (name,'unreviewed raw record difference')


def main():
    bindir=Path(sys.argv[1]).resolve(); library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent)); env.pop('LIBCUPL',None)
    source=(ROOT/'devices/families/gal16z8.dev').read_text()
    hardware={h['mnemonic']:h for h in model.models(syntax.parse(source))}
    assert set(hardware)==NAMES
    data=devcompile.compile_text(source)
    standalone={e['name']:e['image'] for e in catalog.entries(data)}
    archives=devcompile.compile_directory(ROOT/'devices',sorted(NAMES),hardware=False)
    old={e['name']:e['image'] for e in catalog.entries(archives)}
    installed={e['name']:e['image'] for e in catalog.entries(library.read_bytes())}
    for name,h in hardware.items():
        assert set(h['fuse_owners'])==set(range(2195))
        assert h['programming']==dict(pins=[2,11,14,23],fuse=2194,value=0)
        assert h['grounds']==[12] and h['supplies']==[24] and h['power_down'] is None
        assert h['columns']=={m:{p:(2*i,2*i+1) for i,p in enumerate(pins)} for m,pins in ROUTES.items()}
        audit(standalone[name],old[name],name)
        assert installed[name]==catalog.preserve_compatibility(standalone[name],old[name],name)
        records=catalog.records(old[name]); donors={}
        for i,r in enumerate(records[7]):
            key=struct.unpack_from('<H',r)[0],0 if r[4]==14 else struct.unpack_from('<H',r,2)[0],r[4],r[5]
            donors.setdefault(key,(19+11*i)%256);r[26]=donors[key]
        records[7].reverse()
        actual=catalog.records(catalog.preserve_compatibility(standalone[name],binary.image(records),name))
        for r in actual[7]:
            key=struct.unpack_from('<H',r)[0],0 if r[4]==14 else struct.unpack_from('<H',r,2)[0],r[4],r[5]
            assert r[26]==donors[key]
    hold=catalog.entries(devcompile.compile_text(source.replace('selection = release','selection = hold')))
    for e in hold:
        a=catalog.records(e['image']);b=catalog.records(standalone[e['name']])
        tc,=[r for r in a[9] if struct.unpack_from('<I',r)[0]==2194]
        assert tc[-1]==1;tc[-1]=0;assert a==b
    for before,after in [('clock = pin(2)','clock = pin(3)'),('data_in = pin(11)','data_in = pin(12)'),
            ('fuse = 2194','fuse = 2193'),('release = 0','release = 1'),('selection = release','selection = high'),
            ('fuses = 2195','fuses = 2194'),('outputs = [15..22]','outputs = [14..21]'),
            ('registered = [3, 22','registered = [2, 22'),('power_up = low','power_up = unknown')]:
        assert before in source
        try:devcompile.compile_text(source.replace(before,after))
        except syntax.Error:pass
        else:raise AssertionError(('accepted invalid description',after))
    checks=designs=0
    with tempfile.TemporaryDirectory(prefix='devgal16z8-') as temp:
        root=Path(temp); explicit=root/'model.dl';explicit.write_bytes(data)
        archive=root/'archive.dl';archive.write_bytes(archives)
        def run(tool,args,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            p=subprocess.run([str(exe),*map(str,args)],cwd=root,env=env,capture_output=True,text=True,timeout=30)
            checks+=1;assert p.returncode==expected,(tool,args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        for name,h in hardware.items():
            pin=lambda p:DIP_TO_LCC[p] if name.endswith('lcc') else p
            run('devlib_read_test',[library,name,root/'loaded.image'])
            assert (root/'loaded.image').read_bytes()==installed[name]
            modes=MODES if h['mode']=='automatic' else (h['mode'],)
            for mode in modes:
                inputs=list(range(3,11))+([] if mode=='registered' else [1,13])
                for mc,dp,phase in itertools.product(range(8),inputs,(0,1)):
                    low=(mc+phase)%2;inverse=phase
                    body=f'Name test;Partno Z8TEST12;Device {name};pin {pin(dp)}=a;pin {pin(22-mc)}={"!" if low else ""}q;'
                    if mode=='registered':body+=f'pin {pin(1)}=clk;pin {pin(13)}=disable;'
                    body+=f'q{".d" if mode=="registered" else ""}={"!" if inverse else ""}a;'
                    if mode=='complex':body+="q.oe='b'1;"
                    (root/'test.pld').write_text(body.replace(';',';\n'))
                    expected=[0]*2195;expected[2056:2120]=[int(b) for c in b'Z8TEST12' for b in f'{c:08b}']
                    expected[2120:2192]=[1]*72;expected[2192:2194]=MODES[mode]
                    expected[2048+mc]=1-low
                    if mode!='complex':expected[2120+mc]=0
                    def row(index,column=None):
                        expected[32*index:32*(index+1)]=[1]*32
                        if column is not None:expected[32*index+column]=0
                    if mode=='complex':row(8*mc)
                    row(8*mc+(mode=='complex'),2*ROUTES[mode].index(dp)+inverse)
                    if mode=='registered':
                        vectors=['000'+'LH'[1^low]]+[f'C{a}0'+'LH'[a^inverse] for a in (0,1,0)]+['C11Z','010'+'LH'[1^inverse]]
                        order='clk,a,disable,q'
                    else:vectors=[str(a)+'LH'[a^inverse] for a in (0,1,0)];order='a,q'
                    (root/'test.si').write_text('ORDER:'+order+';\nVECTORS:\n'+'\n'.join(vectors)+'\n')
                    for lib in (library,explicit):
                        run('cupl',['-jafm0','-u',lib,'test.pld']);actual=fuses(root/'test.jed')
                        assert actual==expected,(name,mode,mc,dp,phase,[(i,a,b) for i,(a,b) in enumerate(zip(actual,expected)) if a!=b])
                        for flags in ('-l','-fl'):run('csim',[flags,'-u',lib,'test'])
                        plot=(root/'test.doc').read_text().split('Fuse Plot',1)[1].split('LEGEND',1)[0]
                        seen=set()
                        for address,chars in re.findall(r'\b(\d{5})\s+(?:(?:Pol|Ac1|UES|PTD)\s+)?([x-]+)',plot):
                            address=int(address);assert chars==''.join('x-'[v] for v in actual[address:address+len(chars)])
                            # Mode labels may precede rather than follow their addresses.
                            seen.update(range(address,address+len(chars)))
                        assert set(range(2195))<=seen,(name,sorted(set(range(2195))-seen))
                    # The archival LCC simple view assigns DIP input 8 to NC8.
                    # Its dedicated reader regression covers that correction.
                    if not (name in ('g16z8slcc', 'g16z8lcc') and mode == 'simple' and dp == 8):
                        run('cupl',['-jam0','-u',archive,'test.pld'])
                        assert fuses(root/'test.jed') == expected, (name,mode,mc,dp,phase,'archive')
                    designs+=1
    print(f'PASS: {len(hardware)} ispGAL16Z8 models, {designs} independent designs and {checks} native checks')


if __name__=='__main__':main()
