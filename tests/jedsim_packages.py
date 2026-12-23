# SPDX-License-Identifier: BSD-2-Clause
"""Project the same die onto another package using the FuseCraft pin tables."""
import gzip
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
# Positions of the same macrocell in each package. Freeze the observations
# independently of table lookups in the simulator. These are synthetic
# repackagings, not additional vendor fits.
PACKAGES = [
    ('xc95108', 'tq100', 100, [22,99,29,58,87,68,85,15,81,35,90,55,94,12,30,65]),
    ('xc9536xl', 'cs48', 48, [14,33,40,46,39,30,48,36,3,45,21,32,19,17]),
    ('xc9536xl', 'vq64', 64, [15,5,2,61,62,56,64,50,27,57,10,7,20,38]),
    ('xc9572xl', 'cs48', 48, [14,33,40,45,46,39,30,48,20,38,27,28,12,8]),
    ('xc9572xl', 'vq44', 44, [43,36,34,28,30,31,27,33,42,29,39,19,5,13]),
    ('xc9572xl', 'vq64', 64, [15,5,2,57,61,62,56,64,11,60,8,43,22,35]),
    ('xc95288', 'bg352', 352, [230,111,120,166,185,38,106,72,266,46,37,291,21,84]),
    ('xc95216', 'bg352', 352, [230,111,120,299,78,223,260,237,151,87,13,147,212,7]),
    ('xc95288xl', 'bg256', 272, [186,41,81,26,8,91,97,42,272,267,263,38,14,103]),
    ('xc95288xl', 'fg256', 256, [178,52,69,22,56,66,100,51,221,218,232,29,27,95]),
    ('xc95288xl', 'cs280', 280, [188,60,78,26,28,80,107,40,259,274,232,38,52,115]),
]


def images():
    for device, package, count, positions in PACKAGES:
        family, original = ('xc95xl', 'pq208') if device.endswith('xl') else ('xc9500', 'hq208')
        src = ROOT / family / ('oe-' + device + original)
        keys = 'clk goe goen a b d1 d2 en y1 y2 y3 io y4 y5'
        if device == 'xc95108':
            src = ROOT / family / 'fbk-xc95108pc84-localfbk'
            keys = 'clk rst up ld d0 d1 d2 d3 q0 q1 q2 q3 m g0 g1 g2'
        elif count < 256:
            src = ROOT / family / ('oe-' + device + 'pc44')
        meta = json.loads(src.with_suffix('.json').read_text())
        data = gzip.decompress(src.with_suffix('.jed.gz').read_bytes())
        data = re.sub(rb'QP[0-9]+', f'QP{count}'.encode(), data)
        data = re.sub(rb'N DEVICE [^*]+', f'N DEVICE {device.upper()}-10-{package.upper()}'.encode(), data)
        data = re.sub(rb'N PPMAP [^*]+\*', b'', data)
        path = Path(device + package + '.jed')
        path.write_bytes(data.split(b'\3')[0] + b'\3' + b'0000')
        meta['pins'] = dict(zip(keys.split(), positions))
        yield path, count, meta


def check(bindir):
    suffix = '.exe' if os.name == 'nt' else ''

    def run(tool, *args, script=None):
        return subprocess.check_output([bindir / (tool + suffix), *args], input=script, text=True, timeout=60)

    for path, count, meta in images():
        if count >= 256:
            run('seq_api_test', bindir.parent / 'share/fusecraft/fusecraft.dl', 'counted', path, str(count))
        graph = json.loads(run('jedsim', '--no-names', '--equations', '--format=graph-json', path))
        assert graph['npins'] == count
        balls = {p['pin']: p['ball'] for p in graph['ports']}
        assert set(balls) == set(meta['pins'].values()), path
        if count >= 256:
            assert all(balls.values()), path
        names = {p: ('BALL_' + ball if ball else f'P{p}') for p, ball in balls.items()}
        stimuli = meta['inputs'] + meta['bidir']
        commands = []
        for step in meta['steps']:
            args = [f"{names[meta['pins'][key]]}={v.replace('-', '*')}"
                    for key, v in zip(stimuli, step)]
            commands.append('set ' + ' '.join(args) + ';step')
        rows = run('jedsim', '--no-names', path, script='\n'.join(commands) + '\n').splitlines()
        assert len(rows) == len(meta['steps'])
        for row, step, expected in zip(rows, meta['steps'], meta['expect']):
            ports = dict(re.findall(r'P(\d+)=([LHZ])', row.split('out:')[-1]))
            drive = dict(zip(stimuli, step))
            for key, level in zip(meta['outputs'], expected):
                if drive.get(key, '-') == '-':
                    assert ports.get(str(meta['pins'][key])) == level, (path, row, key, level)
        print(path, count, len(rows))


if __name__ == '__main__':
    bindir = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        prev = os.getcwd()
        try:
            os.chdir(tmp)
            check(bindir)
        finally:
            os.chdir(prev)
