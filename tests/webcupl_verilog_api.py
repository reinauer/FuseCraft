# SPDX-License-Identifier: BSD-2-Clause
"""Compile and simulate a portable Verilog project through local FuseCraft Web."""
import http.client
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from urllib.parse import parse_qs, quote, urlencode, urlsplit

binary = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix='webcupl-verilog-') as temporary:
    root = Path(temporary)
    folder = root / 'logic project'
    folder.mkdir()
    inputs = {
        'counter.v': '`include "config.vh"\n`define MASK 1\nmodule counter(input clk, reset, output reg [3:0] count);\nwire rst; helper h(reset,rst);\nalways @(posedge clk) if (rst) count <= 0; else count <= count + `STEP;\nendmodule\n',
        'helper.v': 'module helper(input a, output y); assign y = a & `MASK; endmodule\n',
        'config.vh': '`define STEP (1 `EMPTY)\n',
        'counter.pins': 'clk : 1\nreset : 2\ncount[0] : 23\ncount[1] : 22\ncount[2] : 21\ncount[3] : 20\n',
        'counter.si': 'ORDER: P1,P2,P20,P21,P22,P23;\nVECTORS:\nC1LLLL\nC0LLLH\nC0LLHL\nC0LLHH\nC0LHLL\n',
        'counter.rtl.json': json.dumps({'top':'counter', 'device':'g22v10',
            'sources':['helper.v', 'counter.v'], 'pinFile':'counter.pins',
            'includeDirectories':['.'], 'defines':{'EMPTY':''}}),
    }
    for name, content in inputs.items():
        (folder / name).write_text(content)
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

        def request(path, data=None):
            connection = http.client.HTTPConnection(parsed.hostname, parsed.port, timeout=10)
            connection.request('POST' if data is not None else 'GET', path,
                               json.dumps(data) if data is not None else None,
                               {'Authorization': 'Bearer ' + token, 'Content-Type':'application/json'})
            response = connection.getresponse()
            status, body = response.status, json.loads(response.read())
            connection.close()
            return status, body

        def run():
            status, job = request('/api/run', {'source':'logic project/counter.v', 'action':'simulate'})
            assert status == 200, job
            deadline = time.monotonic() + 30
            while time.monotonic() < deadline:
                job = request('/api/job')[1]
                if not job['running']:
                    return job
                time.sleep(.05)
            raise AssertionError('Verilog job did not finish')

        job = run()
        assert job['exitCode'] == 0 and job['waveform'] == 'logic project/counter.wo', job
        assert (folder / 'counter.jed').exists()
        query = urlencode({'path':'logic project/counter.v'}, quote_via=quote)
        status, design = request('/api/design?' + query)
        assert status == 200 and design['device'] == 'g22v10', design
        assert any(pin['name'] == 'count[0]' and pin['number'] == 23 for pin in design['assignments']), design
        status, wave = request('/api/waveform?' + urlencode({'path':job['waveform']}, quote_via=quote))
        assert status == 200 and wave['count'] == 5 and not wave['errors'], wave
        assert any(signal['name'] == 'count[0]' for signal in wave['signals']), wave
        for name, content in inputs.items():
            assert (folder / name).read_text() == content, name
        (folder / 'counter.v').write_text('module counter(input clk, output q);\nassign q = ;\nendmodule\n')
        job = run()
        assert job['exitCode'] != 0 and job['phase'] == 'compile', job
        assert any(item['file'] == 'logic project/counter.v' and item['line'] == 2
                   for item in job['diagnostics']), job
        print('PASS: local Verilog build, simulation, portable project settings, labels and source diagnostics')
    finally:
        process.terminate()
        try:
            process.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.communicate()
