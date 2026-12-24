#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""PREASSIGN KEEP: the logic-doubling pass after a block-fill failure.

Block A cannot hold its preassigned functions (fan-in 41), so every pass
without logic doubling fails to group, and the last retry switches
LOGIC_DOUBLING on. The reference fitter left the route limit at its
temporary 0x28 after the failed block fill, so that pass skipped the search
over the limits: it filled block A with buried nodes, one of them in MC 16,
the macrocell of a12's preassigned pin 21. FuseCraft restores the limit
(CID 1692669); a12 keeps its pin.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

DESIGN = """\
Name t; Device f1502plcc44;
property atmel {preassign keep};
pin 43 = clk;
pin 31 = i0;
pin 29 = i1;
pin 34 = i2;
pin 28 = i3;
pin 24 = i4;
pin 32 = i5;
pin 40 = i6;
pin 41 = i7;
pin 39 = i8;
pin 36 = i9;
pin 37 = i10;
pin 27 = i11;
pin 38 = i12;
pin 26 = i13;
pin 1 = i14;
pin 2 = i15;
pin 44 = i16;
pin 18 = a0;
pin 11 = a1;
pin 19 = a2;
pin 4 = a3;
pin 20 = a4;
pin 13 = a5;
pin 16 = a6;
pin 17 = a7;
pin 7 = a8;
pin 6 = a9;
pin 5 = a10;
pin 12 = a11;
pin 21 = a12;
pin 9 = a13;
pin 14 = a14;
pinnode = n0;
pinnode = n1;
pinnode = n2;
pinnode = n3;
pinnode = n4;
pinnode = n5;
pinnode = n6;
pinnode = n7;
pinnode = n8;
pinnode = n9;
pinnode = n10;
pinnode = n11;
pinnode = n12;
pinnode = n13;
pinnode = n14;
n0.d = i16 & i10 & i1 # i3 & i7 & i13; n0.ck = clk;
n1.d = !i11 & i15 & i16 # !i13 & !i9 & !i7; n1.ck = clk;
n2.d = i2 & i14 & !i15 & !i5 # i6 & !i14 & !i16; n2.ck = clk;
n3.d = !i7 & !i16 & !i15; n3.ck = clk;
n4.d = !i4 & i10; n4.ck = clk;
n5.d = i9 & i13 & i11 # i7 & i4 & !i15 & !i8 # !i1 & !i9; n5.ck = clk;
n6.d = i6 & !i2 & i10; n6.ck = clk;
n7.d = i15 & !i11 & i3 & i4 # !i10 & !i8; n7.ck = clk;
n8.d = i6 & i13 & !i8 & i5 # !i13 & i1 & i6 & i0 # i15 & i8 & !i14; n8.ck = clk;
n9.d = !i14 & i0 # i5 & i0 # i12 & i10; n9.ck = clk;
n10.d = !i12 & !i4 & i5; n10.ck = clk;
n11.d = !i6 & i1 & !i10 & i9 # !i14 & !i5 & i7 # i1 & !i15 & !i5; n11.ck = clk;
n12.d = !i11 & !i14 & i9 & !i8 # i3 & !i14; n12.ck = clk;
n13.d = !i14 & i15 # !i14 & i3 & i6; n13.ck = clk;
n14.d = i12 & i5 & !i1; n14.ck = clk;
a0 = !i2 & n2 & i6 & !a3 # n14 & !i9;
a1.d = !a0 & n4 # i4 & !n5 & i3 # !i1 & !a2; a1.ck = clk;
a2 = i14 & a10;
a3.d = !i12 & i5 # i15 & a1 & !n3 # a0 & n6 & a12 # !n3 & a7 & a13; a3.ck = clk;
a4 = a1 & a11 # i6 & !a9 # i15 & !n7 # !i1 & a6;
a5 = i4 & !a12 # !a1 & !n8;
a6 = n1 & !i4 & !a7 & i11 # !i5 & a14;
a7.d = !a11 & !a3 & n4 & i11 # n3 & !n14 & !i1 # i16 & i3; a7.ck = clk;
a8 = !n10 & n4 & !n8 & !i12;
a9.d = i1 & !n9 & a11 # !a8 & !a4 & n12 # !i12 & !a4 # !n12 & a12; a9.ck = clk;
a10 = !n9 & a6 & n7 # !i5 & a4 & n8 & !i16;
a11.d = !i1 & !n3 & !i16 & !i14 # !i14 & !a12 & !a4 & i4 # !n8 & !a1 # a12 & !i14 & a7; a11.ck = clk;
a12 = !n2 & !a1 # i7 & !n7 & !a6;
a13 = !n3 & !i0 & n7 # !i4 & i8 & a4 # !a1 & !a14 & i10;
a14 = !n5 & !n8 # i9 & i1 & a6 # !a6 & n5 & n14;
"""


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    with tempfile.TemporaryDirectory(prefix='fit150x-preassign-doubling-') as tmp:
        work = Path(tmp)
        (work / 't.pld').write_text(DESIGN)
        exe = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
        p = subprocess.run([str(exe), '-j', '-u', str(library), 't.pld'], cwd=work, env=env,
                           capture_output=True, text=True, timeout=120)
        out = p.stdout + p.stderr
        assert 'runtime error:' not in out and 'Sanitizer' not in out, out
        assert p.returncode != 0 and '[0010ck]' in out, (p.returncode, out)
        passes = re.findall(r'Fitter_Pass \d+, ([^\n]*?) *$', out, re.M)
        assert passes[-1] == 'Preassign = KEEP, LOGIC_DOUBLING : ON', passes
        assert out.count('Grouping fail') == len(passes) - 1, out
        report = (work / 't.fit').read_text()
        assert report.count('Unable to Keep Fanin of 41 on Block A') == len(passes) - 1, report
        assert 'a12 is placed at pin 21 (MC 16)' in report, report
        assert not re.search(r'is placed at feedback node 616 ', report), report
    print('PASS: logic-doubling pass after a preassigned block-fill failure')


if __name__ == '__main__':
    main()
