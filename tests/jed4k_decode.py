# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, LinCUPL team
"""ispMACH 4000 fuse maps in the jed tools.

Each case is a configuration in the text form of jedinspect --config;
jededit --config writes its fuse map. The test then requires:

  - jedsim steps the map to the expected pin levels and reads back the
    expected equations (--equations, and --json evaluated for the
    combinational case and for the reset and preset of registers that
    initialize high or low, also with pin labels of either polarity);
  - jedinspect --config reads the map back to the same configuration,
    and jededit --config writes the same fuses again;
  - jedcompare proves a map equivalent to its copy and finds the
    difference of a map with one field changed, also with --sequential;
  - the part is found from -d, from the map's part line, by QP for a part
    named without its package, and is refused when the fuse count does
    not fit; LF line ends are read; bad configurations are reported.

The cases cover combinational logic with XOR and inversion, product term
steering and SuperWIDE, the output routing and the 5-PT fast path, the D
and T registers and the latch with clock enable, initialization and the
asynchronous term, the input register, block clock polarity, the output
enables (product term 4, the OE bus, a GOE pin with its polarity), open
drain, the pull-up, pull-down, keeper and floating bus maintenance, and
on the ZE the per-pin pull and the input power guard; the LC4064 with
32 I/O cells, the LC4128 with its 19-way GLB inputs and a ball grid
package; the LC4256 with I/O cells bonded as inputs and a GOE pin, the
160-I/O LC4256 with its output routing, the LC4512 with a GLB of four
I/O cells, the LC4384 with its GOE1 pin, the oscillator and timer of
the LC4256ZE with jedsim's osc command, and the large parts by name, die
and QP.

Optional checks, each skipped without its environment variable:

  LC4K_TUTORIAL_JED   a fuse map of a LC4032B in the 48-pin TQFP with a 32
                      stage shift register (the tutorial design)
  LC4K_CORPUS         a directory with index.tsv and fuse maps: every
                      map of a supported part decodes, and its
                      configuration round trip gives the same fuses
  LC4K_TABLES_INPUTS  seven paths, separated by the path separator: the
                      inputs of tools/lc4k_tables.py, whose output must
                      equal src/lc4k/lc4k_tables.c

Usage: jed4k_decode.py <bindir>
"""
import csv
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent

# LC4032V-T48: cells A1, A2, A3 are pins 45, 46, 47; CLK0 is pin 43.
COMB = '''device LC4032V-T48
fill pt 0
mc A0 func=comb cluster=self invert=off
io A0 orp=0 mode=bypass oe=on
pt A0 0 A1.pin A2.pin
pt A0 1 !A3.pin
mc A4 func=comb xor=pt0 cluster=self invert=off
io A4 orp=0 mode=bypass oe=on
pt A4 0 A1.pin
pt A4 1 A2.pin
mc A5 func=comb cluster=self invert=on
io A5 orp=0 mode=bypass oe=on
pt A5 0 A1.pin A2.pin
pt A5 1 A3.pin
'''

SEQ = '''device LC4032V-T48
fill pt 0
glb A bclk01=pair0
mc A6 func=d clock=bclk0 cluster=self invert=off init=reset initsrc=pt3
pt A6 0 A1.pin
pt A6 3 A2.pin
mc A7 func=t clock=bclk0 cluster=self invert=off init=reset initsrc=pt3
pt A7 0 A1.pin
pt A7 3 A2.pin
mc A8 func=latch clock=bclk0 cluster=self invert=off
pt A8 0 A1.pin
mc A9 func=d clock=bclk0 ce=pt2 cluster=self invert=off
pt A9 0 A1.pin
pt A9 2 A3.pin
mc A10 func=d clock=bclk0 cluster=self invert=off init=reset async=pt2
pt A10 0 A1.pin
pt A10 2 A3.pin
mc A11 func=d clock=bclk0 inreg=on cluster=self invert=off
mc A12 func=comb cluster=self invert=off
pt A12 0 A11
mc A13 func=d clock=bclk1 cluster=self invert=off
pt A13 0 A1.pin
io A6 orp=0 mode=bypass oe=on
io A7 orp=0 mode=bypass oe=on
io A8 orp=0 mode=bypass oe=on
io A9 orp=0 mode=bypass oe=on
io A10 orp=0 mode=bypass oe=on
io A12 orp=0 mode=bypass oe=on
io A13 orp=0 mode=bypass oe=on
'''

ROUTE = '''device LC4032V-T48
fill pt 0
mc B0 cluster=plus1
pt B0 0 A1.pin
mc B1 func=comb cluster=self invert=off
pt B1 0 A2.pin
mc B4 cluster=self wide=plus4
pt B4 0 A3.pin
mc B8 func=comb cluster=self invert=off
pt B8 0 A1.pin A2.pin
mc B14 func=comb cluster=self invert=off
pt B14 0 !A1.pin
mc B13 func=d cluster=self
pt B13 0 A2.pin
mc B5 func=comb cluster=self invert=off
pt B5 0 A1.pin
pt B5 1 A2.pin
io B1 orp=0 mode=bypass oe=on
io B8 orp=0 mode=bypass oe=on
io B12 orp=2 mode=orm oe=on
io B13 orp=0 mode=fast oe=on
io B5 orp=0 mode=!fast oe=on
'''

