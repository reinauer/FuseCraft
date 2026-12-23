#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Foldback_Logic OFF, given explicitly, keeps the fitter off foldback terms.

FOLDBACK uses 25 foldback terms by default.  With OFF, given as
"-str Foldback_Logic OFF", "-str Foldback_Logic=OFF" or as a PROPERTY of
the design, every one of its nodes gets a macrocell of its own.  On the
ATF1504 the design still fits and the fuse map is equivalent to the
default one.  On the ATF1502 it needs 34 macrocells of 32 and fails with
the usual "Design does not fit" and no JEDEC file.  A sequential design
whose control sums go through FB_ nodes stays equivalent from power-up.
A design without foldbacks gives the same JEDEC file with and without OFF.
An explicit ON on the command line overrides an OFF property (legacy
mode).  Both fitter modes are checked; the extended mode's default, which
the report prints as OFF, keeps its foldbacks.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

FOLDBACK = """\
Name fb; Device f1504plcc44;
pin 4 = i0; pin 5 = i1; pin 6 = i2; pin 8 = i3; pin 9 = i4; pin 11 = i5;
pin 12 = i6; pin 14 = i7; pin 16 = i8; pin 17 = i9; pin 18 = i10;
pin 19 = i11; pin 20 = i12; pin 21 = i13; pin 24 = i14; pin 25 = i15;
pin 26 = y0; pin 27 = y1; pin 28 = y2; pin 29 = y3; pin 31 = y4; pin 33 = y5;
pin 34 = y6; pin 36 = y7; pin 37 = y8; pin 39 = y9; pin 40 = y10; pin 41 = y11;
pinnode = n0; pinnode = n1; pinnode = n2; pinnode = n3; pinnode = n4;
pinnode = n5; pinnode = n6; pinnode = n7; pinnode = n8; pinnode = n9;
n0 = !(i7 & !i9 & i8);
n1 = !(i4 & !i5 & i9);
n2 = !(i15 & !i10 & i9);
n3 = !(i2 & !i9 & i0);
n4 = !(i15 & !i4 & i8);
n5 = !(i7 & !i3 & i11);
n6 = !(i15 & !i8 & i13);
n7 = !(i15 & !i6 & i10);
n8 = !(i4 & !i3 & i10);
n9 = !(i4 & !i13 & i8);
y0 = n6 & !n0 & i2 # n2 & !n0 & i9 # n0 & !n4 & i15 # n9 & !n6 & i13 # n6 & !n7 & i4 # n5 & !n1 & i1;
y1 = n2 & !n7 & i6 # n4 & !n6 & i9 # n6 & !n8 & i12 # n9 & !n5 & i13 # n9 & !n3 & i10 # n0 & !n4 & i5;
y2 = n5 & !n8 & i3 # n3 & !n4 & i9 # n1 & !n9 & i15 # n7 & !n1 & i11 # n1 & !n6 & i4 # n0 & !n4 & i13;
y3 = n6 & !n1 & i1 # n9 & !n0 & i12 # n9 & !n5 & i8 # n8 & !n3 & i1 # n4 & !n0 & i2 # n1 & !n8 & i1;
y4 = n3 & !n6 & i9 # n9 & !n4 & i4 # n0 & !n5 & i10 # n5 & !n2 & i12 # n6 & !n7 & i12 # n9 & !n8 & i3;
y5 = n9 & !n8 & i8 # n6 & !n3 & i9 # n6 & !n4 & i9 # n8 & !n5 & i0 # n6 & !n5 & i0 # n6 & !n2 & i1;
y6 = n5 & !n7 & i11 # n5 & !n4 & i15 # n0 & !n9 & i0 # n5 & !n4 & i14 # n4 & !n5 & i5 # n5 & !n2 & i10;
y7 = n5 & !n4 & i9 # n6 & !n1 & i0 # n9 & !n2 & i9 # n8 & !n3 & i8 # n3 & !n5 & i5 # n6 & !n1 & i3;
y8 = n9 & !n5 & i10 # n3 & !n7 & i5 # n1 & !n5 & i6 # n9 & !n7 & i8 # n3 & !n1 & i1 # n8 & !n3 & i10;
y9 = n9 & !n2 & i8 # n5 & !n1 & i11 # n9 & !n2 & i13 # n4 & !n8 & i8 # n7 & !n5 & i13 # n4 & !n6 & i13;
y10 = n0 & !n6 & i4 # n3 & !n0 & i15 # n9 & !n8 & i13 # n8 & !n3 & i1 # n7 & !n8 & i9 # n8 & !n5 & i7;
y11 = n1 & !n4 & i3 # n3 & !n0 & i1 # n8 & !n3 & i13 # n9 & !n0 & i0 # n7 & !n1 & i5 # n8 & !n4 & i7;
"""

