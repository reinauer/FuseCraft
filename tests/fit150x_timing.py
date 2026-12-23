#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""timing_report: the "Path Delays" section of the ATF150x .fit report.

Small designs are fitted through cupl with PROPERTY ATMEL timing_report =
on, and the reported delays are compared with sums of the internal
parameters of the data sheets (AC characteristics).  Several of them are
paths the data sheets also give as external limits: tPD1, tCOP (tCO1),
tSU, tH, tASU, tAH, tACOP and fCNT.  The ATF1502AS(L) is checked path by
path; every other device and technology with a table (ATF1504AS(L),
ATF1508AS(L), ATF1502ASV(L), ATF1504ASV(L), ATF1508ASV(L)) is checked
against the external tPD1, tCOP and tSU of its data sheet in each grade.
The BE parts (ATF1502BE, ATF1504BE) are checked against their external
limits as well, and for what is their own: output delays by bank voltage
and drive strength, and the input adders of Schmitt triggers and SSTL
inputs.  The ATF1508BE has no table.

Without the property the report has no such section, and with it the
JEDEC file and the rest of the report do not change.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

# ATF1502AS(L) data sheet, internal parameters, speed grades -7, -10 and
# -25 (tOD3 of -7 as in the ATF1504AS(L) and ATF1508AS(L) data sheets)
P7 = dict(tIN=0.5, tIO=0.5, tFIN=1, tSEXP=4, tPEXP=0.8, tLAD=3, tLAC=3, tIOE=2,
          tOD1=2, tOD3=5, tZX1=4, tZX3=9, tXZ=4, tSU=3, tH=2, tFSU=3, tFH=0.5, tRD=1,
          tCOMB=1, tIC=3, tEN=3, tGLOB=1, tPRE=2, tCLR=2, tUIM=1, tRPA=10)
P10 = dict(P7, tLAD=5, tIC=5, tOD1=1.5, tRD=2, tCOMB=2)
P25 = dict(tIN=2, tIO=2, tUIM=2, tLAD=8, tCOMB=2, tOD1=6, tOD3=12, tGLOB=1, tRD=2, tCLR=6, tSU=6)

# The parameters of the paths checked for the other devices, from their
# data sheets: (cupl device, technology property or None, grade,
# {parameters}, external (tPD1, tCOP, tSU)).  tOD is the fast-slew output
# delay at the device's default I/O supply (5.0 V for AS, 3.3 V for ASV).
AS7 = dict(tIN=0.5, tIO=0.5, tUIM=1, tLAD=3, tCOMB=1, tOD=2, tGLOB=1, tRD=1, tSU=3)
AS10 = dict(tIN=0.5, tIO=0.5, tUIM=1, tLAD=5, tCOMB=2, tOD=1.5, tGLOB=1, tRD=2, tSU=3)
AS25 = dict(tIN=2, tIO=2, tUIM=2, tLAD=8, tCOMB=2, tOD=6, tGLOB=1, tRD=2, tSU=6)
ASV15 = dict(tIN=2, tIO=2, tUIM=2, tLAD=6, tCOMB=2, tOD=3, tGLOB=2, tRD=2, tSU=5)
ASV20 = dict(tIN=2.5, tIO=2.5, tUIM=2.5, tLAD=8, tCOMB=3, tOD=4, tGLOB=3, tRD=2.5, tSU=6)
DEVICES = [
    ('f1504ispplcc44', None, 'ATF1504AS(L)', 7, AS7, (7.5, 4.5, 6)),
    ('f1504ispplcc44', None, 'ATF1504AS(L)', 10, AS10, (10, 5, 7)),
    ('f1504ispplcc44', None, 'ATF1504AS(L)', 25, AS25, (25, 13, 20)),
    ('f1508ispplcc84', None, 'ATF1508AS(L)', 7, AS7, (7.5, 4.5, 6)),
    ('f1508ispplcc84', None, 'ATF1508AS(L)', 10, dict(AS10, tSU=2), (10, 5, 7)),
    ('f1508ispplcc84', None, 'ATF1508AS(L)', 15,
     dict(tIN=2, tIO=2, tUIM=2, tLAD=6, tCOMB=1, tOD=4, tGLOB=1, tRD=1, tSU=4), (15, 8, 11)),
    ('f1508ispplcc84', None, 'ATF1508AS(L)', 20,
     dict(tIN=2, tIO=2, tUIM=2, tLAD=7, tCOMB=2, tOD=5, tGLOB=1, tRD=2, tSU=5), (20, 10, 16)),
    ('f1508ispplcc84', None, 'ATF1508AS(L)', 25, AS25, (25, 13, 20)),
    ('f1502ispplcc44', 'ATF1502ASV', 'ATF1502ASV(L)', 15,
     dict(tIN=2, tIO=2, tUIM=2, tLAD=6, tCOMB=1, tOD=3, tGLOB=1, tRD=1, tSU=4), (15, 8, 11)),
    ('f1504ispplcc44', 'ATF1504ASV', 'ATF1504ASV(L)', 15, ASV15, (15, 9, 11)),
    ('f1504ispplcc44', 'ATF1504ASVL', 'ATF1504ASV(L)', 20, ASV20, (20, 12, 13.5)),
    ('f1508ispplcc84', 'ATF1508ASV', 'ATF1508ASV(L)', 15, ASV15, (15, 9, 11)),
    ('f1508ispplcc84', 'ATF1508ASV', 'ATF1508ASV(L)', 20, ASV20, (20, 12, 13.5)),
]


