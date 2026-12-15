#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""cupl -j fits MAX 7000S designs with max7fit, and they do what the same
designs do on the ATF150x.

The designs of tests/xc95fit (fit_count, fit_bidir, fit_wide, fit_gsrgts,
fit_xc95: T flip-flop counters with enable and reset, a buried counter,
an active-low output, a bidirectional pin read back, clock enable,
preset, both clock edges, one input as reset, preset and output enable
in both polarities, wide sums that need the terms of neighbouring cells)
are compiled for an EPM7032S, EPM7064S and EPM7128S. max7fit places the
pins; the same design, with the pins max7fit chose, is then fitted for
the ATF150x of the same package, which has the same pins, and
jedcompare --registers proves the POF and the ATF150x fuse map
equivalent from power-up.

A design with its pins given: the clock on GCLK1, an active-low clear on
GCLRn, an output enable on OE1, a register on the falling clock edge
(the second global clock as GCLK1 inverted), a T flip-flop with a
product-term clock and a sum of more than five terms, which takes the
terms of the cell below it, and logic that reads a combinational output with an
enable by its bare name, which is its pin as on the ATF150x (while the
output is disabled, the level driven from outside). The fit report names
the global resources, and the POF is again proven equivalent to the
ATF150x fit.

Shared expanders: two buried nodes, each the complement of one product
term, that several sums read take no cell of their own but row 0 of a
cell of their LAB; a sum that reads one of them itself (not its
complement) takes its literals. The fit report names them and the sums
that go through them, jedsim decodes them back (!EXPn), and the POF is
proven equivalent to the ATF150x fit. A register with a clock enable of
one product term keeps it on its cell's term. An output on the first cell
of a LAB, which no cell can lend terms to, keeps four of its eight terms
and takes the rest from one more cell.

max7fit refuses a pin of the JTAG port while the port is on, and takes
it with PROPERTY ALTERA { jtag = off; }; a design larger than the part
does not fit (cupl reports it); a register on a pin declared active low
powers up low at the pin, with a warning, and on an AE part high, as it
should. A register with a
product-term clock and a preset, which no cell setting takes, holds its
complement with a clear, and starts at 1, also with a warning. An output named in
PROPERTY ALTERA { open_drain = ... } leaves its pin to the circuit while
it is high (jedsim), and the speed grade of max7fit -p is the one the
POF names.

The PLA of each design of tests/xc95fit, fitted again for an EPM7032AE,
EPM7064AE and EPM7064B in the package of the S part (max7fit -p), is
also proven equivalent to the ATF150x fit with the pins chosen there.

