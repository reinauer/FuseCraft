# SPDX-License-Identifier: BSD-2-Clause
"""Exercise all four quadrants of the EP1810 by physical PGA coordinates."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from jedsim_hdl import replay, run


def registers(part):
    # One product sampling B7 on each quadrant clock. Keep OE true.
    rows = [f'L{880*i} ' + '1'*57 + '0' + '1'*30 + f'*L{880*i+792} ' + '1'*88
            for i in range(48)]
    modes = ''.join('10001' if 8 <= i % 24 < 16 else '10011' for i in range(48))
    return ('\x02' + part + '*QF42490*QP68*F0*' + '*'.join(rows) +
            '*L42240 ' + modes + '*\x030000').encode()


def test(tool, languages):
    path = Path('regs.jed')
    path.write_bytes(registers('EP1810GC-35'))
    args = [tool, '--equations', '--no-names', path]
    graph = json.loads(run([*args, '--format=graph-json']))
    coords = {p['pin']: p['ball'] for p in graph['ports']}
    assert graph['device'] == 'ep1810pga'
    assert len(set(coords.values())) == len(coords) == 53
    pins = {50: 'B7', 17: 'L5', 19: 'L6', 51: 'A7', 53: 'A6',
            2: 'F1', 23: 'L8', 36: 'F11', 57: 'A4'}
    for pin, name in pins.items():
        assert coords[pin] == name, (pin, coords[pin])
    for part in ('EP1810PGA68', 'ep1800ipga', 'EP1810GM883B', 'EP1800IGM883B-90'):
        actual = json.loads(run([*args, '--format=graph-json', '-d', part]))
        assert graph == actual, part
    for flags in (['-d', 'ep1810j68'], ['-d', 'ep610pga'], ['--pld']):
        r = subprocess.run([*args, *flags], capture_output=True, timeout=30)
        assert r.returncode == 2 and r.stderr and not r.stdout, flags
    path.with_suffix('.pld').write_text(run([*args, '--pld', '--profile=portable']))
    run([tool.with_name('cupl' + tool.suffix), '-a', '-u',
         tool.parent.parent / 'share/fusecraft/fusecraft.dl', 'regs.pld'])
    steps = ['00000', '10000', '11000', '11100', '11110', '11111', '00000', '01111']
    expect = ['LLLL', 'LLLL', 'HLLL', 'HHLL', 'HHHL', 'HHHH', 'HHHH', 'LLLL']
    cmds = []
    for step in steps:
        cmds.extend(f'set BALL_{ball}={value}' for ball, value in zip(pins.values(), step))
        cmds.append('step')
    lines = run([tool, '--no-names', '-e', ';'.join(cmds), path]).splitlines()
    assert len(lines) == len(steps)
    for line, expected in zip(lines, expect):
        for pin, value in zip([2, 23, 36, 57], expected):
            assert f'P{pin}={value}' in line, (line, pin, value)
    for language in languages:
        meta = dict(pins={v: f'{k}_{v}' for k, v in pins.items()}, inputs=list(pins.values())[:5],
                    outputs=list(pins.values())[5:], bidir=[], steps=steps, expect=expect)
        replay(tool, path, meta, language)


if __name__ == '__main__':
    tool = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        prev = os.getcwd()
        try:
            os.chdir(tmp)
            test(tool, sys.argv[2:])
        finally:
            os.chdir(prev)