# B15 (pin 41) is enabled by its term 4, B11 (34) by GOE0 from the OE
# bus, B10 (33) by GOE2 (pin 44) active low; B9 (32) is open drain; B6
# (27) reads the pad of B15.
OE = '''device LC4032V-T48
fill pt 0
global goepol2=low pull={pull}
glb B oebus0=on
pt B oe A3.pin
mc B15 func=comb cluster=self invert=off pt4oe=on
pt B15 0 A1.pin
pt B15 4 A2.pin
io B15 orp=0 oe=pt4 mode=bypass
mc B11 func=comb cluster=self invert=off
pt B11 0 A1.pin
io B11 orp=0 oe=goe0 mode=bypass
mc B10 func=comb cluster=self invert=off
pt B10 0 A1.pin
io B10 orp=0 oe=goe2 mode=bypass
mc B9 func=comb cluster=self invert=off
pt B9 0 A1.pin
io B9 orp=0 oe=on mode=bypass drive=od
mc B6 func=comb cluster=self invert=off
pt B6 0 B15.pin
io B6 orp=0 oe=on mode=bypass
'''

# LC4064ZE-TN100: A2 (pin 93) is guarded by the input enable of GLB A
# (IN0, pin 12); A10 (pin 5) has its own pull-up and is read by A12 (8).
ZE = '''device LC4064ZE-TN100
fill pt 0
pt A oe IN0
io A2 guard=on
mc A3 func=comb cluster=self invert=off
pt A3 0 A2.pin
io A3 orp=0 oe=on
mc A10 func=comb cluster=self invert=off pt4oe=on
pt A10 0 B0.pin
pt A10 4 A1.pin
io A10 orp=0 oe=pt4 pull=up
mc A12 func=comb cluster=self invert=off
pt A12 0 A10.pin
io A12 orp=0 oe=on
'''

# The LC4064 with 32 I/O cells (only even macrocells have one): B2 is pin 8.
S44 = '''device LC4064V-T44
fill pt 0
mc B2 func=comb cluster=self invert=off
pt B2 0 A0.pin CLK0
io B2 orp=0 oe=on
'''

S144 = '''device LC4128V-T144
fill pt 0
mc H14 func=comb cluster=self invert=off
pt H14 0 !A0.pin
pt H14 1 CLK2
pt H14 2 G5
mc G5 func=comb cluster=self invert=off
pt G5 0 A0.pin CLK2
io H14 orp=0 oe=on
'''


# LC4256V-T100: D0 (pin 12), F14 (23), L0 (62) and N14 (73) are I/O
# cells bonded as inputs; A2 (pin 91) is the GOE0 pin, here active low.
L100 = '''device LC4256V-T100
fill pt 0
global goesrc0=pin goepol0=low
mc P6 func=comb cluster=self invert=off
pt P6 0 D0.pin F14.pin
io P6 orp=0 oe=on
mc A6 func=comb cluster=self invert=off
pt A6 0 !L0.pin
io A6 orp=0 oe=goe0
mc O12 func=d cluster=self invert=off clock=bclk0
pt O12 0 N14.pin
io O12 orp=0 oe=on
'''

# The 160-I/O LC4256: each I/O cell has its own first macrocell for the
# output routing; A1 (ball C8) starts at A2, P9 (B10) at P12, P14 (A11)
# at P10. B0 is ball A4.
B256 = '''device LC4256V-FT256B
fill pt 0
mc A2 func=comb cluster=self invert=off
pt A2 0 B0.pin
io A1 orp=0 mode=orm oe=on
mc P12 func=comb cluster=self invert=off
pt P12 0 !B0.pin
io P9 orp=0 mode=orm oe=on
mc P15 func=comb cluster=self invert=off
pt P15 0 B0.pin A1.pin
io P14 orp=5 mode=orm oe=on
'''

# LC4512V-F256: GLB DX has four I/O cells; DX4 is ball T11, D8 ball A4,
# CLK0 ball B8.
X512 = '''device LC4512V-F256
fill pt 0
mc DX4 func=t cluster=self invert=off clock=bclk0
pt DX4 0 D8.pin
io DX4 orp=0 oe=on
'''

# LC4384V-T176: HX2 (pin 151) is the GOE1 pin; HX4 is pin 150.
X384 = '''device LC4384V-T176
fill pt 0
global goesrc1=pin
mc A2 func=comb cluster=self invert=off
pt A2 0 HX4.pin
io A2 orp=0 oe=goe1
'''

# LC4256ZE: the oscillator output is fed back as C15, the timer as F15.
ZE256 = '''device LC4256ZE-TN144
fill pt 0
global oscen=on {output}=on timerdiv=1024
mc A2 func=comb cluster=self invert=off
pt A2 0 {cell}
io A2 orp=0 oe=on
'''

