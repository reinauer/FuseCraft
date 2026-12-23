#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""The ATF150x fitters with synchronous preset and reset, which the
macrocell does not have.

A design with .sp, .sr, .iosp or .iosr on an ATF1502/1504/1508 stops in the
fitter with an error that names the node and the extension, in legacy and in
extended mode, and no fuse map is written.  (CUPL writes .sp as .P, .iosp
as .PR and .iosr as .RE, the names of the device library.)

A PLA without the CUPL tool line keeps .PR and .RE as the preset and reset
the macrocell has (asynchronous, with a warning); jedsim reads the fuse map
back.  .SP and .SR stop there as well.

    fit150x_sync_controls.py BIN_DIR
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEADER = """\
Name {name}; Device {device};
"""
PINS44 = "pin 43 = clk; pin 4 = a; pin 5 = b; pin 6 = c; pin 26 = y; pin 27 = z;\n"
PINS84 = "pin = clk; pin = [a, b, c, y, z];\n"

# design body, the extension the error names, the kind of control
DESIGNS = {
    'sp': ('y.d = b; y.ck = clk; y.sp = a;\nz = b & c;\n', '.sp', 'preset'),
    'sr': ('y.d = b; y.ck = clk; y.sr = a;\nz = b & c;\n', '.sr', 'reset'),
    'sp_ar': ('y.d = b; y.ck = clk; y.ar = c; y.sp = a & c;\nz = b & c;\n', '.sp', 'preset'),
    'iosp': ('y.d = b; y.ck = clk; y.iosp = a;\nz = y.io & c;\n', '.iosp', 'preset'),
    'iosr': ('y.d = b; y.ck = clk; y.iosr = a;\nz = y.io & c;\n', '.iosr', 'reset'),
}

DEVICES = {'f1502plcc44': ('fit1502', 'P1502C44'), 'f1504plcc44': ('fit1504', 'P1504C44'),
           'f1508plcc84': ('fit1508', 'P1508C84')}

# a PLA from another tool: y registered with a control named by `ext`
PLA = """\
#$ MODULE t
#$ DEVICE f1504plcc44
#$ PINS 5 a:4 b:5 clk:43 y:24 z:25
.i 3
.o 4
.type f
.ilb a b clk
.ob y.REG y.C y.{ext} z
.phase 1111
.p 4
-1- 1000
--1 0100
1-- 0010
11- 0001
.e
"""


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-sync-') as tmp:
        root = Path(tmp)
        for device in DEVICES:
            for name, (body, ext, kind) in DESIGNS.items():
                for mode in ('legacy', 'extended'):
                    work = root / f'{name}-{device}-{mode}'
                    work.mkdir()
                    pins = PINS84 if device.endswith('84') else PINS44
                    (work / 't.pld').write_text(HEADER.format(name=name, device=device) + pins
                                                + body)
                    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent),
                               FUSECRAFT_FIT150X_MODE=mode)
                    env.pop('LIBCUPL', None)
                    p = subprocess.run([str(bindir / ('cupl' + suffix)), '-j', '-u', str(library),
                                        't.pld'], cwd=work, env=env, capture_output=True,
                                       text=True, timeout=120)
                    out = p.stdout + p.stderr
                    want = (f'Error - Node y uses a synchronous {kind} ({ext}), which the macrocell'
                            f' does not have')
                    assert p.returncode != 0 and want in out, (name, device, mode, out)
                    assert 'Design fits successfully' not in out, (name, device, mode, out)
                    assert not (work / 't.jed').exists(), (name, device, mode)
                    checks += 1
        for ext, result in (('PR', 'ap'), ('RE', 'ar'), ('SP', None), ('SR', None)):
            for mode in ('legacy', 'extended'):
                work = root / f'pla-{ext}-{mode}'
                work.mkdir()
                (work / 't.tt2').write_text(PLA.format(ext=ext))
                env = dict(os.environ, FUSECRAFT_FIT150X_MODE=mode)
                p = subprocess.run([str(bindir / ('fit1504' + suffix)), '-i', 't.tt2', '-dev',
                                    'P1504C44', '-str', 'JTAG', 'OFF'], cwd=work, env=env,
                                   capture_output=True, text=True, timeout=120)
                out = p.stdout + p.stderr
                if result is None:
                    assert p.returncode != 0 and 'Error - Node y uses a synchronous' in out, (
                        ext, mode, out)
                    assert not (work / 't.jed').exists(), (ext, mode)
                else:
                    assert p.returncode == 0 and 'will be used as asynchronous' in out, (
                        ext, mode, out)
                    r = subprocess.run([str(bindir / ('jedsim' + suffix)), '--no-names', '-d',
                                        'f1504plcc44', '-u', str(library), '--equations',
                                        't.jed'], cwd=work, capture_output=True, text=True,
                                       timeout=120)
                    eqs = re.sub(r'\s+', ' ', r.stdout)
                    assert r.returncode == 0 and f'P24.{result} => P4 ' in eqs, (ext, mode, eqs)
                    assert 'P24.d => P5 ' in eqs, (ext, mode, eqs)
                checks += 1
    print(f'PASS: {checks} designs with synchronous controls')


if __name__ == '__main__':
    main()
