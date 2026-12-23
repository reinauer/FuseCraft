#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Notes for outputs without their own equation for a shared term.

WinCUPL notes "[0016cb] no expression assigned to" for every register
without its own equation for a control term that the device has (rule 3
of the node function records), also when the term is shared and another
register's equation drives it.  cupl prints the same notes and, when the
shared term (same product term line and OR-array position) is driven by
another output's equation that is not the constant 0, adds
"[0028cb] shared term of <that output> acts on:" right after the note.
The [0016cb] lines below are WinCUPL 5.30's output for these designs.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

HEADER = ('Name t; Partno x; Date x; Revision 1; Designer x; Company x; '
          'Assembly x; Location x;\n')
REGS = ('pin 1 = clk; pin 2 = a; pin 3 = r; pin 4 = s;\n'
        'pin {0} = q0; pin {1} = q1; pin {2} = q2;\n'
        'q0.d = a; q1.d = !a; q2.d = a;\n')
G22 = REGS.format(23, 22, 21)
F155 = ('pin 1 = clk; pin 2 = a; pin 3 = r; pin 4 = s;\n'
        'pin 17 = q0; pin 16 = q1; pin 15 = q2; pin 14 = q3;\n'
        'q0.d = a; q1.d = !a; q2.d = a; q3.d = !a;\n')
V750 = G22 + 'q0.ck = clk; q1.ck = clk; q2.ck = clk;\n'

# device, design body, notes: "N x" is [0016cb] for x, "S x y" is
# [0028cb] for y with the sharer x
CASES = [
    ('g22v10', G22, 'N q0.ar|N q0.sp|N q1.ar|N q1.sp|N q2.ar|N q2.sp'),
    ('g22v10', G22 + 'q0.ar = r;',
     'N q0.sp|N q1.ar|S q0.ar q1.ar|N q1.sp|N q2.ar|S q0.ar q2.ar|N q2.sp'),
    ('g22v10', G22 + 'q1.ar = r;',
     'N q0.ar|S q1.ar q0.ar|N q0.sp|N q1.sp|N q2.ar|S q1.ar q2.ar|N q2.sp'),
    ('g22v10', G22 + 'q0.ar = r; q1.ar = r; q2.ar = r;', 'N q0.sp|N q1.sp|N q2.sp'),
    ('g22v10', G22 + "q0.ar = 'b'0;", 'N q0.sp|N q1.ar|N q1.sp|N q2.ar|N q2.sp'),
    ('g22v10', G22 + "q0.ar = 'b'1;",
     'N q0.sp|N q1.ar|S q0.ar q1.ar|N q1.sp|N q2.ar|S q0.ar q2.ar|N q2.sp'),
    ('g22v10', G22 + "!q0.ar = 'b'0;",
     'N q0.sp|N q1.ar|S q0.ar q1.ar|N q1.sp|N q2.ar|S q0.ar q2.ar|N q2.sp'),
    ('g22v10', G22 + "!q0.ar = 'b'1;", 'N q0.sp|N q1.ar|N q1.sp|N q2.ar|N q2.sp'),
    ('g22v10', G22 + 'q0.sp = s;',
     'N q0.ar|N q1.ar|N q1.sp|S q0.sp q1.sp|N q2.ar|N q2.sp|S q0.sp q2.sp'),
    ('g22v10', G22 + "q0.sp = 'b'0;", 'N q0.ar|N q1.ar|N q1.sp|N q2.ar|N q2.sp'),
    ('g22v10', G22 + 'q0.ar = r; q2.sp = s;',
     'N q0.sp|S q2.sp q0.sp|N q1.ar|S q0.ar q1.ar|N q1.sp|S q2.sp q1.sp|N q2.ar|S q0.ar q2.ar'),
    ('p22v10', G22 + 'q0.ar = r;',
     'N q0.sp|N q1.ar|S q0.ar q1.ar|N q1.sp|N q2.ar|S q0.ar q2.ar|N q2.sp'),
    ('p32vx10', G22 + 'q0.sr = s;',
     'N q0.ap|N q1.sr|S q0.sr q1.sr|N q1.ap|N q2.sr|S q0.sr q2.sr|N q2.ap'),
    ('p32vx10', G22 + 'q0.ap = s;',
     'N q0.sr|N q1.sr|N q1.ap|S q0.ap q1.ap|N q2.sr|N q2.ap|S q0.ap q2.ap'),
    # Only the preset term of the 750 is shared; .ar is per cell (no note).
    ('v750', V750 + 'q0.sp = s;', 'N q1.sp|S q0.sp q1.sp|N q2.sp|S q0.sp q2.sp'),
    # The PLS155 has one reset and one preset term per bank of two
    # registers; they share the PLA line and differ in the OR position.
    ('f155', F155 + 'q2.ar = r;',
     'N q0.ap|N q0.ar|N q1.ap|N q1.ar|N q2.ap|N q3.ap|N q3.ar|S q2.ar q3.ar'),
    ('f155', F155 + 'q0.ar = r; q3.ap = s;',
     'N q0.ap|N q1.ap|N q1.ar|S q0.ar q1.ar|N q2.ap|S q3.ap q2.ap|N q2.ar|N q3.ar'),
]


def note(spec):
    kind, *names = spec.split()
    if kind == 'N':
        return f'[0016cb] Please note: no expression assigned to:  {names[0]}'
    return f'[0028cb] Please note: shared term of {names[0]} acts on:  {names[1]}'


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    exe = bindir / ('cupl' + ('.exe' if os.name == 'nt' else ''))
    with tempfile.TemporaryDirectory(prefix='cupl-shared-notes-') as temp:
        for i, (device, body, notes) in enumerate(CASES):
            work = Path(temp) / f'{i:02d}-{device}'
            work.mkdir()
            (work / 't.pld').write_text(HEADER + f'Device {device};\n' + body)
            p = subprocess.run([str(exe), '-jax', 't.pld'], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            assert p.returncode == 0, (device, body, p.stdout, p.stderr)
            got = [line for line in p.stdout.replace('\r', '\n').splitlines()
                   if line.startswith('[')]
            want = [note(spec) for spec in notes.split('|')]
            assert got == want, (device, body, got, want)
            # The listing has the same notes (-l appends them to t.lst).
            p = subprocess.run([str(exe), '-jaxl', 't.pld'], cwd=work, env=env,
                               capture_output=True, text=True, timeout=60)
            listing = (work / 't.lst').read_text(errors='replace')
            assert all(line in listing for line in want), (device, body, listing)
    print(f'PASS: {len(CASES)} designs with WinCUPL notes and shared-term notes')


if __name__ == '__main__':
    main()
