# SPDX-License-Identifier: BSD-2-Clause
"""Run a real fitted timing simulation through the local FuseCraft Web API."""
import http.client
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from urllib.parse import parse_qs, urlsplit


binary = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix='webcupl-timing-') as temporary:
    root = Path(temporary)
    project = root / 'nested project'
    project.mkdir()
    source = b'Name timed; Device f1502plcc44;\n$include ../logic.inc\n'
    logic = b'pin 43=clk; pin 4=a; pin 5=b; pin 16=y; pin 17=q; y=a&b; q.d=a; q.ck=clk;\n'
    vectors = b'Name timed; ORDER: clk,a,b,y,q; VECTORS:\n001**\n011**\nC11**\n'
    (project / 'timed.pld').write_bytes(source)
    (project / 'timed.si').write_bytes(vectors)
    (root / 'logic.inc').write_bytes(logic)
    # A timing run must not replace an existing functional build or recording
    # until its compiler, fitter and simulator have completed successfully.
    previous = b'previous project artifact\n'
    for suffix in ('jed', 'fit', 'timing.vcd'):
        (project / ('timed.' + suffix)).write_bytes(previous)
    proc = subprocess.Popen([str(binary), '--no-browser', str(root)],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        address = ''
        for _ in range(3):
            line = proc.stdout.readline().strip()
            if line.startswith('http://'):
                address = line
        assert address, 'No local workspace URL'
        parsed = urlsplit(address)
        token = parse_qs(parsed.fragment)['token'][0]

        def request(path, data=None):
            connection = http.client.HTTPConnection(parsed.hostname, parsed.port, timeout=10)
            headers = {'Authorization': 'Bearer ' + token, 'Content-Type': 'application/json'}
            connection.request('POST' if data is not None else 'GET', path,
                               json.dumps(data) if data is not None else None, headers)
            response = connection.getresponse()
            body = json.loads(response.read())
            connection.close()
            return response.status, body

        def wait_job():
            deadline = time.monotonic() + 60
            while time.monotonic() < deadline:
                status, job = request('/api/job')
                assert status == 200, job
                if not job['running']:
                    return job
                time.sleep(.05)
            raise AssertionError('Timing simulation did not complete')

        payload = {'source': 'nested project/timed.pld', 'action': 'timing',
                   'options': {'vectorPeriodPs': 100000, 'compiler': {'minimization': 2}}}
        for invalid in (0, 5, 1000000000004, '100000'):
            invalid_payload = dict(payload, options={'vectorPeriodPs': invalid})
            assert request('/api/run', invalid_payload)[0] == 400
        status, job = request('/api/run', payload)
        assert status == 200, job
        job = wait_job()
        assert job['exitCode'] == 0 and not job['cancelled'], job
        assert job['waveform'] == 'nested project/timed.timing.vcd', job
        assert 'FUSECRAFT_TIMING_COMPLETE' in job['output'], job
        recording = (project / 'timed.timing.vcd').read_bytes()
        assert b'$timescale' in recording and b'$enddefinitions' in recording
        assert (project / 'timed.pld').read_bytes() == source
        assert (project / 'timed.si').read_bytes() == vectors
        assert (root / 'logic.inc').read_bytes() == logic
        for suffix in ('jed', 'fit'):
            assert (project / ('timed.' + suffix)).read_bytes() == previous
        assert request('/api/file?path=nested%20project/timed.timing.vcd')[0] == 200

        assert request('/api/run', payload)[0] == 200
        assert request('/api/stop', {})[0] == 200
        job = wait_job()
        assert job['cancelled'] and job['exitCode'] == -1 and not job['waveform'], job
        assert (project / 'timed.timing.vcd').read_bytes() == recording

        (project / 'timed.pld').write_text('Name timed; Device f1502plcc44; invalid syntax!\n')
        assert request('/api/run', payload)[0] == 200
        job = wait_job()
        assert job['exitCode'] != 0 and not job['waveform'], job
        assert (project / 'timed.timing.vcd').read_bytes() == recording

        xc_source = ('Name xctimed; Device xc9536xlpc44;\n'
                     'Pin 5=clk; Pin 1=a; Pin 2=q; q.d=a; q.ck=clk;\n')
        (project / 'xctimed.pld').write_text(xc_source)
        xc_payload = {'source': 'nested project/xctimed.pld', 'action': 'timing',
                      'options': {'vectorPeriodPs': 100000}}
        for vectors, period, expected_violations in (
                ('ORDER: clk,a,q; VECTORS:\n00*\nC1*\nC0*\n', 100000, False),
                ('ORDER: clk,!a,!q; VECTORS:\nP01\nP0N\n01*\n', 100000, False),
                ('ORDER: clk,a,q; VECTORS:\n00*\nC1*\nC0*\nC1*\n', 8000, True)):
            (project / 'xctimed.si').write_text(vectors)
            xc_payload['options']['vectorPeriodPs'] = period
            assert request('/api/run', xc_payload)[0] == 200
            job = wait_job()
            assert job['waveform'] == 'nested project/xctimed.timing.vcd', job
            assert 'FUSECRAFT_TIMING_COMPLETE' in job['output'], job
            assert 'xc95fit' in job['output'], job
            checks = [item for item in job['diagnostics']
                      if item['code'] in ('timing-setup', 'timing-hold')]
            assert bool(checks) == expected_violations, job
            assert job['exitCode'] == int(expected_violations), job
            if checks:
                assert all(item['file'] == 'nested project/xctimed.si'
                           and item['line'] > 0 and item['vector'] > 0 for item in checks), job
            assert b'$enddefinitions' in (project / 'xctimed.timing.vcd').read_bytes()
            assert (project / 'xctimed.pld').read_text() == xc_source
            assert (project / 'xctimed.si').read_text() == vectors
        # ispMACH 4000: machfitr fits the PLA again for its netlist and SDF.
        lc_source = ('Name lctimed; Device lc4032v-tq44;\n'
                     'Pin 39=clk; Pin 2=a; Pin 3=b; Pin 14=y; Pin 15=q; y=a&b; q.d=a; q.ck=clk;\n')
        lc_vectors = 'ORDER: clk,a,b,y,q; VECTORS:\n001**\n011**\nC11**\n'
        (project / 'lctimed.pld').write_text(lc_source)
        (project / 'lctimed.si').write_text(lc_vectors)
        assert request('/api/run', {'source': 'nested project/lctimed.pld', 'action': 'timing',
                                    'options': {'vectorPeriodPs': 100000}})[0] == 200
        job = wait_job()
        assert job['exitCode'] == 0 and job['waveform'] == 'nested project/lctimed.timing.vcd', job
        assert 'FUSECRAFT_TIMING_COMPLETE' in job['output'] and 'machfitr' in job['output'], job
        assert b'$enddefinitions' in (project / 'lctimed.timing.vcd').read_bytes()
        assert not (project / 'lctimed.jed').exists() and not (project / 'lctimed.vo').exists()
        print('PASS: local timing API, all three fitters, preload, violations, cancellation and preserved artifacts')
    finally:
        proc.terminate()
        try:
            proc.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.communicate()
