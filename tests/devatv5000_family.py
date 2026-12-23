#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Audit the complete ATV5000 family model against physical array geometry."""
import hashlib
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
from devlang.compare import canonical, images, u16
from devatv5000 import complete_atv5000_records
from csim_atv5000 import PINS, CLOCKS, LCLOCKS, INPUTS, pad_column, reg_column
from defects import fuses


def audit(actual, original):
    a,_ = canonical(actual, repairs=False, family='atv5000')
    b,_ = canonical(complete_atv5000_records(original), repairs=False, family='atv5000')
    assert u16(b[3][0],0)==2 and u16(b[3][0],37)==2000
    struct.pack_into('<H',b[3][0],0,1)
    struct.pack_into('<H',b[3][0],37,1232)
    # Config addresses have no consumer when their controlling width is zero.
    for r in b[6]:
        if r[11]==0:
            assert r[10]==0 and struct.unpack_from('<I',r,12)[0] in (65536,131072)
            r[12:16]=bytes(4)
        if u16(r,2)==25 and r[4]==52:
            assert struct.unpack_from('<I',r,12)[0]==162843
            struct.pack_into('<I',r,12,162803)  # Established native latch repair.
    for r in b[7]:
        if r[29]==0:
            assert struct.unpack_from('<I',r,18)[0] in (65536,131072)
            r[18:22]=bytes(4)
        if r[27]==0:
            assert struct.unpack_from('<I',r,10)[0] in (0,65536,131072)
            r[10:14]=bytes(4)
    assert hashlib.sha256(b''.join(b[8])).hexdigest()=='060b171f826ddabf1ee472bb91060b654478b2ec7c87b6801cc882229a45830f'
    a[8]=b[8]=[]
    assert a==b, [i for i,(x,y) in enumerate(zip(a,b)) if x!=y]


