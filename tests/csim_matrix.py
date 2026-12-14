# SPDX-License-Identifier: BSD-2-Clause
"""Compare csim vector files to the shared graph fixtures."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from jedsim_flash370 import images
from jedsim_max5000 import images as max5_images
from jedsim_cr2 import images as cr2_images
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
    assert p.returncode == int(fail), (cmd, output[:700])
    if fail:
        assert 'user expected' in output, output
    else:
        assert 'JEDEC simulation:' in output and steps[-1] in output, output


def check():
    path = Path('flash.jed')
    steps = ['00L', '10L', '1CH', '00H', '0CL']
    for part, meta in images():
        vectors(meta['pins'].values(), steps)
        if part == 'cy7c374g':
            vectors(['BALL_K6', 'BALL_F2', 'BALL_B5'], steps)
    vectors([59, 19, 143], ['00L', '1CL'], fail=True)
    for name, meta in cr2_images():
        path.write_bytes(Path('cr.jed').read_bytes())
        count = int(name[-3:]) if name[-3:].isdigit() else int(name[-2:])
        if count > 255:
            p = subprocess.run([tool, '-fl', 'flash'], capture_output=True, text=True)
            assert p.returncode and 'capacity' in p.stdout + p.stderr
        else:
            vectors(meta['pins'].values(), steps)
    for part, meta in max5_images():
        path.write_bytes(Path('max.jed').read_bytes())
        vectors(meta['pins'].values(), ['000Z', '101L', '1C1H', '000Z', '0C1L'])
    path.write_bytes(image())
    vectors([2, 13, 22], steps)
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


if __name__ == '__main__':
    tool = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as directory:
        prev = os.getcwd()
        try:
            os.chdir(directory)
            check()
        finally:
            os.chdir(prev)
