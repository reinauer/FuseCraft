# SPDX-License-Identifier: BSD-2-Clause
"""Compare csim vector files to the shared graph fixtures."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from jedsim_xepld import images as xe_images
from jedsim_isplsi import images as lsi_images
from jedsim_flash370 import images
from jedsim_max5lab import images as lab_images
from jedsim_max7000 import images as max7_images
from jedsim_max9000 import images as max9_images
from jedsim_max5000 import images as max5_images
from jedsim_cr2 import images as cr2_images
from jedsim_ultra37k import images as ultra_images
from jedsim_classic import image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'src/sim/pld/tests'))
from devices import DEVICES
from equations import jedec, probe_map, put_term


def vectors(order, steps, device=None, fail=False):
    names = [f'P{x}' if isinstance(x, int) else x for x in order]
    Path('flash.si').write_text('ORDER: ' + ','.join(names) + ';\nVECTORS:\n' +
                                '\n'.join(steps) + '\n')
    cmd = [tool, '-fl']
    if device:
        cmd.append(device)
    cmd.append('flash')
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=30)
    output = p.stdout + p.stderr
    assert p.returncode == int(fail), (cmd, output[-1200:])
    if fail:
        assert 'user expected' in output, output
    else:
        assert 'JEDEC simulation:' in output and steps[-1] in output, output


def check():
    path = Path('flash.jed')
    steps = ['00L', '10L', '1CH', '00H', '0CL']
    preload = ['0P1', '00H', '0CL', '1P0', '10L', '1CH']
    for part, meta in images():
        vectors(meta['pins'].values(), steps + preload)
        if part == 'cy7c374g':
            vectors(['BALL_K6', 'BALL_F2', 'BALL_B5'], steps)
    vectors([59, 19, 143], ['00L', '1CL'], fail=True)
    for part, meta in ultra_images():
        path.write_bytes(Path('ultra.jed').read_bytes())
        vectors(meta['pins'].values(), steps + preload)
        if part == 'cy37064vp100bb':
            vectors(['BALL_A5', 'BALL_E2', 'BALL_D5'], steps)
    for name, meta in cr2_images():
        path.write_bytes(Path('cr.jed').read_bytes())
        if not wide_package(name):
            vectors(meta['pins'].values(), steps + preload)
            check_jedec_vectors(path, list(meta['pins'].values()), steps + preload, wide=False)
    xc95_vectors(wide=False)
    for part, meta in xe_images():
        path.write_bytes(Path('xe.jed').read_bytes())
        rows = [a+b for a, b in zip(meta['steps'], meta['expect'])]
        vectors(meta['pins'].values(), rows)
        check_container_refused(path)
        if part.endswith(('pg144', 'bg225')):
            vectors(['BALL_F3', 'BALL_E1', 'BALL_P4'], rows, part)
    for part, meta in lsi_images():
        path.write_bytes(Path('lsi.jed').read_bytes())
        vectors(meta['pins'].values(), ['000L', '101L', '1C1H', '001H', '000L'])
        # The pad's pull-up drives an undriven input high.
        vectors(meta['pins'].values(), ['000L', 'ZC1H'])
    for part, meta in lab_images():
        path.write_bytes(Path('lab.pof').read_bytes())
        vectors(meta['pins'].values(), [a+b for a, b in zip(meta['steps'], meta['expect'])])
    for part, meta in max7_images():
        path.write_bytes(Path('m7.pof').read_bytes())
        vectors(meta['pins'].values(), [a+b for a, b in zip(meta['steps'], meta['expect'])])
        check_container_refused(path)
    for part, meta in max9_images():
        path.write_bytes(Path('m9.pof').read_bytes())
        rows = [a+b for a, b in zip(meta['steps'], meta['expect'])]
        vectors(meta['pins'].values(), rows)
        if meta['balls']:
            vectors(['BALL_' + b for b in meta['balls']], rows)
    for part, meta in max5_images():
        path.write_bytes(Path('max.jed').read_bytes())
        vectors(meta['pins'].values(), ['000Z', '101L', '1C1H', '000Z', '0C1L',
                                        '0P11', '001H', '0C1L', '1P10', '101L', '1C1H'])
    path.write_bytes(image())
    vectors([2, 13, 22], steps + preload)
    vectors([2, 13, 22], ['0P1', '00L'], fail=True)
    for d in DEVICES:
        if d.kind not in ('6001', 'MAPL'):
            continue
        bits = probe_map(d, [('X', '!Y')])
        if d.kind == '6001':
            bits[8218:8222] = [1]*4
            path.write_bytes(jedec(d, bits))
            levels = 'HLH' if d.negative else 'LHL'
            vectors([d.x, d.y, d.output], ['00'+levels[0], '10'+levels[1], '11'+levels[2]],
                    'g6001' if d.pins == 24 else 'g6001lcc')
        else:
            node = 11 if d.name == 'MAPL128' else 3
            bits[14622+node] = bits[14595+node] = 1
            bits[14568:14571] = [1]*3
            put_term(bits, 14394, 58, [], {})
            path.write_bytes(jedec(d, bits))
            vectors([5, 6, 1, d.output], ['010L', '01CH'], d.name)


def wide_package(name):
    return name[-3:].isdigit() and int(name[-3:]) > 255


def wide():
    path = Path('flash.jed')
    high = False
    for name, meta in cr2_images():
        if not wide_package(name):
            continue
        path.write_bytes(Path('cr.jed').read_bytes())
        steps = ['00L', '10L', '1CH', '00H', '0CL', '0P1', '00H', '0CL']
        vectors(meta['pins'].values(), steps)
        if all(meta['balls'].values()):
            vectors(['BALL_' + ball for ball in meta['balls'].values()], steps)
        high |= max(meta['pins'].values()) > 255
        check_jedec_vectors(path, list(meta['pins'].values()), steps)
    assert high
    xc95_vectors(wide=True)


def xc95_vectors(wide):
    from jedsim_packages import images as xc95_images
    path = Path('flash.jed')
    for jed, count, meta in xc95_images():
        if (count > 255) != wide:
            continue
        path.write_bytes(jed.read_bytes())
        order = [meta['pins'][p] for p in meta['inputs'] + meta['outputs']]
        n = len(meta['inputs'])
        steps = []
        for step, expect in zip(meta['steps'], meta['expect']):
            # oe.v drives IO while EN is high. Some older reference
            # vectors also list an external drive at that point.
            enabled = 'en' in meta['inputs'] and step[meta['inputs'].index('en')] == '1'
            driven = {} if enabled else dict(zip(meta['bidir'], step[n:]))
            outs = ''.join(driven[p] if driven.get(p, '-') != '-' else level
                           for p, level in zip(meta['outputs'], expect))
            steps.append(step[:n] + outs)
        vectors(order, steps)
        check_jedec_vectors(path, order, steps, count, wide)


def check_container_refused(path):
    """POF and XEPLD images have no JEDEC text to append vectors to."""
    original = path.read_bytes()
    p = subprocess.run([tool, '-flj', 'flash'], capture_output=True, text=True, timeout=30)
    assert p.returncode and 'JEDEC text file' in p.stdout + p.stderr, p
    assert path.read_bytes() == original


def fuse_records(data):
    return re.findall(rb'\*\s*(L[0-9]+[\s01]*)', data)


def check_jedec_vectors(path, order, steps, count=None, wide=True):
    """Write the vectors of flash.si into a wide map and read them back."""
    original = path.read_bytes()
    p = subprocess.run([tool, '-flj', 'flash'], capture_output=True, text=True, timeout=30)
    assert p.returncode == 0, (p.stdout + p.stderr)[-1200:]
    data = path.read_bytes()
    assert fuse_records(data) == fuse_records(original), path
    columns = [int(x) for x in re.search(rb'\*\s*P([ 0-9]+)', data).group(1).split()]
    width = len(columns)
    assert columns == list(range(1, width + 1)), columns[:8]
    assert width > 255 or not wide, width
    assert width >= max(order), (width, max(order))
    if count is not None:
        assert width == count, (width, count)
    count_field = re.search(rb'QV([0-9]+)', data)
    # The writer puts QV in front of a G field, which ISE maps lack.
    assert count_field is None or int(count_field.group(1)) == len(steps)
    fields = re.findall(rb'\*\s*V([0-9]{4}) ?([^*\r\n]*)', data)
    assert [int(n) for n, _ in fields] == list(range(1, len(steps) + 1)), fields[:2]
    for (_, row), step in zip(fields, steps):
        assert len(row) == width, (len(row), width)
        for pin, want in zip(order, step):
            if want in '01LHCZ':
                assert chr(row[pin - 1]) == want, (pin, want, row[pin - 1:pin])
    start, end = data.index(b'\2'), data.index(b'\3')
    total = sum(b & 0x7f for b in data[start:end + 1]) & 0xffff
    assert data[end + 1:end + 5] == b'%04X' % total, data[end:end + 6]


if __name__ == '__main__':
    tool = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as directory:
        prev = os.getcwd()
        try:
            os.chdir(directory)
            if '--wide' in sys.argv:
                wide()
            else:
                check()
        finally:
            os.chdir(prev)