def main():
    bindir=Path(sys.argv[1]).resolve()
    library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL',None);env.pop('FITTERDIR',None)
    text=(ROOT/'devices/families/atv5000.dev').read_text()
    h,=model.models(syntax.parse(text))
    data=devcompile.compile_text(text)
    new=images(data)['v5000'];default=images(library.read_bytes())['v5000']
    original=images(devcompile.compile_directory(ROOT/'devices',['v5000'],hardware=False))['v5000']
    archive_image=complete_atv5000_records(original)
    assert [c['pin'] for c in h['io']]==PINS
    assert [q['clock_pin'] for q in h['quadrants']]==CLOCKS
    assert [q['latch_clock_pin'] for q in h['quadrants']]==LCLOCKS
    assert set(h['fuse_owners'])==set(range(163164))
    for i,c in enumerate(h['io']):
        assert c['pad_column']==pad_column(i) and c['register_column']==reg_column(i)
        t,s=c['products'],c['settings']
        assert [p.first_fuse for p in t['a']]==[i*1840+552]+[95680+i*800+j*80 for j in range(3)]
        assert [p.first_fuse for p in t['b']]==[i*1840+j*184 for j in (4,5)]+[95680+i*800+j*80 for j in range(3,6)]
        assert [p.first_fuse for p in t['c']]==[i*1840+1104]+[95680+i*800+j*80 for j in range(6,9)]
        assert [s[k].positions[0] for k in s]==list(range(162624+9*i,162633+9*i))
        assert c['registers']['primary'].data.selector==s['share_ab']
        assert c['registers']['secondary'].data==t['c']
        assert c['feedback']['primary'].source=='primary.q'
        assert c['feedback']['secondary'].source=='secondary.q'
        universal=c['feedback']['universal'].source
        pad=universal.sources['combinational']
        assert pad.sources['latched']=='latch.q'
        assert universal.sources['registered'].sources['shared']==pad
        assert universal.sources['registered'].sources['separate']=='bus.independent'
        assert c['primary_alias_data'].sources['combinational']==t['a']
        assert c['primary_alias_data'].sources['registered']==c['registers']['primary'].data
        assert c['latch']['power_up']=='unknown' and c['latch']['transparent']==0
        assert c['bus_source']==syntax.Expr('call',(syntax.symbol('mux'), t['enable'], c['internal_bus'],
            syntax.Expr('call',(syntax.symbol('pin_level'),c['pin']))))
        assert c['latch']['source']==c['bus_source']
        assert pad.sources['direct']==c['bus_source']
    for i,c in enumerate(h['buried']):
        assert [p.first_fuse for p in c['products']['data']]==[137280+i*736+552]+[154944+i*320+j*80 for j in range(4)]
        assert c['settings']['type'].positions==(163092+3*i,)
        assert c['register'].data==c['products']['data'] and c['feedback'].source.sources['registered']=='state.q'
    audit(new,original)
    assert default==catalog.preserve_compatibility(new,original)
    # The established additions use donor metadata, never generated row widths.
    records=catalog.records(original)
    def identity(r): return u16(r,0),0 if r[4]==14 else u16(r,2),r[4]
    widths={k:(17+11*i)%256 for i,k in enumerate(sorted({identity(r) for r in records[7]}))}
    for r in records[7]:r[26]=widths[identity(r)]
    records[7].reverse()
    sentinel=binary.image(records)
    expected=catalog.records(complete_atv5000_records(sentinel))
    expected_widths={identity(r):r[26] for r in expected[7]}
    attached=catalog.records(catalog.preserve_compatibility(new,sentinel))
    assert all(r[26]==expected_widths[identity(r)] for r in attached[7])
    for resource,pin,function in ((825,249,1),(522,69,15),(565,157,0),(773,209,1)):
        bad=catalog.records(new)
        row=bytearray(39);struct.pack_into('<HHB',row,0,resource,pin,function)
        bad[7].append(row)
        try:catalog.preserve_compatibility(binary.image(bad),original)
        except syntax.Error:pass
        else:raise AssertionError(('unreviewed metadata identity accepted',resource,pin,function))
    for before,after in [
            ('rows = 520 columns = 184','rows = 519 columns = 184'),
            ('first_fuse = 95680','first_fuse = 95679'),('scope = quadrant','scope = global'),
            ('first_column = 64','first_column = 62'),('clock_pin = 32','clock_pin = 34'),
            ('secondary_nodes = [106..118]','secondary_nodes = [105..117]'),
            ('universal_rows = [4, 5]','universal_rows = [4, 6]'),
            ('offset = 0 shared = 0 separate = 1','offset = 0 shared = 1 separate = 0'),
            ('offset = 1 t = 0 d = 1','offset = 2 t = 0 d = 1'),
            ('registered = primary.q','registered = secondary.q'),
            ('io_cell {', 'io_cell : other {'),
            ('register primary {', 'register extra { data = false } register primary {'),
            ('power_up = unknown','power_up = low'),('transparent = low','transparent = high'),
            ('asynchronous_priority = reset','asynchronous_priority = preset'),
            ('combinational_output_cells = [0..25, 27..46]','combinational_output_cells = [0..46]')]:
        assert before in text
        try:devcompile.compile_text(text.replace(before,after))
        except syntax.Error:pass
        else:raise AssertionError(('invalid ATV5000 model accepted',after))
    checks=designs=0
    with tempfile.TemporaryDirectory(prefix='devatv5000-family-') as temp:
        root=Path(temp);explicit=root/'models.dl';archive=root/'archive.dl'
        explicit.write_bytes(data);archive.write_bytes(catalog.pack_library([dict(name='v5000',image=archive_image)]))
        def run(tool,args,work,expected=0):
            nonlocal checks
            exe=bindir/(tool+('.exe' if os.name=='nt' else ''))
            r=subprocess.run([str(exe),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=40)
            checks+=1
            assert r.returncode==expected,(work.name,args,r.stdout,r.stderr)
            return r.stdout+r.stderr
        loaded=root/'loaded.image';run('devlib_read_test',[library,'v5000',loaded],root)
        assert loaded.read_bytes()==default
        for i,pin in enumerate(PINS):
            q=i//13;data_pin=next(p for p in INPUTS if p!=CLOCKS[q])
            for kind in ('comb','d','t'):
                for low in (0,1):
                    work=root/f'{pin}-{kind}-{low}';work.mkdir()
                    body=f'Name test;Device v5000;pin {CLOCKS[q]}=clk;pin {data_pin}=a;pin {pin}={"!" if low else ""}q;'
                    body+=f'q{"" if kind=="comb" else "."+kind}=a;'
                    maps=[]
                    for label,lib in [('default',library),('model',explicit),('archive',archive)]:
                        d=work/label;d.mkdir();(d/'test.pld').write_text(body)
                        plot=kind=='comb' and not low and label=='model'
                        run('cupl',['-jafm0' if plot else '-jam0','-u',lib,'test.pld'],d)
                        bits=fuses(d/'test.jed');maps.append(bits)
                        cfg=162624+9*i
                        assert bits[cfg+6:cfg+8]==[int(kind=='comb'),1-low]
                        if kind!='comb':assert bits[cfg+1]==int(kind=='d')
                        first=95680+i*800+(240 if kind=='comb' else 0)
                        assert bits[first:first+80]==[int(c!=INPUTS[data_pin]) for c in range(80)]
                        if plot:
                            output=(d/'test.doc').read_text().split('Fuse Plot',1)[1].split('LEGEND',1)[0]
                            assert list(map(int,re.findall(r'Pin #(\d+)',output)))==PINS
                            assert list(map(int,re.findall(r'Node (\d+)',output)))==[c['pin'] for c in h['buried']]
                            seen=set()
                            for address,chars in re.findall(r'\b(\d{5,6})\s+([x-]+)',output):
                                start=int(address);owned=set(range(start,start+len(chars)))
                                assert chars==''.join('x-'[b] for b in bits[start:start+len(chars)])
                                assert not seen&owned;seen.update(owned)
                            assert seen==set(range(163164))
                        state=0;vectors=[]
                        for ck,a in [('0',0),('C',1),('0',0),('C',1),('C',0),('0',1),('C',1)]:
                            if ck=='C':state=state^a if kind=='t' else a
                            vectors.append(ck+str(a)+'LH'[a if kind=='comb' else state])
                        (d/'test.si').write_text('ORDER:clk,a,q;\nVECTORS:\n'+'\n'.join(vectors)+'\n')
                        for flags in ('-l','-fl'):run('csim',[flags,'-u',lib,'test'],d)
                        designs+=1
                    assert maps[0]==maps[1]==maps[2],(pin,kind,low)
    print(f'PASS: ATV5000 hardware model, {designs} independent native designs, 52 complete plots, {checks} checks')


if __name__=='__main__':main()
