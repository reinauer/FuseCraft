# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""Loops of logic in ATF1502, ATF1504 and ATF1508 fuse maps.

A design with storage built from gates:

  q       a transparent latch: q = d & en # q & !en
  qs, qr  a set/reset latch of two cross-coupled NOR gates
  o1..o3  a ring of three inverters, enabled by osc_en

cupl -jx fits it with the native fitter for the ATF1502, ATF1504 and
ATF1508, in three variants: the loops read the outputs, the pins (.io),
or buried nodes. The fitter folds the ring into one macrocell and keeps
the set/reset pair in two; with buried nodes it puts part of the logic
in foldback terms, so that loops run through the switch matrix from a
pin or a macrocell, through a foldback term alone, and through both.
On each fuse map jedsim must show the latches holding and following
their inputs, and the ring as unstable X ('~X') while it is enabled and
at rest again once it is not. A latch is X until it is
first written; the cross-coupled pair is X (unstable) when set and reset
are released together. csim -f checks the latches with vectors, and
jedcompare reports the design as stateful.

Usage: jed150x_loops.py <bindir>
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEADER = '''Name loops; Partno x; Date x; Revision x; Designer x; Company x;
Assembly x; Location x;
Device {device};
pin = d; pin = en; pin = s; pin = r; pin = osc_en;
pin = q; pin = qs; pin = qr;
pin = o1; pin = o2; pin = o3;
'''

# The loops read the outputs (the fitter reads them at the pins), the
# pins explicitly (.io), or buried nodes whose complements are the
# outputs (the fitter keeps some of them in foldback terms).
DESIGNS = {
    'outputs': '''q = d & en # q & !en;
qs = !(r # qr);
qr = !(s # qs);
o1 = !o3 & osc_en;
o2 = !o1;
o3 = !o2;
''',
    'pins': '''q = d & en # q.io & !en;
qs = !(r # qr.io);
qr = !(s # qs.io);
o1 = !o3.io & osc_en;
o2 = !o1.io;
o3 = !o2.io;
''',
    'nodes': '''pinnode = nq; pinnode = ns; pinnode = nr;
pinnode = n1; pinnode = n2; pinnode = n3;
nq = d & en # nq & !en;
ns = !(r # nr);
nr = !(s # ns);
n1 = !n3 & osc_en;
n2 = !n1;
n3 = !n2;
q = !nq; qs = !ns; qr = !nr;
o1 = !n1; o2 = !n2; o3 = !n3;
''',
}
INVERTED = {'nodes'}
OTHER = {'H': 'L', 'L': 'H'}

DEVICES = ('f1502plcc44', 'f1504plcc44', 'f1508plcc84')

PORTS = ('d', 'en', 's', 'r', 'osc_en', 'q', 'qs', 'qr', 'o1', 'o2', 'o3')

# (inputs to set, expected outputs after the step); '~X' is unstable X
SEQUENCE = [
    (dict(d=0, en=0, s=0, r=0, osc_en=0), dict(q='X', o1='L', o2='H', o3='L')),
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
    # set and reset released together leave the pair without a stable
    # value; setting it again ends that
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

    with tempfile.TemporaryDirectory(prefix='jed150x loops ') as temp:
        for device in DEVICES:
            for variant, body in DESIGNS.items():
                work = Path(temp) / f'{device}-{variant}'
                work.mkdir()
                (work / 'loops.pld').write_text(HEADER.format(device=device) + body)
                out = run('cupl', ['-jx', 'loops.pld'], work)
                assert 'Error Code = 0' in out, (device, variant, out)
                pins = {}
                for m in re.finditer(r'^(\w+)\s*:\s*(\d+)\s*$',
                                     (work / 'loops.pin').read_text(), re.M):
                    if m.group(1) in PORTS:
                        pins[m.group(1)] = int(m.group(2))
                assert set(pins) == set(PORTS), (device, variant, pins)
                loops = loop_lengths(run, work, 'loops.jed')
                port = {f'P{pin}': name for name, pin in pins.items()}
                kinds = sorted((port.get(name, 'foldback' if name.endswith('.fb') else 'node'),
                                length) for name, length in loops.items())
                # how the fit keeps the loops
                if variant in INVERTED:
                    assert len(kinds) == 4 and ('node', 1) in kinds and \
                        ('foldback', 1) in kinds and ('foldback', 2) in kinds and \
                        kinds[-1][0] in ('qs', 'qr') and kinds[-1][1] == 2, (device, variant, loops)
                else:
                    assert kinds == [('o1', 1), ('q', 1), ('qr', 2), ('qs', 2)], \
                        (device, variant, loops)
                inverted = variant in INVERTED
                check_steps(run, work, 'loops.jed', device, pins, SEQUENCE, inverted)
                check_csim(run, work, 'loops.jed', device, pins, inverted)
                out = run('jedcompare', ['loops.jed', 'loops.jed'], work, expected=2)
                assert 'stateful design' in out, (device, variant, out)
                print(f'{device} {variant}: latches hold and follow, the ring is unstable',
                      flush=True)
    print(f'PASS: {len(DEVICES) * len(DESIGNS)} fuse maps, {runs} runs')


def loop_lengths(run, work, jed):
    """the shortest loop through each signal of the equations (a pin, a
    buried macrocell MCn or a foldback MCn.fb); a pin read back (.io)
    is the pin"""
    text = run('jedsim', ['--equations', '--no-names', jed], work)
    text = text[text.index('Expanded Product Terms'):]
    reads, signal = {}, None
    for line in text.splitlines():
        m = re.match(r'^!?(\S+)\s+=>$', line)
        if m:
            signal = m.group(1)
            reads.setdefault(signal, set())
        elif signal and line.startswith('  '):
            reads[signal].update(re.sub(r'\.io$', '', lit.lstrip('!'))
                                 for lit in line.strip().lstrip('# ').split(' & '))
    loops = {}
    for start in reads:
        frontier = {start}
        for length in range(1, len(reads) + 1):
            frontier = {x for f in frontier for x in reads.get(f, ())}
            if start in frontier:
                loops[start] = length
                break
    return loops


def check_steps(run, work, jed, device, pins, steps, inverted):
    script = []
    for inputs, _ in steps:
        if inputs:
            script.append('set ' + ' '.join(f'P{pins[k]}={v}' for k, v in inputs.items()))
        script.append('step')
    text = run('jedsim', ['--no-names', '-d', device, jed], work, '\n'.join(script) + '\n')
    lines = [dict(item.split('=', 1) for item in m.group(1).split())
             for m in re.finditer(r'^#\d+\s+in:.*\| out:(.*)$', text, re.M)]
    assert len(lines) == len(steps), (jed, text)
    for i, ((inputs, expect), got) in enumerate(zip(steps, lines)):
        for port, level in expect.items():
            if inverted:
                level = OTHER.get(level, level)
            assert got[f'P{pins[port]}'] == level, (device, jed, i, inputs, port, level, got)


def check_csim(run, work, jed, device, pins, inverted):
    """csim -f: the latches by vectors (d en s r osc_en, then q qs qr)"""
    order = ['d', 'en', 's', 'r', 'osc_en', 'q', 'qs', 'qr']
    vectors = ['00000XXX', '11000HXX', '10000HXX', '00000HXX', '01000LXX', '00000LXX',
               '00100LHL', '00000LHL', '00010LLH', '00000LLH', '10010LLH', '11000HLH',
               '10000HLH']
    if inverted:
        vectors = [v[:5] + ''.join(OTHER.get(c, c) for c in v[5:]) for v in vectors]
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