SEQUENTIAL = """\
Name fr; Device f1504plcc44;
pin 43 = clk;
pin 4 = a; pin 5 = b; pin 6 = c; pin 8 = d; pin 9 = e;
pin 26 = q0; pin 27 = q1; pin 28 = q2; pin 29 = q3;
q0.d = a & b # c & !q1; q0.ck = clk; q0.ar = d # e;
q1.d = q0 & !a # b & c & !d; q1.ck = clk; q1.ar = d # e;
q2.d = q1 $ q0; q2.ck = clk; q2.ap = a # c;
q3.d = q2 & q1 & q0 # !e & a; q3.ck = clk; q3.oe = b # d;
"""

# one output with 12 product terms: cascades, no foldback
ROWS = []
for k in range(12):
    bits = ['-'] * 8
    for j in range(4):
        bits[(k + j) % 8] = '1' if (k >> j) & 1 else '0'
    ROWS.append(''.join(bits) + ' 1')
CASCADE_TT2 = ('.i 8\n.o 1\n.type f\n.ilb a b c d e f g h\n.ob q\n'
               f'.p {len(ROWS)}\n' + '\n'.join(ROWS) + '\n.e\n')

OFF_PROPERTY = 'property atmel {foldback_logic = off};\n'
FITTER_ARGS = ['-CUPL', '-dev', 'P1504C44', '-JTAG', 'OFF']