# LC4256ZE with the oscillator (C15) and the timer (F15): A2 (pin 130)
# shows TIMEROUT, A4 (pin 131) toggles on OSCOUT; the pin of A6 (132)
# drives DYNOSCDIS through C15, the pin of A8 (133) TIMERRES through F15.
OSC256 = '''device LC4256ZE-TN144
fill pt 0
global oscen=dynamic oscreset=reset oscout=on timerout=on timerdiv={div}
mc A2 func=comb cluster=self invert=off
pt A2 0 F15
io A2 orp=0 oe=on
mc A4 func=t clock=pt1 cluster=self invert=on
pt A4 1 C15
io A4 orp=0 oe=on
mc C15 func=comb cluster=self invert=off
pt C15 0 A6.pin
mc F15 func=comb cluster=self invert=off
pt F15 0 A8.pin
'''


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    checks = 0

    def run(tool, args, cwd, expected=0, stdout=False):
        nonlocal checks
        checks += 1
        p = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)], cwd=cwd,
                           capture_output=True, text=True, timeout=300)
        text = p.stdout if stdout else p.stdout + p.stderr
        assert expected is None or p.returncode == expected, (tool, args, p.returncode, text[-3000:])
        return text

    with tempfile.TemporaryDirectory(prefix='jed4k ') as temp:
        root = Path(temp)

        def make(name, config):
            (root / f'{name}.cfg').write_text(config)
            run('jededit', ['--config', f'{name}.cfg', '-o', f'{name}.jed'], root)
            round_trip(name)
            return f'{name}.jed'

        def round_trip(name):
            """jedinspect --config and jededit --config give the same fuses"""
            text = run('jedinspect', ['--config', f'{name}.jed'], root, stdout=True)
            (root / f'{name}.rt.cfg').write_text(text)
            run('jededit', ['--config', f'{name}.rt.cfg', '-o', f'{name}.rt.jed'], root)
            assert fuses(root / f'{name}.jed') == fuses(root / f'{name}.rt.jed'), name
            again = run('jedinspect', ['--config', f'{name}.rt.jed'], root)
            assert again == text, (name, text, again)
            return text

        def steps(jed, commands, device=None):
            args = (['-d', device] if device else []) + [jed, '-e', commands]
            text = run('jedsim', args, root)
            return [dict(item.split('=', 1) for item in m.group(1).split())
                    for m in re.finditer(r'^#\d+\s+in:.*\| out:(.*)$', text, re.M)]

        def expect(rows, table):
            assert len(rows) == len(table), (rows, table)
            for i, (got, want) in enumerate(zip(rows, table)):
                for pin, level in want.items():
                    assert got.get(pin) == level, (i, pin, level, got)

        # Combinational logic, XOR and inversion, also as JSON equations
        comb = make('comb', COMB)
        equations = run('jedsim', ['--equations', comb], root)
        assert 'Device   LC4032V-T48' in equations, equations
        assert re.search(r'^P44  =>\n    P45 & P46\n  # !P47$', equations, re.M), equations
        data = json.loads(run('jedsim', ['--equations', '--json', comb], root))
        model = {'P44': lambda a, b, c: (a & b) | (1 - c), 'P48': lambda a, b, c: a ^ b,
                 'P2': lambda a, b, c: 1 - ((a & b) | c)}
        for a in (0, 1):
            for b in (0, 1):
                for c in (0, 1):
                    levels = {'P45': a, 'P46': b, 'P47': c}
                    seen = set()
                    for eq in data['equations']:
                        sums = [max((min((levels[l.lstrip('!')] ^ l.startswith('!')
                                          for l in t['literals']), default=1)
                                     for t in group), default=0) for group in eq['groups']]
                        value = (sums[0] ^ sums[1] if eq['xor'] else sums[0]) ^ eq['negated']
                        assert value == model[eq['signal']](a, b, c), (eq, levels)
                        seen.add(eq['signal'])
                    assert seen == set(model), seen
                    expect(steps(comb, f'set P45={a} P46={b} P47={c}; step'),
                           [{p: 'HL'[1 - f(a, b, c)] for p, f in model.items()}])

        # Registers, latch, clock enable, init, async, input register,
        # block clock 1 as the complement of CLK0
        seq = make('seq', SEQ)
        equations = run('jedsim', ['--equations', seq], root)
        for text in ('P3.d  =>\n    P45', 'P3.ar  =>\n    P46', 'P4.t  =>\n    P45',
                     'P7.l  =>\n    P45', 'P7.le  =>\n    P43', 'P8.ce  =>\n    P47',
                     'P9.ap  =>\n    P47', 'A_M11.d  =>\n    P10', 'P15.ck  =>\n    !P43'):
            assert text in equations, (text, equations)
        expect(steps(seq, 'step; set P45=1; clock P43; set P45=0 P47=1; clock P43; set P46=1; step; '
                          'set P46=0 P47=0 P10=1; clock P43; set P10=0; step; clock P43'),
               [dict(P3='L', P4='L', P7='L', P8='L', P9='L', P14='L', P15='L'),
                dict(P3='H', P4='H', P7='H', P8='L', P9='H', P14='L', P15='H'),
                dict(P3='L', P4='H', P7='L', P8='L', P9='H', P14='L', P15='L'),
                dict(P3='L', P4='L', P7='L', P8='L', P9='H'),
                dict(P3='L', P4='L', P9='L', P14='H'),
                dict(P14='H'),
                dict(P14='L')])

        init_levels(run, make, steps, root)

        # Steering, SuperWIDE, output routing, the 5-PT path
        route = make('route', ROUTE)
        equations = run('jedsim', ['--equations', route], root)
        for text in ('P21  =>\n    P45\n  # P46', 'P31  =>\n    P45 & P46\n  # P47',
                     '!P38  =>\n    P45', 'P39  =>\n    P46', '!P26  =>\n    P45\n  # P46'):
            assert text in equations, (text, equations)
        expect(steps(route, 'set P45=1; step; set P45=0 P46=1; step; set P46=0 P47=1; step'),
               [dict(P21='H', P26='L', P31='L', P38='L', P39='L'),
                dict(P21='H', P26='L', P31='L', P38='H', P39='H'),
                dict(P21='L', P26='H', P31='H', P38='H', P39='L')])

        # Output enables, open drain, bus maintenance
        oe = make('oe', OE.format(pull='up'))
        equations = run('jedsim', ['--equations', oe], root)
        for text in ('P41.oe  =>\n    P46', 'P34.oe  =>\n    P47', 'P33.oe  =>\n    !P44',
                     'P32.oe  =>\n    !P32', 'P27  =>\n    P41.io', 'open-drain'):
            assert text in equations, (text, equations)
        expect(steps(oe, 'set P45=1; step; set P46=1; step; set P45=0 P47=1; step; set P44=1; step'),
               [dict(P27='H', P32='Z', P33='H', P34='Z', P41='Z'),
                dict(P27='H', P32='Z', P33='H', P34='Z', P41='H'),
                dict(P27='L', P32='L', P33='L', P34='L', P41='L'),
                dict(P27='L', P33='Z', P34='L', P41='L')])
        pulls = {'down': ['L', 'L'], 'keeper': ['H', 'L'], 'float': ['X', 'X']}
        for pull, reads in pulls.items():
            jed = make(f'oe_{pull}', OE.format(pull=pull))
            rows = steps(jed, 'set P45=1 P46=1; step; set P46=0; step; set P45=0 P46=1; step; set P46=0; step')
            assert [rows[1]['P27'], rows[3]['P27']] == reads, (pull, rows)
            assert rows[1]['P41'] == 'Z' and rows[0]['P41'] == 'H', (pull, rows)

        # ZE: input power guard and per-pin pull
        ze = make('ze', ZE)
        equations = run('jedsim', ['--equations', ze], root)
        for text in ('A_M2_PG.l  =>\n    P93', 'A_M2_PG.le  =>\n    P12', 'P94  =>\n    A_M2_PG'):
            assert text in equations, (text, equations)
        expect(steps(ze, 'set P12=1 P93=1; step; set P12=0; step; set P93=0; step; set P12=1; step; '
                         'set P92=1 P37=1; step; set P37=0; step; set P92=0; step'),
               [dict(P94='H'), dict(P94='H'), dict(P94='H'), dict(P94='L'),
                dict(P5='H', P8='H'), dict(P5='L', P8='L'), dict(P5='Z', P8='H')])
        # The hold latch has no power-up level, in the graph as in the steps.
        graph = json.loads(run('jedsim', ['--equations', '--format=graph-json', ze], root, stdout=True))
        assert [r['initial'] for r in graph['storage']] == ['X'], graph['storage']
        ze_config = round_trip('ze')
        assert re.search(r'^io A10 .*pull=up .*# pin 5$', ze_config, re.M), ze_config
        assert re.search(r'^input IN0 .*# pin 12$', ze_config, re.M), ze_config

        # The 32-I/O LC4064 and the LC4128
        s44 = make('s44', S44)
        expect(steps(s44, 'set P40=1; step; set P39=1; step'), [dict(P8='L'), dict(P8='H')])
        s144 = make('s144', S144)
        equations = run('jedsim', ['--equations', s144], root)
        assert 'P111  =>\n    !P130\n  # P56\n  # G_M5' in equations, equations
        expect(steps(s144, 'set P130=1; step; set P56=1; step'), [dict(P111='L'), dict(P111='H')])

        # A ball grid package: positions in ball order (A1 is 1, B3 is 11)
        bga = make('bga', 'device LC4064ZE-MN64\nfill pt 0\nmc A4 func=comb cluster=self invert=off\n'
                          'pt A4 0 !A1.pin\nio A4 orp=0 oe=on\n')
        assert '!P2  =>\n    P11' in run('jedsim', ['--equations', bga], root)
        expect(steps(bga, 'set BALL_B3=1; step; set BALL_B3=0; step'), [dict(P2='L'), dict(P2='H')])

        # LC4256: input-only I/O cells, a GOE pin, a register
        l100 = make('l100', L100)
        equations = run('jedsim', ['--equations', l100], root)
        for text in ('P86  =>\n    P12 & P23', '!P92  =>\n    P62', 'P92.oe  =>\n    !P91',
                     'P78.d  =>\n    P73', 'P78.ck  =>\n    P89'):
            assert text in equations, (text, equations)
        expect(steps(l100, 'set P12=1 P23=1 P91=0; step; set P23=0 P91=1; step; '
                           'set P73=1; clock P89; set P73=0; step; clock P89'),
               [dict(P78='L', P86='H', P92='H'), dict(P78='L', P86='L', P92='Z'),
                dict(P78='H'), dict(P78='H'), dict(P78='L')])
        assert re.search(r'^io O12 .*# pin 78$', round_trip('l100'), re.M)

        # The 160-I/O LC4256: output routing from each cell's first macrocell
        b256 = make('b256', B256)
        equations = run('jedsim', ['--equations', b256], root)
        for text in ('P40  =>\n    P4', '!P26  =>\n    P4', 'P11  =>\n    P4 & P40.io'):
            assert text in equations, (text, equations)
        expect(steps(b256, 'set BALL_A4=1; step; set BALL_A4=0; step'),
               [dict(P11='H', P26='L', P40='H'), dict(P11='L', P26='H', P40='L')])

        # LC4512: a GLB with four I/O cells, a T register on CLK0
        x512 = make('x512', X512)
        equations = run('jedsim', ['--equations', x512], root)
        for text in ('P251.t  =>\n    P4', 'P251.ck  =>\n    P24'):
            assert text in equations, (text, equations)
        expect(steps(x512, 'set BALL_A4=1; clock BALL_B8; clock BALL_B8; set BALL_A4=0; clock BALL_B8'),
               [dict(P251='H'), dict(P251='L'), dict(P251='L')])
        (root / 'bad.cfg').write_text('device LC4512V-F256\nio D2 oe=on\n')
        out = run('jededit', ['--config', 'bad.cfg', '-o', 'bad.jed'], root, expected=2)
        assert 'no I/O cell' in out, out

        # LC4384: the GOE1 pin
        x384 = make('x384', X384)
        equations = run('jedsim', ['--equations', x384], root)
        assert 'P159  =>\n    P150\n\nP159.oe  =>\n    P151' in equations, equations
        expect(steps(x384, 'set P150=1 P151=1; step; set P151=0; step'), [dict(P159='H'), dict(P159='Z')])

        # LC4256ZE: the oscillator and timer outputs replace the feedback
        # of C15 and F15
        for output, cell in (('oscout', 'C15'), ('timerout', 'F15')):
            jed = make(f'ze256_{output}', ZE256.format(output=output, cell=cell))
            out = run('jedsim', ['--equations', jed], root)
            assert f'P130  =>\n    {output.upper()}\n' in out, out
        osc = make('osc', OSC256.format(div=128))
        out = run('jedsim', ['--equations', osc], root)
        for text in ('P130  =>\n    TIMEROUT\n', 'P131.ck  =>\n    OSCOUT\n', 'DYNOSCDIS  =>\n    P132\n',
                     'TIMERRES  =>\n    P133\n', 'timer (TIMER_DIV = 128)'):
            assert text in out, (text, out)
        out = run('jedsim', ['--equations', '--pld', osc], root)
        for text in ('Pinnode = OSCOUT;', 'Pinnode = TIMEROUT;', 'PROPERTY LATTICE { TIMER_DIV = 128 };\n',
                     'DYNOSCDIS = P132;'):
            assert text in out, (text, out)
        # The timer: high after 64 cycles, low after 128; TIMERRES holds it
        # at 0 and is taken in at an edge, so that the count starts one
        # cycle late; DYNOSCDIS stops the oscillator and resets the timer.
        rows = steps(osc, 'set P132=0 P133=0; step; osc 63; osc 1; osc 64; osc 1; set P133=1; osc 2; '
                     'set P133=0; osc 64; osc 1; set P132=1; osc 10; set P132=0; osc 1')
        expect(rows, [dict(P130='L', P131='L', DYNOSCDIS='L', TIMERRES='L'), dict(P130='L', P131='H'),
                      dict(P130='H', P131='L'), dict(P130='L', P131='L'), dict(P130='L', P131='H'),
                      dict(P130='L', TIMERRES='H'), dict(P130='L', TIMERRES='L'), dict(P130='H'),
                      dict(P130='L', DYNOSCDIS='H'), dict(P130='L', DYNOSCDIS='L')])
        # Only TIMEROUT in use: the run goes from edge to edge.
        slow = make('osc_slow', OSC256.format(div=1048576).replace('oscout=on', 'oscout=off')
                    .replace('pt A4 1 C15', 'pt A4 1 F15'))
        rows = steps(slow, 'set P132=0 P133=0; osc 524287; osc 1; osc 3145728')
        expect(rows, [dict(P130='L', P131='L'), dict(P130='H', P131='H'), dict(P130='H', P131='L')])
        # OSCOUT and TIMEROUT are free inputs to jedcompare; the divider
        # must agree.
        out = run('jedcompare', ['--sequential', osc, osc], root)
        assert 'Equivalent' in out, out
        other = make('osc1024', OSC256.format(div=1024))
        out = run('jedcompare', ['--sequential', osc, other], root, expected=1)
        assert 'TIMER_DIV 128 versus 1024' in out, out
        out = run('jedcompare', ['--registers', osc, osc], root)
        assert 'Equivalent from power-up' in out, out
        out = run('jedcompare', ['--registers', osc, other], root, expected=1)
        assert 'TIMER_DIV 128 versus 1024' in out, out
        # P130 shows OSCOUT instead of TIMEROUT
        swapped = make('osc_swapped', OSC256.format(div=128).replace('pt A2 0 F15', 'pt A2 0 C15'))
        out = run('jedcompare', ['--registers', osc, swapped], root, expected=1)
        assert 'Not equivalent: P130 differs' in out, out
        out = run('jedsim', ['--equations', '--format=verilog', osc], root, expected=2)
        assert 'oscillator' in out, out

        # The large parts by name: package letters, die suffix, QP
        for part, device in (('LC4256V-5FT256AC', 'LC4256V-FT256A'), ('lc4256v-ftbga256b', 'LC4256V-FT256B'),
                             ('LC4512V-75F256I', 'LC4512V-F256'), ('LC4384C-5T176C', 'LC4384C-T176'),
                             ('LC4256ZE-5MN144C', 'LC4256ZE-MN144')):
            (root / 'part.cfg').write_text(f'device {part}\n')
            run('jededit', ['--config', 'part.cfg', '-o', 'part.jed'], root)
            assert f'device {device}\n' in run('jedinspect', ['--config', 'part.jed'], root), part
        for jed, part, device in ((b256, b'LC4256V-FT256B', 'LC4256V-F256B'),
                                  (x512, b'LC4512V-F256', 'LC4512V-F256')):
            (root / 'plain.jed').write_bytes((root / jed).read_bytes().replace(part, part.split(b'-')[0]))
            assert f'device {device}\n' in run('jedinspect', ['--config', 'plain.jed'], root), device
        (root / 'x512t.cfg').write_text(X512.replace('LC4512V-F256', 'LC4512V-T176').replace('DX4', 'A4')
                                        .replace('D8', 'A8'))
        run('jededit', ['--config', 'x512t.cfg', '-o', 'x512t.jed'], root)
        (root / 'plain.jed').write_bytes((root / 'x512t.jed').read_bytes().replace(b'LC4512V-T176', b'LC4512V'))
        assert 'device LC4512V-T176\n' in run('jedinspect', ['--config', 'plain.jed'], root)

        # jedcompare: a copy is equivalent, one changed field is not
        out = run('jedcompare', [comb, 'comb.rt.jed'], root)
        assert 'Equivalent' in out, out
        changed = COMB.replace('mc A4 func=comb xor=pt0', 'mc A4 func=comb xor=off')
        (root / 'comb2.cfg').write_text(changed)
        run('jededit', ['--config', 'comb2.cfg', '-o', 'comb2.jed'], root)
        out = run('jedcompare', [comb, 'comb2.jed'], root, expected=1)
        assert 'Not equivalent: P48' in out, out
        out = run('jedcompare', ['--sequential', seq, 'seq.rt.jed'], root)
        assert 'Equivalent' in out, out
        (root / 'seq2.cfg').write_text(SEQ.replace('mc A7 func=t', 'mc A7 func=d'))
        run('jededit', ['--config', 'seq2.cfg', '-o', 'seq2.jed'], root)
        out = run('jedcompare', ['--sequential', seq, 'seq2.jed'], root, expected=1)
        assert 'Not equivalent: P4' in out, out

        # The part: -d, the part line, QP, fuse count; LF line ends
        text = (root / comb).read_bytes()
        plain = text.replace(b'DEVICE NAME:   LC4032V-T48', b'DEVICE NAME:   LC4032V')
        assert plain != text
        (root / 'plain.jed').write_bytes(plain)
        assert 'Device   LC4032V-T48' in run('jedsim', ['--equations', 'plain.jed'], root)
        (root / 'noqp.jed').write_bytes(plain.replace(b'*QP48 \r\n', b''))
        out = run('jedsim', ['--equations', 'noqp.jed'], root, expected=2)
        assert 'package' in out, out
        out = run('jedsim', ['-d', 'lc4032v-tq48', '--equations', 'noqp.jed'], root)
        assert 'Device   LC4032V-T48' in out, out
        out = run('jedsim', ['-d', 'LC4032ZE-7TN48C', '--equations', 'noqp.jed'], root)
        assert 'Device   LC4032ZE-TN48' in out, out
        out = run('jedsim', ['-d', 'lc4064v-tq100', '--equations', 'noqp.jed'], root, expected=2)
        assert 'disagrees with QF' in out, out
        out = run('jedinspect', ['--config', 'noqp.jed'], root)
        assert 'device LC4032V\n' in out, out
        # no part at all: two dies have this fuse count
        (root / 'anon.jed').write_bytes(plain.replace(b'*QP48 \r\n', b'')
                                        .replace(b'DEVICE NAME:   LC4032V', b''))
        out = run('jedsim', ['--equations', 'anon.jed'], root, expected=2)
        assert 'ambiguous' in out, out
        out = run('jedinspect', ['--config', 'anon.jed'], root, expected=2)
        assert '--device' in out, out
        out = run('jedinspect', ['--config', '--device', 'lc4032v-tq48', 'anon.jed'], root)
        assert 'device LC4032V-T48' in out, out
        # LF line ends; the transmission checksum still counts CR LF
        (root / 'lf.jed').write_bytes(text.replace(b'\r\n', b'\n'))
        assert run('jedsim', ['--equations', 'lf.jed'], root) == run('jedsim', ['--equations', comb], root)
        out = run('jedinspect', ['--config', 'lf.jed'], root)
        assert 'warning' in out and 'transmission checksum' in out, out
        run('jedinspect', ['lf.jed'], root, expected=2)
        run('jededit', ['--config', 'comb.cfg', '--lf', '-o', 'lf2.jed'], root)
        run('jedinspect', ['lf2.jed'], root)

        # A GLB input with two sources, an OE bus line nobody drives, bad text
        (root / 'bad.cfg').write_text('device LC4032V-T48\nfill pt 0\n'
                                      'mc A0 func=comb cluster=self invert=off\n'
                                      'io A0 orp=0 mode=bypass oe=goe0\npt A0 0 A1.pin\n')
        run('jededit', ['--config', 'bad.cfg', '-o', 'bad.jed'], root)
        out = run('jedsim', ['--equations', 'bad.jed'], root, expected=2)
        assert 'OE bus line 0' in out, out
        two = run('jedinspect', ['--config', comb], root)
        gi = re.search(r'^gi A (\d+) (\S+)$', two, re.M)
        # a second source this input can select
        for other in [f'{g}{n}{p}' for g in 'AB' for n in range(16) for p in ('', '.pin')
                      if f'{g}{n}{p}' != gi.group(2)]:
            (root / 'two.cfg').write_text(two + f'gi A {gi.group(1)} {gi.group(2)} {other}\n')
            if 'cannot select' not in run('jededit', ['--config', 'two.cfg', '-o', 'two.jed'], root,
                                          expected=None):
                break
        else:
            raise AssertionError('no second source for a GLB input')
        out = run('jedsim', ['--equations', 'two.jed'], root, expected=2)
        assert 'selects no single source' in out, out
        for bad, message in (('device LC4099V\n', 'unknown device'),
                             ('device LC4032V-T48\nmc A16 func=d\n', 'bad macrocell'),
                             ('device LC4064V-T44\nio A1 oe=on\n', 'no I/O cell'),
                             ('device LC4032V-T48\nmc A0 func=dd\n', 'func'),
                             ('mc A0 func=d\n', 'device')):
            (root / 'bad.cfg').write_text(bad)
            out = run('jededit', ['--config', 'bad.cfg', '-o', 'bad2.jed'], root, expected=2)
            assert message in out, (bad, out)

        tutorial(run, root)
        corpus(run, root)
        tables(root)
    print(f'PASS: ispMACH 4000 fuse maps, {checks} runs')


