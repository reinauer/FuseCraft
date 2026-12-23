#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PAL20X raw-Q reset, fixed negative outputs and guarded catalog loading."""
import copy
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
from devlang import binary,catalog
from csim_fixed_pal import DIP24_TO_LCC,DIP24_TO_MLCC

PAL20X={f'p20x{count}{suffix}' for count in (4,8,10) for suffix in ('','lcc','mlcc')}


def check_pal20x_startup(actual,original,name,reader=False):
    rows=catalog.records(original)
    assert rows[3][0][49]==0
    rows[3][0][49]=1
    if name.endswith('mlcc'):
        assert rows[3][0][2]==14
        rows[3][0][2]=15
    if reader and name in ('p20x8', 'p20x8lcc', 'p20x8mlcc'):
        enable = next(r for r in rows[7] if r[4] == 14 and struct.unpack_from('<H', r)[0] == 1)
        assert (enable[5], struct.unpack_from('<H', enable, 31)[0]) == (1, 3)
        enable[5] = 4
        struct.pack_into('<H', enable, 31, 1)
    assert actual==binary.image(rows),(name,'unexpected startup repair')


def main():
    bindir=Path(sys.argv[1]).resolve()
    library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    entries=[]
    for name in sorted(PAL20X):entries.extend(catalog.entries(devcompile.compile_text((ROOT/f'devices/cupl/{name}.dev').read_text())))
    installed = {e['name']: e['image'] for e in catalog.entries(library.read_bytes())}
    checks=0
    with tempfile.TemporaryDirectory(prefix='pal20x-startup-') as temp:
        work=Path(temp);archive=work/'archive.dl';archive.write_bytes(catalog.pack_library(entries))
        def run(tool,args,expected=0):
            nonlocal checks
            p=subprocess.run([str(bindir/(tool+('.exe' if os.name=='nt' else ''))),*map(str,args)],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            checks+=1
            assert p.returncode==expected,(tool,args,p.stdout,p.stderr)
            return p.stdout+p.stderr
        # AMD PAL Device Data Book (1988), p.5-113: power-up reset clears
        # the registers and drives the active-low physical outputs high.
        for entry in entries:
            name=entry['name'];suffix='mlcc' if name.endswith('mlcc') else 'lcc' if name.endswith('lcc') else ''
            mapping={'':tuple(range(25)),'lcc':DIP24_TO_LCC,'mlcc':DIP24_TO_MLCC}[suffix]
            count=int(name[4:len(name)-len(suffix)] if suffix else name[4:])
            pins=list(range(23-(10-count)//2,13+(10-count)//2,-1))
            for source in (archive,library):
                image=work/'loaded.image';run('devlib_read_test',[source,name,image])
                if source == archive:
                    check_pal20x_startup(image.read_bytes(),entry['image'],name,reader=True)
                else:
                    from devpal20x8_enable import expected_image
                    assert image.read_bytes() == expected_image(installed[name], name), name
                for negative in (False,True):
                    body=f'Name test;Device {name};pin {mapping[1]}=clk;pin {mapping[2]}=a;pin {mapping[13]}=oe;'
                    for i,pin in enumerate(pins):body+=f'pin {mapping[pin]}={"!" if negative else ""}q{i};q{i}.d=a;'
                    (work/'test.pld').write_text(body.replace(';',';\n'));run('cupl',['-jam0','-u',source,'test.pld'])
                    vectors=[];state=1-int(negative)
                    for clk,a,oe in [('0',0,0),('0',1,1),('0',0,0),('C',1,0),('0',0,0),('C',0,1),('0',1,0)]:
                        if clk=='C':state=a
                        vectors.append(f'{clk}{a}{oe}'+('Z' if oe else 'LH'[state])*count)
                    header='ORDER:clk,a,oe,'+','.join(f'q{i}' for i in range(count))+';\nVECTORS:\n'
                    (work/'test.si').write_text(header+'\n'.join(vectors)+'\n');run('csim',['-l','-u',source,'test'])
                    wrong=vectors.copy();wrong[0]=wrong[0][:-1]+('H' if wrong[0][-1]=='L' else 'L')
                    (work/'test.si').write_text(header+'\n'.join(wrong)+'\n')
                    assert 'user expected' in run('csim',['-l','-u',source,'test'],1)
        original=catalog.records(entries[0]['image'])
        for section,offset in [(3,8),(3,17),(3,21),(3,25),(3,27),(3,29),(3,49),(7,33)]:
            rows=copy.deepcopy(original)
            target=next(r for r in rows[7] if r[4]==14 and r[33]==2) if section==7 else rows[3][0]
            target[offset]^=1
            modified=binary.image(rows);testlib=work/'guard.dl';testlib.write_bytes(catalog.pack_library([dict(entries[0],image=modified)]))
            image=work/'guard.image';run('devlib_read_test',[testlib,entries[0]['name'],image]);assert image.read_bytes()==modified,(section,offset)
        renamed=work/'renamed.dl';renamed.write_bytes(catalog.pack_library([dict(entries[0],name='unrelated')]))
        image=work/'renamed.image';run('devlib_read_test',[renamed,'unrelated',image]);assert image.read_bytes()==entries[0]['image']
    print(f'PASS: {checks} PAL20X startup and reader-boundary checks')


if __name__=='__main__':main()
