#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compile PALASM designs and prove them equal to the same designs in CUPL."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

HEADER = '''TITLE    {title}
PATTERN  P1
REVISION A
AUTHOR   FuseCraft tests
COMPANY  FuseCraft
DATE     12/14/26
'''

CASES = [
    # name, PALASM source, CUPL source, and False for a combinational
    # proof, 'seq' for a sequential one or the seeds of the registers
    ('decoder', HEADER.format(title='Address decoder') + '''
CHIP DECODE PAL16L8A-2      ; speed grade suffixes are dropped

; one name per pin, in pin order
A15 A14 A13 A12 /AS RW NC NC NC GND
NC /ROM /RAM /IO NC NC NC NC NC VCC

EQUATIONS
ROM = A15 * A14 * AS                    ; active low, as the pin list says
RAM = /A15 * AS
/IO = /(A15 * /A14 * AS)
IO.TRST = RW
''', '''Name decoder; Device p16l8;
PIN 1 = A15; PIN 2 = A14; PIN 5 = !AS; PIN 6 = RW;
PIN 12 = !ROM; PIN 13 = !RAM; PIN 14 = !IO;
ROM = A15 & A14 & AS;
RAM = !A15 & AS;
IO = A15 & !A14 & AS;
IO.oe = RW;
''', False),
    ('counter', HEADER.format(title='Counter with carry') + '''
CHIP COUNT PAL16R4
CLK EN CLR NC NC NC NC NC NC GND
/OE CO NC /Q3 /Q2 /Q1 /Q0 NC NC VCC
EQUATIONS
Q0 := /CLR * (Q0 :+: EN)
Q1 := /CLR * (Q1 :+: EN * Q0)
Q2 := /CLR * Q2 * /(EN * Q0 * Q1)
    + /CLR * /Q2 * EN * Q0 * Q1
/Q3 := CLR + Q3 :*: EN * Q0          ; XNOR binds less tightly than +
CO = Q0 * Q1 * Q2 * Q3 * EN
CO.TRST = VCC
Q0.TRST = OE                            ; the dedicated enable pin
Q0.CLKF = CLK                           ; the dedicated clock pin
''', '''Name counter; Device p16r4;
PIN 1 = CLK; PIN 2 = EN; PIN 3 = CLR; PIN 11 = !OE;
PIN 12 = CO; PIN 14 = !Q3; PIN 15 = !Q2; PIN 16 = !Q1; PIN 17 = !Q0;
Q0.d = !CLR & (Q0 $ EN);
Q1.d = !CLR & (Q1 $ (EN & Q0));
Q2.d = !CLR & (Q2 $ (EN & Q0 & Q1));
Q3.d = (CLR # Q3) $ (EN & Q0);
CO = Q0 & Q1 & Q2 & Q3 & EN;
CO.oe = 'b'1;
''', 'R14=a,R15=b,R16=c,R17=d'),   # bipolar registers start unknown
    ('v10', HEADER.format(title='22V10 with reset and preset') + '''
CHIP V10 AmPAL22V10
PIN 1  CLK
PIN 2  A
PIN 3  B
pin 4  rst                              ; names are not case sensitive
PIN 5  SET
PIN 23 Q0  REGISTERED
PIN 22 /Q1 REGISTERED
PIN 21 Y   COMBINATORIAL
PIN 20 NAME                             ; a CUPL keyword
EQUATIONS
Q0 := A * B
Q0.RSTF = RST
Q0.SETF = SET
Q1 = A + B                              ; registered: declared REGISTERED
Q1.RSTF = RST
Q1.SETF = SET
Q0.TRST = VCC
Q1.TRST = A
Y = A :+: B + NAME
Y.TRST = B
NAME = Q0 :*: Q1
''', '''Name v10; Device p22v10;
PIN 1 = CLK; PIN 2 = A; PIN 3 = B; PIN 4 = RST; PIN 5 = SET;
PIN 23 = Q0; PIN 22 = !Q1; PIN 21 = Y; PIN 20 = N;
Q0.d = A & B; Q1.d = A # B;
Q0.ar = RST; Q1.ar = RST; Q0.sp = SET; Q1.sp = SET;
Q0.oe = 'b'1; Q1.oe = A;
Y = A $ (B # N); Y.oe = B;
N = !(Q0 $ Q1);
''', 'seq'),
    ('gal', HEADER.format(title='GAL16V8 registered mode') + '''
CHIP G GAL16V8B
PIN 1 CLK
PIN 2 D0
PIN 3 D1
PIN 11 /OE
PIN 19 Q0 REG
PIN 18 /Q1 REG
PIN 17 Y
EQUATIONS
Q0 := D0
/Q1 := D1 * Q0
Y = D0 * /D1 + Q1
Y.TRST = D1
Q0.TRST = OE
''', '''Name gal; Device g16v8;
PIN 1 = CLK; PIN 2 = D0; PIN 3 = D1; PIN 11 = !OE;
PIN 19 = Q0; PIN 18 = !Q1; PIN 17 = Y;
Q0.d = D0; !Q1.d = D1 & Q0;
Y = D0 & !D1 # Q1; Y.oe = D1;
''', 'seq'),
    ('global', HEADER.format(title='GLOBAL reset and preset') + '''
CHIP GLB PAL22V10
CLK RST /SET A B NC NC NC NC NC NC GND
NC NC NC NC NC NC NC NC NC /Q1 Q0 VCC
GLOBAL                                  ; the node after the last pin
EQUATIONS
MINIMIZE_OFF
GLOBAL.RSTF = RST
GLOBAL.SETF = SET
Q0 := A * /Q1 + #b0
/Q1 := B :+: Q0
MINIMIZE_ON
''', '''Name global; Device p22v10;
PIN 1 = CLK; PIN 2 = RST; PIN 3 = !SET; PIN 4 = A; PIN 5 = B;
PIN 22 = !Q1; PIN 23 = Q0;
Q0.d = A & !Q1; !Q1.d = B $ Q0;
Q0.ar = RST; Q1.ar = RST; Q0.sp = SET; Q1.sp = SET;
''', 'seq'),
    ('fixed', HEADER.format(title='Always registered outputs') + '''
CHIP FIX PAL16R8
PIN 1 CLK
PIN 2 X
PIN 3 Y
PIN 11 /OE
PIN 12 A        REGISTERED
PIN 13 B        REGISTERED
PIN 14 SPARE                            ; named by no equation
EQUATIONS
/A = /X * /Y                            ; "=" on a registered-only output
B = X :+: A
''', '''Name fixed; Device p16r8;
PIN 1 = CLK; PIN 2 = X; PIN 3 = Y; PIN 11 = !OE; PIN 12 = A; PIN 13 = B;
!A.d = !X & !Y; B.d = X $ A;
''', 'R12=a,R13=b,R14=c,R15=d,R16=e,R17=f,R18=g,R19=h'),
    ('mode', HEADER.format(title='GAL16V8 output read as an input') + '''
CHIP MODE PALCE16V8
; no supply pins in this list
A B C NC NC NC NC NC NC NC NC NC NC IN15 NC NC NC Y
EQUATIONS
Y = A * IN15 + B * /C
''', '''Name mode; Device g16v8ma;
PIN 1 = A; PIN 2 = B; PIN 3 = C; PIN 15 = IN15; PIN 19 = Y;
Y = A & IN15 # B & !C;
''', False),
    ('vector', HEADER.format(title='Vectors') + '''
CHIP VEC PALCE16V8
PIN 1 CLK
PIN 2..4 D[2..0]                        ; pin 2 is D[2]
PIN 7 D2                                ; D[2] is D2_ in the CUPL source
PIN 11 /OE
PIN 19..17 Q[2..0] REGISTERED
PIN 16 /Y
EQUATIONS
Q[2..0] := D[2..0] :+: Q[2..0]
Q[2..0].TRST = OE
Y = /D[1] * D[0] + D2
''', '''Name vector; Device g16v8;
PIN 1 = CLK; PIN 2 = D2_; PIN 3 = D1; PIN 4 = D0; PIN 7 = D2;
PIN 11 = !OE; PIN 19 = Q2; PIN 18 = Q1; PIN 17 = Q0; PIN 16 = !Y;
Q2.d = D2_ $ Q2; Q1.d = D1 $ Q1; Q0.d = D0 $ Q0;
Y = !D1 & D0 # D2;
''', 'R17=a,R18=b,R19=c'),
    ('branches', HEADER.format(title='IF, CASE and STRING') + '''
STRING EN 'A * B'
CHIP BRANCHES PAL16L8
PIN 2 A
PIN 3 B
PIN 4,5 S[1..0]
PIN 6 C
PIN 19 Y
PIN 18 Z
PIN 17 W
EQUATIONS
IF (EN) THEN Y = C
ELSE Y = /C
CASE (S[1..0])
BEGIN
  0: Z = A
  1,2: BEGIN Z = B END
  OTHERWISE: Z = C
END
IF (S[1..0] = #b10) THEN W = VCC
''', '''Name branches; Device p16l8;
PIN 2 = A; PIN 3 = B; PIN 4 = S1; PIN 5 = S0; PIN 6 = C;
PIN 19 = Y; PIN 18 = Z; PIN 17 = W;
Y = A & B & C # !(A & B) & !C;
Z = !S1 & !S0 & A # (S1 $ S0) & B # S1 & S0 & C;
W = S1 & !S0;
''', False),
    # A Moore machine with state assignments; DONE is registered, so it
    # follows the state one clock later.
    ('moore', HEADER.format(title='Moore machine') + '''
CHIP MOORE PAL22V10
PIN 1 CLK
PIN 2 GO
PIN 3 STOP
PIN 14 Q1 REGISTERED
PIN 15 Q0 REGISTERED
PIN 16 BUSY
PIN 17 DONE REGISTERED
STATE
MOORE_MACHINE
START_UP := POWER_UP -> IDLE
DEFAULT_BRANCH HOLD_STATE
IDLE = /Q1 * /Q0
RUN  = /Q1 *  Q0
WAIT =  Q1 * /Q0
IDLE := START -> RUN
RUN  := HALT -> IDLE
     +->        WAIT
WAIT := START -> RUN
IDLE.OUTF = /BUSY * /DONE
RUN.OUTF  =  BUSY * /DONE
WAIT.OUTF =  BUSY *  DONE
CONDITIONS
START = GO * /STOP
HALT  = STOP
SIMULATION
SETF /CLK /GO /STOP
CLOCKF CLK
CHECK IDLE /BUSY /DONE
SETF GO
CLOCKF CLK
CHECK RUN BUSY /DONE
SETF /GO
CLOCKF CLK
CHECK WAIT BUSY /DONE
CLOCKF CLK
CHECK WAIT BUSY DONE
''', '''Name moore; Device p22v10;
PIN 1 = CLK; PIN 2 = GO; PIN 3 = STOP; PIN 14 = Q1; PIN 15 = Q0; PIN 16 = BUSY; PIN 17 = DONE;
Q0.d = !Q1 & !Q0 & GO & !STOP # Q1 & !Q0 & GO & !STOP;
Q1.d = !Q1 & Q0 & !STOP # Q1 & !Q0 & !(GO & !STOP);
BUSY = !Q1 & Q0 # Q1 & !Q0;
DONE.d = Q1 & !Q0;
''', 'seq'),
    # A Mealy machine without state assignments: the state bit goes to the
    # first free registered pin. Y is true after power-up, so its register
    # holds the complement.
    ('mealy', HEADER.format(title='Mealy machine') + '''
CHIP MEALY PAL22V10
PIN 1 CLK
PIN 2 A
PIN 23 Y REGISTERED
STATE
MEALY_MACHINE
START_UP := POWER_UP -> S0
START_UP.OUTF := POWER_UP -> Y
S0 := A -> S1 +-> S0
S1 := A -> S0 +-> S1
S0.OUTF = A -> /Y +-> Y
S1.OUTF = A ->  Y +-> /Y
SIMULATION
SETF /CLK /A
CHECK S0 Y
SETF A
CLOCKF CLK
CHECK S1 /Y
SETF /A
CLOCKF CLK
CHECK S1 /Y
SETF A
CLOCKF CLK
CHECK S0 Y
''', '''Name mealy; Device p22v10;
PIN 1 = CLK; PIN 2 = A; PIN 14 = B; PIN 23 = Y;
B.d = !B & A # B & !A;
!Y.d = !B & A # B & !A;
''', 'seq'),
    # Nine product terms for pin 23 of a 22V10, which has eight: the
    # output is compiled again as its complement, one product term.
    ('polarity', HEADER.format(title='Polarity') + '''
CHIP POLARITY PAL22V10
IN8 IN7 IN6 IN5 IN4 IN3 IN2 IN1 IN0 NC NC GND
NC NC NC NC NC NC NC NC NC /Z Y VCC
EQUATIONS
Y = /IN8 + /IN7 + /IN6 + /IN5 + /IN4 + /IN3 + /IN2 + /IN1 + /IN0
Z = IN8 * IN7 + IN6
''', '''Name polarity; Device p22v10;
PIN 1 = IN8; PIN 2 = IN7; PIN 3 = IN6; PIN 4 = IN5; PIN 5 = IN4; PIN 6 = IN3;
PIN 7 = IN2; PIN 8 = IN1; PIN 9 = IN0; PIN 23 = Y; PIN 22 = !Z;
!Y = IN8 & IN7 & IN6 & IN5 & IN4 & IN3 & IN2 & IN1 & IN0;
Z = IN8 & IN7 # IN6;
''', False),
]