def s(p, *names):
    return round(sum(p[n] for n in names), 2)


HEADER = 'Name {name}; Device {device};\n'

# combinational, registered with the global clock, product-term clock and
# product-term output enable
BASIC = """\
property atmel {output_fast = on};
pin 43 = clk;
pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = en;
pin 16 = y; pin 17 = q; pin 18 = z; pin 19 = w;
y = a & b;
q.d = a # c; q.ck = clk;
z = a $ c; z.oe = en;
w.d = b; w.ck = a & b;
"""

# where the internal parameters of a data sheet add up to more than its
# external limit: tSU of -10 in the ATF1502AS(L) and ATF1504AS(L) (register
# tSU 3 ns; the ATF1508AS(L) gives 2 ns and reaches 7 ns)
ABOVE = {'ATF1504AS(L) -10': [('tSU', 8.0, 7)]}

# BASIC on an 84-pin package
BASIC84 = """\
property atmel {output_fast = on};
pin 83 = clk;
pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = en;
pin 15 = y; pin 16 = q; pin 17 = z; pin 18 = w;
y = a & b;
q.d = a # c; q.ck = clk;
z = a $ c; z.oe = en;
w.d = b; w.ck = a & b;
"""

# a sum of ten products in two macrocells (cascade)
CASCADE = """\
property atmel {output_fast = on};
property atmel {cascade_logic = on};
pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = d; pin 9 = e; pin 11 = f; pin 12 = g; pin 14 = h;
pin 16 = y;
y = a&b # c&d # e&f # g&h # a&c # b&d # e&g # f&h # a&!h # !b&g;
"""

# two sums of literals kept as foldback terms
FOLDBACK = """\
property atmel {output_fast = on};
pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = d; pin 9 = e; pin 11 = f; pin 12 = g; pin 14 = h;
pin 16 = y; pin 17 = z;
node n1; node n2;
n1 = a # b # c;
n2 = d # e # f;
y = n1 & n2 & g;
z = n1 & h # n2 & !h;
"""

# a buried counter with global clear; slow-slew output with a global OE
COUNTER = """\
pin 43 = clk; pin 1 = rst; pin 2 = oe; pin 4 = en;
pin 16 = y;
pinnode = [n0..3];
n0.t = en;
n1.t = en & n0;
n2.t = en & n0 & n1;
n3.t = en & n0 & n1 & n2;
[n0..3].ck = clk; [n0..3].ar = rst;
y = n3 & n2;
y.oe = oe;
"""

# a gate on a TQFP100 (ATF1508BE)
BASIC_BE = """\
pin 12 = a; pin 13 = b; pin 14 = y;
y = a & b;
"""

# BASIC on a TQFP44 (BE parts), with a second gate y2 in bank B (y is in
# bank A); the extended mode has fast outputs by default
BASIC_T44 = """\
pin 37 = clk;
pin 42 = a; pin 43 = b; pin 44 = c; pin 2 = en;
pin 10 = y; pin 11 = q; pin 12 = z; pin 13 = w; pin 27 = y2;
y = a & b;
y2 = a & b;
q.d = a # c; q.ck = clk;
z = a $ c; z.oe = en;
w.d = b; w.ck = a & b;
"""