def init_config():
    """B0..B11 (pins 20-24, 26-28, 31-34): every combination of the
    initialization term (pt3 or the shared one, P46) or the asynchronous
    term (P47), init=set or reset, and invert off or on. Returns the
    configuration and the controlling input pin of each output pin."""
    lines = ['device LC4032V-T48', 'fill pt 0', 'glb B bclk01=pair0 initpol=high',
             'pt B init A2.pin']
    pins = (20, 21, 22, 23, 24, 26, 27, 28, 31, 32, 33, 34)
    control = {}
    n = 0
    for source in ('pt3', 'shared', 'async'):
        for init in ('set', 'reset'):
            for invert in ('off', 'on'):
                cell = f'B{n}'
                extra = {'pt3': 'initsrc=pt3', 'shared': 'initsrc=shared',
                         'async': 'initsrc=pt3 async=pt2'}[source]
                lines += [f'mc {cell} func=d clock=bclk0 cluster=self invert={invert} '
                          f'init={init} {extra}',
                          f'pt {cell} 0 A1.pin', f'io {cell} orp=0 mode=bypass oe=on']
                if source == 'pt3': lines.append(f'pt {cell} 3 A2.pin')
                if source == 'async': lines.append(f'pt {cell} 2 A3.pin')
                control[pins[n]] = 47 if source == 'async' else 46
                n += 1
    return '\n'.join(lines) + '\n', control


