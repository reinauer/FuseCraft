#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compile GALasm designs and prove them equal to CUPL designs.

Three kinds of checks, none of which needs third-party files:
  * hand-written GALasm designs compiled next to the same designs in CUPL;
  * round trips: CUPL designs for the GAL16V8, GAL20V8, GAL22V10 and
    GAL20RA10 (the repository's own and seeded random ones) are compiled,
    written as GALasm by jed2pld --format=galette, compiled again from
    that GALasm and compared with the original fuse maps;
  * diagnostics, and that no CUPL source is taken for GALasm.
"""
import argparse
import json
import os
from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent

CASES = [
    # name, GALasm source, CUPL source, and whether the comparison is sequential
    ('simple', '''; comments and blank lines may come before the GAL
GAL16V8
Decoder1        ; the signature is the first 8 bytes of this line

A15 A14 A13 /AS RW  NC  NC  NC  NC  GND
NC  /ROM /RAM /IO Y1 NC NC NC VCC_OK VCC

ROM = A15 * A14 * AS            ; active low, as the pin list says
RAM = /A15 & AS                 ; & is AND as well
/IO = A15 * /A14 * AS
    + RW                        ; an equation goes on while an operator follows
Y1 = A13 # !RW                  ; # is OR and ! is NOT
VCC_OK = VCC

DESCRIPTION
Address decoder with active-low outputs.
''', '''Name simple; Device g16v8;
PIN 1 = A15; PIN 2 = A14; PIN 3 = A13; PIN 4 = !AS; PIN 5 = RW;
PIN 12 = !ROM; PIN 13 = !RAM; PIN 14 = !IO; PIN 15 = Y1; PIN 19 = VCC_OK;
ROM = A15 & A14 & AS;
RAM = !A15 & AS;
IO = !(A15 & !A14 & AS # RW);
Y1 = A13 # !RW;
VCC_OK = 'b'1;
''', False),
    ('complex', '''GAL16V8
TRI

I0 I1 I2 I3 NC NC NC NC NC GND
NC Y0 Y1 Y2 BUS IN16 Y3 Y4 NC VCC

Y0.T = I0 * I1
Y0.E = I2
Y1.T = /I3                      ; .T without .E: always enabled
Y2 = I0 + IN16                  ; pin 16 as an input needs the complex mode
/BUS.T = I1 * I2
BUS.E = /I3
Y3 = Y1 * I0                    ; outputs read back
Y4 = Y2 * I1
''', '''Name complex; Device g16v8;
PIN 1 = I0; PIN 2 = I1; PIN 3 = I2; PIN 4 = I3;
PIN 12 = Y0; PIN 13 = Y1; PIN 14 = Y2; PIN 15 = BUS; PIN 16 = IN16;
PIN 17 = Y3; PIN 18 = Y4;
Y0 = I0 & I1; Y0.oe = I2;
Y1 = !I3;
Y2 = I0 # IN16;
!BUS = I1 & I2; BUS.oe = !I3;
Y3 = Y1 & I0;
Y4 = Y2 & I1;
''', True),
    ('registered', '''GAL16V8
COUNTER

Clock EN CLR NC NC NC NC NC NC GND
/OE Q0 Q1 /Q2 Q3 CO Y NC NC VCC

Q0.R = /CLR * EN * /Q0 + /CLR * /EN * Q0
Q1.R = /CLR * EN * Q0 * /Q1 + /CLR * Q1 * /Q0 + /CLR * Q1 * /EN
Q2.R = /CLR * EN * Q0 * Q1 * /Q2
     + /CLR * Q2 * /Q0 + /CLR * Q2 * /Q1 + /CLR * Q2 * /EN
/Q3.R = CLR + EN * Q0 * Q1 * Q2 * Q3
      + /Q3 * /EN + /Q3 * /Q0 + /Q3 * /Q1 + /Q3 * /Q2
CO.T = Q0 * Q1 * Q2 * /Q3
CO.E = EN
Y = Q0 + Q1                     ; a plain output is always enabled
DESCRIPTION
''', '''Name registered; Device g16v8;
PIN 1 = Clock; PIN 2 = EN; PIN 3 = CLR; PIN 11 = !OE;
PIN 12 = Q0; PIN 13 = Q1; PIN 14 = !Q2; PIN 15 = Q3; PIN 16 = CO; PIN 17 = Y;
Q0.d = !CLR & (Q0 $ EN);
Q1.d = !CLR & (Q1 $ (EN & Q0));
Q2.d = !CLR & (Q2 $ (EN & Q0 & Q1));
!Q3.d = CLR # (!Q3 $ (EN & Q0 & Q1 & Q2));
CO = Q0 & Q1 & Q2 & !Q3; CO.oe = EN;
Y = Q0 # Q1;
''', True),
    ('gal20v8', '''GAL20V8
V8

CLK A B C D NC NC NC NC NC NC GND
/OE K Q0 /Q1 Y0 Y1 Y2 Y3 Y4 Q2 NC VCC

Q0.R = A * B + Q1
Q1.R = Q0 * C                   ; Q1 is active low
Q2.R = /Q2 * D
Y0.T = A * K
Y0.E = B
Y1 = C + /D
Y2 = K * Q2
Y3 = Q0 * Q2
/Y4 = Y1 * A
''', '''Name gal20v8; Device g20v8;
PIN 1 = CLK; PIN [2..5] = [A, B, C, D]; PIN 13 = !OE; PIN 14 = K;
PIN 15 = Q0; PIN 16 = !Q1; PIN 17 = Y0; PIN 18 = Y1; PIN 19 = Y2; PIN 20 = Y3;
PIN 21 = Y4; PIN 22 = Q2;
Q0.d = A & B # Q1;
Q1.d = Q0 & C;
Q2.d = !Q2 & D;
Y0 = A & K; Y0.oe = B;
Y1 = C # !D;
Y2 = K & Q2;
Y3 = Q0 & Q2;
!Y4 = Y1 & A;
''', True),
    ('gal22v10', '''GAL22V10
V10 Test

Clock A B C D Rst Set NC NC NC NC GND
NC Q0 /Q1 Q2 /Y Z Q3 NC NC NC NC VCC

; The register of a GAL22V10 is read in front of the output's polarity:
; Q2 below reads Q2's register, which is the complement of pin 16.
Q0.R = A * B + /Q0 * C
/Q1.R = Q0 * D + Q1 * /A        ; active low twice: an active-high output
/Q2.R = Q0 * Q1 + Q2 * /B       ; active low
Q2.E = /C
Q3.R = Q2 + /Q3 * D
Y.T = A + B
Y.E = C
Z = /A & B # Q2
AR = Rst * A
SP = Set
DESCRIPTION
Feedback of active-low registers.
''', '''Name gal22v10; Device g22v10;
PIN 1 = Clock; PIN 2 = A; PIN 3 = B; PIN 4 = C; PIN 5 = D; PIN 6 = Rst; PIN 7 = Set;
PIN 14 = Q0; PIN 15 = !Q1; PIN 16 = Q2; PIN 17 = !Y; PIN 18 = Z; PIN 19 = Q3;
Q0.d = A & B # !Q0 & C;
!Q1.d = Q0 & D # Q1 & !A;
!Q2.d = Q0 & Q1 # !Q2 & !B;
Q2.oe = !C;
Q3.d = !Q2 # !Q3 & D;
Y = A # B; Y.oe = C;
Z = !A & B # !Q2;
[Q0, Q1, Q2, Q3].ar = Rst & A;
[Q0, Q1, Q2, Q3].sp = Set;
''', True),
    ('gal20ra10', '''GAL20RA10
RA10

/PL C1 C2 A B R S E NC NC NC GND
/OE Q0 /Q1 Q2 Y NC NC NC NC NC NC VCC

Q0.R = A * /Q0 + B
Q0.CLK = C1
Q0.ARST = R
Q0.APRST = S
/Q1.R = Q0
Q1.CLK = C2
Q1.E = E
Q2.R = Q1 + A
Q2.CLK = /C1
Y.T = A * B
Y.E = /E
''', '''Name gal20ra10; Device g20ra10;
PIN 2 = C1; PIN 3 = C2; PIN 4 = A; PIN 5 = B; PIN 6 = R; PIN 7 = S; PIN 8 = E;
PIN 14 = Q0; PIN 15 = !Q1; PIN 16 = Q2; PIN 17 = Y;
Q0.d = A & !Q0 # B; Q0.ck = C1; Q0.ar = R; Q0.ap = S;
!Q1.d = Q0; Q1.ck = C2; Q1.oe = E;
Q2.d = Q1 # A; Q2.ck = !C1;
Y = A & B; Y.oe = !E;
''', True),
    ('names', '''GAL16V8
;signature with a semicolon is not a comment

clk Name 12 a A long_galette_name NC NC NC GND
NC y Y z NC NC NC NC NC VCC

y = Name * /12          ; a CUPL keyword and a name without a letter
Y = a + A               ; names are case sensitive
z = long_galette_name
''', '''Name names; Device g16v8;
PIN 2 = Name_; PIN 3 = P12; PIN 4 = a; PIN 5 = A; PIN 6 = long_galette_name;
PIN 12 = y; PIN 13 = Y; PIN 14 = z;
y = Name_ & !P12;
Y = a # A;
z = long_galette_name;
''', False),
]

PIN_LIST = {
    16: ('A B C D E F G H I GND', 'J O1 O2 O3 O4 O5 O6 O7 O8 VCC'),
    20: ('A B C D E F G H I J K GND', 'L O1 O2 O3 O4 O5 O6 O7 O8 O9 O10 VCC'),
}

ERRORS = [
    # name, GALasm source, expected message
    ('undeclared', 'GAL16V8\nSIG\n\n' + PIN_LIST[16][0] + '\n' + PIN_LIST[16][1] +
     '\n\nO1 = A *\n     X\n', 'undeclared.pld:8:6: error: \'X\' is not the name of a pin'),
    ('short', 'GAL16V8\nSIG\nA B C\nO1 = A\n',
     'expected the name of pin 5 but found \'=\''),
    ('power', 'GAL16V8\nSIG\nA B C D E F G H I J K L M N O P Q R S VCC\nO1 = A\n',
     'pin 10 of the GAL16V8 is GND; name it so'),
    ('twice', 'GAL16V8\nSIG\n' + PIN_LIST[16][0] + '\n' + PIN_LIST[16][1] +
     '\nO1 = A\n/O1 = B\n', "'O1' already has an equation (line 5)"),
    ('input', 'GAL16V8\nSIG\n' + PIN_LIST[16][0] + '\n' + PIN_LIST[16][1] +
     '\nA = B\n', "pin 1 ('A') of the GAL16V8 is an input"),
    ('enable', 'GAL16V8\nSIG\n' + PIN_LIST[16][0] + '\n' + PIN_LIST[16][1] +
     '\nO1 = A\nO1.E = B\n', "'O1.E' needs a tristate (.T) or registered (.R) output"),
    ('regenable', 'GAL16V8\nSIG\n' + PIN_LIST[16][0] + '\n' + PIN_LIST[16][1] +
     '\nO1.R = A\nO1.E = B\n', 'the registered outputs of the GAL16V8 are enabled by pin 11'),
    ('clock', 'GAL22V10\nSIG\n' + PIN_LIST[20][0] + '\n' + PIN_LIST[20][1] +
     '\nO1.R = A\nO1.CLK = B\n', '.CLK is a suffix of the GAL20RA10, not of the GAL22V10'),
    ('raclock', 'GAL20RA10\nSIG\n' + PIN_LIST[20][0] + '\n' + PIN_LIST[20][1] +
     '\nO1.R = B\n', "the registered output 'O1' needs a clock"),
    ('preload', 'GAL20RA10\nSIG\n' + PIN_LIST[20][0] + '\n' + PIN_LIST[20][1] +
     '\nO1 = A\n', "pin 1 ('A') of the GAL20RA10 is the preload input /PL"),
    ('regclock', 'GAL16V8\nSIG\n' + PIN_LIST[16][0] + '\n' + PIN_LIST[16][1] +
     '\nO1.R = A\n', "pin 1 ('A') of the GAL16V8 in its registered mode is the clock"),
    ('complexpin', 'GAL16V8\nSIG\n' + PIN_LIST[16][0] + '\n' + PIN_LIST[16][1] +
     '\nO2.T = O1\n', "pin 12 ('O1') cannot be read in the complex mode of the GAL16V8"),
    ('parens', 'GAL16V8\nSIG\n' + PIN_LIST[16][0] + '\n' + PIN_LIST[16][1] +
     '\nO1 = (A + B) * C\n', 'GALasm equations have no parentheses'),
    ('constant', 'GAL16V8\nSIG\n' + PIN_LIST[16][0] + '\n' + PIN_LIST[16][1] +
     '\nO1 = A + VCC\n', 'VCC stands only alone on the right side of an equation'),
    ('nc', 'GAL16V8\nSIG\nA B C D E F G H NC GND\nJ O1 O2 O3 O4 O5 O6 O7 O8 VCC\nO1 = NC\n',
     'NC marks a pin that is not connected'),
    ('arsum', 'GAL22V10\nSIG\n' + PIN_LIST[20][0] + '\n' + PIN_LIST[20][1] +
     '\nO1.R = B\nAR = B + C\n', "AR is a single product term; it cannot have '+'"),
    ('ar16', 'GAL16V8\nSIG\n' + PIN_LIST[16][0] + '\n' + PIN_LIST[16][1] +
     '\nAR = B\n', "the GAL16V8 has no AR equation; that is the GAL22V10's"),
    ('suffix', 'GAL16V8\nSIG\n' + PIN_LIST[16][0] + '\n' + PIN_LIST[16][1] +
     '\nO1.t = A\n', "suffixes are written in capitals: '.t'"),
    ('missing', 'GAL16V8\nSIG\n' + PIN_LIST[16][0] + '\n' + PIN_LIST[16][1] +
     '\nO1 = A B\n', "expected '=' after 'B' but found the end of the file"),
    ('rhs', 'GAL16V8\nSIG\n' + PIN_LIST[16][0] + '\n' + PIN_LIST[16][1] +
     '\nO1 = A\nO2 = B.T\n', 'a suffix is written only on the left side of an equation'),
    ('duplicate', 'GAL16V8\nSIG\nA B C D A F G H I GND\n' + PIN_LIST[16][1] + '\nO1 = A\n',
     "'A' is already the name of pin 1"),
]

# Text that a GALasm detector must not take for GALasm, besides the
# CUPL sources of the repository and of the tests.
NOT_GALASM = [
    '/* GAL16V8 */\nName x; Device g16v8;\nPIN 2 = a; PIN 19 = y;\ny = a;\n',
    'Device g16v8; Name x;\nPIN 2 = a; PIN 19 = y; y = a;\n',
    'GAL16V8 Name x;\n',
    '// GAL22V10\nName x; Device g22v10;\n',
    'Name GAL16V8;\nDevice g16v8;\n',
    'GAL16V8A\n',
    '',
]


# ---------------------------------------------------------------------------
# Random CUPL designs for the round trips

FAMILIES = {
    # device, GALasm chip, dedicated inputs, outputs, kinds of outputs
    'g16v8-simple': ('g16v8', 'GAL16V8', [1, 2, 3, 4, 5, 6, 7, 8, 9, 11],
                     [12, 13, 14, 17, 18, 19], 'comb'),
    'g16v8-complex': ('g16v8', 'GAL16V8', [1, 2, 3, 4, 5, 6, 7, 8, 9, 11],
                      [13, 14, 15, 16, 17, 18], 'oe'),
    'g16v8-registered': ('g16v8', 'GAL16V8', [2, 3, 4, 5, 6, 7, 8, 9],
                         [12, 13, 14, 15, 16, 17, 18, 19], 'reg'),
    'g20v8-complex': ('g20v8', 'GAL20V8', [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 14, 23],
                      [16, 17, 18, 19, 20, 21], 'oe'),
    'g20v8-registered': ('g20v8', 'GAL20V8', [2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 14, 23],
                         [15, 16, 17, 18, 19, 20, 21, 22], 'reg'),
    'g22v10': ('g22v10', 'GAL22V10', [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13],
               [14, 15, 16, 17, 18, 19, 20, 21, 22, 23], 'v10'),
    'g20ra10': ('g20ra10', 'GAL20RA10', [2, 3, 4, 5, 6, 7, 8, 9, 10, 11],
                [14, 15, 16, 17, 18, 19, 20, 21, 22, 23], 'ra10'),
}


def random_design(rng, family):
    device, chip, inputs, outputs, kind = FAMILIES[family]
    used_inputs = rng.sample(inputs, rng.randint(3, min(6, len(inputs))))
    used_outputs = rng.sample(outputs, rng.randint(2, min(5, len(outputs))))
    lines = [f'Name original; Device {device};']
    names = {}
    for pin in sorted(used_inputs + used_outputs):
        names[pin] = f'S{pin}'
        polarity = '!' if pin in used_outputs and rng.random() < 0.4 else ''
        lines.append(f'PIN {pin} = {polarity}S{pin};')
    registered = {p for p in used_outputs
                  if kind == 'reg' or (kind in ('v10', 'ra10') and rng.random() < 0.6)}
    enabled = {p for p in used_outputs if kind != 'comb' and
               (p not in registered or kind in ('v10', 'ra10')) and rng.random() < 0.4}
    # Outputs read back: registers, which the GALs read in front of the pin
    # (but a GAL20RA10 reads its pins), and outputs that are always enabled.
    # Combinational outputs read only earlier ones, so that there are no loops.
    def readable_output(pin):
        if kind == 'comb' or (pin in enabled and (pin not in registered or kind == 'ra10')):
            return False
        return True

    def sop(readable, products=4, width=3):
        terms = []
        for _ in range(rng.randint(1, products)):
            lits = rng.sample(readable, rng.randint(1, min(width, len(readable))))
            terms.append(' & '.join(('!' if rng.random() < 0.4 else '') + n for n in lits))
        return ' # '.join(terms)

    def product():
        lits = rng.sample([names[p] for p in used_inputs], rng.randint(1, 2))
        return ' & '.join(('!' if rng.random() < 0.4 else '') + n for n in lits)

    for index, pin in enumerate(used_outputs):
        name = names[pin]
        negate = '!' if rng.random() < 0.4 else ''
        readable = [names[p] for p in used_inputs]
        readable += [names[p] for k, p in enumerate(used_outputs) if readable_output(p) and
                     (p in registered or pin in registered or k < index)]
        if pin in registered:
            lines.append(f'{negate}{name}.d = {sop(readable)};')
            if kind == 'ra10':
                lines.append(f'{name}.ck = {product()};')
                if rng.random() < 0.3:
                    lines.append(f'{name}.ar = {product()};')
                if rng.random() < 0.3:
                    lines.append(f'{name}.ap = {product()};')
        else:
            lines.append(f'{negate}{name} = {sop(readable, products=3 if kind == "ra10" else 4)};')
        if pin in enabled:
            lines.append(f'{name}.oe = {product()};')
    if kind == 'v10' and registered:
        regs = ', '.join(names[p] for p in sorted(registered))
        if rng.random() < 0.5:
            lines.append(f'[{regs}].ar = {product()};')
        if rng.random() < 0.5:
            lines.append(f'[{regs}].sp = {product()};')
    return chip, device, bool(registered), '\n'.join(lines) + '\n'


def repository_plds():
    """The repository's .pld files, in a fixed order. Build trees in it (a
    CMakeCache.txt; CI builds in ROOT/build) are skipped: they hold copies
    of the sources, such as the help's examples, and files that tests
    running at the same time write and remove."""
    found = []
    for directory, subdirectories, files in os.walk(ROOT):
        if 'CMakeCache.txt' in files and Path(directory) != ROOT:
            subdirectories[:] = []
            continue
        subdirectories[:] = [d for d in subdirectories if d not in ('third_party', '.git')]
        found += [Path(directory) / f for f in files if f.endswith('.pld')]
    return sorted(found)


def repository_designs():
    """The repository's CUPL designs for the four GALs."""
    found = []
    for path in repository_plds():
        text = path.read_text(errors='replace')
        match = re.search(r'^\s*device\s+([A-Za-z0-9_]+)', text, re.I | re.M)
        if not match:
            continue
        device = match.group(1).lower()
        chip = {'g16v8': 'GAL16V8', 'g16v8a': 'GAL16V8', 'g16v8ma': 'GAL16V8',
                'g16v8ms': 'GAL16V8', 'g16v8as': 'GAL16V8', 'g20v8': 'GAL20V8',
                'g20v8a': 'GAL20V8', 'g20v8ma': 'GAL20V8', 'g20v8ms': 'GAL20V8',
                'g20v8as': 'GAL20V8', 'g22v10': 'GAL22V10',
                'g20ra10': 'GAL20RA10'}.get(device)
        if chip:
            found.append((path, chip, device))
    return found


