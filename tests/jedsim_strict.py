# SPDX-License-Identifier: BSD-2-Clause
"""The caller chooses the admission policy, independently of output mode."""
from pathlib import Path
import subprocess
import sys
import tempfile


def check(path, content, success, strict=True):
    path.write_bytes(content)
    for mode in (['--equations', '--json'], ['-e', 'step']):
        p = subprocess.run([sys.argv[1], *mode, '-d', 'p16l8', *(['--strict'] if strict else []),
                            str(path)], capture_output=True, timeout=15)
        assert p.returncode == (0 if success else 2), (mode, content, p.stderr)
        assert bool(p.stdout) == success, (mode, content, p.stdout,p.stderr)


with tempfile.TemporaryDirectory() as temp:
    f = Path(temp) / 'chip.jed'
    raw = b'\x02chip*QF2048*QP20*F0*L0 0*C0000*\x03'
    check(f, raw, True)
    check(f, raw + b'0000', True)
    check(f, raw + b'%04X' % sum(raw), True)
    for bad in (raw[1:], raw[:-1], raw + b'FFFF', raw.replace(b'F0', b'F0extra')):
        check(f, bad, False)
        check(f, bad, True, strict=False)
    for old, new in ((b'C0000', b'C0001'), (b'C0000', b'C0001*C0000'),
                     (b'L0 0', b'L0 '), (b'QP20', b'QP20x'), (b'QF2048', b'QF2048*QF2048'),
                     (b'chip', b'chip\0'), (b'chip', b'chip\x02')):
        check(f, raw.replace(old, new), False)
