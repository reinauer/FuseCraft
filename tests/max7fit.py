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
complement with a clear, and starts at 1, also with a warning. A buried
register that a pin reads inverted is not taken over by that pin as its
complement, which would power up high: on S parts it powers up low, and
the pin high, as on the ATF150x. An output named in
PROPERTY ALTERA { open_drain = ... } leaves its pin to the circuit while
it is high (jedsim), and the speed grade of max7fit -p is the one the
POF names. On the EPM7512AE TQFP144 it refuses a pin of the JTAG port.
Cells at low power (PROPERTY ALTERA { mc_power = on; }) add the
low-power adder tLPA of the data sheet to the timing.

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
# Parts of 160 and 256 cells whose package bonds its I/O pins where the
# EPM7128S and the ATF1508AS of the same package have theirs: the part
# compiled for, the part, the ATF1508AS
LARGE = [('epm7128splcc84', 'epm7160splcc84', 'f1508plcc84'),
         ('epm7128stqfp100', 'epm7160stqfp100', 'f1508tqfp100'),
         ('epm7128stqfp100', 'epm7256aetqfp100', 'f1508tqfp100'),
         ('epm7128stqfp100', 'epm7256btqfp100', 'f1508tqfp100')]
# Parts of 192 and 256 cells with no such twin: max7fit reads the POF back
OTHER = ['EPM7192SQC160-7', 'EPM7256SQC208-7', 'EPM7256SRC208-10', 'EPM7256AEQC208-5', 'EPM7256AEFC256-5',
         'EPM7256AETC144-5', 'EPM7256BFC256-5', 'EPM7256BTC144-5']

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
    return re.sub(r'(?im)^\s*pin\s*=\s*([^;]*);', lambda m: one(m).replace('; pin', ';\npin'), text)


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


def large(bindir, work, name, epm, part, atf, text):
    """fit text for epm with cupl, the PLA again for part (a larger die in
    the same package) with max7fit -p, and prove it equivalent to the
    ATF1508AS fit with the pins max7fit chose"""
    global checks
    cw, mw, aw = work / f'{name}-{epm}-pla', work / f'{name}-{part}', work / f'{name}-{part}-{atf}'
    for w in (cw, mw, aw):
        w.mkdir(exist_ok=True)
    if not (cw / f'{name}.pla').exists():
        (cw / f'{name}.pld').write_text(device(text, epm))
        run(bindir, ['cupl', '-jx', f'{name}.pld'], cw, code=None)
    run(bindir, ['max7fit', cw / f'{name}.pla', '-p', part, '-o', mw / f'{name}.pof'], mw)
    fit = (mw / f'{name}.fit').read_text()
    assert part.upper()[:10] in fit.upper(), fit
    (aw / f'{name}.pld').write_text(device(lock(text, report_pins(fit)), atf))
    run(bindir, ['cupl', '-jx', f'{name}.pld'], aw)
    out = run(bindir, ['jedcompare', '--registers', mw / f'{name}.pof', aw / f'{name}.jed'], work)
    assert 'Equivalent from power-up' in out, (name, part, out)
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


LOCKED = """Name locked; Partno none; Date 12/15/26; Revision 01; Designer FuseCraft; Company FuseCraft;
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

EXPANDERS = """Name expanders; Partno none; Date 12/15/26; Revision 01; Designer FuseCraft; Company FuseCraft;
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


# 48 registers in a ring, each also reading the register 16 places on:
# spread over all LABs of the larger dies, whose LABs read many of their
# signals through the lines of their partner LAB
SPREAD = '\n'.join(
    ['Name spread; Partno none; Date 12/15/26; Revision 01; Designer FuseCraft; Company FuseCraft;',
     'Assembly none; Location none;', 'Device epm7128stqfp100;', 'pin = clk;', 'pin = !clr;',
     'pin = [a0..7];', 'pin = [q0..47];'] +
    [f'q{i}.d = q{(i + 47) % 48} $ (a{i % 8} & q{(i + 16) % 48});' for i in range(48)] +
    ['[q0..47].ck = clk;', '[q0..47].ar = clr;']) + '\n'

