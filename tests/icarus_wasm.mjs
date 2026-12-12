// SPDX-License-Identifier: BSD-2-Clause
import assert from 'node:assert/strict';
import { pathToFileURL } from 'node:url';
import { resolve } from 'node:path';

const { runTiming } = await import(pathToFileURL(resolve(process.argv[2], 'timing.mjs')));
const encode = (path, text) => ({ path, data: new TextEncoder().encode(text) });
const files = [encode('design/tb.v', `
\`timescale 1ns/1ps
module lincupl_tb;
  reg a = 0;
  wire y;
  gate dut(a, y);
  initial begin
    $sdf_annotate("gate.sdo", dut);
    $dumpfile("gate.vcd"); $dumpvars(0, lincupl_tb);
    #10 a = 1; #10 a = 0; #10 $finish;
  end
endmodule
module gate(input a, output y);
  assign y = a;
  specify (a => y) = (0, 0); endspecify
endmodule
`), encode('design/gate.sdo', `
(DELAYFILE (SDFVERSION "3.0") (DESIGN "gate") (TIMESCALE 1ns)
  (CELL (CELLTYPE "gate") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (3:3:3) (5:5:5))))))
`)];
const result = await runTiming({ files, sources: ['design/tb.v'], cwd: 'design' });
assert.equal(result.status, 0, [...result.stdout, ...result.stderr].join('\n'));
assert.equal(result.files.length, 1);
assert.equal(result.files[0].path, 'design/gate.vcd');
const vcd = new TextDecoder().decode(result.files[0].data);
const identifier = /\$var wire 1 (\S+) y \$end/.exec(vcd)?.[1];
assert.ok(identifier, 'output is recorded');
let tick = 0;
const transitions = [];
for (const line of vcd.split('\n')) {
  if (line.startsWith('#')) tick = Number(line.slice(1));
  else if (line.slice(1) === identifier) transitions.push([tick, line[0]]);
}
assert.ok(transitions.some(([time, value]) => time === 13000 && value === '1'),
          `SDF rising delay is 3 ns: ${JSON.stringify(transitions)}`);
assert.ok(transitions.some(([time, value]) => time === 25000 && value === '0'),
          'SDF falling delay is 5 ns');
const missingSdf = await runTiming({ files: files.slice(0, 1), sources: ['design/tb.v'], cwd: 'design' });
assert.notEqual(missingSdf.status, 0, 'missing SDF cannot masquerade as a timed simulation');
assert.equal(missingSdf.files.length, 0);

const invalid = await runTiming({ files: [encode('bad.v', 'not a Verilog module')], sources: ['bad.v'] });
assert.notEqual(invalid.status, 0, 'compiler failures are preserved');
assert.equal(invalid.files.length, 0, 'failed jobs do not publish stale waveforms');
await assert.rejects(runTiming({ files, sources: ['../outside.v'] }), /Invalid/);
console.log('Browser Icarus: SDF delays, VCD output and failure handling passed');