def init_levels(run, make, steps, root):
    """The reset or preset in the equations drives each pin to the level
    the model steps to, with the names of the map and with labels of
    either polarity. A register that powers up high is named active low,
    so that its signal powers up 0 as cupl's registers do."""
    config, control = init_config()
    jed = make('init', config)
    stepped = {}
    for ctl in (46, 47):
        for d in (0, 1):
            rows = steps(jed, f'set P45={d}; step; clock P43; set P{ctl}=1; step')
            stepped.update({(pin, d): rows[-1][f'P{pin}']
                            for pin, c in control.items() if c == ctl})
    assert len(stepped) == 2 * len(control), stepped
    powerup = steps(jed, 'step')[0]
    seen = set()
    for labels in (None, '{}:{}', '/{}:{}'):
        args = ['--equations', '--json', jed]
        if labels:
            (root / 'init.pins').write_text(
                ''.join(labels.format(f'q{pin}', pin) + '\n' for pin in control))
            args = ['--pins', 'init.pins', *args]
        data = json.loads(run('jedsim', args, root, stdout=True))
        signals = {s['name']: s for s in data['signals'] if not s['ext']}
        for eq in data['equations']:
            if eq['ext'] not in ('ar', 'ap'): continue
            s = signals[eq['signal']]
            [[term]] = eq['groups']
            [literal] = term['literals']
            assert not eq['negated'] and signals[literal]['pin'] == control[s['pin']], (labels, eq)
            if labels: assert s['low'] == labels.startswith('/'), (labels, s)
            level = 'LH'[(eq['ext'] == 'ap') ^ s['low']]
            for d in (0, 1):
                assert stepped[s['pin'], d] == level, (labels, eq, s, d, stepped)
            if not labels:
                assert powerup[f'P{s["pin"]}'] == 'LH'[s['low']], (s, powerup)
            seen.add((labels, s['pin']))
    assert len(seen) == 3 * len(control), seen
    # B0 initializes high, B2 low; the labels are now active low
    text = run('jedsim', ['--equations', jed], root)
    for want in ('!P20.d  =>\n    P45', 'P20.ar  =>\n    P46', 'P22.ar  =>\n    P46'):
        assert want in text, (want, text)
    text = run('jedsim', ['--pins', 'init.pins', '--equations', jed], root)
    for want in ('!q20.d  =>\n    P45', 'q20.ar  =>\n    P46', 'q22.ap  =>\n    P46'):
        assert want in text, (want, text)


