#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Present uncertain latch gates merge held and sampled logic values."""
import itertools
import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile


def merge(a, b):
    return a if a == b else 'X'


def invert(value):
    return {'0': '1', '1': '0'}.get(value, value)


def result(value):
    return {'0': 'L', '1': 'H'}.get(value, value)


def trace(open_level, negative_gate=False, feedback=False):
    """Every uncertain sample includes equal, unequal and unknown states."""
    closed = invert(open_level)
    events = [(open_level, '0'), ('X', '0'), ('Z', '0'), ('X', '1'),
              (closed, '0'), (open_level, '1'), ('X', '1'), ('Z', '1'),
              ('Z', '0'), (closed, '1'), (open_level, 'X'), ('X', '0'),
              (open_level, '0'), ('X', 'X'), (open_level, '1')]
    held = 'X'
    rows = []
    for gate, data in events:
        if gate == open_level:
            held = data
        elif gate != closed:
            held = merge(held, data)
        rows.append((invert(gate) if negative_gate else gate) + data +
                    result(invert(held) if feedback else held))
    return rows


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = designs = 0
    with tempfile.TemporaryDirectory(prefix='latch-unknown-') as temp:
        root = Path(temp)

        def run(tool, args, work, expected=0):
            nonlocal checks
            exe = bindir / (tool + ('.exe' if os.name == 'nt' else ''))
            p = subprocess.run([str(exe), *map(str, args)], cwd=work,
                               env=env, capture_output=True, text=True,
                               timeout=30)
            checks += 1
            assert p.returncode == expected, (work.name, tool, args,
                                               p.stdout, p.stderr)
            return p.stdout + p.stderr

        def case(name, body, order, rows, modes=('-l', '-fl')):
            nonlocal designs
            work = root / name
            work.mkdir()
            (work / 'test.pld').write_text(body.replace(';', ';\n'))
            run('cupl', ['-jam0', '-u', library, 'test.pld'], work)
            header = 'ORDER:' + order + ';\nVECTORS:\n'
            for mode in modes:
                (work / 'test.si').write_text(header + '\n'.join(rows) + '\n')
                text = run('csim', [mode, '-u', library, 'test'], work)
                actual = re.findall(r'^\d{4}:\s*(\S+)', text, re.M)
                assert actual == rows, (name, mode, rows, actual, text)
                uncertain = next((i for i, row in enumerate(rows)
                                  if row[-1] == 'X'), None)
                if uncertain is not None:
                    for definite in 'LH':
                        wrong = rows.copy()
                        wrong[uncertain] = wrong[uncertain][:-1] + definite
                        (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
                        text = run('csim', [mode, '-u', library, 'test'], work, 1)
                        assert 'user expected' in text, (name, text)
                wrong = rows.copy()
                last = wrong[-1][-1]
                wrong[-1] = wrong[-1][:-1] + ('L' if last != 'L' else 'H')
                (work / 'test.si').write_text(header + '\n'.join(wrong) + '\n')
                text = run('csim', [mode, '-u', library, 'test'], work, 1)
                assert 'user expected' in text, (name, text)
            designs += 1

        # Each ECL bank uses the physical active-low pad level even when
        # gate or output declarations are inverted.
        for pin, negative, gate_negative in itertools.product((4, 17), (0, 1), (0, 1)):
            gate = 1 if pin == 4 else 13
            body = (f'Name test;Device p1020g8;pin {gate}={"!" if gate_negative else ""}gate;'
                    f'pin 2=a;pin {pin}={"!" if negative else ""}q;q.l=a;')
            case(f'g8-{pin}-{negative}-{gate_negative}', body, 'gate,a,q',
                 trace('0', gate_negative))

        # Both the local and common LM4 controls must be low. A definite
        # closed gate dominates an uncertain peer, and reset dominates both.
        for pin, negative, gate_negative in itertools.product((5, 20), (0, 1), (0, 1)):
            local_pin = 9 if pin == 5 else 16
            body = (f'Name test;Device p1016lm4;pin 1=reset;'
                    f'pin {local_pin}={"!" if gate_negative else ""}local;'
                    f'pin 13=common;pin 2=a;pin {pin}={"!" if negative else ""}q;q.l=a;')
            events = [('1', '1', '1', '1'), ('0', '0', '0', '0'),
                      ('0', 'X', '0', '0'), ('0', 'Z', '0', '0'),
                      ('0', '1', 'X', '1'), ('0', 'X', '1', '1'),
                      ('0', 'X', '0', '1'), ('0', '1', '1', '0'),
                      ('0', '0', '0', '1'), ('0', '0', 'X', '1'),
                      ('0', 'X', 'X', '1'), ('0', '0', 'Z', '0'),
                      ('0', '0', '0', 'X'), ('1', 'X', 'X', '1'),
                      ('0', '1', 'Z', '0'), ('0', '0', '0', '0')]
            held = str(negative)
            rows = []
            for reset, local, common, data in events:
                if reset == '1':
                    held = str(negative)
                elif local == common == '0':
                    held = data
                elif '1' not in (local, common):
                    held = merge(held, data)
                rows.append(reset + (invert(local) if gate_negative else local) +
                            common + data + result(held))
            case(f'lm4-{pin}-{negative}-{gate_negative}', body,
                 'reset,local,common,a,q', rows)

        # Input latches: ATV5000 uses the generic model; HD and PAL19T are
        # positive controls for their existing polarity-specific models.
        inputs = [('v5000', 1, 4, 18, '0', ''),
                  ('g16v8hs', 4, 2, 23, '1', ''),
                  ('p19l8t', 14, 2, 22, '0', "q.oe='b'1;")]
        for device, gate, data, out, opened, extra in inputs:
            body = (f'Name test;Device {device};pin {gate}=gate;pin {data}=a;'
                    f'pin {out}=q;q=a.lq;{extra}')
            case(device + '-input', body, 'gate,a,q', trace(opened))
            case(device + '-input-omitted', body.replace(f'pin {gate}=gate;', ''),
                 'a,q', ['0X', '1X', '0X'], modes=('-l',))
            case(device + '-input-not-ordered', body, 'a,q', ['0X', '1X', '0X'],
                 modes=('-l',))

        # Hidden P29 storage observes inverted feedback. This established
        # ABS profile does not admit a JEDEC decoder.
        body = ("Name test;Device p29m16;pin 1=gate;pin 2=a;pin 3=p;pin 22=q;"
                "p=a;q=p.lfb;p.lemux=gate;p.oe='b'1;q.oe='b'1;")
        case('p29-feedback', body, 'gate,a,q', trace('1', feedback=True), modes=('-l',))
        case('p29-feedback-omitted', body.replace('pin 1=gate;', '').replace('p.lemux=gate;', ''),
             'a,q', ['0H', '1H', '0H'], modes=('-l',))

        for reverse in (False, True):
            pins = ['pin 3=p;', 'pin 21=m;', 'pin 22=q;']
            equations = ['p=m;', 'm=a;', 'q=p.lfb;']
            if reverse:
                pins.reverse()
                equations.reverse()
            body = ('Name test;Device p29m16;pin 1=gate;pin 2=a;' +
                    ''.join(pins + equations) +
                    "p.lemux=gate;p.oe='b'1;m.oe='b'1;q.oe='b'1;")
            case(f'p29-feedback-multilevel-{reverse}', body, 'gate,a,q',
                 trace('1', feedback=True), modes=('-l',))

        # Asynchronous controls retain reset-before-preset priority on
        # both alternatives, including while the latch gate is uncertain.
        # Unknown async controls retain the existing not-asserted policy;
        # this change does not redefine their four-state semantics.
        body = ("Name test;Device p29m16;pin 1=gate;pin 2=a;pin 4=reset;"
                "pin 5=preset;pin 3=q;q.l=a;q.lemux=gate;"
                "q.ar=reset;q.ap=preset;q.oe='b'1;")
        rows = []
        for initial, gate, data, reset, preset in itertools.product(
                '01', '01XZ', '01X', '01X', '01X'):
            rows.append('1' + initial + '00' + result(initial))
            held = initial
            if reset == '1':
                held = '0'
            elif preset == '1':
                held = '1'
            elif gate == '1':
                held = data
            elif gate != '0':
                held = merge(held, data)
            rows.append(gate + data + reset + preset + result(held))
        case('p29-async-priority', body, 'gate,a,reset,preset,q', rows,
             modes=('-l',))

        # Generic I/O latches retain independent storage behind a pad.
        # Their ABS paths are admitted without asserting new JEDEC support.
        for device, pad, out in [('ep1200', 24, 23), ('g6001', 23, 22),
                                 ('g6002', 23, 22), ('p7c332', 15, 16)]:
            body = (f'Name test;Device {device};pin 1=gate;pin 2=a;'
                    f'pin {pad}=p;pin {out}=q;p=a;q=p.iol;')
            case(device + '-io', body, 'gate,a,q', trace('1'), modes=('-l',))

        body = ("Name test;Device g6001;pin 1=gate;pin 2=a;pin 3=oe;"
                "pin 23=p;pin 22=q;p=a;p.oe=oe;q=p.iol;")
        case('g6001-external-pad', body, 'gate,a,oe,p,q',
             ['101LL', 'X000L', 'X001X', '1001H', 'X001H', 'X000X',
              '0001X', '101LL', 'X00ZX', '101LL'], modes=('-l',))

        # D is reached through two combinational outputs. Declaration and
        # equation order must not turn a temporary unknown sample into Q.
        for reverse in (False, True):
            pins = ['pin 4=q;', 'pin 17=p;', 'pin 18=r;']
            equations = ['q.l=p;', 'p=r;', 'r=a;']
            if reverse:
                pins.reverse()
                equations.reverse()
            body = ('Name test;Device p1020g8;pin 1=gate;pin 2=a;' +
                    ''.join(pins + equations))
            case(f'g8-multilevel-{reverse}', body, 'gate,a,q', trace('0'))

        # A declared-but-unlisted control and an absent ABS control retain
        # startup X. They must not be conflated with a present known gate.
        body = 'Name test;Device p1020g8;pin 1=gate;pin 2=a;pin 4=q;q.l=a;'
        for declared in (False, True):
            case(f'g8-omitted-{declared}', body if declared else body.replace('pin 1=gate;', ''),
                 'a,q', ['0X', '1X', '0X'], modes=('-l',))

    print(f'PASS: {designs} uncertain latch designs and {checks} simulation checks')


if __name__ == '__main__':
    main()
