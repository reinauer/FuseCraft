#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, FuseCraft team
"""Exercise the inspector without a device library or compiler."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    tool = str(Path(sys.argv[1]).resolve())
    checks = 0
    with tempfile.TemporaryDirectory(prefix='jedinspect-') as tmp:
        root = Path(tmp)

        def run(*args, code=0, error=None):
            nonlocal checks
            p = subprocess.run([tool, *map(str, args)], capture_output=True,
                               text=True, timeout=10)
            assert p.returncode == code, (args, p.returncode, p.stdout, p.stderr)
            if error is not None:
                assert error in p.stderr, (args, p.stderr)
            checks += 1
            return p.stdout

        # 0x55 + 0x01 = 0x56, including the partial final fuse byte.
        a = root / 'map with spaces.jed'
        a.write_bytes(b'prefix\x02Quoted "design"\\\r\n\xff*QP20*QF9*F0*'
                      b'L0 101010101*C0056*\x030000')
        before = a.read_bytes()
        report = json.loads(run('--json', '--fuses', '1:8', a))
        assert report['fuses'] == 9 and report['pins'] == 20
        assert report['ones'] == 5 and report['zeros'] == 4
        assert report['checksum'] == '0056' and report['checksum_present']
        assert report['stx'] and report['etx']
        assert not report['transmission_checksum_checked']
        assert report['transmission_checksum_status'] == 'disabled'
        assert report['transmission_checksum'] == '0000'
        raw = before[before.index(2):before.index(3) + 1]
        assert report['transmission_checksum_computed'] == f'{sum(c & 127 for c in raw) & 65535:04X}'
        assert report['range'] == {'start': 1, 'count': 8, 'bits': '01010101'}
        assert report['design'] == 'Quoted "design"\\\n\xff'
        assert 'L000001 01010101' in run('--fuses', '1:8', a)

        b = root / 'equivalent.jed'
        b.write_text('different text*qf0*f1*l1 0*l3 0*l5 0*l7 01*c56*')
        assert json.loads(run('--json', '--diff', b, a))['comparison']['count'] == 0
        changed = root / 'changed.jed'
        changed.write_bytes(b'\x02*QF9*F0*\x030000')
        report = json.loads(run('--json', '--diff', changed, '--limit', '2', a, code=1))
        comparison = report['comparison']
        assert comparison['count'] == 5 and comparison['truncated']
        assert comparison['differences'] == [
            {'fuse': 0, 'left': 1, 'right': 0},
            {'fuse': 2, 'left': 1, 'right': 0}]
        report = json.loads(run('--json', '--diff', changed, '--limit', '0', a, code=1))
        assert report['comparison']['differences'] == []
        assert 'listing limited' in run('--diff', changed, '--limit', '0', a, code=1)
        short = root / 'short.jed'
        short.write_bytes(b'\x02*QF8*L0 10101010*\x03')
        report = json.loads(run('--json', '--diff', short, a, code=1))
        assert report['comparison']['differences'] == [{'fuse': 8, 'left': 1, 'right': None}]
        assert not json.loads(run('--json', short))['checksum_present']

        # Raw transmission bytes include both framing characters, preserve
        # line endings and exclude parity bits and any leading preamble.
        payload = b'*QF9*F0*L0 101010101*C0056*'
        framed = root / 'framed.jed'
        for heading in (b'plain', b'line\nend', b'line\r\nend', b'line\rend',
                        b'parity\xff\x80\x8a', b'wrap' + b'Z' * 2000):
            body = b'\x02' + heading + payload + b'N\xff\r\n*\x03'
            checksum = sum(c & 127 for c in body) & 65535
            assert checksum
            for suffix in (b'', b'\r\n', b'\t \n\x1a'):
                framed.write_bytes(b'ignored\xff\x03' + body + f'{checksum:04x}'.encode() + suffix)
                report = json.loads(run('--json', framed))
                assert report['transmission_checksum_checked']
                assert report['transmission_checksum_status'] == 'verified'
                assert report['transmission_checksum'] == f'{checksum:04X}'
                assert report['transmission_checksum_computed'] == f'{checksum:04X}'
                assert report['checksum'] == '0056'
        assert '(verified)' in run(framed)
        comparison = json.loads(run('--json', '--diff', framed, a))['comparison']
        assert comparison['count'] == 0 and comparison['transmission_checksum_checked']
        assert comparison['transmission_checksum'] == f'{checksum:04X}'
        assert comparison['transmission_checksum_status'] == 'verified'

        body = b'\x02known' + payload + b'\x03'
        checksum = sum(body) & 65535
        trailer = f'{checksum:04X}'.encode()
        framed.write_bytes(body + b'\r\n\t ' + trailer + b'\r\n\x1a')
        assert json.loads(run('--json', framed))['transmission_checksum_checked']
        # Header damage leaves the fuse checksum unchanged, but fails the
        # transmission checksum. Inspect both sides before comparing fuses.
        for damaged in (body.replace(b'known', b'Known') + trailer,
                        body + f'{checksum ^ 1:04X}'.encode(),
                        body[1:] + trailer):
            framed.write_bytes(damaged)
            assert not run('--json', framed, code=2, error='transmission checksum')
            assert not run('--json', '--diff', framed, a, code=2, error='transmission checksum')
            assert not run('--json', '--diff', a, framed, code=2, error='transmission checksum')
        # A trailer is one complete four-digit token, not arbitrary text
        # searched for digits. A DOS EOF marker is allowed only at the end.
        for tail in (b'0', b'00', b'000', b'00000', b'000G', b'FFFFF',
                     b'1234junk', b'1234 extra', b'0000 extra', b'text 0000',
                     b'00 00', b'\x00', b'\x1a0000', b'0000\x1a\n'):
            framed.write_bytes(body + tail)
            assert not run('--json', framed, code=2, error='malformed transmission checksum')
        for prefix in (b'\x02known', b'known'):
            for tail, status, recorded in ((b'', 'absent', None),
                                           (b'\r\n\x1a', 'absent', None),
                                           (b'0000\n\x1a', 'disabled', '0000')):
                framed.write_bytes(prefix + payload + b'\x03' + tail)
                report = json.loads(run('--json', framed))
                assert not report['transmission_checksum_checked']
                assert report['transmission_checksum_status'] == status
                assert report['transmission_checksum'] == recorded
                assert (report['transmission_checksum_computed'] is not None) == prefix.startswith(b'\x02')
        # A C field still permits files without ETX; no trailer can be
        # located or calculated without complete framing.
        framed.write_bytes(b'\x02known' + payload)
        report = json.loads(run('--json', framed))
        assert report['transmission_checksum_status'] == 'absent'
        assert report['transmission_checksum_computed'] is None
        assert not report['transmission_checksum_checked']

        for text in [b'\x02*QF9*F0*C0001*\x03', b'\x02*QF9*F0*',
                     b'\x02*QF9*L0 0*\x03', b'\x02*QF1*L0 01*\x03',
                     b'\x02*QF4000001*F0*\x03', b'\x02*QF9*L0 0x*\x03']:
            invalid = root / 'invalid.jed'
            invalid.write_bytes(text)
            assert not run('--json', invalid, code=2)
        for bounds in ['9:1', '8:2', '0:0', '-1:2', '1:-2', '1:2x',
                       '9999999999999999999999:1', '1', ':1']:
            run('--fuses', bounds, a, code=2)
        run('--limit', '-1', a, code=2)
        run('--limit', '2x', a, code=2)
        run('--unknown', a, code=2)
        run(code=2)
        run(a, b, code=2)
        run(root / 'missing.jed', code=2)
        run('--diff', root / 'missing.jed', a, code=2)
        assert 'Usage:' in run('--help')
        assert json.loads(run('--json', '--', a))['fuses'] == 9
        assert a.read_bytes() == before
    print(f'{checks} inspector cases passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
