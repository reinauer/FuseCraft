# SPDX-License-Identifier: BSD-2-Clause
"""Create, save, compile and simulate a VHDL project through local FuseCraft Web."""
import http.client
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from urllib.parse import parse_qs, quote, urlencode, urlsplit


binary = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix='webcupl-vhdl-') as temporary:
    root = Path(temporary)
    prefix = 'logic project/'
    source = prefix + 'counter.vhd'
    settings = {
        'top': 'counter', 'device': 'g22v10',
        'sources': ['helper entity.vhdl', 'counter.vhd'], 'pinFile': 'counter.pins',
        'architecture': 'rtl', 'vhdlStandard': '93', 'workLibrary': 'design_work',
        'generics': {'STEP': '1'},
        'librarySources': [{'library': 'common', 'path': 'packages/types.vhd'}],
    }
    inputs = {
        'counter.vhd': '''library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
library common;
use common.counter_types.all;
entity counter is
    generic (STEP : natural := 1);
    port (clk, reset : in std_logic; count : out counter_value);
end entity;
architecture rtl of counter is
    signal value : counter_value;
    signal rst : std_logic;
begin
    gate : entity work.reset_gate port map (reset, rst);
    count <= value;
    process (clk)
    begin
        if rising_edge(clk) then
            if rst = '1' then value <= (others => '0');
            else value <= value + STEP;
            end if;
        end if;
    end process;
end architecture;
''',
        'helper.vhd': '''library ieee; use ieee.std_logic_1164.all;
entity reset_gate is port (a : in std_logic; y : out std_logic); end entity;
architecture rtl of reset_gate is begin y <= a; end architecture;
''',
        'packages/types.vhd': '''library ieee; use ieee.numeric_std.all;
package counter_types is
    subtype counter_value is unsigned(7 downto 4);
end package;
''',
        'counter.pins': 'clk:1\nreset:2\ncount[4]:23\ncount[5]:22\ncount[6]:21\ncount[7]:20\n',
        'counter.si': 'ORDER:P1,P2,P20,P21,P22,P23;\nVECTORS:\nC1LLLL\nC0LLHL\nC0LHLL\nC0LHHL\nC0HLLL\n',
        'counter.rtl.json': json.dumps(settings),
    }
    process = subprocess.Popen([str(binary), '--no-browser', str(root)],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        address = ''
        for _ in range(3):
            line = process.stdout.readline().strip()
            if line.startswith('http://'):
                address = line
        assert address, 'No local workspace URL'
        parsed = urlsplit(address)
        token = parse_qs(parsed.fragment)['token'][0]

        def request(path, method='GET', data=None):
            connection = http.client.HTTPConnection(parsed.hostname, parsed.port, timeout=10)
            connection.request(method, path, json.dumps(data) if data is not None else None,
                               {'Authorization': 'Bearer ' + token, 'Content-Type': 'application/json'})
            response = connection.getresponse()
            status, body = response.status, json.loads(response.read())
            connection.close()
            return status, body

        def file_url(path):
            return '/api/file?' + urlencode({'path': path}, quote_via=quote)

        def save(path, text):
            status, original = request(file_url(path))
            assert status == 200 and original['editable'], original
            status, result = request(file_url(path), 'PUT',
                                     {'text': text, 'revision': original['revision']})
            assert status == 200, result
            return result

        def run(action='simulate'):
            status, job = request('/api/run', 'POST', {'source': source, 'action': action})
            assert status == 200, job
            deadline = time.monotonic() + 90
            while time.monotonic() < deadline:
                job = request('/api/job')[1]
                if not job['running']:
                    return job
                time.sleep(.05)
            raise AssertionError('VHDL job did not finish')

        # The frontend creates projects through the file API. Both VHDL
        # extensions must be writable and visible in the workspace tree.
        for name, text in inputs.items():
            status, created = request('/api/file', 'POST', {'path': prefix + name, 'text': text})
            assert status == 200 and created['editable'], (name, created)
        assert request('/api/file', 'POST', {'path': source, 'text': 'replace'})[0] == 409
        original = request(file_url(prefix + 'helper.vhd'))[1]
        status, renamed = request('/api/rename', 'POST', {
            'path': prefix + 'helper.vhd', 'newPath': prefix + 'helper entity.vhdl',
            'revision': original['revision'],
        })
        assert status == 200, renamed
        inputs['helper entity.vhdl'] = inputs.pop('helper.vhd')
        settings['generics']['STEP'] = '2'
        inputs['counter.rtl.json'] = json.dumps(settings)
        save(prefix + 'counter.rtl.json', inputs['counter.rtl.json'])
        save(source, inputs['counter.vhd'])
        status, workspace = request('/api/workspace')
        assert status == 200, workspace
        listed = {file['path']: file for file in workspace['files']}
        assert set(listed) == {prefix + name for name in inputs}, listed
        assert all(file['editable'] for file in listed.values()), listed

        job = run()
        assert job['exitCode'] == 0 and job['waveform'] == prefix + 'counter.wo', job
        folder = root / 'logic project'
        assert (folder / 'counter.jed').is_file()
        status, design = request('/api/design?' + urlencode({'path': source}, quote_via=quote))
        assert status == 200 and design['device'] == 'g22v10' and design['compiled'], design
        assert any(pin['name'] == 'count[4]' and pin['number'] == 23 for pin in design['assignments']), design
        status, wave = request('/api/waveform?' + urlencode({'path': job['waveform']}, quote_via=quote))
        assert status == 200 and wave['count'] == 5 and not wave['errors'], wave
        assert any(signal['name'] == 'count[4]' for signal in wave['signals']), wave
        for name, text in inputs.items():
            assert (folder / name).read_text() == text, name

        # An unavailable dependency must be rejected before spawning tools.
        missing = {**settings, 'librarySources': [{'library': 'common', 'path': 'packages/missing.vhd'}]}
        save(prefix + 'counter.rtl.json', json.dumps(missing))
        status, failure = request('/api/run', 'POST', {'source': source, 'action': 'build'})
        assert status == 400 and 'missing.vhd' in failure['error'], failure
        save(prefix + 'counter.rtl.json', inputs['counter.rtl.json'])

        save(prefix + 'helper entity.vhdl', 'entity reset_gate is\n invalid declaration;\nend;\n')
        job = run('build')
        assert job['exitCode'] != 0 and job['phase'] == 'compile', job
        assert any(item['file'] == prefix + 'helper entity.vhdl' and item['line'] == 2 and item['column'] > 0
                   for item in job['diagnostics']), job
        print('PASS: local VHDL project creation, saving, libraries, generics, simulation, indexed labels and diagnostics')
    finally:
        process.terminate()
        try:
            process.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.communicate()