# Registers with a product-term clock, clear and preset (never active
# together, which jedcompare cannot compare): a D register takes the
# setting of MAX+PLUS II's fits (123e, its data rows 0 and 1, the second
# through the XOR input), a wider sum the terms of the cell below, and a
# T register 113d
TERMCLK = """Name termclk; Partno none; Date 12/15/26; Revision 01; Designer FuseCraft; Company FuseCraft;
Assembly none; Location none;
Device epm7032splcc44;
pin = [a, b, c, d, e, k];
pin = [y, z, w];
y.d = a & b # c & !d # !a & e;
y.ck = k & e;
y.ar = a & c & d;
y.ap = !a & b & e;
z.d = a & !b;
z.ck = k & !e;
z.ar = c & d;
z.ap = b & !c;
w.t = a & b # c & !d;
w.ck = k & d;
w.ar = a & !b;
w.ap = !a & c & e;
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
    # fitted again with -p from the PLA of the EPM7128S
    'epm7160splcc84': {'-6': (6.0, 3.4, 3.9, 149.3, 0.9, 6.4), '-7': (7.5, 4.2, 4.8, 122.0, 1.1, 7.9),
                       '-10': (10.0, 7.0, 5.0, 100.0, 2.0, 10.0), '-15': (15.0, 11.0, 8.0, 76.9, 4.0, 15.0)},
    'epm7192spqfp160': {'-7': (7.5, 4.1, 4.7, 125.0, 1.0, 7.8), '-10': (10.0, 7.0, 5.0, 100.0, 2.0, 10.0),
                        '-15': (15.0, 11.0, 8.0, 76.9, 4.0, 15.0)},
    'epm7256srqfp208': {'-7': (7.5, 3.9, 4.7, 128.2, 0.8, 7.8), '-10': (10.0, 7.0, 5.0, 100.0, 2.0, 10.0),
                        '-15': (15.0, 11.0, 8.0, 76.9, 4.0, 15.0)},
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

        # the dies of 160, 192 and 256 cells
        for name in DESIGNS + ['spread']:
            text = SPREAD if name == 'spread' else (ROOT / 'tests/xc95fit' / f'{name}.pld').read_text()
            for epm, part, atf in LARGE:
                fit = large(bindir, work, name, epm, part, atf, text)
                if name == 'spread':
                    labs = re.findall(r'(?m)^[A-P]\s+(\d+)\s+\d+/36', fit)
                    assert len(labs) == int(part[4:7]) // 16 and sum(n != '0' for n in labs) >= 5, fit
                    checks += 1
        print(f'{len(DESIGNS) + 1} designs on {len(LARGE)} parts of 160 and 256 cells proven equal to the '
              'ATF1508AS fits')
        sw = work / 'spread-epm7128stqfp100-pla'
        for part in OTHER:
            out = run(bindir, ['max7fit', 'spread.pla', '-p', part, '-o', f'{part}.pof'], sw)
            assert f'{part}, 48/{part[4:7]} logic cells' in out, out
            assert part.encode() + b'\0' in (sw / f'{part}.pof').read_bytes()
            checks += 1
        # the user code: 4 hex digits on S, 8 on AE and B, in the last
        # device bits (jedsim reads it back)
        for part, code, read in (('EPM7128STC100-10', 'A5C3', '0xA5C3'), ('EPM7256AETC144-5', '1234', '0x00001234'),
                                 ('EPM7256BTC144-5', '12345678', '0x12345678')):
            run(bindir, ['max7fit', 'spread.pla', '-p', part, '-usercode', code, '-o', 'code.pof'], sw)
            out = run(bindir, ['jedsim', '--options', 'code.pof'], sw)
            assert f'user-code {read}\n' in out, out
            assert f', user code {read[2:]}\n' in (sw / 'code.fit').read_text()
            checks += 1
        out = run(bindir, ['max7fit', 'spread.pla', '-usercode', '12345', '-o', 'code.pof'], sw, code=2)
        assert 'usercode must be 1 to 4 hex digits' in out, out
        # a pin that the EPM7128SLC84 bonds and the EPM7160SLC84 does not
        pla = (work / 'fit_count-epm7128splcc84' / 'fit_count.pla').read_text()
        (work / 'p6.pla').write_text(re.sub(r'(#\$ PINS +\d+ \w+\+):\d+', r'\1:6', pla, count=1))
        out = run(bindir, ['max7fit', 'p6.pla', '-p', 'epm7160splcc84'], work, code=1)
        assert 'pin 6 is not an' in out and not (work / 'p6.pof').exists(), out
        checks += 1

        # a product-term clock with clear and preset
        for epm, atf, alt in (('epm7032splcc44', 'f1502plcc44', 'epm7032aeplcc44'),
                              ('epm7128splcc84', 'f1508plcc84', None)):
            fit, out = prove(bindir, work, 'termclk', TERMCLK, epm, atf)
            assert re.search(r'(?m)^z\s+\d+\s+LC\d+\s+123e$', fit), fit
            assert re.search(r'(?m)^y\s+\d+\s+LC\d+\s+123e, terms of', fit), fit
            assert re.search(r'(?m)^w\s+\d+\s+LC\d+\s+113d, terms of', fit), fit
            checks += 1
            if alt:
                again(bindir, work, 'termclk', epm, alt, atf, TERMCLK)
                again(bindir, work, 'termclk', epm, 'epm7032btqfp44', 'f1502tqfp44', TERMCLK)
        # a register with a preset that has to start at 1 on S (a cleared
        # register on a pin declared active low) holds its complement with
        # a clear, which starts right, though 123e would take it
        nq = ('Name nq;\nDevice epm7032splcc44;\npin 1 = nclr;\npin = [a, b, c];\npin = !y;\n'
              'y.d = a;\ny.ck = b & c;\ny.ar = !nclr;\n')
        fit, out = prove(bindir, work, 'nq', nq, 'epm7032splcc44', 'f1502plcc44')
        assert 'powers up' not in out and re.search(r'(?m)^y\$reg\s+-\s+LC\d+', fit), fit
        checks += 1
        # a buried register that one pin reads inverted (n, the first)
        # and one as it is: n does not take it over as its complement,
        # which would start at 1 where S registers start at 0, but q does;
        # read by n alone, it keeps a cell of its own
        for name, more in (('both', 'q = r;\n'), ('alone', '')):
            text = (f'Name {name};\nDevice epm7032splcc44;\npin 43 = clk;\npin = [a, b];\npin = [n, q];\n'
                    f'pinnode = r;\nr.d = a & !r # b & r;\nr.ck = clk;\nn = !r;\n{more}')
            if not more:
                text = text.replace('pin = [n, q];', 'pin = n;')
            fit, out = prove(bindir, work, name, text, 'epm7032splcc44', 'f1502plcc44')
            assert 'Power-up at 1' not in fit and 'Logic: 2 macrocells, 1 registers' in fit, fit
            assert bool(re.search(r'(?m)^r\s+-\s+LC\d+', fit)) != bool(more), fit
            pof = work / f'{name}-epm7032splcc44' / f'{name}.pof'
            pin = report_pins(fit)['n']
            out = run(bindir, ['jedsim', '-e', 'step', pof], work)
            assert re.search(rf'#1 .*out: .*P{pin}=H', out), out
            checks += 1
        # the cell that lends y its third term is one more cell: with 30
        # other registers the EPM7032S is full, with 31 the design does
        # not fit
        for n, fits in ((30, True), (31, False)):
            tw = work / f'termclk-full{n}'
            tw.mkdir()
            ring = '\n'.join(f'q{i}.d = q{(i + n - 1) % n} $ (a & q{(i + 3) % n});' for i in range(n))
            (tw / 'f.pld').write_text(f"""Name full; Device epm7032splcc44;