# BE data sheets, internal parameters.  tOD, tZX: high drive at the
# reference supply (ATF1504BE 3.3 V, ATF1502BE 1.8 V); tSSO is the
# low-drive adder at that supply, tZXL the low-drive enable delay.  Per bank
# voltage: OD (high drive) by VCCIO.
BE1504_5 = dict(tIN=0.7, tIO=0.7, tUIM=0.5, tLAD=1.8, tCOMB=1.2, tGLOB=1.8, tRD=0.7, tSU=1.7, tH=0.5,
                tIC=1.8, tOD=2.8, tZX=3.0, tZXL=4.0, tSSO=5, tSCH=1.5, tIAD=1.5,
                OD={'3.3': 2.8, '2.5': 3.5, '1.8': 4.0, '1.5': 4.5})
BE1504_7 = dict(tIN=0.9, tIO=0.9, tUIM=0.8, tLAD=1.8, tCOMB=1.2, tGLOB=2, tRD=1.2, tSU=2.2, tH=0.6,
                tIC=1.8, tOD=2.8, tZX=4.0, tZXL=5.0, tSSO=7, tSCH=2, tIAD=1.5, OD=BE1504_5['OD'])
BE1502_5 = dict(tIN=0.5, tIO=0.5, tUIM=0.75, tLAD=1.2, tCOMB=0.8, tGLOB=0.75, tRD=0.8, tSU=1.0, tH=0.5,
                tIC=2.5, tOD=2, tZX=3, tZXL=5, tSSO=5, tSCH=1.5, tOD3=2.5, tOD3_33=1.5)
BE1502_7 = dict(tIN=0.7, tIO=0.5, tUIM=1, tLAD=1.5, tCOMB=1.2, tGLOB=1, tRD=1.2, tSU=1.5, tH=0.5,
                tIC=3, tOD=2.5, tZX=4, tZXL=6, tSSO=7, tSCH=2.0, tOD3=3.5, tOD3_33=2.5)
# (cupl device, tech, name, grade, parameters, bank voltage, external
# (tPD1, tCOP, tSU, tASU, tACOP), the external limits the model stays
# below).  The ATF1504BE model adds up to its external limits at VCCIO
# 3.3 V; the ATF1502BE data sheet gives a full set of output delays for
# 1.8 V only, and its internal parameters stay below most limits.
BE_DEVICES = [
    ('f1504isptqfp44', 'ATF1504BE', 'ATF1504BE', 5, BE1504_5, '3.3', (7, 6, 2.2, 1.7, 6.5), []),
    ('f1504isptqfp44', 'ATF1504BE', 'ATF1504BE', 7, BE1504_7, '3.3', (7.5, 6.9, 2.8, 2.2, 7.5), []),
    ('f1502isptqfp44', 'ATF1502BE', 'ATF1502BE', 5, BE1502_5, '1.8', (7, 6, 2.5, 1.5, 6),
     ['tPD1', 'tSU', 'tCOP', 'tASU']),
    ('f1502isptqfp44', 'ATF1502BE', 'ATF1502BE', 7, BE1502_7, '1.8', (7.5, 7, 3.0, 2.0, 7.5),
     ['tPD1', 'tCOP', 'tASU']),
]

# reduced-power macrocells
LOWPOWER = """\
property atmel {output_fast = on};
property atmel {mc_power = on};
pin 4 = a; pin 5 = b;
pin 16 = y;
y = a & b;
"""


class Fitter:
    def __init__(self, bindir, root):
        self.library = bindir.parent / 'share/fusecraft/fusecraft.dl'
        self.cupl = bindir / ('cupl.exe' if os.name == 'nt' else 'cupl')
        self.root = root
        self.count = 0

    def fit(self, body, timing=True, device='f1502plcc44', mode='legacy', extra=''):
        work = self.root / str(self.count)
        self.count += 1
        work.mkdir()
        text = HEADER.format(name='t', device=device)
        if timing:
            text += 'property atmel {timing_report = on};\n'
        text += extra + body
        (work / 't.pld').write_text(text)
        env = dict(os.environ, FUSECRAFT_SHARE=str(self.library.parent), FUSECRAFT_FIT150X_MODE=mode,
                   SOURCE_DATE_EPOCH='1700000000', TZ='UTC')
        env.pop('LIBCUPL', None)
        p = subprocess.run([str(self.cupl), '-j', '-u', str(self.library), 't.pld'], cwd=work, env=env,
                           capture_output=True, text=True, timeout=120)
        out = p.stdout + p.stderr
        assert 'runtime error:' not in out and 'Sanitizer' not in out, out
        assert p.returncode == 0, out
        report = (work / 't.fit').read_text()
        assert 'Design FITS' in report, report
        return report, (work / 't.jed').read_bytes()


