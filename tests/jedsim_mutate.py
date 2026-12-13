# SPDX-License-Identifier: BSD-2-Clause
"""Deterministic input mutations for the sanitizer job."""
import argparse
import json
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile

from jedsim_classic import crc, image

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'src/sim/pld/tests'))
from devices import BY_NAME
from equations import jedec, probe_map


def mutations(data, rng, count):
    yield data
    for i in range(count):
        offset = rng.randrange(len(data))
        if i % 4 == 0:
            yield data[:offset]
        elif i % 4 == 1:
            yield data[:offset] + rng.choice((b'\x00', b'\x02*', b'*QF0*', b'999999999999')) + data[offset:]
        else:
            buf = bytearray(data)
            buf[offset] ^= 1 << rng.randrange(8)
            if data.startswith(b'POF') and i % 4 == 2:
                # Exercise the record checks after a valid trailer.
                buf[-2:] = struct.pack('<H', crc(buf[:-2]))
            yield buf


def check(tool, args, path, original):
    proc = subprocess.run([tool, *args, path], capture_output=True, timeout=10)
    # Sanitizer diagnostics must also fail on platforms where a checker
    # reports the same exit status as a regular rejection.
    msg = proc.stderr[:512]
    assert b'Sanitizer' not in proc.stderr and b'runtime error:' not in proc.stderr, msg
    if proc.returncode == 0:
        assert proc.stdout
        if '--format=graph-json' in args:
            assert json.loads(proc.stdout)['schema'] == 1
    else:
        assert not original and proc.returncode == 2 and not proc.stdout, (proc.returncode, msg)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('bin', type=Path)
    parser.add_argument('--count', type=int, default=64)
    parser.add_argument('--seed', type=int, default=2455)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    samples = {'EP610': image()}
    for name in ('PAL16L8', 'GAL22V10', 'MAPL128'):
        d = BY_NAME[name]
        samples[name] = jedec(d, probe_map(d, [('X', '!Y')]))
    with tempfile.TemporaryDirectory() as tmp:
        for name, data in samples.items():
            path = Path(tmp) / (name + ('.pof' if name == 'EP610' else '.jed'))
            for i, blob in enumerate(mutations(data, rng, args.count)):
                path.write_bytes(blob)
                try:
                    check(args.bin / 'jedsim', ['--equations', '--strict', '--format=graph-json'], path, i == 0)
                    check(args.bin / 'jed2pld', ['-s', '-o', '-', '--format=opal'], path, i == 0 and name != 'EP610')
                except Exception as exc:
                    raise RuntimeError(f'{name} seed {args.seed} mutation {i}') from exc
    print(f'{len(samples)} inputs, {args.count} mutations each, both CLIs')


if __name__ == '__main__':
    main()