def cupl_sources():
    """CUPL sources of the repository and of the defect tests."""
    for path in repository_plds():
        yield str(path.relative_to(ROOT)), path.read_bytes()
    for path in sorted((ROOT / 'tests' / 'defects').glob('*.json')):
        case = json.loads(path.read_text(encoding='utf-8-sig'))
        for index, variant in enumerate(case.get('variants', [])):
            for key in ('source', 'reference'):
                if isinstance(variant.get(key), str):
                    yield f'{path.name}:{index}:{key}', variant[key].encode()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', required=True, type=Path)
    parser.add_argument('--library', required=True, type=Path)
    parser.add_argument('--random', type=int, default=24,
                        help='random designs for each family (default 24)')
    parser.add_argument('--seed', type=int, default=1986)
    parser.add_argument('--detect', required=True, type=Path,
                        help='galasm_detect_test, which prints the files taken for GALasm')
    parser.add_argument('--corpus', type=Path, action='append', default=[],
                        help='a folder of further CUPL sources that must not be taken for GALasm')
    args = parser.parse_args()
    suffix = '.exe' if os.name == 'nt' else ''
    tool = {name: str(args.bin.resolve() / (name + suffix))
            for name in ('cupl', 'jedcompare', 'jed2pld')}
    library = str(args.library.resolve())
    checks = 0

    def run(command, cwd, expected=0):
        nonlocal checks
        result = subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=120)
        output = result.stdout + result.stderr
        assert result.returncode == expected, (command, result.returncode, output[-4000:])
        checks += 1
        return output

    def compare(device, left, right, sequential, cwd):
        """Prove two fuse maps equal: combinationally, else by matching their
        registers (any number of inputs), else by exploring their states."""
        nonlocal checks
        command = [tool['jedcompare'], '-u', library, '-d', device]
        modes = ([], ['--registers'], ['--sequential']) if sequential else ([],)
        for mode in modes:
            result = subprocess.run(command + mode + [str(left), str(right)], cwd=cwd,
                                    capture_output=True, text=True, timeout=300)
            output = result.stdout + result.stderr
            assert result.returncode in (0, 2), (command + mode, output[-4000:])
            if result.returncode == 0:
                checks += 1
                return output
        raise AssertionError((command, 'inconclusive', output[-4000:]))

    with tempfile.TemporaryDirectory(prefix='fusecraft galasm ') as directory:
        root = Path(directory)

        print('Checking hand-written designs', flush=True)
        for name, galasm, cupl, sequential in CASES:
            work = root / name
            (work / 'cupl').mkdir(parents=True)
            (work / f'{name}.pld').write_text(galasm)
            (work / 'cupl' / f'{name}.pld').write_text(
                'PartNo; Revision; Date; Designer; Company; Assembly; Location;\n' + cupl)
            output = run([tool['cupl'], '-j', '-u', library, f'{name}.pld'], work)
            assert f'Translating GALasm design {name}.pld' in output, output
            assert (work / f'{name}.cupl').is_file(), name
            assert (work / f'{name}.pld').read_text() == galasm, name
            run([tool['cupl'], '-j', '-u', library, f'{name}.pld'], work / 'cupl')
            device = next(line.split()[1].rstrip(';')
                          for line in (work / f'{name}.cupl').read_text().splitlines()
                          if line.startswith('Device'))
            compare(device, work / f'{name}.jed', work / 'cupl' / f'{name}.jed', sequential, work)

        # The signature line becomes the user signature of the JEDEC file.
        cupl = (root / 'simple' / 'simple.cupl').read_text()
        assert 'PartNo   Decoder1;' in cupl, cupl
        assert 'Device   g16v8;' in cupl, cupl
        assert 'DESCRIPTION\nAddress decoder with active-low outputs.' in cupl, cupl
        assert 'PIN 13 = !RAM;' in cupl, cupl
        signature = run([tool['jed2pld'], '-s', '--format=galette', '-d', 'GAL16V8', '-o', '-',
                         'simple.jed'], root / 'simple')
        assert signature.splitlines()[1] == 'Decoder1', signature
        names = run([tool['cupl'], '-j', '-u', library, 'names.pld'], root / 'names')
        assert "'Name' is a CUPL keyword; pin 2 is called 'Name_'" in names, names
        assert "pin 3 ('12') is called 'P12'" in names, names
        assert 'the signature has characters that a CUPL header cannot hold' in names, names
        assert 'PartNo    signatu;' in (root / 'names' / 'names.cupl').read_text()
        v10 = (root / 'gal22v10' / 'gal22v10.cupl').read_text()
        # the register of the active-low Q2, read in front of its polarity
        assert 'Z = !A & B # !Q2;' in v10, v10
        assert 'Q3.ar = Rst & A;' in v10 and 'Q0.sp = Set;' in v10, v10
        # The device on the command line replaces the GAL of the source.
        run([tool['cupl'], '-j', '-u', library, 'g16v8a', 'simple.pld'], root / 'simple')
        assert 'Device   g16v8a;' in (root / 'simple' / 'simple.cupl').read_text()

        print('Checking round trips through jed2pld --format=galette', flush=True)
        designs = []
        # Named by their paths: designs in two folders may share a name,
        # and on Windows and macOS names that differ in case are one folder.
        for path, chip, device in repository_designs():
            designs.append((path.relative_to(ROOT).with_suffix('').as_posix(), chip, device,
                            None, path))
        rng = random.Random(args.seed)
        for family in FAMILIES:
            for index in range(args.random):
                chip, device, sequential, text = random_design(rng, family)
                designs.append((f'random/{family}-{index}', chip, device, text, None))
        counts = {'compared': 0, 'not compiled': 0, 'refused by jed2pld': 0, 'not provable': 0}
        refusals = {}
        unprovable = []
        for name, chip, device, text, path in designs:
            work = root / 'roundtrip' / (name if path is None else 'repository/' + name)
            work.mkdir(parents=True)
            original = work / 'original.pld'
            if path is not None:
                original.write_bytes(path.read_bytes())
                for include in path.parent.glob('*.inc'):
                    (work / include.name).write_bytes(include.read_bytes())
            else:
                original.write_text(
                    'PartNo; Revision; Date; Designer; Company; Assembly; Location;\n' + text)
            # A Latin-1 design (tests/new_simulation/quirks.pld) has its
            # messages quote Latin-1 text.
            result = subprocess.run([tool['cupl'], '-j', '-u', library, 'original.pld'],
                                    cwd=work, capture_output=True, text=True,
                                    errors='replace', timeout=120)
            # the JEDEC file is named after the Name of the design
            jeds = list(work.glob('*.jed'))
            if len(jeds) == 1 and jeds[0].name != 'original.jed':
                jeds[0].rename(work / 'original.jed')
            if result.returncode or not (work / 'original.jed').is_file():
                # random designs that do not fit, and repository designs that
                # are not meant to compile on their own
                counts['not compiled'] += 1
                continue
            result = subprocess.run([tool['jed2pld'], '-s', '--format=galette', '-d', chip,
                                     '-o', 'galette.pld', 'original.jed'],
                                    cwd=work, capture_output=True, text=True, timeout=120)
            if result.returncode:
                counts['refused by jed2pld'] += 1
                reason = (result.stdout + result.stderr).strip().splitlines()[-1]
                refusals[reason] = refusals.get(reason, 0) + 1
                continue
            output = run([tool['cupl'], '-j', '-u', library, 'galette.pld'], work)
            assert 'Translating GALasm design galette.pld' in output, output
            compiled = next(line.split()[1].rstrip(';')
                            for line in (work / 'galette.cupl').read_text().splitlines()
                            if line.startswith('Device'))
            jed = (work / 'original.jed').read_text(errors='replace')
            # outputs read back need the sequential comparison as well
            sequential = True
            try:
                compare(compiled, work / 'original.jed', work / 'galette.jed', sequential, work)
            except AssertionError as error:
                # a design that cannot be proved equal to itself (an
                # unstable latch) cannot be proved equal to its round trip
                if 'inconclusive' in str(error.args[0][1:2]):
                    try:
                        compare(compiled, work / 'original.jed', work / 'original.jed',
                                sequential, work)
                    except AssertionError:
                        counts['not provable'] += 1
                        unprovable.append(name)
                        continue
                print((work / 'galette.pld').read_text(), (work / 'galette.cupl').read_text(),
                      file=sys.stderr)
                raise
            assert jed
            counts['compared'] += 1
        print('Round trips: ' + ', '.join(f'{v} {k}' for k, v in counts.items()), flush=True)
        if unprovable:
            print('  not provable even against themselves: ' + ', '.join(unprovable))
        for reason, count in sorted(refusals.items()):
            print(f'  {count} refused: {reason}')
        assert counts['compared'] >= len(designs) // 2, counts

        print('Checking diagnostics', flush=True)
        work = root / 'errors'
        work.mkdir()
        for name, galasm, message in ERRORS:
            (work / f'{name}.pld').write_text(galasm)
            output = run([tool['cupl'], '-j', '-u', library, f'{name}.pld'], work, expected=1)
            assert message in output, (name, output)
            assert not (work / f'{name}.jed').exists(), name

        print('Checking that CUPL sources are not taken for GALasm', flush=True)
        work = root / 'cupl'
        work.mkdir()
        sources = list(cupl_sources())
        sources += [(f'not-galasm-{i}', text.encode()) for i, text in enumerate(NOT_GALASM)]
        paths = []
        for index, (label, data) in enumerate(sources):
            path = work / f'{index}.pld'
            path.write_bytes(data)
            paths.append(str(path))
        for folder in args.corpus:
            paths += [str(p) for p in sorted(folder.rglob('*'))
                      if p.suffix.lower() == '.pld' and p.is_file()]
        # the GALasm sources written above, under all three line ends
        galasm = [str(root / name / f'{name}.pld') for name, _, _, _ in CASES]
        for index, (name, text, _, _) in enumerate(CASES):
            for ending in ('\r\n', '\r'):
                path = work / f'galasm-{index}-{len(ending)}.PLD'
                path.write_bytes(text.replace('\n', ending).encode())
                galasm.append(str(path))
        found = set()
        for start in range(0, len(paths + galasm), 200):
            batch = (paths + galasm)[start:start + 200]
            output = run([str(args.detect)] + batch, root)
            found |= {line[len('galasm '):] for line in output.splitlines()}
        wrong = [p for p in paths if p in found]
        assert not wrong, ('CUPL sources taken for GALasm', wrong[:20])
        missed = [p for p in galasm if p not in found]
        assert not missed, ('GALasm sources not recognised', missed)
        print(f'{len(paths)} CUPL sources are not GALasm; {len(galasm)} GALasm sources are',
              flush=True)
    print(f'{checks} GALasm checks passed')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