def section(report):
    start = report.index('\n\n** Path Delays **\n')
    end = report.index('\nCreating pla file', start)
    return report[start:end], report[:start] + report[end:]


def tables(report):
    """{'outputs': {name: row}, 'registers': {name: row}, 'clocks': [lines]}"""
    text, _ = section(report)
    lines = text.splitlines()
    result = {'outputs': {}, 'registers': {}, 'clocks': [], 'text': text}
    part = None
    for line in lines:
        if line in ('Outputs', 'Registers', 'Clock frequency'):
            part = line
            continue
        if not line.strip():
            part = None
            continue
        if line.startswith(('Pin ', 'MC ')):
            continue
        if part == 'Outputs':
            f = line.split(None, 12)
            result['outputs'][f[1]] = dict(pin=f[0], type=f[2], slew=f[3], tPD=f[4], pd_from=f[5],
                                           tCO=f[6], clock=f[7], tAO=f[8], ao_from=f[9],
                                           tOE=f[10], tOD=f[11], oe=f[12])
        elif part == 'Registers':
            f = line.split()
            result['registers'][f[1]] = dict(mc=f[0], type=f[2], clock=f[3], kind=f[4], tSU=f[5],
                                             tH=f[6], data=f[7])
        elif part == 'Clock frequency':
            result['clocks'].append(line)
    return result


def num(v):
    return round(float(v), 2)


def near(v, m):
    """a printed delay (one decimal) is the sum m"""
    return abs(float(v.rstrip('+~')) - m) < 0.0501


def check(cond, what):
    if not cond:
        raise AssertionError(what)


