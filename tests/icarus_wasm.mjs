// SPDX-License-Identifier: BSD-2-Clause
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { resolve } from 'node:path';

const { runTiming } = await import(pathToFileURL(resolve(process.argv[2], 'timing.mjs')));
const encode = (path, text) => ({ path, data: new TextEncoder().encode(text) });
const files = [encode('design/tb.v', `
\`timescale 1ns/1ps
module fusecraft_tb;
  reg a = 0;
  wire y;
  gate dut(a, y);
  initial begin
    $sdf_annotate("gate.sdo", dut);
    $dumpfile("gate.vcd"); $dumpvars(0, fusecraft_tb);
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

// An ispMACH 4000 netlist with the preload tasks FuseCraft adds: a preload
// holds the register and latch against a clock edge and their timing checks,
// and normal operation resumes after it.
const cells = resolve(process.argv[2], 'lc4k_cells.v');
if (existsSync(cells)) {
  const source = (path) => readFileSync(path);
  const fixture = fileURLToPath(new URL('timing/lc4k_preload_expected.vo', import.meta.url));
  const preload = await runTiming({
    files: [
      { path: 'lc4k/part.vo', data: source(fixture) },
      { path: 'lc4k/lc4k_cells.v', data: source(cells) },
      { path: 'lc4k/fusecraft_timing_checks.v', data: source(resolve(process.argv[2], 'fusecraft_timing_checks.v')) },
      encode('lc4k/tb.v', `
\`timescale 1ps/1ps
module fusecraft_tb;
  reg a = 0, clk = 0;
  wire q, l, y;
  m dut (.a(a), .q(q), .l(l), .y(y), .clk(clk));
  initial begin
    #10000 dut.fusecraft$preload_begin; dut.fusecraft$preload(14, 1'b1); dut.fusecraft$preload(15, 1'b0);
    a = 1; clk = 1;
    #10000 if (q !== 1'b1 || l !== 1'b0) $display("FUSECRAFT_PRELOAD_BAD load q=%b l=%b", q, l);
    dut.fusecraft$preload_end; a = 0; clk = 0;
    #10000 if (q !== 1'b1 || l !== 1'b0) $display("FUSECRAFT_PRELOAD_BAD hold q=%b l=%b", q, l);
    clk = 1;
    #10000 if (q !== 1'b0 || l !== 1'b0) $display("FUSECRAFT_PRELOAD_BAD clock q=%b l=%b", q, l);
    $display("FUSECRAFT_PRELOAD_DONE");
    $finish;
  end
endmodule
`)],
    // As FuseCraft Web stages them: the checks library is there for includes.
    sources: ['lc4k/lc4k_cells.v', 'lc4k/part.vo', 'lc4k/tb.v'],
    cwd: 'lc4k',
  });
  const log = [...preload.stdout, ...preload.stderr].join('\n');
  assert.equal(preload.status, 0, log);
  assert.match(log, /FUSECRAFT_PRELOAD_DONE/);
  assert.doesNotMatch(log, /FUSECRAFT_PRELOAD_BAD|FUSECRAFT_PRELOAD_ERROR|FUSECRAFT_TIMING_VIOLATION/);
  console.log('Browser Icarus: ispMACH 4000 preload holds storage without timing violations');
}
console.log('Browser Icarus: SDF delays, VCD output and failure handling passed');