def with_property(source, prop):
    first, rest = source.split('\n', 1)
    return first + '\n' + prop + rest


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    checks = 0
    with tempfile.TemporaryDirectory(prefix='fit150x-foldback-off-') as tmp:
        root = Path(tmp)
        empty = root / 'empty'
        empty.mkdir()

        def env(mode):
            e = dict(os.environ, FITTERDIR=str(empty), LIBCUPL=str(library),
                     FUSECRAFT_FIT150X_MODE=mode, SOURCE_DATE_EPOCH='1700000000', TZ='UTC')
            for key in ('FUSECRAFT_SHARE', 'FUSECRAFT_FITTERS'):
                e.pop(key, None)
            return e

        def new_dir():
            nonlocal checks
            work = root / str(checks)
            checks += 1
            work.mkdir()
            return work

        def check_output(output):
            assert 'runtime error:' not in output and 'Sanitizer' not in output, output
            assert 'INTERNAL ERROR' not in output, output

        def cupl(source, mode, fits=True):
            work = new_dir()
            (work / 'd.pld').write_text(source)
            r = subprocess.run([str(bindir / ('cupl' + suffix)), '-j', 'd.pld'], cwd=work,
                               env=env(mode), capture_output=True, text=True, timeout=120)
            output = r.stdout + r.stderr
            check_output(output)
            if fits:
                assert r.returncode == 0 and 'Design fits successfully' in output, output
            else:
                assert r.returncode != 0 and 'Design does not fit' in output, output
            return work, output

        def fitter(tt2, mode, *extra, family='1504', args=FITTER_ARGS):
            work = new_dir()
            (work / 'd.tt2').write_text(tt2)
            r = subprocess.run([str(bindir / f'fit{family}{suffix}'), '-i', 'd.tt2', *args,
                                *extra], cwd=work, env=env(mode), capture_output=True,
                               text=True, timeout=120)
            output = r.stdout + r.stderr
            check_output(output)
            assert r.returncode == 0 and 'Design fits successfully' in output, output
            return work

        def report(work):
            return [line for line in (work / 'd.fit').read_text().splitlines()
                    if 'completed in' not in line]

        def foldbacks(work):
            return sum('is placed at foldback expander node' in line for line in report(work))

        def equivalent(a, b, sequential=False):
            command = [str(bindir / ('jedcompare' + suffix)), '-u', str(library)]
            if sequential:
                command.append('--sequential')
            command += [str(a / 'd.jed'), str(b / 'd.jed')]
            r = subprocess.run(command, capture_output=True, text=True, timeout=300)
            assert r.returncode == 0, (command, r.stdout + r.stderr)

        def says_off(work):
            assert ' Foldback_logic = OFF' in report(work), work

        for mode in ('legacy', 'extended'):
            # the default uses foldbacks
            default, _ = cupl(FOLDBACK, mode)
            assert foldbacks(default) == 25, foldbacks(default)
            tt2 = (default / 'd.tt2').read_text()

            # OFF in the design, on the command line, in both spellings
            prop, _ = cupl(with_property(FOLDBACK, OFF_PROPERTY), mode)
            split = fitter(tt2, mode, '-str', 'Foldback_Logic', 'OFF')
            joined = fitter(tt2, mode, '-str', 'Foldback_Logic=OFF')
            for off in (prop, split, joined):
                says_off(off)
                assert foldbacks(off) == 0, report(off)
                equivalent(default, off)
            assert (split / 'd.jed').read_bytes() == (joined / 'd.jed').read_bytes()

            # without foldbacks the ATF1502 is too small
            small = FOLDBACK.replace('f1504plcc44', 'f1502plcc44')
            fits_small, _ = cupl(small, mode)
            assert foldbacks(fits_small) > 0, report(fits_small)
            failed, output = cupl(with_property(small, OFF_PROPERTY), mode, fits=False)
            assert 'foldback_logic : OFF' in output, output
            assert not (failed / 'd.jed').exists()
            says_off(failed)

            # control sums through FB_ nodes, sequential equivalence
            seq, _ = cupl(SEQUENTIAL, mode)
            assert foldbacks(seq) > 0, report(seq)
            seq_off = fitter((seq / 'd.tt2').read_text(), mode, '-str', 'Foldback_Logic', 'OFF')
            assert foldbacks(seq_off) == 0, report(seq_off)
            assert any(line.startswith('FB_') and 'feedback node' in line
                       for line in report(seq_off)), report(seq_off)
            equivalent(seq, seq_off, sequential=True)

            # a design without foldbacks: the same JEDEC file
            args = ['-dev', 'P1504C44']
            plain = fitter(CASCADE_TT2, mode, args=args)
            off = fitter(CASCADE_TT2, mode, '-str', 'Foldback_Logic', 'OFF', args=args)
            assert foldbacks(plain) == 0
            assert (plain / 'd.jed').read_bytes() == (off / 'd.jed').read_bytes()

            def rest(lines):
                # without the command echo and the option's own line
                return [line for line in lines if 'Foldback' not in line
                        and not line.startswith('fit1504 -i')]
            assert rest(report(plain)) == rest(report(off)), mode
            says_off(off)

        # legacy: an explicit ON overrides the OFF property
        prop, _ = cupl(with_property(FOLDBACK, OFF_PROPERTY), 'legacy')
        tt2 = (prop / 'd.tt2').read_text()
        on = fitter(tt2, 'legacy', '-str', 'Foldback_Logic', 'ON')
        assert foldbacks(on) == 25, report(on)
        assert ' Foldback_logic =  on' in report(on)
        lines = tt2.splitlines(keepends=True)
        assert sum('PROPERTY atmel foldback_logic' in line for line in lines) == 1, tt2
        default = fitter(''.join(line for line in lines
                                 if 'PROPERTY atmel foldback_logic' not in line), 'legacy')
        assert foldbacks(default) == 25
        assert (on / 'd.jed').read_bytes() == (default / 'd.jed').read_bytes()

    print(f'PASS: Foldback_Logic OFF in {checks} runs')


if __name__ == '__main__':
    main()