def main():
    bindir = Path(sys.argv[1]).resolve()
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-timing-') as tmp:
        fitter = Fitter(bindir, Path(tmp))

        # The section is there only on request; the JEDEC file and the
        # rest of the report stay the same.
        for mode in ('legacy', 'extended'):
            plain, plain_jed = fitter.fit(BASIC, timing=False, mode=mode)
            timed, timed_jed = fitter.fit(BASIC, mode=mode)
            check('Path Delays' not in plain, f'{mode}: section without the property')
            check(plain_jed == timed_jed, f'{mode}: the JEDEC file changed')
            _, rest = section(timed)
            strip = lambda r: [l for l in r.splitlines() if 'completed in' not in l]
            check(strip(rest) == strip(plain), f'{mode}: the rest of the report changed')
            checks += 3

        t = tables(fitter.fit(BASIC)[0])
        text = t['text']
        check('speed grade -7 (the fastest' in text, text)
        out, reg = t['outputs'], t['registers']
        # input to combinational output: tPD1
        tpd = s(P7, 'tIO', 'tUIM', 'tLAD', 'tCOMB', 'tOD1')
        check(tpd == 7.5 and num(out['y']['tPD']) == tpd and out['y']['pd_from'] in ('a', 'b'), out['y'])
        # global clock to output: tCOP (tCO1); setup and hold: tSU, tH
        tco = s(P7, 'tIN', 'tGLOB', 'tRD', 'tOD1')
        check(tco == 4.5 and num(out['q']['tCO']) == tco and out['q']['clock'] == 'clk', out['q'])
        tsu = s(P7, 'tIO', 'tUIM', 'tLAD', 'tSU') - s(P7, 'tIN', 'tGLOB')
        check(tsu == 6.0 and num(reg['q']['tSU']) == tsu and reg['q']['kind'] == 'global', reg['q'])
        check(num(reg['q']['tH']) == 0.0, reg['q'])     # negative, shown as 0
        # product-term clock: tACOP, tASU, tAH
        taco = s(P7, 'tIO', 'tUIM', 'tIC', 'tRD', 'tOD1')
        check(taco == 7.5 and num(out['w']['tCO']) == taco, out['w'])
        tasu = s(P7, 'tIO', 'tUIM', 'tLAD', 'tSU') - s(P7, 'tIO', 'tUIM', 'tIC')
        tah = s(P7, 'tIO', 'tUIM', 'tIC', 'tH') - s(P7, 'tIO', 'tUIM', 'tLAD')
        check(tasu == 3.0 and num(reg['w']['tSU']) == tasu and reg['w']['kind'] == 'PT', reg['w'])
        check(tah == 2.0 and num(reg['w']['tH']) == tah, reg['w'])
        # product-term output enable
        check(num(out['z']['tPD']) == tpd, out['z'])
        check(num(out['z']['tOE']) == s(P7, 'tIO', 'tUIM', 'tIOE', 'tZX1'), out['z'])
        check(num(out['z']['tOD']) == s(P7, 'tIO', 'tUIM', 'tIOE', 'tXZ'), out['z'])
        check(out['z']['oe'] == 'PT en', out['z'])
        check(out['y']['oe'] == 'on' and out['y']['tOE'] == '-', out['y'])
        checks += 12

        # speed grade -10
        t = tables(fitter.fit(BASIC, extra='property atmel {tPD = 10};\n')[0])
        check('speed grade -10\n' in t['text'], t['text'])
        check(num(t['outputs']['y']['tPD']) == s(P10, 'tIO', 'tUIM', 'tLAD', 'tCOMB', 'tOD1') == 10.0,
              t['outputs']['y'])
        check(num(t['outputs']['q']['tCO']) == s(P10, 'tIN', 'tGLOB', 'tRD', 'tOD1') == 5.0, t['outputs']['q'])
        checks += 2

        # cascade: one tPEXP step
        t = tables(fitter.fit(CASCADE)[0])
        check(num(t['outputs']['y']['tPD']) == s(P7, 'tIO', 'tUIM', 'tLAD', 'tPEXP', 'tCOMB', 'tOD1'),
              t['outputs']['y'])
        checks += 1

        # foldback: tSEXP before the logic array
        t = tables(fitter.fit(FOLDBACK)[0])
        fold = s(P7, 'tIO', 'tUIM', 'tSEXP', 'tLAD', 'tCOMB', 'tOD1')
        check(num(t['outputs']['y']['tPD']) == fold and num(t['outputs']['z']['tPD']) == fold, t['outputs'])
        checks += 1

        # buried counter: the register-to-register path is the data
        # sheet's fCNT period; slow-slew output (tOD3) with global clear
        # and OE
        t = tables(fitter.fit(COUNTER)[0])
        reg = t['registers']
        check(sorted(reg) == ['n0', 'n1', 'n2', 'n3'], reg)
        check(all(r['type'] == 'T' and r['clock'] == 'clk' for r in reg.values()), reg)
        period = s(P7, 'tRD', 'tUIM', 'tLAD', 'tSU')
        check(period == 8.0, period)
        check(t['clocks'] == [f'clk (global): register to register {period:.1f} ns, minimum clock period '
                              f'{period:.1f} ns, fMAX 125.0 MHz'], t['clocks'])
        y = t['outputs']['y']
        check(y['slew'] == 'slow', y)
        check(y['tCO'] == '%.1f' % s(P7, 'tIN', 'tGLOB', 'tRD', 'tUIM', 'tLAD', 'tCOMB', 'tOD3'), y)
        check(y['tAO'] == '%.1f' % s(P7, 'tIN', 'tGLOB', 'tCLR', 'tUIM', 'tLAD', 'tCOMB', 'tOD3')
              and y['ao_from'] == 'rst', y)
        check(num(y['tOE']) == s(P7, 'tIN', 'tGLOB', 'tZX3') and y['oe'] == 'global oe', y)
        check(num(y['tOD']) == s(P7, 'tIN', 'tGLOB', 'tXZ'), y)
        check('+ :' not in t['text'], t['text'])
        checks += 7

        # -25: the slow-slew output delay is the larger of the two values
        # the ATF1504AS and ATF1508AS give for that grade, 12 ns
        t = tables(fitter.fit(COUNTER, extra='property atmel {tPD = 25};\n')[0])
        y = t['outputs']['y']
        check(y['tCO'] == '%.1f' % s(P25, 'tIN', 'tGLOB', 'tRD', 'tUIM', 'tLAD', 'tCOMB', 'tOD3'), y)
        check(y['tAO'] == '%.1f' % s(P25, 'tIN', 'tGLOB', 'tCLR', 'tUIM', 'tLAD', 'tCOMB', 'tOD3'), y)
        check('slow slew tOD n/a' not in t['text'] and '+ :' not in t['text'], t['text'])
        checks += 3

        # reduced power: tRPA on tLAD
        t = tables(fitter.fit(LOWPOWER)[0])
        check(num(t['outputs']['y']['tPD']) == s(P7, 'tIO', 'tUIM', 'tLAD', 'tRPA', 'tCOMB', 'tOD1'),
              t['outputs']['y'])
        checks += 1

        # VCCIO 3.3 V: tOD2
        t = tables(fitter.fit(BASIC, extra='property atmel {timing_vccio = 3.3};\n')[0])
        check('VCCIO 3.3 V\n' in t['text'], t['text'])
        check(num(t['outputs']['y']['tPD']) == s(dict(P7, tOD2=2.5), 'tIO', 'tUIM', 'tLAD', 'tCOMB', 'tOD2'),
              t['outputs']['y'])
        checks += 2

        # the other devices: their data sheets' tPD1, tCOP and tSU.  The
        # ASV parts are selected in the extended mode by their technology.
        for device, tech, name, grade, p, (x_pd1, x_cop, x_su) in DEVICES:
            extra = f'property atmel {{tPD = {grade}}};\n'
            mode = 'legacy'
            if tech is not None:
                extra += f'property atmel {{tech = {tech}}};\n'
                mode = 'extended'
            body = BASIC84 if device.endswith('84') else BASIC
            t = tables(fitter.fit(body, device=device, mode=mode, extra=extra)[0])
            what = f'{name} -{grade}'
            check(f'Timing model : {name}, speed grade -{grade}\n' in t['text'], (what, t['text']))
            out, reg = t['outputs'], t['registers']
            tpd = s(p, 'tIO', 'tUIM', 'tLAD', 'tCOMB', 'tOD')
            tco = s(p, 'tIN', 'tGLOB', 'tRD', 'tOD')
            tsu = s(p, 'tIO', 'tUIM', 'tLAD', 'tSU') - s(p, 'tIN', 'tGLOB')
            check(num(out['y']['tPD']) == tpd, (what, out['y']))
            check(num(out['q']['tCO']) == tco, (what, out['q']))
            check(num(reg['q']['tSU']) == tsu, (what, reg['q']))
            limits = f'Data sheet limits (-{grade}): tPD1 {x_pd1:.1f}, tSU {x_su:.1f}, tH 0.0, tCOP {x_cop:.1f},'
            check(limits in t['text'], (what, t['text']))
            # the model reaches the limits, or the report says it stays
            # below them; above them only where the data sheet's own sum is
            paths = (('tPD1', tpd, x_pd1), ('tSU', tsu, x_su), ('tCOP', tco, x_cop))
            below = [f'{n} {m:.1f}' for n, m, x in paths if m < x]
            above = [(n, m, x) for n, m, x in paths if m > x]
            check(not below or 'add up to less: ' + ', '.join(below) in t['text'], (what, below, t['text']))
            check(above == ABOVE.get(what, []), (what, above))
            checks += 7

        # the grades whose model stays below the external tPD1
        check([(d[2], d[3]) for d in DEVICES if s(d[4], 'tIO', 'tUIM', 'tLAD', 'tCOMB', 'tOD') < d[5][0]]
              == [('ATF1504AS(L)', 25), ('ATF1508AS(L)', 20), ('ATF1508AS(L)', 25),
                  ('ATF1502ASV(L)', 15)], DEVICES)
        checks += 1

        # the ATF1504ASV data sheet gives no 5.0 V output delays
        t = tables(fitter.fit(BASIC, device='f1504ispplcc44', mode='extended',
                              extra='property atmel {tech = ATF1504ASV};\n'
                                    'property atmel {timing_vccio = 5.0};\n')[0])
        check('VCCIO 3.3 V (the data sheet gives no output delays for VCCIO 5.0 V)' in t['text'], t['text'])
        checks += 1

        # the legacy mode cannot tell ASV parts: AS, and the report says so
        t = tables(fitter.fit(BASIC, device='f1504ispplcc44')[0])
        check('Technology   : AS (5 V) assumed' in t['text'], t['text'])
        checks += 1

        checks += check_be(fitter)

        # no table for the ATF1508BE
        report, _ = fitter.fit(BASIC_BE, device='f1508isptqfp100', mode='extended',
                               extra='property atmel {tech = ATF1508BE};\n')
        text, _ = section(report)
        check('Timing data for ATF1508BE is not available yet.' in text, text)
        checks += 1

    print(f'PASS: {checks} path delay checks')