def fuses(path):
    """The fuse states of a JEDEC file"""
    text = path.read_bytes().decode('latin-1')
    text = text[text.index('\x02'):text.index('\x03')]
    count = int(re.search(r'\*\s*QF(\d+)', text).group(1))
    default = re.search(r'\*\s*F([01])', text)
    state = [int(default.group(1)) if default else 0] * count
    for m in re.finditer(r'\*\s*L(\d+)\s+([01\s]+)', text):
        start = int(m.group(1))
        for i, c in enumerate(re.sub(r'\s', '', m.group(2))):
            state[start + i] = int(c)
    return state


def tutorial(run, root):
    path = os.environ.get('LC4K_TUTORIAL_JED')
    if not path:
        print('SKIP: LC4K_TUTORIAL_JED is not set')
        return
    out = run('jedsim', ['-d', 'lc4032b-tq48', '--equations', path], root)
    assert 'Device   LC4032B-T48' in out, out
    # 32 stages: every I/O cell but one holds a register, clocked by pin 43
    # and initialized by pin 44
    assert len(re.findall(r'^\S+\.ck  =>\n    P43$', out, re.M)) == 32, out
    assert len(re.findall(r'^\S+\.(ap|ar)  =>\n    P44$', out, re.M)) == 32, out
    run('jedcompare', ['-d', 'lc4032b-tq48', '--sequential', '--sample', '20', path, path], root, expected=None)
    print('tutorial map: 32 stages decoded')


