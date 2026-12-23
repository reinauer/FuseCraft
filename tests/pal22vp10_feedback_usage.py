#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Reject feedback requests that one PAL22VP10 mux cannot implement."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

DIP_TO_LCC=[0,2,3,4,5,6,7,9,10,11,12,13,14,16,17,18,19,20,21,23,24,25,26,27,28]


def main():
    bindir=Path(sys.argv[1]).resolve();library=bindir.parent/'share/fusecraft/fusecraft.dl'
    env=dict(os.environ,FUSECRAFT_SHARE=str(library.parent));env.pop('LIBCUPL',None)
    exe=bindir/('cupl.exe' if os.name=='nt' else 'cupl');checks=0
    with tempfile.TemporaryDirectory(prefix='pal22vp10-usage-') as temp:
        root=Path(temp)
        def check(device,mc,negative,registered,aliases,error):
            nonlocal checks
            work=root/str(checks);work.mkdir();checks+=1
            pin=lambda p:DIP_TO_LCC[p] if device.endswith('lcc') else p
            body=f'Name test;Device {device};pin {pin(1)}=clk;pin {pin(2)}=a;pin {pin(23-mc)}={"!" if negative else ""}q;'
            if registered is not None:body+=f'q{".D" if registered else ""}=a;'
            for i,alias in enumerate(aliases,1):
                body+=f'pin {pin(23-(mc+i)%10)}=y{i};y{i}=q{alias};'
            (work/'test.pld').write_text(body.replace(';',';\n'))
            p=subprocess.run([str(exe),'-jam0','-u',str(library),'test.pld'],cwd=work,env=env,capture_output=True,text=True,timeout=30)
            out=p.stdout+p.stderr
            assert p.returncode==(1 if error else 0),(device,mc,negative,registered,aliases,p.returncode,out)
            if error:
                assert error in out and not (work/'test.jed').exists(),out
                assert 'q.' in out,out
            else:assert (work/'test.jed').exists(),out
        for device in ('p22vp10','p22vp10lcc'):
            for mc in range(10):
                for negative in (0,1):
                    for registered in (False,None):
                        check(device,mc,negative,registered,['.dfb'],'missing flip-flop expression')
                    for aliases in [('.io',''),('', '.io'),('.io','.dfb'),('.dfb','.io')]:
                        check(device,mc,negative,True,aliases,'conflicting input architectures')
                    for registered,choices in [(False,[('',),('.io',),('', '.io')]),
                                               (True,[('',),('.dfb',),('.io',),('', '.dfb')])]:
                        for aliases in choices:check(device,mc,negative,registered,aliases,None)
        # The same fuse count does not imply the same feedback architecture.
        for mc in range(10):
            check('p22cv10lcc',mc,0,False,['.dfb'],None)
    print(f'PASS: {checks} PAL22VP10 feedback-usage checks')


if __name__=='__main__':main()
