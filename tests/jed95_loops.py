# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""Loops of logic in XC9500XL and XC9500 fuse maps.

A design with storage built from gates, for the XC9572XL and the XC9536:

  q       a transparent latch: q = d & en # q & !en
  qs, qr  a set/reset latch of two cross-coupled NOR gates
  o1..o3  a ring of three inverters, enabled by osc_en

cupl fits it with xc95fit, which folds qs into qr and the ring into o1
(each a loop of one macrocell); xc95fit -optimize density on the PLA
keeps the gates apart (loops through two and three macrocells). On both
fuse maps jedsim must show the latches holding and following their
inputs, and the ring as unstable X ('~X') while it is enabled and at
rest again once it is not. A latch is X until it is first written; the
cross-coupled pair is X (unstable) when set and reset are released
together. csim -f checks the latches with vectors, and jedcompare
reports the design as stateful.

Usage: jed95_loops.py <bindir>
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

DESIGN = '''Name loops; Partno x; Date x; Revision x; Designer x; Company x;
Assembly x; Location x;
Device {device};
pin {d} = d; pin {en} = en; pin {s} = s; pin {r} = r; pin {osc_en} = osc_en;
pin {q} = q; pin {qs} = qs; pin {qr} = qr;
pin {o1} = o1; pin {o2} = o2; pin {o3} = o3;
q = d & en # q & !en;
qs = !(r # qr);
qr = !(s # qs);
o1 = !o3 & osc_en;
o2 = !o1;
o3 = !o2;
'''

PARTS = {
    'xc9572xlvq44': dict(d=1, en=2, s=3, r=5, osc_en=6, q=40, qs=41, qr=42, o1=36, o2=37, o3=38),
    'xc9536pc44': dict(d=1, en=2, s=3, r=4, osc_en=5, q=6, qs=7, qr=8, o1=9, o2=11, o3=12),
}

# (inputs to set, expected outputs after the step); '~X' is unstable X
SEQUENCE = [
    ({}, dict(q='X', qs='X', qr='X', o1='L', o2='H', o3='L')),
    # the transparent latch follows d while en is high, holds while low
    (dict(d=1, en=1), dict(q='H')),
    (dict(en=0), dict(q='H')),
    (dict(d=0), dict(q='H')),
    (dict(en=1), dict(q='L')),
    (dict(d=1), dict(q='H')),
    (dict(d=0), dict(q='L')),
    (dict(en=0), dict(q='L')),
    (dict(d=1), dict(q='L')),
    # the set/reset latch
    (dict(s=1), dict(qs='H', qr='L')),
    (dict(s=0), dict(qs='H', qr='L')),
    (dict(r=1), dict(qs='L', qr='H')),
    (dict(r=0), dict(qs='L', qr='H')),
    (dict(s=1), dict(qs='H', qr='L')),
    (dict(s=0), dict(qs='H', qr='L')),
    (dict(s=1, r=1), dict(qs='L', qr='L')),
    (dict(s=0), dict(qs='L', qr='H')),
    (dict(r=0), dict(qs='L', qr='H')),
    # the ring oscillates while enabled; the latches keep their levels
    (dict(osc_en=1), dict(o1='~X', o2='~X', o3='~X', q='L', qs='L', qr='H')),
    (dict(d=0, en=1), dict(o1='~X', q='L')),
    (dict(osc_en=0), dict(o1='L', o2='H', o3='L', q='L', qs='L', qr='H')),
    (dict(d=1), dict(q='H', o1='L')),
]

# the cross-coupled pair: set and reset released together leave it
# without a stable value; setting it again ends that
RACE = [
    (dict(s=1, r=1), dict(qs='L', qr='L')),
    (dict(s=0, r=0), dict(qs='~X', qr='~X')),
    (dict(s=1), dict(qs='H', qr='L')),
    (dict(s=0), dict(qs='H', qr='L')),
]