pin = [a, b, c, d, e, k]; pin = [y, o];
pinnode = [q0..{n - 1}];
y.d = a & b # c & !d # !a & e;
y.ck = k & e;
y.ar = a & c & d;
y.ap = !a & b & e;
{ring}
[q0..{n - 1}].ck = k;
o = q0;
""")
            out = run(bindir, ['cupl', '-jx', 'f.pld'], tw, code=None)
            if fits:
                fit = (tw / 'f.fit').read_text()
                assert '32/32 logic cells' in out and re.search(r'(?m)^y\s+\d+\s+LC\d+\s+123e, terms', fit), out
            else:
                assert not (tw / 'f.pof').exists() and 'does not fit the EPM7032SLC44' in out, out
            checks += 1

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
        # the 512-cell die is fitted (tests/max7fit_512.py), but pin 4 of
        # its TQFP144 is TDI
        out = run(bindir, ['max7fit', 'low.pla', '-p', 'epm7512aetqfp144'], aw, code=1)
        assert 'a: pin 4 belongs to the JTAG port' in out, out
        checks += 1
        # a register with a term clock and a preset takes 123b and starts
        # at 0 (before that setting was known it held its complement with
        # a clear, and so started at 1)
        uw = work / 'unfold'
        uw.mkdir()
        (uw / 'uf.pld').write_text('Name uf; Device epm7032splcc44;\n'
                                   'pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = d; pin 9 = q;\n'
                                   'q.d = a # !c & !d;\nq.ck = b & c;\nq.ap = d;\n')
        out = run(bindir, ['cupl', '-jx', 'uf.pld'], uw)
        assert 'powers up' not in out, out
        fit = (uw / 'uf.fit').read_text()
        assert re.search(r'(?m)^q\s+9\s+LC\d+\s+123b, terms of', fit), fit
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
                if int(part[4:7]) > 128:
                    pla = work / f'timed-{clocking}-epm7128splcc84' / 't.pla'
                    run(bindir, ['max7fit', pla, '-p', part, '-o', work / f'{part}-{clocking}.pof'], work)
                    table = timing_table((work / f'{part}-{clocking}.fit').read_text())
                else:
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
        # cells at low power add tLPA (12, 10, 10 and 11 ns on the EPM7032S)
        # to tLAD, and to tIC of an array clock
        for clocking, text, want in (
                ('global', TIMED_GLOBAL, {'-5': (17.0, 14.9, 3.2, 56.5), '-6': (16.0, 14.0, 3.5, 58.8),
                                          '-7': (17.5, 15.0, 4.3, 53.8), '-10': (21.0, 18.0, 5.0, 47.6)}),
                ('array', TIMED_ARRAY, {'-5': (None, 0.7, 17.4, None), '-6': (None, 0.9, 16.6, None),
                                        '-7': (None, 1.1, 18.2, None), '-10': (None, 2.0, 21.0, None)})):
            lw = work / f'low-{clocking}'
            lw.mkdir()
            (lw / 't.pld').write_text(text.replace('\npin', '\nPROPERTY ALTERA { mc_power = on; };\npin', 1))
            run(bindir, ['cupl', '-jx', 't.pld'], lw)
            fit = (lw / 't.fit').read_text()
            assert timing_table(fit) == want, (clocking, timing_table(fit))
            assert re.search(r'(?m)^Low-power cells +\d+ \(turbo bit off\)$', fit), fit
            checks += 1
        # a name that is no output is reported; slew and output_fast exclude each other
        ow = work / 'drain'
        (ow / 'f.pld').write_text((ow / 'od.pld').read_text().replace('open_drain = y', 'output_fast = y v'))
        out = run(bindir, ['cupl', '-jx', 'f.pld'], ow)
        assert 'warning: output_fast names v, which is no output pin of the design' in out, out
        (ow / 's.pld').write_text((ow / 'od.pld').read_text().replace('open_drain = y', 'output_fast = y; slew = slow'))
        out = run(bindir, ['cupl', '-jx', 's.pld'], ow, code=None)
        assert 'give slew or output_fast, not both' in out, out
        checks += 2
    print(f'PASS: {checks} max7fit checks')
    return 0


if __name__ == '__main__':
    sys.exit(main())