Usage: max7fit.py <bindir>
"""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PARTS = [('epm7032splcc44', 'f1502plcc44'), ('epm7064stqfp100', 'f1504tqfp100'),
         ('epm7128splcc84', 'f1508plcc84')]
DESIGNS = ['fit_count', 'fit_bidir', 'fit_wide', 'fit_gsrgts', 'fit_xc95']
# AE and B parts with the pins of an S part above: S part, part, ATF150x
ALT = [('epm7032splcc44', 'epm7032aeplcc44', 'f1502plcc44'),
       ('epm7064stqfp100', 'epm7064aetqfp100', 'f1504tqfp100'),
       ('epm7064stqfp100', 'epm7064btqfp100', 'f1504tqfp100')]

checks = 0


def run(bindir, args, cwd, code=0):
    p = subprocess.run([str(bindir / args[0]), *map(str, args[1:])], cwd=cwd,
                       capture_output=True, text=True, timeout=600)
    out = p.stdout + p.stderr
    if code is not None:
        assert p.returncode == code, (args, p.returncode, out)
    return out


def device(text, name):
    return re.sub(r'(?im)^\s*Device\s+[^;]*;', f'Device {name};', text)


def names(body):
    """the names of a pin list: 'a, [b0..3], !c'"""
    out = []
    for n in re.sub(r'[\[\]]', '', body).split(','):
        n = n.strip()
        r = re.fullmatch(r'(!?)([A-Za-z_]+)(\d+)\.\.(\d+)', n)
        if r:
            out += [f'{r.group(1)}{r.group(2)}{k}' for k in range(int(r.group(3)), int(r.group(4)) + 1)]
        elif n:
            out.append(n)
    return out


def report_pins(fit):
    pins = {}
    for line in fit.splitlines():
        m = re.match(r'(\S+)\s+(\d+)\s+(LC\d+|input)', line)
        if m:
            pins[m.group(1)] = int(m.group(2))
    return pins


def lock(text, pins):
    def one(m):
        out = []
        for n in names(m.group(1)):
            bare = n.lstrip('!')
            out.append(f'pin {pins[bare]} = {n};' if bare in pins else f'pin = {n};')
        return ' '.join(out)
    return re.sub(r'(?im)^\s*pin\s*=\s*([^;]*);', one, text)


def again(bindir, work, name, epm, alt, atf, text):
    """fit the PLA cupl wrote for epm with max7fit -p alt, the AE or B
    part in the same package, and prove it equivalent to the ATF150x fit
    with the pins max7fit chose"""
    global checks
    mw, aw = work / f'{name}-{epm}', work / f'{name}-{alt}'
    aw.mkdir()
    run(bindir, ['max7fit', f'{name}.pla', '-p', alt, '-o', aw / f'{name}.pof'], mw)
    fit = (aw / f'{name}.fit').read_text()
    assert alt.upper()[:9] in fit.upper(), fit
    (aw / f'{name}.pld').write_text(device(lock(text, report_pins(fit)), atf))
    run(bindir, ['cupl', '-jx', f'{name}.pld'], aw)
    out = run(bindir, ['jedcompare', '--registers', aw / f'{name}.pof', aw / f'{name}.jed'], work)
    assert 'Equivalent from power-up' in out, (name, alt, out)
    checks += 1
    return fit


def prove(bindir, work, name, text, epm, atf):
    """fit text for epm with max7fit and for atf with the same pins, and
    prove the two equivalent"""
    global checks
    mw, aw = work / f'{name}-{epm}', work / f'{name}-{atf}'
    mw.mkdir()
    aw.mkdir()
    (mw / f'{name}.pld').write_text(device(text, epm))
    run(bindir, ['cupl', '-jx', f'{name}.pld'], mw)
    fit = (mw / f'{name}.fit').read_text()
    assert (mw / f'{name}.pof').exists(), fit
    logic = re.search(r'Logic: (\d+) macrocells, (\d+) registers, (\d+) product terms', fit)
    assert logic, fit
    (aw / f'{name}.pld').write_text(device(lock(text, report_pins(fit)), atf))
    run(bindir, ['cupl', '-jx', f'{name}.pld'], aw)
    out = run(bindir, ['jedcompare', '--registers', mw / f'{name}.pof', aw / f'{name}.jed'], work)
    assert 'Equivalent from power-up' in out, (name, epm, out)
    checks += 1
    return fit, out


LOCKED = """Name locked; Partno none; Date 12/15/26; Revision 01; Designer LinCUPL; Company LinCUPL;
Assembly none; Location none;
Device epm7128splcc84;
/* The clock on GCLK1, a clear on GCLRn, an enable on OE1 */
pin 83 = clk;
pin 1 = !clr;
pin 84 = en;
pin [4, 5, 6, 8] = [a0..3];
pin [9, 10, 11, 12] = [q0..3];
pin 15 = n;
pin 16 = w;
pin 17 = y;
pin 18 = t;
pin 20 = z;
pin 21 = v;
[q0..3].d = [a0..3];
[q0..3].ck = clk;
[q0..3].ar = clr;
[q0..3].oe = en;
n.d = a0 & a1;
n.ck = !clk;
y = a0 & a1 & a2 & a3 # !a0 & !a1 & !a2 & !a3;
w = a0 & !a1 & a2 # a1 & !a2 & a3 # !a0 & a1 & !a3 # a0 & a3 & !a2 # !a1 & !a2 & !a3 & a0
  # q0 & q1 & !q2 # !q0 & q2 & q3 # q1 & !q3 & a2 # !q1 & q3 & !a2 # q0 & !q1 & a1 & a3
  # !q0 & !q2 & !a1 & !a3;