def corpus(run, root):
    path = os.environ.get('LC4K_CORPUS')
    if not path:
        print('SKIP: LC4K_CORPUS is not set')
        return
    base = Path(path)
    count = 0
    with open(base / 'index.tsv', newline='', encoding='utf-8') as f:
        for row in csv.DictReader(f, delimiter='\t'):
            if not re.match(r'L[CA]4(032|064|128|256|384|512)', row['device']):
                continue
            jed = base / row['dir'] / row['jed path']
            out = run('jedsim', ['--equations', jed], root, expected=None)
            assert out.startswith('Device'), (jed, out[:300])
            text = run('jedinspect', ['--config', jed], root, stdout=True)
            (root / 'corpus.cfg').write_text(text)
            run('jededit', ['--config', 'corpus.cfg', '-o', 'corpus.jed'], root)
            assert fuses(jed) == fuses(root / 'corpus.jed'), jed
            count += 1
    assert count > 0
    print(f'corpus: {count} fuse maps decoded and written again')


def tables(root):
    inputs = os.environ.get('LC4K_TABLES_INPUTS')
    if not inputs:
        print('SKIP: LC4K_TABLES_INPUTS is not set')
        return
    paths = inputs.split(os.pathsep)
    assert len(paths) == 7, paths
    out = root / 'lc4k_tables.c'
    subprocess.run([sys.executable, '-I', str(ROOT.parent / 'tools/lc4k_tables.py'), *paths,
                    '-o', str(out)], check=True, timeout=300)
    reference = ROOT.parent / 'src/lc4k/lc4k_tables.c'
    assert out.read_text(encoding='utf-8') == reference.read_text(encoding='utf-8'), \
        'generated ispMACH 4000 tables differ from checked-in source'
    print('tables: generated again, identical')


if __name__ == '__main__':
    main()