def main():
    bindir = Path(sys.argv[1]).resolve()
    suffix = '.exe' if os.name == 'nt' else ''
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    env = dict(os.environ, LIBCUPL=str(library))
    env['PATH'] = str(bindir) + os.pathsep + env.get('PATH', '')
    runs = 0

    def run(tool, args, cwd, stdin=None, expected=0):
        nonlocal runs
        runs += 1
        p = subprocess.run([str(bindir / (tool + suffix)), *args], cwd=cwd, env=env,
                           input=stdin, capture_output=True, text=True, timeout=300)
        text = p.stdout + p.stderr
        assert expected is None or p.returncode == expected, (tool, args, p.returncode, text[-3000:])
        return text

    with tempfile.TemporaryDirectory(prefix='jed95 loops ') as temp:
        for device, pins in PARTS.items():
            work = Path(temp) / device
            work.mkdir()
            (work / 'loops.pld').write_text(DESIGN.format(device=device, **pins))
            out = run('cupl', ['-jx', 'loops.pld'], work)
            assert 'Error Code = 0' in out, (device, out)
            run('xc95fit', ['loops.pla', '-optimize', 'density', '-o', 'apart.jed'], work)
            folded = loop_lengths(run, work, 'loops.jed', pins)
            apart = loop_lengths(run, work, 'apart.jed', pins)
            # how the fits keep the loops: one macrocell each, or apart
            assert folded == {'q': 1, 'qr': 1, 'o1': 1}, (device, folded)
            assert apart == {'q': 1, 'qs': 2, 'qr': 2, 'o1': 3, 'o2': 3, 'o3': 3}, (device, apart)
            for jed in ('loops.jed', 'apart.jed'):
                steps = SEQUENCE + (RACE if jed == 'apart.jed' else [])
                check_steps(run, work, jed, pins, steps)
                check_csim(run, work, jed, device, pins)
                out = run('jedcompare', [jed, jed], work, expected=2)
                assert 'stateful design' in out, (device, jed, out)
            print(f'{device}: latches hold and follow, the ring is unstable', flush=True)
    print(f'PASS: {len(PARTS)} devices, {runs} runs')


def loop_lengths(run, work, jed, pins):
    """the shortest loop of macrocells through each output, by the
    equations"""
    data = json.loads(run('jedsim', ['--equations', '--json', '--no-names', jed], work))
    name = {f'P{pin}': port for port, pin in pins.items()}
    reads = {name[eq['signal']]: {name[lit.lstrip('!')] for group in eq['groups']
                                  for product in group for lit in product['literals']}
             for eq in data['equations']}
    loops = {}
    for start in reads:
        frontier = {start}
        for length in range(1, len(reads) + 1):
            frontier = {x for f in frontier for x in reads.get(f, ())}
            if start in frontier:
                loops[start] = length
                break
    return loops


def check_steps(run, work, jed, pins, steps):
    script = []
    for inputs, _ in steps:
        if inputs:
            script.append('set ' + ' '.join(f'P{pins[k]}={v}' for k, v in inputs.items()))
        script.append('step')
    text = run('jedsim', ['--no-names', jed], work, '\n'.join(script) + '\n')
    lines = [dict(item.split('=', 1) for item in m.group(1).split())
             for m in re.finditer(r'^#\d+\s+in:.*\| out:(.*)$', text, re.M)]
    assert len(lines) == len(steps), (jed, text)
    for i, ((inputs, expect), got) in enumerate(zip(steps, lines)):
        for port, level in expect.items():
            assert got[f'P{pins[port]}'] == level, (jed, i, inputs, port, level, got)


def check_csim(run, work, jed, device, pins):
    """csim -f: the latches by vectors (d en s r osc_en, then q qs qr)"""
    order = ['d', 'en', 's', 'r', 'osc_en', 'q', 'qs', 'qr']
    vectors = ['00000XXX', '11000HXX', '10000HXX', '00000HXX', '01000LXX', '00000LXX',
               '00100LHL', '00000LHL', '00010LLH', '00000LLH', '10010LLH', '11000HLH',
               '10000HLH']
    header = ''.join(f'{k} x;\n' for k in ('Name', 'Partno', 'Date', 'Revision', 'Designer',
                                          'Company', 'Assembly', 'Location'))
    csim = work / 'csim'
    csim.mkdir(exist_ok=True)
    (csim / 'test.jed').write_bytes((work / jed).read_bytes())
    (csim / 'test.si').write_text(header + f'Device {device};\n\nORDER: ' +
                                  ', '.join(f'P{pins[p]}' for p in order) +
                                  ';\n\nVECTORS:\n' + '\n'.join(vectors) + '\n')
    out = run('csim', ['-fl', 'test'], csim)
    assert 'expected' not in out, (jed, out)


if __name__ == '__main__':
    main()