t.t = a0 & a2;
t.ck = a1 & a3;
z = a0 # a1;
z.oe = !a3;
v = z & a2;
"""

EXPANDERS = """Name expanders; Partno none; Date 12/15/26; Revision 01; Designer LinCUPL; Company LinCUPL;
Assembly none; Location none;
Device epm7032splcc44;
pin 43 = clk;
pin = [a, b, c, d, f, g, h];
pin = [y0..4];
pin = q;
pinnode = [e0, e1];
/* two terms that several sums read in their complement */
!e0 = a & b & c;
!e1 = d & !f & g;
y0 = e0 & d & f # a & d & !g # b & f & h # c & !d & g # !a & !b & h;
y1 = e0 & e1 & h # a & !f & g # !b & d & h # c & f & !h # !c & !d & !g;
y2 = e1 & a & !h # e0 & g & !a # b & c & !d # !f & !g & h # a & b & f;
y3 = e0 & e1 # a & b & d & h # !a & f & g;
/* the term itself */
y4 = !e0 & h # !e1 & a;
/* a clock enable of one product term */
q.d = d $ f;
q.ck = clk;
q.ce = a & !h;
"""


TIMED_GLOBAL = """Name timed;
Device epm7032splcc44;
pin = clk; pin = [a, b, en]; pin = [y, q0, q1];
y = a & !b;
q0.t = en;
q1.t = en & q0;
[q0..1].ck = clk;
"""

TIMED_ARRAY = """Name timed;
Device epm7032splcc44;
pin = [c1, c2, d]; pin = q;
q.d = d;
q.ck = c1 & c2;
"""

# tPD1, tSU, tCO1, fCNT, tASU, tACO1 of the MAX 7000 data sheet (version 6.6)
DATASHEET = {
    'epm7032splcc44': {'-5': (5.0, 2.9, 3.2, 175.4, 0.7, 5.4), '-6': (6.0, 4.0, 3.5, 142.9, 0.9, 6.6),
                       '-7': (7.5, 5.0, 4.3, 116.3, 1.1, 8.2), '-10': (10.0, 7.0, 5.0, 100.0, 2.0, 10.0)},
    'epm7064splcc84': {'-5': (5.0, 2.9, 3.2, 175.4, 0.7, 5.4), '-6': (6.0, 3.6, 4.0, 140.8, 0.9, 6.7),
                       '-7': (7.5, 6.0, 4.5, 125.0, 3.0, 7.5), '-10': (10.0, 7.0, 5.0, 100.0, 2.0, 10.0)},
    'epm7128splcc84': {'-6': (6.0, 3.4, 4.0, 147.1, 0.9, 6.5), '-7': (7.5, 6.0, 4.5, 125.0, 3.0, 7.5),
                       '-10': (10.0, 7.0, 5.0, 100.0, 2.0, 10.0), '-15': (15.0, 11.0, 8.0, 76.9, 4.0, 15.0)},
}


def timing_table(fit):
    """the external parameters per speed grade of a fit report: tPD, tSU, tCO, fMAX"""
    table = {}
    for m in re.finditer(r'(?m)^(-\d+)\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S+)$', fit):
        table[m.group(1)] = tuple(None if v == '-' else float(v) for v in m.groups()[1:])
    return table


def main():
    global checks
    bindir = Path(sys.argv[1]).resolve()
    for tool in ('cupl', 'max7fit', 'jedcompare', 'fit1502', 'fit1504', 'fit1508'):
        if not (bindir / tool).exists() and not (bindir / (tool + '.exe')).exists():
            print(f'SKIP: {tool} is not built')
            return 77
    with tempfile.TemporaryDirectory(prefix='max7fit-') as temp:
        work = Path(temp)
        for name in DESIGNS:
            text = (ROOT / 'tests/xc95fit' / f'{name}.pld').read_text()
            for epm, atf in PARTS:
                prove(bindir, work, name, text, epm, atf)
        print(f'{len(DESIGNS)} designs on {len(PARTS)} parts proven equal to the ATF150x fits')
        for name in DESIGNS:
            text = (ROOT / 'tests/xc95fit' / f'{name}.pld').read_text()
            for epm, alt, atf in ALT:
                again(bindir, work, name, epm, alt, atf, text)
        print(f'{len(DESIGNS)} designs on {len(ALT)} AE and B parts proven equal to the ATF150x fits')

        fit, out = prove(bindir, work, 'locked', LOCKED, 'epm7128splcc84', 'f1508plcc84')
        assert 'GCLK1 used, second clock GCLK1 inverted' in fit, fit
        assert 'Global clear         used' in fit, fit
        assert 'Global enables       2/6' in fit, fit
        w = re.search(r'(?m)^w\s+16\s+LC(\d+)\s+\w+, terms of LC(\d+)\.\.LC(\d+)', fit)
        assert w and int(w.group(3)) == int(w.group(1)) - 1, fit
        t = re.search(r'(?m)^t\s+18\s+LC\d+\s+([0-9a-f]{4})', fit)
        assert t and int(t.group(1), 16) & 0x120 == 0x120, fit     # T flip-flop, term clock
        checks += 4

        # shared expanders, decoded back and proven equivalent
        fit, out = prove(bindir, work, 'expanders', EXPANDERS, 'epm7032splcc44', 'f1502plcc44')
        assert re.search(r'(?m)^Shared expanders\s+2 ', fit), fit
        for e in ('e0', 'e1'):
            assert re.search(rf'(?m)^{e}\s+-\s+shared expander in LAB A$', fit), fit
        assert re.search(r'(?m)^y1\s+\d+\s+LC\d+\s+\w+, through a shared expander$', fit), fit
        assert re.search(r'(?m)^y4\s+\d+\s+LC\d+\s+\w+$', fit), fit       # the literals of the term
        assert 'Logic: 6 macrocells, 1 registers' in fit, fit
        ew = work / 'expanders-epm7032splcc44'
        eq = run(bindir, ['jedsim', '--equations', 'expanders.pof'], ew)
        exps = re.findall(r'(?m)^!(EXP\d+)\s+=>', eq)
        assert len(exps) == 2 and all(re.search(rf'(?m)^\s+(# )?{x} & ', eq) for x in exps), eq
        assert re.search(r'(?m)^\w+\.ce\s+=>', eq), eq
        q = re.search(r'(?m)^q\s+\d+\s+LC\d+\s+([0-9a-f]{4})', fit)
        assert q and int(q.group(1), 16) & 0x28 == 0x08, fit      # global clock, enable term
        checks += 5

        # the first cell of a LAB keeps four terms of eight
        sw = work / 'split'
        sw.mkdir()
        (sw / 'sp.pld').write_text('Name sp; Device epm7032splcc44;\npin 4 = y; pin = [a0..7];\n'
                                   'y = a0 & a1 # a2 & a3 # a4 & a5 # a6 & a7 # a0 & a2 & a4 # a1 & a3 & a5\n'
                                   '  # a2 & a5 & a7 # a0 & a6 & !a3;\n')
        run(bindir, ['cupl', '-jx', 'sp.pld'], sw)
        fit = (sw / 'sp.fit').read_text()
        assert 'Logic: 2 macrocells, 0 registers, 9 product terms' in fit, fit
        assert re.search(r'(?m)^y\s+4\s+LC1\s+\w+$', fit) and re.search(r'(?m)^y\$sum\s+-\s+LC\d+\s+\w+$', fit), fit
        checks += 1

        # JTAG pins: TDI of the PLCC84 is pin 14
        jw = work / 'jtag'
        jw.mkdir()
        text = LOCKED.replace('pin 15 = n;', 'pin 14 = n;')
        (jw / 'jtag.pld').write_text(text)
        out = run(bindir, ['cupl', '-jx', 'jtag.pld'], jw, code=None)
        assert not (jw / 'jtag.pof').exists() and 'JTAG port' in out, out
        (jw / 'jtag.pld').write_text(text.replace('/* The clock', 'PROPERTY ALTERA { jtag = off; };\n/* The clock'))
        run(bindir, ['cupl', '-jx', 'jtag.pld'], jw)
        assert 'JTAG port off' in (jw / 'jtag.fit').read_text()
        out = run(bindir, ['jedsim', '--equations', 'jtag.pof'], jw)
        assert re.search(r'(?m)^\s+14\s+P14\s+output', out), out
        checks += 2

        # a design larger than the part
        bw = work / 'big'
        bw.mkdir()
        rows = ['Name big; Device epm7032splcc44;', 'pin = clk;', 'pin = [a0..7];', 'pin = [y0..9];']
        rows += [f'pinnode = r{k};' for k in range(30)]
        for k in range(30):
            rows.append(f'r{k}.d = a{k % 8} $ a{(k + 1) % 8} $ a{(k + 2) % 8} $ r{(k + 1) % 30};')
            rows.append(f'r{k}.ck = clk;')
        for k in range(10):
            rows.append(f'y{k} = r{k} & r{k + 10} # r{k + 20} & a{k % 8};')
        (bw / 'big.pld').write_text('\n'.join(rows) + '\n')
        out = run(bindir, ['cupl', '-jx', 'big.pld'], bw, code=None)
        assert not (bw / 'big.pof').exists() and 'does not fit' in out, out
        checks += 1

        # a register on an active-low pin
        aw = work / 'low'
        aw.mkdir()
        (aw / 'low.pld').write_text('Name low; Device epm7032splcc44;\npin 43 = clk; pin 4 = a;\n'
                                    'pin 5 = !q;\nq.d = a;\nq.ck = clk;\n')
        out = run(bindir, ['cupl', '-jx', 'low.pld'], aw)
        assert 'warning: q powers up at 1, not 0' in out, out
        assert 'Power-up at 1, not 0 q' in (aw / 'low.fit').read_text()
        # an AE register powers up high instead
        out = run(bindir, ['max7fit', 'low.pla', '-p', 'epm7032aeplcc44', '-o', 'ae.pof'], aw)
        assert 'powers up' not in out, out
        out = run(bindir, ['jedsim', '-e', 'set P43=0 P4=0;step;set P43=1;step', 'ae.pof'], aw)
        assert re.search(r'#1 .*out: P5=H', out), out
        checks += 2
        # a register with a term clock and a preset holds its complement
        # with a clear, and so starts at 1
        uw = work / 'unfold'
        uw.mkdir()
        (uw / 'uf.pld').write_text('Name uf; Device epm7032splcc44;\n'
                                   'pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = d; pin 9 = q;\n'
                                   'q.d = a;\nq.ck = b & c;\nq.ap = d;\n')
        out = run(bindir, ['cupl', '-jx', 'uf.pld'], uw)
        assert 'warning: q powers up at 1, not 0' in out, out
        fit = (uw / 'uf.fit').read_text()
        assert re.search(r'(?m)^q\$reg\s+-\s+LC\d+', fit), fit
        out = run(bindir, ['jedsim', '-e', 'set P8=1;step;set P8=0 P4=0 P5=1 P6=1;step', 'uf.pof'], uw)
        assert re.search(r'#1 .*out: P9=H', out) and re.search(r'#2 .*out: P9=L', out), out
        checks += 1

        # an open-drain output leaves its pin to the circuit while it is high
        ow = work / 'drain'
        ow.mkdir()
        (ow / 'od.pld').write_text('Name od; Device epm7032splcc44;\nPROPERTY ALTERA { open_drain = y; };\n'
                                   'pin 4 = a; pin 5 = y; pin 6 = z;\ny = a;\nz = a;\n')
        run(bindir, ['cupl', '-jx', 'od.pld'], ow)
        out = run(bindir, ['jedsim', '-e', 'set P4=1;step;set P4=0;step', 'od.pof'], ow)
        assert 'out: P5=Z P6=H' in out and 'out: P5=L P6=L' in out, out
        checks += 1

        # the speed grade of -p goes into the POF
        run(bindir, ['max7fit', 'od.pla', '-p', 'EPM7032SLC44-6', '-o', 'grade.pof'], ow)
        assert b'EPM7032SLC44-6\0' in (ow / 'grade.pof').read_bytes()
        checks += 1

        # the timing model gives the external parameters of the data sheet
        for part, grades in DATASHEET.items():
            for clocking, text in (('global', TIMED_GLOBAL), ('array', TIMED_ARRAY)):
                tw = work / f'timed-{clocking}-{part}'
                tw.mkdir()
                (tw / 't.pld').write_text(device(text, part))
                run(bindir, ['cupl', '-jx', 't.pld'], tw)
                table = timing_table((tw / 't.fit').read_text())
                assert sorted(table) == sorted(grades), (part, table)
                for grade, (tpd, tsu, tco, fcnt, tasu, taco) in grades.items():
                    want = (tpd, tsu, tco, fcnt) if clocking == 'global' else (None, tasu, taco, None)
                    assert table[grade] == want, (part, clocking, grade, table[grade], want)
                    checks += 1
        # a sum through a shared expander takes tSEXP more (the EPM7032S-10: 5.0 ns)
        fit = (work / 'expanders-epm7032splcc44' / 'expanders.fit').read_text()
        assert timing_table(fit)['-10'][0] == 15.0, fit
        assert re.search(r'(?m)^Timing .* at speed grade -10, the slowest', fit), fit
        # the speed grade of -p; a slow slew rate takes tOD3 (5.5 ns) for tOD1 (1.5 ns)
        tw = work / 'timed-global-epm7032splcc44'
        run(bindir, ['max7fit', 't.pla', '-p', 'EPM7032SLC44-7', '-o', 'g7.pof'], tw)
        assert re.search(r'(?m)^Timing .* at speed grade -7$', (tw / 'g7.fit').read_text())
        run(bindir, ['max7fit', 't.pla', '-slew', 'slow', '-o', 'slow.pof'], tw)
        assert timing_table((tw / 'slow.fit').read_text())['-10'][0] == 14.0
        checks += 3
    print(f'PASS: {checks} max7fit checks')
    return 0


if __name__ == '__main__':
    sys.exit(main())
