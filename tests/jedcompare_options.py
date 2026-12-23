#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""Check jedcompare's ignored pins and its sampled fallback."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    if not library.is_file():
        print('SKIP: device library is required')
        return 77
    source = Path(__file__).resolve().parent
    checks = 0
    with tempfile.TemporaryDirectory(prefix='jedcompare options ') as temp:
        root = Path(temp)
        empty = root / 'empty'
        empty.mkdir()
        env = dict(os.environ, LIBCUPL=str(library), FUSECRAFT_SHARE=str(library.parent),
                   FITTERDIR=str(empty))
        env.pop('FUSECRAFT_FITTERS', None)
        serial = 0

        def run(tool, args, cwd=root, code=0):
            nonlocal checks
            result = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)], cwd=cwd,
                                    env=env, capture_output=True, text=True, timeout=120)
            assert result.returncode == code, (tool, args, result.returncode,
                                               result.stdout + result.stderr)
            checks += 1
            return result.stdout + result.stderr

        def compile_map(text, options='-j'):
            nonlocal serial
            serial += 1
            work = root / f'map{serial}'
            work.mkdir()
            (work / 'test.pld').write_text(f'Name test; {text}')
            run('cupl', [options, '-u', library, 'test.pld'], work)
            return work / 'test.jed'

        def compare(*args, code=0):
            return run('jedcompare', ['-u', library, *args], code=code)

        # A spare output for debugging is an interface difference, unless
        # it is ignored. The ignored pin is reported in both modes.
        gal = 'Device g22v10; Pin 2 = a; Pin 3 = b; Pin 23 = y;\n'
        plain = compile_map(gal + 'y = a & b;\n')
        debug = compile_map(gal + 'Pin 22 = dbg;\ny = a & b; dbg = a;\n')
        reader = compile_map(gal + 'Pin 22 = c;\ny = a & b & c;\n')
        for mode in ([], ['--sequential']):
            out = compare(*mode, plain, debug, code=1)
            assert 'Different pin interfaces: P22' in out, out
            for spelling in ('22', 'P22', 'p22', '22,22'):
                out = compare(*mode, '-i', spelling, plain, debug)
                assert 'Outputs compared: 1 (ignored: P22)' in out and 'Equivalent:' in out, out
            out = compare(*mode, '--ignore-pins', '22,P14', debug, plain)
            assert 'Outputs compared: 1 (ignored: P14, P22)' in out, out
            # A pin one map reads cannot be ignored where the other drives it.
            out = compare(*mode, '-i', '22', reader, debug, code=2)
            assert 'interface conflict: P22' in out and 'Equivalent' not in out, out
            # Ignoring an input both maps read still enumerates it.
            out = compare(*mode, '-i', '2', plain, plain)
            assert 'Outputs compared: 1 (ignored: P2)' in out, out
            if not mode:
                assert 'Equivalent: 4 combinations' in out, out
            out = compare(*mode, '-i', '2', plain, compile_map(gal + 'y = b;\n'), code=1)
            assert 'Not equivalent: P23' in out, out
            out = compare(*mode, '-i', '25', plain, plain, code=2)
            assert 'no pin P25' in out, out
        for bad in ('0', 'x', '12,', ',12', 'P', '256', '12;13', ''):
            assert 'Usage:' in compare('-i', bad, plain, plain, code=2)
        assert 'Usage:' in compare('--list-state', '-i', '22', plain, code=2)

        # t16c reads its three-state pins back: P12 from io (P16), P17
        # from y (P18), and y from z. Only ignoring all three removes the
        # unknown levels of disabled outputs.
        work = root / 't16c'
        work.mkdir()
        shutil.copy(source / 'csim_jed/t16c.pld', work)
        run('cupl', ['-j', '-u', library, 't16c.pld'], work)
        t16c = work / 't16c.jed'
        out = compare('--sequential', t16c, t16c, code=2)
        assert 'P12 is indeterminate' in out, out
        out = compare('--sequential', '-i', '12', t16c, t16c, code=2)
        assert 'indeterminate output at P17' in out and 'Step 0:' in out, out
        out = compare('--sequential', '-i', '12,17,18', t16c, t16c)
        assert 'Outputs compared: 2 (ignored: P12, P17, P18)' in out, out
        assert 'Equivalent:' in out, out

        # Sampling replaces an exhaustive check only at a limit. AND and
        # OR of 21 inputs exceed the largest truth table.
        pins = [*range(1, 12), 13, *range(14, 23)]
        wide = 'Device g22v10;\n' + ''.join(f'Pin {p} = i{k};\n' for k, p in enumerate(pins))
        wide += 'Pin 23 = y;\n'
        conjunction = compile_map(wide + 'y = ' + ' & '.join(f'i{k}' for k in range(21)) + ';\n')
        # One product term with inverted polarity, as the device has room
        # for no 21 terms.
        disjunction = compile_map(wide + 'y = !(' + ' & '.join(f'!i{k}' for k in range(21)) + ');\n')
        out = compare(conjunction, disjunction, code=2)
        assert '21 used inputs exceed the limit' in out and 'Sampling' not in out, out
        first = compare('--sample', 50, conjunction, disjunction, code=1)
        assert first == compare('--sample', 50, conjunction, disjunction, code=1)
        assert 'Sampling: 50 sequences x 64 steps, seed 1, first sequence 0' in first, first
        match = re.search(r'Not equivalent: P23 is ([01]) versus ([01])', first)
        steps = re.findall(r'^Step (\d+):(.*)$', first, re.M)
        assert match and steps, first
        levels = [int(v) for v in re.findall(r'P\d+=([01])', steps[-1][1])]
        assert len(levels) == 21, first
        assert match.groups() == (str(int(all(levels))), str(int(any(levels)))), first
        sequence = re.search(r'--sample-start (\d+)', first).group(1)
        replay = compare('--sample', 1, '--sample-start', sequence, conjunction, disjunction, code=1)
        assert replay[replay.index('Not equivalent'):] == first[first.index('Not equivalent'):], replay
        out = compare('--sample', 20, '--seed', 99, conjunction, conjunction, code=3)
        assert 'No difference in 20 sequences x 64 steps (seed 99). Not a proof.' in out, out
        # Unsupported or indeterminate designs are never sampled.
        register = compile_map(gal + 'Pin 1 = clk;\ny.d = a;\n')
        out = compare('--sample', 5, register, register, code=2)
        assert 'registered' in out and 'Sampling' not in out, out
        out = compare('--sequential', '--sample', 5, t16c, t16c, code=2)
        assert 'P12 is indeterminate' in out and 'Sampling' not in out, out
        out = compare('--sequential', '--max-inputs', 2, '--sample', 5, t16c, t16c, code=2)
        assert 'Sampled input trace' in out and 'Sampling:' in out, out
        for bad in (['--seed', 1], ['--sample-length', 8], ['--sample-start', 1],
                    ['--sample', 0], ['--sample', 5, '--sample-length', 0],
                    ['--sample', 2, '--sample-start', 2**64 - 2]):
            assert 'Usage:' in compare(*bad, plain, plain, code=2)

        # ATF1508 sequential maps beyond the input limit, and beyond the
        # state limit, against themselves.
        inputs = [4, 5, 6, 8, 9, 10, 11, 12, 15, 16, 17, 18, 20, 21, 22, 24,
                  25, 27, 28, 29, 30, 31, 33, 34]
        outputs = [44, 45, 46, 48, 49, 50, 51, 52, 54, 55, 56, 57]
        text = 'Device f1508plcc84;\npin 2 = clk;\n'
        text += ''.join(f'pin {p} = i{k};\n' for k, p in enumerate(inputs))
        text += ''.join(f'pin {p} = q{k};\n' for k, p in enumerate(outputs))
        text += ''.join(f'q{k}.d = i{2 * k} & i{2 * k + 1} # q{(k + 1) % 12}; q{k}.ck = clk;\n'
                        for k in range(12))
        cpld = compile_map(text, '-jxm1')
        args = ['--sequential', '--sample', 8, '--sample-length', 32, cpld, cpld]
        out = compare(*args, code=3)
        assert 'exhaustive check incomplete: 25 combined inputs exceed' in out, out
        assert 'No difference in 8 sequences x 32 steps (seed 1). Not a proof.' in out, out
        assert out == compare(*args, code=3)
        assert '(seed 5)' in compare('--seed', 5, *args, code=3)
        counter = compile_map('Device f1508plcc84;\npin 2 = clk; pin 4 = up;\n' +
                              ''.join(f'pin {p} = q{k};\n' for k, p in enumerate(outputs[:8])) +
                              ''.join(f'q{k}.ck = clk; q{k}.d = q{k} $ ' +
                                      ' & '.join(['up', *[f'q{j}' for j in range(k)]]) + ';\n'
                                      for k in range(8)), '-jxm1')
        out = compare('--sequential', '--max-states', 100, '--sample', 4, counter, counter, code=3)
        assert 'state limit of 100' in out, out
        out = compare('--sequential', '--max-states', 100, counter, counter, code=2)
        assert 'inconclusive: state limit of 100' in out and 'Sampling' not in out, out
    print(f'{checks} ignored-pin and sampling checks passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