def be_fit(fitter, device, tech, grade=None, banks=('1.8', '1.8'), more='', timing=True):
    extra = f'property atmel {{tech = {tech}}};\n'
    extra += f'property atmel {{voltage_level_A = {banks[0]}}};\nproperty atmel {{voltage_level_B = {banks[1]}}};\n'
    if grade is not None:
        extra += f'property atmel {{tPD = {grade}}};\n'
    return fitter.fit(BASIC_T44, timing=timing, device=device, mode='extended', extra=extra + more)


def check_be(fitter):
    checks = 0
    # the external limits of each grade: tPD1 (y), tCOP (q), tSU (q),
    # tASU and tACOP (w, product-term clock)
    for device, tech, name, grade, p, vccio, (x_pd1, x_cop, x_su, x_asu, x_acop), below in BE_DEVICES:
        what = f'{name} -{grade}'
        t = tables(be_fit(fitter, device, tech, grade, (vccio, vccio))[0])
        text, out, reg = t['text'], t['outputs'], t['registers']
        check(f'Timing model : {name}, speed grade -{grade}\n' in text, (what, text))
        check('Technology   : BE (1.8 V core), from -tech\n' in text, (what, text))
        tpd = s(p, 'tIO', 'tUIM', 'tLAD', 'tCOMB', 'tOD')
        tco = s(p, 'tIN', 'tGLOB', 'tRD', 'tOD')
        tsu = s(p, 'tIO', 'tUIM', 'tLAD', 'tSU') - s(p, 'tIN', 'tGLOB')
        tasu = s(p, 'tIO', 'tUIM', 'tLAD', 'tSU') - s(p, 'tIO', 'tUIM', 'tIC')
        tacop = s(p, 'tIO', 'tUIM', 'tIC', 'tRD', 'tOD')
        check(near(out['y']['tPD'], tpd) and near(out['y2']['tPD'], tpd), (what, out))
        check(near(out['q']['tCO'], tco), (what, out['q']))
        check(near(reg['q']['tSU'], tsu), (what, reg['q']))
        check(near(reg['w']['tSU'], tasu) and reg['w']['kind'] == 'PT', (what, reg['w']))
        check(near(out['w']['tCO'], tacop), (what, out['w']))
        limits = (f'Data sheet limits (-{grade}): tPD1 {x_pd1:.1f}, tSU {x_su:.1f}, tH 0.0, '
                  f'tCOP {x_cop:.1f}, tASU {x_asu:.1f}, ')
        check(limits in text and 'fMAX' not in text.split(limits)[1].split('\n')[0], (what, text))
        # the model of the ATF1504BE reaches its limits exactly.  The
        # data sheets' sums start at a dedicated input (tIN).
        q = dict(p, tIO=p['tIN'])
        paths = (('tPD1', s(q, 'tIO', 'tUIM', 'tLAD', 'tCOMB', 'tOD'), x_pd1), ('tSU', s(q, 'tIO', 'tUIM', 'tLAD', 'tSU') - s(q, 'tIN', 'tGLOB'), x_su),
                 ('tCOP', tco, x_cop),
                 ('tASU', s(q, 'tIO', 'tUIM', 'tLAD', 'tSU') - s(q, 'tIO', 'tUIM', 'tIC'), x_asu),
                 ('tACOP', s(q, 'tIO', 'tUIM', 'tIC', 'tRD', 'tOD'), x_acop))
        check([n for n, m, x in paths if m < x - 0.05] == below, (what, paths))
        if below:
            line = text.split(f'internal parameters at VCCIO {vccio} V add up to less: ')[1].split(';')[0]
            check([w.split()[0] for w in line.split(', ')] == below, (what, line))
        else:
            check('add up to less' not in text, (what, text))
        checks += 9

    # each bank has its own I/O supply: y is in bank A, y2 in bank B
    p = BE1504_5
    for banks in (('3.3', '1.8'), ('1.5', '2.5')):
        t = tables(be_fit(fitter, 'f1504isptqfp44', 'ATF1504BE', banks=banks)[0])
        out = t['outputs']
        check(f'bank A VCCIO {banks[0]} V, bank B VCCIO {banks[1]} V' in t['text'], t['text'])
        for o, v in (('y', banks[0]), ('y2', banks[1])):
            check(near(out[o]['tPD'], s(p, 'tIO', 'tUIM', 'tLAD', 'tCOMB') + p['OD'][v]), (banks, out[o]))
        checks += 3

    # low drive (slow slew): tOD1 + tSSO and the low-drive tZX
    t = tables(be_fit(fitter, 'f1504isptqfp44', 'ATF1504BE', banks=('3.3', '3.3'),
                      more='property atmel {output_fast = off};\n')[0])
    z = t['outputs']['z']
    check(z['slew'] == 'slow' and near(z['tPD'], s(p, 'tIO', 'tUIM', 'tLAD', 'tCOMB', 'tOD', 'tSSO')), z)
    check(z['oe'] == 'global en' and near(z['tOE'], s(p, 'tIO', 'tUIM', 'tGLOB', 'tZXL')), z)
    checks += 2

    # Schmitt trigger: tSCH on the input buffer; SSTL input: the SSTL adder
    t = tables(be_fit(fitter, 'f1504isptqfp44', 'ATF1504BE', banks=('3.3', '3.3'),
                      more='property atmel {schmitt_trigger = a};\n')[0])
    y = t['outputs']['y']
    check(y['pd_from'] == 'a' and near(y['tPD'], s(p, 'tIO', 'tSCH', 'tUIM', 'tLAD', 'tCOMB', 'tOD')), y)
    t = tables(be_fit(fitter, 'f1504isptqfp44', 'ATF1504BE', banks=('3.3', '3.3'),
                      more='property atmel {SSTL_input = b};\n')[0])
    y = t['outputs']['y']
    check(y['pd_from'] == 'b' and near(y['tPD'], s(p, 'tIO', 'tIAD', 'tUIM', 'tLAD', 'tCOMB', 'tOD')), y)
    checks += 2

    # ATF1502BE: high drive at 3.3 V is not in the data sheet; the 1.8 V
    # delay stands in, marked "~".  Low drive at 1.8 V: tOD3 + tSSO, at
    # 3.3 V tOD3.
    p = BE1502_5
    t = tables(be_fit(fitter, 'f1502isptqfp44', 'ATF1502BE', banks=('1.8', '3.3'),
                      more='property atmel {output_fast = y, y2};\n')[0])
    out = t['outputs']
    check(near(out['y']['tPD'], s(p, 'tIO', 'tUIM', 'tLAD', 'tCOMB', 'tOD')) and not out['y']['tPD'].endswith('~'),
          out['y'])
    check(out['y2']['tPD'].endswith('~') and near(out['y2']['tPD'], s(p, 'tIO', 'tUIM', 'tLAD', 'tCOMB', 'tOD')),
          out['y2'])
    check('~ : the path ends at or passes through a pad in a bank' in t['text']
          and 'n/a: not in the data sheet; the VCCIO 1.8 V delay is used (marked ~)' in t['text'], t['text'])
    check(out['q']['slew'] == 'slow' and near(out['q']['tCO'], s(p, 'tIN', 'tGLOB', 'tRD', 'tOD3', 'tSSO')),
          out['q'])
    t = tables(be_fit(fitter, 'f1502isptqfp44', 'ATF1502BE', banks=('3.3', '3.3'),
                      more='property atmel {output_fast = off};\n')[0])
    check(near(t['outputs']['q']['tCO'], s(p, 'tIN', 'tGLOB', 'tRD', 'tOD3_33')) and '~ :' not in t['text'],
          t['outputs']['q'])
    checks += 5

    # timing_vccio does not apply to the BE parts
    t = tables(be_fit(fitter, 'f1504isptqfp44', 'ATF1504BE', more='property atmel {timing_vccio = 3.3};\n')[0])
    check('timing_vccio does not apply: the bank voltages are the I/O supplies' in t['text'], t['text'])
    checks += 1

    # the JEDEC file and the rest of the report do not change
    plain, plain_jed = be_fit(fitter, 'f1504isptqfp44', 'ATF1504BE', timing=False)
    timed, timed_jed = be_fit(fitter, 'f1504isptqfp44', 'ATF1504BE')
    _, rest = section(timed)
    strip = lambda r: [l for l in r.splitlines() if 'completed in' not in l]
    check(plain_jed == timed_jed and strip(rest) == strip(plain), 'BE: the JEDEC file or the report changed')
    checks += 1
    return checks


if __name__ == '__main__':
    main()
