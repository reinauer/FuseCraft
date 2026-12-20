# SPDX-License-Identifier: BSD-2-Clause
"""Build the seed corpus for the reader fuzzer, or replay it.

    corpus.py DIR            write the seeds into DIR
    corpus.py --replay BIN   replay the seeds through the jed_readers binary

The seeds are the checked-in JEDEC maps and the synthetic JEDEC, POF and
XEPLD images that the family tests generate.
"""
import gzip
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile

TESTS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TESTS))
sys.path.insert(0, str(TESTS.parent / 'src/sim/pld/tests'))

# Generators that write one named file per yielded image.
GENERATED = [
    ('jedsim_max7000', 'm7.pof'),
    ('jedsim_max9000', 'm9.pof'),
    ('jedsim_max5lab', 'lab.pof'),
    ('jedsim_max5000', 'max.jed'),
    ('jedsim_max5000', 'max.pof'),
    ('jedsim_xepld', 'xe.jed'),
    ('jedsim_isplsi', 'lsi.jed'),
    ('jedsim_flash370', 'flash.jed'),
    ('jedsim_ultra37k', 'ultra.jed'),
    ('jedsim_cr2', 'cr.jed'),
]


def seeds(work):
    """Yield (name, bytes) for every seed, generating files in work."""
    for path in sorted(TESTS.rglob('*.jed.gz')):
        yield path.name[:-3], gzip.decompress(path.read_bytes())
    prev = os.getcwd()
    os.chdir(work)
    try:
        import jedsim_classic
        yield 'classic.pof', jedsim_classic.image()
        for module, name in GENERATED:
            images = __import__(module).images
            last = None
            for _ in images():
                data = Path(name).read_bytes()
                if data != last:
                    yield name, data
                last = data
        from devices import DEVICES
        from equations import jedec, probe_map
        for d in DEVICES:
            yield d.name + '.jed', jedec(d, probe_map(d, [('X', '!Y')]))
    finally:
        os.chdir(prev)


def write(directory):
    directory = directory.resolve()
    directory.mkdir(parents=True, exist_ok=True)
    count = 0
    with tempfile.TemporaryDirectory() as work:
        for name, data in seeds(work):
            digest = hashlib.sha1(data).hexdigest()[:12]
            (directory / f'{digest}-{name}').write_bytes(data)
            count += 1
    return count


def batches(files, limit=24000):
    """Split files into runs whose command lines stay under Windows' 32,767 characters."""
    batch, size = [], 0
    for name in files:
        if batch and size + len(name) + 3 > limit:
            yield batch
            batch, size = [], 0
        batch.append(name)
        size += len(name) + 3
    if batch:
        yield batch


def main():
    if len(sys.argv) == 3 and sys.argv[1] == '--replay':
        binary = Path(sys.argv[2]).resolve()
        with tempfile.TemporaryDirectory() as tmp:
            corpus = Path(tmp) / 'corpus'
            count = write(corpus)
            files = sorted(str(p) for p in corpus.iterdir())
            assert count > 100 and len(files) > 100, count
            status = 0
            for batch in batches(files):
                out = subprocess.run([binary, *batch], capture_output=True, text=True, timeout=1200)
                sys.stdout.write(out.stdout)
                sys.stderr.write(out.stderr)
                status = status or out.returncode
            return status
    if len(sys.argv) == 2:
        print(write(Path(sys.argv[1])), 'seeds')
        return 0
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == '__main__':
    sys.exit(main())
