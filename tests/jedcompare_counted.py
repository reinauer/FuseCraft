# SPDX-License-Identifier: BSD-2-Clause
"""Exercise counted interfaces in both comparison engines."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from jedsim_packages import images


def check(tool, path, count, pins):
    def run(expected, *options):
        result = subprocess.run([tool, *options, path], capture_output=True, text=True, timeout=40)
        assert result.returncode == expected, (path, options, result.stdout, result.stderr)
        return result.stdout + result.stderr

    assert 'raw storage' in run(0, '--list-state')
    assert f'no pin P{count+1}' in run(2, '--sequential', '-i', str(count+1), path)
    # The bidirectional feedback path requires an external driver.
    # Its unresolved output must not be reported as equivalent.
    assert 'inconclusive' in run(2, '--sequential', '-i', str(count), path)
    # Compare y1 and y2, including positions above 255. Stop exhaustive
    # exploration early and verify the distinct sampled result.
    ignored = ','.join(str(pins[k]) for k in ('io', 'y3', 'y4', 'y5'))
    out = run(3, '--sequential', '-i', ignored, '--max-transitions', '2',
              '--sample', '2', '--sample-length', '3', path)
    assert 'Outputs compared: 2' in out and 'Not a proof' in out, out


if __name__ == '__main__':
    tool = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        prev = os.getcwd()
        try:
            os.chdir(tmp)
            for path, count, meta in images():
                if count >= 256:
                    check(tool, path, count, meta['pins'])
        finally:
            os.chdir(prev)