SIMULATION = HEADER.format(title='Simulation') + '''
CHIP SIM PALCE22V10
PIN 1  CLK
PIN 2  A
PIN 3  /B
PIN 4  RST
PIN 23 Q0
PIN 22 /Q1
PIN 21 Y
EQUATIONS
Q0 := A * /Q0
Q0.RSTF = RST
Q1 := Q0
Q1.RSTF = RST
Y = A * B
SIMULATION
TRACE_ON CLK A B Q0 Q1 Y
SETF RST /A /B                          ; reset
CHECK /Q0 /Q1 /Y
SETF /RST A
CLOCKF CLK
CHECK Q0 /Q1 /Y
SETF B
CLOCKF CLK
CHECK Q1 /Q0 Y                          ; Q0 toggles back, Q1 follows
SETF /A SETF A                          ; a level set twice gets two vectors
'''

SIMULATION_VECTORS = '''X001LLL
C100LLH
C110HHL
0010***
0110***
'''

ERRORS = [
    # name, PALASM source, expected error text
    ('undeclared', HEADER.format(title='x') + '''CHIP X PAL16L8
A B NC NC NC NC NC NC NC GND NC NC NC NC NC NC NC NC Y VCC
EQUATIONS
Y = A *
    C
''', "undeclared.pds:11:5: error: 'C' is not declared"),
    ('mach', HEADER.format(title='x') + '''CHIP X MACH111
PIN 2 A
PIN 3 Y
EQUATIONS
Y = A
''', 'is a MACH device'),
    ('short', HEADER.format(title='x') + '''CHIP X PAL16L8
A B NC NC NC NC NC NC NC GND NC NC NC NC NC NC NC Y VCC
EQUATIONS
Y = A
''', 'the pin list has 19 names; the p16l8 has 20 pins'),
    ('nochip', '''PAL16L8
P1
TITLE
A B NC NC NC NC NC NC NC GND NC NC NC NC NC NC NC NC Y VCC
Y = A
''', 'there is no CHIP line'),
    ('ground', HEADER.format(title='x') + '''CHIP X PAL16L8
PIN 10 A
PIN 19 Y
EQUATIONS
Y = A
''', 'pin 10 of the p16l8 is GND'),
    ('missing', HEADER.format(title='x') + '''CHIP X PAL16L8
PIN 2 A
PIN 3 B
PIN 19 Y
EQUATIONS
Y = A B
''', "expected '=' or ':=' after 'B' but found the end of the equations (is an operator missing?)"),
    ('twice', HEADER.format(title='x') + '''CHIP X PAL16L8
PIN 2 A
PIN 19 Y
EQUATIONS
Y = A
/Y = A
''', "'Y' already has an equation (line 11)"),
    ('width', HEADER.format(title='x') + '''CHIP X PAL16L8
PIN 2..4 D[2..0]
PIN 5,6 S[1..0]
PIN 17..19 Y[2..0]
EQUATIONS
Y[2..0] = D[2..0] * S[1..0]
''', 'a vector of 3 bits and one of 2 bits'),
    ('bits', HEADER.format(title='x') + '''CHIP X PAL16L8
PIN 2..4 D[1..0]
PIN 19 Y
EQUATIONS
Y = D[0]
''', '3 pin numbers for 2 bits of D'),
    ('device', HEADER.format(title='x') + '''CHIP X PAL99Z9
PIN 2 A
PIN 19 Y
EQUATIONS
Y = A
''', "the device 'PAL99Z9' is not in the library"),
    ('longname', HEADER.format(title='x') + '''CHIP X PAL16L8
A[000000000000000000000000000000000000] B NC NC NC NC NC NC NC GND NC NC NC NC NC NC NC NC Y VCC
EQUATIONS
Y = B
''', 'is longer than 31 characters'),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', required=True, type=Path)
    parser.add_argument('--library', required=True, type=Path)
    args = parser.parse_args()
    suffix = '.exe' if os.name == 'nt' else ''
    tool = {name: str(args.bin.resolve() / (name + suffix))
            for name in ('cupl', 'jedcompare')}
    library = str(args.library.resolve())
    checks = 0

    def run(command, cwd, expected=0):
        nonlocal checks
        result = subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=120)
        output = result.stdout + result.stderr
        assert result.returncode == expected, (command, result.returncode, output[-4000:])
        checks += 1
        return output

    with tempfile.TemporaryDirectory(prefix='fusecraft palasm ') as directory:
        root = Path(directory)
        for name, palasm, cupl, sequential in CASES:
            print(f'Checking {name}', flush=True)
            work = root / name
            (work / 'cupl').mkdir(parents=True)
            (work / f'{name}.pds').write_text(palasm)
            (work / 'cupl' / f'{name}.pld').write_text(
                'PartNo; Revision; Date; Designer; Company; Assembly; Location;\n' + cupl)
            run([tool['cupl'], '-j', '-u', library, f'{name}.pds'], work)
            assert (work / f'{name}.cupl').is_file(), name
            run([tool['cupl'], '-j', '-u', library, f'{name}.pld'], work / 'cupl')
            device = next(line.split()[1].rstrip(';')
                          for line in (work / f'{name}.cupl').read_text().splitlines()
                          if line.startswith('Device'))
            compare = [tool['jedcompare'], '-u', library, '-d', device]
            if sequential:
                compare.append('--sequential')
            if sequential not in (False, 'seq'):
                compare += ['--preload-left', sequential, '--preload-right', sequential]
            run(compare + [str(work / f'{name}.jed'), str(work / 'cupl' / f'{name}.jed')], work)

        print('Checking diagnostics', flush=True)
        for name, palasm, message in ERRORS:
            work = root / 'errors'
            work.mkdir(exist_ok=True)
            (work / f'{name}.pds').write_text(palasm)
            output = run([tool['cupl'], '-j', '-u', library, f'{name}.pds'], work, expected=1)
            assert message in output, (name, output)
            assert not (work / f'{name}.jed').exists(), name

        print('Checking options and neighbouring files', flush=True)
        work = root / 'options'
        work.mkdir()
        source = CASES[0][1]
        (work / 'design.pds').write_text(source)
        (work / 'design.pld').write_text('Unrelated CUPL source; preserve it.\n')
        output = run([tool['cupl'], '-jc', '-u', library, 'design.pds'], work)
        assert '-c is ignored' in output, output
        assert (work / 'design.pds').read_text() == source
        assert (work / 'design.pld').read_text() == 'Unrelated CUPL source; preserve it.\n'
        assert (work / 'design.jed').is_file()
        # The device on the command line replaces the one of the CHIP line.
        run([tool['cupl'], '-j', '-u', library, 'g16v8', 'design.pds'], work)
        assert 'Device   g16v8;' in (work / 'design.cupl').read_text()
        assert 'g16v8' in (work / 'design.jed').read_text()
        # A keyword used as a name is renamed with a warning.
        output = run([tool['cupl'], '-j', '-u', library, str(root / 'v10' / 'v10.pds')], work)
        assert "'NAME' is a CUPL keyword" in output, output
        # A pin that no equation names stays out of the CUPL source.
        assert '/* PIN 14 = SPARE; not used */' in (root / 'fixed' / 'fixed.cupl').read_text()

        # The STATE designs pass the checks of their SIMULATION sections.
        for name in ('moore', 'mealy'):
            output = run([tool['cupl'], '-jas', '-u', library, f'{name}.pds'], root / name)
            assert 'Error Code = 0' in output and 'user expected' not in output, output
            vectors = (root / name / f'{name}.si').read_text().split('VECTORS:')[1]
            assert 'H' in vectors and 'L' in vectors, vectors
        assert 'PIN 14 = STATE_BIT0;' in (root / 'mealy' / 'mealy.cupl').read_text()
        # The output that overflowed is written as its complement.
        output = run([tool['cupl'], '-j', '-u', library, 'polarity.pds'], root / 'polarity')
        assert 'retrying with the complement of Y.' in output, output
        polarity = (root / 'polarity' / 'polarity.cupl').read_text()
        assert 'Y is written as the complement of its equation' in polarity, polarity
        assert 'Z is written' not in polarity, polarity
        # A registered output is not complemented: its reset and power-up
        # state would change. Its overflow is reported.
        work = root / 'overflow'
        work.mkdir()
        registered = CASES[-1][1].replace('IN8 IN7', 'CLK IN7').replace('/IN8 +', '/CLK +')
        registered = registered.replace('IN8 * IN7', 'IN7').replace('Y = ', 'Y := ')
        (work / 'overflow.pds').write_text(registered)
        output = run([tool['cupl'], '-j', '-u', library, 'overflow.pds'], work, expected=1)
        assert 'excessive number of product terms' in output and 'Y' in output, output
        assert 'complement of' not in output, output
        assert not (work / 'overflow.jed').exists()

        print('Checking SIMULATION sections', flush=True)
        work = root / 'simulation'
        work.mkdir()
        (work / 'sim.pds').write_text(SIMULATION)
        output = run([tool['cupl'], '-jas', '-u', library, 'sim.pds'], work)
        vectors = (work / 'sim.si').read_text()
        assert vectors.startswith('/* Test vectors from the SIMULATION section of sim.pds'), vectors
        assert vectors.split('VECTORS:\n')[1] == SIMULATION_VECTORS, vectors
        assert 'user expected' not in output and 'Error Code = 0' in output, output
        # A wrong CHECK is reported by the simulator.
        (work / 'sim.pds').write_text(SIMULATION.replace('CHECK Q1 /Q0 Y', 'CHECK Q1 Q0 Y'))
        output = run([tool['cupl'], '-jas', '-u', library, 'sim.pds'], work, expected=1)
        assert 'user expected (H) for Q0' in output, output
        # A section that cannot be translated removes the vectors cupl wrote.
        (work / 'sim.pds').write_text(SIMULATION.replace('CLOCKF CLK\nCHECK Q1',
                                                         'FOR I := 1 TO 2 DO\nCHECK Q1'))
        output = run([tool['cupl'], '-j', '-u', library, 'sim.pds'], work)
        assert 'uses FOR, which is not translated' in output, output
        assert not (work / 'sim.si').exists()
        # A .si file that cupl did not write is left alone.
        (work / 'sim.si').write_text('Own vectors\n')
        (work / 'sim.pds').write_text(SIMULATION)
        output = run([tool['cupl'], '-j', '-u', library, 'sim.pds'], work)
        assert 'was not written by cupl' in output, output
        assert (work / 'sim.si').read_text() == 'Own vectors\n'
    print(f'{checks} PALASM checks passed')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
