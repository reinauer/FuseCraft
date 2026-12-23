#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""Check jedcompare --wide: proofs beyond the input limit by input cubes."""
import os
from pathlib import Path
import re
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
    checks = 0
    with tempfile.TemporaryDirectory(prefix='jedcompare wide ') as temp:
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
                                    env=env, capture_output=True, text=True, timeout=300)
            assert result.returncode == code, (tool, args, result.returncode,
                                               result.stdout + result.stderr)
            checks += 1
            return result.stdout + result.stderr

        def compile_map(text, options='-jxm1'):
            nonlocal serial
            serial += 1
            work = root / f'map{serial}'
            work.mkdir()
            (work / 'test.pld').write_text(f'Name test; {text}')
            run('cupl', [options, '-u', library, 'test.pld'], work)
            return work / 'test.jed'

        def compare(*args, code=0):
            return run('jedcompare', ['-u', library, *args], code=code)

        # Combinational: 24 inputs of an ATF1508, more than a truth table
        # takes. The exhaustive check stops at its limit; --wide decides.
        wide = ('Device f1508plcc84;\n'
                'Pin [4..6,8..12,15..18,20,21,24,25,27..31,33..37] = [a0..23];\n'
                'Pin 39 = y; Pin 40 = z;\n')
        one = compile_map(wide + 'y = [a0..23]:&; z = a0 $ a1 $ a2 $ a3;\n')
        two = compile_map(wide + 'y = ([a0..11]:&) & ([a12..23]:&);\n'
                          'z = (a0 $ a1) $ (a2 $ a3);\n')
        assert 'exceed the limit' in compare(one, two, code=2)
        out = compare('--wide', one, two)
        match = re.search(r'Equivalent: (\d+) input cubes of 24 inputs \((\d+) three-valued '
                          r'steps\), 2 outputs', out)
        assert match, out
        # far fewer steps than the 16777216 assignments
        assert int(match.group(2)) < 100000, out
        # A difference in one assignment of 16777216: all inputs low.
        none = ' & '.join(f'!a{k}' for k in range(24))
        needle = compile_map(wide + f'y = [a0..23]:& # {none};\n'
                             'z = a0 $ a1 $ a2 $ a3;\n')
        out = compare('--wide', one, needle, code=1)
        assert 'Not equivalent: P39 is 0 versus 1' in out, out
        levels = re.search(r'^Inputs:(.*)$', out, re.M).group(1)
        assert re.findall(r'P\d+=([01])', levels) == ['0'] * 24, out
        # The same logic on an ispMACH 4000 and a MAX 7000 (its programming
        # file needs the sequential mode, as without --wide).
        for device, pins in (('lc4064v-tq100', 'Pin [3..6,8..11,14..17,19..23,27..31,34,38,86] '
                                               '= [a0..23]; Pin 49 = y; Pin 50 = z;\n'),
                             ('epm7128splcc84', 'Pin [4..6,8..12,15..18,20,21,24,25,27..31,33..37] '
                                                '= [a0..23]; Pin 39 = y; Pin 40 = z;\n')):
            head = f'Device {device};\n' + pins
            left = compile_map(head + 'y = [a0..23]:&; z = a0 $ a1 $ a2 $ a3;\n')
            right = compile_map(head + 'y = ([a0..11]:&) & ([a12..23]:&);\n'
                                'z = (a0 $ a1) $ (a2 $ a3);\n')
            other = compile_map(head + 'y = [a0..23]:&; z = a0 $ a1 $ a2 $ !a3;\n')
            left, right, other = (m.with_suffix('.pof') if device.startswith('epm') else m
                                  for m in (left, right, other))
            assert 'exceed the limit' in compare('--sequential', left, right, code=2)
            out = compare('--sequential', '--wide', left, right)
            assert re.search(r'Equivalent: \d+ reachable state pairs, \d+ input cubes of 24 '
                             r'inputs', out), out
            out = compare('--sequential', '--wide', left, other, code=1)
            assert re.search(r'Not equivalent: P(40|50) is [01] versus [01]', out), out
            assert 'Shortest input trace: 1 steps' in out, out
            if device.startswith('lc'):
                assert re.search(r'Equivalent: \d+ input cubes of 24 inputs',
                                 compare('--wide', left, right)), device
                assert 'Inputs:' in compare('--wide', left, other, code=1)

        # The same maps with --wide below the limit: the exhaustive check.
        small = 'Device f1508plcc84; Pin 4 = a; Pin 5 = b; Pin 39 = y;\n'
        conjunction = compile_map(small + 'y = a & b;\n')
        disjunction = compile_map(small + 'y = a # b;\n')
        for mode in ([], ['--sequential']):
            assert compare(*mode, '--wide', conjunction, disjunction, code=1) == \
                compare(*mode, conjunction, disjunction, code=1)
            assert compare(*mode, '--wide', conjunction, conjunction) == \
                compare(*mode, conjunction, conjunction)

        # Sequential: a 4-bit register written at one address of 16, with
        # 22 inputs. The two maps decode and load it differently.
        regs = ('Device f1508plcc84;\nPin 2 = clk;\n'
                'Pin [4..6,8..12,15..18,20,21,24,25] = [a0..15];\n'
                'Pin [27..30] = [d0..3];\nPin 31 = we;\nPin [44..46,48] = [q0..3];\n')
        address = ('a15 & a14 & a13 & a12 & !a11 & !a10 & !a9 & !a8 & '
                   'a7 & !a6 & a5 & !a4 & !a3 & a2 & !a1 & a0')
        enable = compile_map(regs + f'sel = we & {address};\n'
                             '[q0..3].d = [d0..3]; [q0..3].ck = clk; [q0..3].ce = sel;\n')
        feedback = compile_map(regs + 'hi = a15 & a14 & a13 & a12 & !a11 & !a10 & !a9 & !a8;\n'
                               'lo = a7 & !a6 & a5 & !a4 & !a3 & a2 & !a1 & a0;\n'
                               'sel = we & hi & lo;\n'
                               '[q0..3].d = sel & [d0..3] # !sel & [q0..3]; [q0..3].ck = clk;\n')
        assert 'exceed the limit' in compare('--sequential', enable, feedback, code=2)
        out = compare('--sequential', '--wide', enable, feedback)
        assert re.search(r'Equivalent: \d+ reachable state pairs, \d+ input cubes of 22 inputs', out), out
        # Bit 3 loads d3 & !d0: only a write of d0 = d3 = 1 at that address
        # shows it, one step later.
        unequal = compile_map(regs + f'sel = we & {address};\n'
                              '[q0..2].d = [d0..2]; q3.d = d3 & !d0;\n'
                              '[q0..3].ck = clk; [q0..3].ce = sel;\n')
        out = compare('--sequential', '--wide', enable, unequal, code=1)
        assert 'Not equivalent: P48 is 1 versus 0' in out, out
        steps = re.findall(r'^Step (\d+):(.*)$', out, re.M)
        assert re.search(r'Shortest input trace: (\d+) steps', out).group(1) == str(len(steps)), out
        pins = dict(re.findall(r'P(\d+)=([01])', steps[-2][1]))
        last = dict(re.findall(r'P(\d+)=([01])', steps[-1][1]))
        # the write: clock rises, we, the address and d0 = d3 = 1
        assert pins['2'] == '0' and last['2'] == '1' and last['31'] == '1', out
        assert last['27'] == '1' and last['30'] == '1', out
        assert ''.join(last[p] for p in ['25', '24', '21', '20', '18', '17', '16', '15',
                                         '12', '11', '10', '9', '8', '6', '5', '4']) == \
            '1111000010100101', out
        # The trace replays in jedsim: the maps differ after it.
        for jed, level in ((enable, 'H'), (unequal, 'L')):
            commands = ';'.join('set ' + ' '.join(f'P{p}={v}' for p, v in
                                                   re.findall(r'P(\d+)=([01])', s[1])) + ';step'
                                for s in steps)
            text = run('jedsim', ['-u', library, '-e', commands + ';show', jed])
            assert text.strip().splitlines()[-1].endswith(f'q3={level}'), text

        # Limits: a cube budget that is too small is inconclusive.
        out = compare('--sequential', '--wide', '--max-transitions', 3, enable, feedback, code=2)
        assert 'transition limit of 3 reached with unexplored input cubes' in out, out
        # Options that do not go together
        for bad in (['--registers', '--wide'], ['--list-state', '--wide'],
                    ['--sequential', '--match-unknown', '--wide']):
            assert 'Usage:' in compare(*bad, enable, code=2) if '--list-state' in bad else \
                'Usage:' in compare(*bad, enable, feedback, code=2)

    print(f'jedcompare --wide: {checks} checks passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
