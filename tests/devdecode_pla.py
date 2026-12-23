#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Check shared PLA and direction-control tables against numeric maps."""
import copy
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

from devdecode_plane import ROOT, paired, u32
from csim_pla import GEOMETRY
from csim_pla24 import GEOMETRY as WIDE
from csim_pls151 import COLUMNS, PADS
from defects import fuses
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import binary, catalog
from devlang.compare import images
from devlang.syntax import Error


def main():
    bindir = Path(sys.argv[1]).resolve()
    default = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(default.parent))
    env.pop('LIBCUPL', None)
    checks = 0
    with tempfile.TemporaryDirectory(prefix='devdecode-pla-') as temp:
        root = Path(temp)
        def run(tool, args, code=0):
            nonlocal checks
            p = subprocess.run([str(bindir / (tool + ('.exe' if os.name == 'nt' else ''))), *map(str,args)],
                               cwd=root, env=env, text=True, capture_output=True, timeout=60)
            checks += 1
            assert p.returncode == code, (tool,args,p.returncode,p.stdout,p.stderr)
            return p.stdout+p.stderr
        def consumers(lib, name, reject=False):
            for tool,args,code in [('csim',['-fl','-u',lib,name,'test'],int(reject)),
                    ('jedcompare',['-u',lib,'-d',name,'test.jed','test.jed'],2 if reject else 0)]:
                output=run(tool,args,code)
                if reject: assert 'does not match generated routed-plane model' in output
        for family in ('pla','pla24','pls151'):
            source=(ROOT/'devices/families'/(family+'.dev')).read_text()
            data,descriptions=paired(source)
            entries=images(data)
            lib=root/'model.dl';lib.write_bytes(data)
            archive=root/'archive.dl'
            archive.write_bytes(devcompile.compile_directory(ROOT/'devices',list(entries),hardware=False))
            for name,d in descriptions.items():
                if name=='f151':
                    width,rows,pins,columns,outputs,polarity=36,1,20,list(COLUMNS),PADS,540
                    assert d['family']==0 and d['enable']==0
                    assert d['banks']==[[[i*36,1,36],[0,0,0],0,36,0] for i in range(12)]
                    for i,c in enumerate(d['cells']):
                        assert c[:5]==[outputs[i],i,0,0,0]
                        assert c[5]==[540+i,1,1] and c[7]==[552+i,1,1]
                        assert c[8]==[(14-i//4)*36,1,36]
                else:
                    pins,rows,columns,outputs,polarity={**GEOMETRY,**WIDE}[name]
                    width=2*len(columns);count=len(outputs);stride=width+count
                    assert d['family']==3 and d['enable']==({'f100':19,'f161':17}.get(name,0))
                    assert d['banks']==[[[0,rows,width],[width,rows,count],0,stride,stride]]
                    for i,c in enumerate(d['cells']):
                        assert c[:5]==[outputs[i],0,i,0,0] and c[5]==[polarity+i,1,0]
                        assert c[7]==[0xffffffff,0,0]
                        assert c[8]==([(rows*stride)+(count-1-i)*width,1,width] if count==10 else [0,0,0])
                assert d['pins']==pins and not d['exclusive'] and not d['gated'] and not d['startup']
                assert d['routes']==[[p,2*i,2*i+1] for i,p in enumerate(columns)]
                a=next(p for p in columns if p not in outputs);q=outputs[0]
                body=f'Name test;Device {name};pin {a}=a;pin {q}=q;q=a;'
                if d['cells'][0][8][1]: body+="q.oe='b'1;"
                (root/'test.pld').write_text(body)
                (root/'test.si').write_text(f'ORDER:P{a},P{q};\nVECTORS:\n0L\n1H\n')
                run('cupl',['-jm0','-u',lib,'test.pld'])
                for library in (lib,default,archive):consumers(library,name)
                renamed=root/'renamed.dl'
                renamed.write_bytes(catalog.pack_library([dict(name='myplane',image=entries[name])]))
                consumers(renamed,'myplane')
                for label in ('metadata','column','width','polarity','direction' if name=='f151' else 'sum','enable'):
                    sections=copy.deepcopy(catalog.records(entries[name]))
                    if label=='metadata':sections[3][0][0]=12;sections[7][0][26]=7
                    if label=='column':next(r for r in sections[6] if r[7]!=r[8])[7]^=2
                    if label=='width':next(r for r in sections[7] if r[4]==14)[27]+=1
                    if label=='polarity':
                        r=next(r for r in sections[7] if r[4]==0 and r[27]);struct.pack_into('<I',r,10,u32(r,10)+1)
                    if label=='sum':next(r for r in sections[7] if r[4]==0)[14]+=1
                    if label=='direction':next(r for r in sections[6] if r[11])[12]+=1
                    if label=='enable':sections[10][0][2]^=1
                    mutant=root/'mutant.dl'
                    mutant.write_bytes(catalog.pack_library([dict(name=name,image=binary.image(sections))]))
                    consumers(mutant,name,label!='metadata')
            old='high = 0 low = 1';other='high = 2 low = 3'
            changed=source.replace(old,'high = 2 low = 3',1)
            start=changed.index(other,changed.index(other)+len(other))
            changed=changed[:start]+changed[start:].replace(other,old,1)
            changed_data,changed_tables=paired(changed)
            name=next(n for n in descriptions if descriptions[n]!=changed_tables[n])
            before,after=descriptions[name],changed_tables[name]
            assert before['cells']==after['cells'] and before['banks']==after['banks']
            assert before['binding']!=after['binding'] and before['routes']!=after['routes']
            assert catalog.records(entries[name])[6]!=catalog.records(images(changed_data)[name])[6]
            a,q=before['routes'][0][0],before['cells'][0][0]
            (root/'test.pld').write_text(f'Name test;Device {name};pin {a}=a;pin {q}=q;q=a;'+
                                       ("q.oe='b'1;" if before['cells'][0][8][1] else ''))
            maps=[]
            for content in (data,changed_data):
                lib.write_bytes(content);run('cupl',['-jm0','-u',lib,'test.pld']);maps.append(fuses(root/'test.jed'))
            assert [i for i,(a,b) in enumerate(zip(*maps)) if a!=b]==[0,2]
            bad=source.replace('connected = 0 disconnected = 1','connected = 1 disconnected = 0',1)
            try:paired(bad)
            except Error:checks+=1
            else:raise AssertionError('unsupported crosspoint accepted')
    print(f'PASS: {checks} shared PLA decoder checks')


if __name__=='__main__':main()
