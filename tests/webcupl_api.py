# SPDX-License-Identifier: BSD-2-Clause
"""Exercise the local workspace with real compiler/simulator subprocesses."""
import http.client
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
from urllib.parse import urlsplit, parse_qs, quote, urlencode

binary = Path(sys.argv[1]).resolve()
source = Path(__file__).resolve().parent.parent / 'doc/help/examples'
with tempfile.TemporaryDirectory(prefix='webcupl-api-') as temporary:
    root = Path(temporary)
    for name in ('counter.pld', 'counter.si'):
        shutil.copyfile(source / name, root / name)
    proc = subprocess.Popen([str(binary), '--no-browser', str(root)],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        address = ''
        for _ in range(3):
            line = proc.stdout.readline().strip()
            if line.startswith('http://'):
                address = line
        assert address, proc.stderr.read() if proc.poll() is not None else 'No launch URL'
        parsed = urlsplit(address)
        token = parse_qs(parsed.fragment)['token'][0]

        def request(path, method='GET', data=None, auth=True, extra=None):
            connection = http.client.HTTPConnection(parsed.hostname, parsed.port, timeout=10)
            headers = {'Authorization': 'Bearer ' + token} if auth else {}
            if data is not None:
                headers['Content-Type'] = 'application/json'
            headers.update(extra or {})
            connection.request(method, path, None if data is None else json.dumps(data), headers)
            response = connection.getresponse()
            status = response.status
            body = response.read()
            connection.close()
            if path.startswith('/api/'):
                body = json.loads(body)
            return status, body

        assert request('/')[0] == 200
        assert request('/api/workspace', auth=False)[0] == 401
        assert request('/api/workspace', extra={'Origin': 'https://example.org'})[0] == 403
        assert request('/api/workspace', extra={'Host': 'example.org'})[0] == 403
        status, workspace = request('/api/workspace')
        assert status == 200 and len(workspace['files']) == 2
        assert isinstance(workspace['designer'], str) and workspace['designer']
        assert ';' not in workspace['designer']

        # File > New Project and New Simulation run the native generators.
        status, devices = request('/api/devices')
        assert status == 200 and len(devices['devices']) == workspace['deviceCount']
        g22v10 = next(d for d in devices['devices'] if d['name'] == 'g22v10')
        assert g22v10['pins'] == 24 and g22v10['package'], g22v10
        cupl = binary.parent / ('cupl.exe' if binary.suffix == '.exe' else 'cupl')
        spec = ('name=Gate\ndevice=g22v10\nlanguage=verilog\ninput=*;a;0\ninput=*;b;1;Clock\n'
                'output=*;q;1\npinnode=;t;0\n')

        def native(*args, stdin):
            done = subprocess.run([str(cupl), *args], input=stdin.encode(), capture_output=True,
                                  timeout=30)
            return done.returncode, done.stdout.decode()

        prints = ['spec', 'source', 'pins', 'module', 'unnumbered']
        status, generated = request('/api/generate', 'POST', {'requests': [
            {'kind': 'design', 'input': spec, 'print': p} for p in prints]})
        assert status == 200, generated
        for p, result in zip(prints, generated['results']):
            assert (result['status'], result['output']) == native(
                '--new-design', '-', '--print', p, stdin=spec), (p, result)
        assert 'input=' in generated['results'][0]['output'] and '*' not in generated['results'][0]['output']
        status, written = request('/api/generate', 'POST', {'requests': [
            {'kind': 'design', 'input': spec + 'file=gate\n', 'write': True}]})
        files = {f['path']: f['text'] for f in written['results'][0]['files']}
        assert status == 200 and sorted(files) == ['gate.pins', 'gate.v'], written
        assert files['gate.v'] == native('--new-design', '-', stdin=spec)[1]
        assert not (root / 'gate.v').exists()
        design = (source / 'counter.pld').read_text(encoding='latin-1')
        status, simulation = request('/api/generate', 'POST', {'requests': [
            {'kind': 'simulation', 'fromPld': True, 'input': design, 'print': 'spec'},
            {'kind': 'simulation', 'fromPld': True, 'input': design}]})
        assert status == 200
        signals, si = simulation['results']
        assert signals['output'] == native('--new-simulation', '--from-pld', '-', '--print', 'spec',
                                           stdin=design)[1]
        assert si['output'] == native('--new-simulation', '--from-pld', '-', stdin=design)[1]
        assert 'signal=' in signals['output'] and 'ORDER:' in si['output']
        status, again = request('/api/generate', 'POST', {'requests': [
            {'kind': 'simulation', 'input': signals['output']}]})
        assert again['results'][0]['output'] == si['output']
        status, failed = request('/api/generate', 'POST', {'requests': [
            {'kind': 'design', 'input': 'input=*;a;bad\n'}]})
        assert status == 200 and failed['results'][0]['status'] == 1
        assert 'active low' in failed['results'][0]['errors']
        for bad in ({'kind': 'design', 'input': '', 'fromPld': True}, {'kind': 'shell', 'input': ''},
                    {'kind': 'design', 'input': '', 'print': 'si'}, {'kind': 'design'}):
            assert request('/api/generate', 'POST', {'requests': [bad]})[0] == 400, bad
        assert request('/api/generate', 'POST', {'requests': []})[0] == 400
        assert request('/api/file?path=../outside.pld')[0] == 404
        original = request('/api/file?path=counter.pld')[1]
        assert original['editable'] and original['encoding'] == 'UTF-8'
        # External modifications must never be silently overwritten.
        (root / 'counter.pld').write_text(original['text'] + '\n/* external */\n')
        assert request('/api/file?path=counter.pld', 'PUT',
                       {'text': original['text'], 'revision': original['revision']})[0] == 409
        current = request('/api/file?path=counter.pld')[1]
        assert request('/api/file?path=counter.pld', 'PUT',
                       {'text': original['text'], 'revision': current['revision']})[0] == 200
        # Preserve line endings and legacy single-byte source text.
        legacy = b'/* caf\xe9 */\r\nPin 2 = a;\r\n'
        (root / 'legacy.inc').write_bytes(legacy)
        value = request('/api/file?path=legacy.inc')[1]
        assert value['encoding'] == 'Latin-1' and value['newline'] == 'CRLF'
        assert request('/api/file?path=legacy.inc', 'PUT',
                       {'text': value['text'].replace('a;', 'b;'), 'revision': value['revision']})[0] == 200
        assert (root / 'legacy.inc').read_bytes() == legacy.replace(b'a;', b'b;')

        # Creation never replaces an existing file; renames retain exact bytes.
        status, created = request('/api/file', 'POST', {'path': 'nested/new.inc', 'text': '/* new */\n'})
        assert status == 200 and created['editable'], created
        assert request('/api/file', 'POST', {'path': 'nested/new.inc', 'text': 'overwrite'})[0] == 409
        assert (root / 'nested/new.inc').read_text() == '/* new */\n'
        # Decode URI path values once, including slashes and literal escapes.
        encoded_name = 'nested files/source+%2F.inc'
        assert request('/api/file', 'POST', {'path': encoded_name, 'text': 'before\n'})[0] == 200
        encoded_query = '/api/file?' + urlencode({'path': encoded_name}, quote_via=quote)
        status, encoded_file = request(encoded_query)
        assert status == 200 and encoded_file['text'] == 'before\n', encoded_file
        assert request(encoded_query, 'PUT',
                       {'text': 'after\n', 'revision': encoded_file['revision']})[0] == 200
        assert (root / encoded_name).read_text() == 'after\n'
        assert request('/api/file?path=%2E%2E%2Foutside.pld')[0] == 404
        for path in ('../escape.pld', '.hidden/file.pld', 'nested/../escape.pld', 'new.jed',
                     'build/new.pld', 'nested/node_modules/new.pld'):
            assert request('/api/file', 'POST', {'path': path, 'text': ''})[0] == 400
        value = request('/api/file?path=legacy.inc')[1]
        assert request('/api/rename', 'POST', {'path': 'legacy.inc', 'newPath': 'nested/new.inc', 'revision': value['revision']})[0] == 409
        assert request('/api/rename', 'POST', {'path': 'legacy.inc', 'newPath': 'nested/renamed.inc', 'revision': 'stale'})[0] == 409
        assert request('/api/rename', 'POST', {'path': 'legacy.inc', 'newPath': 'nested/renamed.inc', 'revision': value['revision']})[0] == 200
        assert not (root / 'legacy.inc').exists()
        assert (root / 'nested/renamed.inc').read_bytes() == legacy.replace(b'a;', b'b;')

        def run(action, selected='counter.pld', options=None):
            data = {'source': selected, 'action': action}
            if options is not None:
                data['options'] = options
            status, job = request('/api/run', 'POST', data)
            assert status == 200, job
            for _ in range(200):
                job = request('/api/job')[1]
                if not job['running']:
                    return job
                time.sleep(.05)
            raise AssertionError('Job did not finish')

        job = run('simulate')
        assert job['exitCode'] == 0 and job['waveform'] == 'counter.wo', job
        assert (root / 'counter.jed').is_file()
        status, wave = request('/api/waveform?' + urlencode({'path': job['waveform']}))
        assert status == 200 and wave['count'] == 20 and not wave['errors'], wave
        count = next(s for s in wave['signals'] if s['name'] == 'count')
        assert count['bus'] and count['width'] == 4
        assert count['values'][:4] == ['0', '1', '2', '2'], count
        assert request('/api/file?path=counter.jed', 'PUT', {})[0] == 403
        design = request('/api/design?path=counter.pld')[1]
        assert design['known'] and design['device'] == 'g22v10' and design['pins'] == 24
        assert any(p['number'] == 18 and p['output'] for p in design['assignments'])
        # Fuse simulation works without ABS and never rebuilds the source.
        before_jed = (root / 'counter.jed').read_bytes()
        (root / 'counter.abs').unlink()
        job = run('jedec', 'counter.jed')
        assert job['exitCode'] == 0 and job['waveform'] == 'counter.wo', job
        assert not (root / 'counter.abs').exists()
        assert (root / 'counter.jed').read_bytes() == before_jed
        # Compiler options are structured flags; comparison preserves its input maps.
        gate = 'Name Gate; Device g22v10; Pin 2=a; Pin 23=q; q=a;\n'
        assert request('/api/file', 'POST', {'path': 'gate.pld', 'text': gate})[0] == 200
        job = run('build', 'gate.pld', {'compiler': {'minimization': 2, 'edif': True, 'pla': True}})
        assert job['exitCode'] == 0 and '-m2' in job['output'], job
        assert (root / 'gate.edf').exists() and (root / 'gate.pla').exists()
        assert request('/api/file', 'POST', {'path': '-dash.pld', 'text': gate})[0] == 200
        assert run('build', '-dash.pld')['exitCode'] == 0
        shutil.copyfile(root / 'gate.jed', root / 'reference.jed')
        job = run('compare', 'gate.jed', {'reference': 'reference.jed'})
        assert job['exitCode'] == 0 and 'Equivalent:' in job['output'], job
        (root / 'gate.pld').write_text(gate.replace('q=a;', 'q=!a;'))
        assert run('build', 'gate.pld')['exitCode'] == 0
        job = run('compare', 'gate.jed', {'reference': 'reference.jed'})
        assert job['exitCode'] == 1 and 'Not equivalent:' in job['output'], job
        assert request('/api/run', 'POST', {'source': 'gate.pld', 'action': 'build', 'options': {'compiler': {'minimization': 99}}})[0] == 400
        assert request('/api/run', 'POST', {'source': 'gate.jed', 'action': 'compare', 'options': {'reference': '../reference.jed'}})[0] == 400
        # Diagnostics carry source coordinates; a failed build cannot start simulation.
        (root / 'counter.pld').write_text(original['text'].replace('Pin 2  = en;', 'Pin 99 = en;'))
        job = run('simulate')
        assert job['exitCode'] != 0 and job['phase'] == 'compile' and not job['waveform'], job
        assert any(d['line'] > 0 and d['file'] == 'counter.pld' for d in job['diagnostics']), job
        assert request('/api/run', 'POST', {'source': 'counter.pld', 'action': 'shell'})[0] == 400
        # ABEL-HDL and PALASM sources build through their front ends; the
        # design view reads the CUPL text they become.
        module = ("module abl\nabl device 'P16V8';\na, b pin 2, 3;\ny pin 19 istype 'com';\n"
                  "equations\ny = a & b;\ntest_vectors ([a, b] -> y)\n[1, 1] -> 1;\n[0, 1] -> 0;\nend\n")
        status, created = request('/api/file', 'POST', {'path': 'abl.abl', 'text': module})
        assert status == 200 and created['editable'], created
        job = run('simulate', 'abl.abl')
        assert job['exitCode'] == 0 and job['waveform'] == 'abl.wo', job
        assert (root / 'abl.jed').is_file() and (root / 'abl.synth').is_file()
        assert request('/api/file?path=abl.synth')[1]['editable'] is False
        design = request('/api/design?path=abl.abl')[1]
        assert design['device'] == 'g16v8' and any(
            p['number'] == 19 and p['output'] for p in design['assignments']), design
        (root / 'abl.abl').write_text(module.replace('y = a & b;', 'y = a & c;'))
        job = run('build', 'abl.abl')
        assert job['exitCode'] != 0 and any(
            d['file'] == 'abl.abl' and d['line'] == 6 and d['severity'] == 'Error'
            for d in job['diagnostics']), job
        pds = ('TITLE gate\nPATTERN p\nREVISION 1\nAUTHOR a\nCOMPANY c\nDATE d\n'
               'CHIP gate PAL16L8\nA B NC NC NC NC NC NC NC GND\n'
               'NC Y NC NC NC NC NC NC NC VCC\nEQUATIONS\n/Y = A * B\n')
        assert request('/api/file', 'POST', {'path': 'gate2.pds', 'text': pds})[0] == 200
        job = run('build', 'gate2.pds')
        assert job['exitCode'] == 0 and (root / 'gate2.cupl').is_file(), job
        design = request('/api/design?path=gate2.pds')[1]
        assert design['device'] == 'p16l8' and any(
            p['number'] == 12 and p['output'] for p in design['assignments']), design
        assert request('/api/stop', 'POST', {})[0] == 200
        print('PASS: workspace, access checks, conflict-safe saves, encoding, real build, simulation, waveforms, '
              'diagnostics, ABEL-HDL and PALASM sources')
    finally:
        proc.terminate()
        try:
            proc.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.communicate()
